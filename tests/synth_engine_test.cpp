#include "../src/musical/arpeggiator.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/contact.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/impact.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/bow.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sustained_contact.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/output_limiter.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/physical_model.h"
#include <array>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <thread>
#include <atomic>
#include <limits>
#include "synth_engine.h"
#include "wavetable_engine.h"
#include "rack.h"
#include "../src/synth/memory_caps.h"
#include "engine_memory.h"
#include "sample_exciter.h"
#include "modulation_sources.h"
#include "synth_memory.h"
// Many checks below were calibrated on 16-bit samples: the top half of each
// 24-bit word.
static const int16_t* render16(){
  static int16_t block[2*SynthEngine::kBlockFrames];
  const int32_t* wide=SynthEngine::render();if(!wide)return nullptr;
  for(unsigned i=0;i<2*SynthEngine::kBlockFrames;++i)block[i]=int16_t(wide[i]>>16);
  return block;
}

void checkPitch(const std::vector<double>& samples, double expected, double toleranceCents) {
  double best = 0, measured = 0;
  for (int step = -64; step <= 64; ++step) {
    const double frequency = expected * std::pow(2.0, step * 0.25 / 1200);
    double real = 0, imaginary = 0;
    for (unsigned i = 0; i < samples.size(); ++i) {
      const double window = 0.5 - 0.5 * std::cos(2 * M_PI * i / (samples.size() - 1));
      const double phase = 2 * M_PI * frequency * i / SynthEngine::kSampleRate;
      real += samples[i] * window * std::cos(phase);
      imaginary += samples[i] * window * std::sin(phase);
    }
    const double energy = real * real + imaginary * imaginary;
    if (energy > best) { best = energy; measured = frequency; }
  }
  const double error = 1200 * std::log2(measured / expected);
  std::cout << "Physical string pitch=" << measured << ", expected=" << expected << ", cents=" << error << std::endl;
  assert(best > 0 && std::abs(error) <= toleranceCents);
}

double phaseFrequency(const std::vector<double>& samples, double nominal) {
  // Two separated Hann-windowed demodulation windows resolve sub-millihertz
  // offsets without requiring an impractically large FFT. Each note is solo.
  double real[2] = {}, imag[2] = {};
  const unsigned starts[] = {SynthEngine::kSampleRate / 2, SynthEngine::kSampleRate * 5 / 2};
  const unsigned count = SynthEngine::kSampleRate / 2;
  for (unsigned window = 0; window < 2; ++window)
    for (unsigned i = 0; i < count; ++i) {
      const unsigned n = starts[window] + i;
      const double value = samples[n] * (0.5 - 0.5 * std::cos(2 * M_PI * i / (count - 1)));
      const double phase = 2 * M_PI * nominal * n / SynthEngine::kSampleRate;
      real[window] += value * std::cos(phase); imag[window] -= value * std::sin(phase);
    }
  const double phase = std::atan2(imag[1] * real[0] - real[1] * imag[0], real[1] * real[0] + imag[1] * imag[0]);
  return nominal + phase / (2 * M_PI * (starts[1] - starts[0]) / SynthEngine::kSampleRate);
}

// The rack's delay on its own: where its repeats land, how loud they come
// back, and what a change of time or a clear does to them.
static RackDelay::Transfer delayTransfers[3];
static void rackDelay(){
  using namespace RackDelay;
  std::vector<float> ring(2*kFrames,.5f),scratch(2*kBlock);  // Stale memory, as external RAM holds at start.
  const auto one=Fixed::from(1);
  // Runs `blocks` with an impulse on the left at frame 0, then returns both channels.
  struct Run{std::vector<Fixed::Sample> left,right;};
  const auto run=[&](State& s,unsigned blocks,float seconds,float feedback,float mix,float tone,bool pingPong,bool impulse=true){
    Run out;
    for(unsigned b=0;b<blocks;++b){
      Fixed::Sample left[kBlock]={},right[kBlock]={};if(!b&&impulse)left[0]=one;
      process(s,left,right,scratch.data(),seconds,feedback,mix,tone,pingPong);
      out.left.insert(out.left.end(),left,left+kBlock);out.right.insert(out.right.end(),right,right+kBlock);
    }
    return out;
  };
  const float flat=.5f,g=SynthFx::kDelayFeedback*.5f;
  constexpr unsigned kEcho=4410;  // 100 ms.
  {
    // Fully wet, the impulse comes back a delay later on its own side, then
    // again at Feedback's level; nothing arrives early and nothing stale plays.
    State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=run(s,110,.1f,.5f,1,flat,false);
    for(unsigned i=0;i<kEcho;++i)assert(!out.left[i]&&!out.right[i]);
    assert(out.left[kEcho]==one);
    // Flat is a 20 kHz low-pass and a 20 Hz high-pass in the loop: the second
    // repeat is the first through both, most of it still in one frame.
    const float second=Fixed::to(out.left[2*kEcho]);assert(second>.85f*g&&second<g);
    // The first repeat is the impulse alone. The second carries no level of
    // its own (the high-pass): fed back for ever, the lines cannot drift.
    double first=0,later=0;for(unsigned i=kEcho;i<2*kEcho;++i)first+=std::abs(Fixed::to(out.left[i]));for(unsigned i=2*kEcho;i<3*kEcho;++i)later+=Fixed::to(out.left[i]);
    assert(first==1&&std::abs(later)<.01*g);
    for(auto v:out.right)assert(!v);
    std::cout<<"Delay: an impulse returns after "<<kEcho<<" frames at 1, then at "<<second<<" (Feedback "<<g<<")\n";
  }
  {
    // Ping-pong: left, then right at twice the time, each bounce at Feedback's level.
    State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=run(s,120,.1f,.5f,1,flat,true);
    assert(out.left[kEcho]==one/2&&!out.right[kEcho]);
    const float right=Fixed::to(out.right[2*kEcho]),leftAgain=Fixed::to(out.left[3*kEcho]);
    assert(!out.left[2*kEcho]&&right>.85f*g/2&&right<g/2&&leftAgain>.7f*g*g/2&&leftAgain<g*g/2);
  }
  {
    // Mix is a crossfade: at half, half the dry and half the repeat.
    State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=run(s,40,.1f,0,.5f,flat,false);
    assert(out.left[0]==one/2&&out.left[kEcho]==one/2);
  }
  {
    // Tone below its centre darkens each repeat; above it, thins it.
    const auto peak=[&](float tone){State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=run(s,40,.1f,0,1,tone,false);return Fixed::to(out.left[kEcho]);};
    assert(peak(0)==1&&peak(1)==1);  // The first repeat is the input itself; the filters shape what is fed back.
    const auto second=[&](float tone){State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=run(s,80,.1f,1,1,tone,false);return Fixed::to(out.left[2*kEcho]);};
    assert(second(0)<.1f&&second(1)>.5f&&second(1)<second(flat));
  }
  {
    // The longest and shortest times, and a time outside both.
    State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);auto out=run(s,1040,SynthFx::kDelayLongest,0,1,flat,false);assert(out.left[kLongest]==one);
    State t;t.ring=ring.data();RackDelay::begin(t,delayTransfers+1);out=run(t,8,0,0,1,flat,false);assert(out.left[kShortest]==one);
    State u;u.ring=ring.data();RackDelay::begin(u,delayTransfers+2);out=run(u,1040,10,0,1,flat,false);assert(out.left[kLongest]==one);
  }
  {
    // A clear forgets what the lines hold without touching them.
    State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);run(s,10,.1f,.9f,1,flat,false);s.clear();
    const auto out=run(s,60,.1f,.9f,1,flat,false,false);for(auto v:out.left)assert(!v);
  }
  {
    // A change of time while sounding glides: a steady tone stays continuous
    // (no step larger than the tone's own) and settles at the new length.
    State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);float phase=0;Fixed::Sample last=0;double worst=0;
    const float step=6.2831853f*220/kRate;const double slope=std::sin(step)*1.6;  // One and a half times the speed, and a little.
    for(unsigned b=0;b<1200;++b){
      Fixed::Sample left[kBlock],right[kBlock];for(unsigned i=0;i<kBlock;++i){left[i]=right[i]=Fixed::from(std::sin(phase));phase+=step;}
      process(s,left,right,scratch.data(),b<300?.25f:b<600?.05f:.4f,0,1,flat,false);
      if(b>90)for(unsigned i=0;i<kBlock;++i){worst=std::max(worst,std::abs(double(Fixed::to(left[i]-last))));last=left[i];}else last=left[kBlock-1];
      if(b==299)assert(s.length[0]==int32_t(.25f*kRate+.5f)*kUnit);
      if(b==599)assert(s.length[0]==int32_t(.05f*kRate+.5f)*kUnit);
    }
    assert(s.length[0]==int32_t(.4f*kRate+.5f)*kUnit&&s.length[1]==s.length[0]&&s.length[2]==s.length[0]&&worst<slope);
    std::cout<<"Delay: time changes glide; largest step "<<worst<<" against "<<slope<<" allowed\n";
  }
  {
    // The right side's own time. An impulse on both sides, fully wet.
    const auto sides=[&](State& s,unsigned blocks,float leftTime,float rightTime,float heard,float feedback,float pingPong,bool leftOnly=false){
      Run out;const float seconds[4]={leftTime,rightTime,leftTime,heard};
      for(unsigned b=0;b<blocks;++b){
        Fixed::Sample left[kBlock]={},right[kBlock]={};if(!b){left[0]=one;if(!leftOnly)right[0]=one;}
        process(s,left,right,scratch.data(),seconds,feedback,1,flat,pingPong);
        out.left.insert(out.left.end(),left,left+kBlock);out.right.insert(out.right.end(),right,right+kBlock);
      }
      return out;
    };
    const auto near=[&](Fixed::Sample v,float level){const float f=Fixed::to(v);return f>.85f*level&&f<=level;};
    constexpr unsigned kLate=441;  // 10 ms.
    {
      // A ratio: the right repeats at 150 ms while the left repeats at 100.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=sides(s,120,.1f,.15f,.15f,.5f,0);
      assert(out.left[kEcho]==one&&out.right[kEcho*3/2]==one&&!out.right[kEcho]&&near(out.left[2*kEcho],g)&&near(out.right[kEcho*3],g));
    }
    {
      // Offset: every right repeat is 10 ms late, and
      // the left is untouched. Nothing is heard from the right at its line's own time.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=sides(s,120,.1f,.1f,.11f,.5f,0);
      assert(out.left[kEcho]==one&&near(out.left[2*kEcho],g));
      assert(out.right[kEcho+kLate]==one&&near(out.right[2*kEcho+kLate],g)&&!out.right[kEcho]&&!out.right[2*kEcho]);
      for(unsigned i=0;i<2*kEcho+kLate;++i)assert(i==kEcho+kLate||!out.right[i]);
    }
    {
      // The same Offset on the left: the mirror, sample for sample.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const float seconds[4]={.1f,.1f,.11f,.1f};Run out;
      for(unsigned b=0;b<120;++b){
        Fixed::Sample left[kBlock]={},right[kBlock]={};if(!b)left[0]=right[0]=one;
        process(s,left,right,scratch.data(),seconds,.5f,1,flat,0);
        out.left.insert(out.left.end(),left,left+kBlock);out.right.insert(out.right.end(),right,right+kBlock);
      }
      State t;t.ring=ring.data();RackDelay::begin(t,delayTransfers+1);const auto mirror=sides(t,120,.1f,.1f,.11f,.5f,0);
      assert(out.left==mirror.right&&out.right==mirror.left&&out.left[kEcho+kLate]==one&&out.right[kEcho]==one);
    }
    {
      // A longer right line: 10 ms late, then 20.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=sides(s,120,.1f,.11f,.11f,.5f,0);
      assert(out.right[kEcho+kLate]==one&&near(out.right[2*(kEcho+kLate)],g)&&!out.right[2*kEcho+kLate]);
    }
    {
      // Ping-pong R is Ping-pong's mirror: right, then left at twice the time.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);const auto out=sides(s,120,.1f,.1f,.1f,.5f,1,true);
      assert(out.right[kEcho]==one/2&&!out.left[kEcho]&&near(out.left[2*kEcho],g/2)&&!out.right[2*kEcho]&&near(out.right[3*kEcho],g*g/2));
      State t;t.ring=ring.data();RackDelay::begin(t,delayTransfers+1);const auto mirror=sides(t,120,.1f,.1f,.1f,.5f,-1,true);
      assert(mirror.left==out.right&&mirror.right==out.left);
    }
    {
      // Part of the way, every repeat swings that far and no further: the
      // favoured side at full level and the other short of it, changing over
      // each time. At half, two to one, for as long as they last.
      const auto turned=[&](float turn){State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);return sides(s,180,.1f,.1f,.1f,.9f,turn);};
      const auto level=[&](const std::vector<Fixed::Sample>& side,unsigned repeat){double sum=0;for(unsigned i=0;i<64;++i){const double v=Fixed::to(side[repeat*kEcho+i]);sum+=v*v;}return std::sqrt(sum);};
      for(float turn:{-.25f,-.5f,-.75f,.5f}){
        const auto out=turned(turn);const float less=1-std::abs(turn);
        const auto& first=turn<0?out.left:out.right;const auto& second=turn<0?out.right:out.left;
        assert(first[kEcho]==one&&std::abs(Fixed::to(second[kEcho])-less)<1e-6f);
        for(unsigned repeat=1;repeat<=4;++repeat)assert(std::abs(level(repeat%2?second:first,repeat)/level(repeat%2?first:second,repeat)-less)<.001);
      }
      // Just off the middle is the middle, to the ear: a centred sound moves out of stereo without a jump.
      const auto off=turned(0),barely=turned(-.001f);
      for(unsigned i=0;i<off.left.size();++i)assert(std::abs(Fixed::to(off.left[i]-barely.left[i]))<.002f&&std::abs(Fixed::to(off.right[i]-barely.right[i]))<.002f);
    }
    {
      // Turned while a tone sounds, it moves there over a few blocks rather
      // than at once, passes the middle without stopping, and lands exactly.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);float phase=0;const float step=6.2831853f*220/kRate;float before=0,most=0;
      const float seconds[4]={.1f,.1f,.1f,.1f};
      for(unsigned b=0;b<400;++b){
        Fixed::Sample left[kBlock],right[kBlock];for(unsigned i=0;i<kBlock;++i){left[i]=right[i]=Fixed::from(.5f*std::sin(phase));phase+=step;}
        process(s,left,right,scratch.data(),seconds,.5f,1,flat,b<100?-1.f:b<200?1.f:b<300?.3f:0.f);
        if(b)most=std::max(most,std::abs(s.turn-before));before=s.turn;
        if(b==99)assert(s.turn==-1);if(b==199)assert(s.turn==1);if(b==299)assert(s.turn==.3f);
      }
      assert(s.turn==0&&most<.31f);
    }
    {
      // In either ping-pong the Offset still delays only what the right is heard to play.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);auto out=sides(s,120,.1f,.1f,.11f,.5f,1,true);
      assert(out.right[kEcho+kLate]==one/2&&!out.right[kEcho]&&near(out.left[2*kEcho],g/2)&&near(out.right[3*kEcho+kLate],g*g/2));
      State t;t.ring=ring.data();RackDelay::begin(t,delayTransfers+1);out=sides(t,120,.1f,.1f,.11f,.5f,-1,true);
      assert(out.left[kEcho]==one/2&&near(out.right[2*kEcho+kLate],g/2)&&!out.right[2*kEcho]&&near(out.left[3*kEcho],g*g/2));
    }
    {
      // Offset turned while a tone sounds: the right side glides to it and
      // back, with no step larger than tape allows, and the extra read stops
      // once the two times meet again.
      State s;s.ring=ring.data();RackDelay::begin(s,delayTransfers+0);float phase=0;Fixed::Sample last=0;double worst=0;
      const float step=6.2831853f*220/kRate;const double slope=std::sin(step)*1.6;
      for(unsigned b=0;b<900;++b){
        Fixed::Sample left[kBlock],right[kBlock];for(unsigned i=0;i<kBlock;++i){left[i]=right[i]=Fixed::from(std::sin(phase));phase+=step;}
        const float seconds[4]={.25f,.25f,.25f,b>=300&&b<600?.28f:.25f};
        process(s,left,right,scratch.data(),seconds,0,1,flat,0);
        if(b>90)for(unsigned i=0;i<kBlock;++i){worst=std::max(worst,std::abs(double(Fixed::to(right[i]-last))));last=right[i];}else last=right[kBlock-1];
        if(b==599)assert(s.length[3]==int32_t(.28f*kRate+.5f)*kUnit&&s.length[1]==int32_t(.25f*kRate+.5f)*kUnit);
        // Once they have met, both sides are again the same samples.
        if(b>850)for(unsigned i=0;i<kBlock;++i)assert(left[i]==right[i]);
      }
      assert(s.length[3]==s.length[1]&&s.length[2]==s.length[0]&&worst<slope);
    }
    // The centred knobs, stored about their middle so that zero is none.
    using namespace SynthFx;
    // Ping-pong's three earlier words are its middle and its ends; no other turn stores them.
    assert(delayPingPongTurn(0)==0&&delayPingPongTurn(1)==-1&&delayPingPongTurn(2)==1);
    for(unsigned k=0;k<65536;++k){
      const unsigned word=delayPingPongWord(k),back=delayPingPongKnob(word);
      assert(word<65536&&(back==k||(back==32768&&k>32768&&k<=32770)));
      assert((word==1)==(k==0)&&(word==2)==(k==65535));
    }
    const auto knob=[](int turn){return unsigned(uint16_t(32768+turn)^0x8000u);};  // The stored word for a turn of -32768 to 32767.
    const float at300=std::log2(.3f/kDelayShortest)/kDelayOctaves;                   // Time's knob at 300 ms.
    const auto free=[&](float time,unsigned offset,unsigned skew){std::array<float,4> t{};delayTimes(0,1200,time,offset,skew,t.data());return t;};
    const auto synced=[](unsigned division,unsigned bpm10,unsigned offset,unsigned skew){std::array<float,4> t{};delayTimes(division,bpm10,0,offset,skew,t.data());return t;};
    const auto close=[](float a,float b){return std::abs(a-b)<2e-5f;};
    assert(knob(0)==0&&delayTurn(0)==0&&delayTurn(knob(32767))==1&&delayTurn(knob(-32768))==-1&&delayTurn(knob(-32767))==-1);
    // Nothing set: both lines and both sides at Time.
    {const auto t=free(at300,0,0);assert(close(t[0],.3f)&&t[1]==t[0]&&t[2]==t[0]&&t[3]==t[0]);const auto u=synced(8,1200,0,0);assert(u[0]==.375f&&u[1]==u[0]&&u[2]==u[0]&&u[3]==u[0]);}
    // Offset right of centre: the right side is heard late, its line is not longer. Left of centre, the left.
    {const auto t=free(at300,knob(32767),0);assert(t[1]==t[0]&&t[2]==t[0]&&close(t[3],.33f));}
    {const auto t=free(at300,knob(-32767),0);assert(t[1]==t[0]&&t[3]==t[1]&&close(t[2],.33f));}
    {const auto t=synced(8,1200,knob(16384),0);assert(close(t[3],.375f+.03f*16384/32767)&&t[2]==.375f);}
    // Skew, free: the far side's line is longer, smoothly, up to twice; Time is the shorter side's.
    {const auto t=free(at300,0,knob(32767));assert(close(t[0],.3f)&&close(t[1],.6f)&&t[2]==t[0]&&t[3]==t[1]);}
    {const auto t=free(at300,0,knob(-32767));assert(close(t[1],.3f)&&close(t[0],.6f));}
    {const auto t=free(at300,0,knob(6553));assert(close(t[1],.3f*1.04f)&&close(t[0],.3f));}  // A fifth of the way: 4% longer, 12 ms.
    {const auto t=free(1,0,knob(32767));assert(t[1]==3&&close(t[0],3));}                    // It stops at the longest.
    // Skew, synced: seven equal shares of the knob; the longer side takes the next note lengths after Time's.
    // From an eighth at 120 BPM (250 ms): a quarter triplet, a dotted eighth, a quarter.
    const float after[4]={.25f,1.f/3,.375f,.5f};
    for(unsigned step=0;step<kDelaySkewSteps;++step){
      const unsigned apart=step>3?step-3:3-step;const auto t=synced(6,1200,0,delaySkewStepWord(step));
      assert(delaySkewStep(delaySkewStepWord(step))==step&&close(t[step>3?0:1],.25f)&&close(t[step>3?1:0],after[apart]));
      const unsigned low=(step*65536+kDelaySkewSteps-1)/kDelaySkewSteps,high=std::min(65535u,((step+1)*65536-1)/kDelaySkewSteps);
      assert(delaySkewStep(low^0x8000u)==step&&delaySkewStep(high^0x8000u)==step&&delaySkewDivision(6,delaySkewStepWord(step))==6+apart);
    }
    // There is no note length after a bar, and one too long for three seconds plays at half, as Time's does.
    assert(delaySkewDivision(13,delaySkewStepWord(6))==13&&delaySkewDivision(12,delaySkewStepWord(0))==13);
    {const auto t=synced(12,600,0,delaySkewStepWord(4));assert(t[0]==2&&t[1]==2);}
    // Both at once: the right line a note longer, and heard 30 ms later still, but never past the longest.
    {const auto t=synced(6,1200,knob(32767),delaySkewStepWord(5));assert(close(t[1],.375f)&&close(t[3],.405f)&&t[0]==.25f&&t[2]==.25f);}
    {const auto t=free(1,knob(32767),0);assert(t[3]==3);}
    std::cout<<"Delay: either side can be heard late or repeat longer; Ping-pong swings as far as it is turned, from either side\n";
  }
  // Tempo divisions: a quarter note at 120 BPM is half a second, a dotted
  // eighth at 90 the same, and a bar at 40 BPM halves to fit three seconds.
  assert(SynthFx::delaySyncSeconds(9,1200)==.5f&&SynthFx::delaySyncSeconds(8,900)==.5f&&SynthFx::delaySyncSeconds(13,400)==3.f&&SynthFx::delaySyncSeconds(13,2400)==1.f);
  assert(std::abs(SynthFx::delaySeconds(0)-SynthFx::kDelayShortest)<1e-6f&&std::abs(SynthFx::delaySeconds(1)-SynthFx::kDelayLongest)<1e-4f);
  assert(std::abs(SynthFx::delaySeconds(SynthFx::kDelayDefaults[0]/65535.f)-.3f)<1e-4f);
  // With Sync on, Time's travel is shared equally among the thirteen note
  // lengths: each length's middle word picks it, as do its two ends.
  for(unsigned d=1;d<=SynthFx::kDelayDivisions;++d){
    const unsigned low=((d-1)*65536+SynthFx::kDelayDivisions-1)/SynthFx::kDelayDivisions,high=std::min(65535u,(d*65536-1)/SynthFx::kDelayDivisions);
    assert(SynthFx::delayDivision(SynthFx::delayDivisionWord(d))==d&&SynthFx::delayDivision(low)==d&&SynthFx::delayDivision(high)==d);
  }
  // The default Time, 300 ms, is a dotted eighth with Sync on.
  assert(SynthFx::delayDivision(SynthFx::kDelayDefaults[0])==8);
}
int main() {
  rackDelay();
  // Every binary32 significand. Other normal-range cubic numerators
  // differ only by a power of two, which leaves rounding unchanged.
  for(unsigned i=0;i<(1u<<23);++i){
    const float x=-1.f-i*0x1p-23f;
    assert(PhysicalModel::sixthForTest(x)==x/6.f);
  }
  assert(std::signbit(PhysicalModel::sixthForTest(-0.f)));
  { // Room delays must leave ordinary heap available for I2S allocations.
    const auto baseline=SynthMemory::outstanding();EngineMemory::begin();
    void* delay=SynthMemory::allocateWith(16384,SynthMemory::kPreferEngineRam);
    void* service=SynthMemory::allocate(16384);
    assert(delay&&service&&EngineMemory::owns(delay)&&!EngineMemory::owns(service));
    void* fallback=SynthMemory::allocateWith(uint32_t(EngineMemory::capacity()+1),SynthMemory::kPreferEngineRam);
    assert(fallback&&!EngineMemory::owns(fallback));
    SynthMemory::release(fallback);SynthMemory::release(service);SynthMemory::release(delay);
    assert(SynthMemory::outstanding()==baseline);EngineMemory::end();
  }


  {
    const auto outstanding=SynthMemory::outstanding();
    EngineMemory::begin();
    SynthMemory::failHeapForTest(true);
    auto* original=static_cast<unsigned char*>(SynthMemory::allocateZeroed(16,2));
    assert(original && EngineMemory::owns(original) && original[31]==0);
    original[0]=0x75;original[31]=0x24;
    auto* grown=static_cast<unsigned char*>(SynthMemory::resize(original,4096));
    assert(grown && grown[0]==0x75 && grown[31]==0x24);
    assert(!SynthMemory::allocateZeroed(std::numeric_limits<size_t>::max(),2));
    assert(!SynthMemory::resize(grown,std::numeric_limits<size_t>::max()));
    assert(grown[0]==0x75 && grown[31]==0x24);
    assert(SynthMemory::resize(grown,0)==nullptr);
    assert(!EngineMemory::usedBytes() && SynthMemory::outstanding()==outstanding);
    EngineMemory::end();
    SynthMemory::failHeapForTest(false);
  }
  {
    double brightness[3]={};unsigned index=0;
    for(float speed : {0.f,.5f,1.f}) {
      StringBow::State state;double energy=0,difference=0;float previous=0;
      for(unsigned i=0;i<12000;++i){const float value=StringBow::step(state,0,speed,.8f,4*220.f/44100);if(i>1000){energy+=value*value;difference+=(value-previous)*(value-previous);}previous=value;}
      brightness[index++]=difference/energy;
      std::cout<<"Bow speed "<<speed<<" normalized brightness="<<difference/energy<<std::endl;
    }
    assert(brightness[2]>1.5*brightness[1]);
    assert(std::abs(brightness[0]-brightness[1])>.1*brightness[1]);
  }
  {
    using namespace StringImpact;
    double previousBrightness=0;
    for(float h : {0.f,.35f,.8f,1.f}) {
      auto material=resolve(h,0); State a,b;
      begin(a,material,.8f,1,.35f); begin(b,material,.8f,1,.35f);
      double energy=0,derivative=0; float last=0;
      for(unsigned n=0;n<256;++n) {
        const float x=pulse(a.pulses[0]); assert(x==pulse(b.pulses[0]));
        energy+=x*x; derivative+=(x-last)*(x-last); last=x;
      }
      const double brightness=derivative/energy;
      assert(energy>0 && brightness>previousBrightness); previousBrightness=brightness;
    }
    // Marbles share the material pulse/ring, but omit note-on body emphasis.
    State strike,marble; auto wood=resolve(.35f,.15f);
    begin(strike,wood,.8f,1,.35f);
    begin(marble,wood,.8f,1,.35f,sampleRate/220,1,false);
    assert(strike.pulses[0].displacementGain>0 && marble.pulses[0].displacementGain==0);
    assert(strike.pulses[0].amplitude==marble.pulses[0].amplitude);
    assert(strike.y1==marble.y1 && strike.a==marble.a);
    assert(marble.pulses[0].length<strike.pulses[0].length);
    State ringState; auto glass=resolve(.8f,.75f);
    begin(ringState,glass,1,1,.5f);
    double tailEnergy=0;
    for(unsigned n=0;n<12000;++n) { const float x=ring(ringState); assert(std::isfinite(x) && std::abs(x)<.1f); if(n>200)tailEnergy+=x*x; if(n==500)begin(ringState,glass,.6f,1,.5f); }
    assert(tailEnergy>0 && !ringState.tail && ringState.y1==0);
    // Rapid live material edits must reach new poles without growing an old tail.
    for(unsigned n=0;n<20000;++n) {
      if(n%71==0) { auto edited=resolve((n/71)%2 ? .8f : 1.f,1); begin(ringState,edited,1,1,.5f); assert(ringState.a==edited.a); }
      assert(std::isfinite(ring(ringState)) && std::abs(ringState.y1)<.1f);
    }
    uint32_t seed=123; float drift=0; double sum=0,square=0;
    for(unsigned n=0;n<10000;++n) { const unsigned regular=wait(seed,10,0,drift); assert(regular==4410); const unsigned varied=wait(seed,10,.5f,drift); assert(varied>=2205 && varied<=6615); sum+=varied; square+=double(varied)*varied; }
    const double mean=sum/10000; assert(std::abs(mean-4410)<60 && square/10000>mean*mean);
  }
  {
    StringContact::Coefficients c; c.mode=1; c.mass=40; c.gravity=35;
    c.spring=1000000; c.damping=10; c.compliance=1.0f/(80*44100);
    c.restitution=.8f; c.marbleRate=20; c.strength=0;
    StringContact::State quiet;
    for(unsigned n=0;n<44100;++n) assert(StringContact::step(quiet,c,0,1.0f/44100)==0);
    c.strength=1;
    StringContact::State a,b; b.random=987654321;
    const StringContact::Prepared p(c,1.0f/44100);
    double sum=0,squares=0,energy=0; unsigned drops=0,different=0;
    for(unsigned n=0;n<441000;++n) {
      const bool drop=a.dropCountdown==0;
      const float sample=StringContact::step(a,c,p,0);
      StringContact::step(b,c,p,0);
      assert(std::isfinite(sample) && std::abs(sample)<1);
      energy+=sample*sample;
      if(drop) { ++drops; sum+=a.dropCountdown; squares+=double(a.dropCountdown)*a.dropCountdown; if(a.dropCountdown!=b.dropCountdown)++different; }
    }
    const double mean=sum/drops, variation=std::sqrt(squares/drops-mean*mean)/mean;
    assert(drops>120 && drops<260 && variation>.65 && variation<1.4);
    assert(different>drops/2 && energy>1 && a.collisions>drops/2);
  }
  // A falling mass rebounds at the selected restitution, with equal/opposite
  // momentum and no added energy in the isolated impact.
  {
    constexpr float dt = 1.0f / 44100;
    StringContact::Coefficients c; c.mode = 1; c.mass = .1f;
    c.gravity = c.spring = c.damping = 0; c.compliance = dt * dt; c.restitution = .8f;
    StringContact::State s; s.position = s.lastString = c.clearance; s.velocity = -1;
    const float wave = StringContact::step(s, c, c.clearance, dt);
    const float stringVelocity = (wave - c.clearance) / dt;
    assert(s.velocity > .6f);
    assert(std::abs(s.velocity - stringVelocity - c.restitution) < .001f);
    assert(std::abs(c.mass * s.velocity + stringVelocity + c.mass) < .001f);
    assert(c.mass * s.velocity * s.velocity + stringVelocity * stringVelocity <= c.mass);
  }
  // Unilateral contact: no force at clearance, bounded reaction at both mass
  // extremes, and real repeated detach/impact events under sinusoidal drive.
  for (unsigned mode = 1; mode <= 3; ++mode) {
    for (float mass : {.003f, 3.0f, 300.0f}) {
      StringContact::Coefficients c; c.mode = mode; c.mass = mass; c.spring = mass * 1000000;
      c.damping = 2 * mass * 1000 * .15f; c.compliance = 1.0f / (80 * 44100);
      StringContact::State state;
      for (unsigned sample = 0; sample < 44100; ++sample) {
        const float free = .12f * std::sin(2 * M_PI * 440 * sample / 44100);
        assert(StringContact::step(state, c, free, 1.0f/44100) == free);
      }
      assert(!state.collisions);
      c.clearance = .025f; state.position = c.clearance;
      for (unsigned sample = 0; sample < 44100; ++sample) {
        const float free = .12f * std::sin(2 * M_PI * 440 * sample / 44100);
        const float output = StringContact::step(state, c, free, 1.0f/44100);
        assert(std::isfinite(output) && std::abs(output) < 1);
        assert(output <= free + 1e-6f);
        assert(std::isfinite(state.position) && std::isfinite(state.velocity));
      }
      assert(state.collisions > 0);
    }
  }
  SynthLimiter::State limiterTest;
  for (float peak : {.1f, 1.0f, 4.0f, 20.0f, .1f}) {
    const float safe = limiterTest.begin(peak);
    for (unsigned sample = 0; sample < 128; ++sample)
      assert(limiterTest.next(safe) * peak <= .850001f);
  }
  assert(limiterTest.limitedBlocks == 3);

  using namespace SynthEngine;
  std::atomic<bool> working{true};
  std::thread secondCore([&] { while (working.load()) worker(); });
  // Strict mono reuses one physical object, with legato preserving its impact
  // age/envelopes and a block-ramped log-frequency glide.
  {
    using namespace SynthEngine;assert(prepare(Sound::Physical));
    MusicalSpi::Event e;e.kind=MusicalSpi::MonoConfig;e.id=MonoSynth::Legato|64;e.value=200;event(e);
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    for(unsigned b=0;b<30;++b)render();const auto allocations=allocationCount();
    const auto age=PhysicalModulation::state(0).env;
    e.kind=MusicalSpi::Legato;e.value=MusicalSpi::logHzForHz(440);e.velocity=80;e.pressure=40000;event(e);
    assert(heldVoices()==1&&PhysicalModel::glideOffset(0)<-.99f&&PhysicalModulation::state(0).env==age);
    for(unsigned b=0;b<100;++b)render();assert(PhysicalModel::glideOffset(0)==0&&PhysicalModel::voice(0).velocity==80/127.f);
    for(unsigned i=0;i<24;++i){e.kind=MusicalSpi::On;e.generation=i+2;e.value=MusicalSpi::logHzForHz(110+i*10);event(e);render();assert(heldVoices()==1);}
    assert(telemetry().heldPeak==1&&telemetry().heldLimit==1&&allocationCount()==allocations&&!telemetry().boundedSamples&&!telemetry().rejected);
    e.kind=MusicalSpi::Off;event(e);assert(!heldVoices());panic();
    e={};e.kind=MusicalSpi::MonoConfig;e.id=MonoSynth::Retrigger|16;e.value=300;event(e);
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=100;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);render();
    e.kind=MusicalSpi::Retune;e.value=MusicalSpi::logHzForHz(230);event(e);for(unsigned b=0;b<4;++b)render();
    e.kind=MusicalSpi::Off;event(e);e.kind=MusicalSpi::On;++e.generation;e.value=MusicalSpi::logHzForHz(440);event(e);render();
    const float expected=float(std::log2(230./440.));assert(std::abs(PhysicalModel::glideOffset(0)-expected)<.02f);stop();
  }

  // Poly glide: each string leaves from the nearest of the chord before, and a
  // Dynamic JI retune on the way does not cut the slide short.
  {
    using namespace SynthEngine;assert(prepare(Sound::Physical));
    MusicalSpi::Event e;e.kind=MusicalSpi::MonoConfig;e.id=16|MonoSynth::PolyNearest<<8;e.value=600;event(e);
    const auto allocations=allocationCount();const auto play=[&](uint16_t id,double hz){MusicalSpi::Event n;n.kind=MusicalSpi::On;n.id=id;n.generation=1;n.velocity=100;n.value=MusicalSpi::logHzForHz(hz);event(n);};
    const auto slides=[&]{std::vector<float> v;for(unsigned i=0;i<10;++i)if(const float o=PhysicalModel::glideOffset(i))v.push_back(o);std::sort(v.begin(),v.end());return v;};
    play(1,220);play(2,440);assert(slides().empty());for(unsigned b=0;b<60;++b)render();
    play(3,247);play(4,392);auto moving=slides();assert(moving.size()==2&&std::abs(moving[0]-std::log2(220./247))<1e-3&&std::abs(moving[1]-std::log2(440./392))<1e-3);
    for(unsigned b=0;b<100;++b)render();
    MusicalSpi::Event t;t.kind=MusicalSpi::Retune;t.id=3;t.generation=1;t.pressure=30;t.value=MusicalSpi::logHzForHz(250);event(t);
    for(unsigned b=0;b<30;++b)render();assert(slides().size()==2);for(unsigned b=0;b<100;++b)render();assert(slides().empty());
    assert(allocationCount()==allocations&&!telemetry().boundedSamples&&!telemetry().rejected);
    // Only one string can hold the lowest notes: another leaves from as low as it can.
    panic();play(5,20);for(unsigned b=0;b<30;++b)render();play(6,110);moving=slides();assert(moving.size()==1&&std::abs(moving[0]-float(MusicalSpi::kPhysicalBassLogHz-std::log2(110.)))<1e-3);
    for(unsigned b=0;b<250;++b)render();assert(slides().empty()&&!telemetry().boundedSamples);stop();
  }

  // Check transition boundaries at low pitches, including zero-portamento
  // legato, repeated retriggers and pressure/velocity handoff.
  for(unsigned mode:{1u,2u})for(unsigned bowed:{0u,32768u,65535u}){
    assert(prepare(Sound::Physical));MusicalSpi::Event p;p.kind=MusicalSpi::Parameter;p.id=MusicalSpi::ExcitationMode;p.value=bowed;event(p);
    p.id=MusicalSpi::BowForce;p.value=26000;event(p);p.id=MusicalSpi::OutputLevel;p.value=18000;event(p);
    MusicalSpi::Event e;e.kind=MusicalSpi::MonoConfig;e.id=mode|64;event(e);
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(55);event(e);
    double previous[2]={},maxBoundary=0,maxStep=0;const auto allocations=allocationCount();
    for(unsigned b=0;b<180;++b){
      if(b>=30&&b%15==0){e.kind=mode==2?MusicalSpi::Legato:MusicalSpi::On;if(mode==1)++e.generation;e.value=MusicalSpi::logHzForHz((b/15)%2?55:110);e.velocity=(b/15)%2?100:70;e.pressure=unsigned(b*321)%65536;event(e);}
      const auto* samples=render();assert(samples);
      for(unsigned i=0;i<kBlockFrames;++i)for(unsigned c=0;c<2;++c){const double x=samples[i*2+c]/2147483648.;const double jump=std::abs(x-previous[c]);if(b>=30){maxStep=std::max(maxStep,jump);if(i==0)maxBoundary=std::max(maxBoundary,jump);}previous[c]=x;}
    }
    std::cout<<"Mono boundary "<<name()<<" mode="<<mode<<" bow="<<bowed<<" jump="<<maxBoundary<<" max_step="<<maxStep<<std::endl;
    // A note transition must not introduce a block-boundary discontinuity.
    // The Natural bow's own stick-slip corners are steeper, so it is held to
    // its own sample steps rather than the smoother bows' absolute limit.
    assert(maxBoundary<(bowed==32768?.08:.04)&&maxBoundary<=maxStep+.00001&&allocationCount()==allocations&&!telemetry().boundedSamples&&!telemetry().rejected&&telemetry().heldPeak==1);stop();
  }

  // Nor one of slope: the old note coasts through the blend. On the smoothest
  // exciter a hand-over's third difference stays under 1e-4 of full scale (the
  // steady bowed string's own is about a tenth of that).
  {assert(prepare(Sound::Physical));MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::ExcitationMode;e.value=65535;event(e);e.id=MusicalSpi::BowForce;e.value=26000;event(e);
   e={};e.kind=MusicalSpi::MonoConfig;e.id=MonoSynth::Retrigger;event(e);double handover=0,steady=0;
   for(unsigned n=0;n<16;++n){e={};e.kind=MusicalSpi::On;e.id=1;e.generation=n+1;e.velocity=100;e.value=MusicalSpi::logHzForHz(n%2?82.41:110);event(e);
    std::vector<double> y;for(unsigned b=0;b<57;++b){const auto* o=render();for(unsigned i=0;i<kBlockFrames;++i)y.push_back(o[2*i]/2147483648.);}
    if(n>8)for(size_t i=3;i<y.size();++i){auto& most=i<512?handover:steady;most=std::max(most,std::abs(y[i]-3*y[i-1]+3*y[i-2]-y[i-3]));}}
   std::cout<<"Hand-over jerk="<<handover<<" steady="<<steady<<std::endl;assert(handover<1e-4&&steady<2e-5);stop();}

  // Natural bow (Excitation mode one half) sounds at a level comparable to the
  // Clean bow (full scale). Each exciter has its own kernel image: changing it
  // fades sounding voices smoothly, silences them and loads the new image; a
  // note that arrives first loads the image at once.
  {const auto kernel=Sound::Physical;
    using Exciter=EngineMemory::PhysicalExciter;
    assert(prepare(kernel));MusicalSpi::Event p;p.kind=MusicalSpi::Parameter;
    const auto parameter=[&](unsigned id,unsigned value){p.id=id;p.value=value;event(p);};
    MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(110);
    const auto play=[&](unsigned generation){e.generation=generation;e.kind=MusicalSpi::On;event(e);};
    const auto image=[&]{return Exciter(telemetry().exciter);};
    assert(image()==Exciter::Strike);const auto loads=telemetry().exciterLoads;
    parameter(MusicalSpi::ExcitationMode,32768);parameter(MusicalSpi::BowForce,40000);parameter(MusicalSpi::BowSpeed,30000);
    play(1);assert(image()==Exciter::NaturalBow&&telemetry().exciterLoads==loads+1);
    double previous=0,steady=0,fade=0,energy[3]={};unsigned silentAt=0;const auto allocations=allocationCount();
    for(unsigned b=0;b<540;++b){
      if(b==180)parameter(MusicalSpi::ExcitationMode,65535);
      if(b==181)assert(image()==Exciter::NaturalBow); // Still fading the old image.
      if(b==200){assert(image()==Exciter::CleanBow&&telemetry().exciterLoads==loads+2);play(2);}
      if(b==360){parameter(MusicalSpi::ExcitationMode,32768);play(3);assert(image()==Exciter::NaturalBow&&telemetry().exciterLoads==loads+3);}
      const auto* samples=render();assert(samples);double block=0;
      for(unsigned i=0;i<kBlockFrames;++i){const double x=samples[i*2]/2147483648.,step=std::abs(x-previous);previous=x;block+=x*x;
        if(b%180>=60){energy[b/180]+=x*x;steady=std::max(steady,step);}else if(b>=180&&b<200)fade=std::max(fade,step);}
      if(b>=180&&b<200&&!silentAt&&block==0)silentAt=b;
    }
    const double natural=std::sqrt(energy[0]/(120*kBlockFrames)),clean=std::sqrt(energy[1]/(120*kBlockFrames)),again=std::sqrt(energy[2]/(120*kBlockFrames));
    std::cout<<"Natural bow "<<name()<<" rms="<<natural<<" clean_rms="<<clean<<" again_rms="<<again<<" steady_step="<<steady<<" fade_step="<<fade<<" silent_after_blocks="<<silentAt-180<<std::endl;
    // The fade never steps further than the bow's own waveform and ends within
    // about 40 ms; both bows play at comparable levels afterwards.
    assert(natural>clean/4&&natural<clean*4&&again>natural/2&&again<natural*2&&fade<=steady*1.05&&silentAt&&silentAt<=194);
    parameter(MusicalSpi::ExcitationMode,0);for(unsigned b=0;b<12;++b){render();assert(image()==Exciter::NaturalBow);}render();assert(image()==Exciter::Strike);
    assert(allocationCount()==allocations&&!telemetry().boundedSamples&&!telemetry().rejected);stop();
  }

  // At minimum bow position a short delay used to put both taps in the same
  // cell, cancelling the equal and opposite injection on every sample.
  for (unsigned mode : {32768u, 65535u}) {
    assert(prepare(Sound::Physical));
    MusicalSpi::Event p{};
    p.kind=MusicalSpi::Parameter;
    const auto parameter=[&](unsigned id,unsigned value){p.id=id;p.value=value;event(p);};
    parameter(MusicalSpi::ExcitationMode,mode);
    parameter(MusicalSpi::BowForce,40000);
    parameter(MusicalSpi::BowSpeed,30000);
    parameter(MusicalSpi::ExcitationPosition,0);
    parameter(MusicalSpi::ContactMode,0);
    parameter(MusicalSpi::Irregularity,0);
    MusicalSpi::Event note{};
    note.kind=MusicalSpi::On;note.id=1;note.generation=1;note.velocity=100;
    note.value=MusicalSpi::logHzForHz(3900);
    event(note);
    int32_t peak=0;
    for(unsigned b=0;b<128;++b){
      const auto* block=render();
      assert(block);
      for(unsigned i=0;i<2*kBlockFrames;++i)peak=std::max(peak,std::abs(block[i]));
    }
    std::cout<<"High bow minimum position mode="<<mode<<" peak="<<peak<<std::endl;
    assert(peak>(1<<20)&&!telemetry().boundedSamples&&!telemetry().rejected);
    stop();
  }

  assert(!ready() && !render16());
  // Exercise the actual wide-bus limiter with a held signal followed by a
  // coherent eight-voice-sized peak. The held block must ramp, not step in gain.
  {
  assert(prepare(Sound::Physical));
  constexpr unsigned N=kBlockFrames;float block[N*2];const int32_t* wide=nullptr;
  auto feed=[&](float level){for(auto& sample:block)sample=level;wide=PhysicalEngine::outputForTest(block);};
  auto out=[&](unsigned i){return float(wide[i])/2147483648.f;};
  feed(.2f);for(unsigned i=0;i<2*N;++i)assert(wide[i]==0);
  feed(.2f);assert(std::abs(out(0)-.2f)<.0001f);
  feed(3.36f);
  assert(out(0)>.19f); // An instantaneous limiter would give .05.
  for(unsigned i=1;i<N;++i)assert(std::abs(out(2*i)-out(2*i-2))<.002f);
  const float endingGain=out(2*N-2)/.2f;
  feed(3.36f);assert(std::abs(out(0)/3.36f-endingGain)<.0001f);
  for(unsigned i=0;i<N;++i){assert(std::abs(out(2*i))<=.84001f);assert(wide[2*i]==wide[2*i+1]);}
  panic();feed(0);for(unsigned i=0;i<2*N;++i)assert(wide[i]==0);stop();
  }
  // Exercise the real note-reset and stereo mixer boundaries. Opposite
  // polarity replacement is the worst discontinuity; multiple note events can
  // arrive before the next render job, and must retain the last audible sample.
  {
    assert(prepare(Sound::Physical));
    constexpr unsigned N=kBlockFrames;
    PhysicalModel::pitch(0,0);PhysicalModel::noteOn(0,.2f);
    PhysicalModel::renderForTest(0);
    float left[N];std::fill(left,left+N,.3f);
    const float* bus=PhysicalModel::mixForTest(0,left);
    const float previous=bus[N-1];assert(previous>.1f);
    const auto allocations=allocationCount();
    for(unsigned repeat=0;repeat<2;++repeat){PhysicalModel::reuseVoice(0);PhysicalModel::pitch(0,1);PhysicalModel::noteOn(0,.2f);}
    std::fill(left,left+N,-.3f);
    bus=PhysicalModel::mixForTest(0,left);
    assert(std::abs(bus[0]-previous)<.001f);
    for(unsigned i=1;i<N;++i)assert(std::abs(bus[i]-bus[i-1])<.01f);
    assert(bus[N-1]<-.1f);
    assert(allocationCount()==allocations);
    // Replace a moving signal with silence. The new block must coast
    // from the final two panned samples, even when its input is zero.
    left[N-1]=-.296f;
    bus=PhysicalModel::mixForTest(0,left);
    const float last=bus[N-1],slope=last-bus[N-2];
    assert(slope>.001f);
    PhysicalModel::reuseVoice(0);PhysicalModel::noteOn(0,.2f);
    std::fill(left,left+N,0.f);
    bus=PhysicalModel::mixForTest(0,left);
    const float t=1.f/N,coast=(1-t)*(1-t),blend=t*t*(3-2*t);
    assert(std::abs(bus[0]-(last+slope*coast)*(1-blend))<1e-6f);
    // Finished/off slots and panic must never revive a cached old sample.
    panic();
    PhysicalModel::reuseVoice(0);PhysicalModel::noteOn(0,.2f);
    std::fill(left,left+N,0.f);
    bus=PhysicalModel::mixForTest(0,left);
    for(unsigned i=0;i<N;++i)assert(bus[i]==0);
    stop();
  }
  const uint32_t baseline = SynthMemory::outstanding();
  for (unsigned repeat = 0; repeat < 2; ++repeat) {
    assert(prepare(Sound::Physical));
    assert(ready() && EngineMemory::physicalOwned() && EngineMemory::usedBytes()>0);
    assert(!telemetry().sampleFrames && !telemetry().sampleEnabled);
    const uint32_t before = allocationCount();
    const uint32_t outstandingBefore = SynthMemory::outstanding();
    unsigned nonzero = 0;
    for (unsigned block = 0; block < 1800; ++block) {
      if (block % 300 == 0) { MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1+block/300;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220*(1+block/300));event(e); }
      const int32_t* samples = render();
      assert(samples);
      for (unsigned frame = 0; frame < kBlockFrames; ++frame) nonzero += samples[frame * 2] != 0;
    }
    assert(nonzero > 10000);
    const uint32_t playingAllocations = allocationCount() - before;
    std::cout << name() << ": rendered >5 seconds, playing allocations=" << playingAllocations << '\n';
    assert(playingAllocations == 0);
    assert(SynthMemory::outstanding() == outstandingBefore);
    stop(); stop();
    assert(!ready() && !render16());
    assert(!EngineMemory::usedBytes() && !EngineMemory::allocationCount());
    assert(SynthMemory::outstanding() == baseline);
  }
  // Order is real DSP: applying volume modulation before a nonlinearity
  // differs from applying it afterward; rack edits preserve allocations.
  auto rackRender=[&](bool reverse){
    effectsForNextPrepare(0);assert(prepare(Sound::Physical));
    MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
    e={};e.kind=MusicalSpi::FxParameter;e.id=0;e.value=50000;event(e);
    e.id=1;e.value=65535;event(e);e.id=9;e.value=65535;event(e);
    for(unsigned step=0;step<16;++step){e={};e.kind=MusicalSpi::FxStep;e.id=step;e.value=step%2?12000:50000;event(e);}
    e={};e.kind=MusicalSpi::FxOrder;e.value=reverse?3+(1<<4):1+(3<<4);event(e);
    e={};e.kind=MusicalSpi::FxCommit;event(e);
    const auto allocations=allocationCount();for(unsigned b=0;b<12;++b)render16();
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    double sum=0;for(unsigned b=0;b<150;++b){auto* output=render();for(unsigned i=0;i<kBlockFrames*2;++i){double x=double(output[i])/2147483648.;sum+=x*x;assert(std::abs(x)<=.841);}}
    assert(allocationCount()==allocations && telemetry().rejected==0);stop();return sum;
  };
  double first=rackRender(false),second=rackRender(true);
  assert(std::abs(first-second)>.02*std::max(first,second));
  std::cout<<"Ordered FX energy: distortion/LFO="<<first<<", LFO/distortion="<<second<<std::endl;
  // Global rack routes act on the shared bus; expression
  // remains a source, and no per-voice route/source work is needed.
  for(unsigned source:{0u,1u,3u,4u}){const auto kernel=Sound::Physical;
    double energies[2]={};
    for(unsigned high=0;high<2;++high){effectsForNextPrepare(0);assert(prepare(kernel));const auto allocations=allocationCount();
      MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);e={};e.kind=MusicalSpi::FxParameter;e.id=20;e.value=0;event(e);
      e={};e.kind=MusicalSpi::FxRoutePair;e.id=11;e.velocity=source/2;
      e.value=source%2?0:65536;e.generation=source%2?131072:65536;event(e);
      e={};e.kind=MusicalSpi::FxOrder;e.value=5;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
      if(source<2){e={};e.kind=MusicalSpi::Tilt;e.value=source==0&&high?32767:0;e.pressure=32767+(source==1&&high?32767:0);event(e);}
      else{e={};e.kind=MusicalSpi::PerformanceInput;e.value=source==3&&high?32767:0;e.pressure=source==4&&high?65535:0;event(e);}
      for(unsigned b=0;b<60;++b)render16();e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.value=MusicalSpi::logHzForHz(220);e.velocity=100;event(e);
      for(unsigned b=0;b<80;++b){const auto* out=render();for(unsigned i=0;i<256;++i)energies[high]+=double(out[i])*out[i];}
      assert(telemetry().fxOrder==5&&allocationCount()==allocations&&!telemetry().rejected&&!telemetry().boundedSamples);stop();
    }
    assert(energies[1]>energies[0]*10);std::cout<<"Rack global source "<<source<<" high/low energy="<<energies[1]/energies[0]<<std::endl;
  }
  { // FX LFO has a shared free-running phase even with no voice routes.
    double energy[2]={};for(unsigned phase=0;phase<2;++phase){effectsForNextPrepare(0);assert(prepare(Sound::Physical));assert(!PhysicalModulation::any());
      MusicalSpi::Event e;e.kind=MusicalSpi::ModSetting;e.id=8;e.value=0;event(e);e.id=9;e.value=4*13107;event(e);e.id=11;e.value=phase?32768:0;event(e);
      e={};e.kind=MusicalSpi::FxBegin;event(e);e={};e.kind=MusicalSpi::FxParameter;e.id=20;e.value=32768;event(e);e={};e.kind=MusicalSpi::FxRoute;e.id=11;e.velocity=2;e.value=32768;event(e);e={};e.kind=MusicalSpi::FxOrder;e.value=5;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
      for(unsigned b=0;b<60;++b)render16();e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.value=MusicalSpi::logHzForHz(220);e.velocity=100;event(e);for(unsigned b=0;b<80;++b){const auto* output=render();for(unsigned i=0;i<256;++i)energy[phase]+=double(output[i])*output[i];}stop();
    }assert(energy[0]>energy[1]*10);
  }
  assert(MusicalSpi::validFxOrder(1+(2<<4)+(3<<8)+(4<<12)));
  assert(!MusicalSpi::validFxOrder(1+(1<<4)) && !MusicalSpi::validFxOrder(1+(2<<8)));
  { // Committing a rack sets how quickly held pressure moves the sound.
    assert(prepare(Sound::Physical));MusicalSpi::Event e;
    const auto smoothing=[&](uint16_t word){
      e={};e.kind=MusicalSpi::FxBegin;event(e);e={};e.kind=MusicalSpi::FxParameter;e.id=SynthFx::kPressureRow*SynthFx::kParameters+SynthFx::kPressureSmoothing;e.value=word;event(e);
      e={};e.kind=MusicalSpi::FxCommit;event(e);for(unsigned b=0;b<200;++b)render();return PressureStep::soundStep;};
    const float quick=PressureStep::coefficient(kBlockFrames);
    assert(std::abs(PressureStep::soundStep-quick)<1e-6f);
    assert(std::abs(smoothing(65535)-PressureStep::coefficient(kBlockFrames,44100,PressureStep::kSlowestSeconds))<1e-6f&&std::abs(smoothing(0)-quick)<1e-6f);
    stop();
  }
  for(unsigned order:{1u+(2u<<4)+(3u<<8)+(4u<<12),4u+(3u<<4)+(2u<<8)+(1u<<12)}) {
    assert(prepare(Sound::Physical));
    MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
    // Every control at its extreme, with the distortion's Output at unity: its
    // +18 dB is a deliberate level change, checked on its own below.
    for(unsigned id=0;id<20;++id){e={};e.kind=MusicalSpi::FxParameter;e.id=id;e.value=id==11?47:id==2?4:id==SynthFx::kDistortionOutput?SynthFx::kDistortionUnity:65535;event(e);}
    e={};e.kind=MusicalSpi::FxOrder;e.value=order;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
    for(unsigned id:{8u,16u,17u,21u,22u,23u,2u,12u,24u,25u,26u}){e={};e.kind=MusicalSpi::Parameter;e.id=id;e.value=65535;event(e);}
    for(unsigned id=0;id<8;++id){e={};e.kind=MusicalSpi::On;e.id=id+1;e.generation=1;e.velocity=110;e.value=MusicalSpi::logHzForMidi(id?33+12*(id-1):9);event(e);}
    const auto allocations=allocationCount();
    for(unsigned block=0;block<4500;++block){auto* output=render();for(unsigned i=0;i<kBlockFrames*2;++i)assert(std::abs(double(output[i])/2147483648.)<=.841);}
    assert(telemetry().fxOrder==order && telemetry().fxBlocks>4000 && allocationCount()==allocations && !telemetry().boundedSamples);
    for(float peak:telemetry().fxPeaks)assert(peak<4);
    stop();
  }
  // Global distortion characters remain distinct with a stable output ceiling.
  double characterEnergy[5]={};
  for(unsigned character=0;character<5;++character){
    assert(prepare(Sound::Physical));MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
    for(unsigned id=0;id<3;++id){e={};e.kind=MusicalSpi::FxParameter;e.id=id;e.value=id==0?52000:id==1?65535:character;event(e);}
    e={};e.kind=MusicalSpi::FxOrder;e.value=1;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);for(unsigned b=0;b<15;++b)render16();
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    for(unsigned b=0;b<150;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i){const double x=double(out[i])/2147483648.;assert(std::isfinite(x)&&std::abs(x)<=.841);characterEnergy[character]+=x*x;}}
    assert(characterEnergy[character]>1);stop();
  }
  for(unsigned character=1;character<5;++character)assert(std::abs(characterEnergy[character]-characterEnergy[0])>.001*characterEnergy[0]);
  // Distortion level. A stored Output of 0 (sounds saved before the control)
  // is unity; Output trims the distorted signal by 18 dB either way; and the
  // automatic trim keeps full Drive from being much louder than a little.
  {
    auto distorted=[&](unsigned drive,unsigned output){
      assert(prepare(Sound::Physical));MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
      for(unsigned id=0;id<4;++id){e={};e.kind=MusicalSpi::FxParameter;e.id=id;e.value=id==0?drive:id==1?65535:id==2?1:output;event(e);}
      // The level glides to a new setting like the rack's other values: let it arrive.
      e={};e.kind=MusicalSpi::FxOrder;e.value=1;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);for(unsigned b=0;b<120;++b)render16();
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
      for(unsigned b=0;b<150;++b)render();
      const float peak=telemetry().fxPeaks[0];stop();return peak;
    };
    const float legacy=distorted(40000,0),unity=distorted(40000,SynthFx::kDistortionUnity),quiet=distorted(40000,1),loud=distorted(40000,65535);
    assert(legacy>0&&std::fabs(legacy-unity)<1e-4f*unity);
    assert(std::fabs(loud/unity-8)<.05f&&std::fabs(unity/quiet-8)<.05f);
    // Hard clipping holds the shaped signal at full scale, so the peak is the trim itself.
    const float full=distorted(65535,SynthFx::kDistortionUnity);
    assert(std::fabs(unity-SynthFx::distortionTrim(40000/65535.f))<.02f&&std::fabs(full-SynthFx::distortionTrim(1))<.02f);
    assert(full<unity&&full>.35f&&SynthFx::distortionTrim(0)==1&&SynthFx::distortionDrive(1)==256);
    std::cout<<"Distortion clip peak: Drive 61% "<<unity<<", full "<<full<<", Output +18 dB "<<loud<<"\n";
  }
  // Body is shared before the rack, keeps wide precision, allocates no voice
  // buffers, and panic clears its ringing while retaining diagnostic counts.
  double bodyReference=0;
  for(unsigned amount : {0u,40000u,65535u}) {
    assert(prepare(Sound::Physical));
    MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
    for(unsigned p=0;p<4;++p){e.kind=MusicalSpi::FxParameter;e.id=16+p;e.value=p==0?amount:p==1?48000:p==2?50000:40000;event(e);}
    e={};e.kind=MusicalSpi::FxCommit;event(e);
    for(unsigned id=1;id<=8;++id){e={};e.kind=MusicalSpi::On;e.id=id;e.generation=90;e.velocity=100;e.value=MusicalSpi::logHzForHz(55*std::pow(2.,(id-1)/3.));event(e);}
    const auto allocated=allocationCount();double energy=0,peak=0;
    for(unsigned b=0;b<300;++b){auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i){const double v=double(out[i])/2147483648.;assert(std::isfinite(v)&&std::abs(v)<=.841);energy+=v*v;peak=std::max(peak,std::abs(v));}}
    if(!amount){bodyReference=energy;assert(!telemetry().bodyBlocks);}else{assert(telemetry().bodyBlocks>250&&telemetry().bodyPeak>0&&energy>bodyReference*.1);}
    std::cout<<"Body amount="<<amount<<" chord level_db="<<10*std::log10(energy/bodyReference)<<" peak="<<peak<<std::endl;
    assert(allocationCount()==allocated&&!telemetry().boundedSamples);panic();
    for(unsigned b=0;b<4;++b){auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i)assert(out[i]==0);}
    stop();
  }
  // The second bank runs independently and can modulate Pitch while a note sounds.
  {
    using namespace PhysicalPitch;
    assert(prepare(Sound::Physical));
    MusicalSpi::Event e;
    auto setting=[&](unsigned id,unsigned value){e={};e.kind=MusicalSpi::ModSetting;e.id=id;e.value=value;event(e);};
    setting(kSecondMod,0);
    setting(kSecondMod+1,0);
    setting(kSecondMod+2,32768);
    setting(kSecondPitch,65535);
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=18;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    for(unsigned i=0;i<16;++i)render();
    assert(PhysicalModel::pitchOffset(0)>.07f);
    const auto fixed=PhysicalModel::pitchOffset(0);
    setting(kSecondPitch+1,65535);
    float excursion=0;
    for(unsigned i=0;i<100;++i){
      render();excursion=std::max(excursion,std::abs(PhysicalModel::pitchOffset(0)-fixed));
    }
    assert(excursion>.06f);
    stop();
  }
  // A landing that arrives with its note-on, before the note's first block,
  // is where the note starts.
  {assert(prepare(Sound::Physical));MusicalSpi::Event e;
    e={};e.kind=MusicalSpi::ModSetting;e.id=PhysicalPitch::kRoutes+1;e.value=65535;event(e);  // Pressure onto Pitch.
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=7;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    assert(PhysicalModel::pitchOffset(0)==0);
    e={};e.kind=MusicalSpi::Pressure;e.id=1;e.generation=7;e.pressure=65535;event(e);
    const float landed=PhysicalModel::pitchOffset(0);assert(landed>.1f);
    for(unsigned b=0;b<8;++b){render();assert(std::abs(PhysicalModel::pitchOffset(0)-landed)<1e-4f);}
    stop();
  }
  // Pitch gestures remain independent of precise note identity and JI retunes.
  {const auto sound=Sound::Physical;
    assert(prepare(sound));MusicalSpi::Event e;
    auto setting=[&](unsigned id,unsigned value){e={};e.kind=MusicalSpi::ModSetting;e.id=id;e.value=value;event(e);};
    auto spring=[&](unsigned row,unsigned value,unsigned word){e={};e.kind=MusicalSpi::FxBegin;event(e);e={};e.kind=MusicalSpi::FxParameter;e.id=row*4+value;e.value=word;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);};
    // Mod Spring at full depth onto Pitch, with full Bounce.
    setting(PhysicalPitch::kRoutes+PhysicalPitch::kSpringSource,65535);spring(SynthFx::kSpringRow,SynthFx::kSpringBounce,65535);
    for(unsigned i=0;i<2;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=222;e.velocity=100;e.value=MusicalSpi::logHzForHz(220+i*110);event(e);}
    // Past the 50 ms strike window, a press is a gesture rather than the reference.
    for(unsigned b=0;b<24;++b)render();const float tuned=PhysicalModel::voice(0).pitch;const auto allocations=allocationCount();
    e={};e.kind=MusicalSpi::Pressure;e.id=1;e.generation=222;e.pressure=65535;event(e);
    float peak=0;for(unsigned b=0;b<32;++b){render();peak=std::max(peak,PhysicalModel::pitchOffset(0));assert(PhysicalModel::pitchOffset(1)==0);}
    assert(peak>.16f&&peak<.30f&&PhysicalModel::voice(0).pitch==tuned);
    e={};e.kind=MusicalSpi::Retune;e.id=1;e.generation=222;e.value=MusicalSpi::logHzForHz(220.003);event(e);
    for(unsigned b=0;b<1100;++b)render();assert(std::abs(PhysicalModel::pitchOffset(0))<1e-5f);
    assert(std::abs(PhysicalModel::voice(0).pitch-(float(double(e.value)/MusicalSpi::kPitchScale)-MusicalSpi::kLog2A4Hz))<1e-6f);
    {
     // Dynamic JI: a retune with a glide time slides from where it sounds.
     const int32_t home=e.value;
     e.value=MusicalSpi::logHzForHz(220.003*std::exp2(1./12));e.pressure=200;event(e);
     assert(std::abs(PhysicalModel::glideOffset(0)+1.f/12)<1e-4f);
     for(unsigned b=0;b<36;++b)render();assert(PhysicalModel::glideOffset(0)<-.03f&&PhysicalModel::glideOffset(0)>-.06f);
     for(unsigned b=0;b<40;++b)render();assert(PhysicalModel::glideOffset(0)==0);
     e.value=home;e.pressure=0;event(e);assert(PhysicalModel::glideOffset(0)==0);
     // A released note's tail still takes retunes.
     e={};e.kind=MusicalSpi::Off;e.id=2;e.generation=222;event(e);render();
     const auto rejected=telemetry().rejected;
     e={};e.kind=MusicalSpi::Retune;e.id=2;e.generation=222;e.value=MusicalSpi::logHzForHz(331);event(e);
     // Admission alternates workers, so find the slot that sounds the tail.
     const float want=float(std::log2(331.))-MusicalSpi::kLog2A4Hz;bool retuned=false;
     for(unsigned slot=0;slot<8;++slot)retuned|=std::abs(PhysicalModel::voice(slot).pitch-want)<1e-5f;
     assert(telemetry().rejected==rejected&&retuned);
     // Play the second note again, past its strike window, for the tests below.
     e={};e.kind=MusicalSpi::On;e.id=2;e.generation=223;e.velocity=100;e.value=MusicalSpi::logHzForHz(330);event(e);
     for(unsigned b=0;b<24;++b)render();
     e={};e.kind=MusicalSpi::Retune;e.id=1;e.generation=222;e.value=home;
    }
    e={};e.kind=MusicalSpi::Pressure;e.id=1;e.generation=222;e.pressure=0;event(e);
    float low=0;for(unsigned b=0;b<32;++b){render();low=std::min(low,PhysicalModel::pitchOffset(0));}assert(low<-.02f);
    // Rock is global: one event kicks every held note; Pressure no longer moves it.
    for(unsigned b=0;b<1100;++b)render();spring(SynthFx::kSpringRow,SynthFx::kSpringInput,ModSpring::Rock);for(unsigned b=0;b<12;++b)render();
    e={};e.kind=MusicalSpi::Rock;e.value=20000;event(e);
    float kick[PhysicalModel::kObjects]={};unsigned kicked=0;for(unsigned b=0;b<24;++b){render();for(unsigned v=0;v<PhysicalModel::kObjects;++v)kick[v]=std::max(kick[v],PhysicalModel::pitchOffset(v));}
    for(unsigned v=0;v<PhysicalModel::kObjects;++v)kicked+=kick[v]>.02f;assert(kicked==2);e.value=0;event(e);
    e={};e.kind=MusicalSpi::Pressure;e.id=1;e.generation=222;e.pressure=65535;event(e);
    for(unsigned b=0;b<1100;++b)render();assert(std::abs(PhysicalModel::pitchOffset(0))<1e-5f&&PhysicalModel::voice(0).pitch==PhysicalModel::voice(0).pitch);
    spring(SynthFx::kSpringRow,SynthFx::kSpringInput,ModSpring::Pressure);
    // The Pitch knob alone is a fixed offset, and Mod Spring reaches other
    // parameters through the same settings block.
    setting(PhysicalPitch::kRoutes+PhysicalPitch::kSpringSource,PhysicalPitch::kNeutral);setting(PhysicalPitch::kPitch,65535);
    for(unsigned b=0;b<8;++b)render();assert(std::abs(PhysicalModel::pitchOffset(0)-PhysicalPitch::kCents/1200)<1e-6f&&PhysicalModel::springValue(0)==0);
    setting(PhysicalPitch::kCoarse,36);
    for(unsigned b=0;b<8;++b)render();
    assert(std::abs(PhysicalModel::pitchOffset(0)-1.f-PhysicalPitch::kCents/1200)<1e-6f);
    setting(PhysicalPitch::kCoarseRoutes,PhysicalPitch::kNeutral+8192);
    for(unsigned b=0;b<8;++b)render();
    assert(PhysicalModel::pitchOffset(0)>1.f+PhysicalPitch::kCents/1200);
    setting(PhysicalPitch::kCoarseRoutes,PhysicalPitch::kNeutral);
    // Tracking follows the tuned note before Coarse, Pitch and modulation.
    setting(PhysicalPitch::kPitch,PhysicalPitch::kNeutral);
    setting(PhysicalPitch::kKeyRoutes+PhysicalModulation::kPitchRow,65535);
    for(unsigned b=0;b<8;++b)render();
    const float tracking=WavetableSynth::keyTracking(PhysicalModel::voice(0).pitch);
    assert(std::abs(PhysicalModel::pitchOffset(0)-1.f-tracking*PhysicalPitch::kCents/1200)<.0001f);
    setting(PhysicalPitch::kCoarse,24);
    setting(PhysicalPitch::kKeyRoutes+PhysicalModulation::kPitchRow,PhysicalPitch::kNeutral);
    setting(PhysicalPitch::kPitch,PhysicalPitch::kNeutral);setting(PhysicalPitch::kSpringRoutes+MusicalSpi::Hardness,65535);
    e={};e.kind=MusicalSpi::On;e.id=3;e.generation=223;e.velocity=100;e.value=MusicalSpi::logHzForHz(330);event(e);
    for(unsigned b=0;b<24;++b)render();e={};e.kind=MusicalSpi::Pressure;e.id=3;e.generation=223;e.pressure=65535;event(e);
    float swing=0;for(unsigned b=0;b<40;++b){render();for(unsigned v=0;v<PhysicalModel::kObjects;++v){swing=std::max(swing,PhysicalModel::springValue(v));assert(PhysicalModel::pitchOffset(v)==0);}}assert(swing>.1f);
    setting(PhysicalPitch::kSpringRoutes+MusicalSpi::Hardness,PhysicalPitch::kNeutral);
    assert(allocationCount()==allocations&&!telemetry().boundedSamples);panic();for(unsigned b=0;b<8;++b)render();stop();
  }
  // Undo an order while its fade is pending: the newest complete rack wins.
  assert(prepare(Sound::Physical));
  for(unsigned order:{4u,0u}){MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);e.kind=MusicalSpi::FxOrder;e.value=order;event(e);e.kind=MusicalSpi::FxCommit;e.value=0;event(e);}
  for(unsigned block=0;block<20;++block)render16();assert(telemetry().fxOrder==0);stop();
  // Steals fade the sounding string out first (VoiceSteal), and the new note
  // takes the slot at the next block. A release that arrives meanwhile waits too.
  {assert(prepare(Sound::Physical));MusicalSpi::Event e;
    const auto play=[&](unsigned id,double hz){e={};e.kind=MusicalSpi::On;e.id=id;e.generation=300;e.velocity=110;e.value=MusicalSpi::logHzForHz(hz);event(e);};
    const auto release=[&](unsigned id){e={};e.kind=MusicalSpi::Off;e.id=id;e.generation=300;event(e);};
    const auto started=[&](double hz){const float target=float(std::log2(hz/440.));for(unsigned i=0;i<PhysicalModel::kObjects;++i)if(std::abs(PhysicalModel::voice(i).pitch-target)<1e-4f)return true;return false;};
    std::vector<float> left;const auto take=[&](){const auto* out=render();for(unsigned i=0;i<kBlockFrames;++i)left.push_back(float(out[2*i])/2147483648.f);};
    const auto maxStep=[&](size_t from){float s=0;for(size_t i=from+1;i<left.size();++i)s=std::max(s,std::abs(left[i]-left[i-1]));return s;};
    for(unsigned i=0;i<8;++i)play(i+1,110*std::pow(2.,i/5.));
    for(unsigned b=0;b<10;++b)render();
    for(unsigned i=0;i<8;++i)release(i+1);
    play(9,600);play(10,700);for(unsigned b=0;b<6;++b)take();
    const float before=maxStep(left.size()-4*kBlockFrames);const size_t mark=left.size();
    const auto steals=telemetry().steals;
    play(11,1234);assert(telemetry().steals==steals+1&&heldVoices()==3&&!started(1234));
    take();assert(!started(1234));take();assert(started(1234));
take();assert(maxStep(mark)<1.5f*before);  // The limiter's block delay included.  // The limiter's block delay included.
    play(12,1500);release(12);assert(heldVoices()==3);take();take();assert(started(1500)&&heldVoices()==3);
    panic();for(unsigned b=0;b<8;++b)render();stop();
  }
  // The fade itself, in the real stereo mixer: a constant string output falls
  // along a smoothstep to silence over 66 frames (a strike's 1.5 ms).
  {assert(prepare(Sound::Physical));
    constexpr unsigned N=kBlockFrames;
    PhysicalModel::pitch(0,0);PhysicalModel::noteOn(0,.2f);PhysicalModel::renderForTest(0);
    float left[N];std::fill(left,left+N,.3f);
    const float* bus=PhysicalModel::mixForTest(0,left);
    const float full=bus[N-1];assert(full>.1f);
    assert(PhysicalModel::attackSeconds()==0);
    PhysicalModel::stealFade(0,66);assert(!PhysicalModel::stealFinished(0));
    bus=PhysicalModel::mixForTest(0,left);
    assert(std::abs(bus[0]-full)<.01f);
    for(unsigned i=1;i<N;++i)assert(std::abs(bus[i]-bus[i-1])<full/20);
    for(unsigned i=65;i<N;++i)assert(bus[i]==0);
    assert(PhysicalModel::stealFinished(0));
    panic();stop();
  }
  // A discrete attack is captured by the next strike. A changed selector
  // cannot reshape an active pulse, cancel the second tap or swap images.
  {
    using namespace MusicalSpi;
    auto attack=[](unsigned mode,bool change){
      effectsForNextPrepare(0);assert(prepare(Sound::Physical));
      auto select=[](unsigned value){
        Event e{};e.kind=Parameter;e.id=ExcitationMode;e.value=value;event(e);
      };
      select(mode);
      const auto allocated=allocationCount();
      Event e{};e.kind=On;e.id=1;e.generation=91;e.velocity=110;e.value=logHzForHz(220);event(e);
      std::vector<double> samples;
      for(unsigned b=0;b<150;++b){
        if(change&&b==1)select(0);
        const auto* out=render();
        for(unsigned i=0;i<kBlockFrames;++i)samples.push_back(double(out[2*i])/2147483648.);
      }
      assert(allocationCount()==allocated&&!telemetry().boundedSamples&&!telemetry().rejected);
      stop();return samples;
    };
    std::vector<std::vector<double>> attacks{attack(0,false)};
    assert(attack(32767,false)==attacks.front());
    for(auto mode:{kFelt,kDoubleStrike,kScrape,kPluck}){
      auto samples=attack(mode,false);
      assert(samples==attack(mode,true));
      checkPitch(samples,220,3);
      for(const auto& previous:attacks){
        double diff=0,energy=0;
        for(unsigned i=0;i<2205;++i){diff+=std::pow(previous[i]-samples[i],2);energy+=previous[i]*previous[i];}
        std::cout<<"Exciter "<<mode<<" relative difference "<<diff/energy<<std::endl;
        assert(energy>0 && diff>.001*energy);
      }
      attacks.push_back(samples);
    }
  }
  // Feedback follows the horizontal gesture, including a modulated
  // target. Test fresh notes so release smoothing cannot mask the onset.
  for(auto kind:{StringTools::Reed,StringTools::Jet,StringTools::Ebow}){
    auto mixAt=[kind](float x){
      StringTools::Motion motion{};
      StringTools::Sustained source{};
      source.prepare(kind,motion,1,.6f,x,220,200,1);
      source.step(kind,motion,0,0,.5f);
      return motion.mix;
    };
    assert(mixAt(0)==0 && mixAt(.4f)==0);
    assert(mixAt(.41f)>0 && mixAt(.41f)<mixAt(.7f));
    assert(mixAt(.7f)<mixAt(1) && mixAt(1)>.999f);
  }
  // Plectrum travels once per note. Brush responds to density throughout
  // the note. Both share the Natural image and leave the original bow intact.
  {
    using namespace MusicalSpi;
    auto contact=[](unsigned mode,unsigned speed,bool move,bool general=false){
      effectsForNextPrepare(0);assert(prepare(Sound::Physical));
      auto param=[](unsigned id,int value){Event e{};e.kind=Parameter;e.id=id;e.value=value;event(e);};
      param(ExcitationMode,mode);param(BowForce,39321);param(BowSpeed,speed);
      // Zero-rate marbles must leave sustained excitation unchanged.
      if(general){param(ContactMode,65535);param(MarbleRate,0);}
      Event e{};e.kind=On;e.id=1;e.generation=91;e.velocity=100;e.value=logHzForHz(220);event(e);
      const auto allocated=allocationCount();
      std::vector<double> samples;
      double energy=0;
      for(unsigned b=0;b<250;++b){
        if(move&&b==100)param(BowSpeed,65535);
        if(b==215){e.kind=Off;event(e);}
        const auto* out=render();
        for(unsigned i=0;i<kBlockFrames;++i){
          const double v=double(out[2*i])/2147483648.;
          energy+=v*v;samples.push_back(v);
        }
      }
      assert(energy>.01 && allocationCount()==allocated && !telemetry().boundedSamples && !telemetry().rejected);
      stop();return samples;
    };
    const auto pick=contact(kPlectrum,32768,false);
    assert(pick==contact(kPlectrum,32768,true));
    assert(pick!=contact(kPlectrum,7000,false));
    const auto brush=contact(kBrush,32768,false);
    assert(brush!=pick && brush!=contact(kBrush,32768,true));
    for(unsigned type:{kTremolo,kReed,kJet,kEbow}){
      const auto a=contact(type,32768,false);
      assert(a!=pick && a!=brush && a!=contact(type,32768,true));
      assert(a==contact(type,32768,false,true));
      assert(contact(type,32768,true)==contact(type,32768,true,true));
    }
    assert(contact(kPlectrum-1,32768,false)==contact(32768,32768,false));
    assert(contact(kBrush+1,32768,false)==contact(32768,32768,false));
  }
  // Isolate the contribution of each string selector at a fixed pitch.
  // Inactive Touch and Coupling must leave the original samples intact.
  {
    auto listen=[](unsigned node,unsigned touch,unsigned partner,unsigned coupling,unsigned pickup,unsigned surface=0,unsigned tune=2400,unsigned route=9,unsigned position=0,bool moving=false,unsigned fine=32768,bool vibrato=false){
      assert(prepare(Sound::Physical));
      MusicalSpi::Event e;
      e.kind=MusicalSpi::ModSetting;
      e.id=PhysicalPitch::kTouchNode;e.value=node;event(e);
      e.id=PhysicalPitch::extension(PhysicalPitch::Sweep);e.value=position;event(e);
      if(moving){++e.id;e.value=52000;event(e);} // Velocity to Position
      e.id=PhysicalPitch::kPartner;e.value=partner;event(e);
      e.id=PhysicalPitch::extension(PhysicalPitch::PairPitch);e.value=fine;event(e);
      if(vibrato){e.id+=7;e.value=35000;event(e);} // LFO 1 to Pair pitch
      e.id=PhysicalPitch::kPickup;e.value=pickup;event(e);
      e.id=PhysicalPitch::kSurface;e.value=surface;event(e);
      e.id=PhysicalPitch::kPartnerTune;e.value=tune;event(e);
      if(route<9){
        if(route>=4&&route<8){
          e.kind=MusicalSpi::FxBegin;event(e);
          for(unsigned i=0;i<4;++i){e.kind=MusicalSpi::FxParameter;e.id=16+i;e.value=32768;event(e);}
          e={};e.kind=MusicalSpi::FxCommit;event(e);
        }
        e={};e.kind=MusicalSpi::ModSetting;e.id=PhysicalPitch::detailStart(route)+(route<4||route==8?0:11);e.value=52000;event(e);
      }
      e.kind=MusicalSpi::Parameter;
      e.id=MusicalSpi::Preparation;e.value=touch;event(e);
      e.id=MusicalSpi::PreparationPosition;e.value=coupling;event(e);
      e.id=MusicalSpi::Stiffness;e.value=65100;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=90;e.velocity=98;
      e.value=MusicalSpi::logHzForHz(220);event(e);
      const auto allocated=allocationCount();
      std::vector<int16_t> samples;
      for(unsigned b=0;b<100;++b){
        const auto* out=render16();
        samples.insert(samples.end(),out,out+2*kBlockFrames);
      }
      assert(allocationCount()==allocated&&!telemetry().boundedSamples&&!telemetry().rejected);
      stop();return samples;
    };
    const auto dry=listen(0,0,0,0,0);
    assert(dry==listen(2,0,0,65535,0));
    assert(dry==listen(1,0,3,0,0));
    const auto fifth=listen(0,0,2,44000,0);
    assert(fifth==listen(0,0,289,44000,0));
    auto pairPitch=[&](unsigned fine,bool vibrato=false,unsigned mode=289){
      return listen(0,0,mode,44000,0,0,2400,9,0,false,fine,vibrato);
    };
    assert(fifth==pairPitch(32768));
    assert(fifth!=pairPitch(32768,true));
    assert(dry==pairPitch(65535,true,0));
    assert(pairPitch(65535)==listen(0,0,289,44000,0,0,2600));
    assert(pairPitch(0)==listen(0,0,289,44000,0,0,2200));
    assert(fifth!=listen(0,0,323,44000,0));
    // String's Offset and Fine move both strings, or only the main one. Hear
    // the partner by itself: Balance fully right, fed by the exciter.
    auto pairOf220=[&](bool alone,unsigned offset,unsigned fine=32768,bool vibrato=false,unsigned partnerFine=32768){
      assert(prepare(Sound::Physical));
      const auto set=[](unsigned id,unsigned value){MusicalSpi::Event e;e.kind=MusicalSpi::ModSetting;e.id=id;e.value=value;event(e);};
      set(PhysicalPitch::kPartner,289);set(PhysicalPitch::kPartnerMix,100);
      set(PhysicalPitch::extension(PhysicalPitch::PairFeed),60000);
      set(PhysicalPitch::extension(PhysicalPitch::PairPitch),partnerFine);
      set(PhysicalPitch::kPartnerAlone,alone);
      set(PhysicalPitch::kCoarse,offset);set(PhysicalPitch::kPitch,fine);
      if(vibrato)set(PhysicalPitch::kCoarseRoutes+6,45000);  // LFO 1 to String Offset
      MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::PreparationPosition;event(e);  // Coupling pulls close strings apart.
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=90;e.velocity=98;e.value=MusicalSpi::logHzForHz(220);event(e);
      std::vector<double> samples;
      for(unsigned b=0;b<150;++b){const auto* out=render();if(b>=10)for(unsigned i=0;i<kBlockFrames;++i)samples.push_back(double(out[2*i])/2147483648.);}
      assert(!telemetry().boundedSamples&&!telemetry().rejected);stop();return samples;
    };
    assert(pairOf220(false,24)==pairOf220(true,24));
    checkPitch(pairOf220(false,29),330*std::pow(2.,5/12.),4);
    checkPitch(pairOf220(true,29),330,4);
    checkPitch(pairOf220(true,0,0),330,4);
    checkPitch(pairOf220(true,24,32768,true),330,4);
    checkPitch(pairOf220(true,29,32768,false,65535),330*std::pow(2.,200/1200.),4);
    // A moving main string leaves a partner on its own pitch at one length.
    assert(pairOf220(true,24,32768,true)!=pairOf220(false,24,32768,true));
    // Felt muffles the string without pulling it flat: high or low, struck or
    // bowed, and however quiet the note has become.
    auto feltNote=[&](unsigned exciter,unsigned felt,double hz){
      assert(prepare(Sound::Physical));
      MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::ExcitationMode;e.value=exciter;event(e);
      e={};e.kind=MusicalSpi::ModSetting;e.id=PhysicalPitch::kSurface;e.value=100+felt;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=91;e.velocity=100;e.value=MusicalSpi::logHzForHz(hz);event(e);
      std::vector<double> samples;
      for(unsigned b=0;b<90;++b){const auto* out=render();if(b>=15)for(unsigned i=0;i<kBlockFrames;++i)samples.push_back(double(out[2*i])/2147483648.);}
      assert(!telemetry().boundedSamples);stop();return samples;
    };
    for(unsigned felt:{15u,50u,100u})for(double hz:{110.,440.})checkPitch(feltNote(0,felt,hz),hz,2);
    for(double hz:{110.,440.,880.})checkPitch(feltNote(32768,100,hz),hz,8);
    // Letting go changes how fast the string fades, not its shape: nothing
    // above the note's own partials jumps out.
    auto releaseClick=[&](unsigned exciter){
      assert(prepare(Sound::Physical));
      MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::ExcitationMode;e.value=exciter;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=92;e.velocity=100;e.value=MusicalSpi::logHzForHz(110);event(e);
      std::vector<double> x;
      for(unsigned b=0;b<260;++b){
        if(b==240){e.kind=MusicalSpi::Off;e.velocity=0;event(e);}
        const auto* out=render();for(unsigned i=0;i<kBlockFrames;++i)x.push_back(double(out[2*i])/2147483648.);
      }
      stop();
      // Two high-passes at 2.5 kHz, where a click stands clear of the note.
      for(unsigned pass=0;pass<2;++pass){
        const double w=2*M_PI*2500/kSampleRate,c=std::cos(w),alpha=std::sin(w)/std::sqrt(2.),a0=1+alpha;
        double x1=0,x2=0,y1=0,y2=0;
        for(auto& v:x){const double in=v,out=((1+c)/2*(in-2*x1+x2)+2*c*y1-(1-alpha)*y2)/a0;x2=x1;x1=in;y2=y1;y1=out;v=out;}
      }
      double held=0,after=0;const unsigned key=240*kBlockFrames;
      for(unsigned i=key-2000;i<x.size();++i)(i<key?held:after)=std::max(i<key?held:after,std::abs(x[i]));
      std::cout<<"Release click ratio "<<exciter<<": "<<after/held<<std::endl;return after/held;
    };
    for(unsigned exciter:{0u,unsigned(MusicalSpi::kReed),unsigned(MusicalSpi::kEbow)})assert(releaseClick(exciter)<2);
    // Pan moves the strings apart. Fully right, the partner's fifth is only
    // on the right and the main string only on the left, whatever the Width.
    auto panned=[&](unsigned pan,unsigned width,unsigned partner=289,unsigned balance=50,unsigned volume=21845,unsigned depth=32768,unsigned source=0){
      assert(prepare(Sound::Physical));
      MusicalSpi::Event e;e.kind=MusicalSpi::ModSetting;
      e.id=PhysicalPitch::kPartner;e.value=partner;event(e);
      e.id=PhysicalPitch::extension(PhysicalPitch::PairFeed);e.value=60000;event(e);
      e.id=PhysicalPitch::kPartnerPan;e.value=pan;event(e);
      e.id=PhysicalPitch::kPartnerPan+1+source;e.value=depth;event(e);
      e.id=PhysicalPitch::kPartnerMix;e.value=balance;event(e);
      e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::PreparationPosition;e.value=0;event(e);
      e.id=MusicalSpi::StereoWidth;e.value=width;event(e);
      e.id=MusicalSpi::OutputLevel;e.value=volume;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=93;e.velocity=98;e.value=MusicalSpi::logHzForHz(220);event(e);
      std::vector<int32_t> x;for(unsigned b=0;b<150;++b){const auto* out=render();x.insert(x.end(),out,out+2*kBlockFrames);}
      assert(!telemetry().boundedSamples&&!telemetry().rejected);stop();return x;
    };
    const auto tone=[&](const std::vector<int32_t>& x,unsigned side,double hz){
      double real=0,imaginary=0;const unsigned from=20*kBlockFrames,count=120*kBlockFrames;
      for(unsigned i=0;i<count;++i){const double w=.5-.5*std::cos(2*M_PI*i/(count-1)),phase=2*M_PI*hz*i/kSampleRate,v=x[2*(from+i)+side];real+=v*w*std::cos(phase);imaginary+=v*w*std::sin(phase);}
      return std::hypot(real,imaginary);
    };
    for(unsigned width:{0u,65535u}){
      const auto right=panned(200,width),left=panned(0,width);
      std::cout<<"Pan separation "<<tone(right,0,220)/tone(right,1,220)<<" "<<tone(right,1,330)/tone(right,0,330)<<std::endl;
      assert(tone(right,0,220)>30*tone(right,1,220)&&tone(right,1,330)>30*tone(right,0,330));
      assert(tone(left,1,220)>30*tone(left,0,220)&&tone(left,0,330)>30*tone(left,1,330));
    }
    assert(panned(200,32768,0)==panned(100,32768,0));  // No partner, no pan.
    // Connections move Pan from where its knob is, and stop at either side.
    {const auto right=panned(150,32768,289,50,21845,65535),left=panned(50,32768,289,50,21845,0);
     std::cout<<"Pan by velocity "<<tone(right,0,220)/tone(right,1,220)<<" "<<tone(left,1,220)/tone(left,0,220)<<std::endl;
     assert(tone(right,0,220)>30*tone(right,1,220)&&tone(right,1,330)>30*tone(right,0,330));
     assert(tone(left,1,220)>30*tone(left,0,220)&&tone(left,0,330)>30*tone(left,1,330));
     const auto part=panned(100,32768,289,50,21845,45000);  // Partway, both sides still hear String.
     assert(tone(part,0,220)>1.2*tone(part,1,220)&&tone(part,0,220)<10*tone(part,1,220));
     assert(panned(100,32768,0,50,21845,65535)==panned(100,32768,0));}
    // Partner Width spreads the partner alone, evenly, and about as loud. With
    // the main string's own Width at 0, that string stays in the center.
    struct Spread{unsigned width=0,stringWidth=0,balance=100,pickup=0,partner=289,pan=100,depth=32768,source=0,vibrato=32768;};
    auto spread=[&](const Spread& c){
      assert(prepare(Sound::Physical));
      const auto set=[](MusicalSpi::Kind kind,unsigned id,unsigned value){MusicalSpi::Event e;e.kind=kind;e.id=id;e.value=value;event(e);};
      using namespace PhysicalPitch;
      const auto mod=[&](unsigned id,unsigned value){set(MusicalSpi::ModSetting,id,value);};
      mod(kPartner,c.partner);mod(kPartnerMix,c.balance);mod(kPickup,c.pickup);mod(kPartnerPan,c.pan);
      mod(extension(PairFeed),60000);mod(extension(PairWidth),c.width);
      mod(extension(PairWidth)+1+c.source,c.depth);mod(extension(PairPitch)+1+5,c.vibrato);
      set(MusicalSpi::Parameter,MusicalSpi::PreparationPosition,0);
      set(MusicalSpi::Parameter,MusicalSpi::StereoWidth,c.stringWidth);
      set(MusicalSpi::Parameter,MusicalSpi::OutputLevel,0);
      MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=94;e.velocity=98;e.value=MusicalSpi::logHzForHz(220);event(e);
      std::vector<int32_t> x;for(unsigned b=0;b<150;++b){const auto* out=render();x.insert(x.end(),out,out+2*kBlockFrames);}
      assert(!telemetry().boundedSamples&&!telemetry().rejected);stop();return x;
    };
    const auto balance=[](const std::vector<int32_t>& x){
      double l=0,r=0,lr=0;for(unsigned i=0;i<x.size();i+=2){const double a=x[i],b=x[i+1];l+=a*a;r+=b*b;lr+=a*b;}
      return std::array<double,3>{10*std::log10(l/r),lr/std::sqrt(l*r),10*std::log10(l+r)};
    };
    {const auto narrow=balance(spread({})),half=balance(spread({32768})),full=balance(spread({65535}));
     std::cout<<"Partner Width: lean "<<full[0]<<" dB, likeness "<<narrow[1]<<" "<<half[1]<<" "<<full[1]<<", level "<<full[2]-narrow[2]<<" dB"<<std::endl;
     assert(narrow[1]>.999999&&half[1]<.8&&full[1]<.3&&std::abs(full[0])<1&&std::abs(half[2]-narrow[2])<1.5&&std::abs(full[2]-narrow[2])<1.5);
     const auto both=spread({65535,0,50});
     assert(std::abs(tone(both,0,220)/tone(both,1,220)-1)<.02);
     // A single string has nothing to spread, however the sound is connected.
     assert(spread({65535,32768,50,0,0,100,65535})==spread({0,32768,50,0,0}));
     assert(tone(spread({65535,0,50,0,289,200}),1,330)>30*tone(spread({65535,0,50,0,289,200}),0,330));
     // Velocity opens it from closed, and closes it from open.
     assert(balance(spread({0,0,100,0,289,100,65535}))[1]<half[1]);
     assert(balance(spread({65535,0,100,0,289,100,0}))[1]>half[1]);
     for(unsigned pickup:{1u,2u,3u})assert(balance(spread({65535,0,100,pickup}))[1]<.8);
     // LFO 1 on Partner's pitch, then on Width: the taps glide with no steps
     // beyond those the same note makes at one point. The strike is left out.
     const auto step=[](const std::vector<int32_t>& x){double most=0;for(unsigned i=60*kBlockFrames;i<x.size();++i)most=std::max(most,std::abs(double(x[i])-2.*x[i-2]+x[i-4]));return most;};
     const double still=step(spread({})),glide=step(spread({0,0,100,0,289,100,32768,0,45000})),
         vibrato=step(spread({65535,0,100,0,289,100,32768,0,45000})),moving=step(spread({32768,0,100,0,289,100,60000,5}));
     std::cout<<"Partner Width steps "<<vibrato/glide<<" "<<moving/still<<std::endl;
     assert(vibrato<1.4*glide&&moving<1.4*still);}
    // Past the middle of Balance the partner rises to +10 dB while String fades
    // out. Quiet enough to stay clear of the limiter.
    const auto partner=[&](unsigned balance){return tone(panned(200,32768,289,balance,0),1,330);};
    const double level=partner(50);
    std::cout<<"Partner at balance 25, 75, 100: "<<partner(25)/level<<" "<<partner(75)/level<<" "<<partner(100)/level<<std::endl;
    assert(std::abs(partner(25)/level-.5)<.01&&std::abs(partner(75)/level-1.84)<.03&&std::abs(partner(100)/level-3.162)<.04);
    assert(tone(panned(200,32768,289,100,0),0,220)<1e-3*level);
    // Velocity on each voice row, shared LFO 2 on each body row.
    std::vector<std::vector<int16_t>> moved;
    for(unsigned row=0;row<9;++row){
      const auto wave=listen(0,0,289,44000,0,0,2400,row);
      assert(wave!=fifth);
      for(const auto& previous:moved)assert(wave!=previous);
      moved.push_back(wave);
    }
    std::vector<std::vector<int16_t>> sounds{dry};
    for(unsigned i=1;i<=3;++i){
      sounds.push_back(listen(i-1,48000,0,0,0));
      sounds.push_back(listen(0,0,i,44000,0));
      sounds.push_back(listen(0,0,0,0,i));
    }
    sounds.push_back(listen(2,45000,2,44000,2));
    for(unsigned surface:{85u,170u})sounds.push_back(listen(0,0,0,0,0,surface));
    for(unsigned tune:{0u,2411u,4800u})sounds.push_back(listen(7,44000,4,50000,0,0,tune));
    for(unsigned node=3;node<=6;++node)sounds.push_back(listen(node,48000,0,0,0));
    auto sweep=[&](unsigned strength,unsigned position,bool moving=false){
      return listen(7,strength,0,0,0,0,2400,9,position,moving);
    };
    for(unsigned strength:{9000u,48000u}){
      assert(sweep(strength,0)==listen(0,strength,0,0,0));
      assert(sweep(strength,65535)==listen(6,strength,0,0,0));
      assert(sweep(strength,0,true)!=sweep(strength,0));
    }
    assert(dry==sweep(0,26000,true));
    // A saved fraction ignores the stored Position but follows its connections.
    assert(listen(2,48000,0,0,0)==listen(2,48000,0,0,0,0,2400,9,36000));
    assert(listen(2,48000,0,0,0)!=listen(2,48000,0,0,0,0,2400,9,36000,true));
    // Sync's fraction buttons write the matching Position.
    for(unsigned node=0;node<=6;++node)
      assert(listen(node,48000,0,0,0)==sweep(48000,(node*65535+3)/6));
    sounds.push_back(sweep(48000,26000));
    for(unsigned i=1;i<sounds.size();++i)for(unsigned j=0;j<i;++j){
      double delta=0;
      for(unsigned k=0;k<dry.size();++k)delta+=std::abs(sounds[i][k]-sounds[j][k]);
      assert(delta>dry.size());
    }
  }
  // Correlated string irregularity changes the waveform; zero retains tuning.
  {const auto kernel=Sound::Physical;
    std::vector<double> normal;
    for(unsigned shape=0;shape<4;++shape) {
      assert(prepare(kernel));
      MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::Irregularity;e.value=shape*21845;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=91;e.velocity=110;e.value=MusicalSpi::logHzForHz(220);event(e);
      const auto allocated=allocationCount();std::vector<double> samples;
      for(unsigned b=0;b<150;++b){auto* out=render();for(unsigned i=0;i<kBlockFrames;++i)samples.push_back(double(out[2*i])/2147483648.);}
      if(!shape)normal=samples;
      else {double difference=0;for(unsigned i=0;i<samples.size();++i)difference+=std::pow(samples[i]-normal[i],2);assert(difference>.00001);}
      if(!shape)checkPitch(samples,220,3);assert(allocationCount()==allocated&&!telemetry().boundedSamples);stop();
    }
    assert(prepare(kernel));
    MusicalSpi::Event e;e.kind=MusicalSpi::Route;e.id=MusicalSpi::Preparation;e.velocity=1;e.value=65536;event(e);
    for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=92;e.velocity=127;e.value=MusicalSpi::logHzForHz(27.5f*std::pow(2.f,float(i)));event(e);}
    const auto allocated=allocationCount();
    for(unsigned b=0;b<300;++b){for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::Pressure;e.id=i+1;e.generation=92;e.pressure=b%40<20?65535:0;event(e);}auto* out=render();for(unsigned i=0;i<2*kBlockFrames;++i)assert(std::abs(double(out[i])/2147483648.)<=.841);}
    assert(allocationCount()==allocated&&!telemetry().boundedSamples&&!telemetry().rejected);stop();
  }
  // Internal drive must alter the feedback waveform, remain bounded through
  // modulation and extreme pitches, and preserve modest-setting pitch accuracy.
  {const auto kernel=Sound::Physical;
    // The retired behavior wire value must also use Original saturation.
    for(unsigned behavior=0;behavior<2;++behavior)for(unsigned character=0;character<3;++character) {
    std::vector<double> clean;
    for(unsigned amount : {0u,16384u,65535u}) {
      assert(prepare(kernel));
      MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::PreparationPosition;e.value=behavior?65535:0;event(e);e.id=MusicalSpi::DriveCharacter;e.value=character==2?65535:character*32768;event(e);
      e.id=MusicalSpi::Drive;e.value=amount;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=95;e.velocity=127;e.value=MusicalSpi::logHzForHz(220);event(e);
      const auto allocated=allocationCount();std::vector<double> samples;
      for(unsigned b=0;b<1000;++b){auto* out=render();for(unsigned i=0;i<kBlockFrames;++i){const double v=double(out[2*i])/2147483648.;assert(std::isfinite(v)&&std::abs(v)<=.841);samples.push_back(v);}}
      if(!amount)clean=samples;
      else {double difference=0,energy=0;for(unsigned i=0;i<samples.size();++i){difference+=std::pow(samples[i]-clean[i],2);energy+=clean[i]*clean[i];}double drivenEnergy=0;for(unsigned i=0;i<samples.size();++i)drivenEnergy+=samples[i]*samples[i];const double levelDb=10*std::log10(drivenEnergy/energy);std::cout<<"Internal drive "<<amount<<" behavior="<<behavior<<" character="<<character<<" level_db="<<levelDb<<" waveform change="<<difference/energy<<std::endl;assert(std::abs(levelDb)<6);assert(difference>energy*.0001);}
      if(amount==16384)checkPitch(samples,220,3);
      assert(allocationCount()==allocated&&!telemetry().boundedSamples);stop();
    }
    }
    assert(prepare(kernel));
    MusicalSpi::Event e;e.kind=MusicalSpi::Route;e.id=MusicalSpi::Drive;e.velocity=1;e.value=65536;event(e);
    for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=96;e.velocity=127;e.value=MusicalSpi::logHzForHz((i?55.f*std::pow(2.f,float(i-1)):12.25f));event(e);}
    const auto allocated=allocationCount();
    for(unsigned b=0;b<600;++b){if(b%100==0){e={};e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::PreparationPosition;e.value=(b/100)%2?65535:0;event(e);e.id=MusicalSpi::DriveCharacter;e.value=((b/100)%3)==2?65535:((b/100)%3)*32768;event(e);}for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::Pressure;e.id=i+1;e.generation=96;e.pressure=(b/50)%2?65535:0;event(e);}auto* out=render();for(unsigned i=0;i<2*kBlockFrames;++i)assert(std::abs(double(out[i])/2147483648.)<=.841);}
    assert(allocationCount()==allocated&&!telemetry().boundedSamples&&!telemetry().rejected);stop();
  }
  // Compare perceived attack/sustain window across pitches and velocities.
  // Stored characters keep both midpoint encodings. New models must bypass
  // exactly, produce different tones, and tolerate changes on a held note.
  assert(MusicalSpi::stringDriveModel(32767)==4 && MusicalSpi::stringDriveModel(32768)==4);
  for(unsigned exciter:{0u,unsigned(MusicalSpi::kBrush),32768u}){
    double dry=0,previous=0;
    for(unsigned model=3;model<=11;++model){
      const unsigned word=MusicalSpi::kBridgeWarm+model-3;
      assert(MusicalSpi::stringDriveModel(word)==model);
      assert(prepare(Sound::Physical));
      auto param=[](unsigned id,int value){MusicalSpi::Event e{};e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;event(e);};
      param(MusicalSpi::ExcitationMode,exciter);param(MusicalSpi::BowForce,39000);
      param(MusicalSpi::DriveCharacter,word);param(MusicalSpi::Drive,0);
      MusicalSpi::Event e{};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=104;e.value=MusicalSpi::logHzForHz(220);event(e);
      auto window=[](){
        double energy=0;
        for(int b=0;b<50;++b){
          auto* out=render();
          for(unsigned i=0;i<2*kBlockFrames;++i){
            const double sample=out[i]/2147483648.;
            assert(std::abs(sample)<.841);energy+=sample*sample;
          }
        }
        return energy;
      };
      const double clean=window();
      if(model==3)dry=clean;
      assert(dry>0 && clean==dry);
      param(MusicalSpi::Drive,65535);
      const double wet=window();assert(wet>0 && wet!=previous);previous=wet;
      param(MusicalSpi::DriveCharacter,model==11?0:word+1);window();
      param(MusicalSpi::Drive,0);window();
      assert(!telemetry().boundedSamples && !telemetry().rejected);
      stop();
    }
  }
  bool driveLevelsMatched=true;
  for(unsigned character=0;character<3;++character)for(float frequency : {55.f,220.f,1760.f})for(unsigned velocity : {64u,127u}) {
    double reference=0;
    for(unsigned amount : {0u,16384u,32768u,65535u}) {
      assert(prepare(Sound::Physical));MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::DriveCharacter;e.value=character*32768-(character==2);event(e);e.id=MusicalSpi::Drive;e.value=amount;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=93;e.velocity=velocity;e.value=MusicalSpi::logHzForHz(frequency);event(e);
      double energy=0,peak=0;for(unsigned b=0;b<70;++b){auto* out=render();for(unsigned i=0;i<kBlockFrames;++i){const double v=double(out[2*i])/2147483648.;energy+=v*v;peak=std::max(peak,std::abs(v));}}
      if(!amount)reference=energy;driveLevelsMatched &= std::abs(10*std::log10(energy/reference))<2.5;std::cout<<"Drive window hz="<<frequency<<" velocity="<<velocity<<" character="<<character<<" amount="<<amount<<" db="<<10*std::log10(energy/reference)<<" peak="<<peak<<std::endl;stop();
    }
  }
  for(unsigned character=0;character<3;++character) {
    double reference=0;
    for(unsigned amount : {0u,16384u,32768u,65535u}) {
      assert(prepare(Sound::Physical));MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::ExcitationMode;e.value=65535;event(e);e.id=MusicalSpi::BowForce;e.value=32000;event(e);e.id=MusicalSpi::DriveCharacter;e.value=character*32768-(character==2);event(e);e.id=MusicalSpi::Drive;e.value=amount;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=94;e.velocity=110;e.value=MusicalSpi::logHzForHz(220);event(e);
      double energy=0;for(unsigned b=0;b<500;++b){auto* out=render();if(b>=250)for(unsigned i=0;i<kBlockFrames;++i){const double v=double(out[2*i])/2147483648.;energy+=v*v;}}
      if(!amount)reference=energy;driveLevelsMatched &= std::abs(10*std::log10(energy/reference))<2.5;std::cout<<"Bow drive character="<<character<<" amount="<<amount<<" db="<<10*std::log10(energy/reference)<<std::endl;stop();
    }
  }
  assert(driveLevelsMatched);
  // Full sample/rack load retains Drive/Pin and sheds bounded release tails.
  {
    assert(prepare(Sound::Physical));
    MusicalSpi::Event e;
    assert(telemetry().activePeak==0 && telemetry().stagePeakBlock==0);
    auto rack=[&](unsigned bypass){
      e={};e.kind=MusicalSpi::FxBegin;event(e);
      e={};e.kind=MusicalSpi::FxOrder;e.value=1+(2<<4)+(3<<8);event(e);
      e={};e.kind=MusicalSpi::FxParameter;e.id=4*SynthFx::kEqRow4+SynthFx::kBypass;e.value=bypass;event(e);
      e={};e.kind=MusicalSpi::FxCommit;event(e);
      for(unsigned b=0;b<12;++b)render();
    };
    rack(1u<<1); // Three slots, two active effects.
    int16_t pcm[16000];for(unsigned i=0;i<16000;++i)pcm[i]=int16_t(24000*std::sin(i*.13));
    e={};e.kind=MusicalSpi::SampleBegin;e.id=16000;e.value=int32_t(SampleProtocol::checksum(pcm,16000));event(e);
    for(unsigned i=0;i<16000;i+=2){e={};e.kind=MusicalSpi::SampleData;e.id=i;e.value=int32_t(uint32_t(uint16_t(pcm[i]))|(uint32_t(uint16_t(pcm[i+1]))<<16));event(e);}
    e={};e.kind=MusicalSpi::SampleCommit;event(e);e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=32768;e.pressure=0;event(e);
    for(auto id:{MusicalSpi::Preparation,MusicalSpi::Drive,MusicalSpi::ReleaseTime}){e={};e.kind=MusicalSpi::Parameter;e.id=id;e.value=65535;event(e);}
    for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=199;e.value=MusicalSpi::logHzForHz(110+i*11);e.velocity=i>=6?1:110;event(e);}
    const auto allocations=allocationCount();
    for(unsigned b=0;b<12;++b)render();
    assert(telemetry().sampleTierBlocks==0 && telemetry().activePeak==8);
    rack(0);
    assert(telemetry().qualityTier==1);
    const auto initialTierBlocks=telemetry().sampleTierBlocks;
    for(unsigned b=0;b<400;++b){if(b==30||b==210){e={};e.kind=MusicalSpi::Off;e.id=b==30?8:7;e.generation=199;e.velocity=64;event(e);e={};e.kind=MusicalSpi::On;e.id=b==30?9:10;e.generation=199;e.velocity=110;e.value=MusicalSpi::logHzForHz(198);event(e);}PhysicalModel::renderTime(2800);const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i)assert(std::abs(double(out[i])/2147483648.)<=.841);}
    const auto t=telemetry();std::cout<<"Sample tier="<<t.qualityTier<<" shed="<<t.shedTails<<" bounds="<<t.boundedSamples<<std::endl;assert(t.stagePeakBlock==1 && t.sampleTierBlocks>initialTierBlocks && t.sampleTierBlocks<=initialTierBlocks+400);assert(t.qualityTier==1&&t.shedTails>=2&&allocationCount()==allocations&&!t.boundedSamples);
    assert(t.pinHits>0 && t.activePeak>8 && t.activePeak<=10);
    stop();
  }
  // A pedal at zero is silent from the first sample, not after an attack leak.
  assert(prepare(Sound::Physical));
  {MusicalSpi::Event e;e.kind=MusicalSpi::ControllerRoute;e.id=MusicalSpi::OutputLevel;e.velocity=1;e.value=65536;event(e);
   e={};e.kind=MusicalSpi::PerformanceInput;event(e);e={};e.kind=MusicalSpi::On;e.id=1;e.generation=700;e.value=MusicalSpi::logHzForHz(220);e.velocity=100;event(e);
   for(unsigned b=0;b<8;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i)assert(out[i]==0);}
   e={};e.kind=MusicalSpi::PerformanceInput;e.pressure=65535;event(e);double energy=0;for(unsigned b=0;b<8;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i)energy+=std::abs(double(out[i]));}assert(energy>0);stop();}
  // Sustain defers the captured release, and stale note-offs cannot release a replacement.
  assert(prepare(Sound::Physical));
  {MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=701;e.value=MusicalSpi::logHzForHz(110);e.velocity=100;event(e);for(unsigned b=0;b<4;++b)render();
   e={};e.kind=MusicalSpi::PerformanceInput;e.id=1;e.pressure=65535;event(e);
   e={};e.kind=MusicalSpi::Off;e.id=1;e.generation=701;e.velocity=80;event(e);assert(heldVoices()==0);for(unsigned b=0;b<8;++b)render();
   assert(telemetry().rejected==0);
   e={};e.kind=MusicalSpi::PerformanceInput;e.pressure=65535;event(e);for(unsigned b=0;b<8;++b)render();
   assert(telemetry().rejected==0);stop();}
  // Level calibration measures attack energy at unity output. Sustain and
  // decay are intentionally different; do not normalize every audio block.
  for(float levelPitch : {55.f,220.f,880.f,3520.f}) {
  double referenceRms=0;unsigned referencePeak=0;
  for(unsigned material=0;material<5;++material) {
    assert(prepare(Sound::Physical));
    auto param=[&](unsigned id,unsigned value){MusicalSpi::Event p;p.kind=MusicalSpi::Parameter;p.id=id;p.value=value;event(p);};
    param(MusicalSpi::OutputLevel,21845); param(MusicalSpi::PickupPosition,16000);
    param(MusicalSpi::RightPickupPosition,47000);param(MusicalSpi::StereoWidth,40000);
    const unsigned hardness[]={3300,23000,52000,65535,20000}, resonance[]={0,9800,49000,46000,0};
    param(MusicalSpi::Hardness,hardness[material]);param(MusicalSpi::StrikerResonance,resonance[material]);
    if(material==4){param(MusicalSpi::ExcitationMode,65535);param(MusicalSpi::BowForce,65535);param(MusicalSpi::BowSpeed,30000);param(MusicalSpi::Loss,4000);param(MusicalSpi::Stiffness,8000);}
    MusicalSpi::Event n;n.kind=MusicalSpi::On;n.id=1;n.generation=1;n.velocity=100;n.value=MusicalSpi::logHzForHz(levelPitch);event(n);
    double energy=0;unsigned count=0,peak=0;
    for(unsigned b=0;b<100;++b){const auto* samples=render16();for(unsigned i=0;i<kBlockFrames*2;++i){energy+=double(samples[i])*samples[i];peak=std::max(peak,unsigned(std::abs(int(samples[i]))));++count;}}
    std::cout<<"Unity attack level "<<levelPitch<<" Hz material "<<material<<": rms="<<std::sqrt(energy/count)<<", peak="<<peak<<std::endl;
    const double rms=std::sqrt(energy/count);
    if(material==0){referenceRms=rms;referencePeak=peak;}
    assert(peak>.5*referencePeak && peak<2*referencePeak);
    if(material<4 || levelPitch<=880)assert(rms>.5*referenceRms && rms<2*referenceRms);
    assert(peak<32767 && !telemetry().boundedSamples);panic();
    for(unsigned b=0;b<10;++b){const auto* samples=render16();for(unsigned i=0;i<kBlockFrames*2;++i)assert(samples[i]==0);}
    stop();
  }
  }
  for (Sound sound : {Sound::Physical}) {
    assert(prepare(sound));
    const auto allocations = allocationCount();
    if (sound == Sound::Physical) {
      assert(telemetry().modelMemoryBytes == (20*PhysicalModel::kDelaySamples+PhysicalModel::kBassDelaySamples)*4);
      MusicalSpi::Event e; e.kind = MusicalSpi::On; e.id = 1; e.generation = 1;
      e.velocity = 100; e.value = MusicalSpi::logHzForMidi(69);
      event(e); for (unsigned b = 0; b < 20; ++b) render16();
      const uint32_t onset = PhysicalModel::voice(0).since;
      const float velocity = PhysicalModel::voice(0).velocity;
      e.kind = MusicalSpi::Retune; e.value = MusicalSpi::logHzForMidi(69 + 12000.0 / 65536); e.generation = 2;
      event(e); assert(telemetry().retunes == 0 && telemetry().rejected == 1);
      e.generation = 1; event(e);
      for (unsigned b = 0; b < 100; ++b) render16();
      assert(PhysicalModel::voice(0).since == onset && PhysicalModel::voice(0).velocity == velocity);
      assert(std::abs(440*std::exp2(PhysicalModel::voice(0).logfreq) - 440 * std::pow(2.0, (12000.0 / 65536) / 12)) < 0.1);
      e = {}; e.kind = MusicalSpi::Bend; e.value = 2 * 65536;
      event(e); for (unsigned b = 0; b < 100; ++b) render16();
      assert(std::abs(440*std::exp2(PhysicalModel::voice(0).logfreq) - 440 * std::pow(2.0, (2 + 12000.0 / 65536) / 12)) < 0.1);
      std::vector<double> pitchSamples;
      for (unsigned b = 0; b < 180; ++b) {
        const auto* samples = render16();
        for (unsigned i = 0; i < kBlockFrames; ++i) pitchSamples.push_back(samples[2 * i]);
      }
      checkPitch(pitchSamples, 440 * std::pow(2.0, (2 + 12000.0 / 65536) / 12), 1.0);
      e.value++; event(e); assert(telemetry().bendSemitones == 2);
      e.value = -2 * 65536; event(e); for (unsigned b = 0; b < 100; ++b) render16();
      assert(PhysicalModel::voice(0).since == onset && heldVoices() == 1);
      assert(!telemetry().boundedSamples);
      panic();
      // Lowest default Wicki-Hayden note, including full downward bend.
      e = {}; e.kind = MusicalSpi::On; e.id = 1; e.generation = 2;
      e.velocity = 100; e.value = MusicalSpi::logHzForMidi(9); event(e);
      unsigned audible = 0;
      pitchSamples.clear();
      for (unsigned b = 0; b < 600; ++b) {
        const auto* samples = render16();
        for (unsigned i = 0; i < kBlockFrames * 2; ++i) audible += samples[i] != 0;
        if (b >= 100) for (unsigned i = 0; i < kBlockFrames; ++i) pitchSamples.push_back(samples[2 * i]);
      }
      // Verify sustained bass energy as well as the actual fundamental.
      std::cout << "Low string: nonzero=" << audible << ", bounds=" << telemetry().boundedSamples
                << ", held=" << heldVoices() << ", rejected=" << telemetry().rejected << std::endl;
      assert(audible > 20000 && !telemetry().boundedSamples);
      checkPitch(pitchSamples, 440 * std::pow(2.0, (7 - 69.0) / 12), 5.0);
      panic();
      // Upper default-layout pitch with full upward bend and a fractional
      // correction. Short delay lines must retain tuning and remain bounded.
      e = {}; e.kind = MusicalSpi::Bend; e.value = 2 * 65536; event(e);
      e = {}; e.kind = MusicalSpi::On; e.id = 1; e.generation = 3;
      e.velocity = 100; e.value = MusicalSpi::logHzForMidi(104 + 12345.0 / 65536); event(e);
      pitchSamples.clear();
      for (unsigned b = 0; b < 100; ++b) {
        const auto* samples = render16();
        if (b >= 5) for (unsigned i = 0; i < kBlockFrames; ++i) pitchSamples.push_back(samples[2 * i]);
      }
      checkPitch(pitchSamples, 440 * std::pow(2.0, (106 + 12345.0 / 65536 - 69) / 12), 2.0);
      assert(!telemetry().boundedSamples);
      panic(); e = {}; e.kind = MusicalSpi::Bend; event(e);
      // Material extremes must preserve the fundamental while pickup and
      // stiffness are modulated; gain belongs to the output, outside feedback.
      for (unsigned id : {0u, 1u, 6u}) {
        e = {}; e.kind = MusicalSpi::Parameter; e.id = id;
        e.value = id == 0 ? 65535 : id == 1 ? 0 : 60000; event(e);
      }
      for (double base : {261.123456, 1000.0, 3770.0}) {
        double measured[2];
        for (unsigned which = 0; which < 2; ++which) {
          const double wanted = base + which * 0.1;
          e = {}; e.kind = MusicalSpi::On; e.id = 1; e.generation = 10 + which; e.velocity = 100;
          e.value = MusicalSpi::logHzForHz(wanted); event(e); pitchSamples.clear();
          for (unsigned b = 0; b < 1100; ++b) {
            const auto* samples = render16();
            for (unsigned i = 0; i < kBlockFrames; ++i) pitchSamples.push_back(samples[2 * i]);
          }
          measured[which] = phaseFrequency(pitchSamples, wanted);
          std::cout << "Precise " << name() << " fundamental: " << wanted << " Hz, error=" << measured[which] - wanted << " Hz\n";
          assert(std::abs(measured[which] - wanted) < 0.002);
          panic();
        }
        std::cout << "Beat pair at " << base << " Hz: " << measured[1] - measured[0] << " Hz\n";
        assert(std::abs(measured[1] - measured[0] - 0.1) < 0.002);
      }
      for (unsigned id : {0u, 1u, 6u}) {
        e = {}; e.kind = MusicalSpi::Parameter; e.id = id; e.value = MusicalSpi::kPhysicalDefaults[id]; event(e);
      }
    }
    if (sound == Sound::Physical) {
      MusicalSpi::Event e;
      auto parameter = [&](unsigned id, unsigned value) { e = {}; e.kind = MusicalSpi::Parameter; e.id = id; e.value = value; event(e); };
      for(unsigned contour:{0u,32768u,65535u}){
      e={};e.kind=MusicalSpi::ModSetting;e.id=PhysicalPitch::kContour;e.value=contour;event(e);
      // Moving a pickup should change partial balance, not drastically change
      // the fundamental level, even with substantial bridge dispersion.
      parameter(MusicalSpi::OutputLevel,0); // Isolate pickup physics from the output peak limiter.
      parameter(MusicalSpi::ContactMode, 0); parameter(MusicalSpi::Decay,65535); parameter(MusicalSpi::Loss,0); parameter(MusicalSpi::Stiffness,60000);
      parameter(MusicalSpi::StereoWidth,0); parameter(MusicalSpi::PickupPosition,0); parameter(MusicalSpi::RightPickupPosition,0);
      e={}; e.kind=MusicalSpi::On; e.id=1; e.generation=55; e.velocity=100; e.value=MusicalSpi::logHzForHz(1000); event(e);
      for(unsigned b=0;b<128;++b) render16();
      auto fundamental = [&]() {
        double real=0, imaginary=0;
        for(unsigned b=0;b<100;++b) { const auto* samples=render16(); for(unsigned i=0;i<kBlockFrames;++i) { const unsigned n=b*kBlockFrames+i; const double window=.5-.5*std::cos(2*M_PI*n/(100*kBlockFrames-1)); const double phase=2*M_PI*1000*n/kSampleRate; real+=samples[2*i]*window*std::cos(phase); imaginary+=samples[2*i]*window*std::sin(phase); } }
        return std::hypot(real,imaginary);
      };
      const double first=fundamental(), reference=fundamental();
      const double blockDecay=std::log(reference/first)/100;
      for(unsigned position : {32768u,65535u}) {
        parameter(MusicalSpi::PickupPosition,position); parameter(MusicalSpi::RightPickupPosition,position);
        for(unsigned b=0;b<10;++b) render16();
        const double measured=fundamental();
        const double elapsed=position==32768 ? 110 : 220;
        const double ratio=measured/(reference*std::exp(blockDecay*elapsed));
        std::cout << "Pickup fundamental ratio " << name() << " at " << position << ": " << ratio << std::endl;
        assert(ratio>.9 && ratio<1.1);
      }
      panic(); for(unsigned id : {0u,1u,5u,6u,7u,14u}) parameter(id,MusicalSpi::kPhysicalDefaults[id]);
      }
      auto contour=[&](unsigned value){e={};e.kind=MusicalSpi::ModSetting;e.id=PhysicalPitch::kContour;e.value=value;event(e);};
      {
        // Full Contour goes past Stiffness (whose second partial stops near
        // 2.6), holds the played pitch and keeps the fundamental ringing.
        parameter(MusicalSpi::OutputLevel,8000);parameter(MusicalSpi::StereoWidth,0);
        parameter(MusicalSpi::Stiffness,16000);parameter(MusicalSpi::Loss,5000);parameter(MusicalSpi::Decay,52000);
        double level[2],held[2],stretched[2];
        for(unsigned full=0;full<2;++full){
          contour(full*65535);
          e={};e.kind=MusicalSpi::On;e.id=1;e.generation=56+full;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
          std::vector<double> samples;
          for(unsigned b=0;b<kSampleRate*3/kBlockFrames+1;++b){const auto* out=render16();for(unsigned i=0;i<kBlockFrames;++i)samples.push_back(out[2*i]);}
          auto energy=[&](double hz,double from){
            double real=0,imaginary=0;const unsigned start=unsigned(from*kSampleRate),count=kSampleRate/4;
            for(unsigned i=0;i<count;++i){const double w=.5-.5*std::cos(2*M_PI*i/(count-1)),phase=2*M_PI*hz*i/kSampleRate;real+=samples[start+i]*w*std::cos(phase);imaginary+=samples[start+i]*w*std::sin(phase);}
            return std::hypot(real,imaginary);
          };
          level[full]=energy(220,.2);held[full]=energy(220,1.7);stretched[full]=0;
          for(double ratio=3.2;ratio<3.6;ratio+=.01)stretched[full]=std::max(stretched[full],energy(220*ratio,.1));
          assert(std::abs(phaseFrequency(samples,220)-220)<.02);
          panic();
        }
        const double ring=std::log(level[0]/held[0])/std::log(level[1]/held[1]);
        std::cout<<"Contour ring ratio="<<ring<<", stretched partial gain="<<stretched[1]/stretched[0]<<std::endl;
        assert(ring>.8&&ring<1.1&&stretched[1]>10*stretched[0]);
        // Sweep a held note end to end: bounded throughout, in tune afterwards.
        e={};e.kind=MusicalSpi::On;e.id=1;e.generation=58;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
        std::vector<double> settled;
        for(unsigned b=0;b<kSampleRate*4/kBlockFrames;++b){
          const bool sweeping=b<kSampleRate/kBlockFrames;
          if(sweeping)contour(b%16<8?65535:0);else if(b==kSampleRate/kBlockFrames)contour(65535);
          const auto* out=render16();assert(out);
          if(!sweeping)for(unsigned i=0;i<kBlockFrames;++i)settled.push_back(out[2*i]);
        }
        assert(std::abs(phaseFrequency(settled,220)-220)<.02);
        panic();
        for(unsigned id:{0u,1u,6u,7u,15u})parameter(id,MusicalSpi::kPhysicalDefaults[id]);
      }
      contour(0);
      // Zero width combines both pickups to mono before the voice's pan.
      parameter(MusicalSpi::StereoWidth, 0);
      e = {}; e.kind = MusicalSpi::On; e.id = 1; e.generation = 60; e.velocity = 127; e.value = MusicalSpi::logHzForHz(440); event(e);
      for (unsigned b = 0; b < 30; ++b) { const auto* samples = render16(); if (b > 5) for (unsigned i = 0; i < kBlockFrames; ++i) assert(samples[2*i] == samples[2*i+1]); }
      parameter(MusicalSpi::StereoWidth, 65535);
      uint64_t difference = 0;
      for (unsigned b = 0; b < 30; ++b) { const auto* samples = render16(); for (unsigned i = 0; i < kBlockFrames; ++i) difference += std::abs(int(samples[2*i])-samples[2*i+1]); }
      assert(difference > 10000); panic();
      // Exercise every contact mode at a bowed-like high held pressure, then
      // release. This tests the coupled loop, not just the standalone solver.
      for (unsigned mode = 1; mode <= 3; ++mode) {
        parameter(MusicalSpi::ContactMode, unsigned(std::round(mode*65535.f/4))); parameter(MusicalSpi::Clearance, 30000);
        const auto before = telemetry().contactCollisions;
        e = {}; e.kind = MusicalSpi::On; e.id = 1; e.generation = 70 + mode; e.velocity = 127; e.value = MusicalSpi::logHzForHz(220); event(e);
        for (unsigned b = 0; b < 800; ++b) { e.kind = MusicalSpi::Pressure; e.pressure = uint16_t((b % 200)*328); event(e); render16(); }
        assert(telemetry().contactCollisions > before);
        assert(!telemetry().boundedSamples); panic();
      }
      // Bow note-on is silent when contact force is zero, regardless of the
      // impact material. Raising force later must start the held object.
      parameter(MusicalSpi::ContactMode,0);parameter(MusicalSpi::ExcitationMode,65535);
      parameter(MusicalSpi::BowForce,0);parameter(MusicalSpi::Hardness,65535);parameter(MusicalSpi::StrikerResonance,65535);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=83;e.velocity=127;e.value=MusicalSpi::logHzForHz(220);event(e);
      for(unsigned b=0;b<80;++b){const auto* samples=render16();for(unsigned i=0;i<kBlockFrames*2;++i)assert(samples[i]==0);}
      parameter(MusicalSpi::BowForce,50000);unsigned bowedEnergy=0;
      for(unsigned b=0;b<120;++b){const auto* samples=render16();for(unsigned i=0;i<kBlockFrames*2;++i)bowedEnergy+=std::abs(int(samples[i]));}
      assert(bowedEnergy>100000);panic();
      parameter(MusicalSpi::BowForce,0);
      e={};e.kind=MusicalSpi::TiltRoute;e.id=MusicalSpi::BowForce;e.velocity=0;e.value=50000;event(e);
      e={};e.kind=MusicalSpi::Tilt;e.value=-32767;e.pressure=32767;event(e);
      e={};e.kind=MusicalSpi::On;e.id=502;e.generation=1;e.value=MusicalSpi::logHzForMidi(69);e.velocity=100;event(e);
      for(unsigned b=0;b<40;++b){const auto* samples=render16();for(unsigned i=0;i<kBlockFrames*2;++i)assert(samples[i]==0);}
      e={};e.kind=MusicalSpi::Tilt;e.value=32767;e.pressure=32767;event(e);
      uint64_t tiltedEnergy=0;for(unsigned b=0;b<120;++b){const auto* samples=render16();for(unsigned i=0;i<kBlockFrames*2;++i)tiltedEnergy+=std::abs(int(samples[i]));}assert(tiltedEnergy>100000);
      panic();e={};e.kind=MusicalSpi::TiltRoute;e.id=MusicalSpi::BowForce;e.value=0;event(e);e={};e.kind=MusicalSpi::Tilt;e.pressure=32767;event(e);

      // Bow force sustains the same object from rest. No note/envelope
      // retriggers, including pressure changes.
      parameter(MusicalSpi::ContactMode,0); parameter(MusicalSpi::ExcitationMode,65535);
      parameter(MusicalSpi::BowForce,50000); parameter(MusicalSpi::BowSpeed,30000);
      parameter(MusicalSpi::Decay,33000); parameter(MusicalSpi::Loss,0);
      for(float pitch : {55.f,220.f,880.f,3520.f}) {
        e={};e.kind=MusicalSpi::On;e.id=1;e.generation=84;e.velocity=100;e.value=MusicalSpi::logHzForHz(pitch);event(e);
        uint64_t sustainEnergy=0; std::vector<double> bowedSamples;
        for(unsigned b=0;b<1800;++b) { const auto* samples=render16(); if(b>1500)for(unsigned i=0;i<kBlockFrames;++i){sustainEnergy+=std::abs(int(samples[2*i]));bowedSamples.push_back(samples[2*i]);} }
        std::cout<<"Bow sustain "<<name()<<" "<<pitch<<" Hz: "<<sustainEnergy<<std::endl;
        assert(sustainEnergy>100000 && !telemetry().boundedSamples);
        checkPitch(bowedSamples,pitch,5);
        parameter(MusicalSpi::ReleaseTime,65535);
        e={};e.kind=MusicalSpi::Off;e.id=1;e.generation=84;e.velocity=0;event(e);render16();
        unsigned released=0;for(unsigned i=0;i<PhysicalEngine::kVoiceSlots;++i)if(PhysicalModel::audible(i)){assert(PhysicalModel::voice(i).releaseFrames>kSampleRate*11);++released;}
        assert(released);for(unsigned b=0;b<800;++b)render16();
        panic();
      }
      for(unsigned speed : {0u,65535u}) {
        parameter(MusicalSpi::BowSpeed,speed);
        for(float pitch : {55.f,220.f,880.f,3520.f}) {
          e={};e.kind=MusicalSpi::On;e.id=1;e.generation=85;e.velocity=100;e.value=MusicalSpi::logHzForHz(pitch);event(e);
          std::vector<double> samples;
          for(unsigned b=0;b<500;++b){const auto* block=render16();if(b>=200)for(unsigned i=0;i<kBlockFrames;++i)samples.push_back(block[2*i]);}
          checkPitch(samples,pitch,5);assert(!telemetry().boundedSamples);panic();
        }
      }
      // Full-force bows (Clean, then Natural at full and slow speed) plus dense,
      // hard impacts must share safe loop headroom.
      for(const auto bow:{std::pair{65535u,65535u},std::pair{32768u,65535u},std::pair{32768u,0u}}){
      parameter(MusicalSpi::ExcitationMode,bow.first);parameter(MusicalSpi::BowForce,65535);parameter(MusicalSpi::BowSpeed,bow.second);
      parameter(MusicalSpi::ContactMode,65535);parameter(MusicalSpi::ContactStrength,65535);parameter(MusicalSpi::MarbleRate,65535);
      parameter(MusicalSpi::Hardness,65535);parameter(MusicalSpi::StrikerResonance,65535);parameter(MusicalSpi::MarbleSpread,65535);parameter(MusicalSpi::TimingRandomness,65535);
      for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::On;e.id=500+i;e.generation=1;e.velocity=110;e.value=MusicalSpi::logHzForMidi(i?33+(i-1)*12:9);event(e);}
      for(unsigned b=0;b<2800;++b){
        if(b%7==0){e={};e.kind=MusicalSpi::Bend;e.value=int(2*65536*std::sin(b*.006));event(e);for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::Retune;e.id=500+i;e.generation=1;e.value=MusicalSpi::logHzForMidi((i?33+(i-1)*12:9)+.18*std::sin(b*.006+i));event(e);}}
        render16();
      }
      assert(!telemetry().boundedSamples);panic();e={};e.kind=MusicalSpi::Bend;event(e);
      }
      parameter(MusicalSpi::ExcitationMode,0); parameter(MusicalSpi::Decay,MusicalSpi::kPhysicalDefaults[0]);
      // Continuous random impacts remain audible after the initial pluck,
      // remain bounded at full strength/rate, and continue during release.
      parameter(MusicalSpi::ContactMode,65535); parameter(MusicalSpi::ContactStrength,65535);
      parameter(MusicalSpi::MarbleRate,65535); parameter(MusicalSpi::ReleaseTime,65535);
      parameter(MusicalSpi::OutputLevel,65535);
      for(unsigned voice=0;voice<8;++voice) { e={};e.kind=MusicalSpi::On;e.id=voice+1;e.generation=85;e.velocity=110;e.value=MusicalSpi::logHzForHz((voice?55.f*std::pow(2.f,float(voice-1)):12.25f));event(e); }
      uint64_t lateEnergy=0;
      for(unsigned block=0;block<2000;++block) { const auto* samples=render16(); if(block>1900)for(unsigned i=0;i<kBlockFrames*2;++i)lateEnergy+=std::abs(int(samples[i])); }
      assert(lateEnergy>100000 && !telemetry().boundedSamples);
      const auto heldCollisions=telemetry().contactCollisions;
      for(unsigned voice=0;voice<8;++voice) { e.kind=MusicalSpi::Off;e.id=voice+1;event(e); }
      for(unsigned block=0;block<100;++block)render16();
      assert(telemetry().contactCollisions>heldCollisions); panic();
      parameter(MusicalSpi::ContactStrength,32768);parameter(MusicalSpi::MarbleRate,0);
      parameter(MusicalSpi::ContactMode, 0); parameter(MusicalSpi::OutputLevel, 65535);
      for (unsigned voice = 0; voice < 8; ++voice) { e = {}; e.kind = MusicalSpi::On; e.id = voice+1; e.generation = 90; e.velocity = 127; e.value = MusicalSpi::logHzForHz(440); event(e); }
      for (unsigned b = 0; b < 100; ++b) { const auto* samples = render16(); for (unsigned i = 0; i < kBlockFrames*2; ++i) assert(std::abs(int(samples[i])) <= 27854); }
      assert(telemetry().limitedBlocks > 0); assert(telemetry().limiterMinimumGain < 1);
      assert(!telemetry().boundedSamples); panic();
      for (unsigned id = 0; id < MusicalSpi::kPhysicalParameters; ++id) parameter(id, MusicalSpi::kPhysicalDefaults[id]);
    }
    for (unsigned cycle = 1; cycle <= 3; ++cycle) {
      for (unsigned i = 1; i <= 8; ++i) {
        MusicalSpi::Event e; e.kind = MusicalSpi::On; e.id = i;
        e.generation = cycle; e.velocity = 100; e.value = MusicalSpi::logHzForMidi(48 + i * 3 + 12345.0 / 65536);
        event(e);
      }
      assert(heldVoices() == 8);
      MusicalSpi::Event extra; extra.kind = MusicalSpi::On; extra.id = 9;
      extra.generation = cycle; extra.velocity = 100; extra.value = MusicalSpi::logHzForMidi(60);
      event(extra); assert(heldVoices() == 8);
      unsigned nonzero = 0, peak = 0;
      double energy = 0;
      for (unsigned b = 0; b < 100; ++b) {
        auto* samples = render16(); assert(samples);
        for (unsigned n = 0; n < kBlockFrames * 2; ++n) {
          nonzero += samples[n] != 0;
          peak = std::max(peak, unsigned(std::abs(int(samples[n]))));
          energy += double(samples[n]) * samples[n];
        }
      }
      std::cout << "Live " << name() << ": peak=" << peak
                << ", rms=" << std::sqrt(energy / (100 * kBlockFrames * 2)) << '\n';
      assert(nonzero > 1000);
      for (unsigned i = 1; i <= 8; ++i) {
        MusicalSpi::Event e; e.kind = MusicalSpi::Off; e.id = i; e.generation = cycle + 1;
        event(e); assert(heldVoices() == 9 - i); // stale release cannot kill current note
        e.generation = cycle; event(e);
      }
      assert(!heldVoices());
      if (sound == Sound::Physical) {
        for (unsigned b = 0; b < 200; ++b) render16();
        for (unsigned i = 0; i < PhysicalEngine::kVoiceSlots; ++i) assert(!PhysicalModel::audible(i));
      }
      for (unsigned b = 0; b < 4; ++b) render16(); // retrigger while tails still sound
    }
    panic(); assert(!heldVoices());
    // Simulate rapid playing while a route change supplies silence instead of
    // requesting DSP blocks. This must not exhaust the bounded delta pool.
    for (unsigned cycle = 0; cycle < 240; ++cycle) {
      MusicalSpi::Event e; e.kind = MusicalSpi::On; e.id = 1;
      e.generation = 1000 + cycle; e.velocity = 100; e.value = MusicalSpi::logHzForMidi(60);
      event(e); e.kind = MusicalSpi::Off; event(e);
    }
    panic();
    for (unsigned b = 0; b < 4; ++b) {
      const auto* samples = render16();
      for (unsigned n = 0; n < kBlockFrames * 2; ++n) assert(samples[n] == 0);
    }
    assert(allocationCount() == allocations);
    assert(!telemetry().boundedSamples);
    stop(); assert(SynthMemory::outstanding() == baseline);
  }
  // Measure the actual wide DAC path, including polyphony normalization.
  {const auto kernel=Sound::Physical;
    double solo=0;
    for(unsigned voices : {1u,8u}) {
      assert(prepare(kernel));
      MusicalSpi::Event p;p.kind=MusicalSpi::Parameter;p.id=MusicalSpi::OutputLevel;p.value=21845;event(p);
      for(unsigned i=0;i<voices;++i){MusicalSpi::Event n;n.kind=MusicalSpi::On;n.id=i+1;n.generation=1;n.velocity=100;n.value=MusicalSpi::logHzForHz(220);event(n);}
      double energy=0,peak=0;unsigned fractional=0,count=0;
      const auto allocations=allocationCount();
      for(unsigned b=0;b<150;++b){const auto* samples=render();assert(samples);for(unsigned i=0;i<kBlockFrames*2;++i){const double value=double(samples[i])/2147483648.;assert(std::abs(value)<.84001);assert((uint32_t(samples[i])&255)==0);if(b>30){energy+=value*value;peak=std::max(peak,std::abs(value));fractional+=(uint32_t(samples[i])&65535)!=0;++count;}}}
      const double rms=std::sqrt(energy/count);
      std::cout<<"Wide level "<<name()<<" voices="<<voices<<" rms="<<rms<<" peak="<<peak<<" normalization="<<telemetry().normalizationGain<<" fractional="<<fractional<<std::endl;
      assert(rms>.08 && fractional>count/2);
      if(voices==1){solo=rms;assert(telemetry().normalizationGain==1 && telemetry().limitedBlocks==0);}
      else {assert(rms<solo*std::sqrt(8.)*1.15 && telemetry().normalizationGain<1);}
      assert(allocationCount()==allocations);panic();for(unsigned b=0;b<4;++b){const auto* samples=render();for(unsigned i=0;i<kBlockFrames*2;++i)assert(samples[i]==0);}stop();
    }
    assert(prepare(kernel));
    MusicalSpi::Event n;n.kind=MusicalSpi::On;n.id=1;n.generation=1;n.velocity=1;n.value=MusicalSpi::logHzForHz(220);event(n);
    unsigned fine=0;for(unsigned b=0;b<100;++b){const auto* samples=render();for(unsigned i=0;i<kBlockFrames*2;++i)fine+=(uint32_t(samples[i])&65535)!=0;}
    assert(fine>10000 && telemetry().normalizationGain==1 && !telemetry().limitedBlocks);stop();
  }
  // Adding a normal second voice must not duck the existing string.
  assert(prepare(Sound::Physical));
  MusicalSpi::Event level;level.kind=MusicalSpi::Parameter;level.id=MusicalSpi::OutputLevel;level.value=21845;event(level);
  float minimumNormalization=1;
  for(unsigned block=0;block<200;++block){if(block==0||block==80){MusicalSpi::Event n;n.kind=MusicalSpi::On;n.id=block?2:1;n.generation=1;n.velocity=80;n.value=MusicalSpi::logHzForHz(block?329.627557:220);event(n);}render();minimumNormalization=std::min(minimumNormalization,telemetry().normalizationGain);}
  std::cout<<"Staggered two-voice minimum normalization="<<minimumNormalization<<std::endl;assert(minimumNormalization>.98f);stop();
  // A long, sharp recorded exciter has no synthetic material attack. Early
  // release must not create a broadband discontinuity in the bass register.
  {const auto sound=Sound::Physical;
    std::vector<int16_t> texture(24000);uint32_t random=1;
    for(unsigned i=0;i<texture.size();++i){random=random*1664525u+1013904223u;const float noise=float(random>>8)/16777216.f*2-1;texture[i]=int16_t(24000*(.4f*noise+.6f*std::sin(i*.039f))*(.2f+.8f*std::exp(-i/1200.f)));}
    auto capture=[&](unsigned material,bool release){
      assert(prepare(sound));MusicalSpi::Event e;
      for(auto [id,value]:{std::pair<unsigned,unsigned>{MusicalSpi::Hardness,material},{MusicalSpi::StrikerResonance,material},{MusicalSpi::Loss,63246},{MusicalSpi::Stiffness,53845},{MusicalSpi::ReleaseTime,59232}}){e={};e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;event(e);}
      e={};e.kind=MusicalSpi::SampleBegin;e.id=texture.size();e.value=int32_t(SampleProtocol::checksum(texture.data(),texture.size()));event(e);
      for(unsigned i=0;i<texture.size();i+=2){e={};e.kind=MusicalSpi::SampleData;e.id=i;e.value=int32_t(uint32_t(uint16_t(texture[i]))|(uint32_t(uint16_t(texture[i+1]))<<16));event(e);}
      e={};e.kind=MusicalSpi::SampleCommit;event(e);e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=32768;e.pressure=32768;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(27.5);event(e);
      std::vector<double> out;for(unsigned b=0;b<240;++b){if(release&&b==160){e={};e.kind=MusicalSpi::Off;e.id=1;e.generation=1;e.velocity=64;event(e);}auto* samples=render();for(unsigned n=0;n<kBlockFrames;++n)out.push_back(double(samples[n*2])/2147483648.);}
      assert(!telemetry().boundedSamples);stop();return out;
    };
    const auto soft=capture(0,false),hard=capture(65535,false),released=capture(0,true);
    double difference=0,peak=0,jump=0;
    for(unsigned i=0;i<soft.size();++i){difference=std::max(difference,std::abs(soft[i]-hard[i]));peak=std::max(peak,std::abs(soft[i]));if(i>161*kBlockFrames&&i<176*kBlockFrames)jump=std::max(jump,std::abs(released[i]-released[i-1]));}
    std::cout<<"Sample material difference="<<difference<<" early release edge="<<jump<<" peak="<<peak<<std::endl;
    assert(difference<1e-6&&peak>.001&&jump<peak*.25);
  }
  // Uploaded PCM excites the same CUSTOM string.
  int16_t pcm[1600];for(unsigned i=0;i<1600;++i)pcm[i]=int16_t(22000*(std::sin(i*.51)+std::sin(i*.173)+std::sin(i*.037))/3*std::exp(-float(i)/240.f));
  {const auto sound=Sound::Physical;
    assert(prepare(sound));MusicalSpi::Event e;e.kind=MusicalSpi::SampleBegin;e.id=1600;e.value=int32_t(SampleProtocol::checksum(pcm,1600));event(e);
    for(unsigned i=0;i<1600;i+=2){e={};e.kind=MusicalSpi::SampleData;e.id=i;e.value=int32_t(uint32_t(uint16_t(pcm[i]))|(uint32_t(uint16_t(pcm[i+1]))<<16));event(e);}
    e={};e.kind=MusicalSpi::SampleCommit;event(e);e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=32768;e.pressure=65535;event(e);
    assert(telemetry().sampleFrames==1600&&telemetry().sampleEnabled);
    for(unsigned i=1;i<=8;++i){e={};e.kind=MusicalSpi::On;e.id=i;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(110*i);event(e);}
    const auto allocations=allocationCount();double energy=0;for(unsigned b=0;b<200;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i){const double v=double(out[i])/2147483648.;assert(std::isfinite(v)&&std::abs(v)<=.841);energy+=v*v;}}
    std::cout<<"Sample string energy="<<energy<<" bounds="<<telemetry().boundedSamples<<" alloc="<<(allocationCount()-allocations)<<std::endl;
    assert(energy>1&&allocationCount()==allocations&&!telemetry().boundedSamples);
    e={};e.kind=MusicalSpi::SampleConfig;e.value=32768;event(e);stop();
  }
  // A short sustain region must keep eight independent voices sounding past
  // the asset duration, with no playback allocation in either precision kernel.
  {const auto sound=Sound::Physical;
    assert(prepare(sound));MusicalSpi::Event e;e.kind=MusicalSpi::SampleBegin;e.id=1600;e.value=int32_t(SampleProtocol::checksum(pcm,1600));event(e);
    for(unsigned i=0;i<1600;i+=2){e={};e.kind=MusicalSpi::SampleData;e.id=i;e.value=int32_t(uint32_t(uint16_t(pcm[i]))|(uint32_t(uint16_t(pcm[i+1]))<<16));event(e);}
    e={};e.kind=MusicalSpi::SampleCommit;event(e);e={};e.kind=MusicalSpi::SampleLoop;e.id=100;e.value=1400+(160<<16);e.velocity=2;event(e);
    e={};e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=32768;e.pressure=65535;event(e);
    for(unsigned i=1;i<=8;++i){e={};e.kind=MusicalSpi::On;e.id=i;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(110*i);event(e);}
    const auto allocations=allocationCount();double late=0;
    for(unsigned b=0;b<1700;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i){const double v=double(out[i])/2147483648.;assert(std::isfinite(v)&&std::abs(v)<=.841);if(b>1600)late+=v*v;}}
    assert(heldVoices()==8&&telemetry().sampleBlocks>12000&&late>.01&&!telemetry().boundedSamples&&allocationCount()==allocations);
    std::cout<<"Sustain sample late energy="<<late<<" blocks="<<telemetry().sampleBlocks<<std::endl;
    for(unsigned i=1;i<=8;++i){e={};e.kind=MusicalSpi::Off;e.id=i;e.generation=1;e.velocity=64;event(e);}for(unsigned b=0;b<1700;++b)render();assert(!heldVoices());stop();
  }
  // Long texture survives concurrent marble collisions, and its live direct
  // destination is routable without rebuilding or allocating the PCM.
  {
    const auto baseline=SynthMemory::outstanding();assert(prepare(Sound::Physical));
    std::vector<int16_t> pcm(64000);for(unsigned i=0;i<pcm.size();++i)pcm[i]=int16_t(12000*std::sin(i*.071));
    MusicalSpi::Event e;e.kind=MusicalSpi::SampleBegin;e.id=64000;e.value=int32_t(SampleProtocol::checksum(pcm.data(),64000));event(e);
    for(unsigned i=0;i<pcm.size();i+=2){e={};e.kind=MusicalSpi::SampleData;e.id=i;e.value=int32_t(uint32_t(uint16_t(pcm[i]))|(uint32_t(uint16_t(pcm[i+1]))<<16));event(e);}
    e={};e.kind=MusicalSpi::SampleCommit;event(e);e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=32768;e.pressure=0;event(e);
    for(auto [id,value]:{std::pair<unsigned,unsigned>{8,22000},{9,65535},{16,40000},{17,50000}}){e={};e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;event(e);}
    e={};e.kind=MusicalSpi::Route;e.id=MusicalSpi::SampleDirect;e.value=65536;e.velocity=1;event(e);
    e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=80;e.value=MusicalSpi::logHzForHz(220);event(e);
    const auto allocations=allocationCount();double late=0;
    for(unsigned b=0;b<1450;++b){if(b==800){e={};e.kind=MusicalSpi::Pressure;e.id=1;e.generation=1;e.pressure=65535;event(e);}const auto* out=render();if(b>1300&&b<1370)for(unsigned i=0;i<kBlockFrames*2;++i){double x=double(out[i])/2147483648.;assert(std::isfinite(x)&&std::abs(x)<=.841);late+=x*x;}}
    const auto t=telemetry();std::cout<<"Four-second sample blocks="<<t.sampleBlocks<<" collisions="<<t.contactCollisions<<" late energy="<<late<<std::endl;
    assert(t.sampleFrames==64000&&t.sampleBlocks>=1379&&t.contactCollisions>0&&late>1&&!t.boundedSamples&&allocationCount()==allocations);
    stop();assert(SynthMemory::outstanding()==baseline);
  }
  for(unsigned mask : {1u,2u,4u,8u,16u,31u,48u,63u}) {
    effectsForNextPrepare(mask); assert(prepare(Sound::Physical));
    MusicalSpi::Event note;note.kind=MusicalSpi::On;note.id=1;note.generation=1;note.velocity=100;note.value=MusicalSpi::logHzForHz(220);event(note);
    const auto allocations=allocationCount();
    for(unsigned n=0;n<300;++n) { const auto* samples=render16();assert(samples); }
    assert(allocationCount()==allocations && !telemetry().boundedSamples);stop();
  }
  // A quiet E-bow used to miss the bead entirely at the default gap.
  {
    const auto phrase=[](unsigned mode,unsigned strength){
      effectsForNextPrepare(0);assert(prepare(Sound::Physical));
      auto set=[](unsigned id,unsigned value){
        MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;event(e);
      };
      for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i)if(!MusicalSpi::discreteParameter(i))
        for(unsigned j=0;j<3;++j)PhysicalModel::connect(i,j,0);
      set(MusicalSpi::Loss,4000);set(MusicalSpi::Stiffness,8000);
      set(MusicalSpi::PickupPosition,16000);set(MusicalSpi::RightPickupPosition,47000);
      set(MusicalSpi::StereoWidth,40000);
      set(MusicalSpi::ExcitationMode,MusicalSpi::kEbow);
      set(MusicalSpi::BowForce,39321);set(MusicalSpi::BowSpeed,24903);
      set(MusicalSpi::ContactMode,mode);set(MusicalSpi::Clearance,65535);
      set(MusicalSpi::ContactStrength,strength);
      MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=1;
      e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
      std::vector<double> samples(350*kBlockFrames);
      const auto allocations=allocationCount();
      for(unsigned b=0;b<350;++b){
        const auto* audio=render();
        for(unsigned i=0;i<kBlockFrames;++i)samples[b*kBlockFrames+i]=audio[2*i]/2147483648.;
      }
      assert(allocationCount()==allocations&&!telemetry().boundedSamples&&!telemetry().limitedBlocks);
      stop();return samples;
    };
    const auto dry=phrase(0,0),wet=phrase(32768,32768);
    assert(phrase(32768,0)==dry);
    double signal=0,difference=0;
    for(unsigned i=0;i<dry.size();++i){
      signal+=dry[i]*dry[i];
      difference+=(wet[i]-dry[i])*(wet[i]-dry[i]);
    }
    // Keep the added ring between -20 and -6 dB relative to the dry note.
    assert(difference>signal*.01 && difference<signal*.25);
  }
  // Every contact mode can begin on release without affecting held notes.
  for(unsigned mode=1;mode<=4;++mode){const auto kernel=Sound::Physical;
    effectsForNextPrepare(0);assert(prepare(kernel));const auto allocations=allocationCount();
    auto setting=[&](unsigned id,unsigned value){MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;event(e);};
    setting(MusicalSpi::ContactStart,65535);setting(MusicalSpi::ContactMode,unsigned(std::round(mode*65535.f/4)));setting(MusicalSpi::Clearance,0);setting(MusicalSpi::ContactStrength,50000);setting(MusicalSpi::MarbleRate,40000);setting(MusicalSpi::Gravity,65535);setting(MusicalSpi::ReleaseTime,63000);
    MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    for(unsigned b=0;b<200;++b)render();assert(telemetry().contactCollisions==0);
    e.kind=MusicalSpi::Off;event(e);for(unsigned b=0;b<200;++b)render();assert(telemetry().contactCollisions>0);
    assert(allocationCount()==allocations&&!telemetry().boundedSamples);stop();
  }
  // Compare sparse coefficient refresh against recomputing every group
  // on every source change, through pitch changes and release.
  {
    const auto phrase=[](bool full, unsigned mode){
      effectsForNextPrepare(0);assert(prepare(Sound::Physical));
      PhysicalModel::parameter(MusicalSpi::ExcitationMode,mode*.5f);
      PhysicalModel::parameter(MusicalSpi::ContactMode,.5f);
      PhysicalModel::connect(MusicalSpi::PickupPosition,1,25000);
      PhysicalModel::connect(MusicalSpi::Loss,6,6000);
      PhysicalModel::connect(MusicalSpi::Drive,7,16000);
      PhysicalModel::connect(MusicalSpi::BowForce,8,23000);
      PhysicalModel::connect(MusicalSpi::ContactDamping,5,18000);
      auto& groups=PhysicalModulation::workspace().targets;
      assert((groups.pickups&2) && !(groups.tuning&2));
      assert((groups.tuning&64) && (groups.pickups&64));
      if(full)groups={65535,65535,65535,65535,65535};
      MusicalSpi::Event e{};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=99;
      e.value=MusicalSpi::logHzForHz(196);event(e);
      std::vector<int32_t> audio;
      for(unsigned b=0;b<180;++b){
        if(b==70){e.kind=MusicalSpi::Retune;e.value=MusicalSpi::logHzForHz(220);event(e);}
        if(b==120){e.kind=MusicalSpi::Off;e.velocity=64;event(e);}
        if(b<120){e.kind=MusicalSpi::Pressure;e.pressure=(b*1733)%65536;event(e);}
        PhysicalModel::controller(float(b%31)/31,float(b%17)/17);
        const auto* out=render();audio.insert(audio.end(),out,out+2*kBlockFrames);
      }
      assert(!telemetry().boundedSamples && !telemetry().rejected);
      stop();return audio;
    };
    for(unsigned mode:{0u,2u})assert(phrase(false,mode)==phrase(true,mode));
  }
  // Generated routes across the 32-bit boundary publish together. Direct
  // and Level advance sources but never request a physical coefficient ramp.
  {
    using namespace PhysicalModulation;
    static_assert(destinationBit(63)==0x8000000000000000ULL);
    effectsForNextPrepare(0);assert(prepare(Sound::Physical));
    PhysicalModulation::begin();
    rest(0);  // As with a recording in use.
    connect(MusicalSpi::SampleDirect,5,32000);
    connect(MusicalSpi::OutputLevel,6,32000);
    assert(mask()==0);
    PhysicalModulation::commit();
    assert(mask()==((1ULL<<32)|(1ULL<<7)) && any() && !modulatesTargets());
    connect(MusicalSpi::ContactStart,6,16000);
    assert(mask()==((1ULL<<32)|(1ULL<<31)|(1ULL<<7)) && modulatesTargets());
    connect(MusicalSpi::SampleDirect,5,0);
    assert(mask()==((1ULL<<31)|(1ULL<<7)));
    stop();
  }
  // A connection to a control the exciter or Contact leaves out waits: no
  // mask, no source and no sound, and it is back with its control.
  {
    using namespace MusicalSpi;
    const auto row=[](unsigned id){return PhysicalModulation::used(id);};
    effectsForNextPrepare(0);assert(prepare(Sound::Physical));
    assert(!row(Clearance));  // Contact is off, with Pressure on Clearance.
    const auto rests=PhysicalModulation::workspace().sources;
    PhysicalModel::connect(BowSpeed,6,20000);PhysicalModel::connect(Clearance,6,20000);PhysicalModel::connect(MarbleRate,6,20000);
    PhysicalModel::modSetting(PhysicalPitch::kSpringRoutes+BowSpeed,65535);
    assert(PhysicalModulation::mask()==0&&PhysicalModulation::workspace().sources==rests);
    PhysicalModel::connect(Hardness,0,20000);assert(row(Hardness)==1);
    PhysicalModel::parameter(ExcitationMode,1);
    assert(row(BowSpeed)==(1u<<6|PhysicalModulation::kSpringBit)&&!row(Hardness)&&PhysicalModulation::mask()==PhysicalModulation::destinationBit(BowSpeed));
    PhysicalModel::parameter(ContactMode,.5f);assert(row(Clearance)==(1u<<1|1u<<6)&&!row(MarbleRate));
    PhysicalModel::parameter(ContactMode,1);assert(!row(Clearance)&&row(MarbleRate)==1u<<6);
    // A whole sound settles once, as it lands.
    PhysicalModel::beginPreset();PhysicalModel::parameter(ExcitationMode,0);PhysicalModel::parameter(ContactMode,0);assert(row(BowSpeed));
    PhysicalModel::commitPreset();assert(!row(BowSpeed)&&!row(MarbleRate)&&row(Hardness)==1);
    stop();
    const auto phrase=[](bool waiting){
      effectsForNextPrepare(0);assert(prepare(Sound::Physical));
      if(waiting)for(unsigned id:{unsigned(BowForce),unsigned(BowSpeed),unsigned(Clearance),unsigned(MarbleRate),unsigned(SampleDirect)})PhysicalModel::connect(id,6,30000);
      Event e;e.kind=On;e.id=1;e.generation=1;e.velocity=90;e.value=logHzForHz(220);event(e);
      std::vector<int32_t> out;for(unsigned b=0;b<120;++b){const auto* audio=render();out.insert(out.end(),audio,audio+2*kBlockFrames);}
      stop();return out;
    };
    assert(phrase(true)==phrase(false));
  }
  // Load through the SPI staging path. The active route stays linear until
  // commit. Two modifiers multiply and an LFO used only as a modifier runs.
  {
    effectsForNextPrepare(0);assert(prepare(Sound::Physical));
    constexpr unsigned id=MusicalSpi::BowSpeed,cell=id*12+1;
    PhysicalModel::parameter(MusicalSpi::ExcitationMode,1);
    PhysicalModulation::connect(id,1,65536);
    Modulation::Sources in{};
    in.value[Modulation::Pressure]=.5f;in.value[Modulation::Velocity]=.75f;in.value[Modulation::Lfo2]=.25f;
    auto read=[&](){return PhysicalModulation::sum(id,~0u,in);};
    PhysicalMatrix::Patch patch;auto* w=patch.words;
    for(unsigned i=0;i<4;++i)WavetableSynth::straightCurve(w+PhysicalMatrix::kCurveBase+25*i);
    w[0]=1024+cell;w[PhysicalMatrix::kCurveBase+2]=32768;
    w[48]=1+cell;w[49]=16;w[50]=32767;
    w[51]=1+cell;w[52]=11;w[53]=uint16_t(-32767);
    w[1]=1024+PhysicalMatrix::kKey+id;
    w[57]=1+PhysicalMatrix::kKey+id;w[58]=Modulation::kPhysicalKey;w[59]=32767;
    w[54]=1+PhysicalMatrix::kRack;w[55]=3;w[56]=32767;
    // And one on a rack connection added since (X tilt to the delay's Time),
    // whose cell follows every released one.
    w[60]=1+PhysicalMatrix::rackCellAt(20*SynthFx::kSources);w[61]=3;w[62]=32767;
    assert(patch.valid());
    MusicalSpi::Event e;e.kind=MusicalSpi::PresetBegin;event(e);
    for(unsigned i=0;i<PhysicalMatrix::kWords;i+=4){
      e.kind=MusicalSpi::MatrixWords;e.id=MusicalSpi::kMatrixStart+i;
      e.value=int32_t(w[i]|uint32_t(w[i+1])<<16);e.generation=w[i+2]|uint32_t(w[i+3])<<16;event(e);
    }
    assert(read()==.5f);
    e={};e.kind=MusicalSpi::PresetCommit;event(e);
    assert(std::abs(read()-.25f*.375f*.75f)<.00001f);
    assert(PhysicalModulation::workspace().secondActive()&&PhysicalModulation::modulatesTargets());
    PhysicalModulation::setting(PhysicalPitch::kKeyRoutes+id,65535);
    in.value[Modulation::KeyTracking]=.5f;
    assert(std::abs(read()-(.25f*.375f*.75f+.25f*.5f))<.00001f);
    float scale[SynthFx::kTargets][SynthFx::kSources];in.value[Modulation::TiltX]=.625f;
    assert(PhysicalModulation::rackScale(scale,in)&&scale[0][0]==.625f&&scale[1][0]==1);
    assert(SynthFx::kTargetIds[20]==SynthFx::kDelayRow*4+SynthFx::kDelayTime&&scale[20][0]==.625f&&scale[20][1]==1&&scale[21][0]==1);
    stop();
  }
  // The real voice path receives source settings and both routes, including
  // a per-voice envelope before summing. Exercise both arithmetic kernels.
  {const auto kernel=Sound::Physical;
    effectsForNextPrepare(0);assert(prepare(kernel));
    const auto allocations=allocationCount();
    auto send=[&](unsigned kind,unsigned id,int value,unsigned source=0){MusicalSpi::Event e;e.kind=kind;e.id=id;e.value=value;e.velocity=source;event(e);};
    send(MusicalSpi::Parameter,MusicalSpi::ExcitationMode,65535);
    send(MusicalSpi::Parameter,MusicalSpi::BowForce,50000);
    send(MusicalSpi::ModSetting,0,45000);send(MusicalSpi::ModSetting,3,35000);
    send(MusicalSpi::ModSetting,9,65535);send(MusicalSpi::ModSetting,15,18000);
    send(MusicalSpi::ModRoute,MusicalSpi::OutputLevel,65536,0);
    send(MusicalSpi::ModRoute,MusicalSpi::PickupPosition,26000,1);
    MusicalSpi::Event note;note.kind=MusicalSpi::On;note.id=1;note.generation=1;note.velocity=100;note.value=MusicalSpi::logHzForHz(220);event(note);
    double early=0,late=0;for(unsigned b=0;b<400;++b){const auto* samples=render();for(unsigned i=0;i<kBlockFrames*2;++i){double x=double(samples[i])/2147483648.;assert(std::isfinite(x)&&std::abs(x)<=.841);if(b<10)early+=x*x;if(b>250&&b<260)late+=x*x;}}
    assert(late>early*2 && late>0);assert(telemetry().modulationBlocks>=400 && telemetry().modulationMask==(1u<<7|1u<<5));
    note.kind=MusicalSpi::Off;event(note);for(unsigned b=0;b<500;++b)render();
    assert(allocationCount()==allocations&&!telemetry().boundedSamples);
    panic();stop();
  }
  // Every connection can be read either way, from whichever table its depth
  // came in: the same source, range and depth always sound the same.
  {using namespace Modulation;
    const auto play=[&](auto edit){
      effectsForNextPrepare(0);assert(prepare(Sound::Physical));
      auto send=[&](unsigned kind,unsigned id,int32_t value,unsigned source=0){MusicalSpi::Event e;e.kind=MusicalSpi::Kind(kind);e.id=id;e.value=value;e.velocity=source;event(e);};
      send(MusicalSpi::ModSetting,8,50000);send(MusicalSpi::ModSetting,PhysicalPitch::kSecondMod+8,50000);edit(send);
      MusicalSpi::Event note;note.kind=MusicalSpi::On;note.id=1;note.generation=1;note.velocity=30;note.value=MusicalSpi::logHzForHz(220);event(note);
      std::vector<int32_t> out;for(unsigned b=0;b<120;++b){const auto* samples=render();for(unsigned i=0;i<kBlockFrames*2;++i){assert(std::abs(double(samples[i]))<=.841*2147483648.);out.push_back(samples[i]);}}
      assert(!telemetry().boundedSamples);panic();stop();return out;};
    const unsigned id=MusicalSpi::PickupPosition;
    const auto velocity=[&](unsigned range){return play([&](auto& send){send(MusicalSpi::Route,id,depthWord(40000,range),0);});};
    const auto natural=velocity(SourceRange);assert(velocity(Unipolar)==natural&&velocity(Bipolar)!=natural);
    const auto swing=[&](unsigned range){return play([&](auto& send){send(MusicalSpi::ModRoute,id,depthWord(30000,range),1);});};
    const auto lfo=swing(SourceRange);assert(swing(Bipolar)==lfo&&swing(Unipolar)!=lfo);
    // LFO 2, whose depth and range are settings, set up as LFO 1 is.
    const auto second=[&](unsigned range){return play([&](auto& send){
      for(unsigned i=0;i<Modulators::kSettings;++i)send(MusicalSpi::ModSetting,PhysicalPitch::kSecondMod+i,i==8?50000:MusicalSpi::defaultModSetting(i));
      const unsigned at=PhysicalPitch::secondRangeIndex(id,1);
      send(MusicalSpi::ModSetting,PhysicalPitch::kRanges+at/8,int32_t(range<<(2*(at%8))));
      send(MusicalSpi::ModSetting,PhysicalPitch::secondRouteWord(id,1),32768+15000);});};
    const auto close=[](const auto& a,const auto& b){double error=0,power=0;for(size_t i=0;i<a.size();++i){const double d=double(a[i])-b[i];error+=d*d;power+=double(a[i])*a[i];}return error<1e-6*power;};
    assert(close(lfo,second(Bipolar))&&close(swing(Unipolar),second(Unipolar))&&!close(second(Bipolar),second(Unipolar)));
    // Pitch from velocity: a soft note is flat when read either side of the middle.
    const auto pitch=[&](unsigned range){return play([&](auto& send){const unsigned at=PhysicalPitch::pitchRangeIndex(0);
      send(MusicalSpi::ModSetting,PhysicalPitch::kRanges+at/8,int32_t(range<<(2*(at%8))));send(MusicalSpi::ModSetting,PhysicalPitch::pitchRouteWord(0),65535);});};
    assert(pitch(Unipolar)==pitch(SourceRange)&&pitch(Bipolar)!=pitch(SourceRange));
    // Level swings about unity, or an envelope closes it.
    const auto level=[&](unsigned range,unsigned source){return play([&](auto& send){send(MusicalSpi::ModRoute,MusicalSpi::OutputLevel,depthWord(50000,range),source);});};
    assert(level(Unipolar,0)==level(SourceRange,0)&&level(Bipolar,0)!=level(SourceRange,0)&&level(Unipolar,1)!=level(Bipolar,1));
    // Every source moves a note's volume. Velocity 30 of 127 and no pressure at
    // +100% follow the source; -100% turns those same notes up.
    const auto rms=[](const std::vector<int32_t>& a){double e=0;for(auto v:a)e+=double(v)*v;return std::sqrt(e/a.size());};
    const auto route=[&](unsigned source,int32_t depth){return rms(play([&](auto& send){
      send(MusicalSpi::Parameter,MusicalSpi::OutputLevel,8000);send(MusicalSpi::Route,MusicalSpi::OutputLevel,depth,source);}));};
    const double plain=route(0,0),soft=route(0,65536),loud=route(0,-65536);
    assert(std::abs(soft/plain-30/127.)<.02&&std::abs(loud/plain-(2-30/127.))<.05);
    assert(route(1,65536)<1e-3*plain&&route(1,32768)<.51*plain&&route(1,32768)>.49*plain&&std::abs(route(2,65536)/plain-1)<1e-6);
    // An envelope's shape survives a soft note: the two scale each other.
    const auto shaped=[&](bool velocity){return rms(play([&](auto& send){
      send(MusicalSpi::Parameter,MusicalSpi::OutputLevel,8000);send(MusicalSpi::ModSetting,0,0);send(MusicalSpi::ModSetting,1,20000);send(MusicalSpi::ModSetting,2,20000);
      send(MusicalSpi::ModRoute,MusicalSpi::OutputLevel,65536,0);if(velocity)send(MusicalSpi::Route,MusicalSpi::OutputLevel,65536,0);}));};
    assert(std::abs(shaped(true)/shaped(false)-30/127.)<.02);
  }
  effectsForNextPrepare(0);
  assert(prepare(Sound::Physical));
  // A source can drive many controls.
  PhysicalModel::beginPreset();
  for(unsigned id : {2u,4u,7u,9u,13u,16u})PhysicalModel::connect(id,5,6554);
  PhysicalModel::commitPreset();assert(PhysicalModulation::workspace().connections.words[16][5]==6554);
  stop();
  // Drive the real Physical DSP from the same bounded arp scheduler used by main.
  // This proves ownership/safety/allocation behavior, not RP2350 wall-time capacity.
  for(unsigned mode : {0u,5u}) {
    effectsForNextPrepare(0);assert(prepare(Sound::Physical));const auto allocations=allocationCount();
    MusicalSpi::Event fx;fx.kind=MusicalSpi::FxBegin;event(fx);fx.kind=MusicalSpi::FxOrder;fx.value=1|(2<<4)|(3<<8)|(4<<12);event(fx);fx={};fx.kind=MusicalSpi::FxCommit;event(fx);
    struct ArpSink {
      uint32_t generations[8]={};unsigned notes=0;
      bool on(unsigned slot,const Arpeggio::Voice& v,uint32_t timestamp){MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=slot+1;e.generation=++generations[slot];e.value=MusicalSpi::logHzForMidi(v.pitch);e.velocity=v.velocity;e.timestamp_us=timestamp;SynthEngine::event(e);e.kind=MusicalSpi::Pressure;e.pressure=v.tone.pressure;SynthEngine::event(e);++notes;return true;}
      void off(unsigned slot,const Arpeggio::Voice&){MusicalSpi::Event e;e.kind=MusicalSpi::Off;e.id=slot+1;e.generation=generations[slot];SynthEngine::event(e);}
      void pressure(unsigned slot,const Arpeggio::Voice& v){MusicalSpi::Event e;e.kind=MusicalSpi::Pressure;e.id=slot+1;e.generation=generations[slot];e.pressure=v.tone.pressure;SynthEngine::event(e);}
    } sink;
    Arpeggio::Engine arp;Arpeggio::Config config;config.values[Arpeggio::Enabled]=1;config.values[Arpeggio::Mode]=mode;config.values[Arpeggio::Bpm10]=2400;config.values[Arpeggio::Division]=5;for(auto& step:config.steps)step.ratchets=4;arp.configure(config,0,sink);
    const double pitches[]={48.125,55.25,60.5,64.75};const uint8_t channels[]={0,0,0,0};arp.on(0,pitches,channels,4,90,0,sink);arp.pressure(0,40000,sink);
    double energy=0;for(unsigned block=0;block<600;++block){arp.service(uint32_t(uint64_t(block)*kBlockFrames*1000000/kSampleRate),sink);const auto* samples=render();for(unsigned i=0;i<kBlockFrames*2;++i){const double x=double(samples[i])/2147483648.;assert(std::isfinite(x)&&std::abs(x)<=.841);energy+=x*x;}assert(heldVoices()<=8);}
    arp.clear(sink);assert(!heldVoices());for(unsigned block=0;block<100;++block)render();assert(sink.notes>100&&energy>0&&allocationCount()==allocations&&!telemetry().rejected&&!telemetry().boundedSamples);stop();
  }
  // Every rack engine owns one reverb and chorus through the shared rack, and
  // stopping returns every allocation.
  for(auto sound:{Sound::Physical,Sound::Wavetable}){
    const auto outstanding=SynthMemory::outstanding();
    assert(prepare(sound));
    stop();assert(SynthMemory::outstanding()==outstanding);
  }
  // Wavetable uses the same ordered effect kernels and retains no allocations
  // or history after panic/stop. Every exposed effect must alter real audio.
  {
    const auto saved=WavetableEngine::patch();
    // cell (row * 4 + parameter) optionally sets one more rack value, and
    // target a route to that target from Expression, which rests at full.
    auto energy=[&](unsigned effect,int cell=-1,unsigned value=0,int target=-1,int depth=0){
      assert(prepare(Sound::Wavetable));
      MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
      e={};e.kind=MusicalSpi::FxParameter;e.id=0;e.value=50000;event(e);
      e.id=1;e.value=65535;event(e);e.id=9;e.value=65535;event(e);
      e.id=20;e.value=20000;event(e);e.id=22;e.value=65535;event(e);
      if(cell>=0){e.id=uint16_t(cell);e.value=int32_t(value);event(e);}
      if(target>=0){e={};e.kind=MusicalSpi::FxRoute;e.id=uint16_t(target);e.velocity=4;e.value=depth;event(e);}
      e={};e.kind=MusicalSpi::FxOrder;e.value=effect;event(e);
      e={};e.kind=MusicalSpi::FxCommit;event(e);
      for(unsigned b=0;b<20;++b)render();
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
      const auto allocations=allocationCount();double sum=0;
      for(unsigned b=0;b<150;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i){const double x=out[i]/2147483648.;sum+=x*x;assert(std::abs(x)<1);}}
      assert(allocationCount()==allocations&&telemetry().rejected==0);
      panic();for(unsigned b=0;b<12;++b){const auto* out=render();for(unsigned i=0;i<kBlockFrames*2;++i)assert(out[i]==0);}
      assert(telemetry().fxOrder==effect);stop();assert(telemetry().fxOrder==effect);return sum;
    };
    const auto dry=energy(0);assert(dry>0);
    constexpr int kEqLow=SynthFx::kEq*4,kEqMid=kEqLow+1,kEqHigh=kEqLow+3,kInput=SynthFx::kShared*4+SynthFx::kInputGain,kRoom=SynthFx::kShared*4+SynthFx::kRoomSize;
    // The crusher is set to two bits: its default keeps the energy and changes the shape.
    for(unsigned effect=1;effect<=SynthFx::kEffects;++effect){const double changed=effect==SynthFx::kCrusher?energy(effect,SynthFx::kCrusherRow*4,4000):energy(effect,effect==SynthFx::kEq?kEqLow:-1,60000);if(std::abs(changed-dry)<=dry*.001)std::cerr<<"Effect "<<effect<<" left the sound unchanged: "<<changed/dry<<"\n";assert(std::abs(changed-dry)>dry*.001);}
    // A flat EQ leaves the sound as it was; each band raises and lowers it.
    assert(std::abs(energy(SynthFx::kEq)-dry)<dry*1e-4);
    for(int band:{kEqLow,kEqMid,kEqHigh}){
      const double boost=energy(SynthFx::kEq,band,65535)/dry,cut=energy(SynthFx::kEq,band,0)/dry;
      std::cout<<"EQ band "<<band-kEqLow<<" energy: +12 dB x"<<boost<<", -12 dB x"<<cut<<'\n';
      // The test sound has little above the high shelf's corner, and the
      // second-order shelf leaves less of a skirt below it.
      assert(band==kEqHigh?boost>1.0005&&cut<.9998:boost>1.01&&cut<.999);
    }
    // Input gain acts with or without effects: silence at zero, nothing at
    // unity, more level above it.
    assert(energy(0,kInput,0)<dry*1e-3&&energy(0,kInput,SynthFx::kInputUnity)==dry&&energy(0,kInput,65535)>dry*1.5);
    assert(SynthFx::inputGain(0)==0&&SynthFx::inputGain(SynthFx::kInputUnity)==1&&std::abs(SynthFx::inputGain(65535)-4)<1e-6f);
    // Input gain is a modulation target: Expression at full with a full
    // negative depth closes it, and a positive one opens it past unity.
    {const int inputTarget=SynthFx::target(kInput);assert(inputTarget==16);
     assert(energy(0,-1,0,inputTarget,-65536)<dry*1e-3&&energy(0,-1,0,inputTarget,20000)>dry*1.5);}
    // The delay's four knobs are targets, the last in the rack. Expression at
    // full with a full negative depth closes its Mix, leaving the dry sound.
    // With Sync on, a source on Time picks another note length: the repeat
    // lands elsewhere.
    {constexpr int kTime=SynthFx::kDelayRow*4+SynthFx::kDelayTime,kMix=SynthFx::kDelayRow*4+SynthFx::kDelayMix,kSync=SynthFx::kDelayRow2*4+SynthFx::kDelaySync;
     for(int i=0;i<4;++i)assert(SynthFx::target(kTime+i)==20+i);
     const double delayed=energy(SynthFx::kDelay),closed=energy(SynthFx::kDelay,-1,0,SynthFx::target(kMix),-65536);
     std::cout<<"Delay: x"<<delayed/dry<<" of dry; with Mix moved to zero x"<<closed/dry<<"\n";
     // The rack smooths a moved value over a few blocks, so a trace of the mix it started from remains.
     assert(std::abs(delayed-dry)>dry*.1&&std::abs(closed-dry)<dry*.01);
     const double synced=energy(SynthFx::kDelay,kSync,1),moved=energy(SynthFx::kDelay,kSync,1,SynthFx::target(kTime),30000);
     assert(std::abs(synced-moved)>dry*.001);}
    // Output gain follows the rack: silent at zero, untouched at unity, and at
    // -12 dB a hard-clipping distortion ahead of it sounds the same, 12 dB down.
    {constexpr int kOutput=SynthFx::kOutputRow*4+SynthFx::kOutputGain;const unsigned quarter=unsigned(std::lround(65535*std::cbrt(.25/4)));
     assert(energy(0,kOutput,0)==0&&energy(0,kOutput,SynthFx::kGainUnity)==dry);
     const double clipped=energy(1),down=energy(1,kOutput,quarter);assert(std::abs(down/clipped-1/16.)<.004);}
    // Bitcrusher: nothing at zero mix; fewer bits and a lower rate each change
    // the sound, and every setting stays finite and bounded.
    {constexpr int kBits=SynthFx::kCrusherRow*4,kRate=kBits+1,kMix=kBits+2;
     {const double unmixed=energy(SynthFx::kCrusher,kMix,0)/dry;std::cout<<"Bitcrusher at zero mix: x"<<unmixed<<" of dry\n";assert(std::abs(unmixed-1)<1e-3);}
     const double coarse=energy(SynthFx::kCrusher,kBits,0),slow=energy(SynthFx::kCrusher,kRate,0),clean=energy(SynthFx::kCrusher,kRate,65535);
     assert(std::abs(coarse-dry)>dry*.05&&std::abs(slow-clean)>dry*.001);
     assert(std::abs(SynthFx::crusherBits(1)-16)<1e-5f&&std::abs(SynthFx::crusherBits(0)-1)<1e-6f&&std::abs(SynthFx::crusherHz(1)-44100)<1&&std::abs(SynthFx::crusherHz(0)-500)<.01f);}
    // The EQ's second bell and its corners and widths act like the first three bands.
    {constexpr int kBell2=SynthFx::kEqRow2*4+3,kLowHz=SynthFx::kEqRow2*4,kQ=SynthFx::kEqRow2*4+2;
     assert(energy(SynthFx::kEq,kBell2,65535)>dry*1.01&&energy(SynthFx::kEq,kBell2,0)<dry*.999);
     // With a flat EQ neither a corner nor a width changes anything.
     assert(std::abs(energy(SynthFx::kEq,kLowHz,65535)-dry)<dry*1e-4&&std::abs(energy(SynthFx::kEq,kQ,65535)-dry)<dry*1e-4);
     assert(std::abs(SynthFx::eqLowHz(SynthFx::kEqDefaults2[0]/65535.f)-200)<.2f&&std::abs(SynthFx::eqHighHz(SynthFx::kEqDefaults2[1]/65535.f)-4000)<1&&std::abs(SynthFx::eqQ(SynthFx::kEqDefaults2[2]/65535.f)-.9f)<1e-3f);}
    // Room size is its own control: the same decay in a small room differs.
    assert(std::abs(energy(2,kRoom,0)-energy(2))>dry*1e-4);
    // Ensemble voices (two or four taps) are distinct; an invalid voice count
    // or effect id is refused without changing the active rack.
    auto ensemble=[&](unsigned voices,unsigned order){
      assert(prepare(Sound::Wavetable));
      MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
      e={};e.kind=MusicalSpi::FxParameter;e.id=24;e.value=65535;event(e);e.id=26;e.value=voices;event(e);
      e={};e.kind=MusicalSpi::FxOrder;e.value=order;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
      std::vector<double> out;for(unsigned b=0;b<60;++b){const auto* o=render();for(unsigned i=0;i<kBlockFrames*2;++i)out.push_back(o[i]/2147483648.);}
      const auto t=telemetry();stop();return std::make_pair(out,t);};
    const auto two=ensemble(0,6),four=ensemble(1,6);
    assert(two.second.fxOrder==6&&four.second.fxOrder==6&&!two.second.rejected&&!four.second.rejected);
    double difference=0;for(size_t i=0;i<two.first.size();++i)difference+=std::abs(two.first[i]-four.first[i]);assert(difference>1);
    assert(ensemble(2,6).second.rejected==1&&ensemble(0,6|6<<4).second.fxOrder==0);
    // Splitting per-channel effects across both cores changes nothing: every
    // order, including reverb and ensemble boundaries, renders bit-identically.
    for(auto order:{std::vector<unsigned>{1,3,4,5,2,6},{5,4},{2,5,6,1},{6,1,2,3,4,5,7},{7,4},{3}}){
      auto run=[&](Sound sound,bool split){
        SynthRack::split(split);assert(prepare(sound));
        MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
        for(unsigned id:{0u,1u,4u,9u,12u,16u,20u,22u,24u,25u,28u,29u,31u}){e={};e.kind=MusicalSpi::FxParameter;e.id=id;e.value=50000;event(e);}
        uint32_t bits=0,i=0;for(auto id:order)bits|=id<<(4*i++);
        e={};e.kind=MusicalSpi::FxOrder;e.value=int32_t(bits);event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
        for(unsigned b=0;b<12;++b)render();
        for(unsigned n=0;n<3;++n){e={};e.kind=MusicalSpi::On;e.id=n+1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220*(n+1));event(e);}
        std::vector<int32_t> out;for(unsigned b=0;b<80;++b){const auto* o=render();out.insert(out.end(),o,o+kBlockFrames*2);}
        assert(telemetry().fxOrder==bits);stop();SynthRack::split(true);return out;};
      for(auto sound:{Sound::Wavetable,Sound::Physical}){const auto both=run(sound,true),one=run(sound,false);assert(both==one);}
    }
    // The Ensemble's frames split across both cores render bit-identically,
    // with two and with four voices.
    for(unsigned voices:{0u,1u}){
      auto run=[&](bool split){
        SynthRack::split(split);assert(prepare(Sound::Wavetable));
        MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);
        for(unsigned id:{24u,25u,27u}){e={};e.kind=MusicalSpi::FxParameter;e.id=id;e.value=50000;event(e);}
        e={};e.kind=MusicalSpi::FxParameter;e.id=26;e.value=int32_t(voices);event(e);
        e={};e.kind=MusicalSpi::FxOrder;e.value=6;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
        for(unsigned n=0;n<3;++n){e={};e.kind=MusicalSpi::On;e.id=n+1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220*(n+1));event(e);}
        std::vector<int32_t> out;for(unsigned b=0;b<120;++b){const auto* o=render();out.insert(out.end(),o,o+kBlockFrames*2);}
        assert(telemetry().fxOrder==6);stop();SynthRack::split(true);return out;};
      const auto both=run(true),one=run(false);assert(both==one);
    }
    // A warm replacement starts from an empty rack, keeps its allocations and
    // takes the edits main sends: what a sound may cost is main's to judge.
    {
      using namespace WavetableSynth;auto& p=WavetableEngine::patch();const auto saved=p;p=initial();
      assert(prepare(Sound::Wavetable));
      MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;event(e);e={};e.kind=MusicalSpi::FxOrder;e.value=1;event(e);e={};e.kind=MusicalSpi::FxCommit;event(e);
      for(unsigned b=0;b<12;++b)render();assert(telemetry().fxOrder==1);
      const auto rejected=telemetry().rejected,allocations=allocationCount();
      e={};e.kind=MusicalSpi::EngineEdit;
      resetForPreset();assert(telemetry().fxOrder==0&&allocationCount()==allocations);
      e.id=Unison;e.value=optionValue(Unison,4);event(e);
      e.id=WarpMode;e.value=optionValue(WarpMode,WarpBendUp);event(e);
      e.id=Resonator;e.value=optionValue(Resonator,ResonatorCustom);event(e);
      assert(telemetry().rejected==rejected&&p.parameters[Resonator]==e.value);
      stop();p=saved;
    }
    WavetableEngine::patch()=saved;
  }
  // One published worker task survives repeated host/backend replacement and
  // failed preparation without retaining voices, allocations or overlay state.
  {
    const auto baseline=SynthMemory::outstanding();
    for(unsigned cycle=0;cycle<3;++cycle)for(auto sound:{Sound::Wavetable,Sound::Physical}){
      assert(prepare(sound));const auto allocated=allocationCount();
      const bool strings=sound==Sound::Physical;
      if (strings) {
        assert(preparation().warmupBlocks==2*PhysicalEngine::kVoiceSlots && heldVoices()==0);
        const auto* idle=render();
        assert(idle && std::all_of(idle,idle+2*kBlockFrames,[](int32_t sample){return sample==0;}));
      }
      MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=cycle+1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
      bool firstAttack=false;
      for(unsigned b=0;b<8;++b) {
        const auto* out=render();assert(out);
        if (strings&&b<3) firstAttack|=std::any_of(out,out+2*kBlockFrames,[](int32_t sample){return sample!=0;});
      }
      assert(!strings||firstAttack);
      panic();for(unsigned b=0;b<4;++b){const auto* out=render();for(unsigned n=0;n<kBlockFrames*2;++n)assert(out[n]==0);}
      assert(allocationCount()==allocated);stop();assert(SynthMemory::outstanding()==baseline);
    }
    SynthMemory::failHeapForTest(true);assert(!prepare(Sound::Wavetable));SynthMemory::failHeapForTest(false);
    assert(SynthMemory::outstanding()==baseline&&EngineMemory::usedBytes()==0);
  }
  // The shared large ring preserves full-rate fractional bass tuning and
  // held-note identity when its loan moves between voices.
  {const auto sound=Sound::Physical;
    assert(prepare(sound));
    MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::Decay;e.value=65535;event(e);
    e.id=MusicalSpi::Loss;e.value=0;event(e);e.id=MusicalSpi::Stiffness;e.value=0;event(e);
    unsigned voice=0;
    for(double hz:{6.003,8.1758,12.253,20.003,29.999,30.001}){
      panic();e={};e.kind=MusicalSpi::On;e.id=1;e.generation=700;e.velocity=110;e.value=MusicalSpi::logHzForHz(hz);event(e);
      std::vector<double> samples;
      for(unsigned b=0;b<1100;++b){const auto* out=render16();for(unsigned n=0;n<kBlockFrames;++n)samples.push_back(out[2*n]);}
      for(unsigned osc=0;osc<PhysicalEngine::kVoiceSlots;++osc)if(PhysicalModel::audible(osc))voice=osc;
      const double measured=phaseFrequency(samples,hz);
      std::cout<<"Full-rate bass pitch "<<hz<<" error Hz="<<measured-hz<<std::endl;
      if(hz<30)assert(PhysicalModel::bassVoice()==int(voice));
      assert(std::abs(measured-hz)<.004);
    }
    const auto onset=PhysicalModel::voice(voice).since;const auto allocated=allocationCount();
    for(double hz:{25.,12.,17.,34.,8.,70.}){
      e={};e.kind=MusicalSpi::Retune;e.id=1;e.generation=700;e.value=MusicalSpi::logHzForHz(hz);event(e);
      double edge=0,previous=0;
      for(unsigned b=0;b<40;++b){const auto* out=render();for(unsigned n=0;n<kBlockFrames;++n){const double x=double(out[2*n])/2147483648.;if(b||n)edge=std::max(edge,std::abs(x-previous));previous=x;}}
      std::cout<<"Full-rate bass transition "<<hz<<" step="<<edge<<std::endl;
      assert(edge<.025&&PhysicalModel::voice(voice).since==onset&&heldVoices()==1);
    }
    assert(allocationCount()==allocated&&!telemetry().boundedSamples);
    panic();
    for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=701+i;e.velocity=100;e.value=MusicalSpi::logHzForHz(i?55*std::pow(2.,i-1):29.1);event(e);}
    for(unsigned b=0;b<10;++b)render();
    for(double hz:{34.,25.,6.2,17.}){
      e={};e.kind=MusicalSpi::Retune;e.id=1;e.generation=701;e.value=MusicalSpi::logHzForHz(hz);event(e);
      for(unsigned b=0;b<40;++b)render();
      assert(heldVoices()==8&&allocationCount()==allocated&&!telemetry().boundedSamples);
    }
    // The newest bass replaces the old one even with all eight held slots used.
    e={};e.kind=MusicalSpi::On;e.id=99;e.generation=900;e.velocity=100;e.value=MusicalSpi::logHzForHz(12.25);event(e);
    assert(heldVoices()==8);for(unsigned b=0;b<20;++b)render();
    e.kind=MusicalSpi::Off;e.id=1;e.generation=701;event(e);assert(heldVoices()==8);
    e.id=99;e.generation=900;event(e);assert(heldVoices()==7);
    // Reclaiming a loan after an upward retune preserves the upper voice.
    panic();
    for(unsigned i=0;i<2;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=910+i;e.velocity=110;e.value=MusicalSpi::logHzForHz(i?220:12.25);event(e);}
    for(unsigned b=0;b<80;++b)render();
    e={};e.kind=MusicalSpi::Retune;e.id=1;e.generation=910;e.value=MusicalSpi::logHzForHz(220);event(e);
    e.id=2;e.generation=911;e.value=MusicalSpi::logHzForHz(12.25);event(e);
    double previous=0,edge=0;
    for(unsigned b=0;b<40;++b){const auto* out=render();for(unsigned n=0;n<kBlockFrames;++n){const double x=double(out[2*n])/2147483648.;if(b||n)edge=std::max(edge,std::abs(x-previous));previous=x;}}
    std::cout<<"Bass loan peak step "<<edge<<std::endl;
    assert(edge<.06&&heldVoices()==2&&allocationCount()==allocated&&!telemetry().boundedSamples);
    // A global bend admits only the newer of two notes crossing 30 Hz.
    panic();for(unsigned i=0;i<2;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=920+i;e.velocity=100;e.value=MusicalSpi::logHzForHz(i?31:30.1);event(e);}
    for(unsigned b=0;b<30;++b)render();e={};e.kind=MusicalSpi::Bend;e.value=-2*65536;event(e);
    assert(heldVoices()==1);for(unsigned b=0;b<8;++b)render();
    e={};e.kind=MusicalSpi::Off;e.id=1;e.generation=920;event(e);assert(heldVoices()==1);
    e.id=2;e.generation=921;event(e);assert(heldVoices()==0);
    panic();e={};e.kind=MusicalSpi::Bend;event(e);
    for(unsigned i=0;i<2;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=930;e.velocity=110;e.value=MusicalSpi::logHzForHz(i?30.5:31);event(e);for(unsigned b=0;b<10;++b)render();}
    e={};e.kind=MusicalSpi::Off;e.id=2;e.generation=930;event(e);
    e={};e.kind=MusicalSpi::Bend;e.value=-2*65536;event(e);assert(heldVoices()==1);
    for(unsigned b=0;b<8;++b)render();unsigned audible=0;for(unsigned i=0;i<PhysicalEngine::kVoiceSlots;++i)audible+=PhysicalModel::audible(i);assert(audible==1);
    stop();
  }
  // Hard contact remains bounded in the large bass ring.
  {const auto sound=Sound::Physical;
    assert(prepare(sound));
    auto setting=[&](unsigned id,unsigned value){MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;event(e);};
    setting(MusicalSpi::ContactStrength,65535);setting(MusicalSpi::ContactMass,65535);
    setting(MusicalSpi::Gravity,65535);setting(MusicalSpi::Hardness,65535);setting(MusicalSpi::Clearance,0);
    const auto allocated=allocationCount();
    for(unsigned mode=1;mode<=3;++mode)for(double hz:{6.8,20.}){
      panic();setting(MusicalSpi::ContactMode,unsigned(std::round(mode*65535.f/4)));
      MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=799;e.velocity=127;e.value=MusicalSpi::logHzForHz(hz);event(e);
      for(unsigned b=0;b<300;++b)assert(render());
      assert(allocationCount()==allocated&&!telemetry().boundedSamples);
    }
    stop();
  }
  // The same Direct sample keeps its full-band level in the bass resonator.
  {const auto sound=Sound::Physical;
    auto directEnergy=[&](double hz,bool direct){
      effectsForNextPrepare(0);assert(prepare(sound));
      int16_t pcm[1600];for(unsigned i=0;i<1600;++i)pcm[i]=int16_t(5000*std::sin(2*M_PI*6000*i/16000));
      MusicalSpi::Event e;e.kind=MusicalSpi::SampleBegin;e.id=1600;e.value=int32_t(SampleProtocol::checksum(pcm,1600));event(e);
      for(unsigned i=0;i<1600;i+=2){e={};e.kind=MusicalSpi::SampleData;e.id=i;e.value=int32_t(uint32_t(uint16_t(pcm[i]))|(uint32_t(uint16_t(pcm[i+1]))<<16));event(e);}
      e={};e.kind=MusicalSpi::SampleCommit;event(e);e.kind=MusicalSpi::SampleLoop;e.id=0;e.value=1600;e.velocity=2;event(e);
      e={};e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=65535;e.pressure=direct?65535:0;event(e);
      e={};e.kind=MusicalSpi::On;e.id=1;e.generation=800;e.velocity=100;e.value=MusicalSpi::logHzForHz(hz);event(e);
      const auto allocated=allocationCount();std::vector<int32_t> out;
      for(unsigned b=0;b<120;++b){const auto* block=render();if(b>=20)out.insert(out.end(),block,block+2*kBlockFrames);}
      if(hz<30)assert(PhysicalModel::bassVoice()>=0);assert(allocationCount()==allocated&&!telemetry().boundedSamples);stop();return out;
    };
    double reference=0;
    for(double hz:{220.,20.,12.25}){
      const auto wet=directEnergy(hz,true),dry=directEnergy(hz,false);double re=0,im=0;
      for(unsigned n=0;n<wet.size()/2;++n){const double x=double(wet[2*n])-dry[2*n],phase=2*M_PI*6000*n/kSampleRate;re+=x*std::cos(phase);im+=x*std::sin(phase);}
      const double energy=std::hypot(re,im);if(!reference)reference=energy;
      std::cout<<"Low sample direct "<<hz<<" relative 6kHz="<<energy/reference<<std::endl;
      assert(std::abs(energy/reference-1)<.03);
    }
  }
  // Deterministic two-core stereo fixture for pickup workspace changes.
  {const auto sound=Sound::Physical;
    effectsForNextPrepare(0);assert(prepare(sound));const auto allocated=allocationCount();
    MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=MusicalSpi::StereoWidth;e.value=55000;event(e);
    for(unsigned i=0;i<8;++i){e={};e.kind=MusicalSpi::On;e.id=i+1;e.generation=88;e.velocity=75+i*6;e.value=MusicalSpi::logHzForHz(80+i*43);event(e);}
    uint64_t hash=14695981039346656037ull;
    for(unsigned b=0;b<100;++b){
      if(b==35){e={};e.kind=MusicalSpi::Off;e.id=2;e.generation=88;e.velocity=64;event(e);}
      if(b==36){e={};e.kind=MusicalSpi::On;e.id=9;e.generation=88;e.velocity=110;e.value=MusicalSpi::logHzForHz(371);event(e);}
      const auto* out=render();for(unsigned i=0;i<2*kBlockFrames;++i){uint32_t bits=uint32_t(out[i]);for(unsigned j=0;j<4;++j){hash^=uint8_t(bits>>(j*8));hash*=1099511628211ull;}}
    }
    std::cout<<"Pickup stereo fixture "<<unsigned(sound)<<" hash="<<hash<<std::endl;
    assert(allocationCount()==allocated);stop();
  }
  // Fragmented SRAM can prepare ten compact rings and the shared bass ring.
  {const auto sound=Sound::Physical;
    const auto baseline=SynthMemory::outstanding();
    SynthMemory::limitZeroedForTest(40*1024);
    assert(prepare(sound));
    SynthMemory::limitZeroedForTest(SIZE_MAX);
    assert(telemetry().modelMemoryBytes==196608&&telemetry().modelDelayAllocations==21);
    const auto allocations=allocationCount();
    MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);event(e);
    bool audible=false;
    for(unsigned block=0;block<8;++block){const auto* samples=render();assert(samples);audible|=std::any_of(samples,samples+2*kBlockFrames,[](int32_t sample){return sample!=0;});}
    assert(audible&&allocationCount()==allocations);stop();assert(SynthMemory::outstanding()==baseline);
  }
  assert(prepare(Sound::Physical));const auto warmAllocations=allocationCount();
  auto& preparedSample=SampleExciter::buffer();int16_t warmPcm[4]={0,12000,-12000,0};assert(preparedSample.begin(4,SampleProtocol::checksum(warmPcm,4)));assert(preparedSample.write(0,int32_t(uint32_t(uint16_t(warmPcm[0]))|(uint32_t(uint16_t(warmPcm[1]))<<16))));assert(preparedSample.write(2,int32_t(uint32_t(uint16_t(warmPcm[2]))|(uint32_t(uint16_t(warmPcm[3]))<<16))));assert(preparedSample.commit());preparedSample.enabled=true;
  resetForPreset();assert(preparedSample.length==4&&!preparedSample.enabled&&allocationCount()==warmAllocations&&heldVoices()==0);
  stop();
  working.store(false); secondCore.join();
  std::cout << "Synth engine: Physical Strings, rack, limiter, warm allocation and repeat-load cleanup tests passed\n";
}

#include "audio_worker.h"
#include "../src/synth/wavetable_pitch.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/rack_input_gain.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/pressure_step_shared.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <iostream>
#include <vector>
#include "../firmware/audio/HexBoard_Audio/src/synth/wavetable_engine.h"
namespace { unsigned allocations=0,outstanding=0;int allowance=-1;size_t liveBytes=0,byteLimit=size_t(-1),blockLimit=size_t(-1);struct alignas(std::max_align_t) Allocation{size_t bytes;}; }
#include "../firmware/audio/HexBoard_Audio/src/synth/synth_memory.h"
void* SynthMemory::allocate(size_t n){++::allocations;if(allowance==0||n>blockLimit||n>byteLimit-liveBytes)return nullptr;if(allowance>0)--allowance;
  auto* p=static_cast<Allocation*>(malloc(sizeof(Allocation)+n));if(!p)return nullptr;p->bytes=n;liveBytes+=n;++::outstanding;return p+1;}
void* SynthMemory::allocateWith(size_t bytes,uint32_t){return SynthMemory::allocate(bytes);}
void SynthMemory::release(void* p){if(p){auto* h=static_cast<Allocation*>(p)-1;liveBytes-=h->bytes;--::outstanding;free(h);}}
using namespace WavetableSynth;

// Engine contracts: silence, tuning, release, voice limits, clean sub bus and
// bounded output across level crossfades.
namespace {
MusicalSpi::Event note(MusicalSpi::Kind kind, uint16_t id, double hz, uint8_t velocity = 100) {
  MusicalSpi::Event e; e.kind = kind; e.id = id; e.generation = 1; e.value = kind==MusicalSpi::On||kind==MusicalSpi::Retune||kind==MusicalSpi::Legato ? MusicalSpi::logHzForHz(hz) : 0; e.velocity = velocity; return e;
}
std::vector<float> render(unsigned blocks, unsigned channel = 0) {
  std::vector<float> out;
  for (unsigned b = 0; b < blocks; ++b) { const int32_t* o = WavetableEngine::render(); assert(o); for (unsigned k = 0; k < 128; ++k) out.push_back(o[2 * k + channel] / 2147483648.f); }
  return out;
}
float rms(const std::vector<float>& x, size_t from = 0) { double s = 0; for (size_t i = from; i < x.size(); ++i) s += double(x[i]) * x[i]; return float(std::sqrt(s / double(x.size() - from))); }
double tone(const std::vector<float>& x, double hz) {
  double real = 0, imag = 0;
  for (unsigned i = 0; i < x.size(); ++i) {
    const double phase = i * hz * 6.283185307179586 / 44100;
    real += x[i] * std::cos(phase);
    imag += x[i] * std::sin(phase);
  }
  return std::hypot(real, imag) / x.size();
}
void set(unsigned id, unsigned choiceOrValue) { auto& p = WavetableEngine::patch(); p.parameters[id] = discrete(id) ? optionValue(id, choiceOrValue) : uint16_t(choiceOrValue); }
}

int main() {
  AudioWorker secondCore(WavetableEngine::worker);
  auto& patch = WavetableEngine::patch(); patch = initial();
  assert(valid(patch));
  assert(WavetableEngine::begin());
  const auto t = WavetableEngine::telemetry();
  assert(t.tableBytes == 174656);  // HWT2 payload
  for (float x : render(20)) assert(x == 0.f);

  // The on-board editor's picture of the table: four frames of 32 points. Basic
  // Shapes starts on a sine and ends on a square; another table's CRC is refused.
  {
    uint8_t shape[MusicalSpi::kShapeFrames * MusicalSpi::kShapeSamples] = {};
    const uint32_t crc = tableCrc(patch);
    assert(WavetableEngine::readShape(crc, 0, shape) && !WavetableEngine::readShape(crc ^ 1, 0, shape) && !WavetableEngine::readShape(crc, 14, shape));
    const auto at = [&](unsigned frame, unsigned i) { return int(int8_t(shape[frame * MusicalSpi::kShapeSamples + i])); };
    assert(at(0, 8) > 40 && at(0, 24) < -40 && at(0, 8) + at(0, 24) > -6 && at(0, 8) + at(0, 24) < 6 && std::abs(at(0, 0)) < at(0, 8) / 2);
    assert(WavetableEngine::readShape(crc, 12, shape));
    assert(at(3, 4) > 40 && at(3, 12) > 40 && at(3, 20) < -40 && at(3, 28) < -40 && std::abs(at(3, 4) - at(3, 12)) < 12);
  }
  // The pickers' picture of a built-in attack: the click and the mallet die
  // away, the air puff swells and stops at 40 ms. No recording, no picture.
  {
    uint8_t peaks[MusicalSpi::kAttackShapeColumns] = {};
    constexpr unsigned last = MusicalSpi::kAttackShapeColumns - 1;
    for (unsigned shape = 0; shape < 2; ++shape) {
      assert(WavetableEngine::readAttackShape(shape, 0, 0, peaks));
      const unsigned early = *std::max_element(peaks, peaks + 16);
      assert(early > 150 && peaks[last] < 3 && peaks[last / 2] < early / 4);
    }
    assert(WavetableEngine::readAttackShape(2, 0, 0, peaks));
    const unsigned middle = *std::max_element(peaks + last / 2 - 8, peaks + last / 2 + 8);
    assert(middle > 60 && peaks[0] < middle / 4 && peaks[last] < 3);
    assert(!WavetableEngine::readAttackShape(3, 4096, 1, peaks) && !WavetableEngine::readAttackShape(4, 0, 0, peaks));
  }

  // Tuning: one copy, no ensemble, plain sine frame -> zero crossings at 2 f0.
  set(Unison, 0); set(Frame, 0); set(FrameSpread, 0); patch.routes[0] = {};
  WavetableEngine::event(note(MusicalSpi::On, 1, 220.0));
  auto y = render(400);
  for (float x : y) assert(std::isfinite(x) && std::fabs(x) < 1.f);
  unsigned crossings = 0; for (size_t i = 44100; i + 1 < y.size(); ++i) crossings += (y[i] <= 0) != (y[i + 1] <= 0);
  const double seconds = double(y.size() - 44100) / 44100; assert(std::fabs(crossings / seconds / 2 - 220) < 2);
  assert(rms(y, 44100) > .05f);

  // Ratios and cents reach the real renderer unchanged by the board's tuning.
  // Tuning context is published only after a complete, checksummed transfer.
  auto transferGrid=[](const SynthTuning::Grid& grid,unsigned revision){
    MusicalSpi::Event e;e.kind=MusicalSpi::TuningBegin;e.id=grid.count;e.generation=revision;e.value=int32_t(SynthTuning::bits(grid.root));e.timestamp_us=SynthTuning::bits(grid.period);WavetableEngine::event(e);
    e.timestamp_us=0;e.kind=MusicalSpi::TuningData;
    for(unsigned i=0;i<grid.count;++i){e.id=i;e.value=int32_t(SynthTuning::bits(grid.pitch[i]));WavetableEngine::event(e);}
    e.kind=MusicalSpi::TuningCommit;e.id=0;e.value=int32_t(grid.checksum());WavetableEngine::event(e);
  };
  auto sinePatch=[&](){WavetableEngine::panic();patch=initial();patch.routes[0]={};patch.routes[1]={};set(Unison,0);set(Frame,0);set(Resonance,0);set(AmpAttack,0);set(AmpSustain,65535);};
  auto atFrequency=[&](double base,double expected){WavetableEngine::event(note(MusicalSpi::On,1,base));render(100);const auto audio=render(700);assert(tone(audio,expected)>.03);};
  sinePatch();patch.parameters[CarrierRatioNum]=3;patch.parameters[CarrierRatioDen]=2;atFrequency(220,330);
  SynthTuning::Grid grid;grid.count=19;for(unsigned i=0;i<19;++i)grid.pitch[i]=float(i)/19;
  transferGrid(grid,101);assert(WavetableEngine::telemetry().tuningRevision==101&&WavetableEngine::telemetry().tuningSteps==19);
  sinePatch();patch.parameters[CarrierRatioNum]=3;patch.parameters[CarrierRatioDen]=2;atFrequency(220,330);
  grid.root=std::log2(220.f);grid.count=3;grid.pitch[0]=0;grid.pitch[1]=std::log2(1.2f);grid.pitch[2]=std::log2(1.6f);
  grid.period=std::log2(3.f);grid.pitch[1]=grid.period/3;grid.pitch[2]=2*grid.period/3;
  transferGrid(grid,102);sinePatch();set(Coarse,32768+16384);atFrequency(220,440);
  transferGrid(SynthTuning::Grid{},103);
  // Two Hz is the adjacent voice spacing in both registers, not a cents width.
  for(double base:{220.,880.}){sinePatch();set(Unison,1);set(UnisonMode,UnisonBeats);set(BeatRate,32768);set(Width,0);
    // Exactly three seconds put the 1 Hz offsets on whole DFT bins.
    WavetableEngine::event(note(MusicalSpi::On,1,base));render(100);auto audio=render(1034);audio.resize(3*44100);
    assert(tone(audio,base-1)>.015&&tone(audio,base+1)>.015&&tone(audio,base)<.002);
  }
  // With an odd voice count the centre copy plays the note in either mode.
  for(unsigned mode:{UnisonCents,UnisonBeats}){sinePatch();set(Unison,2);set(UnisonMode,mode);set(Detune,65535);set(BeatRate,65535);set(Width,0);
    const double low=mode==UnisonCents?220*std::exp2(-50./1200):212,high=mode==UnisonCents?220*std::exp2(50./1200):228;
    WavetableEngine::event(note(MusicalSpi::On,1,220));render(100);const auto audio=render(1000);
    assert(tone(audio,low)>.01&&tone(audio,220)>.01&&tone(audio,high)>.01);
  }
  sinePatch();WavetableEngine::event(note(MusicalSpi::On,1,220));render(10);

  // Release frees the voice and decays to silence.
  WavetableEngine::event(note(MusicalSpi::Off, 1, 220.0));
  y = render(800); assert(WavetableEngine::held() == 0 && rms(std::vector<float>(y.end() - 4410, y.end())) < 1e-6f);

  // Osc 2's saw rises from zero and wraps halfway through its first cycle.
  for (double hz : {220., 440.}) {
    sinePatch();
    set(FilterBypass,1);
    set(Osc2Shape,Osc2Saw);
    WavetableEngine::event(note(MusicalSpi::On,1,hz));
    const auto carrier = render(2);

    WavetableEngine::panic();
    set(Osc2Level,65535);
    WavetableEngine::event(note(MusicalSpi::On,1,hz));
    const auto mixed = render(2);
    constexpr unsigned first = WavetableEngine::kBlockFrames; // Limiter lookahead.
    const unsigned cycle = unsigned(44100 / hz);
    auto sawAt = [&](unsigned sample) { return mixed[first + sample] - carrier[first + sample]; };
    const unsigned eighth = cycle / 8;
    const float early = sawAt(eighth);
    assert(early > .001f && std::fabs(sawAt(2 * eighth) - 4 * early) < .001f);
    assert(sawAt(3 * cycle / 8) > .001f && sawAt(5 * cycle / 8) < -.001f);
  }

  // Independent transposition and phase modulation from an inaudible Osc 2.
  WavetableEngine::panic();
  patch = initial(); patch.routes[0] = {};
  set(Unison,0); set(Frame,0); set(Resonance,0);
  set(Coarse,49152);
  WavetableEngine::event(note(MusicalSpi::On, 1, 220));
  render(100);
  y = render(150);
  assert(tone(y,440) > .03 && tone(y,220) < .003);
  set(Osc2Level,50000);
  y = render(150);
  assert(tone(y,220) > .015 && tone(y,440) > .03);
  // At this tuning the carrier has only even multiples of 220 Hz. The third
  // harmonic therefore isolates Osc 2 when both readers scan to a bright frame.
  set(Osc2Shape,Osc2Table); set(Frame,65535);
  render(8); y=render(150); assert(tone(y,660)>.004);
  set(Frame,0); render(8); y=render(150); assert(tone(y,660)<.003);
  patch.parameters[Osc2Shape]=kOsc2IndependentTable;
  set(Osc2Frame,65535); render(8); assert(tone(render(150),660)>.004);
  set(Frame,65535); set(Osc2Frame,0); render(8); assert(tone(render(150),660)<.003);
  set(Frame,0);
  set(Osc2Level,0);
  set(PhaseMod,12000);
  y = render(150);
  assert(tone(y,660) > .015); // Upper sideband of the 440 Hz carrier.

  WavetableEngine::panic();
  set(Osc2Shape,0); set(Coarse,32768); set(PhaseMod,0);
  MusicalSpi::Event mono; mono.kind=MusicalSpi::MonoConfig; mono.id=MonoSynth::Legato; mono.value=80;
  WavetableEngine::event(mono);
  constexpr uint16_t monoNoteId = 500; // Match the musical SPI benchmark.
  WavetableEngine::event(note(MusicalSpi::On,monoNoteId,220));
  render(100);
  WavetableEngine::event(note(MusicalSpi::Legato,monoNoteId,440));
  render(40);
  y = render(150);
  assert(WavetableEngine::heldLimit()==1 && WavetableEngine::held()==1 && tone(y,440)>.03);
  WavetableEngine::event(note(MusicalSpi::Off,monoNoteId,0));
  assert(WavetableEngine::held()==0);
  mono.id=MonoSynth::Poly; mono.value=0;
  WavetableEngine::event(mono);

  // Mono hands over without a click: the old note fades in its own slot while
  // the new one starts at once. A sine has no edges of its own, so any sharp
  // step is the hand-over's. New phrases over a release tail fade it too.
  {const auto saved=patch;
   const auto edge=[&](unsigned mode,bool overlap,bool legatoPhrase,unsigned attack){
     WavetableEngine::panic();patch=initial();patch.routes[0]={};set(Unison,0);set(Frame,0);set(Resonance,0);set(Transient,0);set(Noise,0);set(Cutoff,65535);
     set(AmpAttack,attack);set(AmpDecay,0);set(AmpSustain,65535);set(AmpRelease,45000);
     MusicalSpi::Event config;config.kind=MusicalSpi::MonoConfig;config.id=mode;WavetableEngine::event(config);
     float worst=0,level=0;uint32_t generation=900;const auto notes=WavetableEngine::telemetry().notes;
     for(unsigned n=0;n<12;++n){
       const double hz=n%2?82.41:110;auto on=note(MusicalSpi::On,1,hz,100);on.generation=++generation;WavetableEngine::event(on);
       assert(WavetableEngine::held()==1&&WavetableEngine::telemetry().notes==notes+n+1); // It sounds at once, and alone.
       // An odd number of blocks, so each hand-over lands elsewhere in the cycle.
       const auto y=render(37);if(n)for(size_t i=3;i<y.size();++i){worst=std::max(worst,std::fabs(y[i]-3*y[i-1]+3*y[i-2]-y[i-3]));level=std::max(level,std::fabs(y[i]));}
       if(!overlap){auto off=note(MusicalSpi::Off,1,0);off.generation=generation;WavetableEngine::event(off);render(3);}
       if(legatoPhrase){auto slide=note(MusicalSpi::Legato,1,hz*1.5,100);slide.generation=generation;WavetableEngine::event(slide);assert(WavetableEngine::held()==(overlap?1u:0u));render(5);}
     }
     config.id=MonoSynth::Poly;WavetableEngine::event(config);
     std::cout<<"Mono hand-over mode="<<mode<<" overlap="<<overlap<<" edge="<<worst/level<<"\n";return worst/level;};
   // The shortest fade, behind a 10 ms attack, and the longest.
   for(const unsigned attack:{15000u,30000u})for(const bool overlap:{true,false}){assert(edge(MonoSynth::Retrigger,overlap,false,attack)<.01f);assert(edge(MonoSynth::Legato,overlap,overlap,attack)<.01f);}
   // An overlapping glide still leaves from the note it replaces, and a burst
   // faster than the fades leaves one note.
   MusicalSpi::Event glide;glide.kind=MusicalSpi::MonoConfig;glide.id=MonoSynth::Retrigger;glide.value=400;WavetableEngine::event(glide);
   auto on=note(MusicalSpi::On,1,220);on.generation=2000;WavetableEngine::event(on);render(60);
   on=note(MusicalSpi::On,1,880);on.generation=2001;WavetableEngine::event(on);render(6);const auto leaving=render(16);assert(tone(leaving,250)>4*tone(leaving,880));
   render(150);assert(tone(render(60),880)>.03f);
   const auto rejected=WavetableEngine::telemetry().rejected;
   for(unsigned n=0;n<40;++n){on=note(MusicalSpi::On,1,110+10*n);on.generation=2100+n;WavetableEngine::event(on);if(n%3)render(1);assert(WavetableEngine::held()==1);}
   assert(WavetableEngine::telemetry().rejected==rejected);render(10);assert(WavetableEngine::held()==1);
   // Poly: a new chord slides from the last note played, or each note from the nearest.
   const auto chord=[&](unsigned from,bool gap){
     WavetableEngine::panic();glide.id=uint16_t(16|from<<8);glide.value=2000;WavetableEngine::event(glide);uint16_t id=10;
     for(double hz:{220.,880.}){auto n=note(MusicalSpi::On,id++,hz);WavetableEngine::event(n);render(2);}
     render(60);if(gap){for(uint16_t i:{10,11})WavetableEngine::event(note(MusicalSpi::Off,i,0));render(30);}
     for(double hz:{330.,1320.}){WavetableEngine::event(note(MusicalSpi::On,id++,hz));}
     if(!gap)for(uint16_t i:{10,11})WavetableEngine::event(note(MusicalSpi::Off,i,0));
     render(4);};
   set(AmpRelease,0);
   for(bool gap:{false,true}){
     chord(MonoSynth::PolyNearest,gap);auto y=render(16);const double nearLow=tone(y,222),nearHigh=tone(y,888);assert(nearLow>4*tone(y,330)&&nearHigh>4*tone(y,1320));
     chord(MonoSynth::PolyLast,gap);y=render(16);assert(tone(y,222)<.1*nearLow&&tone(y,330)<.1*nearLow&&rms(y)>.02f);
     chord(MonoSynth::PolyOff,gap);y=render(16);assert(tone(y,330)>.02&&tone(y,1320)>.02&&tone(y,220)<.1*tone(y,330));
   }
   chord(MonoSynth::PolyNearest,false);render(760);{const auto y=render(60);assert(tone(y,330)>.02&&tone(y,1320)>.02);}
   glide.id=MonoSynth::Poly;glide.value=0;WavetableEngine::event(glide);
   WavetableEngine::panic();patch=saved;}

  // Clean sub: a closed filter removes the wavetable but not the sub.
  set(Cutoff, 0); set(Sub, 65535); set(Level, 46000);
  WavetableEngine::event(note(MusicalSpi::On, 2, 110.0));
  const float withSub = rms(render(200), 128 * 50);
  set(Sub, 0); WavetableEngine::event(note(MusicalSpi::Off, 2, 110.0)); render(800);
  WavetableEngine::event(note(MusicalSpi::On, 3, 110.0));
  const float filtered = rms(render(200), 128 * 50);
  assert(withSub > 20 * filtered && withSub > .02f);
  WavetableEngine::event(note(MusicalSpi::Off, 3, 110.0)); render(800);

  // Eight held voices; the ninth steals the oldest. Full unison stays bounded.
  patch = initial(); set(Unison, 6); set(Resonator, ResonatorCustom); set(Transient, 50000); set(Noise, 20000); set(WarpMode, WarpBendUp); set(WarpAmount, 65535);
  const auto stolenBefore=WavetableEngine::telemetry().steals;
  for (unsigned i = 0; i < 9; ++i) WavetableEngine::event(note(MusicalSpi::On, uint16_t(10 + i), 110.0 * std::pow(2.0, i / 4.0)));
  assert(WavetableEngine::held() == WavetableEngine::kHeld && WavetableEngine::telemetry().steals == stolenBefore + 1);
  for (float x : render(200, 1)) assert(std::isfinite(x) && std::fabs(x) < 1.f);

  // Glide across many levels: crossfades keep sample steps below the waveform's own.
  WavetableEngine::event(MusicalSpi::Event{}); for (unsigned i = 0; i < 9; ++i) WavetableEngine::event(note(MusicalSpi::Off, uint16_t(10 + i), 0)); render(1500);

  // A body at Mix 0 is skipped, and the voice sounds exactly as with no resonator.
  {
    MusicalSpi::Event panicEvent; panicEvent.kind = MusicalSpi::Panic;
    const auto play = [&](unsigned resonator) {
      WavetableEngine::event(panicEvent); render(4);
      patch = initial(); set(Unison, 0); patch.routes[0] = {}; set(Noise, 0); set(Transient, 0); set(Osc2Level, 30000);
      set(Resonator, resonator); set(ResonatorMix, 0); set(BodyAir, 65535);
      for (unsigned i = 0; i < 4; ++i) WavetableEngine::event(note(MusicalSpi::On, uint16_t(80 + i), 110.0 * std::pow(2.0, i / 3.0)));
      auto y = render(60); for (unsigned i = 0; i < 4; ++i) WavetableEngine::event(note(MusicalSpi::Off, uint16_t(80 + i), 0));
      const auto tail = render(60); y.insert(y.end(), tail.begin(), tail.end()); return y;
    };
    const auto silentBody = play(ResonatorCustom), none = play(ResonatorOff);
    assert(silentBody == none && rms(none) > .01f);
    WavetableEngine::event(panicEvent); render(4);
  }

  // Overload governor: renders that stay hot fade the quietest released tail,
  // one at a time over two blocks; held notes are never shed.
  {
    MusicalSpi::Event panicEvent; panicEvent.kind = MusicalSpi::Panic; WavetableEngine::event(panicEvent); render(4);
    patch = initial(); set(Unison, 0); patch.routes[0] = {}; set(AmpRelease, 62000); set(AmpAttack, 0);
    for (unsigned i = 0; i < 6; ++i) WavetableEngine::event(note(MusicalSpi::On, uint16_t(100 + i), 110.0 * std::pow(2.0, i / 4.0), uint8_t(40 + 10 * i)));
    render(10);
    for (unsigned i = 2; i < 6; ++i) WavetableEngine::event(note(MusicalSpi::Off, uint16_t(100 + i), 0));
    render(2);
    const auto shed = WavetableEngine::telemetry().shed;
    WavetableEngine::simulateRenderUs(2400); render(8); assert(WavetableEngine::telemetry().shed == shed);
    WavetableEngine::simulateRenderUs(2600); render(3); assert(WavetableEngine::telemetry().shed == shed);
    render(1); assert(WavetableEngine::telemetry().shed == shed + 1);
    render(3); assert(WavetableEngine::telemetry().shed == shed + 1);   // Fading, then counting again.
    render(40); assert(WavetableEngine::telemetry().shed == shed + 4);  // Every tail, never the held two.
    assert(WavetableEngine::held() == 2);
    const auto held = render(20); assert(rms(held) > .01f);
    WavetableEngine::simulateRenderUs(0); WavetableEngine::event(panicEvent); render(4);
  }

  // Steals fade the sounding voice out (VoiceSteal), and the incoming note waits
  // for the fade: one block after a short attack, three after a long one.
  // Six held near-DC voices leave four released tones as the audible signal.
  {
    MusicalSpi::Event panicEvent; panicEvent.kind = MusicalSpi::Panic; WavetableEngine::event(panicEvent);
    patch = initial(); set(Unison, 0); patch.routes[0] = {}; set(Frame, 0); set(FrameSpread, 0); set(Transient, 0); set(Noise, 0);
    set(AmpAttack, 0); set(AmpRelease, 62000);
    const auto fill = [&](uint16_t first) {
      for (unsigned i = 6; i < 10; ++i) WavetableEngine::event(note(MusicalSpi::On, uint16_t(first + i), 440.0 * std::pow(2.0, (i - 6) / 5.0)));
      render(40);
      for (unsigned i = 6; i < 10; ++i) WavetableEngine::event(note(MusicalSpi::Off, uint16_t(first + i), 0));
      for (unsigned i = 0; i < 6; ++i) WavetableEngine::event(note(MusicalSpi::On, uint16_t(first + i), 1.5 + .1 * i));
      return render(4);
    };
    const auto maxStep = [](const std::vector<float>& x, size_t from) { float s = 0; for (size_t k = from + 1; k < x.size(); ++k) s = std::max(s, std::fabs(x[k] - x[k - 1])); return s; };
    const auto steady = fill(40); const float before = maxStep(steady, 0);
    const auto stats = WavetableEngine::telemetry();
    WavetableEngine::event(note(MusicalSpi::On, 60, 330.0));
    assert(WavetableEngine::telemetry().steals == stats.steals + 1 && WavetableEngine::held() == 7 && WavetableEngine::telemetry().notes == stats.notes);
    auto faded = render(1);
    assert(WavetableEngine::telemetry().notes == stats.notes);   // Still fading.
    // The output limiter delays by one block: the fade emerges in the next one.
    const auto next = render(1); faded.insert(faded.end(), next.begin(), next.end());
    assert(WavetableEngine::telemetry().notes == stats.notes + 1);
    assert(maxStep(faded, 0) < 1.1f * before);                   // A cut steps by a whole tone.

    // A release that arrives while the note waits is applied once it starts.
    WavetableEngine::event(note(MusicalSpi::On, 61, 495.0)); WavetableEngine::event(note(MusicalSpi::Off, 61, 0));
    assert(WavetableEngine::held() == 7);
    render(2); assert(WavetableEngine::telemetry().notes == stats.notes + 2 && WavetableEngine::held() == 7);

    // A slow attack takes the longest fade: 8 ms, so the note starts on the fourth block.
    WavetableEngine::event(panicEvent); set(AmpAttack, 60000); fill(70);
    const auto slow = WavetableEngine::telemetry().notes;
    WavetableEngine::event(note(MusicalSpi::On, 90, 330.0));
    for (unsigned b = 0; b < 3; ++b) { render(1); assert(WavetableEngine::telemetry().notes == slow); }
    render(1); assert(WavetableEngine::telemetry().notes == slow + 1);
    WavetableEngine::event(panicEvent); render(10);
  }
  patch = initial(); set(Unison, 0); patch.routes[0] = {}; set(Frame, 65535 / 2);
  const unsigned before = WavetableEngine::telemetry().levelChanges;
  WavetableEngine::event(note(MusicalSpi::On, 30, 80.0)); render(20);
  float step = 0;
  for (unsigned b = 0; b < 400; ++b) {
    MusicalSpi::Event e = note(MusicalSpi::Retune, 30, 80.0 * std::pow(2.0, 5.0 * b / 400)); WavetableEngine::event(e);
    const auto block = render(1); for (size_t k = 1; k < block.size(); ++k) step = std::max(step, std::fabs(block[k] - block[k - 1]));
  }
  assert(WavetableEngine::telemetry().levelChanges - before >= 8 && step < .5f);
  // Detune leaves the table level with the played note. Middle C sits just
  // under a level boundary, where following the sharpest copy stepped the
  // whole voice a level darker partway up the knob.
  WavetableEngine::panic();render(40);patch=initial();patch.routes[0]={};set(Unison,2);set(Detune,0);set(AmpAttack,0);set(AmpSustain,65535);
  WavetableEngine::event(note(MusicalSpi::On,35,261.625565,127));render(20);
  const unsigned detuneLevels=WavetableEngine::telemetry().levelChanges;
  for(unsigned b=0;b<=64;++b){set(Detune,b*65535/64);for(float x:render(2))assert(std::isfinite(x));}
  assert(WavetableEngine::telemetry().levelChanges==detuneLevels);
  // Frame scans must remain convex combinations of valid table samples, even
  // across all fifteen frames in one block, at each independently spread copy.
  WavetableEngine::panic();patch=initial();patch.routes[0]={};set(Unison,0);set(Resonance,0);
  set(AmpAttack,0);set(AmpDecay,0);set(AmpSustain,65535);set(Level,65535);set(Frame,0);
  WavetableEngine::event(note(MusicalSpi::On,40,220,127));render(20);
  const auto scanAllocations=allocations,limitedBefore=WavetableEngine::telemetry().limitedBlocks;
  for(unsigned b=0;b<80;++b){set(Frame,b&1?0:65535);for(float x:render(1))assert(std::fabs(x)<.601f);}
  assert(allocations==scanAllocations&&WavetableEngine::telemetry().limitedBlocks==limitedBefore);
  WavetableEngine::panic();set(Unison,6);set(FrameSpread,65535);set(Level,20000);
  WavetableEngine::event(note(MusicalSpi::On,41,220,127));render(20);
  for(unsigned b=0;b<80;++b){set(Frame,b&1?0:65535);for(float x:render(1))assert(std::fabs(x)<.6f*std::pow(20000.f/65535.f,2)*std::sqrt(14.f)+1e-4f);}

  // Panic must silence voice history, without erasing evidence.
  WavetableEngine::panic();WavetableEngine::event(note(MusicalSpi::On,42,220));render(100);
  const auto notesBeforePanic=WavetableEngine::telemetry().notes;
  WavetableEngine::panic();for(float x:render(30))assert(x==0);assert(WavetableEngine::telemetry().notes==notesBeforePanic);

  // Admitted amp-envelope routes apply per voice; discrete selectors are not
  // modulation destinations.
  WavetableEngine::panic();patch=initial();patch.routes[0]={Pressure,AmpSustain,-65536};
  set(Unison,0);set(Frame,0);set(Resonance,0);set(AmpAttack,0);set(AmpDecay,0);set(AmpSustain,65535);
  assert(valid(patch));auto pressureNote=note(MusicalSpi::On,43,220,127);pressureNote.pressure=65535;WavetableEngine::event(pressureNote);
  assert(rms(render(80))==0);pressureNote.kind=MusicalSpi::Pressure;pressureNote.pressure=0;WavetableEngine::event(pressureNote);assert(rms(render(80),1280)>.05f);
  patch.routes[1]={Pressure,Unison,100};assert(!valid(patch));patch.routes[1]={Joystick,Width,100};assert(valid(patch));
  patch.mod[0][9]=1;assert(!valid(patch));patch.mod[0][9]=0;patch.mod[1][10]=1;assert(!valid(patch));

  // Free-running sources honor each configured rate across all voices.
  auto freeLfo=[&](uint16_t rate){WavetableEngine::stop();patch=initial();patch.routes[0]={Lfo1,Frame,32768};set(Unison,0);set(Resonance,0);patch.mod[0][8]=rate;patch.mod[0][10]=0;
    assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,220));return render(400);};
  const auto slow=freeLfo(0),fast=freeLfo(65535);double lfoDifference=0;for(unsigned i=0;i<slow.size();++i)lfoDifference+=std::pow(slow[i]-fast[i],2);assert(lfoDifference/slow.size()>1e-4);

  // A modal tail must respond to decay and instrument-mode changes at fixed
  // pitch, without requiring a new note or retune to invalidate coefficients.
  auto modalTail=[&](unsigned decay,unsigned mode){WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Resonance,0);set(AmpSustain,0);set(AmpAttack,0);set(AmpDecay,0);set(Transient,40000);set(Resonator,ResonatorBell);set(ResonatorMix,65535);set(ResonatorDecay,0);
    assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,220));render(20);set(ResonatorDecay,decay);set(Resonator,mode);return render(120);};
  const auto shortTail=modalTail(0,ResonatorBell),longTail=modalTail(65535,ResonatorBell),changedMode=modalTail(0,ResonatorMarimba);
  assert(rms(longTail,128*60)>2*rms(shortTail,128*60));double modeDifference=0;for(unsigned i=0;i<shortTail.size();++i)modeDifference+=std::pow(shortTail[i]-changedMode[i],2);assert(modeDifference>1e-6);
  // The attack excites inharmonic partials, rather than only reinforcing the
  // sustained wavetable fundamental. Their different decays change the timbre.
  auto struckBody=[&](unsigned mode){WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Resonance,0);set(AmpAttack,0);set(AmpDecay,0);set(AmpSustain,0);set(Transient,65535);set(Resonator,mode);set(ResonatorMix,65535);set(ResonatorDecay,50000);
    assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,220,127));render(35);return render(80);};
  const auto bellBody=struckBody(ResonatorBell),woodBody=struckBody(ResonatorMarimba);
  assert(tone(bellBody,220*2.756)>8*tone(woodBody,220*2.756));
  assert(tone(woodBody,220*3.984)>8*tone(bellBody,220*3.984));
  set(Resonator,ResonatorOff);render(4);set(Resonator,ResonatorMarimba);
  assert(rms(render(20))<1e-7f); // No stale ringing when re-enabled after its attack.

  // Zero wet mix preserves every dry layer. Level controls transient and
  // stored body energy, and normal sustained resonance needs no limiter.
  auto bodySound=[&](unsigned mode,unsigned mix,unsigned level){
    WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Frame,0);set(Resonance,0);set(Noise,20000);set(Transient,50000);set(Osc2Level,30000);
    set(Level,level);set(Resonator,mode);set(ResonatorMix,mix);set(ResonatorDecay,65535);set(AmpAttack,0);set(AmpSustain,65535);
    assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,55,127));return render(450);
  };
  const auto completeDry=bodySound(ResonatorOff,0,46000),zeroWet=bodySound(ResonatorBell,0,46000);
  assert(completeDry==zeroWet);
  for(unsigned mode : {ResonatorCustom,ResonatorBell,ResonatorMarimba}) {
    const auto body=bodySound(mode,65535,46000);assert(rms(body,128*300)>.01f);
    assert(WavetableEngine::telemetry().limitedBlocks==0);
    const auto before=allocations;
    for(unsigned b=0;b<120;++b){set(ResonatorTune,b&1?65535:0);set(ResonatorMix,b&2?65535:0);for(float x:render(1))assert(std::isfinite(x)&&std::fabs(x)<.65f);}
    set(Level,0);render(4);assert(rms(render(20))<1e-7f);assert(allocations==before);
    for(float x:bodySound(mode,65535,0))assert(x==0);
  }

  // Every motion mode handles sustained modulation without allocating or
  // carrying non-finite energy across a tuned endpoint or a mode change.
  bodySound(ResonatorCustom,65535,40000);const auto bodyAllocations=allocations;
  for(unsigned movement=0;movement<4;++movement){set(BodyMotion,movement);
    for(unsigned b=0;b<180;++b){set(ResonatorTune,(b*997)%65536);set(NaturalTuned,(b*1777)%65536);set(Partial1Pan,(b*1723)%65536);
      for(float x:render(1))assert(std::isfinite(x)&&std::fabs(x)<1.f);}
  }
  assert(allocations==bodyAllocations);

  // Matrix modifiers. One that leaves its route whole renders exactly like
  // none, one that closes it renders like no route, and a straight drawn
  // curve renders like no curve.
  {auto play=[&](auto edit){
     WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Cutoff,16000);set(Resonance,30000);edit(patch);assert(valid(patch));
     assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,220,90));return render(40);};
   const auto plain=play([](Patch&){}),routed=play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000};});
   assert(rms(plain)>.001f&&routed!=plain);
   assert(play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000};p.modifiers[0]={1,Pedal,0,kModifierUnity};})==routed);  // Expression rests at full: wide open.
   assert(play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000};p.modifiers[3]={1,Pedal,0,-kModifierUnity};})==plain);   // And closes the route it takes away from.
   assert(play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000};p.modifiers[0]={1,Pressure,0,0};p.modifiers[1]={1,TiltX,2,0};})==routed);
   const auto half=play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000};p.modifiers[0]={1,Velocity,0,kModifierUnity/2};});
   assert(half!=routed&&half!=plain);
   assert(play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000};p.modifiers[0]={1,Velocity,4,kModifierUnity/2};straightCurve(p.curves[3]);})==half);
   // Ranges. One that says what the source already does renders the same;
   // the other way round, medium velocity leaves the control alone and one
   // LFO swings one control while it raises another.
   {using namespace Modulation;const auto ranged=[&](Source source,unsigned range,int32_t depth=40000,bool up=false){
      return play([&](Patch& p){p.mod[0][8]=50000;p.mod[0][14]=up?65535:0;p.routes[1]={source,Cutoff,depth};setRouteReading(p,1,0,range);});};
    assert(ranged(Velocity,Unipolar)==routed&&ranged(Velocity,Bipolar)!=routed);
    const float v=90/127.f;const auto centred=ranged(Velocity,Bipolar),scaled=ranged(Velocity,SourceRange,int32_t(std::lround(40000*(2*v-1)/v)));
    for(size_t i=0;i<centred.size();++i)assert(std::fabs(centred[i]-scaled[i])<1e-3f);
    const auto both=ranged(Lfo1,SourceRange),up=ranged(Lfo1,SourceRange,40000,true);
    assert(both!=up&&ranged(Lfo1,Bipolar)==both&&ranged(Lfo1,Unipolar,40000,true)==up);
    assert(ranged(Lfo1,Unipolar)!=both&&ranged(Lfo1,Bipolar,40000,true)!=up);
    assert(play([](Patch& p){p.routes[1]={Lfo1,Cutoff,30000};p.routes[2]={Lfo1,Detune,30000};setRouteReading(p,2,0,Modulation::Unipolar);p.parameters[Unison]=optionValue(Unison,2);})!=
           play([](Patch& p){p.routes[1]={Lfo1,Cutoff,30000};p.routes[2]={Lfo1,Detune,30000};p.parameters[Unison]=optionValue(Unison,2);}));}
   // Key tracking opens a closed control from the lowest notes to the highest,
   // and read both ways it leaves the middle of the MIDI range alone.
   {const auto tracked=[&](double midi,unsigned range,int32_t depth){WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Cutoff,range==Modulation::Bipolar?30000:0);
      patch.routes[1]={KeyTracking,Cutoff,depth};setRouteReading(patch,1,0,range);assert(valid(patch)&&WavetableEngine::begin());
      WavetableEngine::event(note(MusicalSpi::On,1,440*std::exp2((midi-69)/12),90));return render(40);};
    const auto apart=[](const std::vector<float>& a,const std::vector<float>& b){float m=0;for(size_t i=0;i<a.size();++i)m=std::max(m,std::fabs(a[i]-b[i]));return m;};
    for(double midi:{24.,36.,48.,60.,84.,108.}){
      // The same as setting the control to the note's place in the range.
      const auto moved=tracked(midi,Modulation::SourceRange,65536);assert(tracked(midi,Modulation::Unipolar,65536)==moved);
      WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Cutoff,unsigned(std::lround(midi/127*65535)));assert(WavetableEngine::begin());
      WavetableEngine::event(note(MusicalSpi::On,1,440*std::exp2((midi-69)/12),90));const auto fixed=render(40);
      assert(apart(moved,fixed)<1e-3f&&apart(moved,tracked(midi,Modulation::SourceRange,0))>1e-3f);}
    assert(apart(tracked(63.5,Modulation::Bipolar,30000),tracked(63.5,Modulation::Bipolar,0))<1e-4f);
    assert(apart(tracked(36,Modulation::Bipolar,30000),tracked(36,Modulation::Bipolar,0))>1e-3f);}
   // A bypassed route moves nothing, with or without modifiers.
   assert(play([](Patch& p){p.routes[1]={Velocity,Cutoff,40000,true};p.modifiers[0]={1,Velocity,0,kModifierUnity/2};})==plain);
   // Rack connections: the engine hands the rack one scale per connection,
   // from the global sources, and says when one reads LFO 1.
   const unsigned t=unsigned(SynthFx::target(20)),c=kRackConnection+t*SynthFx::kSources;
   play([&](Patch& p){p.modifiers[2]={c+3,Joystick,0,kModifierUnity/2};p.modifiers[4]={c+3,TiltX,0,-kModifierUnity};p.modifiers[6]={c,Lfo1,0,0};});
   float scale[SynthFx::kTargets][SynthFx::kSources];Modulation::Sources global;global.value[TiltX]=.2f;global.value[Joystick]=.5f;
   assert(WavetableEngine::rackScale(scale,global)&&!WavetableEngine::rackLfo());
   assert(std::abs(scale[t][3]-(1+.5f*(.5f-1))*(1-.2f))<1e-4f&&scale[t][0]==1&&scale[0][3]==1);
   play([&](Patch& p){p.modifiers[2]={c,Lfo1,1,9000};});assert(WavetableEngine::rackLfo()==1);
   play([&](Patch& p){p.modifiers[2]={c,Lfo2,0,9000};p.modifiers[3]={c+1,Lfo1,0,9000};});assert(WavetableEngine::rackLfo()==3);
   play([](Patch&){});assert(!WavetableEngine::rackScale(scale,global)&&!WavetableEngine::rackLfo());
   // Input gain's modifiers run in each voice, from any source: the pedal at
   // rest, full, closes an LFO 1 connection on input gain entirely, Velocity half way.
   {MusicalSpi::FxRack gained;gained.routes[RackInputGain::kTarget][2]=30000;RackInputGain::controls.configure(gained);
    const unsigned g=kRackConnection+RackInputGain::kTarget*SynthFx::kSources+2;
    const auto lfo=play([](Patch&){}),closed=play([&](Patch& p){p.modifiers[1]={g,Pedal,0,-kModifierUnity};}),half=play([&](Patch& p){p.modifiers[1]={g,Velocity,2,-kModifierUnity/2};});
    assert(!WavetableEngine::rackScale(scale,global));
    RackInputGain::controls={};const auto still=play([](Patch&){});
    assert(lfo!=still&&closed==still&&half!=lfo&&half!=still);}
  }
  // The shared rack receives wet stereo only; muting it must preserve the
  // clean-sub signal, including when an oscillator signal is present.
  auto subOnly=[&](unsigned amount){
    WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Resonance,0);set(Sub,amount);
    assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,220));std::vector<int32_t> out;
    for(unsigned b=0;b<20;++b){const auto* block=WavetableEngine::render(+[](float* l,float* r,unsigned n){std::fill_n(l,n,0.f);std::fill_n(r,n,0.f);});out.insert(out.end(),block,block+256);}
    return out;
  };
  const auto drySub=subOnly(40000),noSub=subOnly(0);assert(std::any_of(drySub.begin(),drySub.end(),[](int32_t x){return x!=0;}));assert(std::all_of(noSub.begin(),noSub.end(),[](int32_t x){return x==0;}));
  // Sub shapes: all four play an octave down, and the square and saw carry
  // the harmonics that name them. The engine's output gain scales the sub too.
  {auto subShape=[&](unsigned shape,float outputGain=1){
     WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Osc1Level,0);set(FilterBypass,1);set(Sub,65535);set(SubShape,shape);set(AmpAttack,0);set(AmpSustain,65535);
     assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,440));std::vector<float> out;
     for(unsigned b=0;b<60;++b){const auto* block=WavetableEngine::render(nullptr,outputGain);if(b>=8)for(unsigned k=0;k<128;++k)out.push_back(float(block[2*k])/8388608.f);}
     return out;};
   const auto sine=subShape(SubSine),triangle=subShape(SubTriangle),square=subShape(SubSquare),saw=subShape(SubSaw);
   for(const auto* shape:{&sine,&triangle,&square,&saw}){for(float x:*shape)assert(std::isfinite(x));assert(tone(*shape,220)>.01);}
   const auto relative=[&](const std::vector<float>& x,double hz){return tone(x,hz)/tone(x,220);};
   assert(relative(sine,660)<.01&&relative(sine,440)<.01);
   assert(std::fabs(relative(triangle,660)-1/9.)<.02&&relative(triangle,440)<.01);
   assert(std::fabs(relative(square,660)-1/3.)<.03&&relative(square,440)<.02&&std::fabs(relative(square,1100)-1/5.)<.03);
   assert(std::fabs(relative(saw,440)-1/2.)<.03&&std::fabs(relative(saw,660)-1/3.)<.03);
   const auto quiet=subShape(SubSaw,.25f);assert(std::fabs(tone(quiet,220)/tone(saw,220)-.25)<.01);}
  // Drawn curves: straight by default, through their nodes with a bend, and
  // tolerant of a node left of the one before it.
  {uint16_t w[kCurveWords];straightCurve(w);assert(validCurve(w));for(float x:{0.f,.3f,1.f})assert(std::fabs(curveAt(w,x)-x)<1e-6f);
   w[0]=3;w[1]=16384;w[2]=49152;w[3]=Modulators::kLinear;w[4]=49152;w[5]=49152;w[6]=Modulators::kLinear;w[7]=65535;w[8]=65535;w[9]=Modulators::kLinear;
   assert(std::fabs(curveAt(w,.125f)-.375f)<1e-3f&&std::fabs(curveAt(w,.5f)-.75f)<1e-3f&&std::fabs(curveAt(w,.875f)-.875f)<1e-3f&&std::fabs(curveAt(w,1)-1)<1e-4f);
   w[3]=0;assert(curveAt(w,.125f)>.6f);w[3]=65535;assert(curveAt(w,.125f)<.1f);
   w[4]=1000;assert(validCurve(w)&&std::isfinite(curveAt(w,.3f))&&std::fabs(curveAt(w,.6f)-(.75f+.25f*(.6f-.25f)/.75f))<1e-3f);
   w[0]=0;assert(!validCurve(w));w[0]=9;assert(!validCurve(w));}
  // Provisional pedal-first replacement preserves an older physical held key.
  WavetableEngine::stop();patch=initial();assert(WavetableEngine::begin());WavetableEngine::event(note(MusicalSpi::On,1,220));WavetableEngine::event(note(MusicalSpi::On,2,330));
  MusicalSpi::Event pedal;pedal.kind=MusicalSpi::PerformanceInput;pedal.id=1;WavetableEngine::event(pedal);WavetableEngine::event(note(MusicalSpi::Off,2,330));
  for(unsigned id=3;id<=9;++id)WavetableEngine::event(note(MusicalSpi::On,uint16_t(id),220+id*20));assert(WavetableEngine::held()==8);
  WavetableEngine::event(note(MusicalSpi::Off,1,220));pedal.id=0;WavetableEngine::event(pedal);assert(WavetableEngine::held()==7);

  // Transport-valid but unsupported frequencies must not wrap phase increments.
  const auto rejectedBefore=WavetableEngine::telemetry().rejected;WavetableEngine::event(note(MusicalSpi::On,50,65536));
  WavetableEngine::event(note(MusicalSpi::Retune,9,65536));assert(WavetableEngine::telemetry().rejected==rejectedBefore+2);
  for(unsigned id=3;id<=9;++id)WavetableEngine::event(note(MusicalSpi::Retune,uint16_t(id),220));render(1);
  const auto changesBefore=WavetableEngine::telemetry().levelChanges;
  // A downward ramp retains the darker bank until both endpoints are safe.
  for(unsigned b=0;b<100;++b){for(unsigned id=3;id<=9;++id)WavetableEngine::event(note(MusicalSpi::Retune,uint16_t(id),b&1?220:330));render(2);}
  assert(WavetableEngine::telemetry().levelChanges-changesBefore==700);
  WavetableEngine::panic();set(Unison,6);set(WarpMode,WarpSync);set(WarpAmount,65535);WavetableEngine::event(note(MusicalSpi::On,51,18000));for(float x:render(4))assert(std::isfinite(x));
  const auto saved=WavetableEngine::telemetry();WavetableEngine::stop();assert(WavetableEngine::telemetry().notes==saved.notes&&!outstanding);
  // Runtime, playback bank and per-voice workspace each fail independently.
  for(int fail=0;fail<3;++fail){allowance=fail;assert(!WavetableEngine::begin());assert(!WavetableEngine::ready()&&!outstanding);}allowance=-1;
  // A stopped Physical/I2S heap can have enough total space without a
  // 210 KiB contiguous span: the 170.6 KiB playback bank is the largest block
  // preparation needs. It must also fit a 256 KiB heap budget.
  byteLimit=256*1024;blockLimit=171*1024;assert(WavetableEngine::begin());render(4);WavetableEngine::stop();assert(!outstanding&&!liveBytes);
  byteLimit=blockLimit=size_t(-1);
  // Amp attack curve: fast (0) is louder early in the attack than slow (65535).
  {
    auto early=[&](unsigned curve){WavetableEngine::stop();patch=initial();set(AmpAttack,40000);set(AmpAttackCurve,curve);patch.routes[0]={};assert(WavetableEngine::begin());
      WavetableEngine::event(note(MusicalSpi::On,90,220));const float level=rms(render(15));WavetableEngine::stop();return level;};
    const float fast=early(0),straight=early(32768),slow=early(65535);std::cout<<"amp attack curve rms fast "<<fast<<" straight "<<straight<<" slow "<<slow<<"\n";
    assert(fast>1.5f*straight&&straight>1.5f*slow);patch=initial();
  }
  // Darkest tables keep a full fundamental, and Brightness counts harmonics
  // relative to pitch: at 0 every note is the same-level sine, never silence.
  {
    WavetableEngine::stop();patch=initial();set(Unison,0);set(Frame,65535);set(Brightness,0);set(Cutoff,65535);set(Resonance,0);set(AmpAttack,0);set(AmpSustain,65535);
    patch.routes[0]={};patch.routes[1]={};assert(WavetableEngine::begin());
    float reference=0;
    for(double hz:{110.,880.,3520.,7040.,12000.}){WavetableEngine::event(note(MusicalSpi::On,80,hz));render(10);const float level=rms(render(20));WavetableEngine::panic();
      if(!reference)reference=level;std::cout<<"brightness 0 at "<<hz<<" Hz rms "<<level<<"\n";assert(level>.85f*reference&&level<1.15f*reference);}
    set(Brightness,65535);WavetableEngine::event(note(MusicalSpi::On,81,12000));render(10);assert(rms(render(20))>.5f*reference);
    WavetableEngine::stop();patch=initial();
  }
  // Stepped key pressure on Brightness must not click: pressure is smoothed and
  // the level blend never skips past an adjacent pair within one block. A
  // skip shows as a curvature spike at block starts.
  {
    WavetableEngine::stop();patch=initial();set(Unison,0);set(Frame,52000);set(Brightness,20000);set(Cutoff,65535);set(Resonance,0);set(AmpAttack,0);set(AmpSustain,65535);
    patch.routes[0]={Pressure,Brightness,30000};patch.routes[1]={};assert(WavetableEngine::begin());
    WavetableEngine::event(note(MusicalSpi::On,70,330));render(30);
    auto curvature=[](const std::vector<float>& x,bool boundary){float m=0;for(size_t i=2;i<x.size();++i)if((i%128<2)==boundary)m=std::max(m,std::fabs(x[i]-2*x[i-1]+x[i-2]));return m;};
    MusicalSpi::Event press;press.kind=MusicalSpi::Pressure;press.id=70;press.generation=1;
    std::vector<float> stepped;
    for(unsigned b=0;b<120;++b){if(b%6==0){press.pressure=(b/6)&1?0:65535;WavetableEngine::event(press);}for(float x:render(1))stepped.push_back(x);}
    std::cout<<"pressure steps: block-start curvature "<<curvature(stepped,true)<<" vs elsewhere "<<curvature(stepped,false)<<"\n";
    assert(curvature(stepped,true)<1.1f*curvature(stepped,false));
    WavetableEngine::stop();patch=initial();
  }
  // A sound's Pressure smoothing slows pressure while a note is held; a landing
  // still reaches the note at once. The word is zero in every earlier sound.
  {
    WavetableEngine::stop();patch=initial();set(Unison,0);set(Frame,0);set(Resonance,0);set(AmpAttack,0);set(AmpDecay,0);set(AmpSustain,0);
    patch.routes[0]={Pressure,AmpSustain,65536};patch.routes[1]={};assert(WavetableEngine::begin());
    assert(std::fabs(PressureStep::soundStep-PressureStep::coefficient(128))<1e-4f);
    // The rack, not in this suite, sets the step from the sound's word.
    const auto smoothing=[&](unsigned word){PressureStep::soundStep=PressureStep::coefficient(128,44100,PressureStep::seconds(word));};
    // The level 20 blocks (58 ms) after full pressure, against the settled level.
    const auto rise=[&](bool landing){
      WavetableEngine::panic();render(4);WavetableEngine::event(note(MusicalSpi::On,71,330));render(20);
      MusicalSpi::Event press;press.kind=MusicalSpi::Pressure;press.id=71;press.generation=1;press.pressure=600;
      WavetableEngine::event(press);render(20); // The first value is always a landing.
      press.pressure=65535;press.reserved=landing?MusicalSpi::kLandingPressure:0;
      WavetableEngine::event(press);render(20);const float early=rms(render(8));render(1600);return early/rms(render(8));};
    smoothing(0);const float quick=rise(false);
    smoothing(65535);const float slow=rise(false),landed=rise(true);
    std::cout<<"pressure smoothing: "<<quick<<" quick, "<<slow<<" slow, "<<landed<<" landed\n";
    assert(quick>.95f&&slow<.35f&&landed>.95f);
    assert(PressureStep::seconds(0)==PressureStep::kSeconds&&std::fabs(PressureStep::seconds(65535)-PressureStep::kSlowestSeconds)<1e-4f);
    smoothing(0);WavetableEngine::stop();patch=initial();
  }
  // A short immutable PCM attack is independent of the wavetable and body.
  // Without key tracking it ignores register; with it, it tracks the played note
  // from middle C. Attack pitch transposes the recording in either mode.
  {
    static std::vector<int16_t> recording(4096);static bool corrupt=false;
    for(unsigned i=0;i<recording.size();++i)recording[i]=int16_t(22000*std::sin(6.28318530718*880*i/16000)*std::min(1.,i/32.)*std::min(1.,(recording.size()-1-i)/32.));
    const uint32_t crc=SampleProtocol::checksum(recording.data(),recording.size());
    WavetableEngine::attackLoader(+[](int16_t* target,unsigned capacity,unsigned& length,uint32_t& checksum,void(*)()){
      length=recording.size();if(length>capacity)return false;std::copy(recording.begin(),recording.end(),target);checksum=SampleProtocol::checksum(recording.data(),length)^(corrupt?1:0);return true;});
    auto sound=[&](double hz,bool follow,unsigned pitch=kAttackPitchCentre){WavetableEngine::stop();patch=initial();patch.routes[0]={};set(Unison,0);set(Frame,0);set(Resonance,0);set(AmpAttack,0);set(AmpSustain,65535);set(Transient,50000);set(TransientShape,3);set(AttackPlayback,follow);set(AttackPitch,pitch);
      patch.parameters[AttackFrames]=recording.size();patch.parameters[AttackCrcLow]=uint16_t(crc);patch.parameters[AttackCrcHigh]=uint16_t(crc>>16);
      assert(valid(patch)&&WavetableEngine::begin());assert(WavetableEngine::telemetry().attackFrames==4096&&WavetableEngine::telemetry().attackCrc==crc);int16_t copied[64];assert(WavetableEngine::readAttack(4096,crc,0,reinterpret_cast<uint8_t*>(copied),sizeof(copied))&&!memcmp(copied,recording.data(),sizeof(copied)));assert(!WavetableEngine::readAttack(4096,crc^1,0,reinterpret_cast<uint8_t*>(copied),sizeof(copied)));
      WavetableEngine::event(note(MusicalSpi::On,44,hz));render(4);return render(45);};
    const double middleC=kAttackRootHz;
    const auto fixedLow=sound(220,false),fixedHigh=sound(440,false),fixedUp=sound(220,false,attackPitchWord(1)),atRoot=sound(middleC,true),trackedDown=sound(2*middleC,true,attackPitchWord(-1)),tracked=sound(2*middleC,true);
    assert(tone(fixedLow,880)>.025&&tone(fixedHigh,880)>.025&&tone(atRoot,880)>.025&&tone(tracked,1760)>.025&&tone(tracked,880)<.002);
    assert(tone(fixedUp,1760)>.025&&tone(fixedUp,880)<.002&&tone(trackedDown,880)>.025&&tone(trackedDown,1760)<.002);
    const unsigned before=allocations;WavetableEngine::event(note(MusicalSpi::Retune,44,440*std::exp2(1./19)));for(float x:render(10))assert(std::isfinite(x));assert(allocations==before);
    WavetableEngine::event(note(MusicalSpi::Off,44,0));render(800);assert(WavetableEngine::held()==0&&rms(render(10))<1e-7f);
    WavetableEngine::stop();corrupt=true;assert(!WavetableEngine::begin()&&!outstanding);corrupt=false;WavetableEngine::attackLoader(nullptr);patch=initial();
  }
  // At the stereo limit, each source channel retains its frequency and the
  // shared playhead finishes both channels after 256 ms (plus lookahead).
  {
    static int16_t stereo[kAttackWords];
    for (unsigned i=0; i<kAttackWords/2; ++i) {
      stereo[2*i]=int16_t(18000*std::sin(6.28318530718*880*i/kAttackRate));
      stereo[2*i+1]=int16_t(12000*std::sin(6.28318530718*1320*i/kAttackRate));
    }
    WavetableEngine::attackLoader(+[](int16_t* target,unsigned capacity,unsigned& words,uint32_t& crc,void(*)()){
      if(capacity<kAttackWords)return false;
      words=kAttackWords;std::copy_n(stereo,words,target);crc=SampleProtocol::checksum(stereo,words);return true;
    });
    patch=initial();set(Osc1Level,0);set(FilterBypass,1);set(TransientShape,3);set(Transient,50000);
    patch.parameters[AttackFrames]=(AttackStereo32<<14)|kAttackWords;
    const auto crc=SampleProtocol::checksum(stereo,kAttackWords);
    patch.parameters[AttackCrcLow]=uint16_t(crc);patch.parameters[AttackCrcHigh]=uint16_t(crc>>16);
    auto bad=patch;--bad.parameters[AttackFrames];assert(!valid(bad));
    assert(valid(patch)&&WavetableEngine::begin());
    int16_t end[64];
    assert(WavetableEngine::readAttack(kAttackWords,crc,sizeof(stereo)-sizeof(end),reinterpret_cast<uint8_t*>(end),sizeof(end)));
    assert(!memcmp(end,stereo+kAttackWords-64,sizeof(end)));
    // Its picture reads both channels across the whole recording: the louder sets each peak.
    {uint8_t peaks[MusicalSpi::kAttackShapeColumns]={};const unsigned descriptor=patch.parameters[AttackFrames];
     assert(WavetableEngine::readAttackShape(3,descriptor,crc,peaks));
     for(uint8_t peak:peaks)assert(std::abs(int(peak)-18000*255/32768)<=2);
     assert(!WavetableEngine::readAttackShape(3,descriptor,crc^1,peaks)&&!WavetableEngine::readAttackShape(3,descriptor-2,crc,peaks));}
    WavetableEngine::event(note(MusicalSpi::On,1,220));
    const unsigned before=allocations;
    std::vector<float> left,right;
    // The recording's length at 44.1 kHz, plus 300 frames of lookahead.
    constexpr unsigned ended=unsigned(uint64_t(kAttackWords/2)*44100/kAttackRate)+300,blocks=(ended+WavetableEngine::kBlockFrames-1)/WavetableEngine::kBlockFrames+8;
    for(unsigned block=0;block<blocks;++block){
      const int32_t* output=WavetableEngine::render();assert(output);
      for(unsigned i=0;i<WavetableEngine::kBlockFrames;++i){left.push_back(output[2*i]/2147483648.f);right.push_back(output[2*i+1]/2147483648.f);}
    }
    assert(tone(left,880)>.035&&tone(left,1320)<.005);
    assert(tone(right,1320)>.02&&tone(right,880)<.005);
    assert(rms(left,ended)<1e-7f&&rms(right,ended)<1e-7f&&allocations==before);
    WavetableEngine::stop();WavetableEngine::attackLoader(nullptr);patch=initial();
  }
  // Generic Engine* transport: a staged load commits whole between blocks; an
  // incomplete or invalid load keeps the playing patch; edits and routes apply.
  {
    assert(WavetableEngine::begin());patch=initial();auto target=initial();target.parameters[Cutoff]=12345;target.routes[5]={Lfo1,Frame,-30000};
    auto engine=[](MusicalSpi::Kind kind,unsigned id=0,int32_t value=0,uint16_t pressure=0){MusicalSpi::Event e;e.kind=kind;e.id=uint16_t(id);e.value=value;e.pressure=pressure;WavetableEngine::event(e);};
    const auto before=WavetableEngine::telemetry().rejected;
    engine(MusicalSpi::EngineBegin,kEngine);for(unsigned i=0;i+1<kWords;++i)engine(MusicalSpi::EngineWord,i,int32_t(word(target,i)));engine(MusicalSpi::EngineCommit);
    assert(patch.parameters[Cutoff]==initial().parameters[Cutoff]&&WavetableEngine::telemetry().rejected==before+1);
    engine(MusicalSpi::EngineBegin,4);assert(WavetableEngine::telemetry().rejected==before+2); // Another engine's layout never applies here.
    engine(MusicalSpi::EngineBegin,kEngine);for(unsigned i=0;i<kWords;++i)engine(MusicalSpi::EngineWord,i,int32_t(word(target,i)));engine(MusicalSpi::EngineCommit);
    assert(patch.parameters[Cutoff]==12345&&patch.routes[5].source==Lfo1&&patch.routes[5].depth==-30000);
    engine(MusicalSpi::EngineEdit,Brightness,40000);engine(MusicalSpi::EngineEdit,kParameters+9,1);assert(patch.parameters[Brightness]==40000&&patch.mod[0][9]==initial().mod[0][9]);
    engine(MusicalSpi::EngineRoute,5,65536,uint16_t(routeKey(Pressure,Cutoff)));assert(patch.routes[5].source==Pressure&&patch.routes[5].destination==Cutoff);
    engine(MusicalSpi::EngineRoute,5,1,uint16_t(routeKey(Pressure,Unison)));assert(patch.routes[5].destination==Cutoff);
    WavetableEngine::event(note(MusicalSpi::On,60,220));for(float x:render(4))assert(std::isfinite(x));
    WavetableEngine::stop();patch=initial();
  }
  { // Rapid envelopes must not create control-block clicks in any warp mode.
    WavetableEngine::stop();patch=initial();for(auto& route:patch.routes)route={};assert(WavetableEngine::begin());
    set(Unison,0);set(Frame,65535);set(FrameSpread,0);set(PhaseMode,1);set(AmpAttack,0);set(AmpSustain,65535);set(FilterBypass,1);
    patch.routes[0]={Envelope1,WarpAmount,65536};patch.mod[0][0]=15000;patch.mod[0][1]=26000;patch.mod[0][2]=0;patch.mod[0][7]=65535;
    const unsigned allocated=allocations;
    for(unsigned mode:{WarpBendUp,WarpBendDown,WarpSqueeze,WarpMirror,WarpCustom,WarpDuty,WarpSync})for(unsigned brightness:{24000u,65535u}){
      WavetableEngine::panic();set(WarpMode,mode);set(WarpAmount,0);set(Brightness,brightness);
      WavetableEngine::event(note(MusicalSpi::On,94,110));render(30);const auto y=render(500);
      double edges=0,inside=0;unsigned ne=0,ni=0;
      for(unsigned k=2;k<y.size();++k){const double d=y[k]-2*y[k-1]+y[k-2];if(k%128<2){edges+=d*d;++ne;}else{inside+=d*d;++ni;}}
      const double ratio=std::sqrt((edges/ne)/(inside/ni));std::cout<<"warp "<<mode<<" brightness "<<brightness<<" boundary curvature ratio "<<ratio<<"\n";
      assert(std::isfinite(ratio)&&ratio<1.7);assert(allocations==allocated);
    }
  }
  WavetableEngine::stop(); assert(!WavetableEngine::ready());
  { // Sync is level-matched to the plain table; drive and the filter switch.
    WavetableEngine::stop();patch=initial();patch.routes[0]={};assert(WavetableEngine::begin());
    set(Unison,0);set(FrameSpread,0);set(AmpAttack,0);set(AmpSustain,65535);
    auto level=[&](double hz){WavetableEngine::panic();WavetableEngine::event(note(MusicalSpi::On,95,hz));render(20);const float v=rms(render(120));WavetableEngine::panic();return v;};
    float worst=0;
    for(unsigned frame:{0u,22000u,43690u,65535u})for(double hz:{55.,220.,880.}){
      set(Frame,frame);set(WarpMode,WarpNone);const float plain=level(hz);
      for(unsigned amount:{0u,5000u,9362u,20000u,37449u,65535u}){
        set(WarpMode,WarpSync);set(WarpAmount,amount);const float db=20*std::log10(level(hz)/plain);
        worst=std::max(worst,std::fabs(db));
        if(std::fabs(db)>1.5f)std::cout<<"sync level frame "<<frame<<" "<<hz<<" Hz amount "<<amount<<": "<<db<<" dB\n";
      }
    }
    std::cout<<"sync level match worst "<<worst<<" dB\n";assert(worst<1.5f);
    set(WarpMode,WarpNone);set(Frame,65535);const float clean=level(220);
    for(unsigned mode:{DriveSoft,DriveHard,DriveFold,DriveCustom}){
      set(DriveMode,mode);set(Drive,0);const float gentle=level(220);set(Drive,65535);const float hot=level(220);
      WavetableEngine::event(note(MusicalSpi::On,96,220));for(float x:render(60))assert(std::isfinite(x)&&std::fabs(x)<1.f);
      WavetableEngine::event(note(MusicalSpi::Off,96,0));render(800);assert(rms(render(10))<1e-7f);
      std::cout<<"drive "<<mode<<" rms clean "<<clean<<" gentle "<<gentle<<" full "<<hot<<"\n";
      assert(gentle>.5f*clean&&gentle<1.5f*clean&&hot>.4f*clean&&hot<2.5f*clean);
    }
    // A sine driven hard gains harmonics; Off leaves the voice untouched.
    set(Frame,0);set(DriveMode,DriveOff);set(Drive,65535);
    auto third=[&]{WavetableEngine::panic();WavetableEngine::event(note(MusicalSpi::On,97,220));render(20);const auto y=render(120);WavetableEngine::panic();return tone(y,660)/tone(y,220);};
    const double off=third();set(DriveMode,DriveSoft);const double driven=third();assert(off<.01&&driven>.1);
    set(DriveMode,DriveOff);set(Drive,0);set(Frame,65535);
    set(Resonance,0);    set(Cutoff,20000);const float dark=level(220);set(FilterBypass,1);const float bypassed=level(220);set(Cutoff,65535);set(FilterBypass,0);const float open=level(220);
    assert(dark<.7f*open&&std::fabs(bypassed-open)<1e-4f*open);
    // Stereo offset: the right cutoff rises and the left falls; centred keeps both sides equal.
    set(Cutoff,30000);
    auto sides=[&](unsigned stereo){set(FilterStereo,stereo);WavetableEngine::panic();WavetableEngine::event(note(MusicalSpi::On,98,220));render(20);
      std::vector<float> l,r;for(unsigned b=0;b<120;++b){const int32_t* o=WavetableEngine::render();for(unsigned k=0;k<128;++k){l.push_back(o[2*k]/2147483648.f);r.push_back(o[2*k+1]/2147483648.f);}}
      WavetableEngine::panic();return std::pair<float,float>{rms(l),rms(r)};};
    const auto centred=sides(32768),rightUp=sides(65535),leftUp=sides(0);
    std::cout<<"filter stereo rms centred "<<centred.first<<"/"<<centred.second<<" right up "<<rightUp.first<<"/"<<rightUp.second<<" left up "<<leftUp.first<<"/"<<leftUp.second<<"\n";
    assert(std::fabs(centred.first-centred.second)<1e-4f*centred.first);
    assert(rightUp.second>1.2f*rightUp.first&&leftUp.first>1.2f*leftUp.second&&rightUp.first<centred.first&&rightUp.second>centred.second);
    // Offset jumps ramp across each block: a filtered sine never steps harder than its steady slope allows.
    set(Frame,0);set(Cutoff,24000);set(Resonance,30000);set(FilterStereo,32768);
    WavetableEngine::event(note(MusicalSpi::On,99,220));render(40);
    auto steepest=[&](bool swing){float worst=0,previous[2]={};bool first=true;
      for(unsigned b=0;b<120;++b){if(swing)set(FilterStereo,b&1?0:65535);const int32_t* o=WavetableEngine::render();
        for(unsigned k=0;k<128;++k)for(unsigned ch=0;ch<2;++ch){const float x=o[2*k+ch]/2147483648.f;assert(std::isfinite(x));if(!first)worst=std::max(worst,std::fabs(x-previous[ch]));previous[ch]=x;}
        first=false;}
      return worst;};
    const float steady=steepest(false),swung=steepest(true);
    std::cout<<"filter stereo steepest step steady "<<steady<<" swung "<<swung<<"\n";assert(swung<3.f*steady);
    WavetableEngine::event(note(MusicalSpi::Off,99,0));set(FilterStereo,32768);set(Resonance,0);set(Frame,65535);render(800);
  }
  { // Oscillator mix and velocity gain remain independent.
    auto measureNote=[&](uint8_t velocity){WavetableEngine::panic();WavetableEngine::event(note(MusicalSpi::On,1,220,velocity));return rms(render(60),2048);};
    sinePatch();
    const float loud=measureNote(127),soft=measureNote(32);
    const float legacyRatio=.3f+.7f*32.f/127.f;
    assert(loud>.05f&&std::fabs(soft/loud-legacyRatio)<.001f);
    set(AmpVelocity,32768);assert(std::fabs(measureNote(32)/loud-.5f*(1.f+legacyRatio))<.001f);
    set(AmpVelocity,0);assert(std::fabs(measureNote(32)/loud-1.f)<.001f);
    set(Osc1Level,32768);assert(std::fabs(measureNote(127)/loud-.25f)<.001f);
    set(Osc1Level,0);assert(measureNote(127)==0);
    set(Osc2Level,65535);const float osc2Only=measureNote(127);assert(osc2Only>.05f);
    assert(std::fabs(measureNote(32)/osc2Only-1.f)<.001f);
    set(Osc2Level,0);set(Transient,65535);
    auto attack=[&](uint8_t velocity){WavetableEngine::panic();WavetableEngine::event(note(MusicalSpi::On,1,220,velocity));return rms(render(4));};
    const float attackLoud=attack(127);assert(attackLoud>.001f&&std::fabs(attack(32)/attackLoud-1.f)<.001f);
  }
  std::cout << "Wavetable engine silence, tuning, release, clean sub, voice stealing, level glide and Engine* patch transport passed; tables=" << t.tableBytes << " bytes\n";
}

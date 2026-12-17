#include "../src/synth/protocol.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/modulators.h"
#include <cassert>
#include <cmath>
#include <iostream>
int main(){
  uint16_t values[MusicalSpi::kModSettings];for(unsigned i=0;i<MusicalSpi::kModSettings;++i)values[i]=MusicalSpi::defaultModSetting(i);
  Modulators::Config c;c.resolve(values);c.attack=.1f;c.decay=.1f;c.sustain=.4f;c.release=.2f;c.delay=.05f;c.hold=.05f;
  Modulators::State s;s.start(c,123);
  for(int i=0;i<4;++i)s.advance(c,.01f,0,true);assert(s.env==0);
  for(int i=0;i<12;++i)s.advance(c,.01f,0,true);assert(s.env>.99f);
  for(int i=0;i<20;++i)s.advance(c,.01f,0,true);assert(std::fabs(s.env-.4f)<.001f);
  s.off();for(int i=0;i<10;++i)s.advance(c,.01f,0,false);assert(s.env>.19f&&s.env<.21f);
  for(int i=0;i<11;++i)s.advance(c,.01f,0,false);assert(s.env==0&&s.stage==Modulators::State::Done);
  s.start(c,55);for(int i=0;i<9;++i)s.advance(c,.01f,0,true);const float atOff=s.env;s.off();s.advance(c,.01f,0,false);assert(s.env<atOff&&s.env>0);
  c.attack=c.decay=c.delay=c.hold=c.release=0;c.sustain=1;s.start(c,1);s.advance(c,.01f,0,true);assert(s.env==1);s.off();s.advance(c,.01f,0,false);assert(s.env==0);
  for(unsigned i : {0u,1u,4u,5u})values[i]=0;values[7]=65535;Modulators::Config zeroLoop;zeroLoop.resolve(values);assert(!zeroLoop.loop);
  c.attack=.01f;c.decay=.02f;c.sustain=.2f;c.loop=true;s.start(c,1);float lo=1,hi=0;for(int i=0;i<100;++i){s.advance(c,.002f,0,true);lo=std::min(lo,s.env);hi=std::max(hi,s.env);}assert(lo<.3f&&hi>.9f);s.off();s.advance(c,.01f,0,false);assert(s.env==0);
  c.loop=false;c.rate=2;c.smoothing=0;c.retrigger=true;c.lfoDelay=c.fade=0;
  for(unsigned shape=0;shape<6;++shape){c.shape=shape;s.start(c,7);for(int i=0;i<200;++i){s.advance(c,.005f,0,true);assert(std::isfinite(s.lfo)&&s.lfo>=-1.001f&&s.lfo<=1.001f);}}
  c.retrigger=false;c.shape=0;c.phase=0;Modulators::State a,b;a.start(c,1);b.start(c,2);a.advance(c,.005f,.25f,true);b.advance(c,.005f,.25f,true);assert(a.lfo==b.lfo&&a.lfo>.999f);
  c.retrigger=true;c.lfoDelay=.1f;c.fade=.2f;s.start(c,7);for(int i=0;i<10;++i)s.advance(c,.005f,0,true);assert(s.lfo==0);
  c.unipolar=true;for(int i=0;i<200;++i){s.advance(c,.005f,0,true);assert(s.lfo>=0&&s.lfo<=1);}
  // With Phase at zero a note starts at the knob's own setting: bipolar shapes
  // at their centre and rising where they can, unipolar ones at their lowest
  // point. Square starts high when bipolar; a falling ramp starts at its top.
  {uint16_t v[Modulators::kSettings]={};v[10]=65535;
   for(unsigned shape=0;shape<5;++shape)for(unsigned unipolar=0;unipolar<2;++unipolar){
    v[9]=uint16_t(shape*13107);v[14]=unipolar?65535:0;Modulators::Config start;start.resolve(v);start.rate=1;
    Modulators::State note;note.start(start,3);note.advance(start,1e-5f,0,true);
    const float expected=unipolar?(shape==3?1.f:0.f):(shape==4?1.f:0.f),first=note.lfo;
    assert(std::fabs(first-expected)<.002f);
    note.advance(start,.01f,0,true);if(shape<3)assert(note.lfo>first);
   }
   v[11]=16384;v[9]=0;v[14]=0;Modulators::Config quarter;quarter.resolve(v);assert(std::fabs(quarter.phase-.25f)<1e-4f);}
  // Independent wrapped free-running clocks honor rate/offset and provide
  // shared random values while newly starting voices retain the same phase.
  Modulators::Clock slowClock,fastClock;slowClock.reset(123);fastClock.reset(456);
  c.retrigger=false;c.phase=.3f;c.rate=.05f;
  for(unsigned n=0;n<100;++n)slowClock.advance(c,.01f);assert(std::fabs(slowClock.phase-.05f)<1e-5f);
  c.rate=20;const float firstRandom=fastClock.steps.value();
  for(unsigned n=0;n<100;++n)fastClock.advance(c,.01f);assert(fastClock.phase<1e-4f||fastClock.phase>.9999f);assert(fastClock.steps.value()!=firstRandom);
  c.lfoDelay=c.fade=0;c.unipolar=false;c.shape=5;a.start(c,1);b.start(c,2);a.advance(c,.01f,fastClock.phase,true,&fastClock.steps);b.advance(c,.01f,fastClock.phase,true,&fastClock.steps);assert(a.lfo==b.lfo&&a.lfo!=0);
  // Random is pseudo-random per note: different seeds give different runs,
  // and one seed never repeats a short cycle. With Smoothing it glides from
  // each value to the next (a continuous curve at full Smoothing); without it
  // the values step. Full Smoothing follows a spline, so the curve keeps
  // moving through the clock's ticks instead of resting on each one, which
  // made every step its own S-curve and the whole a wobbly sine at the rate.
  {uint16_t words[Modulators::kSettings];std::copy_n(MusicalSpi::kModDefaults,Modulators::kSettings,words);words[9]=65535;words[15]=65535;
   Modulators::Config g;g.resolve(words);assert(g.shape==5&&g.glide==1&&g.smoothing==0);
   const float dt=1/(g.rate*200);unsigned rests=0;auto run=[&](uint32_t seed,float* values,unsigned count){Modulators::State s;s.start(g,seed);assert(s.steps.previous()==0);float last=0,largest=0;rests=0;
     for(unsigned n=0;n<count*200;++n){s.advance(g,dt,0,true);const float move=std::fabs(s.lfo-last);largest=std::max(largest,move);rests+=n%200==0&&n&&move<.0002f;last=s.lfo;if(n%200==199&&values)values[n/200]=s.lfo;}return largest;};
   float first[12],second[12];const float smooth=run(7,first,12);run(8,second,12);
   // The spline's steepest slope is 3 per step for values in -1..1.
   assert(smooth<1.5f*2/200*1.05f);
   {const float longRun=run(11,nullptr,200);(void)longRun;assert(rests<200/5);}
   unsigned same=0,repeats=0;for(unsigned i=0;i<12;++i){same+=first[i]==second[i];for(unsigned j=0;j<i;++j)repeats+=first[i]==first[j];assert(std::fabs(first[i])<=1);}assert(same==0&&repeats==0);
   words[15]=32768;g.resolve(words);assert(std::fabs(g.glide-.5f)<1e-4f);const float half=run(7,nullptr,12);assert(half>smooth&&half<1.5f*2/100*1.05f);
   words[15]=0;g.resolve(words);assert(g.glide==0&&run(7,nullptr,12)>.1f);
   words[14]=65535;g.resolve(words);Modulators::State low;low.start(g,3);assert(low.steps.previous()==-1);
   // Other shapes keep the one-pole Smoothing.
   words[9]=0;words[15]=65535;g.resolve(words);assert(g.glide==0&&std::fabs(g.smoothing-.5f)<1e-6f);}
  MusicalSpi::Frame f;f.count=2;f.events[0].kind=MusicalSpi::ModSetting;f.events[0].id=9;f.events[0].value=65535;f.events[1].kind=MusicalSpi::ModRoute;f.events[1].id=7;f.events[1].velocity=1;f.events[1].value=-65536;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
  f.events[0].value=1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));f.events[0].value=0;f.events[1].id=8;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
  MusicalSpi::Queue q;f.events[1].id=7;f.events[1].velocity=0;q.push(f.events[1]);f.events[1].velocity=1;q.push(f.events[1]);assert(q.count==2);
  MusicalSpi::Queue batch;MusicalSpi::Event e;e.kind=MusicalSpi::PresetBegin;assert(batch.pushOrdered(e));
  for(unsigned i=0;i<MusicalSpi::kModSettings;i+=2){
    e={};e.kind=MusicalSpi::ModSettingsPair;e.id=i;
    e.value=int32_t(MusicalSpi::defaultModSetting(i)|(uint32_t(MusicalSpi::defaultModSetting(i+1))<<16));
    assert(batch.pushOrdered(e));
  }
  for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i)if(MusicalSpi::modRouteSent(i)){
    e={};e.kind=MusicalSpi::ModRoutePair;e.id=i;e.generation=65536;assert(batch.pushOrdered(e));
  }
  e={};e.kind=MusicalSpi::PresetCommit;assert(batch.pushOrdered(e));assert(batch.count==MusicalSpi::kModPresetEvents&&batch.transitions==0);
  { // Per-segment curves: straight by default, fast below zero, slow above, exact endpoints.
    using Modulators::curve;assert(curve(.5f,0)==.5f&&curve(0,1)==0&&curve(1,-1)==1&&curve(.5f,-1)>.9f&&curve(.5f,1)<.1f&&std::abs(curve(.5f,.5f)+curve(.5f,-.5f)-1)<1e-6f);
    uint16_t v[MusicalSpi::kModSettings];for(unsigned i=0;i<MusicalSpi::kModSettings;++i)v[i]=MusicalSpi::defaultModSetting(i);
    Modulators::Config linear;linear.resolve(v);assert(linear.attackCurve==0&&linear.decayCurve==0&&linear.releaseCurve==0);
    v[Modulators::kAttackCurve]=0;v[Modulators::kDecayCurve]=0;v[Modulators::kReleaseCurve]=65535;Modulators::Config shaped;shaped.resolve(v);
    shaped.delay=shaped.hold=linear.delay=linear.hold=0;shaped.attack=linear.attack=shaped.decay=linear.decay=shaped.release=linear.release=.1f;shaped.sustain=linear.sustain=.5f;
    auto at=[](const Modulators::Config& c,float t,bool release){Modulators::State x;x.start(c,1);x.advance(c,release?.25f:t,0,true);if(release){x.off();x.advance(c,t,0,false);}return x.env;};
    assert(at(shaped,.05f,false)>at(linear,.05f,false)+.3f);          // Fast attack.
    assert(at(shaped,.15f,false)<at(linear,.15f,false)-.1f);          // Fast decay falls sooner.
    assert(at(shaped,.05f,true)>at(linear,.05f,true)+.1f);            // Slow release holds longer.
  }
  std::cout<<"Envelope stages, release, looping, LFO shapes/timing, bounds and protocol passed\n";
}

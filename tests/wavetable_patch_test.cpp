#include "../src/synth/protocol.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
// Wavetable layout on the same transport: round trip, staged rejection, bounds.
void wavetableLayout(){
 using namespace WavetableSynth;MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];

auto original=WavetableSynth::initial();original.routes[3]={TiltX,Width,-20000};original.mod[1][9]=13107*2;assert(WavetableSynth::valid(original));
   WavetableSynth::Transfer w;w.begin();for(unsigned i=0;i<WavetableSynth::kWords;++i)assert(w.write(i,WavetableSynth::word(original,i)));assert(w.complete());
   for(unsigned i=0;i<WavetableSynth::kWords;++i)assert(WavetableSynth::word(w.patch,i)==WavetableSynth::word(original,i));
   w.begin();for(unsigned i=0;i<WavetableSynth::kWords;++i)w.write(i,i==kEdits+6?routeKey(Velocity,Unison):WavetableSynth::word(original,i));assert(!w.complete()); // Discrete selectors are not destinations.
   w.begin();assert(w.write(0,1));assert(!w.complete());
   auto q=original;assert(!setWord(q,kParameters+9,1));assert(!setWord(q,0,65536));assert(setWord(q,kParameters+kModSettings+3,9));assert(q.mod[1][3]==9);
   assert(setRoute(q,15,routeKey(Lfo2,Cutoff),-65536)&&q.routes[15].source==Lfo2&&q.routes[15].depth==-65536);
   assert(!setRoute(q,15,routeKey(Pressure,WarpMode),100)&&q.routes[15].source==Lfo2); // Discrete destinations are refused intact.
   assert(setRoute(q,kLegacyRoutes,routeKey(Pressure,Cutoff),1));
   assert(wordCount(q)==kLegacyWords+2);
   assert(w.begin(wordCount(q)));
   for(unsigned i=0;i<wordCount(q);++i)assert(w.write(i,word(q,i)));
   assert(w.complete()&&w.patch.routes[kLegacyRoutes].depth==1);
   assert(!setRoute(q,WavetableSynth::kRoutes,routeKey(Pressure,Cutoff),1)&&!setRoute(q,0,routeKey(SourceCount,0),5));
   assert(setRoute(q,15,routeKey(SourceCount,0),0)&&q.routes[15].source==SourceCount);
   e.kind=MusicalSpi::EngineBegin;e.id=WavetableSynth::kEngine;e.value=0;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));e.id=8;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
   e.kind=MusicalSpi::EngineRoute;e.id=15;e.pressure=uint16_t(routeKey(Lfo2,Cutoff));e.value=-65536;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
 }
// The modulation matrix: modifier and curve words, validation and the scale.
void wavetableMatrix(){
 using namespace WavetableSynth;
 auto p=initial();p.routes[2]={Velocity,Cutoff,30000};p.modifiers[1]={2,Pressure,1,-12000};p.modifiers[5]={0,Lfo1,0,kModifierUnity};
 p.curves[0][0]=2;p.curves[0][1]=20000;p.curves[0][2]=50000;p.curves[0][3]=40000;p.curves[0][4]=65535;p.curves[0][5]=65535;p.curves[0][6]=Modulators::kLinear;
 assert(valid(p));
 Transfer t;t.begin();for(unsigned i=0;i<kWords;++i)assert(t.write(i,word(p,i)));assert(t.complete());
 assert(!memcmp(t.patch.modifiers,p.modifiers,sizeof(p.modifiers))&&!memcmp(t.patch.curves,p.curves,sizeof(p.curves)));
 assert(word(p,kMatrixBase+2)==modifierKey(2,Pressure,1)&&word(p,kMatrixBase+3)==32768-12000&&word(p,kCurveBase+1)==20000);
 assert(word(initial(),kMatrixBase)==modifierKey(0,SourceCount,0)&&word(initial(),kMatrixBase+1)==32768);
 auto q=p;
 assert(!setWord(q,kMatrixBase,1u<<15)&&!setWord(q,kMatrixBase,modifierKey(0,SourceEnd,0))&&!setWord(q,kMatrixBase,modifierKey(0,Velocity,kMatrixCurves+1)));
 assert(!setWord(q,kMatrixBase+1,0)&&!setWord(q,kMatrixBase+1,65536)&&!memcmp(&q,&p,sizeof(p)));
 assert(setWord(q,kMatrixBase,modifierKey(2,Velocity,kMatrixCurves))&&q.modifiers[0].route==2&&q.modifiers[0].curve==kMatrixCurves&&valid(q));
 // A modifier needs its route in use; clearing the route takes its modifiers.
 q=p;q.routes[2].depth=0;assert(!valid(q));q=p;q.modifiers[5].route=9;assert(!valid(q));
 q=p;assert(setRoute(q,2,routeKey(SourceCount,0),0)&&q.modifiers[1].source==SourceCount&&q.modifiers[5].source==Lfo1&&valid(q));
 q=p;assert(setRoute(q,2,routeKey(Velocity,Cutoff),0)&&q.modifiers[1].source==SourceCount&&valid(q));
 q=p;assert(setRoute(q,2,routeKey(TiltY,Cutoff),-500)&&q.modifiers[1].source==Pressure&&valid(q));
 // A bypassed route keeps its depth and modifiers, on every copy of the patch.
 {q=p;assert(setRoute(q,2,routeKey(Velocity,Cutoff,true),30000)&&q.routes[2].bypassed&&!routeActive(q.routes[2])&&q.modifiers[1].source==Pressure&&valid(q));
  assert(word(q,kEdits+4)==(routeKey(Velocity,Cutoff)|1u<<12));
  Transfer b;b.begin();for(unsigned i=0;i<kWords;++i)assert(b.write(i,word(q,i)));assert(b.complete()&&b.patch.routes[2].bypassed&&b.patch.modifiers[1].source==Pressure);
  assert(setRoute(q,2,routeKey(Velocity,Cutoff),30000)&&routeActive(q.routes[2])&&q.modifiers[1].source==Pressure);
  auto r=p;assert(!setRoute(r,2,routeKey(SourceCount,0,true),0)&&!setRoute(r,2,routeKey(Velocity,Cutoff)|5u<<13,30000)&&!setRoute(r,2,routeKey(Velocity,Cutoff)|3u<<16,30000)&&!setRoute(r,2,routeKey(Velocity,Cutoff)|1u<<18,30000)&&!setWord(r,kEdits+4,routeKey(Velocity,Cutoff)|5u<<13)&&!setWord(r,kEdits+4,routeKey(Velocity,Cutoff)|3u<<16)&&!setWord(r,kEdits+4,routeKey(Velocity,Cutoff)|1u<<18)&&!setWord(r,kEdits+5,131073));
  assert(setWord(r,kEdits+4,routeKey(Velocity,Cutoff,true))&&r.routes[2].bypassed&&r.routes[2].source==Velocity&&valid(r));
  r=initial();r.routes[5].bypassed=1;assert(!valid(r));}
 // A modifier may scale an FX rack connection, read from a global source;
 // input gain, which each voice applies, takes any source. Its connection
 // survives the key word.
 {const unsigned cutoff=kRackConnection+unsigned(SynthFx::target(20))*SynthFx::kSources+1,input=kRackConnection+kRackInputTarget*SynthFx::kSources;
  q=p;q.modifiers[3]={cutoff,Joystick,2,9000};assert(valid(q)&&connection(q.modifiers[3])==cutoff);
  for(unsigned source:{unsigned(TiltX),unsigned(TiltY),unsigned(Lfo1),unsigned(Joystick),unsigned(Pedal),unsigned(Spring),unsigned(Lfo2)}){q.modifiers[3].source=source;assert(valid(q));}
  for(unsigned source:{unsigned(Velocity),unsigned(Pressure),unsigned(Envelope1),unsigned(Envelope2),unsigned(KeyTracking)}){q.modifiers[3].source=source;assert(!valid(q));}
  for(unsigned source:{unsigned(Velocity),unsigned(Pressure),unsigned(Envelope2),unsigned(KeyTracking),unsigned(TiltX)}){q.modifiers[3]={input+2,source,0,9000};assert(valid(q));}
  q.modifiers[3]={kConnections,TiltX,0,9000};assert(!valid(q));
  q=p;assert(setWord(q,kMatrixBase+6,modifierKey(cutoff,Pedal,1))&&setWord(q,kMatrixBase+7,32768-3000)&&connection(q.modifiers[3])==cutoff&&q.modifiers[3].curve==1&&valid(q));
  assert(word(q,kMatrixBase+6)==modifierKey(cutoff,Pedal,1)&&modifierKey(cutoff,Pedal,1)<65536);
  Transfer b;b.begin();for(unsigned i=0;i<kWords;++i)assert(b.write(i,word(q,i)));assert(b.complete()&&!memcmp(b.patch.modifiers,q.modifiers,sizeof(q.modifiers)));
  // A rack modifier outlives the voice route it shares a low index with.
  assert(setRoute(q,cutoff&63,routeKey(SourceCount,0),0)&&connection(q.modifiers[3])==cutoff);}
 // Saving bakes bypass in: bypassed routes and their modifiers go, and so do
 // modifiers on rack connections with no depth.
 {q=p;q.routes[2].bypassed=1;q.modifiers[7]={kRackConnection+1,TiltX,0,500};q.modifiers[8]={kRackConnection+2,TiltY,0,500};
  bakeBypass(q,[](unsigned t,unsigned s){return t==0&&s==2?100:0;});
  assert(q.routes[2].source==SourceCount&&q.modifiers[1].source==SourceCount&&q.modifiers[5].source==Lfo1);
  assert(q.modifiers[7].source==SourceCount&&q.modifiers[8].source==TiltY&&valid(q));}
 // An unused modifier carries nothing; a curve needs at least one point.
 q=p;q.modifiers[3].depth=5;assert(!valid(q));q=p;q.modifiers[3].route=1;assert(!valid(q));q=p;q.curves[2][0]=0;assert(!valid(q));
 // A new sound starts with the four preset curves; older ones keep straight curves.
 {const auto fresh=initial();assert(fresh.curves[0][0]==1&&fresh.curves[0][3]==55705&&fresh.curves[2][0]==2&&fresh.curves[3][0]==3&&valid(fresh));
  assert(curveAt(fresh.curves[0],.5f)<.1f&&curveAt(fresh.curves[1],.5f)>.9f&&std::abs(curveAt(fresh.curves[2],.5f)-.5f)<.01f&&curveAt(fresh.curves[3],.4f)==0.f);}
 // Editing one word at a time from unused to used, and back, stays valid.
 auto plain=initial();for(auto* c:plain.curves)straightCurve(c);q=plain;
 assert(setWord(q,kMatrixBase+4,modifierKey(0,TiltX,0))&&valid(q)&&setWord(q,kMatrixBase+5,32768+16000)&&valid(q));
 assert(setWord(q,kMatrixBase+5,32768)&&setWord(q,kMatrixBase+4,modifierKey(0,SourceCount,0))&&valid(q)&&!memcmp(&q,&plain,sizeof(q)));
 // Key tracking rises across the whole MIDI range, stops at its ends, and takes
 // a range like velocity.
 {const auto at=[](float note){return keyTracking((note-69)/12);};
  for(int n=0;n<128;++n)assert(std::abs(at(n)-n/127.f)<1e-5f);
  assert(at(-20)==0.f&&at(150)==1.f);
  q=plain;assert(setRoute(q,2,routeKey(KeyTracking,Cutoff)|unsigned(Modulation::Bipolar)<<16,30000)&&valid(q)&&routeRange(q,2)==Modulation::Bipolar);}
 // Scale: depth 0 is exactly one; a positive depth opens the route with the
 // source, a negative one closes it; a straight drawn curve matches none.
 for(float x:{0.f,.3f,1.f,-.6f}){
  assert(modifierScale(plain,Modifier{0,Velocity,0,0},x)==1.f);
  assert(std::abs(modifierScale(plain,Modifier{0,Velocity,0,kModifierUnity},x)-x)<1e-6f);
  assert(std::abs(modifierScale(plain,Modifier{0,Velocity,0,-kModifierUnity},x)-(1-x))<1e-6f);
  assert(modifierScale(plain,Modifier{0,Velocity,1,kModifierUnity/2},x)==modifierScale(plain,Modifier{0,Velocity,0,kModifierUnity/2},x));
 }
 assert(modifierScale(plain,Modifier{0,Velocity,0,-kModifierUnity},0)==1.f&&modifierScale(plain,Modifier{0,Velocity,0,kModifierUnity},0)==0.f);
 // A prepared curve reads exactly like the words it came from.
 {PreparedCurve prepared;Patch bent=p;bent.curves[1][0]=3;for(unsigned i=0;i<3;++i){bent.curves[1][1+3*i]=uint16_t(15000+20000*i);bent.curves[1][2+3*i]=uint16_t(60000-25000*i);bent.curves[1][3+3*i]=uint16_t(8000+24000*i);}
  for(const uint16_t* curve:{static_cast<const uint16_t*>(bent.curves[0]),static_cast<const uint16_t*>(bent.curves[1]),static_cast<const uint16_t*>(plain.curves[2])}){prepareCurve(prepared,curve);for(float x=0;x<=1.f;x+=1.f/64)assert(curveAt(prepared,x)==curveAt(curve,x));}}
 // A drawn curve shapes a bipolar source's size and keeps its sign.
 // A curve can start above zero; one drawn before it could starts at zero.
 {Patch s=plain;assert(curveStart(s.curves[0])==0&&curveAt(s.curves[0],0)==0);
  s.curves[0][0]=uint16_t(1|2048u<<4);assert(valid(s)&&curveCount(s.curves[0])==1&&std::abs(curveAt(s.curves[0],0)-.5f)<1e-3f&&std::abs(curveAt(s.curves[0],.5f)-.75f)<1e-3f&&curveAt(s.curves[0],1)==1);
  PreparedCurve ready;prepareCurve(ready,s.curves[0]);for(float x:{0.f,.2f,.7f,1.f})assert(std::abs(curveAt(ready,x)-curveAt(s.curves[0],x))<1e-6f);
  s.parameters[WarpCurve]|=100u<<4;assert(valid(s));s.parameters[DriveCurve]|=100u<<4;assert(!valid(s));
  s=plain;s.curves[1][0]=uint16_t(9|5u<<4);assert(!valid(s));}
 const float up=modifierScale(p,Modifier{0,TiltX,1,kModifierUnity},.5f),down=modifierScale(p,Modifier{0,TiltX,1,kModifierUnity},-.5f);
 assert(std::abs(up-curveAt(p.curves[0],.5f))<1e-6f&&std::abs(down+up)<1e-6f&&up>.5f);
 // Schema 18: a route reads its source through a matrix curve, carried in its
 // key's top three bits; removing the route clears it, and the words round-trip.
 {Patch c=plain;
  assert(setRoute(c,3,routeKey(TiltX,Cutoff,false,2),20000)&&routeCurve(c,3)==2&&routeCurve(c,2)==0&&valid(c));
  assert(word(c,kEdits+6)==routeKey(TiltX,Cutoff,false,2)&&keyCurve(word(c,kEdits+6))==2&&withKeyCurve(word(c,kEdits+6),0)==routeKey(TiltX,Cutoff));
  assert(!setRoute(c,3,routeKey(TiltX,Cutoff,false,5),20000)&&routeCurve(c,3)==2);
  assert(!setRoute(c,4,routeKey(SourceCount,0,false,1),0));
  Transfer t;t.begin(wordCount(c));for(unsigned i=0;i<wordCount(c);++i)assert(t.write(i,word(c,i)));assert(t.complete()&&!memcmp(&t.patch,&c,sizeof(c)));
  assert(setRoute(c,3,routeKey(SourceCount,0),0)&&routeCurve(c,3)==0&&valid(c));
  Patch bad=plain;setRouteReading(bad,9,1,0);assert(!valid(bad));
  // The curve keeps a bipolar source's sign.
  const auto curveOf=[&](unsigned n,float x){return curveAt(p.curves[n-1],x);};
  assert(curvedSource(0,-.4f,curveOf)==-.4f&&std::abs(curvedSource(1,-.5f,curveOf)+curveAt(p.curves[0],.5f))<1e-6f);
  // A route's range rides above its curve in the key and shares its nibble:
  // a sound from before ranges reads each source as it comes.
  Patch g=plain;const uint32_t key=routeKey(Velocity,Cutoff,false,2,Modulation::Bipolar);
  assert(setRoute(g,3,key,20000)&&routeCurve(g,3)==2&&routeRange(g,3)==Modulation::Bipolar&&word(g,kEdits+6)==key&&keyRange(key)==Modulation::Bipolar&&keyCurve(key)==2&&valid(g));
  assert(withKeyRange(key,0)==routeKey(Velocity,Cutoff,false,2)&&withKeyCurve(key,0)==routeKey(Velocity,Cutoff,false,0,Modulation::Bipolar));
  for(unsigned curve=0;curve<=kMatrixCurves;++curve)for(unsigned range=0;range<Modulation::RangeCount;++range){
    assert(setRoute(g,4,routeKey(Lfo1,Cutoff,true,curve,range),-5)&&routeCurve(g,4)==curve&&routeRange(g,4)==range&&routeCurve(g,3)==2&&valid(g));}
  // Tilt keeps the sound's own setting, and an unused slot has no range.
  assert(!setRoute(g,5,routeKey(TiltX,Cutoff,false,0,Modulation::Unipolar),20000)&&!setRoute(g,5,routeKey(SourceCount,0,false,0,1),0));
  {Patch t=plain;t.routes[3]={Joystick,Cutoff,20000};setRouteReading(t,3,0,Modulation::Unipolar);assert(!valid(t));}
  assert(setRoute(g,3,routeKey(SourceCount,0),0)&&!routeReading(g,3));
  // The whole sound travels with its ranges.
  Transfer moved;moved.begin();for(unsigned i=0;i<kWords;++i)assert(moved.write(i,word(g,i)));
  assert(moved.complete()&&routeReading(moved.patch,4)==routeReading(g,4));
  MusicalSpi::Frame f;f.count=1;auto& route=f.events[0];route.kind=MusicalSpi::EngineRoute;route.id=3;route.pressure=uint16_t(key);route.velocity=uint8_t(keyRange(key));route.value=20000;
  MusicalSpi::seal(f);assert(MusicalSpi::valid(f));route.velocity=3;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
 }
}
int main(){
 MusicalSpi::Frame ready;ready.count=1;ready.events[0].kind=MusicalSpi::PlaybackReady;ready.events[0].velocity=1;MusicalSpi::seal(ready);assert(MusicalSpi::valid(ready));ready.events[0].value=1;MusicalSpi::seal(ready);assert(!MusicalSpi::valid(ready));
 MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::EngineBegin;e.id=4;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
 e.id=WavetableSynth::kEngine;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
 e.kind=MusicalSpi::VoiceLimit;e.id=8;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));e.value=0;
 e.kind=MusicalSpi::EngineWord;e.id=MusicalSpi::kEngineWords;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));e.id=0;e.value=131072;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
 e.kind=MusicalSpi::EngineRoute;e.id=MusicalSpi::kEngineRoutes;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
 wavetableLayout();
 wavetableMatrix();
 std::cout<<"Wavetable layout and matrix, and SPI validation passed\n";
}

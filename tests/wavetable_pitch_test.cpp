#include "../src/synth/wavetable_pitch.h"
#include "../src/synth/wavetable_patch.h"
#include "../src/synth/protocol.h"
#include <cassert>
#include <cmath>
#include <iostream>
using namespace WavetableSynth;
int main(){
 SynthTuning::Grid g;const float a=std::log2(220.f),center=32768.f/65535.f;
 auto offset=[](float value){return (32768.f+32767.f*value)/65535.f;};
 assert(std::fabs(std::exp2(WavetablePitch::logPitch(a,center,3,2))-330)<.001);
 assert(std::fabs(std::exp2(WavetablePitch::logPitch(a,offset(7.f/24),1,1))-329.62756)<.001);
 assert(std::fabs(std::exp2(WavetablePitch::logPitch(a,offset(-.5f),3,2,offset(1.f/12)))-165*std::exp2(1.f/144))<.001);
 g.count=19;for(unsigned i=0;i<19;++i)g.pitch[i]=float(i)/19;
 assert(g.valid());assert(std::fabs(g.offset(a,7)-a-7.f/19)<1e-5);
 g.count=3;g.root=a;g.pitch[0]=0;g.pitch[1]=std::log2(1.2f);g.pitch[2]=std::log2(1.6f);
 assert(g.valid());assert(std::fabs(std::exp2(g.offset(a,1))-264)<.001);
 assert(std::fabs(std::exp2(g.offset(std::log2(264.f),1))-352)<.002);
 assert(std::fabs(std::exp2(g.offset(a,-1))-176)<.001);
 assert(std::fabs(std::exp2(g.nearest(std::log2(385.f)))-352)<.002);
 g.period=std::log2(3.f);g.pitch[1]=g.period/3;g.pitch[2]=2*g.period/3;
 assert(g.valid()&&std::fabs(std::exp2(g.offset(a,-3))-220.f/3)<.001);
 SynthTuning::Transfer transfer;const auto hash=g.checksum();
 assert(transfer.begin(g.count,g.root,g.period,1));assert(transfer.write(0,0,1));assert(!transfer.complete(hash,1));
 assert(transfer.begin(g.count,g.root,g.period,2));assert(!transfer.write(1,g.pitch[1],2));
 assert(transfer.begin(g.count,g.root,g.period,3));for(unsigned i=0;i<g.count;++i)assert(transfer.write(i,g.pitch[i],3));assert(!transfer.complete(hash^1,3));
 assert(transfer.begin(g.count,g.root,g.period,4));for(unsigned i=0;i<g.count;++i)assert(transfer.write(i,g.pitch[i],4));assert(transfer.complete(hash,4));
 assert(std::fabs(WavetablePitch::beatHz(.5f)-2)<1e-6);
 MusicalSpi::Queue queue;MusicalSpi::Event ordered;ordered.generation=1;
 for(auto kind:{MusicalSpi::TuningBegin,MusicalSpi::TuningData,MusicalSpi::TuningCommit}){ordered.kind=kind;assert(queue.pushOrdered(ordered));}
 for(auto kind:{MusicalSpi::TuningBegin,MusicalSpi::TuningData,MusicalSpi::TuningCommit}){assert(queue.pop(ordered)&&ordered.kind==kind);}
 MusicalSpi::TimedQueue incoming;ordered.kind=MusicalSpi::TuningData;ordered.id=0;assert(incoming.push(ordered));ordered.kind=MusicalSpi::TuningBegin;assert(incoming.push(ordered));ordered.kind=MusicalSpi::TuningData;assert(incoming.push(ordered));assert(incoming.count==3);
 MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::TuningBegin;e.id=g.count;e.generation=1;e.value=int32_t(SynthTuning::bits(g.root));e.timestamp_us=SynthTuning::bits(g.period);MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
 e.timestamp_us=SynthTuning::bits(NAN);MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
 auto p=initial();assert(valid(p));assert(kParameters==158&&kEdits==326&&kLegacyWords==358);
 // Which part of an attack recording plays: whole by default, at least two frames, never past its end.
 {auto a=attackRegion(p.parameters,8000);assert(a.start==0&&a.frames==8000);
  auto q=p;q.parameters[AttackStart]=32768;q.parameters[AttackLength]=16384;a=attackRegion(q.parameters,8000);assert(a.start==4000&&a.frames==2000);
  q.parameters[AttackLength]=65535;a=attackRegion(q.parameters,8000);assert(a.start==4000&&a.frames==4000);
  q.parameters[AttackStart]=65535;q.parameters[AttackLength]=0;a=attackRegion(q.parameters,8000);assert(a.start==7998&&a.frames==2);
  q.parameters[AttackGain]=uint16_t(int16_t(-1024));assert(valid(q)&&attackGainDb(q.parameters[AttackGain])==-1.f);q.parameters[AttackGain]=0;
  q.parameters[AttackReverse]=optionValue(AttackReverse,1);assert(valid(q)&&option(AttackReverse,q.parameters[AttackReverse])==1&&!modulatable(AttackFadeIn,0));}
 assert(!setWord(p,CarrierRatioDen,0));assert(!modulatable(Partial1Num,Pressure));assert(modulatable(Partial4Interval,Lfo1));
 for(unsigned id=0;id<kParameters;++id)if(reserved(id)){assert(!p.parameters[id]&&!setWord(p,id,1)&&!modulatable(id,Lfo1));}
 assert(options(UnisonMode)==2&&!discrete(CarrierReserved));
 std::cout<<"Wavetable ratios, cents offsets, beat units and atomic tuning transfer passed\n";
}

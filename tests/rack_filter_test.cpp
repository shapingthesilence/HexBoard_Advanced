#include <cassert>
#include <cmath>
#include <iostream>
#include "../firmware/audio/HexBoard_Audio/src/synth/rack_filter.h"
#include "../src/synth/protocol.h"
// Resonance at Q 0.5, the scale's floor before it reached down to 0.3.
constexpr float kHalfQ=MusicalSpi::kFilterDefaultResonance/65535.f;
double sine(unsigned mode,double frequency,float gain=1,float resonance=kHalfQ){RackFilter::State state;const auto c=RackFilter::resolve(std::log2(1000.f/20)/9.813781f,resonance,1,mode,gain);state.current=c;double energy=0;
 for(unsigned b=0;b<100;++b)state.process(128,c,[&](unsigned i,unsigned){return float(.1*std::sin(6.283185307*frequency*(b*128+i)/44100));},[&](unsigned,unsigned,float y){assert(std::isfinite(y));if(b>50)energy+=y*y;});return energy;}
static_assert(SynthFx::tiltPolarity(-300,SynthFx::kTiltBipolar)==-300&&SynthFx::tiltPolarity(-300,SynthFx::kTiltEitherWay)==300&&SynthFx::tiltPolarity(300,SynthFx::kTiltEitherWay)==300&&
              SynthFx::tiltPolarity(-300,SynthFx::kTiltPositive)==0&&SynthFx::tiltPolarity(300,SynthFx::kTiltPositive)==300&&
              SynthFx::tiltPolarity(-300,SynthFx::kTiltNegative)==300&&SynthFx::tiltPolarity(300,SynthFx::kTiltNegative)==0,"Tilt polarity");
int main(){
 // Decay spans 50 ms to 8 s; room size 10% to the full room.
 assert(std::abs(SynthFx::roomDecay(0)-.05f)<1e-6f&&std::abs(SynthFx::roomDecay(1)-8)<1e-3f&&std::abs(SynthFx::roomScale(0)-.1f)<1e-6f&&SynthFx::roomScale(1)==1);
 assert(sine(0,100)>sine(0,10000)*1000);assert(sine(2,10000)>sine(2,100)*1000);assert(sine(1,1000)>sine(1,100)*10);
 // Response fingerprints at a fixed 1 kHz cutoff. Energy is amplitude squared.
 const double pass=sine(1,1000);
 assert(sine(3,1000)<pass*1e-6 && sine(3,100)>pass*.9);
 // The bell and both shelves take an amount: flat at unity, a boost or a cut
 // at the cutoff (bell) or to one side of it (shelves).
 for(unsigned mode:{4u,6u,7u})for(double hz:{100.,1000.,10000.})assert(std::abs(sine(mode,hz)/pass-1)<.01);
 assert(std::abs(sine(4,1000,3)/pass-9)<.01 && sine(4,10000,3)<pass*1.5 && std::abs(sine(4,1000,.5f)/pass-.25)<.01);
 // A bell cut mirrors the boost: at every frequency the two responses multiply to unity.
 for(double hz:{300.,700.,1000.,1500.,4000.})assert(std::abs(sine(4,hz,3)*sine(4,hz,1/3.f)/(pass*pass)-1)<.02);
 // Resonance runs from Q 0.3 to 8: the band-pass narrows across it, and the old linear values keep their Q.
 assert(std::abs(SynthFx::filterQ(0)-.3f)<1e-5f&&std::abs(SynthFx::filterQ(1)-8)<1e-3f&&std::abs(SynthFx::filterQ(kHalfQ)-.5f)<1e-3f);
 for(float old:{0.f,.0916f,.5f,1.f})assert(std::abs(SynthFx::filterQ(SynthFx::filterResonanceFromLinear(old))-(.5f+7.5f*old))<1e-3f);
 assert(sine(1,300,1,0)>sine(1,300)*1.5&&sine(1,300)>sine(1,300,1,1)*10);
 std::cout<<"Shelves at +12 dB: high "<<sine(6,10000,4)/pass<<" above, "<<sine(6,100,4)/pass<<" below; low "<<sine(7,100,4)/pass<<" below, "<<sine(7,10000,4)/pass<<" above; high at -12 dB "<<sine(6,10000,.25f)/pass<<"\n";
 assert(std::abs(sine(6,10000,4)/pass-16)<1.5 && std::abs(sine(6,100,4)/pass-1)<.15 && sine(6,10000,.25f)<pass*.1);
 assert(std::abs(sine(7,100,4)/pass-16)<1.5 && std::abs(sine(7,10000,4)/pass-1)<.15);
 const double hollowNull=44100/3.141592653589793*std::atan(2*std::tan(3.141592653589793*1000/44100));
 assert(sine(5,hollowNull)<pass*1e-6 && sine(5,100)>pass*.9 && sine(5,10000)>pass*.04);
 // The former bright shelf: lows down 12 dB, highs kept.
 assert(sine(7,100,.25f)<pass*.12 && sine(7,10000,.25f)>pass*.9);
 RackFilter::State state;double peak=0;float previous=0,maxStep=0;
 for(unsigned b=0;b<2000;++b){const auto c=RackFilter::resolve((b%100)/99.f,1,1,(b/100)%8,b%200<100?4.f:.25f);
 state.process(128,c,[&](unsigned i,unsigned){return .05f*std::sin(6.283185307*440*(b*128+i)/44100);},[&](unsigned,unsigned ch,float y){assert(std::isfinite(y));peak=std::max(peak,double(std::abs(y)));if(!ch){maxStep=std::max(maxStep,std::abs(y-previous));previous=y;}});}
 assert(peak<2&&maxStep<.2);state.clear();assert(state.ic1[0]==0&&state.ic2[1]==0);
 MusicalSpi::Frame frame;frame.count=2;auto& a=frame.events[0];a.kind=MusicalSpi::FxRoute;a.id=11;a.velocity=4;a.value=-65536;auto& b=frame.events[1];b=a;b.velocity=3;b.value=65536;MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 MusicalSpi::Queue queue;assert(queue.push(a)&&queue.push(b)&&queue.count==2);a.value=123;assert(queue.push(a)&&queue.count==2);frame.events[0].velocity=6;MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));frame.events[0].velocity=7;MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));
 int32_t routes[SynthFx::kTargets][SynthFx::kSources]={};routes[11][4]=65536;const auto legal=[&]{return SynthFx::validRoutes([&](unsigned t,unsigned s){return routes[t][s];});};assert(legal());for(auto& v:routes[11])v=1;assert(legal());routes[11][0]=65537;assert(!legal());
 // Seven sources: the last route pair carries LFO 2 alone.
 {MusicalSpi::Frame pair;pair.count=1;auto& e=pair.events[0];e.kind=MusicalSpi::FxRoutePair;e.id=2;e.velocity=3;e.value=1000;e.generation=65536;MusicalSpi::seal(pair);assert(MusicalSpi::valid(pair));
  e.generation=65537;MusicalSpi::seal(pair);assert(!MusicalSpi::valid(pair));e.velocity=4;e.generation=65536;MusicalSpi::seal(pair);assert(!MusicalSpi::valid(pair));}
 std::cout<<"Rack filter response, stereo state, coefficient sweeps, route bounds/coalescing passed; peak="<<peak<<", step="<<maxStep<<"\n";
}

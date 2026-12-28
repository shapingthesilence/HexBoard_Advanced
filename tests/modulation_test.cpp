#include "../src/synth/protocol.h"
#include "../src/synth/modulators.h"
#include <cassert>
#include <iostream>
using namespace Modulation;
namespace {
bool near(float a,float b,float by=1e-5f){return std::abs(a-b)<=by;}
Source straight(unsigned i){return Source(i);}
// One LFO with its switch set either way, a note into its life.
Sources lfo(bool unipolar,float delay,float fade,float smoothing,unsigned blocks){
  uint16_t words[Modulators::kSettings]={};words[10]=65535;words[16]=words[17]=words[6]=32768;words[14]=unipolar?65535:0;
  Modulators::Config c;c.resolve(words);c.rate=3;c.lfoDelay=delay;c.fade=fade;c.smoothing=smoothing;c.phase=.2f;
  Modulators::State s;s.start(c,7);for(unsigned i=0;i<blocks;++i)s.advance(c,128.f/44100,0,true);
  Sources in;in.value[Lfo1]=s.lfo;in.level[0]=s.level;in.unipolar[0]=unipolar;return in;
}
}
int main(){
  // Depth words: a range above the depth, the depth alone without one.
  for(int32_t depth:{-65536,-65535,-1,0,1,30000,65536})for(unsigned range=0;range<RangeCount;++range){
    const int32_t word=depthWord(depth,range);
    assert(wordDepth(word)==depth&&wordRange(word)==(depth?range:0)&&(range||word==depth)&&!word==!depth);
    assert(validWord(word,Velocity)&&validWord(word,Lfo2)&&validWord(word,TiltX)==(!depth||!range));
    assert(word+kDepthLimit>=0&&word+kDepthLimit<(1<<21)); // The 21-bit transports.
  }
  for(int32_t bad:{-65537,65537,kRangeStep,kRangeStep+65537,2*kRangeStep,3*kRangeStep,3*kRangeStep+5})assert(!validWord(bad,Velocity));
  for(unsigned source:{TiltX,TiltY,Joystick,SourceCount,Spring,SourceEnd})assert(!ranged(source));
  for(unsigned source:{Velocity,Pressure,ReleaseVelocity,Envelope1,Lfo1,Envelope2,Lfo2,Pedal,KeyTracking})assert(ranged(source));

  // Velocity from nothing up, or either side of the middle.
  const auto curve=[](unsigned n,float x){return n==1?x*x:x;};
  for(float v:{0.f,.25f,.5f,1.f}){
    Sources in;in.value[Velocity]=v;
    assert(read(in,Velocity)==v&&read(in,Velocity,Unipolar)==v&&near(read(in,Velocity,Bipolar),2*v-1));
    // A curve shapes the touch, then the middle is taken.
    assert(near(read(in,Velocity,Bipolar,1,curve),2*v*v-1)&&read(in,Velocity,SourceRange,1,curve)==v*v);
  }
  // One LFO read both ways gives the same whichever way its switch points,
  // through its delay, fade and smoothing.
  for(unsigned blocks:{1u,20u,90u,300u,900u})for(float smoothing:{0.f,.05f}){
    const auto both=lfo(false,.1f,.5f,smoothing,blocks),up=lfo(true,.1f,.5f,smoothing,blocks);
    // The switch moves where a cycle starts, so compare each with itself.
    for(const auto* in:{&both,&up}){
      const float b=read(*in,Lfo1,Bipolar),u=read(*in,Lfo1,Unipolar);
      assert(near(u,.5f*(in->level[0]+b))&&u>=-1e-5f&&u<=1.0001f&&b>=-1.0001f&&b<=1.0001f);
      assert(read(*in,Lfo1)==(in->unipolar[0]?u:b));
    }
    // Before the delay ends nothing moves in either range.
    if(blocks==20)assert(!both.level[0]&&!read(both,Lfo1,Unipolar)&&!read(up,Lfo1,Bipolar));
  }
  // A bipolar LFO through a curve keeps its sign; raised, it uses the curve once.
  {Sources in;in.value[Lfo1]=-.5f;assert(near(read(in,Lfo1,Bipolar,1,curve),-.25f)&&near(read(in,Lfo1,Unipolar,1,curve),.0625f));}

  // A row of words adds up only what is in use, scaled when asked.
  {int32_t words[3]={depthWord(32768,Bipolar),0,-65536};Sources in;in.value[0]=.75f;in.value[2]=.5f;
   const unsigned used=usedWords<3>(words);assert(used==5);
   assert(near(sum<straight>(words,used,in),.5f*.5f-.5f));
   const float scale[3]={2,9,0};assert(near(sum<straight>(words,used,in,scale),.5f));
   assert(sum<straight>(words,0,in)==0);}

  // Physical's 16-bit depths and their ranges, kept in the settings block.
  {using namespace PhysicalPitch;uint16_t s[kSettings];for(unsigned i=0;i<kSettings;++i)s[i]=MusicalSpi::defaultModSetting(i);
   assert(s[kRanges]==0&&kRanges==148&&kCoarse==158&&s[kCoarse]==24&&kTouchNode==173&&kContour==292&&kContourRoutes==326&&kKeyRoutes==340&&kExtensions==390&&kPartnerAlone==502&&kPartnerPan==503&&kSettings==535&&MusicalSpi::kModPresetEvents<=MusicalSpi::kControlBudget);
   for(unsigned i=0;i<kSourceCount;++i)assert(s[kCoarseRoutes+i]==kNeutral&&!coarseRange(s,i));
   for(unsigned id=kTouchNode;id<kDetailRoutes;++id){
     const unsigned limits[]={7,4,3,4800,100,100,200};
     const unsigned limit=limits[id-kTouchNode];
     assert(MusicalSpi::validModSetting(id,s[id])&&MusicalSpi::validModSetting(id,limit)&&!MusicalSpi::validModSetting(id,limit+1));
   }
   for(unsigned row=0;row<ExtensionCount;++row){
     const auto base=extension(row);
     assert(s[base]==(row==PairRing||row==PairPitch?32768:row==PairPoint?22937:row==PairPan?kPanCentre:0));
     for(unsigned src=0;src<kExtSources;++src){
       assert(s[base+1+src]==kNeutral&&MusicalSpi::validModSetting(base+1+src,65535));
       const auto cell=PhysicalMatrix::kExtension+row*kExtSources+src;
       assert(PhysicalMatrix::validCell(cell)&&PhysicalMatrix::voiceCell(cell)==(kKeyRows+row)*kExtSources+src);
     }
     assert(!MusicalSpi::validModSetting(base+15,1<<10));
   }
   assert(s[kPartnerPan]==kPanCentre&&MusicalSpi::validModSetting(kPartnerPan,200)&&!MusicalSpi::validModSetting(kPartnerPan,201));
   assert(extension(PairPan)==503&&extension(PairPitch)==486&&extension(PairWidth)==519&&!s[519]&&MusicalSpi::validModSetting(519,65535)&&MusicalSpi::validModSetting(517,Bipolar)&&!MusicalSpi::validModSetting(518,1<<10)&&MusicalSpi::validModSetting(kSettings-2,Bipolar)&&!MusicalSpi::validModSetting(kSettings-1,1<<10));
   assert(!s[kPartnerAlone]&&MusicalSpi::validModSetting(kPartnerAlone,1)&&!MusicalSpi::validModSetting(kPartnerAlone,2));
   assert(!PhysicalMatrix::validCell(PhysicalMatrix::kCells));
   // The rack's first twenty targets keep the cells released sounds address;
   // the delay's four follow every other cell, in the rack's own order.
   {namespace M=PhysicalMatrix;constexpr unsigned kLast=SynthFx::kTargets*SynthFx::kSources-1;
    assert(M::kFirstRackTargets==20&&M::rackCellAt(0)==M::kRack&&M::rackCellAt(139)==M::kCoarse-1&&M::rackCellAt(140)==M::kMoreRack&&M::rackCellAt(kLast)==M::kCells-1);
    for(unsigned i=0;i<=kLast;++i)assert(M::rackCell(M::rackCellAt(i))&&M::validCell(M::rackCellAt(i))&&M::rackIndex(M::rackCellAt(i))==i);
    assert(!M::rackCell(M::kRack-1)&&!M::rackCell(M::kCoarse)&&!M::rackCell(M::kMoreRack-1)&&!M::rackCell(M::kCells));
    // A curve belongs to a voice connection, never a rack one; a modifier on a
    // rack connection takes a global source only.
    M::Patch patch;for(unsigned i=0;i<4;++i)WavetableSynth::straightCurve(patch.words+M::kCurveBase+25*i);
    patch.words[M::kAssignments]=uint16_t(1+M::rackCellAt(140));patch.words[M::kAssignments+1]=3;patch.words[M::kAssignments+2]=20000;assert(patch.valid());
    patch.words[M::kAssignments+1]=1;assert(!patch.valid());patch.words[M::kAssignments+1]=3;
    patch.words[0]=uint16_t(1024|M::rackCellAt(140));assert(!patch.valid());}
   for(unsigned mode:{256u,289u,511u})assert(MusicalSpi::validModSetting(kPartner,mode));
   for(unsigned mode:{255u,512u})assert(!MusicalSpi::validModSetting(kPartner,mode));
   for(unsigned row=0;row<kDetailCount;++row){
     const auto start=detailStart(row);
     for(unsigned i=0;i<kSourceCount;++i){
       assert(s[start+i]==kNeutral);
       assert(MusicalSpi::validModSetting(start+i,65535)==(row<4||row==8||PhysicalMatrix::globalSource(i)));
     }
     assert(!s[start+12]&&!s[start+13]&&!MusicalSpi::validModSetting(start+13,1<<8));
   }
   assert(MusicalSpi::validModSetting(kCoarse,48)&&!MusicalSpi::validModSetting(kCoarse,49));
   assert(MusicalSpi::validModSetting(kCoarseRanges+1,Bipolar<<6));
   assert(!MusicalSpi::validModSetting(kCoarseRanges+1,Bipolar<<8));
   assert(!MusicalSpi::validModSetting(kCoarseRanges,Bipolar<<6));
   assert(connectionWord(kNeutral,Bipolar)==0&&connectionWord(65535)==65536&&connectionWord(0)==-65536&&connectionWord(65535,Unipolar)==depthWord(65536,Unipolar));
   const unsigned at=pitchRangeIndex(0);s[kRanges+at/8]=uint16_t(Bipolar<<(2*(at%8)));
   assert(storedRange(s,at)==Bipolar&&!storedRange(s,at+1)&&MusicalSpi::validModSetting(kRanges+at/8,s[kRanges+at/8]));
   const unsigned tilt=pitchRangeIndex(3);assert(!MusicalSpi::validModSetting(kRanges+tilt/8,Bipolar<<(2*(tilt%8))));
   assert(!MusicalSpi::validModSetting(kRanges,3)&&!MusicalSpi::validModSetting(kRanges+kRangeWords-1,1u<<14));}

  // The rack refuses a range its source cannot take.
  {MusicalSpi::FxRack rack;const auto valid=[&]{return SynthFx::validRoutes([&](unsigned t,unsigned s){return rack.routes[t][s];});};
   rack.routes[0][SynthFx::kLfoSource]=depthWord(20000,Unipolar);assert(valid());
   rack.routes[0][4]=depthWord(20000,Bipolar);assert(valid());
   rack.routes[0][0]=depthWord(20000,Unipolar);assert(!valid());}
  std::cout<<"Modulation words, ranges and shared evaluation passed\n";
}

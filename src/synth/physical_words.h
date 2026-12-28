#pragma once
#include "protocol.h"

// Physical Strings (SkyBow) keeps a sound in the tables it grew by: its 33
// parameters, the modulation settings block, and four tables of depth words.
// The on-board editor reads and changes one word at a time, so each word has
// one address here, and each connection one place: the word that holds its
// depth and the bits that hold its range. Sync's modSpring.ts and
// physicalRoutes.ts find the same places.
namespace PhysicalWords {
constexpr unsigned kParameters=MusicalSpi::kPhysicalParameters;
// Addresses: the parameters, the settings, then each table of depth words. A
// depth word travels biased by kBias, as the Wavetable transport carries one.
constexpr unsigned kSettings=kParameters,kRoutes=kSettings+MusicalSpi::kModSettings,kTilt=kRoutes+3*kParameters,
    kModulation=kTilt+2*kParameters,kControllers=kModulation+2*kParameters,kCount=kControllers+2*kParameters;
constexpr uint32_t kBias=65536;

// A sound's words in memory, for a snapshot or a test.
struct Sound {
  uint16_t parameters[kParameters],settings[MusicalSpi::kModSettings];
  int32_t routes[3*kParameters],tilt[2*kParameters]={},modulation[2*kParameters]={},controllers[2*kParameters]={};
  Sound(){
    for(unsigned i=0;i<kParameters;++i){parameters[i]=MusicalSpi::kPhysicalDefaults[i];for(unsigned s=0;s<3;++s)routes[3*i+s]=MusicalSpi::kPhysicalRoutes[i][s];}
    for(unsigned i=0;i<MusicalSpi::kModSettings;++i)settings[i]=MusicalSpi::defaultModSetting(i);
  }
};
// One plucked string with nothing added, the values of Sync's Init Patch: what
// a new sound and Start fresh begin from. s is as it was constructed.
inline void makePlain(Sound& s){
  static const struct { uint8_t id; uint16_t value; } plain[]={{0,56000},{1,9000},{2,30000},{3,24000},{4,24000},{5,9000},{6,5000},{7,16384},{8,0},{12,0},{14,20000},{15,26000},{16,32768},
    {21,MusicalSpi::kPluck},{26,0},{28,0},{29,0},{30,20000},{31,0}};
  for(const auto& word:plain)s.parameters[word.id]=word.value;
  for(int32_t& depth:s.routes)depth=0;
}
inline uint32_t word(const Sound& s,unsigned id){
  if(id<kSettings)return s.parameters[id];
  if(id<kRoutes)return s.settings[id-kSettings];
  if(id<kTilt)return uint32_t(s.routes[id-kRoutes]+int32_t(kBias));
  if(id<kModulation)return uint32_t(s.tilt[id-kTilt]+int32_t(kBias));
  if(id<kControllers)return uint32_t(s.modulation[id-kModulation]+int32_t(kBias));
  return id<kCount?uint32_t(s.controllers[id-kControllers]+int32_t(kBias)):0;
}
// Whether a word may hold a value, whatever the rest of the sound holds.
inline bool valid(unsigned id,uint32_t value){
  if(id<kSettings)return value<=65535;
  if(id<kRoutes)return MusicalSpi::validModSetting(id-kSettings,int32_t(value));
  const int32_t depth=int32_t(value)-int32_t(kBias);
  if(id<kTilt)return MusicalSpi::validPhysicalRoute((id-kRoutes)/3,(id-kRoutes)%3,depth);
  if(id<kModulation)return MusicalSpi::validPhysicalRoute((id-kTilt)/2,(id-kTilt)%2+3,depth);
  if(id<kControllers)return MusicalSpi::validModRoute((id-kModulation)/2,(id-kModulation)%2,depth);
  return id<kCount&&MusicalSpi::validControllerRoute((id-kControllers)/2,(id-kControllers)%2,depth);
}
// Stores a word as it is: for a copy of a sound that is already valid.
inline void put(Sound& s,unsigned id,uint32_t value){
  const int32_t depth=int32_t(value)-int32_t(kBias);
  if(id<kSettings)s.parameters[id]=uint16_t(value);
  else if(id<kRoutes)s.settings[id-kSettings]=uint16_t(value);
  else if(id<kTilt)s.routes[id-kRoutes]=depth;
  else if(id<kModulation)s.tilt[id-kTilt]=depth;
  else if(id<kControllers)s.modulation[id-kModulation]=depth;
  else if(id<kCount)s.controllers[id-kControllers]=depth;
}
inline bool set(Sound& s,unsigned id,uint32_t value){if(!valid(id,value))return false;put(s,id,value);return true;}

// What a connection can move: the parameters, then the controls kept in the
// settings and the rack, numbered as Sync numbers them.
enum Target : uint8_t { Pitch=kParameters, Coarse, PartnerTune, PartnerMix, PartnerTone, Surface, BodyMix, BodyTune, BodyMorph, BodyDecay,
                        Contour, PairAM, PairRing, PairFeed, PairPoint, Regeneration, Sweep, PairPitch, PairPan, PairWidth, TargetCount };
static_assert(PairAM-PhysicalPitch::PairAM+PhysicalPitch::ExtensionCount==TargetCount&&TargetCount<=64&&PairWidth-PairAM==PhysicalPitch::PairWidth&&Contour==PhysicalPitch::kKeyRows-1&&
              PartnerTune+PhysicalPitch::kDetailCount-1==Contour,"Targets follow the settings' rows");
// Sources are Physical Strings' own ids (Modulation::fromPhysical); Key tracking is the last.
constexpr unsigned kSources=Modulation::kPhysicalSources+1,kKey=Modulation::kPhysicalKey,kSpring=PhysicalPitch::kSpringSource,kSecond=PhysicalPitch::kSecondSource;
constexpr bool bodyTarget(unsigned target){return target>=BodyMix&&target<=BodyDecay;}
// Whether a source may move a control. A selector takes none; the body is
// shared by every note, so it takes the rack's sources.
constexpr bool connectable(unsigned target,unsigned source){
  if(target>=TargetCount||source>=kSources)return false;
  if(target<kParameters)return MusicalSpi::routable(target);
  if(bodyTarget(target))return source!=kKey&&PhysicalMatrix::globalSource(source);
  return true;
}
// The connection's cell in the matrix, which names it to a curve or a modifier.
constexpr unsigned cell(unsigned target,unsigned source){
  if(target>=PairAM)return PhysicalMatrix::kExtension+(target-PairAM)*PhysicalPitch::kExtSources+source;
  if(source==kKey)return PhysicalMatrix::kKey+target;
  return (target>=Coarse?PhysicalMatrix::kCoarse+PhysicalMatrix::kColumns*(target-Coarse):target*PhysicalMatrix::kColumns)+source;
}
constexpr unsigned cellTarget(unsigned c){
  return c>=PhysicalMatrix::kExtension?PairAM+(c-PhysicalMatrix::kExtension)/PhysicalPitch::kExtSources:c>=PhysicalMatrix::kKey?c-PhysicalMatrix::kKey:
         c>=PhysicalMatrix::kCoarse?Coarse+(c-PhysicalMatrix::kCoarse)/PhysicalMatrix::kColumns:c/PhysicalMatrix::kColumns;
}
constexpr unsigned cellSource(unsigned c){
  return c>=PhysicalMatrix::kExtension?(c-PhysicalMatrix::kExtension)%PhysicalPitch::kExtSources:c>=PhysicalMatrix::kKey?kKey:
         (c>=PhysicalMatrix::kCoarse?c-PhysicalMatrix::kCoarse:c)%PhysicalMatrix::kColumns;
}
static_assert(cell(Contour,0)==PhysicalMatrix::kContour&&cell(BodyMix,0)==PhysicalMatrix::kBody&&cell(PartnerTune,0)==PhysicalMatrix::kDetail&&
              cell(TargetCount-1,kKey)+1==PhysicalMatrix::kMoreRack&&cellTarget(cell(PairFeed,7))==PairFeed&&cellSource(cell(PairFeed,7))==7&&
              cellTarget(cell(Coarse,kKey))==Coarse&&cellSource(cell(Surface,11))==11&&cellTarget(cell(Surface,11))==Surface,"Cells follow the matrix");

// Where a connection is kept. A depth word holds its own range
// (Modulation::depthWord). A settings word is the depth alone, centred on
// kNeutral, and its range is two bits of another settings word; Mod Spring's
// connections to the parameters have none.
struct Place { uint16_t word; bool setting; bool ranged; uint16_t rangeWord; uint8_t rangeShift; };
constexpr Place place(unsigned target,unsigned source){
  using namespace PhysicalPitch;
  const auto in=[](unsigned word,unsigned ranges,unsigned at){return Place{uint16_t(kSettings+word),true,true,uint16_t(kSettings+ranges+at/8),uint8_t(2*(at%8))};};
  if(target>=PairAM){const unsigned start=extension(target-PairAM);return in(start+1+source,start+1+kExtSources,source);}
  if(source==kKey)return in(kKeyRoutes+target,kKeyRanges,target);
  if(target>=PartnerTune){const unsigned start=detailStart(target-PartnerTune);return in(start+source,start+kSourceCount,source);}
  if(target==Coarse)return in(kCoarseRoutes+source,kCoarseRanges,source);
  if(target==Pitch)return in(pitchRouteWord(source),kRanges,pitchRangeIndex(source));
  if(source>=kSecond)return in(secondRouteWord(target,source-kSecond),kRanges,secondRangeIndex(target,source-kSecond));
  if(source==kSpring)return Place{uint16_t(kSettings+kSpringRoutes+target),true,false,0,0};
  return Place{uint16_t(source<3?kRoutes+3*target+source:source<5?kTilt+2*target+source-3:source<7?kModulation+2*target+source-5:kControllers+2*target+source-7),false,true,0,0};
}
// A settings word's depth as every other connection's: signed Q16. Both ways
// stay inside 32 bits, so the editor's scan of a sound's connections needs no
// long division.
constexpr int32_t settingDepth(uint32_t word){
  const int32_t v=int32_t(word)-int32_t(PhysicalPitch::kNeutral);
  return v<=-32767?-Modulation::kDepthLimit:v>=32767?Modulation::kDepthLimit:(v*Modulation::kDepthLimit+(v<0?-16383:16383))/32767;
}
constexpr uint32_t depthSetting(int32_t depth){
  const int32_t d=depth<-Modulation::kDepthLimit?-Modulation::kDepthLimit:depth>Modulation::kDepthLimit?Modulation::kDepthLimit:depth;
  return uint32_t(int32_t(PhysicalPitch::kNeutral)+(d>=Modulation::kDepthLimit?32767:d<=-Modulation::kDepthLimit?-32767:(d*32767+(d<0?-32768:32768))/Modulation::kDepthLimit));
}
static_assert(settingDepth(depthSetting(65536))==65536&&settingDepth(depthSetting(-65536))==-65536&&depthSetting(0)==PhysicalPitch::kNeutral&&
              settingDepth(PhysicalPitch::kNeutral)==0&&depthSetting(65536)==65535&&depthSetting(-65536)==1,"Depths survive their settings word");
}

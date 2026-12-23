#pragma once
#include "protocol.h"
#include "modulators.h"
#include "engine_memory.h"
#include "mod_spring_shared.h"
namespace PhysicalModulation {
constexpr unsigned kVoices=10;
void reset();
void panic();
void beginBlock(float dt);
void start(unsigned voice,uint32_t seed);
void off(unsigned voice);
void advance(unsigned voice,float dt,bool held);
// Every connection in the sound, as depth words: a row per parameter and one
// for Pitch, a column per Physical source (Modulation::fromPhysical). The
// shared evaluator reads the rows, as it does the rack's.
constexpr unsigned kColumns=PhysicalMatrix::kRenderColumns,kPitchRow=MusicalSpi::kPhysicalParameters,kCoarseRow=kPitchRow+1,kDetailRow=kCoarseRow+1,kBodyRow=kDetailRow+4,kContourRow=kBodyRow+4,kExtensionRow=kDetailRow+PhysicalPitch::kDetailCount,kRows=kExtensionRow+PhysicalPitch::ExtensionCount;
// Columns by what moves them: the generators advance with the note.
constexpr unsigned kTilts=3u<<3,kControllers=3u<<7,kSpringBit=1u<<PhysicalPitch::kSpringSource,kSecondBits=3u<<PhysicalPitch::kSecondSource;
constexpr unsigned kGenerated=3u<<5|kSpringBit|kSecondBits;
// Level: sources that add to one gain, sources that each multiply it, and those
// read from nothing up, which close it.
constexpr unsigned kLevelFactors=7u|kTilts|kSpringBit,kLevelGates=3u|1u<<5|1u<<8|1u<<PhysicalPitch::kSecondSource;
struct Connections {
  int32_t words[kRows][kColumns]={};
  uint16_t used[kRows]={};
  void set(unsigned row,unsigned column,int32_t word){words[row][column]=word;used[row]=uint16_t((used[row]&~(1u<<column))|unsigned(word!=0)<<column);}
};
// Read-only during parallel render jobs; updates publish between blocks.
struct Workspace {
  Modulators::State voices[kVoices];
  Modulators::Config controls;
  Modulators::State secondVoices[kVoices];
  Modulators::Config secondControls;
  Modulators::Clock secondClock;
  // While a preset is staged, staged holds its velocity to expression columns;
  // the rest are resolved from its settings at the commit.
  Connections connections;
  // Only these columns are received as depth words. resolve() rebuilds the rest.
  int32_t staged[MusicalSpi::kPhysicalParameters][PhysicalPitch::kSpringSource]={};
  // Only the incoming words and compiled lookups coexist. The render never
  // searches the assignment list or interprets a stored curve.
  PhysicalMatrix::Patch incoming;
  WavetableSynth::PreparedCurve curves[4];
  struct Link { WavetableSynth::Modifier mod; uint16_t cell; uint8_t next,source; };
  Link links[PhysicalMatrix::kModifiers];
  uint8_t shape[kRows*kColumns]={},head[kRows*kColumns]={};
  uint16_t shaped[kRows]={},dependencies[kRows]={};
  unsigned rackMask=0,inputMask=0,lfoMask=0;
  bool dirty=false;
  // Worked out from the connections: the columns in use on the parameters and
  // anywhere, and the parameters a generator moves.
  static_assert(kColumns<=16);
  uint16_t parameterSources=0,sources=0;
  struct TargetSources {
    uint16_t tuning=0,pickups=0,bow=0,contact=0,drive=0;
  } targets;
  uint64_t activeDestinations=0;
  uint64_t idle=0;  // Controls out of use (MusicalSpi::idleControls): their rows keep their words but none is used.
  float pitch=0,coarse=0,staticPitch=0;
  uint16_t pitchSources=0;
  uint16_t settings[MusicalSpi::kModSettings]={}, stagedSettings[MusicalSpi::kModSettings]={};
  float phase=0;
  Modulators::RandomSteps globalSteps;
  bool staging=false;
  bool pitchRouted()const{return pitchSources!=0;}
  bool pitchGenerated()const{return pitchSources&(kGenerated&~kSpringBit);}
  bool springUsed()const{return sources&kSpringBit;}
  bool secondActive()const{return sources&kSecondBits;}
};
inline Workspace& workspace(){return EngineMemory::view<Workspace, EngineMemory::kModulationOffset>();}
inline const Modulators::State& state(unsigned voice){return workspace().voices[voice];}
inline const Modulators::State& secondState(unsigned voice){return workspace().secondVoices[voice];}
inline const Modulators::Config& config(){return workspace().controls;}
static_assert(MusicalSpi::kPhysicalParameters<=64, "Expand the generated destination mask");
constexpr uint64_t destinationBit(unsigned id){return uint64_t{1}<<id;}
inline uint64_t mask(){return workspace().activeDestinations;}
inline bool any(){return mask()||workspace().pitchGenerated()||workspace().inputMask;}
// Direct and Level read generators every block, outside the slower target ramp.
inline bool modulatesTargets(){
  return mask() & ~(destinationBit(MusicalSpi::SampleDirect)|destinationBit(MusicalSpi::OutputLevel));
}
inline unsigned used(unsigned row){return workspace().connections.used[row];}
// What the columns in mask add to a row, in units of its range.
float shapedSum(unsigned row,unsigned bits,const Modulation::Sources& in);
bool rackScale(float (&scale)[SynthFx::kTargets][SynthFx::kSources],const Modulation::Sources& in);
unsigned rackLfo();
float inputGain(const Modulation::Sources& in);
inline __attribute__((always_inline)) float sum(unsigned row,unsigned mask,const Modulation::Sources& in){
  const auto& c=workspace().connections;
  if(workspace().shaped[row]&mask)return shapedSum(row,c.used[row]&mask,in);
  return Modulation::sum<Modulation::fromPhysical>(c.words[row],c.used[row]&mask,in);
}
void setting(unsigned id,uint16_t value);
// A depth word for one of the first nine sources (velocity to expression).
void connect(unsigned destination,unsigned source,int32_t word);
// The controls out of use. True when that changed which connections play.
bool rest(uint64_t idle);
void begin();
void commit();
}

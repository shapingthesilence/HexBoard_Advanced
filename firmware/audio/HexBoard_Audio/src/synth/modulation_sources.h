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
constexpr unsigned kColumns=Modulation::kPhysicalSources,kPitchRow=MusicalSpi::kPhysicalParameters,kRows=kPitchRow+1;
// Columns by what moves them: the generators advance with the note.
constexpr unsigned kTilts=3u<<3,kControllers=3u<<7,kSpringBit=1u<<PhysicalPitch::kSpringSource,kSecondBits=3u<<PhysicalPitch::kSecondSource;
constexpr unsigned kGenerated=3u<<5|kSpringBit|kSecondBits;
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
  Connections connections,staged;
  // Worked out from the connections: the columns in use on the parameters and
  // anywhere, and the parameters a generator moves (Sample direct is past bit 31).
  unsigned parameterSources=0,sources=0;
  uint32_t activeDestinations=0;bool directActive=false;
  float pitch=0;
  uint16_t settings[MusicalSpi::kModSettings]={}, stagedSettings[MusicalSpi::kModSettings]={};
  float phase=0;
  Modulators::RandomSteps globalSteps;
  bool staging=false;
  bool pitchRouted()const{return connections.used[kPitchRow]!=0;}
  bool pitchGenerated()const{return connections.used[kPitchRow]&(kGenerated&~kSpringBit);}
  bool springUsed()const{return sources&kSpringBit;}
  bool secondActive()const{return sources&kSecondBits;}
};
inline Workspace& workspace(){return EngineMemory::view<Workspace, EngineMemory::kModulationOffset>();}
inline const Modulators::State& state(unsigned voice){return workspace().voices[voice];}
inline const Modulators::State& secondState(unsigned voice){return workspace().secondVoices[voice];}
inline const Modulators::Config& config(){return workspace().controls;}
inline uint32_t maskLow(){return workspace().activeDestinations;}
inline bool directActive(){return workspace().directActive;}
inline bool any(){return maskLow()||directActive()||workspace().pitchGenerated();}
inline uint64_t mask(){return uint64_t(maskLow())|(uint64_t(directActive())<<32);}
inline unsigned used(unsigned row){return workspace().connections.used[row];}
// What the columns in mask add to a row, in units of its range.
inline __attribute__((always_inline)) float sum(unsigned row,unsigned mask,const Modulation::Sources& in){
  const auto& c=workspace().connections;return Modulation::sum<Modulation::fromPhysical>(c.words[row],c.used[row]&mask,in);
}
void setting(unsigned id,uint16_t value);
// A depth word for one of the first nine sources (velocity to expression).
void connect(unsigned destination,unsigned source,int32_t word);
void begin();
void commit();
}

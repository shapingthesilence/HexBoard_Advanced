#pragma once
#include "protocol.h"
#include <cstdint>
namespace SynthReverb { struct State; }
namespace SamplerEngine {
bool updateSettings(const uint8_t* bytes);
bool validate(const char* path);
bool validateAccents(const char* path,uint32_t pianoCrc);
bool prepare(const char* path="/sampler/active.hbs");
bool preparePiano(const char* sampleDirectory=nullptr);
// Production starts return after metadata/setup; service completes verified
// assets incrementally. prepare/preparePiano are stopped/offline full-load APIs.
bool begin(const char* path="/sampler/active.hbs");
bool beginPiano(const char* sampleDirectory=nullptr);
bool beginPianoCache(const char* path);
bool savePianoCache(void(*stopOutput)(void*),void* context,const char* path=nullptr);
void service();
struct Loading {uint32_t loadedBytes=0,totalBytes=0,firstPlayableMs=0,serviceMaxUs=0,canceled=0,delayed=0,earlyNotes=0,firstNoteMs=0,waitMaxMs=0;uint16_t readyAssets=0,totalAssets=0,pending=0;uint8_t phase=0,voiceLimit=0;bool prepared=false,streaming=false;};
Loading loading();
struct OutputGain {float peak=0,minimum=1;uint32_t limitedBlocks=0;};
OutputGain outputGain();
void selectPiano(bool enabled);bool pianoSelected();
void selectInstrument(unsigned source,const char* path=nullptr);unsigned selectedInstrument();const char* selectedPath();
bool discoverPiano(char* directory,unsigned capacity);
bool checkPianoSource(uint32_t deadlineUs);
bool readColors(unsigned first,unsigned count,uint8_t* colors);
// Card metadata and instrument replacement retain the engine arena/filter tables.
// Only a synth change or explicit engine stop releases those resources.
bool replaceInstrument(unsigned source,const char* path=nullptr);
void pause(bool silence=true);void resume(bool silence=true);
void invalidateInstrument(const char* path,bool flash);
struct Lifetime {uint32_t arenas=0,kernelBuilds=0,instruments=0,stops=0,kernelPrepareUs=0;};
Lifetime lifetimeStatus();
void stop();bool ready();void panic();void worker();
void event(const MusicalSpi::Event& event);
// The shared rack on the joined bus (planar left and right, one block) and the
// output gain that follows it; none leaves the sound's own effects alone.
using Rack=void(*)(float* left,float* right,unsigned frames);
// rackRoom: the rack's Reverb is playing through this engine's room network, so the sound's own Room rests.
// inputGain enters the rack, rackGain leaves it.
const int32_t* render(Rack rack=nullptr,float inputGain=1,float rackGain=1,bool rackRoom=false);
// The room's reverb network, for the rack to share. Null before begin().
SynthReverb::State* room();
const char* error();
struct Telemetry {uint32_t notes=0,releases=0,rejected=0,starved=0,steals=0,heldPeak=0,activePeak=0,levelChanges=0,pcmBytes=0,sramBytes=0,loadMs=0,stageMax=0,core0Max=0,core1Max=0,pageReads=0,readBytes=0,readMaxUs=0,crcErrors=0,evictions=0,queueOverflows=0,firstStarvedZone=65535,firstStarvedFrame=0,pollMaxUs=0,verifyMaxUs=0,planMaxUs=0,dmaPages=0,missedPage=~0u,missedEpoch=0,missedRequested=0,missedNeeded=0,missedDeadlineMs=0,heldLimit=16,voiceSlots=20,headPages=0,cachePages=0,payloadPages=0,postMixMaxUs=0,keyDamperUpdates=0,tuningSteps=0,tuningRevision=0;float resonancePeak=0;uint32_t accentClips=0,accentBytes=0,accentStarts[4]={},rackMaxUs=0;};
Telemetry telemetry();
unsigned held();
}

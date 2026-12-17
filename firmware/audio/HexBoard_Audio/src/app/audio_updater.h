#pragma once
#include <stdint.h>
namespace AudioUpdater {
struct MusicStats {
 uint32_t frames=0,events=0,notes=0,controls=0,errors=0;
 uint32_t receiveMaxUs=0,queueMax=0,notesPerBlockMax=0,noteWaitMaxUs=0;
 uint32_t dispatchMaxUs=0,controlWaitMaxUs=0,coalesced=0,underrunNotes=0;
};
void begin();void service();
bool musicActive();
void beforeBlock(uint32_t lastRenderUs);
MusicStats musicStats();
struct AssetStats {uint32_t allocations=0,frees=0,blocks=0,bufferBytes=0,peakBytes=0,maxProcessUs=0;};
AssetStats assetStats();
void noteUnderrun();
}

#pragma once
#include <cstdint>
#include "protocol.h"
// What the bench reads back from the selected engine. Each engine fills what
// it measures and leaves the rest at rest.
namespace SynthEngine {
struct Telemetry {
  uint32_t heldLimit=8,voiceSlots=10,heldPeak=0,activePeak=0,steals=0;
  uint32_t retunes = 0, bends = 0, pressures = 0, rejected = 0, maxEventUs = 0;
  uint32_t modelMemoryBytes = 0, modelDelayAllocations=0, boundedSamples = 0;
  uint32_t modelBassLoans=0;
  uint32_t exciter=0,exciterLoads=0,exciterLoadUs=0; // Resident Physical kernel image
  uint32_t workspaceBytes=0, workspaceUsedBytes=0, overlayCodeBytes=0;
  uint64_t modulationMask=0;uint32_t modulationBlocks=0,bodyBlocks=0,pinHits=0,wanderBlocks=0;
  uint32_t stagePeakUs=0,stagePeakBlock=0,settleAtPeakUs=0,physicsAtPeakUs=0,mixAtPeakUs=0;
  // These overlap: the workers run together, and join waits only on core 0.
  uint32_t lowerUs=0,upperUs=0,joinUs=0,bodyUs=0,rackUs=0,sampleTierBlocks=0;
  float bodyPeak=0;uint32_t qualityTier=0,shedTails=0;uint32_t sampleBlocks=0,sampleFrames=0,sampleCrc=0;bool sampleEnabled=false;
  uint32_t contactCollisions = 0, limitedBlocks = 0;
  uint32_t psramTaps=0,psramBytes=0,psramBlocks=0,psramMaxUs=0; uint64_t psramTotalUs=0;
  float limiterMinimumGain = 1, limiterInputPeak = 0, normalizationGain = 1;
  float bendSemitones = 0;
  uint32_t fxBlocks=0, fxOrder=0;
  float fxInputPeak=0,fxPeaks[SynthFx::kEffects]={};
};
}

#pragma once
#include "synth_output.h"

namespace SoundNotice {
inline const char* unavailable(bool sampler,unsigned error,const char* fallback){
  if(sampler)return "Sampler unavailable";
  switch(error){
    case SynthOutput::kTableUnavailable:return "Table unavailable";
    case SynthOutput::kAttackUnavailable:return "Attack unavailable";
    case SynthOutput::kRecordingUnavailable:return "Recording unavailable";
    default:return fallback;
  }
}
}

#pragma once
#include "protocol.h"
#include <algorithm>

// Audio core 0 updates the rack between render jobs. Each voice supplies its
// own sources (its LFOs and spring, and the shared tilt, joystick and pedal)
// before its signal enters the shared effects, so this one target is per note.
namespace RackInputGain {
constexpr unsigned kParameter=SynthFx::kShared*SynthFx::kParameters+SynthFx::kInputGain;
constexpr unsigned kTarget=SynthFx::target(kParameter);
struct Controls {
  float base=SynthFx::kGainUnityNormalized,unmodulated=1.f;
  int32_t routes[SynthFx::kSources]={};  // Depth words, as the rack stores them.
  unsigned used=0;
  void configure(const MusicalSpi::FxRack& rack){
    base=rack.values[SynthFx::kShared][SynthFx::kInputGain]/65535.f;
    unmodulated=SynthFx::gainOf(base);
    for(unsigned source=0;source<SynthFx::kSources;++source)routes[source]=rack.routes[kTarget][source];
    used=Modulation::usedWords<SynthFx::kSources>(routes);
  }
  bool reads(unsigned source)const{return used>>source&1;}
  // scale: each source's depth scaled by Wavetable's matrix modifiers,
  // evaluated for the voice.
  float gain(const Modulation::Sources& in,const float* scale=nullptr)const{
    return used?SynthFx::gainOf(std::clamp(base+Modulation::sum<SynthFx::sourceOf>(routes,used,in,scale),0.f,1.f)):unmodulated;
  }
};
inline Controls controls;
}

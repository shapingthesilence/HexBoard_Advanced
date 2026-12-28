#pragma once
// Every value a loaded sound sets, as bytes: what a sound file must bring back.
// Included after synth_output.cpp, whose state it reads.
#include <vector>
inline std::vector<uint8_t> soundState(const ThresholdStrike::Config& velocity,const Arpeggio::Config* performance){
  std::vector<uint8_t> out;
  const auto put=[&](uint32_t v){for(unsigned i=0;i<4;++i)out.push_back(uint8_t(v>>(8*i)));};
  const bool wave=instrument==MusicalSpi::Instrument::Wavetable;put(wave?7:2);
  if(wave)for(unsigned i=0;i<WavetableSynth::kWords;++i)put(WavetableSynth::word(wavetable,i));
  else{
    for(auto v:parameters)put(v);for(const auto& row:routes)for(auto v:row)put(uint32_t(v));for(auto v:tiltRoutes)put(uint32_t(v));
    // The release hashes stop at the original 158 settings. Check each
    // appended word explicitly before comparing the original byte stream.
    for(unsigned i=PhysicalPitch::kCoarse;i<MusicalSpi::kModSettings;++i)assert(modSettings[i]==MusicalSpi::defaultModSetting(i));
    for(unsigned i=0;i<PhysicalPitch::kCoarse;++i)put(modSettings[i]);
    for(auto v:modRoutes)put(uint32_t(v));for(auto v:controllerRoutes)put(uint32_t(v));
    const auto& s=sampleInfo;for(uint32_t v:{uint32_t(s.length),s.crc,uint32_t(s.enabled),uint32_t(s.gain),uint32_t(s.direct),uint32_t(s.loop.start),uint32_t(s.loop.end),uint32_t(s.loop.crossfade),uint32_t(s.loop.mode)})put(v);
  }
  // The release hashes stop at the rack's original fourteen value rows and
  // twenty targets. The delay's rows and targets came later: these files give
  // the rows their defaults and leave the targets unrouted.
  {const MusicalSpi::FxRack fresh;for(unsigned i=14;i<MusicalSpi::kFxRows;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)assert(fx.values[i][j]==fresh.values[i][j]);}
  for(unsigned t=20;t<SynthFx::kTargets;++t)for(auto v:fx.routes[t])assert(!v);
  for(auto v:fx.order)put(v);for(unsigned i=0;i<14;++i)for(auto v:fx.values[i])put(v);for(unsigned t=0;t<20;++t)for(auto v:fx.routes[t])put(uint32_t(v));for(auto v:fx.steps)put(v);
  put(monoConfig.flags);put(monoConfig.glideMs);
  const auto& v=velocity;const auto& e=v.engine;
  for(uint32_t x:{uint32_t(e.kind),uint32_t(e.window),uint32_t(e.fixed_velocity),uint32_t(e.curve),uint32_t(e.soft_speed),uint32_t(e.hard_speed),uint32_t(e.soft_distance),uint32_t(e.hard_distance),uint32_t(e.soft_peak),uint32_t(e.hard_peak),uint32_t(e.gesture_drop),uint32_t(e.pulse_us),
      uint32_t(v.low_travel16),uint32_t(v.high_travel16),uint32_t(v.release_travel16),uint32_t(v.hard_speed_um_s),uint32_t(v.soft_speed_um_s),uint32_t(v.curve),uint32_t(v.curve_mode),uint32_t(v.pressure_mode),uint32_t(v.pressure_start_travel16),
      16384u,32768u,49151u,uint32_t(v.pressure_full_end16),uint32_t(v.pressure_damper_end16),uint32_t(v.min_velocity),uint32_t(v.max_velocity)})put(x);
  if(performance){
    for(unsigned i=0;i<Arpeggio::kWords;++i)put(Arpeggio::word(*performance,i));
    const auto& j=DynamicTuning::sound();put(j.movement);put(j.drift);put(j.leader);put(j.purity);put(j.glideMs);for(auto r:j.routes)put(uint32_t(int32_t(r)));
    const auto& n=SynthOutput::heldNames;put(wave?n.tableCrc:0);put(wave?n.attackCrc:0);
    for(unsigned i=0;i<40;++i)out.push_back(wave?uint8_t(n.table[i]):0);for(unsigned i=0;i<40;++i)out.push_back(wave?uint8_t(n.attack[i]):0);
  }
  return out;
}

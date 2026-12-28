#pragma once
#include "protocol.h"

// What a sound costs to play: microseconds of an audio block's 2,902 µs, at the
// worst moment, for eight held voices and two releasing tails. Each thing a
// player can switch on has one price here, set so that the total stays above
// the peaks measured on the board.
//
// Sync shows the same estimate from the same prices (dspBudget.ts); the
// dsp_budget suite prices the same sounds with both. Main checks edits with it.
// A stored sound always loads, and audio plays what main sends.
namespace DspBudget {
constexpr unsigned kLimitUs = 2873;
// An edit has to fit, or at least not make an over-budget sound any dearer.
inline bool accepts(unsigned before, unsigned after) { return after <= kLimitUs || after <= before; }

// Distortion, Reverb, Volume Steps, Chorus, Filter, Ensemble, EQ, Crusher, Delay.
constexpr unsigned kEffectUs[SynthFx::kEffects + 1] = {0, 60, 220, 40, 200, 200, 86, 70, 60, 120};
constexpr unsigned kRackConnectionUs = 3;
// Steady lines are read ahead in the background. A source on the delay's Time
// keeps the repeats gliding, and a gliding block waits for its reads, of up to
// half as much again.
constexpr unsigned kDelayMovingUs = 95;
// An Offset reads the late side's line once more each block, and that read
// glides too while a source moves Time.
constexpr unsigned kDelayOffsetUs = 40, kDelayOffsetMovingUs = 15;
inline bool delayHeardLate(const MusicalSpi::FxRack& rack) {
  return rack.values[SynthFx::kDelayRow2][SynthFx::kDelayOffset] != 0;  // Stored about its middle: 0 is none.
}
inline unsigned cost(const MusicalSpi::FxRack& rack) {
  unsigned us = 0; bool delay = false;
  for (auto id : rack.order) if (!SynthFx::bypassed(rack.values[SynthFx::kEqRow4][SynthFx::kBypass], id)) { us += kEffectUs[id]; delay |= id == SynthFx::kDelay; }
  for (const auto& target : rack.routes) for (auto depth : target) us += depth ? kRackConnectionUs : 0;
  if (!delay) return us;
  const bool late = delayHeardLate(rack);
  if (late) us += kDelayOffsetUs;
  for (auto depth : rack.routes[SynthFx::target(SynthFx::kDelayRow * 4 + SynthFx::kDelayTime)]) if (depth) { us += kDelayMovingUs + (late ? kDelayOffsetMovingUs : 0); break; }
  return us;
}

inline unsigned cost(const WavetableSynth::Patch& p, const MusicalSpi::FxRack& rack) {
  using namespace WavetableSynth;
  const auto choice = [&](unsigned id) { return option(id, p.parameters[id]); };
  const auto moved = [&](unsigned id) { for (const auto& r : p.routes) if (routeActive(r) && r.destination == id) return true; return false; };
  const auto on = [&](unsigned id) { return p.parameters[id] > 0 || moved(id); };
  const unsigned copies = choice(Unison) + 1, warp = choice(WarpMode);

  // Each copy blends two spectral levels unless the table plays fully bright.
  unsigned us = 400 + copies * (p.parameters[Brightness] < 65470 || moved(Brightness) || warp ? 275 : 175);
  if (warp) us += warp == WarpSync || warp == WarpDuty ? 80 + 40 * copies : 15 + 32 * copies;
  if (on(Osc2Level) || on(PhaseMod)) us += (choice(Osc2Shape) == Osc2Table ? 225 : 85) + (on(PhaseMod) ? 95 : 0);
  if (on(Sub)) us += choice(SubShape) == SubSquare ? 80 : choice(SubShape) == SubSaw ? 45 : 30;
  if (on(Noise)) us += 20;
  if (on(Transient)) us += choice(TransientShape) == 3 && attackStereo(p) ? 140 : 75;
  if (on(ResonatorMix) && choice(Resonator)) us += choice(BodyMotion) == BodyCrossfade ? 890 : 530;
  // An open low-pass with no resonance or movement is skipped, as is a filter switched off.
  const bool open = !choice(FilterMode) && p.parameters[Cutoff] >= 65470 && p.parameters[Resonance] < kOpenResonance && !p.parameters[KeyTrack] &&
                    p.parameters[FilterStereo] == 32768 && !moved(Cutoff) && !moved(Resonance) && !moved(KeyTrack) && !moved(FilterStereo);
  if (!open && !choice(FilterBypass)) us += (choice(FilterMode) >= 3 ? 210 : 85) + (p.parameters[FilterStereo] != 32768 || moved(FilterStereo) ? 25 : 0);
  if (choice(DriveMode)) us += choice(DriveMode) >= DriveFold ? 290 : 240;

  // Routes and their modifiers, and a little more for one read through a drawn curve.
  const auto route = [&](bool curved) { us += curved ? 10 : 6; };
  for (unsigned i = 0; i < kRoutes; ++i) if (routeActive(p.routes[i])) route(routeCurve(p, i));
  for (const auto& m : p.modifiers) {
    if (m.source == SourceCount || !m.depth) continue;
    const unsigned c = connection(m);
    if (c < kRoutes ? routeActive(p.routes[c]) : rack.routes[(c - kRackConnection) / SynthFx::kSources][(c - kRackConnection) % SynthFx::kSources] != 0) route(m.curve);
  }
  return us + cost(rack);
}

// What the estimate reads of a Physical Strings sound.
struct Strings {
  const uint16_t *parameters, *settings;
  const int32_t *routes, *tilt, *modulation, *controllers;
  const MusicalSpi::FxRack* rack;
  bool mono, sample; const PhysicalMatrix::Patch* matrix=nullptr;  // sample: a recording is the exciter, and it is on.
  uint64_t idle() const {
    using namespace MusicalSpi;
    return idleControls(parameters[ExcitationMode] > 32767, sample, contactMode(parameters[ContactMode]),settings[PhysicalPitch::kPartner]!=0);
  }
  // The connections that play: a control out of use has none.
  unsigned connections(unsigned id) const {
    if (idle() >> id & 1) return 0;
    unsigned n = 0;
    for (unsigned s = 0; s < 3; ++s) n += routes[3 * id + s] != 0;
    for (unsigned s = 0; s < 2; ++s)
      n += (tilt[2 * id + s] != 0) + (modulation[2 * id + s] != 0) + (controllers[2 * id + s] != 0) +
           (settings[PhysicalPitch::secondRouteWord(id, s)] != PhysicalPitch::kNeutral);
    return n + (settings[PhysicalPitch::kKeyRoutes+id]!=PhysicalPitch::kNeutral) + (settings[PhysicalPitch::kSpringRoutes + id] != PhysicalPitch::kNeutral);
  }
};
inline unsigned cost(const Strings& s) {
  using namespace MusicalSpi;
  const auto us = [&](unsigned poly, unsigned mono) { return s.mono ? mono : poly; };
  const auto on = [&](unsigned id) { return s.parameters[id] > 0 || s.connections(id); };
  const bool bow = s.parameters[ExcitationMode] > 32767;

  // A polyphonic string is priced from its own measured peaks, December 28:
  // what each part adds to a string alone, and to one with its Partner. The
  // total is the peak plus 170 us, so the limit falls where the output begins
  // to run dry. Mono sounds and recorded exciters keep the earlier prices.
  const bool string = !s.mono && (bow || !s.sample), pair = s.settings[PhysicalPitch::kPartner] != 0;
  const auto now = [&](unsigned alone, unsigned paired, unsigned poly, unsigned mono) { return string ? pair ? paired : alone : us(poly, mono); };
  const auto mode = s.parameters[ExcitationMode];
  unsigned total = string ? 1625 : us(1250, 650);
  if (s.rack->values[4][0]) total += now(85, 140, 145, 145);
  if (bow) {
    if (mode == kReed) total += now(305, 505, 600, 150);
    else if (mode == kJet) total += now(390, 465, 600, 150);
    else if (mode == kEbow) total += now(330, 530, 600, 150);
    else if (mode == kBrush) total += now(40, 230, 350, 100);
    else total += now(25, 340, 350, 100);
  }
  else if (s.sample) total += us(770, 200);
  else if (mode==kDoubleStrike) total += us(200, 55);
  else if (mode==kScrape) total += us(60, 20);
  if (on(Drive)) total += stringDriveModel(s.parameters[DriveCharacter])>=6 ? now(180, 200, 350, 90) : now(150, 150, 150, 40);
  if (on(Preparation)) total += now(70, 200, 110, 30);
  if (pair) total += now(0, 250, 310, 80);
  bool pairRetune=false;
  for(unsigned row=0;row<PhysicalPitch::kDetailCount;++row){
    if(row<3&&!s.settings[PhysicalPitch::kPartner])continue;
    unsigned count=s.settings[PhysicalPitch::kKeyRoutes+kPhysicalParameters+2+row]!=PhysicalPitch::kNeutral;
    for(unsigned i=0;i<PhysicalPitch::kSourceCount;++i)
      count+=s.settings[PhysicalPitch::detailStart(row)+i]!=PhysicalPitch::kNeutral;
    if(row==8){
      if(count){total+=now(60,60,120,40)+count*us(3,1);}
      continue;
    }
    if(row>=4){
      if(count){
        total+=3*count;
        if(row!=4)total+=now(10,10,30,30);
        else if(!s.rack->values[4][0])total+=now(85,140,145,145);
      }
      continue;
    }
    if(row==0&&count)pairRetune=true;
    if(count)total+=(row==0?now(40,40,90,25):now(5,5,16,5))+count*us(3,1);
    if(row==3&&(count||s.settings[PhysicalPitch::kSurface]))total+=now(30,30,145,40);
  }
  if (s.settings[PhysicalPitch::kPickup]) total += now(240, 150, 135, 40);
  if (on(Irregularity)) total += now(20, 20, 60, 20);
  switch (contactMode(s.parameters[ContactMode])) {  // Bounce and Marbles cost most on a string that is always driven.
    case 1: total += bow ? now(585, 540, 70, 25) : now(225, 380, 70, 25); break;
    case 2: total += now(205, 290, 70, 25); break;
    case 3: total += now(185, 220, 70, 25); break;
    case 4: total += bow ? now(550, 390, 70, 25) : now(340, 415, 70, 25); break;
  }

  // Each control something moves, and each connection to it; Pitch retunes the string.
  for (unsigned id = 0; id < kPhysicalParameters; ++id) if (const unsigned n = s.connections(id)) total += now(5, 5, 16, 5) + now(2, 2, 3, 1) * n;
  unsigned pitch = s.settings[PhysicalPitch::kKeyRoutes+kPhysicalParameters]!=PhysicalPitch::kNeutral;
  for (unsigned i = 0; i < PhysicalPitch::kSourceCount; ++i) pitch += s.settings[PhysicalPitch::pitchRouteWord(i)] != PhysicalPitch::kNeutral;
  unsigned coarse=s.settings[PhysicalPitch::kKeyRoutes+kPhysicalParameters+1]!=PhysicalPitch::kNeutral;
  for(unsigned i=0;i<PhysicalPitch::kSourceCount;++i)coarse+=s.settings[PhysicalPitch::kCoarseRoutes+i]!=PhysicalPitch::kNeutral;
  if(pitch||coarse)total+=now(40,40,200,65)+now(2,2,3,1)*(pitch+coarse);
  if(pitch&&coarse)total+=us(16,5);  // Two rows share one retune.
  for(unsigned row=0;row<PhysicalPitch::ExtensionCount;++row){
    if(!PhysicalPitch::extensionActive(s.settings,row))continue;
    const unsigned start=PhysicalPitch::extension(row);
    unsigned n=0;
    for(unsigned i=1;i<=PhysicalPitch::kExtSources;++i)n+=s.settings[start+i]!=PhysicalPitch::kNeutral;
    if(n)total+=(row==PhysicalPitch::PairPitch&&!pairRetune?now(40,40,90,25):now(5,5,16,5))+n*us(3,1);
    if(s.settings[start]||n){
      if(row==PhysicalPitch::PairAM)total+=now(0,105,65,20);
      if(row==PhysicalPitch::PairFeed)total+=now(0,mode==kBrush?75:185,180,55);
      if(row==PhysicalPitch::PairWidth)total+=now(0,80,80,25);
      if(row==PhysicalPitch::Regeneration)total+=now(65,65,135,40);
    }
  }
  if(s.matrix){
    const auto plays=[&](unsigned cell){
      if(cell>=PhysicalMatrix::kMoreRack)return true;  // A rack connection added since, as the earlier ones below.
      if(cell>=PhysicalMatrix::kExtension)return PhysicalPitch::extensionActive(s.settings,(cell-PhysicalMatrix::kExtension)/PhysicalPitch::kExtSources);
      if(cell>=PhysicalMatrix::kKey){
        const unsigned row=cell-PhysicalMatrix::kKey;
        return row<kPhysicalParameters?!(s.idle()>>row&1):row<35||row>=38||s.settings[PhysicalPitch::kPartner]!=0;
      }
      if(cell>=PhysicalMatrix::kDetail)return cell>=PhysicalMatrix::kDetail+3*PhysicalMatrix::kColumns||s.settings[PhysicalPitch::kPartner]!=0;
      const unsigned id=cell/PhysicalMatrix::kColumns;return id>=kPhysicalParameters||!(s.idle()>>id&1);};
    for(unsigned i=0;i<PhysicalMatrix::kAssignments;++i)if(s.matrix->words[i]&&plays(s.matrix->words[i]&1023))total+=us(5,2);
    for(unsigned i=0;i<PhysicalMatrix::kModifiers;++i){
      const auto* m=s.matrix->modifier(i);
      if(m[0]&&m[2]&&plays(m[0]-1u))total+=us(m[1]>>4?10:6,3);
    }
  }
  return total + cost(*s.rack);
}
}

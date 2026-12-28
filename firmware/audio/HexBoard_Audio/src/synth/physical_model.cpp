#include "speed.h"
#if defined(__GNUC__) && !defined(__clang__)
// The sample loop already comes in a short and a full copy. Unswitching would
// copy each again for every flag inside, half as large again in SRAM.
#pragma GCC optimize ("no-unswitch-loops")
#endif
#include "hot_path.h"
#include "engine_memory.h"
#include "physical_model.h"
#include "contact.h"
#include "impact.h"
#include "pickup_drive.h"
#include "rack_input_gain.h"
#include "render_quality.h"
#include "bow.h"
#include "natural_bow.h"
#include "sustained_contact.h"
#include "modulation_sources.h"
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/synth/voice_steal.h"
#else
#include "voice_steal.h"
#endif
#include "pressure_step_shared.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include <type_traits>
#include "audio_format.h"
#include "synth_memory.h"

namespace {
constexpr int kBlock = SynthAudio::kBlockFrames, kRate = SynthAudio::kSampleRate;
constexpr float kReferenceHz = 440.f;  // Pitches are log2 of the frequency over this.
// The level envelope. It rises over 3 ms and, once the key lifts, falls to
// nothing over the release time; both follow 1-e^(-3t), stretched to arrive:
// the shape of AMY's default envelope, which once shaped these strings.
constexpr float kEnvelopeRate = 3.f, kEnvelopeReach = 1.0523957f;  // 1/(1-e^-3)
constexpr uint32_t kAttackFrames = 132;
// Each block moves a quarter of the way to a new pitch: about 10 ms.
constexpr float kPitchSmoothing = .75f;
constexpr float kSilence = .001f, kQuietest = .0011f;
// Smoothed pressure moves every block; recompute coefficients at once only
// for a step as large as the scanner used to send, else at the usual cadence.
constexpr float kPressureImmediate = 1.f / 256;
constexpr unsigned mask = PhysicalModel::kDelaySamples - 1;
constexpr float pi = 3.14159265358979323846f;
struct State {
  // Mod Spring for this note (Pressure), the value it last gave, the value
  // the parameters last took, and Pitch's offset in octaves.
  ModSpring::State spring;
  float springValue=0,cachedSpring=0,pitchOffset=0;
  MonoSynth::Glide glide;bool seedGlide=false;
  // What the parameters read. The note's own touch and the tilt are fresh each
  // block; the envelopes, LFOs, spring, joystick and pedal are held between
  // control updates so the targets they move can ramp.
  Modulation::Sources control;
  float cachedEnv=-1,cachedLfo=-2,modGain=1,cachedEnv2=-1,cachedLfo2=-2;
  float cachedJoystick=-2,cachedExpression=-2;
  unsigned rampBlocks=1,releaseBlocks=0;float tailFade=1;bool shedding=false;
  float cachedPickup[2]={-1,-1},cachedPickupPhase=-1,cachedDecayControl=-1;
  bool cachedDecayPhase=false;
  float driveAmount=0;
  PickupDrive::State pickupDrive;
  StringTools::Motion motion;
  StringTools::Kind tool=StringTools::Friction;
  float cachedMass=-1,cachedGravity=-1,cachedContactHardness=-1,cachedContactDamping=-1,cachedContactFrequency=-1;
  unsigned cachedContactMode=99;
  uint32_t noise = 1, bounds = 0,pinHits=0,wanderBlocks=0,sampleBlocks=0;
  unsigned write = 0;
  StringImpact::Material material, marbleMaterial;
  StringImpact::State impact;
  StringImpact::Pulse samplePulse;SampleExciter::Reader sampleReader;float directMix=1;
  StringBow::State bow;
  float bowForce=0, targetBowForce=0, bowSpeed=.08f, targetBowSpeed=.08f;
  bool bowed=false,naturalBow=false;
  uint16_t pressureTarget=0;  // Latest received pressure (in existing padding).
  float timingRandomness=.25f, timingDrift=0, chainVelocity=1;
  float pressure = 0, release = 0, cachedHardness=-1, cachedResonance=-1, cachedMarbleHardness=-1, cachedMarbleResonance=-1;
  float drive=0,targetDrive=0,preparation=0,driveLevel=1,targetDriveLevel=1;
  float wander=0,wanderTarget=0;unsigned wanderCountdown=0;uint32_t wanderRandom=0x183a9f21;
  unsigned driveCharacter=0,targetDriveCharacter=0;
  float delay = 100, pole = 0, gain = 0.99f, dispersion = 0, dispersionB = 0;
  uint32_t cachedRevision = 0;
  float heldDecay = 0, heldStretch = 0;  // Ring as the key lifted.
  float cachedVelocity = -1, cachedPressure = -1, cachedRelease = -1;
  bool cachedReleased = false;
  bool pressureFresh = false;  // The first value after note-on applies at once.
  bool unstarted = false;  // Nothing of this note has been rendered yet.
  bool startOver = false;  // Set only while pressure() starts the note over.
  // The note before String's Offset and Fine, for a partner that keeps its own pitch.
  float noteLog = 0;
  float cachedRenderLog = 100, cachedFrequency = 0, cachedDecay = 0, cachedLoss = 0, cachedStiffness = -1;
  float targetDelay = 100, targetPole = 0, targetGain = 0.99f, targetDispersion = 0, targetB = 0, cachedContour = -1;
  float pickup[4] = {25, 75, 25, 75}, targetPickup[4] = {25, 75, 25, 75};
  float pickupGain[2] = {1, 1}, targetPickupGain[2] = {1, 1};
  float width = 0, targetWidth = 0, panStart = .5f, panEnd = .5f;
  StringContact::State contact;
  StringContact::Coefficients contactCoefficients;
  float clearance = .18f;
  float marbleCenter=.5f, marbleSpread=.15f;
  unsigned pairValid=0;
  // Felt's two lowpass stages, and the coefficient the tuning allowed for.
  float felt=0, feltLow=0, targetFeltPole=0, surface=0, balance=.5f, pan=0;
  float pairLoss=0, coupling=0, partnerDelay=0, pairWidth=0, pairPeriod=0;
  float pairAM=0, pairFeed=0, returnGain=1, power=0, freeze=0;
  unsigned ageBlocks=0;
  float sweep[2]={},sweepRate=1;
  float sensorLow[3]={},sensorFast[3]={};
  float bridge = 0;
  float allpass[2] = {};
  // The last sample each side put out and its step from the one before: a
  // replaced note coasts on from there while the new one blends in.
  float lastMixed[2] = {}, lastStep[2] = {}, replacementFrom[2] = {}, replacementStep[2] = {};
  uint8_t retiring=0;
  bool replacing = false;
  VoiceSteal::Fade stealFade;  // Fading out for the note waiting in this slot.
  float outputPeak = 0, rackInputGain = 1.f;
  bool released = false;
};
// What the player asked of one string, and where its level and pitch have got
// to. Core 0 writes between render jobs; while rendering, each core touches
// only its own strings.
struct HostVoice {
  float velocity=0,pitch=0;            // pitch: before bend, glide and the Pitch knob
  float logfreq=0,lastLogfreq=0;       // after the 10 ms smoothing every pitch change takes
  float amp=0,lastAmp=0,pan=.5f;       // level at this block's end and at its start
  float envelope=0,releaseFrom=0,releaseTerm=1,releaseStep=1;
  uint32_t since=0,releaseFrames=0;    // when the note started or was let go
  bool held=false,audible=false;
};
struct Workspace {
  State objects[PhysicalModel::kObjects];
  HostVoice voices[PhysicalModel::kObjects];
  float level=0,bend=0;uint32_t clock=0;
  // Each core renders one string, mixes it into its own bus and moves to the
  // next. The cores never share scratch: left and pickup are the two pickups.
  float left[2][kBlock],pickup[2][kBlock],bus[2][2*kBlock];
  unsigned coreSplit = 5;
  float normalization = 1, previousNormalization = 1;
  // The knobs; what moves them is PhysicalModulation's table of connections.
  float parameters[MusicalSpi::kPhysicalParameters];
  float staged[MusicalSpi::kPhysicalParameters];
  float joystick=0,expression=1,tilt[2]={};
  bool staging = false;
  uint32_t revision = 1,controlFrame=0;
  bool mono=false;
  // Resident kernel image (EngineMemory::PhysicalExciter) and the blocks left
  // in the output fade before another image replaces it.
  uint8_t exciter=0,exciterFade=0;
  bool busyEffects=false,denseBow=false,denseSamples=false,denseControls=false;RenderQuality::State quality;uint32_t previousRenderUs=0,shedCount=0;
};
auto& workspace = EngineMemory::view<Workspace, 0>();
auto& busyEffects = workspace.busyEffects;
auto& denseBow = workspace.denseBow;
auto& objects = workspace.objects;
auto& voices = workspace.voices;
auto& coreSplit = workspace.coreSplit;
auto& normalization = workspace.normalization;
auto& previousNormalization = workspace.previousNormalization;
auto& parameters = workspace.parameters;
auto& staged = workspace.staged;
auto& tilt = workspace.tilt;
auto& staging = workspace.staging;
auto& revision = workspace.revision;
auto& controlFrame = workspace.controlFrame;
float* delayPool=nullptr;
void* delayRings[PhysicalModel::kObjects]={};
void* smallRings[PhysicalModel::kObjects]={};
void* bassRing=nullptr;int bassOwner=-1;uint32_t bassLoans=0,exciterLoads=0;
unsigned ringMask(unsigned osc){return unsigned(int(osc)==bassOwner?PhysicalModel::kBassDelaySamples:PhysicalModel::kDelaySamples)-1;}

// The sources that are fresh every block, whatever the control rate.
inline __attribute__((always_inline)) void readTouch(Modulation::Sources& in,unsigned osc){
  in.value[Modulation::KeyTracking]=WavetableSynth::keyTracking(voices[osc].pitch);
  in.value[Modulation::Velocity]=voices[osc].velocity;in.value[Modulation::Pressure]=objects[osc].pressure;in.value[Modulation::ReleaseVelocity]=objects[osc].release;
  in.value[Modulation::TiltX]=tilt[0];in.value[Modulation::TiltY]=tilt[1];
}
inline __attribute__((always_inline)) void readGenerators(Modulation::Sources& in,unsigned osc){
  const auto& w=PhysicalModulation::workspace();const auto& first=w.voices[osc];const auto& second=w.secondVoices[osc];
  in.value[Modulation::Envelope1]=first.env;in.value[Modulation::Lfo1]=first.lfo;in.value[Modulation::Envelope2]=second.env;in.value[Modulation::Lfo2]=second.lfo;
  in.value[Modulation::Spring]=objects[osc].springValue;
  in.level[0]=first.level;in.level[1]=second.level;in.unipolar[0]=w.controls.unipolar;in.unipolar[1]=w.secondControls.unipolar;
}
inline __attribute__((always_inline)) void readControllers(Modulation::Sources& in){
  in.value[Modulation::Joystick]=workspace.joystick;in.value[Modulation::Pedal]=workspace.expression;
}
// Every source as it is now, for what follows each block: the gain, the
// direct sample, Pitch and the rack's input gain.
HB_PHYSICAL_HOT __attribute__((noinline)) void readAll(Modulation::Sources& in,unsigned osc){readTouch(in,osc);readGenerators(in,osc);readControllers(in);}

HB_PHYSICAL_HOT float control(unsigned id, unsigned osc) {
  // Constant destinations read no source. Connections are latched before
  // rendering; all values arrive through bounded, finite events.
  if(!PhysicalModulation::used(id))return std::clamp(parameters[id],0.f,1.f);
  return std::clamp(parameters[id]+PhysicalModulation::sum(id,~0u,objects[osc].control),0.f,1.f);
}
// The direct sample follows its sources every block.
HB_PHYSICAL_HOT __attribute__((noinline)) float directControl(unsigned osc){
  constexpr unsigned id=MusicalSpi::SampleDirect;
  if(!PhysicalModulation::used(id))return std::clamp(parameters[id],0.f,1.f);
  Modulation::Sources in;readAll(in,osc);
  return std::clamp(parameters[id]+PhysicalModulation::sum(id,~0u,in),0.f,1.f);
}
// Level scales the voice about unity. Velocity, pressure, an envelope or a pedal
// read from nothing up closes it instead of opening it: +100% follows the
// source's whole shape.
HB_PHYSICAL_HOT float levelTerm(unsigned mask,const Modulation::Sources& in){
  constexpr unsigned gates=PhysicalModulation::kLevelGates,id=MusicalSpi::OutputLevel;
  const auto& c=PhysicalModulation::workspace().connections;float total=PhysicalModulation::sum(id,mask,in);
  if(PhysicalModulation::workspace().shaped[id]&mask)return total;
  for(unsigned bits=c.used[id]&mask&gates;bits;bits&=bits-1){
    const int32_t word=c.words[id][__builtin_ctz(bits)];
    if(Modulation::wordRange(word)!=Modulation::Bipolar)total-=float(Modulation::wordDepth(word))*(1.f/Modulation::kDepthLimit);
  }
  return total;
}
HB_PHYSICAL_HOT __attribute__((noinline)) float levelGain(unsigned osc){
  if(!PhysicalModulation::used(MusicalSpi::OutputLevel))return 1.f;
  Modulation::Sources in;readAll(in,osc);
  using namespace PhysicalModulation;
  float gain=std::clamp(1+levelTerm(kGenerated&~kLevelFactors,in),0.f,2.f);
  gain=std::clamp(gain+levelTerm(kControllers|(1u<<Modulation::kPhysicalKey),in),0.f,2.f);
  // A soft note keeps the envelope's shape, so these multiply instead of adding.
  for(unsigned bits=used(MusicalSpi::OutputLevel)&kLevelFactors;bits;bits&=bits-1)
    gain*=std::clamp(1+levelTerm(bits&-bits,in),0.f,2.f);
  return std::min(gain,2.f);
}
// Resolve both rows from one source snapshot and retune once per gesture.
HB_PHYSICAL_HOT __attribute__((noinline)) float pitchTarget(unsigned osc){
 using namespace PhysicalModulation;
 const auto& w=PhysicalModulation::workspace();
 if(!w.pitchRouted())return w.staticPitch;
 Modulation::Sources in;readAll(in,osc);
 const float fine=w.pitch+sum(kPitchRow,~0u,in);
 const float coarse=w.coarse+sum(kCoarseRow,~0u,in)*(PhysicalPitch::kSemitones/12.f);
 return std::clamp(coarse,-2.f,2.f)+std::clamp(fine,-2.f,2.f)*(PhysicalPitch::kCents/1200);
}
constexpr unsigned pairSamples=PhysicalModel::kDelaySamples;
float* partner[PhysicalModel::kObjects]={};
void deinit() {
  for(auto& line:partner){SynthMemory::release(line);line=nullptr;}
  if(delayPool)SynthMemory::release(delayPool);
  else {for(auto* ring:smallRings)SynthMemory::release(ring);SynthMemory::release(bassRing);}
  delayPool=nullptr;bassRing=nullptr;bassOwner=-1;
  std::fill_n(delayRings,PhysicalModel::kObjects,nullptr);std::fill_n(smallRings,PhysicalModel::kObjects,nullptr);
}
// Which connections play follows the exciter, its recording and Contact.
void settleControls(){
  const auto& sample=SampleExciter::buffer();
  if(PhysicalModulation::rest(MusicalSpi::idleControls(parameters[MusicalSpi::ExcitationMode]>.5f,sample.enabled&&sample.length,
     unsigned(parameters[MusicalSpi::ContactMode]*4+.5f),PhysicalModulation::workspace().settings[PhysicalPitch::kPartner]!=0)))++revision;
}
bool init() {
  PhysicalModulation::reset();
  tilt[0]=tilt[1]=0;
  staging=false;++revision;normalization=previousNormalization=1;bassOwner=-1;bassLoans=0;
  delayPool=static_cast<float*>(SynthMemory::allocateZeroed(PhysicalModel::kObjects*PhysicalModel::kDelaySamples+PhysicalModel::kBassDelaySamples,sizeof(float)));
  bool ok=true;
  for(unsigned i=0;i<PhysicalModel::kObjects;++i){
    smallRings[i]=delayRings[i]=delayPool?delayPool+i*PhysicalModel::kDelaySamples:SynthMemory::allocateZeroed(PhysicalModel::kDelaySamples,sizeof(float));
    ok &= smallRings[i]!=nullptr;
  }
  bassRing=delayPool?delayPool+PhysicalModel::kObjects*PhysicalModel::kDelaySamples:SynthMemory::allocateZeroed(PhysicalModel::kBassDelaySamples,sizeof(float));
  for(auto& line:partner){
    line=static_cast<float*>(SynthMemory::allocateZeroed(pairSamples,sizeof(float)));
    ok &= line!=nullptr;
  }
  if(!ok||!bassRing){deinit();return false;}
  for (unsigned i = 0; i < PhysicalModel::kObjects; ++i) {
    objects[i] = {}; objects[i].noise = 0x9e3779b9u * (i + 1);
  }
  for (unsigned p = 0; p < MusicalSpi::kPhysicalParameters; ++p) {
    parameters[p] = float(MusicalSpi::kPhysicalDefaults[p]) / 65535;
    for (unsigned source = 0; source < MusicalSpi::kPhysicalSources; ++source)
      PhysicalModulation::connect(p, source, MusicalSpi::kPhysicalRoutes[p][source]);
  }
  settleControls();
  return true;
}

// String Surface as it stands, from fully felted (-1) to a full buzz (1).
HB_PHYSICAL_HOT float surfaceTarget(unsigned osc){
  constexpr unsigned row=PhysicalModulation::kDetailRow+3;
  const int material=PhysicalModulation::workspace().settings[PhysicalPitch::kSurface];
  return std::clamp(.01f*(material>100?100-material:material)+
      (PhysicalModulation::used(row)?PhysicalModulation::sum(row,~0u,objects[osc].control):0.f),-1.f,1.f);
}
// What the connections add to one per-note control. The kernels ask about a
// dozen times a block, so they share one copy.
HB_PHYSICAL_HOT __attribute__((noinline)) float detailMovement(unsigned osc,unsigned row){
  return PhysicalModulation::used(row)?PhysicalModulation::sum(row,~0u,objects[osc].control):0.f;
}
// Balance: String is full up to the middle and Partner full from it on. Past
// the middle Partner also rises to +10 dB, since it rings quieter than the
// string that drives it. The square follows 10^(x/2) within half a decibel.
inline float partnerGain(float balance){
  if(balance<=.5f)return 2*balance;
  const float x=2*balance-1;return 1+x*(1.2f+.962f*x);
}
// Partner Width adds the difference of two points a fifth of the way in from
// either end to one side and takes it from the other. The mirrored pair keeps
// the partner centered; one point alone leans by several decibels. The gain
// keeps the partner about as loud at any width.
constexpr float kSidePoint=.2f,kSideGain=.7f;
inline float widthLevel(float width){return 1/sqrtf(1+width*width);}
struct Tap { unsigned delay; float c[4]; };
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O3")
#endif
// Split 1/6 into the float just below it and a positive residual.
// Both products preserve the sign of zero at integer delays. Fusing
// the high product with the correction preserves division rounding for
// these normal-range cubic weights, including during pitch ramps.
inline float sixth(float x) {
  constexpr float high=0x1.555554p-3f, low=float(1.0/6.0-double(high));
  return __builtin_fmaf(x,high,x*low);
}
inline __attribute__((always_inline)) Tap weights(float f,unsigned whole=0) {
  const float a = 1 - f, b = 2 - f;
  return {whole, {sixth(-f * a * b), (1 + f) * a * b / 2,
                 (1 + f) * f * b / 2, sixth(-(1 + f) * f * a)}};
}
inline Tap tap(float delay) {
  const unsigned whole = unsigned(delay);
  return weights(delay - whole, whole);
}
HB_PHYSICAL_PART("targets") float tuneDelay(float wanted, float omega, float sine, float cosine,unsigned mask) {
  const float sine2=2*sine*cosine,cosine2=2*cosine*cosine-1;
  // Compensate cubic interpolation's phase at the requested fundamental.
  // This only runs when pitch or damping changes, never in the sample loop.
  float delay = wanted;
  for (unsigned iteration = 0; iteration < 2; ++iteration) {
    const Tap t = tap(delay);
    // Four phases {-omega, 0, omega, 2omega} share one sin/cos pair.
    // Exact identities remove sixteen transcendental calls per retune target.
    const float real=t.c[1]+(t.c[0]+t.c[2])*cosine+t.c[3]*cosine2;
    const float imaginary=(t.c[0]-t.c[2])*sine-t.c[3]*sine2;
    delay -= float(t.delay) - atan2f(imaginary, real) / omega - wanted;
  }
  return std::clamp(delay, 2.0f, float(mask-2));
}
HB_PHYSICAL_PART("targets") void targets(unsigned osc, float frequency) {
  auto& s = objects[osc];
  const float velocity = voices[osc].velocity;const float* in = s.control.value;
  // Patch publication, tilt edits, note transitions and velocity changes
  // invalidate all groups. Otherwise follow only the routed sources that
  // moved at this voice's control rate. Pitch also drives contact and gain.
  const bool all=revision!=s.cachedRevision || velocity!=s.cachedVelocity || s.released!=s.cachedReleased;
  const bool retune=frequency!=s.cachedFrequency;
  unsigned changed=0;
  const auto track=[&](unsigned id, float cached){
    if(cached!=in[Modulation::fromPhysical(id)])changed|=1u<<id;
  };
  track(1,s.cachedPressure);
  track(2,s.cachedRelease);
  track(7,s.cachedJoystick);
  track(8,s.cachedExpression);
  if(PhysicalModulation::modulatesTargets()){
    track(5,s.cachedEnv);
    track(6,s.cachedLfo);
    track(PhysicalPitch::kSpringSource,s.cachedSpring);
    track(PhysicalPitch::kSecondSource,s.cachedEnv2);
    track(PhysicalPitch::kSecondSource+1,s.cachedLfo2);
  }
  if(!all && !retune && !changed)return;
  const auto& t=PhysicalModulation::workspace().targets;
  s.cachedEnv=in[Modulation::Envelope1];s.cachedLfo=in[Modulation::Lfo1];s.cachedEnv2=in[Modulation::Envelope2];s.cachedLfo2=in[Modulation::Lfo2];s.cachedSpring=in[Modulation::Spring];s.cachedJoystick=in[Modulation::Joystick];s.cachedExpression=in[Modulation::Pedal];
  s.cachedRevision = revision; s.cachedVelocity = velocity; s.cachedPressure = s.pressure; s.cachedRelease = s.release; s.cachedReleased = s.released;
  if(all || retune || (changed&t.tuning)){
    const float loss = control(MusicalSpi::Loss, osc);
    const float decayControl=control(s.released?MusicalSpi::ReleaseTime:MusicalSpi::Decay,osc);
    const bool decayChanged=loss!=s.cachedLoss||decayControl!=s.cachedDecayControl||s.released!=s.cachedDecayPhase;
    // The last fifth lengthens both time scales and reduces the fundamental
    // loss. Keep the release loop alive longer than its output envelope.
    float stretch=MusicalSpi::ringStretch(decayControl);
    float decay=s.cachedDecay;
    if(decayChanged){
      const float time=s.released?MusicalSpi::releaseSeconds(decayControl):.15f*expf(4.38202663f*decayControl);
      decay=std::max(.03f,time*expf(-2.5f*loss*(1-stretch)+stretch*(s.released?2.08f:1.61f)));
    }
    s.cachedDecayControl=decayControl;s.cachedDecayPhase=s.released;
    const float stiffness = control(MusicalSpi::Stiffness, osc);
    constexpr unsigned row=PhysicalModulation::kContourRow;
    const float base=PhysicalModulation::workspace().settings[PhysicalPitch::kContour]/65535.f;
    const float contour=PhysicalModulation::used(row)?
        std::clamp(base+PhysicalModulation::sum(row,~0u,s.control),0.f,1.f):base;
    // Felt's filter opens over its first eighth, so Surface can cross its
    // centre without a jump in the string's length.
    // High notes have little string to give up: an eighth of it at most.
    const float feltDelay=.125f*kRate/frequency;
    const float feltPole=std::min(.68f,std::max(0.f,(feltDelay-1)/(feltDelay+1)))*std::clamp(-8*surfaceTarget(osc),0.f,1.f);
    if (feltPole!=s.targetFeltPole || contour!=s.cachedContour || frequency != s.cachedFrequency || decay != s.cachedDecay || loss != s.cachedLoss || stiffness != s.cachedStiffness) {
      s.targetFeltPole=feltPole; s.cachedContour=contour; s.cachedFrequency = frequency; s.cachedDecay = decay; s.cachedLoss = loss; s.cachedStiffness = stiffness;
      const float omega = 2 * pi * frequency / kRate;
      const float sine=sinf(omega),cosine=cosf(omega);
      // Letting go only drains the string faster. Moving its damping filter
      // would change its length at once and click, so the filter stays as Ring
      // left it unless Release outlasts Ring.
      if(!s.released){s.heldDecay=decay;s.heldStretch=stretch;}
      const bool draining=s.released&&s.heldDecay>decay;
      const float ring=draining?s.heldDecay:decay;
      const float drain=draining?-6.90775528f/frequency*(1/decay-1/ring):0;
      if(draining)stretch=s.heldStretch;
      const float logGain = -6.90775528f / (frequency * ring);
      // Keep upper partials of long low notes from aliasing on large retunes.
      const float share = std::max((0.02f + loss * 0.88f)*(1-.87f*stretch),
          .16f*stretch*std::clamp((320.f-frequency)/80.f,0.f,1.f));
      const float h2 = expf(2 * logGain * share);
      const float ratio = 1 + h2 * (1 - cosine) / (1 - h2);
      s.targetPole = 1 / (ratio + sqrtf(std::max(0.0f, ratio * ratio - 1)));
      s.targetGain = expf(logGain * (1 - share) + drain);
      float dampingDelay = atan2f(s.targetPole * sine, 1 - s.targetPole * cosine) / omega;
      // Felt delays the wave by the same phase however hard it damps.
      if(feltPole>0)dampingDelay+=1+2*atan2f(feltPole*sine,1-feltPole*cosine)/omega;
      // Two first-order allpasses: higher partials see less delay than the
      // fundamental. Limit phase consumption in the upper register so a full
      // bend can still fit a realizable loop; compensate fundamental phase.
      const float tangent = tanf(omega * 0.5f);
      const float phaseBudget = std::max(omega, (2 * pi - omega * (dampingDelay + 4)) * 0.5f);
      const float ratioMax = tanf(std::min(phaseBudget, pi - 0.01f) * 0.5f) / tangent;
      const float minimumA = (1 - ratioMax) / (1 + ratioMax);
      const float extreme=std::max(0.f,(stiffness-.65f)/.35f);
      s.targetDispersion = std::max(-0.85f * stiffness-.11f*extreme*extreme, minimumA);
      // Allocate phase before placing the excitation and pickup taps. A
      // late change in read delay can skip most of the initial impulse.
      if(stiffness>.8f){
        const float u=5*stiffness-4;
        const float fraction=.37f*u+.16f*u*u*u*u;
        const float d=tanf(fraction*(pi*.5f))/tangent;
        s.targetDispersion=std::max(minimumA,std::min(s.targetDispersion,(1-d)/(1+d)));
      }
      // Offset the second all-pass in units of the played note's period.
      // This gives soft strings audible stretch too. The eighth power leaves
      // the lower half of the knob gentle, then moves both stages past
      // anything Stiffness reaches. Keep the original pair at zero, and
      // respect the same upper pitch bound.
      s.targetB=s.targetDispersion;
      if(contour>0){
        const float square=contour*contour,fourth=square*square,extreme8=fourth*fourth;
        const float d=(1-s.targetDispersion)/(1+s.targetDispersion);
        const float b=d+(.70f*square+5*extreme8)/tangent,a=d+.80f*extreme8/tangent;
        s.targetB=std::max(minimumA,(1-b)/(1+b));
        s.targetDispersion=std::max(minimumA,(1-a)/(1+a));
        // Spreading the partials shortens each trip at the fundamental. Lose
        // proportionally less per trip so Ring time still means what it says.
        const auto stage=[](float x){return atanf(x)-x/(1+x*x);};
        const auto argument=[tangent](float x){return (1-x)/(1+x)*tangent;};
        const float trip=(pi-stage(argument(s.targetDispersion))-stage(argument(s.targetB)))/(pi-2*stage(d*tangent));
        s.targetGain=expf((logGain*(1-share)+drain)*std::min(1.f,trip));
      }
      const auto phase=[tangent](float a){return atanf((1-a)/(1+a)*tangent);};
      const float first=phase(s.targetDispersion);
      const float dispersionDelay=2*(first+(contour?phase(s.targetB):first))/omega;
      s.targetDelay = tuneDelay(float(kRate) / frequency - dampingDelay - dispersionDelay, omega,sine,cosine,ringMask(osc));
    }
  }
  if(all || retune || (changed&t.pickups)){
    const float pickupFundamentalPhase = pi * frequency * s.targetDelay / kRate;
    for (unsigned channel = 0; channel < 2; ++channel) {
      const float pickup = 0.05f + 0.9f * control(channel ? MusicalSpi::RightPickupPosition : MusicalSpi::PickupPosition, osc);
      if(pickup==s.cachedPickup[channel]&&pickupFundamentalPhase==s.cachedPickupPhase)continue;
      s.cachedPickup[channel]=pickup;
      s.targetPickup[channel * 2] = (1 - pickup) * s.targetDelay * 0.5f;
      s.targetPickup[channel * 2 + 1] = (1 + pickup) * s.targetDelay * 0.5f;
      // Normalize the actual traveling-wave pickup, including the propagation
      // delay removed by bridge loss/dispersion, rather than an ideal sine shape.
      s.targetPickupGain[channel] = 1 / std::max(.02f, sinf(pickupFundamentalPhase * pickup));
    }
    s.cachedPickupPhase=pickupFundamentalPhase;
    s.targetWidth = control(MusicalSpi::StereoWidth, osc);
  }
  if(all || (changed&t.bow)){
    // Excitation mode: Strike below one half, Natural bow up to three quarters,
    // then the Clean bow (the value presets stored before Natural bow existed).
    const float exciter=control(MusicalSpi::ExcitationMode,osc);
    s.bowed=exciter>.5f;
    const bool naturalBow=s.bowed&&exciter<.75f;
    const auto tool=StringTools::kind(unsigned(exciter*65535.f+.5f));
    if(tool!=s.tool){
      if(s.tool>=StringTools::Tremolo)s.motion={};
      s.tool=tool;
      s.bow.force=0;
      NaturalBow::begin(s.bow);
    }else if(naturalBow!=s.naturalBow)NaturalBow::begin(s.bow);
    s.naturalBow=naturalBow;
    s.targetBowForce=s.bowed && !s.released ? control(MusicalSpi::BowForce,osc) : 0;
    s.targetBowForce*=s.targetBowForce; // Spread usable force over the controller travel.
    s.targetBowSpeed=control(MusicalSpi::BowSpeed,osc);
  }
  if(all || retune || (changed&t.contact)){
    auto& c = s.contactCoefficients;
    const unsigned mode = control(MusicalSpi::ContactStart,osc)>.5f && !s.released ? 0 : unsigned(std::round(control(MusicalSpi::ContactMode, osc) * 4));
    if (c.mode != mode) { const auto collisions = s.contact.collisions, sampleBlocks = s.sampleBlocks; s.contact = {}; s.contact.collisions = collisions;s.sampleBlocks=sampleBlocks; s.contact.position = s.clearance; s.contact.random = s.noise ^ 0xa511e9b3u; }
    c.mode = mode;
    c.strength = control(MusicalSpi::ContactStrength, osc);
    const float marbles = control(MusicalSpi::MarbleRate, osc);
    const float rateExtreme=std::max(0.f,(marbles-.8f)/.2f);
    const float newRate = mode == 4 && marbles > 0 ? .5f + 29.5f * marbles+30*rateExtreme*rateExtreme : 0;
    if (newRate != c.marbleRate) {
      s.contact.dropCountdown = newRate > 0 && c.marbleRate > 0 ? uint32_t(s.contact.dropCountdown * (c.marbleRate / newRate)) : 0;
      c.marbleRate = newRate;
    }
    s.marbleCenter=.05f+.9f*control(MusicalSpi::MarbleCenter,osc);
    s.marbleSpread=.45f*control(MusicalSpi::MarbleSpread,osc);
    const float impactHardness=control(MusicalSpi::Hardness,osc), impactResonance=control(MusicalSpi::StrikerResonance,osc);
    if(impactHardness!=s.cachedHardness || impactResonance!=s.cachedResonance) {
      s.material=StringImpact::resolve(impactHardness,impactResonance);
      s.cachedHardness=impactHardness; s.cachedResonance=impactResonance;
    }
    const float mh=control(MusicalSpi::MarbleHardness,osc), mr=control(MusicalSpi::MarbleResonance,osc);
    if(mh!=s.cachedMarbleHardness || mr!=s.cachedMarbleResonance) {
      s.marbleMaterial=StringImpact::resolve(mh,mr);s.cachedMarbleHardness=mh;s.cachedMarbleResonance=mr;
    }
    s.timingRandomness=control(MusicalSpi::TimingRandomness,osc);
    if (mode && mode < 4) {
      // Keep travel in the useful contact region; only the final part lifts clear.
      const float clearance=control(MusicalSpi::Clearance, osc);
      c.clearance = mode==2 ? .0002f+.047f*clearance*clearance : -.04f+.10f*clearance*clearance;
      // These are normalized displacement units. The earlier light mass range
      // launched the object far above the string for most of a pluck's decay.
      const float mass=control(MusicalSpi::ContactMass,osc),gravity=control(MusicalSpi::Gravity,osc),hardness=control(MusicalSpi::Hardness,osc),damping=control(MusicalSpi::ContactDamping,osc);
      if(mass!=s.cachedMass||gravity!=s.cachedGravity||hardness!=s.cachedContactHardness||damping!=s.cachedContactDamping||frequency!=s.cachedContactFrequency||mode!=s.cachedContactMode){
        c.mass=3*expf(4.605170f*mass);c.gravity=.5f+120*gravity*gravity;
        const float angular=2*pi*(80+2420*hardness*hardness);c.spring=c.mass*angular*angular;
        c.damping=2*c.mass*angular*(mode==3?1.f:.02f+.98f*damping);
        c.compliance=1/(std::max(2.f,2*pi*frequency*.03f)*kRate);
        s.cachedMass=mass;s.cachedGravity=gravity;s.cachedContactHardness=hardness;s.cachedContactDamping=damping;s.cachedContactFrequency=frequency;s.cachedContactMode=mode;
      }
      c.restitution=s.material.restitution*(1-damping);

    }
  }
  if(all || retune || (changed&t.drive)){
    const float driveAmount=control(MusicalSpi::Drive,osc);
    const unsigned model=MusicalSpi::stringDriveModel(unsigned(control(MusicalSpi::DriveCharacter,osc)*65535.f+.5f));
    const float wet=driveAmount*driveAmount;
    s.targetDriveCharacter=model;
    s.driveAmount=driveAmount;
    s.targetDrive=0;
    s.targetDriveLevel=s.naturalBow?NaturalBow::kOutputGain:1.f;
    if(model<6 && driveAmount>0){
      // Approximate 1-exp(-loss/hz) once per update, with a passive upper bound.
      const float loss=(2*driveAmount+14*wet)*(s.bowed&&!s.naturalBow?(model==5?.17f:.35f):1.f);
      s.targetDrive=std::min(1.f,loss/(frequency+.5f*loss));
      const float trim=s.tool==StringTools::Plectrum?.8f:s.naturalBow?.16f:s.bowed?.30f:model==5?1.065f:.8f;
      s.targetDriveLevel*=1+wet*trim;
    }
  }
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
// With startOver set, this starts a note over at the pressure that arrived
// before its first block. Preserve its glide and clear history only on render.
// Out of line: with two callers the compiler would otherwise split it.
HB_PHYSICAL_HOT __attribute__((noinline)) void startString(unsigned osc) {
  if (osc >= PhysicalModel::kObjects || !delayRings[osc]) return;
  auto& s = objects[osc];
  const bool again = s.startOver; const float pressure = again ? s.pressure : 0;
  const uint32_t noise = s.noise, bounds = s.bounds, collisions = s.contact.collisions, sampleBlocks = s.sampleBlocks;
  const float from[2] = {s.replacementFrom[0], s.replacementFrom[1]};
  const float last[2]={s.lastMixed[0],s.lastMixed[1]},step[2]={s.replacementStep[0],s.replacementStep[1]};
  const bool replacing = s.replacing;
  const auto glide=s.glide;const bool seedGlide=s.seedGlide||again;
  s = {};if(seedGlide)s.glide=glide; s.replacing = replacing;s.pressureFresh = !again;s.unstarted = true;
  s.pressure = pressure; s.pressureTarget = uint16_t(pressure * 65535 + .5f);s.wanderRandom=noise^0x183a9f21u;
  for (unsigned channel=0;channel<2;++channel) {s.replacementFrom[channel]=from[channel];s.replacementStep[channel]=step[channel];s.lastMixed[channel]=last[channel];}
  PhysicalModulation::start(osc,noise^osc);s.modGain=levelGain(osc);
  readAll(s.control,osc);
  s.noise = noise; s.bounds = bounds; s.contact.collisions = collisions;s.sampleBlocks=sampleBlocks;
  // Seed at onset, rather than waiting up to four blocks: a pressure hit just
  // after note-on must remain a gesture, not become the acquired reference.
  // A motion spring is already moving: the note starts where it is.
  const auto& pitchControls=PhysicalModulation::workspace();
  if(pitchControls.springUsed()){if(ModSpring::perNote())s.spring.seed(ModSpring::shared.config,0);else s.springValue=s.control.value[Modulation::Spring]=ModSpring::shared.state.value;}
  s.pitchOffset=pitchTarget(osc);

  const float initialLog = s.pitchOffset + s.glide.offset + voices[osc].pitch + workspace.bend;
  const float frequency = std::clamp(kReferenceHz * exp2f(initialLog), PhysicalModel::kMinimumHz, PhysicalModel::kMaximumHz);
  voices[osc].lastLogfreq = voices[osc].pitch + workspace.bend; s.cachedRenderLog = initialLog; s.noteLog = initialLog - s.pitchOffset;
  targets(osc, frequency);s.directMix=directControl(osc);
  if(s.tool>=StringTools::Tremolo)s.bowSpeed=s.targetBowSpeed;
  s.drive=s.targetDrive;s.driveCharacter=s.targetDriveCharacter;
  s.preparation=control(MusicalSpi::Preparation,osc);
  s.delay = s.targetDelay;
  s.pole = s.targetPole; s.gain = s.targetGain; s.dispersion = s.targetDispersion; s.dispersionB=s.targetB;
  for (unsigned j = 0; j < 4; ++j) s.pickup[j] = s.targetPickup[j];
  for (unsigned j = 0; j < 2; ++j) s.pickupGain[j] = s.targetPickupGain[j];
  s.width = s.targetWidth; s.clearance = s.contactCoefficients.clearance; s.contact.position = s.clearance;
  s.contact.random = s.noise ^ 0xa511e9b3u;
  s.outputPeak=.5f*voices[osc].velocity;
  s.bow.random=(s.noise ^ (0x9e3779b9u+osc*0x85ebca6bu))|1u;
  // Sample owns its attack and spectrum; do not add a synthetic striker ring.
  if(!s.bowed && SampleExciter::buffer().enabled && SampleExciter::buffer().length){
    StringImpact::beginSample(s.samplePulse,SampleExciter::buffer(),voices[osc].velocity,
      .05f+.9f*control(MusicalSpi::ExcitationPosition,osc),kRate/s.cachedFrequency);
  }else if(!s.bowed){
    StringImpact::beginNote(s.impact,s.material,voices[osc].velocity,
      .05f+.9f*control(MusicalSpi::ExcitationPosition,osc),kRate/s.cachedFrequency,s.targetDelay*s.cachedFrequency/kRate,
      unsigned(parameters[MusicalSpi::ExcitationMode]*65535.f+.5f));
    const float texture=control(MusicalSpi::Irregularity,osc);
    s.impact.pulses[0].amplitude*=1+.2f*texture*(2*StringImpact::random(s.noise)-1);
  }
  s.contact.dropCountdown=std::max(353u,unsigned(kRate/std::max(.5f,s.contactCoefficients.marbleRate)));

}
// The string keeps its own physics after the key lifts; the level follows the
// release envelope from wherever the attack had reached.
float extendedRelease(float x){
  return MusicalSpi::releaseSeconds(x)*expf(1.61f*MusicalSpi::ringStretch(x));
}
void releaseString(unsigned osc) {
  if (osc >= PhysicalModel::kObjects) return;
  objects[osc].released = true;StringImpact::releaseSample(objects[osc].samplePulse,SampleExciter::buffer());PhysicalModulation::off(osc);
  readTouch(objects[osc].control,osc);
  auto& v=voices[osc];
  v.releaseFrames=unsigned(std::round(kRate*
      std::max(extendedRelease(control(MusicalSpi::ReleaseTime,osc)),PhysicalModulation::any()?PhysicalModulation::config().release:0.f)));
  v.held=false;v.since=workspace.clock;v.releaseFrom=v.envelope;v.releaseTerm=1;
  v.releaseStep=v.releaseFrames?std::exp(-kEnvelopeRate*float(kBlock)/float(v.releaseFrames)):0.f;
}

struct ReadTap {
  unsigned delay;
  float c[4];
  explicit ReadTap(float d) {
    const Tap t = tap(d); delay = t.delay;
    for (unsigned k = 0; k < 4; ++k) c[k] = t.c[k];
  }
  // How far each weight moves a sample while the read point travels to d.
  inline void toward(float d,float* slope,float share) const {
    const auto end=weights(d-float(delay));
    for(unsigned k=0;k<4;++k)slope[k]=(end.c[k]-c[k])*share;
  }
  inline float read(const float* ring, unsigned write,unsigned mask) const {
    const unsigned p = write - delay;
    return c[0] * ring[(p + 1) & mask] + c[1] * ring[p & mask] + c[2] * ring[(p - 1) & mask] + c[3] * ring[(p - 2) & mask];
  }
};
struct PickupTap {
  unsigned delay; float fraction;
  explicit PickupTap(float d) : delay(unsigned(d)), fraction(d - delay) {}
  inline float read(const float* ring, unsigned write,unsigned mask) const {
    const unsigned p = write - delay;
    const float x=ring[p & mask];
    return x + fraction * (ring[(p - 1) & mask] - x);
  }
};
__attribute__((always_inline)) inline float saturateWave(float value,unsigned character,float edge,float foldLimit,float warmLimit,float cubic) {
    if(character==1)return std::clamp(value,-edge,edge);
    if(character==2) {
      const float magnitude=std::min(value<0?-value:value,foldLimit);
      const float distance=magnitude-edge;
      const float folded=edge-(distance<0?-distance:distance);
      return value<0?-folded:folded;
    }
    const float x=std::clamp(value,-warmLimit,warmLimit);
    return x-cubic*(x*(x*x));
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O3")
#endif
// Optimize only the bounded audio kernels; retain finite checks and ordinary
// IEEE semantics. The Arduino core otherwise builds these loops for size.
// Shared excitation helpers stay in SRAM for every kernel image.
HB_PHYSICAL_HOT __attribute__((noinline,flatten)) float impactPulse(StringImpact::Pulse& pulse,const SampleExciter::Reader* reader=nullptr){
  return StringImpact::pulse(pulse,reader);
}
struct Injection {
  PickupTap front,back;
  Injection() : front(0),back(0) {}
  Injection(float delay,float a,float b):front(delay*a),back(delay*b){}
};
HB_PHYSICAL_HOT __attribute__((noinline)) void injectWave(float* ring,unsigned write,float force,const Injection& injection,float budget,unsigned mask){
  const auto &a=injection.front,&b=injection.back;
  const unsigned p=(write-a.delay)&mask,q=(write-b.delay)&mask;
  const float largest=std::max(std::max(std::abs(ring[p]),std::abs(ring[(p-1)&mask])),std::max(std::abs(ring[q]),std::abs(ring[(q-1)&mask])));
  const float f=std::clamp(force,-std::max(0.f,budget-largest),std::max(0.f,budget-largest));
  ring[p]+=f-a.fraction*f;ring[(p-1)&mask]+=a.fraction*f;
  ring[q]-=f-b.fraction*f;ring[(q-1)&mask]-=b.fraction*f;
}
inline float sense(float x,float& low,float& fast,unsigned model){
  low+=.076f*(x-low);
  if(model==1)return .25f*x+1.65f*(x-low);
  fast+=.33f*(x-fast);
  const float v=16*(fast-1.25f*low)+.32f;
  return .14f*x+.26f*(v/(1+std::abs(v))-.32f/1.32f);
}
using Exciter=EngineMemory::PhysicalExciter;
template<unsigned pickupMode, Exciter exciter> __attribute__((always_inline)) inline float renderKernel(float* buffer, unsigned osc, bool movingPickup, bool movingDelay) {
  constexpr bool bowImage=exciter==Exciter::CleanBow||exciter==Exciter::NaturalBow;
  const bool driven=(objects[osc].drive>0||objects[osc].targetDrive>0);
  // render() validates the index before any kernel wrapper is called.
  // Tell the optimizer that the array cannot alias later workspace fields.
  if (osc >= PhysicalModel::kObjects) __builtin_unreachable();
  auto& s = objects[osc];const unsigned mask=ringMask(osc);
  const float blend=1.f/std::max(1u,s.rampBlocks);
  const float effectiveDelay=std::clamp(s.targetDelay*(1+(s.bowed?0:s.wander)),4.f,float(mask-3));
  const float blockDelay=s.delay+(effectiveDelay-s.delay)*blend;
  const float blockPole=s.pole+(s.targetPole-s.pole)*blend;
  const float blockGain=s.gain+(s.targetGain-s.gain)*blend;
  const float blockB=s.dispersionB+(s.targetB-s.dispersionB)*blend;
  const float blockDispersion=s.dispersion+(s.targetDispersion-s.dispersion)*blend;
  // A lifted key takes the bow or breath away over about 50 ms.
  const float blockBowForce=s.released?std::max(s.targetBowForce,s.bowForce>2e-4f?s.bowForce*.65f:0.f):s.bowForce+(s.targetBowForce-s.bowForce)*blend;
  const float blockBowSpeed=s.bowSpeed+(std::clamp(s.targetBowSpeed+(s.tool==StringTools::Plectrum?s.wanderTarget:s.wander)*6,0.f,1.f)-s.bowSpeed)*blend;
  // Released tails still render the string and contacts. Stop computing
  // friction once the fading bow force is below the audible range.
  // The pick only acts once. After the slip even the room checks can stop.
  const bool spent=exciter==Exciter::NaturalBow && StringTools::spent(s.tool,s.bow);
  const bool activeBow=bowImage && !spent && (std::max(s.bowForce,blockBowForce)>1e-6f || std::abs(s.bow.force)>1e-7f);
  if(!activeBow){s.bowForce=0;s.bow.force=0;}
  const float blockWidth=s.width+(s.targetWidth-s.width)*blend;
  const float blockDrive=s.drive+(s.targetDrive-s.drive)*blend;
  float blockPickup[4],blockPickupGain[2];
  for(unsigned j=0;j<4;++j)blockPickup[j]=s.pickup[j]+(s.targetPickup[j]-s.pickup[j])*blend;
  for(unsigned j=0;j<2;++j)blockPickupGain[j]=s.pickupGain[j]+(s.targetPickupGain[j]-s.pickupGain[j])*blend;
  float* ring = static_cast<float*>(delayRings[osc]);
  float* rightOutput=workspace.pickup[osc<coreSplit?0:1];
  ReadTap feedback(blockDelay);
  PickupTap front(blockPickup[0]), back(blockPickup[1]), rightFront(blockPickup[2]), rightBack(blockPickup[3]);
  const float dl = (blockDelay - s.delay) / kBlock;
  const float dp0 = (blockPickup[0] - s.pickup[0]) / kBlock;
  const float dp1 = (blockPickup[1] - s.pickup[1]) / kBlock;
  const float dp2 = (blockPickup[2] - s.pickup[2]) / kBlock;
  const float dp3 = (blockPickup[3] - s.pickup[3]) / kBlock;
  const float bowForceStep=(blockBowForce-s.bowForce)/kBlock;
  const float bowSpeedStep=(blockBowSpeed-s.bowSpeed)/kBlock;
  const float bowPosition=.05f+.9f*control(MusicalSpi::ExcitationPosition,osc);
  const unsigned bowFront=unsigned(blockDelay*(1-bowPosition)*.5f);
  // Short delays can round both taps to one cell and cancel the bow injection.
  const unsigned bowBack=std::max(bowFront+1,unsigned(blockDelay*(1+bowPosition)*.5f));
  const unsigned bowStride=denseBow && s.cachedFrequency<600 ? 16u : denseBow && s.cachedFrequency<1200 ? 8u : 4u;
  const float bowIncrement=bowStride*s.cachedFrequency/kRate;
  const float bowShare=1.f/float(bowStride);
  StringBow::Coefficients bowCoefficients((s.bowSpeed+blockBowSpeed)*.5f,(s.bowForce+blockBowForce)*.5f);
  if(bowStride>4) {
    const float remaining=1-bowCoefficients.response;
    bowCoefficients.response=1-remaining*remaining;
    bowCoefficients.grainResponse=.0396f;bowCoefficients.noiseResponse=.64f;
    if(bowStride==16){bowCoefficients.response=1-remaining*remaining*remaining*remaining;bowCoefficients.grainResponse=.07763184f;bowCoefficients.noiseResponse=.8704f;}
  }
  const float impactBudget=s.bowed ? 1.3f : 2.f;
  // Natural bow state stays in locals for the block: ring stores could
  // otherwise alias it.
  const bool naturalBow=exciter==Exciter::NaturalBow&&activeBow;
  NaturalBow::State natural=NaturalBow::load(s.bow);
  const bool toolActive=(naturalBow && s.tool!=StringTools::Friction);
  const bool sustained=(toolActive && s.tool>=StringTools::Tremolo);
  StringTools::Sustained source;
  if(naturalBow && sustained)source.prepare(s.tool,s.motion,s.bow.random,s.tool==StringTools::Tremolo?s.targetBowForce:blockBowForce,
    blockBowSpeed,s.cachedFrequency,blockDelay,voices[osc].velocity);
  StringTools::Contact tool;
  if(toolActive&&!sustained)tool.prepare(s.tool,s.bow,blockBowForce,s.targetBowForce,blockBowSpeed);
  const NaturalBow::Block naturalBlock=naturalBow && !toolActive ? NaturalBow::prepare(natural,s.bowForce,blockBowForce,s.bowSpeed,blockBowSpeed,control(MusicalSpi::Irregularity,osc),s.cachedFrequency) : NaturalBow::Block{};
  float naturalVb=naturalBlock.vb,naturalRho=naturalBlock.rho,naturalRoom=0,naturalForce=s.bow.force;
  // Most blocks have no strike left. A collision can restart it mid-block.
  bool impacting=s.impact.tail||s.impact.pulses[0].length||s.impact.pulses[1].length;
  Injection injections[3];
  const auto refreshInjections=[&](){
    impacting=true;
    for(unsigned j=0;j<2;++j)injections[j]=Injection(blockDelay,s.impact.pulses[j].front,s.impact.pulses[j].back);
    injections[2]=Injection(blockDelay,s.impact.front,s.impact.back);
  };
  if(impacting)refreshInjections();
  float bowSample=s.bow.force, bowDelta=0;
  auto contact = s.contactCoefficients;
  if(contact.mode==4)contact.strength*=1+.6f*contact.strength;
  const StringContact::Prepared preparedContact(contact, 1.0f / kRate);
  unsigned dropSample = kBlock;
  float dropPosition=s.marbleCenter;
  if (contact.mode == 4 && contact.marbleRate > 0) {
    auto emitter = preparedContact; emitter.meanDropSamples = kRate / contact.marbleRate;
    s.contact.dropCountdown=std::max(s.contact.dropCountdown,s.contact.impactCooldown);
    if (s.contact.dropCountdown < kBlock) {
      dropSample = s.contact.dropCountdown;
      s.contact.dropCountdown = StringImpact::wait(s.contact.random,contact.marbleRate,s.timingRandomness,s.timingDrift) - (kBlock - dropSample - 1);
      s.contact.random ^= s.contact.random << 13; s.contact.random ^= s.contact.random >> 17; s.contact.random ^= s.contact.random << 5;
      const float uniform = float(s.contact.random >> 8) / 16777216.f;
      const float low=std::max(.05f,s.marbleCenter-s.marbleSpread), high=std::min(.95f,s.marbleCenter+s.marbleSpread);
      const float position=low+(high-low)*uniform;
      dropPosition=position;
      s.contact.impactCooldown=(kRate+124)/125-(kBlock-dropSample-1);
    } else {
      s.contact.dropCountdown -= kBlock;
      s.contact.impactCooldown=s.contact.impactCooldown>kBlock ? s.contact.impactCooldown-kBlock : 0;
    }
  } else { s.contact.dropCountdown = 0; if(contact.mode==4) s.contact.impactCooldown=s.contact.impactCooldown>kBlock ? s.contact.impactCooldown-kBlock : 0; }
  const float endClearance=s.clearance+(contact.clearance-s.clearance)*blend;
  const float clearanceStep = (endClearance - s.clearance) / kBlock;
  contact.clearance = s.clearance;
  s.panStart = .5f + (voices[osc].pan - .5f) * s.width;
  s.panEnd = .5f + (voices[osc].pan - .5f) * blockWidth;
  float width = s.width, widthStep = (blockWidth - s.width) / kBlock;
  float pole = s.pole, gain = s.gain, dispersion = s.dispersion, dispersionB=s.dispersionB;
  const float stepB=(blockB-s.dispersionB)/kBlock;
  const float poleStep = (blockPole - s.pole) / kBlock;
  const float gainStep = (blockGain - s.gain) / kBlock;
  const float dispersionStep = (blockDispersion - s.dispersion) / kBlock;
  // The ring and output guardrails apply only far above ordinary DAC levels.
  // Bounded feed-forward compensation before voice summing. Fade in over
  // roughly 7 ms so the untouched attack does not acquire a boosted click.
  const float driveLevelNext=s.driveLevel+.35f*(s.targetDriveLevel-s.driveLevel);
  const float modGainNext=levelGain(osc);
  const float fade=s.tailFade;if(s.shedding||workspace.exciterFade){s.tailFade*=workspace.exciterFade?.5f:.94f;if(s.tailFade<.0001f)s.tailFade=0;}
  const float amp0=std::min(32.f,voices[osc].lastAmp*s.pickupGain[0]*previousNormalization*s.driveLevel*s.modGain*fade);
  const float amp1=std::min(32.f,voices[osc].amp*blockPickupGain[0]*normalization*driveLevelNext*modGainNext*s.tailFade);
  const float right0=std::min(32.f,voices[osc].lastAmp*s.pickupGain[1]*previousNormalization*s.driveLevel*s.modGain*fade);
  const float right1=std::min(32.f,voices[osc].amp*blockPickupGain[1]*normalization*driveLevelNext*modGainNext*s.tailFade);
  float amplitude=amp0,ampStep=(amp1-amp0)/kBlock;
  float rightAmplitude=right0,rightAmpStep=(right1-right0)/kBlock;
  float drive=s.drive,driveStep=(blockDrive-s.drive)/kBlock;
  float bridge = s.bridge, z0 = s.allpass[0], z1 = s.allpass[1];

  const auto* modes=PhysicalModulation::workspace().settings;
  const auto movement=[osc](unsigned offset){return detailMovement(osc,PhysicalModulation::kDetailRow+offset);};
  const float targetSurface=surfaceTarget(osc);
  float surface=s.surface, felt=s.felt, feltLow=s.feltLow;
  const float feltPole=s.targetFeltPole,feltRate=1-feltPole,feltScale=1/feltRate;
  const float surfaceStep=(targetSurface-surface)/kBlock;
  const bool nonlinear=surface!=0||targetSurface!=0;
  float touch=s.preparation;
  const auto ext=[&](unsigned index){
    return std::clamp(modes[PhysicalPitch::extension(index)]*(1.f/65535)+
        movement(PhysicalPitch::kDetailCount+index),0.f,1.f);
  };
  const unsigned node=modes[PhysicalPitch::kTouchNode];
  // Contact strength and harmonic position are separate modulation lanes.
  // Touch nodes 0-6 are the fixed fractions of sounds saved before Position.
  const float harmonic=std::clamp((node<7?float(2+node):
      2.f+modes[PhysicalPitch::extension(PhysicalPitch::Sweep)]*(6.f/65535))+
      6.f*movement(PhysicalPitch::kDetailCount+PhysicalPitch::Sweep),2.f,8.f);
  const float targetTouch=control(MusicalSpi::Preparation,osc);
  const float touchStep=(targetTouch-touch)/kBlock;
  const bool touching=touch>0||targetTouch>0;
  const float forceScale=std::min(.16f,12.f/s.cachedFrequency);
  const unsigned gap=std::max(1u,unsigned(.5f+kRate/(s.cachedFrequency*harmonic)));
  const unsigned pinFront=unsigned(std::max(1.f,.5f+.5f*(blockDelay-float(gap))));
  const unsigned pinBack=pinFront+gap;

  // Both waves meet at a passive two-port. Fade in the return so a newly
  // assigned partner never adds a second full-level attack.
  const unsigned interval=modes[PhysicalPitch::kPartner];
  const float targetAM=interval?20*ext(PhysicalPitch::PairAM):0;
  const float targetFeed=interval?ext(PhysicalPitch::PairFeed):0;
  float feed=s.pairFeed,am=s.pairAM;
  const float amStep=(targetAM-am)/kBlock,feedStep=(targetFeed-feed)/kBlock;
  const bool feeding=feed>0||targetFeed>0;
  const float ringTime=interval?ext(PhysicalPitch::PairRing):.5f;
  // The centre retains the original loss. The longest setting stays passive.
  const float pairGain=ringTime<.5f?.997f-.27f*(1-2*ringTime)*(1-2*ringTime):
      .997f+.0028f*(2*ringTime-1);
  const float targetCoupling=interval?control(MusicalSpi::PreparationPosition,osc):0;
  float coupling=s.coupling,other=s.pairLoss;
  const bool coupled=feeding||coupling>0||targetCoupling>0;
  const float couplingStep=(targetCoupling-coupling)/kBlock;
  // Fixed Coupling is common even on moving pitches. Reuse the exact
  // rotation until the knob or a route starts a ramp.
  const auto retention=[](float cross){
    // The squared norm stays <= 1 throughout the 0..0.2 range.
    return 1-cross*cross*(.5f+.14f*cross*cross);
  };
  float cross=.2f*coupling,keep=retention(cross);
  const float mixTarget=std::clamp(.01f*modes[PhysicalPitch::kPartnerMix]+movement(1),0.f,1.f);
  // The strings pan apart: each fades from the side the other moves to.
  const float panTarget=interval?std::clamp(float(int(modes[PhysicalPitch::kPartnerPan])-int(PhysicalPitch::kPanCentre))*.01f+
      movement(PhysicalPitch::kDetailCount+PhysicalPitch::PairPan),-1.f,1.f):0;
  const bool panned=panTarget!=0||s.pan!=0;
  const float pairWidth=interval?ext(PhysicalPitch::PairWidth):0;
  const bool wide=coupled&&(pairWidth>0||s.pairWidth>0);
  float sideGain=0,sideGainStep=0,sideLeft=1,sideRight=1,sideLeftStep=0,sideRightStep=0;
  // Balance and pan fold into each string's own gain ramps, so neither costs
  // anything per sample. The direct sample belongs to the main string.
  float pairLeft=0,pairRight=0,pairLeftStep=0,pairRightStep=0,mainLeft=1,mainRight=1,mainLeftStep=0,mainRightStep=0;
  if(coupled||panned){
    const auto mainGain=[&](float mix,float away){return (coupled?std::min(1.f,2-2*mix):1.f)*(1-std::max(0.f,away));};
    const float pair0=partnerGain(s.balance)*(wide?widthLevel(s.pairWidth):1.f),pair1=partnerGain(mixTarget)*(wide?widthLevel(pairWidth):1.f);
    if(wide){
      sideGain=.5f*kSideGain*(amp0+right0)*pair0*s.pairWidth;
      sideGainStep=(.5f*kSideGain*(amp1+right1)*pair1*pairWidth-sideGain)/kBlock;
      sideLeft=1-std::max(0.f,s.pan);sideRight=1-std::max(0.f,-s.pan);
      sideLeftStep=(1-std::max(0.f,panTarget)-sideLeft)/kBlock;sideRightStep=(1-std::max(0.f,-panTarget)-sideRight)/kBlock;
    }
    pairLeft=amp0*pair0*(1-std::max(0.f,s.pan));pairRight=right0*pair0*(1-std::max(0.f,-s.pan));
    pairLeftStep=(amp1*pair1*(1-std::max(0.f,panTarget))-pairLeft)/kBlock;
    pairRightStep=(right1*pair1*(1-std::max(0.f,-panTarget))-pairRight)/kBlock;
    mainLeft=mainGain(s.balance,-s.pan);mainRight=mainGain(s.balance,s.pan);
    const float left1=mainGain(mixTarget,-panTarget),rightEnd=mainGain(mixTarget,panTarget);
    mainLeftStep=(left1-mainLeft)/kBlock;mainRightStep=(rightEnd-mainRight)/kBlock;
    amplitude=amp0*mainLeft;ampStep=(amp1*left1-amplitude)/kBlock;
    rightAmplitude=right0*mainRight;rightAmpStep=(right1*rightEnd-rightAmplitude)/kBlock;
  }
  if(panned){  // Width must not fold the two strings back together.
    const float from=std::max(s.width,fabsf(s.pan));
    width=from;widthStep=(std::max(blockWidth,fabsf(panTarget))-from)/kBlock;
  }
  const float tone=std::clamp(.01f*modes[PhysicalPitch::kPartnerTone]+movement(2),0.f,1.f);
  const float response=.35f+tone*(1.f-.4f*tone);
  const float root=PhysicalPitch::ratio(interval)?float(1+((interval>>4)&15))/float(1+(interval&15)):
      1.f+.004f*float(interval==1)+.5f*float(interval==2)+1.001f*float(interval==3);  // Sums: a chain of choices becomes a table in flash.
  const float offset=(int(modes[PhysicalPitch::kPartnerTune])-2400)/1200.f;
  // Fine pitch adds to the ratio and coarse offset. Both use one delay retune.
  const float fine=interval?std::clamp(PhysicalPitch::signedWord(modes[PhysicalPitch::extension(PhysicalPitch::PairPitch)])+
      movement(PhysicalPitch::kDetailCount+PhysicalPitch::PairPitch),-1.f,1.f):0;
  const float shift=std::clamp(offset+2*movement(0),-2.f,2.f)+fine*(PhysicalPitch::kCents/1200);
  const float ratio=shift==0?root:root*exp2f(shift);
  const float period=kRate/(interval&&modes[PhysicalPitch::kPartnerAlone]?std::clamp(
      kReferenceHz*exp2f(s.noteLog),PhysicalModel::kMinimumHz,PhysicalModel::kMaximumHz):s.cachedFrequency);
  // Octave-fold only an out-of-range bass partner. The primary retains
  // the extended ring and the interval stays consonant.
  float pairDelay=period/ratio;
  // Keep extreme ratios within the delay line and below Nyquist.
  while(pairDelay>pairSamples-2.f)pairDelay*=.5f;
  while(pairDelay<4.f)pairDelay*=2.f;
  // The width taps sit on whole samples: a fraction would only move where they
  // listen. When the pitch moves one, the block fades between the two places.
  const float pairPeriod=pairDelay,oldPeriod=s.pairPeriod>0?s.pairPeriod:pairDelay;
  const auto sideTap=[](float period,float point){return unsigned(.5f+point*period);};
  const unsigned nearTap=sideTap(pairPeriod,kSidePoint),farTap=sideTap(pairPeriod,1-kSidePoint);
  const unsigned oldNear=sideTap(oldPeriod,kSidePoint),oldFar=sideTap(oldPeriod,1-kSidePoint);
  const bool movingSides=nearTap!=oldNear||farTap!=oldFar;
  pairDelay=std::max(2.f,pairDelay-(1-response)/response);
  const PickupTap pairTap(pairDelay),oldTap(s.partnerDelay);
  const bool movingPair=s.partnerDelay>0&&s.partnerDelay!=pairDelay;
  float* line=partner[osc];
  const float point=feeding?.025f+.455f*ext(PhysicalPitch::PairPoint):.25f;
  const Injection pairInjection(pairDelay,point,1-point);
  if((feeding||wide)&&s.pairValid<pairSamples){
    // Direct excitation can write ahead of the travelling wave, and the width
    // taps read without checking. Silence only history this note has not
    // written, once when either starts.
    // Unwritten cells run forward from the write head up to the oldest
    // valid sample. Clear at most two contiguous spans across wraparound.
    const unsigned head=s.write&(pairSamples-1),count=pairSamples-s.pairValid;
    const unsigned first=std::min(count,pairSamples-head);
    memset(line+head,0,first*sizeof(float));
    if(first<count)memset(line,0,(count-first)*sizeof(float));
    s.pairValid=pairSamples;
  }

  // Follow the existing note gate, including the sustain pedal. A slow power
  // estimate limits positive feedback. Never generate a signal from silence.
  if(s.ageBlocks<56)++s.ageBlocks;
  const float regen=s.released||s.ageBlocks<42?0:ext(PhysicalPitch::Regeneration);
  const float goal=.085f*regen*regen;
  const float gainTarget=regen==0?1:1+std::clamp((16.f*regen/s.cachedFrequency)*
      ((goal-s.power)/(goal+.001f)),-.006f,.045f);
  const float freezeTarget=s.ageBlocks<56?0:std::clamp(10*regen-9,0.f,1.f);
  const float freezeEnd=s.freeze+std::clamp(freezeTarget-s.freeze,-.125f,.125f);
  const bool holding=freezeEnd>0||s.freeze>0;
  const ReadTap loop(holding?std::clamp(period,3.f,float(mask-2)):3.f);
  float hold=s.freeze,restore=s.returnGain,blockPower=0;
  const float holdStep=(freezeEnd-hold)/kBlock,restoreStep=(gainTarget-restore)/kBlock;

  const unsigned sensor=modes[PhysicalPitch::kPickup];
  const PickupTap coilLeft(blockPickup[0]*.8f),coilRight(blockPickup[2]*.8f);
  const PickupTap coilBack(blockPickup[1]+blockPickup[0]*.2f),coilRightBack(blockPickup[3]+blockPickup[2]*.2f);
  // Threshold follows the incoming wave range for each contact.
  float driveEdge={},foldLimit={},warmLimit={},driveCubic={};
  if(driven){
    const float scale=s.tool==StringTools::Brush?.035f:s.naturalBow?.08f:s.bowed?.8f:1.f;
    driveEdge=scale*(.6f-.48f*s.driveAmount);
    foldLimit=3*driveEdge;warmLimit=1.5f*driveEdge;driveCubic=(4.f/27)/(driveEdge*driveEdge);
  }
  const bool changingCharacter=s.driveCharacter!=s.targetDriveCharacter;
  const float bound = 4.f;
  uint32_t peakBits=0;
  const bool sampling=exciter==Exciter::Sample&&s.samplePulse.length!=0;
  Injection sampleInjection(blockDelay,s.samplePulse.front,s.samplePulse.back);
  if(sampling){s.sampleReader.prepare(SampleExciter::buffer(),s.samplePulse.sampleIndex,s.samplePulse.looping,s.samplePulse.exitAfterWrap);++s.sampleBlocks;}
  const bool movingDrive=driveStep!=0;
  const float nextDirect=directControl(osc);
  float directGain=s.directMix*3.5f*voices[osc].lastAmp*previousNormalization*s.modGain*fade;
  const float directEnd=nextDirect*3.5f*voices[osc].amp*normalization*modGainNext*s.tailFade;
  const float directStep=(directEnd-directGain)/kBlock;
  // No other reader needs intermediate tap positions. Keep the running
  // values local so ring writes cannot force them back to voice memory.
  const unsigned validAtStart=s.pairValid;
  unsigned write=s.write;
  float delay=s.delay;
  float positions[4]={s.pickup[0],s.pickup[1],s.pickup[2],s.pickup[3]};
  // Most strings use few of the features below. The loop is built twice: the
  // short copy leaves out what this block has switched off, so the string's own
  // state stays in registers. Both copies give the same samples.
  const unsigned driveShape=s.targetDriveCharacter%3;
  constexpr float kGlide=1/64.f;
  const bool glides=fabsf(dl)<kGlide&&fabsf(dp0)<kGlide&&fabsf(dp1)<kGlide&&fabsf(dp2)<kGlide&&fabsf(dp3)<kGlide;
  const auto refresh=[&](unsigned i) __attribute__((always_inline)) {return !workspace.denseSamples||(i&7)==0;};
  float slope[4]={};
  const bool fixedContact=contact.mode==3;
  const bool detailed=nonlinear||coupled||feeding||regen>0||restoreStep!=0||holding||sensor||sampling||impacting||
      contact.mode==1||dropSample<kBlock||changingCharacter;
  float lastString=s.contact.lastString;
  bool pressing=s.contact.touching;
  uint32_t contactHits=0;
  const auto samples=[&](auto detail) __attribute__((always_inline)) {
  constexpr bool full=decltype(detail)::value;
  for (unsigned i = 0; i < kBlock; ++i) {
    // A moving read point is placed exactly every eighth sample. Between, its
    // weights glide in straight lines, which no ordinary bend can tell from
    // placing it every sample. A violent slide still does that.
    const bool place=(i&7)==0;
    if (movingDelay) {
      if(!glides){delay+=dl;if(refresh(i))feedback=ReadTap(delay);}
      else if(place){delay=s.delay+dl*float(i+1);feedback=ReadTap(delay);feedback.toward(delay+8*dl,slope,.125f);}
      else for(unsigned k=0;k<4;++k)feedback.c[k]+=slope[k];
    }
    if (pickupMode == 1 || (pickupMode == 2 && movingPickup)) {
      if(!glides){
        positions[0] += dp0; positions[1] += dp1; positions[2] += dp2; positions[3] += dp3;
        if(refresh(i)){front = PickupTap(positions[0]); back = PickupTap(positions[1]); rightFront = PickupTap(positions[2]); rightBack = PickupTap(positions[3]);}
      }else if(place){
        const float n=float(i+1);
        front=PickupTap(s.pickup[0]+dp0*n);back=PickupTap(s.pickup[1]+dp1*n);rightFront=PickupTap(s.pickup[2]+dp2*n);rightBack=PickupTap(s.pickup[3]+dp3*n);
      }else{front.fraction+=dp0;back.fraction+=dp1;rightFront.fraction+=dp2;rightBack.fraction+=dp3;}
    }
    const float incoming = feedback.read(ring, write,mask);
    bridge = incoming + pole*(bridge - incoming);
    const float stage0 = dispersion*bridge + z0;
    z0 = bridge - dispersion*stage0;
    const float stage1 = dispersionB*stage0 + z1;
    z1 = stage0 - dispersionB*stage1;
    float wave = gain*stage1;
    if(full&&nonlinear){
      surface+=surfaceStep;
      // A one-sided yielding bridge adds buzz. Felt damps low-amplitude
      // motion most strongly. Both updates are passive at full travel.
      if(surface>0){
        const float gap=.16f*(1-surface)*(1-surface);
        wave-=1.5f*surface*std::max(0.f,wave-gap);
      }else{
        // The clear wave takes an allpass and the damped one two lowpasses
        // with the same phase, so damping never moves the pitch.
        const float last=felt;
        felt+=feltRate*(wave-felt);
        feltLow+=feltRate*(last-feltLow);
        wave=(last-feltPole*felt)*feltScale;
        const float damping=-surface*std::max(.06f,1.f-6.f*fabsf(wave));
        wave+=damping*(.95f*feltLow-wave);
      }
    }
    if(!full){
      // Touching the string at rest: StringContact::step for a fixed object.
      if(fixedContact){
        contact.clearance+=clearanceStep;
        const float gap=wave-contact.clearance;
        const float force=gap>0?preparedContact.coupling*std::max(0.f,preparedContact.forcePerGap*gap+preparedContact.forcePerDelta*(wave-lastString)):0.f;
        const bool pressed=force>0;
        contactHits+=pressed&&!pressing;pressing=pressed;
        wave-=contact.compliance*force;lastString=wave;
      }
    }else if (contact.mode == 1 || contact.mode == 3) {
      contact.clearance += clearanceStep;
      const auto before=s.contact.collisions;
      wave = StringContact::step<false,false>(s.contact, contact, preparedContact, wave);
      if(s.contact.collisions!=before && !s.contact.impactCooldown && contact.mode!=3) {
        s.contact.impactCooldown=353;
        StringImpact::begin(s.impact,s.material,std::min(1.f,std::abs(s.contact.velocity)*.1f),contact.strength,.05f+.9f*control(MusicalSpi::ExcitationPosition,osc),kRate/s.cachedFrequency,blockDelay*s.cachedFrequency/kRate,false);
        refreshInjections();
      }
    }
    if(touching){
      // Equal and opposite forces remove differential motion at the node.
      const unsigned p=(write-pinFront)&mask,q=(write-pinBack)&mask;
      const float force=(ring[p]-ring[q])*touch*forceScale;
      ring[p]-=force;ring[q]+=force;touch+=touchStep;
    }
    if(full&&coupled){
      // A new or re-enabled string sees silence in unwritten history.
      // Avoid clearing 8 KiB on a note or an envelope crossing zero.
      const unsigned valid=validAtStart+i;
      float v=valid>pairTap.delay?pairTap.read(line,write,(pairSamples-1)):0.f;
      if(movingPair&&valid>oldTap.delay)v+=(oldTap.read(line,write,(pairSamples-1))-v)*(1-float(i+1)/kBlock);
      other+=response*(v-other);
      line[write&(pairSamples-1)]=pairGain*(keep*other+cross*wave);
      wave=keep*wave-cross*other;
      if(couplingStep!=0){
        coupling+=couplingStep;
        cross=.2f*coupling;keep=retention(cross);
      }
    }
    if(driven) {
      // All three shapes are bounded and never increase absolute loop energy.
      float saturated=saturateWave(wave,driveShape,driveEdge,foldLimit,warmLimit,driveCubic);
      if(full&&changingCharacter) {
        const float old=saturateWave(wave,s.driveCharacter%3,driveEdge,foldLimit,warmLimit,driveCubic);
        saturated=old+(float(i+1)/kBlock)*(saturated-old);
      }
      wave+=drive*(saturated-wave);if(movingDrive)drive+=driveStep;
    }
    if(full&&(regen>0||restoreStep!=0)){
      blockPower+=wave*wave;
      restore+=restoreStep;
      wave*=restore;
    }
    if(full&&holding){
      // At full travel recirculate one pitched period in the existing ring.
      hold+=holdStep;
      wave+=hold*(loop.read(ring,write,mask)-wave);
    }
    if (wave > bound || wave < -bound) { wave = std::clamp(wave, -bound, bound); ++s.bounds; }
    ring[write] = wave;
    if(full&&i==dropSample) {
      const float variation=(2*StringImpact::random(s.contact.random)-1)*.08f*s.timingRandomness;
      // Related hits lose energy, with bounded replenishment for sustained play.
      s.chainVelocity=std::clamp(s.chainVelocity*s.marbleMaterial.restitution+.22f+variation,.15f,1.f);
      StringImpact::begin(s.impact,s.marbleMaterial,s.chainVelocity,contact.strength,dropPosition,kRate/s.cachedFrequency,blockDelay*s.cachedFrequency/kRate,false);
      refreshInjections();
      ++s.contact.collisions;
    }
    float partnerForce=0;
    const auto inject=[&](float force,const Injection& injection){
      partnerForce+=force;
      injectWave(ring,write,force*(1-hold),injection,impactBudget,mask);
    };
    if constexpr(bowImage) if(activeBow) {
      // Collocated discrete contact: read and write the same lattice points.
      // Interpolating feedback here adds phase and pulls high-note tuning.
      const unsigned p=(write-bowFront)&mask;
      const unsigned q=(write-bowBack)&mask;
      if constexpr(exciter==Exciter::NaturalBow) {
        // Stick-slip junction every sample; safety room and rosin noise every fourth.
        if((i&3)==0) {
          naturalRoom=std::max(0.f,NaturalBow::kRoomLimit-std::max(std::abs(ring[p]),std::abs(ring[q])));
          if(naturalBlock.rough)NaturalBow::noise(natural);
        }
        const float history=ring[p]-ring[q];
        if(sustained)naturalForce=source.step(s.tool,s.motion,i,history,naturalRoom);
        else if(toolActive)naturalForce=tool.step(s.tool,history,naturalRoom);
        else {
          naturalVb+=naturalBlock.vbStep;naturalRho+=naturalBlock.rhoStep;
          naturalForce=naturalBlock.rough ? NaturalBow::step<true>(natural,history,naturalVb,naturalRho,naturalBlock,naturalRoom)
                                        : NaturalBow::step<false>(natural,history,naturalVb,naturalRho,naturalBlock,naturalRoom);
        }
        partnerForce=naturalForce;
        const float force=full?naturalForce*(1-hold):naturalForce;ring[p]+=force;ring[q]-=force;
      } else {
        // Clean bow: quarter-rate friction, interpolated force; full-rate string feedback.
        s.bowForce+=bowForceStep; s.bowSpeed+=bowSpeedStep;
        if((i&(bowStride-1))==0) {
          const float velocity=ring[p]-ring[q];
          const float room=std::max(0.f,.75f-std::max(std::abs(ring[p]),std::abs(ring[q])));
          const float force=std::clamp(StringBow::step(s.bow,velocity,bowCoefficients,s.bowForce,bowIncrement),-room,room);
          bowDelta=(force-bowSample)*bowShare;
        }
        bowSample+=bowDelta;
        partnerForce=bowSample;
        const float force=full?bowSample*(1-hold):bowSample;ring[p]+=force;ring[q]-=force;
      }
    }
    float sampleDirect=0;
    if(full&&sampling){const float force=impactPulse(s.samplePulse,&s.sampleReader);sampleDirect=s.samplePulse.direct;inject(force,sampleInjection);directGain+=directStep;}
    if(full&&impacting){
      float ringing=s.impact.tail ? StringImpact::ring(s.impact) : 0;
      for(unsigned j=0;j<2;++j) {
        auto& pulse=s.impact.pulses[j];if(!pulse.length)continue;
        float force=impactPulse(pulse);if(pulse.shape==4)sampleDirect+=pulse.direct;
        if(pulse.front==s.impact.front && pulse.back==s.impact.back) { force+=ringing; ringing=0; }
        inject(force,injections[j]);
      }
      if(ringing!=0) inject(ringing,injections[2]);
    }
    if(full&&feeding){
      feed+=feedStep;
      if(partnerForce!=0)injectWave(line,write,partnerForce*feed,pairInjection,impactBudget,pairSamples-1);
    }
    float left = (front.read(ring, write,mask) - back.read(ring, write,mask))*amplitude;
    float right = (rightFront.read(ring, write,mask) - rightBack.read(ring, write,mask))*rightAmplitude;
    if(full&&sampling){const float direct=sampleDirect*directGain;left+=direct*mainLeft;right+=direct*mainRight;mainLeft+=mainLeftStep;mainRight+=mainRightStep;}
    if(full&&sensor==2){
      // Opposed coils. Each original pickup and its offset coil move together.
      left-=.75f*amplitude*(coilLeft.read(ring,write,mask)-coilBack.read(ring,write,mask));
      right-=.75f*rightAmplitude*(coilRight.read(ring,write,mask)-coilRightBack.read(ring,write,mask));
    }
    float side=0;
    if(full&&coupled){
      const float reach=std::min(1.f,5*coupling+feed),companion=other*reach;
      left+=companion*pairLeft;right+=companion*pairRight;
      pairLeft+=pairLeftStep;pairRight+=pairRightStep;
      if(wide){
        side=line[(write-nearTap)&(pairSamples-1)]-line[(write-farTap)&(pairSamples-1)];
        if(movingSides)side+=(line[(write-oldNear)&(pairSamples-1)]-line[(write-oldFar)&(pairSamples-1)]-side)*(1-float(i+1)/kBlock);
        side*=reach*sideGain;sideGain+=sideGainStep;
      }
    }
    if(full&&sensor && sensor!=2){
      left=sense(left,s.sensorLow[0],s.sensorFast[0],sensor);
      right=sense(right,s.sensorLow[1],s.sensorFast[1],sensor);
      if(wide)side=sense(side,s.sensorLow[2],s.sensorFast[2],sensor);
    }
    if(full&&coupled&&(targetAM>0||amStep!=0)){
      am+=amStep;
      const float factor=1+std::clamp(other*am,-1.f,1.f);
      left*=factor;right*=factor;side*=factor;
    }
    const float middle = .5f*(left + right);
    float value = middle + width*(left - middle), rightValue = middle + width*(right - middle);
    if(full&&wide){value+=side*sideLeft;rightValue-=side*sideRight;sideLeft+=sideLeftStep;sideRight+=sideRightStep;}
    value=std::clamp(value,-8.f,8.f);rightValue=std::clamp(rightValue,-8.f,8.f);
    rightOutput[i] = rightValue;
    buffer[i] = value;
    peakBits=std::max(peakBits,std::max(PickupDrive::magnitude(value),PickupDrive::magnitude(rightValue)));
    write = (write + 1) & mask;
    amplitude += ampStep; rightAmplitude += rightAmpStep; width += widthStep; pole += poleStep; gain += gainStep; dispersion += dispersionStep; dispersionB+=stepB;
  }
  };
  if(detailed)samples(std::true_type{});
  else{
    samples(std::false_type{});
    if(fixedContact){
      s.contact.position=contact.clearance;s.contact.velocity=0;
      s.contact.lastString=lastString;s.contact.touching=pressing;s.contact.collisions+=contactHits;
      s.contact.impactCooldown-=std::min<uint32_t>(s.contact.impactCooldown,kBlock);
    }
  }
  if(touching)s.pinHits+=kBlock;
  s.surface=targetSurface;if(targetSurface<0){s.felt=felt;s.feltLow=feltLow;}else s.felt=s.feltLow=ring[(write-1)&mask];s.balance=mixTarget;s.pan=panTarget;s.pairWidth=pairWidth;s.pairPeriod=pairPeriod;
  s.returnGain=gainTarget;s.freeze=freezeEnd;
  s.power+=.12f*(blockPower/kBlock-s.power);
  s.pairAM=targetAM;s.pairFeed=targetFeed;
  const bool pairOn=targetCoupling>0||targetFeed>0;
  s.pairLoss=pairOn?other:0;s.coupling=targetCoupling;s.partnerDelay=pairDelay;
  s.pairValid=pairOn?std::min(pairSamples,s.pairValid+unsigned(kBlock)):0;
  s.write=write;
  s.bridge = bridge; s.allpass[0] = z0; s.allpass[1] = z1;
  if constexpr(exciter==Exciter::NaturalBow) if(naturalBow) {
    natural.last=naturalForce;
    if(sustained){s.bow.force=naturalForce;s.bow.random=source.seed;}
    else if(toolActive)tool.store(s.bow,naturalForce);
    else NaturalBow::store(s.bow,natural);
    s.bowForce=blockBowForce;
    s.bowSpeed=blockBowSpeed;
  }
  // A large pitch jump can scan dozens of history cells per sample.
  // Band-limit that sweep, returning to full bandwidth on the next block.
  if (fabsf(dl)>1.f || s.sweepRate<1) {
    const float rate=std::max(.04f,1.f/std::max(1.f,fabsf(dl)));
    float a=std::min(rate,s.sweepRate);
    const float step=(rate-a)/kBlock;
    s.sweepRate=rate;
    for (unsigned i=0;i<kBlock;i++) {
      buffer[i]=s.sweep[0]+=a*(buffer[i]-s.sweep[0]);
      rightOutput[i]=s.sweep[1]+=a*(rightOutput[i]-s.sweep[1]);
      a+=step;
    }
  }
  s.sweep[0]=buffer[kBlock-1];s.sweep[1]=rightOutput[kBlock-1];
  s.delay = blockDelay; s.pole = blockPole; s.gain = blockGain; s.dispersion = blockDispersion; s.dispersionB=blockB;
  for (unsigned j = 0; j < 4; ++j) s.pickup[j] = blockPickup[j];
  for (unsigned j = 0; j < 2; ++j) s.pickupGain[j] = blockPickupGain[j];
  s.width = blockWidth; s.clearance = endClearance;s.drive=blockDrive;s.driveCharacter=s.targetDriveCharacter;s.preparation=targetTouch;s.driveLevel=driveLevelNext;
  s.directMix=nextDirect;s.modGain=modGainNext;if(s.rampBlocks>1)--s.rampBlocks;
  float peak;memcpy(&peak,&peakBits,sizeof(peak));
  s.outputPeak=peak/std::min(normalization,previousNormalization);
  voices[osc].lastAmp = voices[osc].amp;
  // The string's own peak, before shared headroom attenuation, decides when
  // it has fallen silent: a loud chord cannot prematurely erase a quiet tail.
  return (std::min(8.f,std::max(s.outputPeak,PhysicalModulation::any() && (!s.released || PhysicalModulation::state(osc).stage!=Modulators::State::Done)? .001f:0.f)));
}
// Every kernel image executes at the same SRAM addresses. The linker stores
// one flash image per exciter; only the loaded one may run.
// Inline the arithmetic body into each wrapper, but never inline a wrapper
// into the common hook: that duplicates a kernel outside the reusable slot.
#define HB_PHYSICAL_KERNEL(NAME,EXCITER,SECTION) \
  HB_PHYSICAL_IMAGE(SECTION) __attribute__((noinline)) float NAME(float* buffer, unsigned osc, bool movingPickup, bool movingDelay) { \
    return renderKernel<2,Exciter::EXCITER>(buffer,osc,movingPickup,movingDelay); }
HB_PHYSICAL_KERNEL(renderStrike,Strike,".hb_physical_strike")
HB_PHYSICAL_KERNEL(renderSample,Sample,".hb_physical_sample")
HB_PHYSICAL_KERNEL(renderCleanBow,CleanBow,".hb_physical_clean")
HB_PHYSICAL_KERNEL(renderNaturalBow,NaturalBow,".hb_physical_natural")
#undef HB_PHYSICAL_KERNEL

// Mod Spring for this note, then Pitch. A Pressure spring is the note's own;
// a motion spring is the rack's, shared by every note.
HB_PHYSICAL_HOT __attribute__((noinline)) void updatePitchGesture(unsigned osc){
 auto& s=objects[osc];const auto& w=PhysicalModulation::workspace();
 if(w.springUsed()||RackInputGain::controls.reads(SynthFx::kSpringSource))s.springValue=ModSpring::perNote()?s.spring.advance(ModSpring::shared.config,s.pressure,s.released):ModSpring::shared.state.value;
 else s.springValue=0;
 s.pitchOffset=pitchTarget(osc);
 if(w.pitchRouted())s.rampBlocks=std::max(4u,s.rampBlocks);
}
// Pickup scratch reuse makes room to keep block scheduling in SRAM again.
// Kernel wrappers remain out of line so a kernel is never duplicated here.
HB_PHYSICAL_HOT float renderString(float* buffer, unsigned osc) {
  auto& s = objects[osc];const unsigned mask=ringMask(osc);
  float* const pickup=workspace.pickup[osc<coreSplit?0:1];
  if(s.retiring){memset(buffer,0,kBlock*sizeof(float));memset(pickup,0,kBlock*sizeof(float));return std::max(std::abs(s.lastMixed[0]),std::abs(s.lastMixed[1]));}
  if((s.shedding||workspace.exciterFade)&&s.tailFade==0){
    memset(buffer,0,kBlock*sizeof(float));memset(pickup,0,kBlock*sizeof(float));
    s.outputPeak=0;return 0;
  }
  if(s.released)++s.releaseBlocks;
  // Each render core clears its own new strings. Keep this out of serial
  // note intake, including when several tails are replaced together.
  if(s.unstarted){
    memset(delayRings[osc],0,(mask+1)*sizeof(float));
    s.unstarted=false;
  }
  PressureStep::follow(s.pressure,s.pressureTarget*(1.f/65535),PressureStep::soundStep);
  const float previousKey=s.control.value[Modulation::KeyTracking];
  readTouch(s.control,osc);
  if(previousKey!=s.control.value[Modulation::KeyTracking])s.cachedRevision=revision-1;
  const unsigned qualityInterval=std::max(workspace.denseControls?2u:1u,workspace.quality.interval(s.released));
  const bool gliding=s.glide.left!=0;
  // About 86 Hz, independent of polyphony quality shedding. Delay targets
  // interpolate between updates; no extra per-sample shaper or pitch math.
  const auto& pitchControls=PhysicalModulation::workspace();
  const bool pitchMoving=pitchControls.pitchRouted(),gestureDue=(pitchMoving||pitchControls.springUsed()||RackInputGain::controls.reads(SynthFx::kSpringSource))&&((controlFrame+osc)&3)==0;
  if(gestureDue)updatePitchGesture(osc);
  else if(!pitchMoving)s.pitchOffset=pitchControls.staticPitch;
  const float note = voices[osc].logfreq+s.glide.advance();
  const float log = note+s.pitchOffset;
  const bool edited=s.cachedRevision!=revision||s.released!=s.cachedReleased||voices[osc].velocity!=s.cachedVelocity;
  const bool controlDue=(pitchMoving&&gestureDue)||gliding||qualityInterval==1||edited||((controlFrame+osc)&(qualityInterval-1))==0;
  const float frequency = !controlDue||log == s.cachedRenderLog ? s.cachedFrequency : std::clamp(
      kReferenceHz * exp2f(log), PhysicalModel::kMinimumHz, PhysicalModel::kMaximumHz);
  if(controlDue){s.cachedRenderLog = log;s.noteLog = note;}
  PhysicalModulation::advance(osc,float(kBlock)/kRate,!s.released);
  const auto& source=PhysicalModulation::state(osc);const auto& config=PhysicalModulation::config();
  const bool physicalMod=PhysicalModulation::modulatesTargets();
  const bool immediate=frequency!=s.cachedFrequency||s.cachedRevision!=revision||s.released!=s.cachedReleased||std::abs(s.pressure-s.cachedPressure)>=kPressureImmediate||s.release!=s.cachedRelease||voices[osc].velocity!=s.cachedVelocity;
  const auto& second=PhysicalModulation::secondState(osc);
  const auto& secondConfig=PhysicalModulation::workspace().secondControls;
  const bool fastStage=(source.stage==Modulators::State::Attack&&config.attack<.03f)||(source.stage==Modulators::State::Release&&config.release<.03f)
    ||(PhysicalModulation::workspace().secondActive()&&((second.stage==Modulators::State::Attack&&secondConfig.attack<.03f)
       ||(second.stage==Modulators::State::Release&&secondConfig.release<.03f)));
  const unsigned interval=(config.rate>6||(PhysicalModulation::workspace().secondActive()&&secondConfig.rate>6))?2:4;
  // Note-on already resolved physical targets. Under dense texture load,
  // keep those values for its first block instead of immediately recomputing
  // the same object for the newly advanced source. Gain sources remain live.
  const bool freshSample=workspace.denseSamples&&s.samplePulse.length&&s.samplePulse.age==0;
  if(physicalMod&&controlDue&&!freshSample&&(immediate||fastStage||((controlFrame+osc)&(interval-1))==0)){
    s.rampBlocks=immediate||fastStage?1:interval;
    readGenerators(s.control,osc);
  }
  // Damping changes the compensated delay and excitation/pickup geometry.
  // Spread a release across 35 ms rather than one audio block.
  if(immediate)s.rampBlocks=1;
  if(s.released && s.releaseBlocks<=12)s.rampBlocks=13-s.releaseBlocks;
  if((pitchControls.parameterSources&PhysicalModulation::kControllers)&&controlDue&&((controlFrame+osc)&1)==0){readControllers(s.control);s.rampBlocks=std::max(2u,s.rampBlocks);}
  if(pitchMoving&&!gliding)s.rampBlocks=std::max(4u,s.rampBlocks);
  if(controlDue){if(qualityInterval>1&&!edited)s.rampBlocks=std::max(qualityInterval,s.rampBlocks);targets(osc, frequency);}
  if(s.delay>float(mask-3)){
    s.delay=s.targetDelay;for(unsigned j=0;j<4;++j)s.pickup[j]=s.targetPickup[j];
    s.replacing=true;for(unsigned ch=0;ch<2;++ch){s.replacementFrom[ch]=s.lastMixed[ch];s.replacementStep[ch]=s.lastStep[ch];}
  }
  const float irregularity=control(MusicalSpi::Irregularity,osc);
  if(irregularity>0){
    ++s.wanderBlocks;
    if(!s.wanderCountdown){s.wanderTarget=(2*StringImpact::random(s.wanderRandom)-1)*.03f*irregularity*irregularity*irregularity;s.wanderCountdown=24+(osc*3)%16;}
    else --s.wanderCountdown;
    s.wander+=.025f*(s.wanderTarget-s.wander);
  }else{s.wanderTarget=0;s.wander*=.9f;if(std::abs(s.wander)<1e-7f)s.wander=0;}
  const bool movingDelay = fabsf(std::clamp(s.targetDelay*(1+(s.bowed?0:s.wander)),4.f,float(mask-3)) - s.delay) > .00001f;
  const bool movingPickup = fabsf(s.targetPickup[0] - s.pickup[0]) > .00001f || fabsf(s.targetPickup[1] - s.pickup[1]) > .00001f || fabsf(s.targetPickup[2] - s.pickup[2]) > .00001f || fabsf(s.targetPickup[3] - s.pickup[3]) > .00001f;
  const bool moving=movingDelay||movingPickup;
  // Call only the resident image. Its exciter matches the patch except while a
  // replacement fades out, when the old image simply omits the new exciter.
#define HB_RUN(NAME) NAME(buffer,osc,moving,movingDelay)
  const auto image=Exciter(workspace.exciter);
  if(image==Exciter::NaturalBow) return HB_RUN(renderNaturalBow);
  if(image==Exciter::CleanBow) return HB_RUN(renderCleanBow);
  if(image==Exciter::Sample) return HB_RUN(renderSample);
  return HB_RUN(renderStrike);
#undef HB_RUN

}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
}
namespace PhysicalModel {
void mono(bool enabled){workspace.mono=enabled;}
float glideOffset(unsigned osc){return osc<kObjects?objects[osc].glide.offset:0;}
void retune(unsigned osc,float fromLog,float toLog,unsigned ms){if(osc<kObjects&&ms)MonoSynth::retune(objects[osc].glide,fromLog,toLog,std::max(ms,6u),float(kBlock)/kRate);}
void glide(unsigned osc,float fromLog,float toLog,MonoSynth::Config config,bool fresh){if(osc>=kObjects)return;if(!fresh&&config.glideMs<6)config.glideMs=6;objects[osc].glide.start(fromLog,toLog,config,float(kBlock)/kRate);objects[osc].seedGlide=fresh;}
bool begin(unsigned split) {
  EngineMemory::construct<Workspace, 0, EngineMemory::kPhysicalBytes>(); coreSplit = split; workspace.exciter=uint8_t(Exciter::Strike);
  return init();
}
void end() { deinit(); }
void effectsBusy(bool busy){if(busyEffects!=busy)++revision;busyEffects=busy;}
bool renderTime(uint32_t us){workspace.previousRenderUs=us;return workspace.quality.tier!=0;}
unsigned qualityTier(){return workspace.quality.tier;}
uint32_t shedTails(){return workspace.shedCount;}
HB_PHYSICAL_HOT unsigned beginBlock() {
  ++controlFrame; // Read-only on both audio cores throughout this render block.
  for(unsigned i=0;i<kObjects;++i)if(objects[i].retiring==2){voices[i].audible=false;objects[i].retiring=0;objects[i].samplePulse.length=0;objects[i].outputPeak=0;}
  float energy=0; unsigned activeVoices=0,audible=0,samples=0,osc=0;
  // Count the slots the workers will visit, including quiet attacks and
  // tails. The quality and normalization decisions still use output peaks.
  for(auto& s:objects){
    const bool active=voices[osc++].audible;
    activeVoices+=active;
    if(!active)s.outputPeak=0;
    energy+=s.outputPeak*s.outputPeak;
    audible+=s.outputPeak>0;
    samples+=s.samplePulse.length!=0 && active;
  }
  denseBow=busyEffects && audible>=7;
  workspace.denseControls=busyEffects&&audible>=6;
  // Long textures add continuous excitation work. Stagger expensive physical
  // coefficients at 172 Hz only under dense FX load; notes and source/direct
  // gain updates still run each block, with interpolated physical targets.
  workspace.quality.update(std::max(audible,samples),busyEffects&&SampleExciter::buffer().enabled,workspace.previousRenderUs);
  workspace.denseSamples=workspace.quality.tier!=0;
  if(workspace.quality.shedTail()){
    State* oldest=nullptr;bool fading=false;
    for(auto& s:objects){const bool active=voices[&s-objects].audible;fading|=active&&s.shedding&&s.tailFade>0;if(active&&s.released&&!s.shedding&&s.outputPeak<.08f&&s.releaseBlocks>16&&(!oldest||s.releaseBlocks>oldest->releaseBlocks))oldest=&s;}
    if(oldest&&!fading){oldest->shedding=true;++workspace.shedCount;workspace.quality.hotBlocks=0;}
  }
  // No upward normalization of quiet notes. Independent voice energy predicts
  // chord headroom; the linked limiter catches coherent peaks and new attacks.
  // Independent strings rarely peak coherently. The old sum-of-peaks ceiling
  // ducked existing voices at every new onset. Reserve only for dense energy;
  // ~115 ms attack / ~480 ms recovery, with no gain lift for quiet notes.
  const float target=audible>1 ? 1/std::sqrt(std::max(1.f,energy/.5f)) : 1;
  previousNormalization=normalization;
  normalization+=(target-normalization)*(target<normalization ? .025f : .006f);
  return activeVoices;
}
float normalizationGain() { return normalization; }
// The exciter the committed patch needs: parameter 21 (discrete, never
// modulated) chooses a bow, otherwise an enabled, loaded sample or Strike.
EngineMemory::PhysicalExciter neededExciter() {
  const float mode=parameters[MusicalSpi::ExcitationMode];
  if(mode>.5f) return mode<.75f ? Exciter::NaturalBow : Exciter::CleanBow;
  const auto& sample=SampleExciter::buffer();
  return sample.enabled&&sample.length ? Exciter::Sample : Exciter::Strike;
}
EngineMemory::PhysicalExciter exciter() { return Exciter(workspace.exciter); }
bool exciterDue(bool audible,bool now) {
  if(staging) return false;
  if(now && (workspace.exciterFade || neededExciter()!=exciter())) return true;
  if(workspace.exciterFade) {
    // Fade sounding voices for about 35 ms before replacing their code.
    if(--workspace.exciterFade && audible) return false;
    workspace.exciterFade=0; return true;
  }
  if(neededExciter()==exciter()) return false;
  if(!audible) return true;
  workspace.exciterFade=12; return false;
}
void loadExciter() {
  workspace.exciterFade=0;workspace.exciter=uint8_t(neededExciter());
  EngineMemory::loadPhysicalKernel(exciter());++::exciterLoads;
}
uint32_t exciterLoads() { return ::exciterLoads; }
void panic() {
  PhysicalModulation::panic();
  normalization=previousNormalization=1;
  for(auto& s:objects){s.outputPeak=0;s.replacing=false;s.lastMixed[0]=s.lastMixed[1]=s.lastStep[0]=s.lastStep[1]=0;}
  staging = false;
  // Every string is already off. Each note clears its own delay before reuse; clearing the whole ring bank here only stalls note intake.
  for (auto& s : objects) { s.bridge = 0; s.allpass[0] = s.allpass[1] = 0; const auto collisions = s.contact.collisions, sampleBlocks = s.sampleBlocks; s.contact = {}; s.contact.collisions = collisions;s.sampleBlocks=sampleBlocks; s.contact.position = s.clearance; s.impact = {}; s.bow = {}; s.bowForce=0; }
}
HB_PHYSICAL_HOT void reuseVoice(unsigned osc) {
  if (osc >= kObjects) return;
  auto& s=objects[osc];
  // Called between render jobs, before the new note starts. Capture the
  // actual panned contribution, including any previous replacement transition.
  s.replacing=voices[osc].audible;
  for(unsigned channel=0;channel<2;++channel){s.replacementFrom[channel]=s.lastMixed[channel];s.replacementStep[channel]=s.lastStep[channel];}
}
void stealFade(unsigned osc,unsigned frames){if(osc<kObjects)objects[osc].stealFade.begin(frames);}
bool stealFinished(unsigned osc){return osc>=kObjects||objects[osc].stealFade.finished();}
float voiceLevel(unsigned osc){return osc<kObjects?objects[osc].outputPeak:0.f;}
// Strikes and samples sound at once; a bow builds over tens of milliseconds.
float attackSeconds(){const auto e=neededExciter();return e==EngineMemory::PhysicalExciter::CleanBow||e==EngineMemory::PhysicalExciter::NaturalBow?.05f:0.f;}
void retireVoice(unsigned osc){if(osc>=kObjects)return;reuseVoice(osc);objects[osc].retiring=1;}
namespace {
void copyHistory(void* dest,unsigned destMask,const void* src,unsigned srcMask,unsigned write,unsigned count){
 // Copy chronological spans up to either ring's next wrap.
 unsigned pos=write-count;
 while(count){
  const unsigned to=pos&destMask,from=pos&srcMask;
  const unsigned n=std::min(count,std::min(destMask-to,srcMask-from)+1);
  memcpy(static_cast<float*>(dest)+to,static_cast<const float*>(src)+from,n*sizeof(float));
  pos+=n;count-=n;
 }
}
}
void bassVoice(int osc,bool fresh){
 if(osc<0||unsigned(osc)>=kObjects||osc==bassOwner||!bassRing)return;
 if(bassOwner>=0){
  const unsigned old=bassOwner,write=objects[old].write;
  if(voices[old].audible&&!objects[old].retiring){
   copyHistory(smallRings[old],mask,bassRing,kBassDelaySamples-1,write,kDelaySamples);
   objects[old].cachedRevision=~revision;
  }
  objects[old].write &= mask;delayRings[old]=smallRings[old];
 }
 if(!fresh){
  memset(bassRing,0,kBassDelaySamples*sizeof(float));
  copyHistory(bassRing,kBassDelaySamples-1,smallRings[osc],mask,objects[osc].write,kDelaySamples);
  reuseVoice(osc);objects[osc].cachedRevision=~revision;
 }
 delayRings[osc]=bassRing;bassOwner=osc;++bassLoans;
}
int bassVoice(){return bassOwner;}
uint32_t bassTransfers(){return bassLoans;}
float pitchOffset(unsigned osc){return osc<kObjects?objects[osc].pitchOffset:0;}
float springValue(unsigned osc){return osc<kObjects?objects[osc].springValue:0;}
void pressure(unsigned osc, uint16_t value, bool landing) {
  if (osc >= kObjects) return;
  auto& s = objects[osc]; s.pressureTarget = value;
  // A later part of the landing skips the step ramp, as its first value does.
  if (!s.pressureFresh) { if (landing) s.pressure = float(value) / 65535; return; }
  // A landing that arrives with its note-on, before the first block: the note
  // starts there instead of ramping to it across that block.
  if (s.unstarted && value) { s.pressure = float(value) / 65535; s.startOver = true; startString(osc); s.startOver = false; s.pressureTarget = value; return; }
  s.pressure = float(value) / 65535; s.pressureFresh = !value;  // The zero sent with a note-on is not its landing.
}
void releaseVelocity(unsigned osc, uint8_t velocity) { if (osc < kObjects) { objects[osc].release = float(velocity) / 127; objects[osc].pressure = objects[osc].pressureTarget = 0; objects[osc].pressureFresh = false; } }

void modSetting(unsigned id,uint16_t value){
 if(!MusicalSpi::validModSetting(id,value))return;
 PhysicalModulation::setting(id,value);
 if(!staging){++revision;if(id==PhysicalPitch::kPartner)settleControls();}
}
void connect(unsigned id,unsigned source,int32_t word){
 if(!MusicalSpi::validPhysicalRoute(id,source,word))return;
 PhysicalModulation::connect(id,source,word);if(!staging)++revision;
}
void controller(float joystick,float expression){workspace.joystick=joystick;workspace.expression=expression;}
void motion(float x,float y){if(x!=tilt[0]||y!=tilt[1]){tilt[0]=x;tilt[1]=y;if(PhysicalModulation::workspace().parameterSources&PhysicalModulation::kTilts)++revision;}}
void parameter(unsigned id, float value) { if (id < MusicalSpi::kPhysicalParameters) { (staging ? staged : parameters)[id] = value; if (!staging) { ++revision; settleControls(); } } }
void resetControls(){
 PhysicalModulation::reset();
 for(unsigned p=0;p<MusicalSpi::kPhysicalParameters;++p)parameters[p]=float(MusicalSpi::kPhysicalDefaults[p])/65535;
 workspace.mono=false;staging=false;++revision;settleControls();
}
void beginPreset() { PhysicalModulation::begin(); memcpy(staged, parameters, sizeof(staged)); staging = true; }
void commitPreset() {
  if (staging) { PhysicalModulation::commit(); memcpy(parameters, staged, sizeof(parameters)); ++revision; settleControls(); }
  staging = false;
}
bool presetStaging() { return staging; }
float outputLevel() { return parameters[MusicalSpi::OutputLevel]; }
namespace {
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O3")
#endif
inline float attackLevel(uint32_t frames){
  return frames>=kAttackFrames?1.f:kEnvelopeReach*(1-std::exp(-kEnvelopeRate*float(frames)/float(kAttackFrames)));
}
inline float releaseLevel(const HostVoice& v,uint32_t frames,float term){
  return frames>=v.releaseFrames?0.f:std::max(0.f,v.releaseFrom*(1-kEnvelopeReach*(1-term)));
}
// Below about -59 dB the string is switched off, not left to idle.
inline float audibleLevel(float level){return level<=kQuietest?0.f:level;}
// This block's pitch and the level it ramps to.
HB_PHYSICAL_HOT void hold(unsigned osc){
  auto& v=voices[osc];
  const float target=v.pitch+workspace.bend;
  v.logfreq=target+kPitchSmoothing*(v.lastLogfreq-target);v.lastLogfreq=v.logfreq;
  float start,end;
  if(v.held){
    const uint32_t frames=workspace.clock-v.since;
    start=frames<kAttackFrames?attackLevel(frames+1):1.f;end=v.envelope=frames+kBlock<kAttackFrames?attackLevel(frames+kBlock):1.f;
  }else{
    const uint32_t frames=workspace.clock-v.since;
    start=releaseLevel(v,frames,v.releaseTerm);v.releaseTerm*=v.releaseStep;end=releaseLevel(v,frames+kBlock,v.releaseTerm);
  }
  if(v.lastAmp==0)v.lastAmp=audibleLevel(workspace.level*start);
  v.amp=audibleLevel(workspace.level*end);
}
// The two pickups are a stereo source and pan is a balance between them, at
// constant power, so the allocator's alternating placement needs no second
// resonator. The rack's input gain rides the same ramp.
HB_PHYSICAL_PART("output") void mixString(unsigned osc,const float* left,unsigned core){
  auto& state=objects[osc];
  const float* right=workspace.pickup[core];float* output=workspace.bus[core];
  float next=RackInputGain::controls.unmodulated;
  if(RackInputGain::controls.used){Modulation::Sources in;readAll(in,osc);next=PhysicalModulation::workspace().inputMask?PhysicalModulation::inputGain(in):RackInputGain::controls.gain(in);}
  const float start=state.panStart,end=state.panEnd;
  float gainL=std::sqrt(1-start)*state.rackInputGain,gainR=std::sqrt(start)*state.rackInputGain;
  const float stepL=(std::sqrt(1-end)*next-gainL)*(1.f/kBlock),stepR=(std::sqrt(end)*next-gainR)*(1.f/kBlock);
  state.rackInputGain=next;
  const bool fading=state.stealFade.active(),replacing=state.replacing;
  // Only the last two post-fade samples seed a replacement. Keep them
  // local and calculate the outgoing slope once per block.
  static_assert(kBlock>=2);
  float prevL=0,prevR=0,lastL=0,lastR=0;
  unsigned i=0;
  if(!fading&&!replacing){
    // The steady path needs no history until the last two samples.
    for(;i<kBlock-2;++i){
      const float l=gainL*left[i],r=gainR*right[i];
      output[i]+=l;output[kBlock+i]+=r;
      gainL+=stepL;gainR+=stepR;
    }
  }
  for(;i<unsigned(kBlock);++i){
    float l=gainL*left[i],r=gainR*right[i];
    if(fading){const float g=state.stealFade.gain(i);l*=g;r*=g;}
    if(replacing){
      // Smoothstep has zero slope at both ends. The old output fades only for
      // this one block; no duplicate physics, delay pool or ongoing DC tail.
      // It keeps moving as it was, slowing to a stop, so neither its level nor
      // its direction breaks off.
      const float t=float(i+1)*(1.f/kBlock),coast=float(i+1)*(1-t)*(1-t),blend=t*t*(3-2*t);
      const float oldL=state.replacementFrom[0]+state.replacementStep[0]*coast,oldR=state.replacementFrom[1]+state.replacementStep[1]*coast;
      l=oldL+blend*(l-oldL);r=oldR+blend*(r-oldR);
    }
    prevL=lastL;prevR=lastR;lastL=l;lastR=r;
    output[i]+=l;output[kBlock+i]+=r;
    gainL+=stepL;gainR+=stepR;
  }
  state.lastStep[0]=lastL-prevL;state.lastStep[1]=lastR-prevR;
  state.lastMixed[0]=lastL;state.lastMixed[1]=lastR;
  state.stealFade.advance(kBlock);
  state.replacing=false;if(state.retiring)state.retiring=2;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
}
HB_PHYSICAL_HOT void noteOn(unsigned osc,float velocity){
  if(osc>=kObjects)return;
  auto& v=voices[osc];v.velocity=velocity;v.held=true;v.since=workspace.clock;
  startString(osc);v.audible=true;
}
void noteOff(unsigned osc){releaseString(osc);}
void pitch(unsigned osc,float log){if(osc<kObjects)voices[osc].pitch=log;}
void velocity(unsigned osc,float value){if(osc<kObjects)voices[osc].velocity=value;}
void pan(unsigned osc,float value){if(osc<kObjects)voices[osc].pan=std::clamp(value,0.f,1.f);}
void bend(float octaves){workspace.bend=octaves;}
void level(float amplitude){workspace.level=amplitude;}
bool audible(unsigned osc){return osc<kObjects&&voices[osc].audible;}
bool anyAudible(){for(const auto& v:voices)if(v.audible)return true;return false;}
void silence(){for(auto& v:voices){v.audible=v.held=false;v.amp=v.lastAmp=v.envelope=0;}}
Voice voice(unsigned osc){const auto& v=voices[osc<kObjects?osc:0];return {v.velocity,v.pitch,v.logfreq,v.amp,v.since,v.releaseFrames,v.held,v.audible};}
// A captive bead follows the stronger pickup. Radiate each impact into
// the output, never back into the delay, so it cannot re-excite a quiet note.
HB_PHYSICAL_HOT __attribute__((noinline)) void rattle(State& s,float* l,float* r){
  auto& bead=s.contact;
  const auto& c=s.contactCoefficients;
  // Track the mass at 11 kHz, but let its short metallic ring run at
  // sample rate. A block peak makes glancing hits audible without a
  // velocity floor that would keep rattling after the string dies.
  const StringContact::Prepared p(c,4.f/kRate);
  const float mass=s.cachedMass;
  const float angle=.22f+.39f*(1-mass)+.18f*s.cachedContactHardness;
  const float decay=.995f-.022f*s.cachedContactDamping;
  const float a=decay*std::cos(angle),b=decay*std::sin(angle);
  const float hit=std::min(.42f,s.outputPeak*normalization)*c.strength*(.86f+.68f*mass);
  float x=bead.impact,y=bead.ringY;
  for(unsigned i=0;i<kBlock;++i){
    if((i&3)==0){
      const float wave=std::max(std::abs(l[i]),std::abs(r[i]));
      const auto before=bead.collisions;
      StringContact::step<false,false>(bead,c,p,wave);
      if(before!=bead.collisions&&!bead.impactCooldown){
        bead.impactCooldown=unsigned(24+42*mass);
        x=std::min(.32f,x+hit);
      }
    }
    const float next=a*x-b*y;
    y=b*x+a*y;x=next;
    l[i]+=y;r[i]+=y;
  }
  bead.impact=x;bead.ringY=y;
}
HB_PHYSICAL_HOT void render(unsigned first,unsigned last,unsigned core){
  float* const bus=workspace.bus[core];float* const mono=workspace.left[core];
  memset(bus,0,sizeof(workspace.bus[core]));
  for(unsigned osc=first;osc<last&&osc<kObjects;++osc){
    auto& v=voices[osc];if(!v.audible)continue;
    // Every render path writes both scratch channels, including silent fades.
    hold(osc);
    const float peak=renderString(mono,osc);
    auto& s=objects[osc];
    if(s.contactCoefficients.mode==2 && !s.retiring)
      rattle(s,mono,workspace.pickup[core]);
    const float amount=s.driveCharacter>=6?s.driveAmount:0.f;
    if(amount>0||s.pickupDrive.mix>0)
      PickupDrive::process<kBlock>(s.pickupDrive,mono,workspace.pickup[core],s.driveCharacter,amount);
    // A released string that has died away stops here; its last block still mixes.
    if(!v.held&&peak<kSilence){v.audible=false;v.amp=v.lastAmp=v.envelope=0;}
    mixString(osc,mono,core);
  }
}
#ifdef HEXBOARD_HOST_TEST
float sixthForTest(float x){return sixth(x);}
void renderForTest(unsigned osc){const unsigned core=osc<coreSplit?0:1;hold(osc);renderString(workspace.left[core],osc);}
const float* mixForTest(unsigned osc,const float* left){const unsigned core=osc<coreSplit?0:1;memset(workspace.bus[core],0,sizeof(workspace.bus[core]));mixString(osc,left,core);return workspace.bus[core];}
#endif
HB_PHYSICAL_PART("output") float* mix(){
  float* const bus=workspace.bus[0];const float* other=workspace.bus[1];
  for(unsigned i=0;i<2u*kBlock;++i)bus[i]+=other[i];
  workspace.clock+=kBlock;
  return bus;
}
uint32_t collisions() { uint32_t count = 0; for (const auto& s : objects) count += s.contact.collisions; return count; }
uint32_t pinHits(){uint32_t total=0;for(const auto& s:objects)total+=s.pinHits;return total;}
uint32_t wanderBlocks(){uint32_t total=0;for(const auto& s:objects)total+=s.wanderBlocks;return total;}
uint32_t memoryBytes() { return delayRings[0] ? (2*kObjects*kDelaySamples+kBassDelaySamples)*sizeof(float) : 0; }
unsigned delayAllocations(){return delayRings[0]?kObjects+(delayPool?1:kObjects+1):0;}
uint32_t sampleBlocks() { uint32_t count=0;for(const auto& s:objects)count+=s.sampleBlocks;return count;}
uint32_t boundedSamples() { uint32_t count = 0; for (const auto& s : objects) count += s.bounds; return count; }
}

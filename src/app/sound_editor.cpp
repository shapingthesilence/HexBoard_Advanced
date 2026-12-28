#include "sound_editor.h"
#include "menu_where.h"
#include "hex_choice.h"
#include "../synth/physical_words.h"
#include <math.h>
#include <string.h>
#include <algorithm>
#include <memory>
#include <new>

namespace SoundEditor {
namespace {
using MenuDisplay::Art;using MenuDisplay::Scene;using MenuDisplay::Section;
namespace W=WavetableSynth;
namespace BW=PhysicalWords;namespace PP=PhysicalPitch;namespace PM=PhysicalMatrix;
constexpr unsigned kMod1=W::kParameters,kMod2=W::kParameters+W::kModSettings,kRouteWords=W::kEdits;
constexpr uint16_t kWhite=0xffff,kSoft=0xbdf7,kGray=0x8410,kDim=0x4a69,kDark=0x2104,kRose=0xfbf9,kLilac=0xc45f;
// Rounding without a library call: this runs for every point of every picture.
constexpr int nearest(float v){return int(v+(v<0?-.5f:.5f));}
constexpr uint16_t scale(uint16_t c,unsigned level){return uint16_t(((c>>11)*level>>8)<<11|(((c>>5)&63)*level>>8)<<5|((c&31)*level>>8));}

// ---- Controls -------------------------------------------------------------
// Pick: an installed table (id 1), an attack (id 2) or SkyBow's exciter (id 3), chosen on its own list page.
// Preset: named settings of two controls at once. Part: the switch of one of SkyBow's parts.
// Order: the place in the rack of the effect whose page is open.
enum Kind : uint8_t { Cont, Choice, Switch, Ratio, Link, Raw, EffectOn, Pick, Preset, Part, Order };
// P: a LunaWave patch word. M1, M2: an envelope and LFO bank, in either synth.
// F: the rack. B: a SkyBow control by its target (PhysicalWords), 0..65535. BX: a SkyBow selector.
enum Space : uint8_t { P, M1, M2, F, None, B, BX };
enum Format : uint8_t { fPct, fFade, fAttackGain, fPosition, fSpread, fHarmonics, fDetune, fBeat, fOffset, fFine, fHz, fQ, fFilterDb, fTime, fLevel, fDegrees,
  fDrive, fTune, fRing, fBodyDb, fAttackPitch, fStereo, fWarp, fRate, fSmooth, fDistDrive, fDistOut, fRoomTime, fRoomSize, fBpm, fChorusHz,
  fTimes, fEqDb, fBellHz, fLowHz, fHighHz, fBits, fCrushHz, fGain, fBend, fDelayTime, fDelayTone, fDelayPingPong, fDelayOffset, fDelaySkew,
  fAlong, fStringRing, fStringRelease, fHold, fVolume, fFine200, fBalance, fPan, fTouchPos, fSurface, fMarbles, fSpread90, fBodyMix, fBodyTune, fBodyMorph, fBodyDecay };
struct Control { const char* name; const char* brief; uint8_t kind,space,id,format; const char* const* names; uint8_t count; };
const char* const kWarps[]={"Off","Bend +","Bend -","Bend +/-","Mirror","PWM","Sync","Custom"};
const char* const kVoices[]={"1","2","3","4","5","6","7"};
const char* const kUnisonModes[]={"Cents","Beats"};
const char* const kPhases[]={"Random","Reset","Spread"};
const char* const kOsc2Shapes[]={"Sine","Triangle","Saw","Square","Noise","Wavetable"};
const char* const kSubShapes[]={"Sine","Triangle","Square","Saw"};
const char* const kAttacks[]={"Click","Tonal pop","Air puff"};
const char* const kKeyTracking[]={"Off","On"};
const char* const kDirections[]={"Forward","Reverse"};
const char* const kFilters[]={"Low-pass","Band-pass","High-pass","Notch","Bell","Hollow LP","High shelf","Low shelf"};
const char* const kDrives[]={"Off","Soft","Hard","Fold","Custom"};
const char* const kBodies[]={"Off","Bell","Wood","Custom"};
const char* const kBodyMoves[]={"Sweep","Snapped","Crossfade","Levels"};
const char* const kLfoShapes[]={"Sine","Triangle","Rise","Fall","Square","Random"};
const char* const kRestarts[]={"Free","Each note"};
const char* const kCharacters[]={"Warm","Clip","Fold","Diode","Crush"};
const char* const kRackFilters[]={"Low-pass","Band-pass","High-pass"};
const char* const kEnsembles[]={"Duo","Quad"};
const char* const kDelayLengths[SynthFx::kDelayDivisions]={"1/32","1/16 trip","1/16","1/8 trip","1/16 dot","1/8","1/4 trip","1/8 dot","1/4","1/2 trip","1/4 dot","1/2","1 bar"};
const char* const kContactModes[]={"Rattle","Mute","Marbles"};
const char* const kContactStarts[]={"Note on","Note off"};
const char* const kPickups[]={"Standard","Bright","Twin coil","Magnetic"};
const char* const kDrivePlaces[]={"Bridge","Pickup"};
const char* const kDriveShapes[]={"Warm","Edge","Fold","Bias","Octave","Fuzz"};
const char* const kBodyBanks[]={"Wood","Ceramic","Glass","Symp D+A","Symp Scale","Symp Choir","Custom"};
const char* const kBodyShort[]={"Wood","Ceramic","Glass","D+A","Scale","Choir"};
// Exciters, in Sync's order. Sample plays a recording imported in Sync, so it
// is offered only while one is on the board.
constexpr unsigned kExciters=13,kSampleExciter=kExciters;
const char* const kExciterNames[kExciters+1]={"Strike","Pluck","Felt hammer","Double strike","Scrape","Plectrum","Brush","Tremolo","Reed","Jet","E-bow","Natural bow","Clean bow","Sample"};
// Pages a row can open.
enum PageId : uint8_t { Hex, Wave, Unison, Pitch, Mixer, Osc2, Sub, Attack, Filter, Drive, Body, Amp, Motion, Env1, Lfo1, Env2, Lfo2, Routes,
  Fx, FxDist, FxReverb, FxSteps, FxChorus, FxFilter, FxEnsemble, FxEq, FxCrusher, FxDelay, ControlMotion, Learn, Sound,
  Connection, Modifier, ModSource, Picker,
  BowExciter, BowString, BowPitch, BowPartner, BowTouch, BowContact, BowPickups, BowDrive, BowBody, BowRing, PageCount };
#define MOD_ENV(n,space) \
  X(E##n##A,"Attack","Attack",Cont,space,0,fTime,nullptr,0) X(E##n##D,"Decay","Decay",Cont,space,1,fTime,nullptr,0) \
  X(E##n##S,"Sustain","Sustain",Cont,space,2,fPct,nullptr,0) X(E##n##R,"Release","Release",Cont,space,3,fTime,nullptr,0) \
  X(E##n##Delay,"Delay","Delay",Cont,space,4,fTime,nullptr,0) X(E##n##Hold,"Hold","Hold",Cont,space,5,fTime,nullptr,0) \
  X(E##n##Loop,"Loop","Loop",Switch,space,7,fPct,nullptr,0) \
  X(E##n##Ac,"Curve","Curve",Cont,space,6,fBend,nullptr,0) X(E##n##Dc,"Curve","Curve",Cont,space,16,fBend,nullptr,0) X(E##n##Rc,"Curve","Curve",Cont,space,17,fBend,nullptr,0)
#define MOD_LFO(n,space) \
  X(L##n##Shape,"Shape","Shape",Choice,space,9,fPct,kLfoShapes,6) X(L##n##Rate,"Rate","Rate",Cont,space,8,fRate,nullptr,0) \
  X(L##n##Fade,"Fade in","Fade in",Cont,space,13,fTime,nullptr,0) X(L##n##Delay,"Delay","Delay",Cont,space,12,fTime,nullptr,0) \
  X(L##n##Restart,"Restart","Restart",Choice,space,10,fPct,kRestarts,2) X(L##n##Phase,"Start phase","Phase",Cont,space,11,fDegrees,nullptr,0) \
  X(L##n##Positive,"Positive only","Positive",Switch,space,14,fPct,nullptr,0) X(L##n##Smooth,"Smooth","Smooth",Cont,space,15,fSmooth,nullptr,0)
// SkyBow's controls. A B control's id is its target; a selector's and a part's are in sound_editor_skybow.h.
#define BOW_CONTROLS(X) \
  X(SExciter,"Exciter","",Pick,None,3,fPct,nullptr,0) X(SStriker,"Striker","",Preset,BX,0,fPct,nullptr,0) \
  X(SHardness,"Hardness","Hardness",Cont,B,MusicalSpi::Hardness,fPct,nullptr,0) X(SStrikerRes,"Resonance","Striker res",Cont,B,MusicalSpi::StrikerResonance,fPct,nullptr,0) \
  X(SBowSpeed,"Bow speed","Bow speed",Cont,B,MusicalSpi::BowSpeed,fPct,nullptr,0) X(SBowForce,"Bow force","Bow force",Cont,B,MusicalSpi::BowForce,fPct,nullptr,0) \
  X(STexture,"Irregularity","Irregular",Cont,B,MusicalSpi::Irregularity,fPct,nullptr,0) X(SDirect,"Direct","Direct",Cont,B,MusicalSpi::SampleDirect,fPct,nullptr,0) \
  X(SPosition,"Position","Exciter pos",Cont,B,MusicalSpi::ExcitationPosition,fAlong,nullptr,0) \
  X(SMaterial,"Material","",Preset,BX,1,fPct,nullptr,0) X(SStiffness,"Stiffness","Stiffness",Cont,B,MusicalSpi::Stiffness,fPct,nullptr,0) \
  X(SLoss,"Loss","Loss",Cont,B,MusicalSpi::Loss,fPct,nullptr,0) X(SContour,"Contour","Contour",Cont,B,BW::Contour,fPct,nullptr,0) \
  X(SToPitch,"Pitch","",Link,None,BowPitch,fPct,nullptr,0) X(SToPartner,"Partner","",Link,None,BowPartner,fPct,nullptr,0) \
  X(SToTouch,"Touch","",Link,None,BowTouch,fPct,nullptr,0) X(SToContact,"Contact","",Link,None,BowContact,fPct,nullptr,0) \
  X(SOffset,"Offset","Offset",Cont,B,BW::Coarse,fOffset,nullptr,0) X(SFine,"Fine","Fine",Cont,B,BW::Pitch,fFine200,nullptr,0) \
  X(SPartnerOn,"On","",Part,BX,0,fPct,nullptr,0) X(SRatio,"Ratio","",Ratio,BX,8,fPct,nullptr,0) \
  X(SFollow,"Follow String","",Switch,BX,6,fPct,nullptr,0) X(SSolo,"Solo","",Switch,BX,7,fPct,nullptr,0) \
  X(SPairOffset,"Offset","Pair offset",Cont,B,BW::PartnerTune,fOffset,nullptr,0) X(SPairFine,"Fine","Pair fine",Cont,B,BW::PairPitch,fFine200,nullptr,0) \
  X(SBalance,"Balance","Balance",Cont,B,BW::PartnerMix,fBalance,nullptr,0) X(SPan,"Pan","Pan",Cont,B,BW::PairPan,fPan,nullptr,0) X(SPairWidth,"Width","Pair width",Cont,B,BW::PairWidth,fPct,nullptr,0) \
  X(SAm,"AM","AM",Cont,B,BW::PairAM,fPct,nullptr,0) X(SPairTone,"Pair tone","Pair tone",Cont,B,BW::PartnerTone,fPct,nullptr,0) \
  X(SPairRing,"Pair ring","Pair ring",Cont,B,BW::PairRing,fPct,nullptr,0) X(SCoupling,"Coupling","Coupling",Cont,B,MusicalSpi::PreparationPosition,fPct,nullptr,0) \
  X(SFeed,"Feed","Feed",Cont,B,BW::PairFeed,fPct,nullptr,0) X(SFeedPoint,"Feed point","Feed point",Cont,B,BW::PairPoint,fPct,nullptr,0) \
  X(STouchOn,"On","",Part,BX,1,fPct,nullptr,0) X(STouch,"Touch","Touch",Cont,B,MusicalSpi::Preparation,fPct,nullptr,0) \
  X(STouchPos,"Position","Touch pos",Cont,B,BW::Sweep,fTouchPos,nullptr,0) X(SSurface,"Surface","Surface",Cont,B,BW::Surface,fSurface,nullptr,0) \
  X(SContactOn,"On","",Part,BX,2,fPct,nullptr,0) X(SContactMode,"Mode","",Choice,BX,0,fPct,kContactModes,3) X(SStarts,"Starts","",Choice,BX,1,fPct,kContactStarts,2) \
  X(SStrength,"Strength","Contact",Cont,B,MusicalSpi::ContactStrength,fPct,nullptr,0) X(SClearance,"Clearance","Clearance",Cont,B,MusicalSpi::Clearance,fPct,nullptr,0) \
  X(SMass,"Mass","Mass",Cont,B,MusicalSpi::ContactMass,fPct,nullptr,0) X(SGravity,"Gravity","Gravity",Cont,B,MusicalSpi::Gravity,fPct,nullptr,0) \
  X(SDamping,"Damping","Damping",Cont,B,MusicalSpi::ContactDamping,fPct,nullptr,0) X(SMarbles,"Marbles","Marbles",Cont,B,MusicalSpi::MarbleRate,fMarbles,nullptr,0) \
  X(SDropCenter,"Drop center","Drop center",Cont,B,MusicalSpi::MarbleCenter,fAlong,nullptr,0) X(SDropSpread,"Drop spread","Drop spread",Cont,B,MusicalSpi::MarbleSpread,fSpread90,nullptr,0) \
  X(STiming,"Timing random","Timing",Cont,B,MusicalSpi::TimingRandomness,fPct,nullptr,0) X(SMarble,"Marble","",Preset,BX,2,fPct,nullptr,0) \
  X(SMarbleHard,"Marble hardness","Marble hard",Cont,B,MusicalSpi::MarbleHardness,fPct,nullptr,0) X(SMarbleRes,"Marble resonance","Marble res",Cont,B,MusicalSpi::MarbleResonance,fPct,nullptr,0) \
  X(SPickup,"Type","",Choice,BX,2,fPct,kPickups,4) X(SLeft,"Left","L pickup",Cont,B,MusicalSpi::PickupPosition,fAlong,nullptr,0) \
  X(SRight,"Right","R pickup",Cont,B,MusicalSpi::RightPickupPosition,fAlong,nullptr,0) X(SWidth,"Width","Width",Cont,B,MusicalSpi::StereoWidth,fPct,nullptr,0) \
  X(SToDrive,"Drive","",Link,None,BowDrive,fPct,nullptr,0) X(SToBody,"Body","",Link,None,BowBody,fPct,nullptr,0) \
  X(SDriveOn,"On","",Part,BX,3,fPct,nullptr,0) X(SDrive,"Drive","Drive",Cont,B,MusicalSpi::Drive,fPct,nullptr,0) \
  X(SDriveWhere,"Where","",Choice,BX,3,fPct,kDrivePlaces,2) X(SDriveShape,"Character","",Choice,BX,4,fPct,kDriveShapes,6) \
  X(SBodyOn,"On","",Part,BX,4,fPct,nullptr,0) X(SBodyBank,"Body","",Choice,BX,5,fPct,kBodyBanks,6) \
  X(SBodyMix,"Mix","Body mix",Cont,B,BW::BodyMix,fBodyMix,nullptr,0) X(SBodyTune,"Tune","Body tune",Cont,B,BW::BodyTune,fBodyTune,nullptr,0) \
  X(SBodyMorph,"Morph","Body morph",Cont,B,BW::BodyMorph,fBodyMorph,nullptr,0) X(SBodyDecay,"Decay","Body decay",Cont,B,BW::BodyDecay,fBodyDecay,nullptr,0) \
  X(SRing,"Ring","Ring",Cont,B,MusicalSpi::Decay,fStringRing,nullptr,0) X(SRelease,"Release","Release",Cont,B,MusicalSpi::ReleaseTime,fStringRelease,nullptr,0) \
  X(SHold,"Hold","Hold",Cont,B,BW::Regeneration,fHold,nullptr,0) X(SVolume,"Volume","Volume",Cont,B,MusicalSpi::OutputLevel,fVolume,nullptr,0)
// tag, row label, name in route lists, kind, space, id, format, option names, option count.
#define CONTROLS(X) \
  X(Table,"Table","",Pick,None,1,fPct,nullptr,0) X(Position,"Position","Position",Cont,P,W::Frame,fPosition,nullptr,0) X(WarpMode,"Warp","Warp",Choice,P,W::WarpMode,fPct,kWarps,8) \
  X(WarpAmount,"Warp amount","Warp",Cont,P,W::WarpAmount,fWarp,nullptr,0) X(Brightness,"Brightness","Brightness",Cont,P,W::Brightness,fHarmonics,nullptr,0) \
  X(AliasGuard,"Alias guard","Alias",Cont,P,W::WarpBias,fPct,nullptr,0) X(ToUnison,"Unison","",Link,None,Unison,fPct,nullptr,0) X(ToPitch,"Pitch","",Link,None,Pitch,fPct,nullptr,0) \
  X(Voices,"Voices","Voices",Choice,P,W::Unison,fPct,kVoices,7) X(UnisonMode,"Detune by","",Choice,P,W::UnisonMode,fPct,kUnisonModes,2) \
  X(Detune,"Detune","Detune",Cont,P,W::Detune,fDetune,nullptr,0) X(BeatRate,"Beat rate","Beat rate",Cont,P,W::BeatRate,fBeat,nullptr,0) \
  X(Width,"Width","Width",Cont,P,W::Width,fPct,nullptr,0) X(Spread,"Spread","Spread",Cont,P,W::FrameSpread,fSpread,nullptr,0) \
  X(EdgeBlend,"Edge blend","Edge blend",Cont,P,W::EdgeBlend,fPct,nullptr,0) X(PhaseMode,"Start phase","",Choice,P,W::PhaseMode,fPct,kPhases,3) \
  X(CarrierRatio,"Ratio","",Ratio,P,W::CarrierRatioNum,fPct,nullptr,0) X(Offset,"Offset","Pitch",Cont,P,W::Coarse,fOffset,nullptr,0) X(Fine,"Fine","Fine",Cont,P,W::Fine,fFine,nullptr,0) \
  X(Osc1,"Osc 1","Osc 1",Cont,P,W::Osc1Level,fPct,nullptr,0) X(Osc2Level,"Osc 2","Osc 2",Cont,P,W::Osc2Level,fPct,nullptr,0) X(SubLevel,"Sub","Sub",Cont,P,W::Sub,fPct,nullptr,0) \
  X(Noise,"Noise","Noise",Cont,P,W::Noise,fPct,nullptr,0) X(AttackLevel,"Attack","Attack lvl",Cont,P,W::Transient,fPct,nullptr,0) \
  X(ToOsc2,"Osc 2 setup","",Link,None,Osc2,fPct,nullptr,0) X(ToSub,"Sub setup","",Link,None,Sub,fPct,nullptr,0) X(ToAttack,"Attack & noise","",Link,None,Attack,fPct,nullptr,0) \
  X(Osc2Shape,"Shape","",Choice,P,W::Osc2Shape,fPct,kOsc2Shapes,6) X(Osc2Ratio,"Ratio","",Ratio,P,W::Osc2RatioNum,fPct,nullptr,0) \
  X(Osc2Offset,"Offset","Osc2 pitch",Cont,P,W::Osc2Coarse,fOffset,nullptr,0) X(Osc2Fine,"Fine","Osc2 fine",Cont,P,W::Osc2Fine,fFine,nullptr,0) \
  X(PhaseMod,"Phase mod","Phase mod",Cont,P,W::PhaseMod,fDegrees,nullptr,0) X(Osc2Position,"Position","Osc2 pos",Cont,P,W::Osc2Frame,fPosition,nullptr,0) \
  X(SubShape,"Shape","",Choice,P,W::SubShape,fPct,kSubShapes,4) X(SubRatio,"Ratio","",Ratio,P,W::SubRatioNum,fPct,nullptr,0) \
  X(SubOffset,"Offset","Sub pitch",Cont,P,W::SubCoarse,fOffset,nullptr,0) X(SubFine,"Fine","Sub fine",Cont,P,W::SubFine,fFine,nullptr,0) \
  X(AttackSound,"Sound","",Pick,None,2,fPct,nullptr,0) X(AttackPitch,"Pitch","Atk pitch",Cont,P,W::AttackPitch,fAttackPitch,nullptr,0) \
  X(AttackMode,"Key tracking","",Choice,P,W::AttackPlayback,fPct,kKeyTracking,2) \
  X(AttackStart,"Start","Atk start",Cont,P,W::AttackStart,fPct,nullptr,0) X(AttackLength,"Length","Atk length",Cont,P,W::AttackLength,fPct,nullptr,0) \
  X(AttackFadeIn,"Fade in","Atk fade in",Cont,P,W::AttackFadeIn,fFade,nullptr,0) X(AttackFadeOut,"Fade out","Atk fade out",Cont,P,W::AttackFadeOut,fFade,nullptr,0) \
  X(AttackDirection,"Direction","",Choice,P,W::AttackReverse,fPct,kDirections,2) X(AttackGain,"Gain","Atk gain",Cont,P,W::AttackGain,fAttackGain,nullptr,0) \
  X(FilterOn,"Filter","",Switch,P,W::FilterBypass,fPct,nullptr,0) X(Cutoff,"Cutoff","Cutoff",Cont,P,W::Cutoff,fHz,nullptr,0) \
  X(Resonance,"Resonance","Resonance",Cont,P,W::Resonance,fQ,nullptr,0) X(FilterMode,"Mode","",Choice,P,W::FilterMode,fPct,kFilters,8) \
  X(FilterGain,"Amount","Flt amount",Cont,P,W::FilterGain,fFilterDb,nullptr,0) X(KeyTrack,"Key track","Key track",Cont,P,W::KeyTrack,fPct,nullptr,0) \
  X(FilterStereo,"Stereo","Flt stereo",Cont,P,W::FilterStereo,fStereo,nullptr,0) X(ToDrive,"Drive","",Link,None,Drive,fPct,nullptr,0) X(ToBody,"Body","",Link,None,Body,fPct,nullptr,0) \
  X(DriveMode,"Shape","",Choice,P,W::DriveMode,fPct,kDrives,5) X(DriveAmount,"Drive","Drive",Cont,P,W::Drive,fDrive,nullptr,0) \
  X(BodyType,"Body","",Choice,P,W::Resonator,fPct,kBodies,4) X(BodyMix,"Mix","Body mix",Cont,P,W::ResonatorMix,fPct,nullptr,0) \
  X(BodyLevel,"Level","Body level",Cont,P,W::BodyLevel,fBodyDb,nullptr,0) X(BodyTune,"Pitch","Body pitch",Cont,P,W::ResonatorTune,fTune,nullptr,0) \
  X(BodyTuned,"Tuned","Body tuned",Cont,P,W::NaturalTuned,fPct,nullptr,0) X(BodyRing,"Ring","Body ring",Cont,P,W::ResonatorDecay,fRing,nullptr,0) \
  X(BodyAir,"Air","Body air",Cont,P,W::BodyAir,fPct,nullptr,0) X(BodyMove,"Pitch move","",Choice,P,W::BodyMotion,fPct,kBodyMoves,4) \
  X(AmpA,"Attack","Amp attack",Cont,P,W::AmpAttack,fTime,nullptr,0) X(AmpD,"Decay","Amp decay",Cont,P,W::AmpDecay,fTime,nullptr,0) \
  X(AmpS,"Sustain","Amp sust",Cont,P,W::AmpSustain,fPct,nullptr,0) X(AmpR,"Release","Amp rel",Cont,P,W::AmpRelease,fTime,nullptr,0) \
  X(Level,"Volume","Volume",Cont,P,W::Level,fLevel,nullptr,0) X(AmpVelocity,"Velocity","Amp vel",Cont,P,W::AmpVelocity,fPct,nullptr,0) \
  X(AmpAc,"Curve","Curve",Cont,P,W::AmpAttackCurve,fBend,nullptr,0) X(AmpDc,"Curve","Curve",Cont,P,W::AmpDecayCurve,fBend,nullptr,0) X(AmpRc,"Curve","Curve",Cont,P,W::AmpReleaseCurve,fBend,nullptr,0) \
  X(ToEnv1,"Env 1","",Link,None,Env1,fPct,nullptr,0) X(ToLfo1,"LFO 1","",Link,None,Lfo1,fPct,nullptr,0) X(ToEnv2,"Env 2","",Link,None,Env2,fPct,nullptr,0) \
  X(ToLfo2,"LFO 2","",Link,None,Lfo2,fPct,nullptr,0) X(ToRoutes,"All motion","",Link,None,Routes,fPct,nullptr,0) \
  MOD_ENV(1,M1) MOD_LFO(1,M1) MOD_ENV(2,M2) MOD_LFO(2,M2) \
  X(DistOn,"On","",EffectOn,None,1,fPct,nullptr,0) X(DistDrive,"Drive","Dist drive",Cont,F,0,fDistDrive,nullptr,0) X(DistMix,"Mix","Dist mix",Cont,F,1,fPct,nullptr,0) \
  X(DistOut,"Output","Dist out",Cont,F,3,fDistOut,nullptr,0) X(DistChar,"Character","",Raw,F,2,fPct,kCharacters,5) \
  X(RevOn,"On","",EffectOn,None,2,fPct,nullptr,0) X(RevAmount,"Amount","Reverb",Cont,F,4,fPct,nullptr,0) X(RevDecay,"Decay","Rev decay",Cont,F,5,fRoomTime,nullptr,0) \
  X(RevSize,"Room size","Room size",Cont,F,33,fRoomSize,nullptr,0) X(RevTone,"Tone","Rev tone",Cont,F,6,fPct,nullptr,0) X(RevWidth,"Width","Rev width",Cont,F,7,fPct,nullptr,0) \
  X(StepOn,"On","",EffectOn,None,3,fPct,nullptr,0) X(StepTempo,"Tempo","Step tempo",Cont,F,8,fBpm,nullptr,0) X(StepDepth,"Depth","Step depth",Cont,F,9,fPct,nullptr,0) \
  X(StepSmooth,"Smoothing","Step smth",Cont,F,10,fPct,nullptr,0) \
  X(ChoOn,"On","",EffectOn,None,4,fPct,nullptr,0) X(ChoMix,"Mix","Chorus",Cont,F,12,fPct,nullptr,0) X(ChoRate,"Rate","Cho rate",Cont,F,13,fChorusHz,nullptr,0) \
  X(ChoDepth,"Depth","Cho depth",Cont,F,14,fPct,nullptr,0) \
  X(FltOn,"On","",EffectOn,None,5,fPct,nullptr,0) X(FltCutoff,"Cutoff","FX cutoff",Cont,F,20,fHz,nullptr,0) X(FltRes,"Resonance","FX reso",Cont,F,21,fQ,nullptr,0) \
  X(FltMix,"Mix","FX flt mix",Cont,F,22,fPct,nullptr,0) X(FltMode,"Mode","",Raw,F,23,fPct,kRackFilters,3) \
  X(EnsOn,"On","",EffectOn,None,6,fPct,nullptr,0) X(EnsMix,"Mix","Ensemble",Cont,F,24,fPct,nullptr,0) X(EnsWidth,"Width","Ens width",Cont,F,25,fPct,nullptr,0) \
  X(EnsVoices,"Voices","",Raw,F,26,fPct,kEnsembles,2) X(EnsRate,"Rate","Ens rate",Cont,F,27,fTimes,nullptr,0) \
  X(EqOn,"On","",EffectOn,None,7,fPct,nullptr,0) X(EqLow,"Low","EQ low",Cont,F,28,fEqDb,nullptr,0) X(EqLowHz,"Low corner","",Cont,F,40,fLowHz,nullptr,0) \
  X(EqMid1,"Mid 1","EQ mid 1",Cont,F,29,fEqDb,nullptr,0) X(EqMid1Hz,"Mid 1 freq","",Cont,F,30,fBellHz,nullptr,0) X(EqMid1Q,"Mid 1 width","",Cont,F,42,fQ,nullptr,0) \
  X(EqMid2,"Mid 2","EQ mid 2",Cont,F,43,fEqDb,nullptr,0) X(EqMid2Hz,"Mid 2 freq","",Cont,F,44,fBellHz,nullptr,0) X(EqMid2Q,"Mid 2 width","",Cont,F,45,fQ,nullptr,0) \
  X(EqHigh,"High","EQ high",Cont,F,31,fEqDb,nullptr,0) X(EqHighHz,"High corner","",Cont,F,41,fHighHz,nullptr,0) \
  X(CrushOn,"On","",EffectOn,None,8,fPct,nullptr,0) X(CrushBits,"Bit depth","Crush bits",Cont,F,36,fBits,nullptr,0) X(CrushRate,"Sample rate","Crush rate",Cont,F,37,fCrushHz,nullptr,0) \
  X(CrushMix,"Mix","Crush mix",Cont,F,38,fPct,nullptr,0) \
  X(DlyOn,"On","",EffectOn,None,9,fPct,nullptr,0) X(DlyTime,"Time","Delay time",Cont,F,56,fDelayTime,nullptr,0) X(DlyFeedback,"Feedback","Dly feedbk",Cont,F,57,fPct,nullptr,0) \
  X(DlyMix,"Mix","Delay mix",Cont,F,58,fPct,nullptr,0) X(DlyTone,"Tone","Delay tone",Cont,F,59,fDelayTone,nullptr,0) \
  X(DlySync,"Sync","",Switch,F,60,fPct,nullptr,0) X(DlyPingPong,"Ping-pong","",Cont,F,61,fDelayPingPong,nullptr,0) \
  X(DlyOffset,"Offset","",Cont,F,62,fDelayOffset,nullptr,0) X(DlySkew,"Skew","",Cont,F,63,fDelaySkew,nullptr,0) \
  X(FxOrder,"Order","FX order",Order,None,0,fPct,nullptr,0) X(InGain,"Input gain","Input gain",Cont,F,32,fGain,nullptr,0) X(OutGain,"Output gain","Out gain",Cont,F,46,fGain,nullptr,0) \
  BOW_CONTROLS(X)
enum : uint8_t {
#define X(tag,...) c##tag,
  CONTROLS(X)
#undef X
  cCount, cNone=255 };
// A control's number fits a byte, below the gesture names Undo keeps for whole-sound changes (251 up).
static_assert(cCount<251,"Controls are numbered in a byte");
const Control controls[cCount]={
#define X(tag,name,brief,kind,space,id,format,names,count) {name,brief,kind,space,uint8_t(id),format,names,count},
  CONTROLS(X)
#undef X
};
// ---- Pages ----------------------------------------------------------------
enum Hero : uint8_t { hNone, hWave, hLayers, hFilter, hEnv, hLfo, hMotion, hFx,
  hBowString, hBowPartials, hBowPitch, hBowPartner, hBowTouch, hBowContact, hBowPickups, hBowDrive, hBowBody, hBowRing };
enum Pad : uint8_t { pNone, pXY, pMix, pEnv };
struct PageDef { const char* title; uint8_t parent; Section section; uint8_t hero,pad,padX,padY; const uint8_t* rows; uint8_t count; };
const uint8_t rWave[]={cPosition,cWarpMode,cWarpAmount,cBrightness,cToUnison,cToPitch,cAliasGuard,cTable};
const uint8_t rUnison[]={cVoices,cUnisonMode,cDetune,cBeatRate,cWidth,cSpread,cEdgeBlend,cPhaseMode};
const uint8_t rPitch[]={cCarrierRatio,cOffset,cFine};
const uint8_t rLayers[]={cOsc1,cOsc2Level,cSubLevel,cNoise,cAttackLevel,cToOsc2,cToSub,cToAttack};
const uint8_t rOsc2[]={cOsc2Level,cOsc2Shape,cOsc2Ratio,cOsc2Offset,cOsc2Fine,cPhaseMod,cOsc2Position};
const uint8_t rSub[]={cSubLevel,cSubShape,cSubRatio,cSubOffset,cSubFine};
const uint8_t rAttack[]={cAttackLevel,cNoise,cAttackSound,cAttackPitch,cAttackMode,cAttackStart,cAttackLength,cAttackFadeIn,cAttackFadeOut,cAttackDirection,cAttackGain};
const uint8_t rFilter[]={cCutoff,cResonance,cFilterMode,cFilterGain,cKeyTrack,cFilterStereo,cFilterOn,cToDrive,cToBody};
const uint8_t rDrive[]={cDriveMode,cDriveAmount};
const uint8_t rBody[]={cBodyType,cBodyMix,cBodyLevel,cBodyTune,cBodyTuned,cBodyRing,cBodyAir,cBodyMove};
const uint8_t rAmp[]={cAmpA,cAmpD,cAmpS,cAmpR,cLevel,cAmpVelocity};
const uint8_t rMotion[]={cToEnv1,cToLfo1,cToEnv2,cToLfo2,cToRoutes};
const uint8_t rEnv1[]={cE1A,cE1D,cE1S,cE1R,cE1Delay,cE1Hold,cE1Loop};
const uint8_t rLfo1[]={cL1Shape,cL1Rate,cL1Fade,cL1Delay,cL1Restart,cL1Phase,cL1Positive,cL1Smooth};
const uint8_t rEnv2[]={cE2A,cE2D,cE2S,cE2R,cE2Delay,cE2Hold,cE2Loop};
const uint8_t rLfo2[]={cL2Shape,cL2Rate,cL2Fade,cL2Delay,cL2Restart,cL2Phase,cL2Positive,cL2Smooth};
const uint8_t rDist[]={cDistOn,cFxOrder,cDistDrive,cDistMix,cDistOut,cDistChar};
const uint8_t rReverb[]={cRevOn,cFxOrder,cRevAmount,cRevDecay,cRevSize,cRevTone,cRevWidth};
const uint8_t rSteps[]={cStepOn,cFxOrder,cStepTempo,cStepDepth,cStepSmooth};
const uint8_t rChorus[]={cChoOn,cFxOrder,cChoMix,cChoRate,cChoDepth};
const uint8_t rRackFilter[]={cFltOn,cFxOrder,cFltCutoff,cFltRes,cFltMix,cFltMode};
const uint8_t rEnsemble[]={cEnsOn,cFxOrder,cEnsMix,cEnsWidth,cEnsVoices,cEnsRate};
const uint8_t rEq[]={cEqOn,cFxOrder,cEqLow,cEqLowHz,cEqMid1,cEqMid1Hz,cEqMid1Q,cEqMid2,cEqMid2Hz,cEqMid2Q,cEqHigh,cEqHighHz};
const uint8_t rCrusher[]={cCrushOn,cFxOrder,cCrushBits,cCrushRate,cCrushMix};
const uint8_t rDelay[]={cDlyOn,cFxOrder,cDlyTime,cDlySync,cDlyFeedback,cDlyMix,cDlyTone,cDlyPingPong,cDlyOffset,cDlySkew};
// SkyBow. A page lists every row it can hold; the exciter, Contact mode and a
// part's switch decide which of them show (bowShown).
const uint8_t rBowExciter[]={cSExciter,cSStriker,cSHardness,cSStrikerRes,cSBowSpeed,cSBowForce,cSTexture,cSDirect,cSPosition};
const uint8_t rBowString[]={cSMaterial,cSStiffness,cSLoss,cSContour,cSToPitch,cSToPartner,cSToTouch,cSToContact};
const uint8_t rBowPitch[]={cSOffset,cSFine,cSTexture};
const uint8_t rBowPartner[]={cSPartnerOn,cSRatio,cSFollow,cSSolo,cSPairOffset,cSPairFine,cSBalance,cSPan,cSPairWidth,cSAm,cSPairTone,cSPairRing,cSCoupling,cSFeed,cSFeedPoint};
const uint8_t rBowTouch[]={cSTouchOn,cSTouch,cSTouchPos,cSSurface};
const uint8_t rBowContact[]={cSContactOn,cSContactMode,cSStarts,cSStrength,cSClearance,cSMass,cSGravity,cSDamping,cSMarbles,cSDropCenter,cSDropSpread,cSTiming,cSMarble,cSMarbleHard,cSMarbleRes};
const uint8_t rBowPickups[]={cSPickup,cSLeft,cSRight,cSWidth,cSToDrive,cSToBody};
const uint8_t rBowDrive[]={cSDriveOn,cSDrive,cSDriveWhere,cSDriveShape};
const uint8_t rBowBody[]={cSBodyOn,cSBodyBank,cSBodyMix,cSBodyTune,cSBodyMorph,cSBodyDecay};
const uint8_t rBowRing[]={cSRing,cSRelease,cSHold,cSVolume};
#define ROWS(a) a,uint8_t(sizeof(a))
const PageDef pages[PageCount]={
  {"",Hex,Section::Settings,hNone,pNone,cNone,cNone,nullptr,0},
  {"Wave",Hex,Section::Scale,hWave,pXY,cPosition,cWarpAmount,ROWS(rWave)},
  {"Unison",Wave,Section::Scale,hWave,pXY,cDetune,cWidth,ROWS(rUnison)},
  {"Pitch",Wave,Section::Scale,hWave,pNone,cNone,cNone,ROWS(rPitch)},
  {"Mixer",Hex,Section::Layout,hLayers,pMix,cNone,cNone,ROWS(rLayers)},
  {"Osc 2",Mixer,Section::Layout,hLayers,pNone,cNone,cNone,ROWS(rOsc2)},
  {"Sub",Mixer,Section::Layout,hLayers,pNone,cNone,cNone,ROWS(rSub)},
  {"Attack & noise",Mixer,Section::Layout,hLayers,pNone,cNone,cNone,ROWS(rAttack)},
  {"Filter",Hex,Section::Tuning,hFilter,pXY,cCutoff,cResonance,ROWS(rFilter)},
  {"Drive",Filter,Section::Tuning,hFilter,pNone,cNone,cNone,ROWS(rDrive)},
  {"Body",Filter,Section::Tuning,hFilter,pXY,cBodyTune,cBodyMix,ROWS(rBody)},
  {"Amp",Hex,Section::Presets,hEnv,pEnv,cAmpA,cNone,ROWS(rAmp)},
  {"Motion",Hex,Section::Colors,hMotion,pNone,cNone,cNone,ROWS(rMotion)},
  {"Env 1",Motion,Section::Colors,hEnv,pEnv,cE1A,cNone,ROWS(rEnv1)},
  {"LFO 1",Motion,Section::Colors,hLfo,pXY,cL1Rate,cL1Fade,ROWS(rLfo1)},
  {"Env 2",Motion,Section::Colors,hEnv,pEnv,cE2A,cNone,ROWS(rEnv2)},
  {"LFO 2",Motion,Section::Colors,hLfo,pXY,cL2Rate,cL2Fade,ROWS(rLfo2)},
  {"All motion",Motion,Section::Colors,hNone,pNone,cNone,cNone,nullptr,0},
  {"FX",Hex,Section::Settings,hFx,pNone,cNone,cNone,nullptr,0},
  {"Distortion",Fx,Section::Settings,hFx,pXY,cDistDrive,cDistMix,ROWS(rDist)},
  {"Reverb",Fx,Section::Settings,hFx,pXY,cRevDecay,cRevAmount,ROWS(rReverb)},
  {"Volume Steps",Fx,Section::Settings,hFx,pXY,cStepDepth,cStepSmooth,ROWS(rSteps)},
  {"Chorus",Fx,Section::Settings,hFx,pXY,cChoRate,cChoDepth,ROWS(rChorus)},
  {"FX Filter",Fx,Section::Settings,hFx,pXY,cFltCutoff,cFltRes,ROWS(rRackFilter)},
  {"Ensemble",Fx,Section::Settings,hFx,pXY,cEnsRate,cEnsMix,ROWS(rEnsemble)},
  {"EQ",Fx,Section::Settings,hFx,pNone,cNone,cNone,ROWS(rEq)},
  {"Bitcrusher",Fx,Section::Settings,hFx,pXY,cCrushRate,cCrushBits,ROWS(rCrusher)},
  {"Delay",Fx,Section::Settings,hFx,pXY,cDlyTime,cDlyFeedback,ROWS(rDelay)},
  {"",Hex,Section::Colors,hNone,pNone,cNone,cNone,nullptr,0},
  {"Add motion",Hex,Section::Colors,hNone,pNone,cNone,cNone,nullptr,0},
  {"Sound",Hex,Section::Settings,hNone,pNone,cNone,cNone,nullptr,0},
  // The matrix: one connection (its bypass and modifiers), one modifier, and
  // the sources a new modifier can read.
  {"Connection",Motion,Section::Colors,hNone,pNone,cNone,cNone,nullptr,0},
  {"Modifier",Motion,Section::Colors,hNone,pNone,cNone,cNone,nullptr,0},
  {"Scaled by",Motion,Section::Colors,hNone,pNone,cNone,cNone,nullptr,0},
  // A table, attack or exciter list (arg: its control) under its picture, over the page it opened from.
  {"",Hex,Section::Settings,hNone,pNone,cNone,cNone,nullptr,0},
  // SkyBow: the string and what acts on it, in LunaWave's places and colours.
  {"Exciter",Hex,Section::Scale,hBowString,pXY,cSHardness,cSStrikerRes,ROWS(rBowExciter)},
  {"String",Hex,Section::Layout,hBowPartials,pXY,cSStiffness,cSLoss,ROWS(rBowString)},
  {"Pitch",BowString,Section::Layout,hBowPitch,pNone,cNone,cNone,ROWS(rBowPitch)},
  {"Partner",BowString,Section::Layout,hBowPartner,pXY,cSBalance,cSCoupling,ROWS(rBowPartner)},
  {"Touch",BowString,Section::Layout,hBowTouch,pXY,cSTouchPos,cSTouch,ROWS(rBowTouch)},
  {"Contact",BowString,Section::Layout,hBowContact,pXY,cSClearance,cSStrength,ROWS(rBowContact)},
  {"Pickups",Hex,Section::Tuning,hBowPickups,pXY,cSLeft,cSRight,ROWS(rBowPickups)},
  {"Drive",BowPickups,Section::Tuning,hBowDrive,pNone,cNone,cNone,ROWS(rBowDrive)},
  {"Body",BowPickups,Section::Tuning,hBowBody,pXY,cSBodyTune,cSBodyMix,ROWS(rBowBody)},
  {"Ring",Hex,Section::Presets,hBowRing,pXY,cSRing,cSRelease,ROWS(rBowRing)}};
// The six parts around the hexagon, clockwise from the top, for each synth.
const uint8_t kHexPages[2][6]={{Wave,Mixer,Filter,Amp,Fx,Motion},{BowExciter,BowString,BowPickups,BowRing,Fx,Motion}};
const char* const kEffectNames[SynthFx::kEffects+1]={"","Distortion","Reverb","Volume Steps","Chorus","Filter","Ensemble","EQ","Bitcrusher","Delay"};
const char* const kEffectTags[SynthFx::kEffects+1]={"","Ds","Rv","St","Ch","Fl","En","EQ","Bc","Dl"};
// Sources, by Wavetable source id (11 is the unused marker).
const char* const kSourceNames[W::SourceEnd]={"Velocity","Pressure","Release","X tilt","Y tilt","Env 1","LFO 1","Env 2","LFO 2","Joystick","Expression","","Mod Spring","Key tracking"};
const char* const kSourceBriefs[W::SourceEnd]={"Vel","Press","Rel","X tilt","Y tilt","Env 1","LFO 1","Env 2","LFO 2","Joy","Expr","","Spring","Key track"};
const uint8_t kPatchSources[]={W::Velocity,W::Pressure,W::ReleaseVelocity,W::TiltX,W::TiltY,W::Envelope1,W::Lfo1,W::Envelope2,W::Lfo2,W::Joystick,W::Pedal,W::Spring,W::KeyTracking};
// The rack's sources in its own order (SynthFx::kSourceIds), as Wavetable source ids.
const uint8_t kRackSources[SynthFx::kSources]={W::TiltX,W::TiltY,W::Lfo1,W::Joystick,W::Pedal,W::Spring,W::Lfo2};
const char* const kActionNames[]={"Compare","Undo","Surprise me","Save sound","Start fresh","Key controls","Close editor"};
const char* const kActionHints[]={"Original \x1a","Undo \x1a","Roll \x1a","Save \x1a","Reset \x1a","Toggle \x1a","Close \x1a"};
enum : uint8_t { aCompare, aUndo, aSurprise, aSave, aFresh, aKeys, aClose, aCount };

// ---- Session --------------------------------------------------------------
// One undo step is every change made by one gesture. Large changes (Surprise
// me, Start fresh) keep the whole patch they replaced instead.
struct Change { uint8_t kind,group; uint16_t id; uint32_t before; int32_t extra; };
// kWord: a word of the sound, in its synth's own addresses. kMatrix: a word of SkyBow's matrix. kSample: its Sample exciter, on or off.
enum : uint8_t { kWord, kRoute, kFxValue, kFxRoute, kFxOrder, kPatch, kMatrix, kSample };
constexpr unsigned kJournal=96;
struct Row { uint8_t kind; uint16_t a; uint8_t b,c; };
enum : uint8_t { rControl, rRoute, rFxRoute, rAdd, rSource, rAction, rEffect, rNothing, rBypass, rModifier, rAddMod, rModField, rCurve, rRange, rOption, rRemove };
// A modifier's page: what it reads, through which curve, how much, and Remove.
enum : uint8_t { mfSource, mfCurve, mfDepth, mfRemove, mfCount };
// Connections bypassed in this session: the rack and SkyBow have no bypass of
// their own, so the board gets 0 and the depth word waits here, as Sync keeps
// it in its draft.
constexpr unsigned kHeld=16;
struct Level { uint8_t page; uint16_t sel,top,arg; };
// SkyBow's whole sound outside its rack, for Compare and one Undo of a replaced sound.
struct BowSnap { BW::Sound sound; PM::Patch matrix; bool sample=false; };
// A SkyBow connection that shows: its matrix cell, and its depth (the waiting one if it is bypassed).
struct BowLink { uint16_t cell; uint8_t range; bool held; int32_t depth; };
constexpr unsigned kBowLinks=48;
// What a SkyBow session keeps, apart from what both synths share.
struct BowSession {
  BowSnap opened;
  std::unique_ptr<BowSnap> edited,replaced,target;
  PM::Patch matrixWas,matrixNext;       // One change to the matrix, worked out off the stack.
  BowLink links[kBowLinks],next[kBowLinks];  // The connections that show, and the pass that will replace them.
  uint8_t linkCount=0,nextCount=0,scanAt=0;
  uint8_t rows[16],rowsCount=0,rowsPage=0;bool rowsValid=false;  // The rows one page shows, kept for a visit.
  uint64_t idle=0;                      // Targets out of use, read with the links.
  uint8_t control[BW::TargetCount];     // The control each target is, or cNone.
  // Parts switched off keep the amount to come back to; Touch, Drive and Body
  // stay open at zero once switched on; Solo keeps the Balance it replaced.
  uint16_t remembered[5]={};uint8_t open=0,soloMix=255;
  float fallen=0;uint32_t fallAt=0;     // How far the pictured marbles have dropped, in whole falls, and when that was.
};
struct Session {
  W::Patch opened,edited,replaced,target;
  MusicalSpi::FxRack rackOpened,rackEdited;
  Change journal[kJournal];
  uint8_t groupWhat[32];
  int8_t frames[16][32];
  uint8_t waveBack[6*96];
  uint16_t framesKnown=0;uint32_t waveKey=~0u,table=0;
  Level stack[7];
  uint8_t depth=1,views=0,group=0,changes=0;
  int8_t moved=0;
  bool edit=false,pad=false,comparing=false,replacedValid=false,dirty=false;
  bool bow=false;std::unique_ptr<BowSession> b;  // Which synth the session edits; SkyBow's own state.
  uint8_t field=0,handle=0,bar=0;
  // The table or attack list: the sound's words as it was opened, to go back
  // to; the option they are (-1 not yet known, -2 not installed); the row last
  // tried, and when the focus last moved. A preview plays once the stick rests.
  struct Picker { uint8_t control=0,group=0;int16_t original=-1,attempted=-1;uint16_t row=0;bool touched=false;
    uint32_t movedAt=0,table=0,crc=0;uint16_t descriptor=0,shape=0; } picker;
  // A change of asset waiting for the board: an option, or back to the opened words.
  // loading: its words are worked out and asked for; the shape follows them.
  struct AssetJob { bool active=false,restore=false,loading=false;uint8_t control=0;int16_t option=-1;uint32_t at=0,table=0,crc=0;uint16_t descriptor=0,shape=0; } job;
  uint8_t attackPeaks[MusicalSpi::kAttackShapeColumns];
  int8_t sector=-1;bool hexWait=true,hexMoved=false;
  HexChoice::Filter hexFilter;
  // Stick: last direction for fresh flicks and list repeats, and the lean that drives a value.
  // sideDone: this sideways push has already acted (it opened the value, or left it).
  int8_t direction=0;bool armed=false,leaning=false,barArmed=true,sideDone=false;
  uint32_t directionAt=0,repeatAt=0,leanAt=0,stepAt=0,sentAt=0,detentUntil=0;
  float work[2]={0,0};bool working[2]={false,false};
  // Route being given a depth: it stays listed while that depth passes zero.
  int16_t liveRoute=-1;bool liveRack=false;
  // Modifier being given a depth: one left at zero is removed.
  int8_t liveModifier=-1;
  struct Held { uint16_t connection; int32_t word; } parked[kHeld];uint8_t parkedCount=0;
  // Syncing the sound to a target patch, a few words per visit.
  uint8_t morph=0,morphPasses=0;uint16_t morphAt=0,morphRefused=0,morphDone=0,morphWaits=0;bool morphRack=false;
  const char* notice="";uint32_t noticeUntil=0;
  uint32_t now=0,learnManual=0,learnAuto=0;
  // span: the route slots read from the sound; dirtyEnd: where this pass of the edited check stops.
  uint16_t dirtyWord=0,dirtyEnd=0,span=0;bool differs=false,routesSeen=false;
  // Preview of the modulators for the last key, as audio runs them.
  Modulators::Config config[2];Modulators::State mod[2];Modulators::Envelope amp;Modulators::EnvelopeShape ampShape;
  float freePhase[2]={0,0},velocity=0,release=0,activity[5]={0,0,0,0,0},last[5]={0,0,0,0,0};
  bool held=false,struck=false;uint16_t key=0xffff;uint32_t tickAt=0,onAt=0,offAt=0;
  struct { float x,y; uint32_t at; } trail[24];uint8_t trailCount=0;
  // The routes and the player's sources, read once per visit.
  Sources in;uint8_t routeSource[W::kRoutes],routeDestination[W::kRoutes],routeBypassed[W::kRoutes],routeRange[W::kRoutes];int32_t routeDepth[W::kRoutes];
  uint16_t modWords[2][W::kModSettings],ampWords[7];bool modKnown=false;
};
// The page's picture, left for a visit of its own (drawPicture).
struct Picture { uint8_t kind=0,page=0,arg=0; bool mini=false,big=false; int16_t x=0,y=0,w=0,h=0; uint16_t color=0; };
enum : uint8_t { picNone, picHero, picLayers, picControl, picCurve, picAsset };
Picture picture;
std::unique_ptr<Session> s;
Art* art=nullptr;
Scene* scene=nullptr;

// ---- Values ---------------------------------------------------------------
// A word of the sound in the session's synth: LunaWave's transport words, or
// SkyBow's (PhysicalWords). Both keep two banks of envelope and LFO settings.
uint32_t word(Host& h,unsigned id){return s->bow?h.bow(id):h.word(id);}
bool edit(Host& h,unsigned id,uint32_t value){return s->bow?h.setBow(id,value):h.edit(id,value);}
unsigned modBase(unsigned bank){return s->bow?BW::kSettings+(bank?PP::kSecondMod:0u):bank?kMod2:kMod1;}
uint32_t modWord(Host& h,unsigned bank,unsigned id){return word(h,modBase(bank)+id);}
const char* engineName(){return s->bow?"SkyBow":"LunaWave";}
unsigned hexPage(unsigned part){return kHexPages[s->bow?1:0][part];}
// SkyBow's own controls (sound_editor_skybow.h).
uint32_t bowBase(Host& h,unsigned target);
bool setBowBase(Host& h,unsigned target,uint32_t word,bool quiet);
int32_t bowTap(unsigned target);
unsigned bowChoice(Host& h,const Control& c);
unsigned bowChoiceCount(Host& h,const Control& c);
const char* bowChoiceName(Host& h,const Control& c,unsigned n);
bool setBowChoice(Host& h,const Control& c,unsigned n);
bool bowSwitch(Host& h,const Control& c);
bool setBowSwitch(Host& h,const Control& c,bool on);
unsigned bowRatio(Host& h,unsigned field);
bool setBowRatio(Host& h,unsigned field,unsigned value);
unsigned bowExciter(Host& h);
bool bowShown(Host& h,unsigned page,unsigned control);
void bowPad(Host& h,unsigned page,unsigned& x,unsigned& y);
const char* controlName(Host& h,unsigned control);
const char* controlBrief(Host& h,unsigned control);
unsigned wordOf(const Control& c){return c.space==M1?modBase(0)+c.id:c.space==M2?modBase(1)+c.id:c.id;}
uint32_t raw(Host& h,const Control& c){
  if(c.space==B)return bowBase(h,c.id);
  if(c.space==F){
    const uint16_t v=h.fx(c.id/4,c.id%4);
    // The Delay's Ping-pong, Offset and Skew are stored about their middle (0: none); their controls are centred.
    if(c.format==fDelayPingPong)return SynthFx::delayPingPongKnob(v);
    if(c.format==fDelayOffset||c.format==fDelaySkew)return SynthFx::delayKnob(v);
    return c.format==fDistOut&&!v?SynthFx::kDistortionUnity:v;
  }
  // Attack gain is stored signed (0: as recorded); its control is centred.
  if(c.format==fAttackGain)return h.word(wordOf(c))^0x8000u;
  return word(h,wordOf(c));
}
unsigned effectPlace(Host& h);
unsigned effectsInRack(Host& h);
bool moveEffect(Host& h,unsigned place);
unsigned choice(Host& h,const Control& c){
  if(c.kind==Order)return effectPlace(h);
  if(c.space==BX)return bowChoice(h,c);
  const uint32_t v=raw(h,c);
  if(c.kind==Raw)return std::min<unsigned>(v,c.count-1);
  if(c.space==P)return W::option(c.id,uint16_t(v));
  return c.id==9?std::min<unsigned>(v/13107,5):v?1:0;
}
uint32_t choiceWord(const Control& c,unsigned n){
  if(c.kind==Raw)return n;
  if(c.space==P)return W::optionValue(c.id,n);
  return c.id==9?n*13107:n?65535:0;
}
// What a switch stores: a LunaWave option, a rack word of 0 or 1, or a whole word.
uint32_t switchWord(const Control& c,bool on){return c.space==P?W::optionValue(c.id,on?0:1):c.space==F?(on?1:0):on?65535:0;}
bool switchOn(Host& h,const Control& c){
  if(c.space==BX)return bowSwitch(h,c);
  if(c.space==P)return W::option(c.id,uint16_t(raw(h,c)))==0; // The filter switch stores "bypass".
  return raw(h,c)!=0;
}
// Controls with a middle that means "none": a glide pauses there.
bool centred(const Control& c){
  if(c.space==B)return c.format==fOffset||c.format==fFine200||c.format==fBalance||c.format==fPan||c.format==fSurface||c.format==fBodyTune||c.id==BW::PairRing;
  return c.kind==Cont&&(c.format==fOffset||c.format==fFine||c.format==fStereo||c.format==fFilterDb||c.format==fEqDb||c.format==fAttackPitch||c.format==fAttackGain||c.format==fBend||c.format==fDistOut||c.format==fTimes||c.format==fDelayPingPong||c.format==fDelayOffset||c.format==fDelaySkew);
}
// How many options a control offers, and what each is called.
unsigned choiceCount(Host& h,const Control& c){return c.kind==Order?effectsInRack(h):c.space==BX?bowChoiceCount(h,c):c.count;}
const char* choiceName(Host& h,const Control& c,unsigned n){return c.space==BX?bowChoiceName(h,c,n):c.names[std::min<unsigned>(n,c.count-1)];}
bool movable(const Control& c){
  if(c.kind!=Cont)return false;
  if(c.space==B)return BW::connectable(c.id,BW::kSpring)||BW::connectable(c.id,0);
  if(c.space==P)return W::modulatable(c.id,0);
  return c.space==F&&SynthFx::target(c.id)>=0;
}
// The list is in effect ID order, while the rack is in playback order.
// Read the live rack once per list, without caching across edits or Sync writes.
struct Effects {
  unsigned present=0,bypass=0;
  Effects()=default;
  explicit Effects(const MusicalSpi::FxRack& rack):bypass(rack.values[SynthFx::kEqRow4][SynthFx::kBypass]){
    for(unsigned id:rack.order){if(!id)break;present|=1u<<id;}
  }
  bool contains(unsigned id)const{return present&(1u<<id);}
  bool on(unsigned id)const{return contains(id)&&!SynthFx::bypassed(bypass,id);}
};
bool effectOn(Host& h,unsigned id){return Effects(h.rack()).on(id);}
// Small text builder: no printf, no heap.
struct Text {
  char* p;char* end;
  Text(char* out,unsigned size):p(out),end(out+size-1){*p=0;}
  Text& s(const char* t){while(*t&&p<end)*p++=*t++;*p=0;return *this;}
  Text& n(int32_t v){char d[11];unsigned k=0;uint32_t u=v<0?uint32_t(-v):uint32_t(v);if(v<0&&p<end)*p++='-';do{d[k++]=char('0'+u%10);u/=10;}while(u);while(k&&p<end)*p++=d[--k];*p=0;return *this;}
  Text& f(float v,unsigned decimals,bool sign=false){
    int32_t m=1;for(unsigned i=0;i<decimals;++i)m*=10;
    const int32_t q=int32_t(nearest(fabsf(v)*float(m)));
    if(q&&v<0)s("-");else if(sign&&q)s("+");
    n(q/m);if(decimals){s(".");int32_t r=q%m;for(int32_t d=m/10;d;d/=10){char c[2]={char('0'+r/d%10),0};s(c);}}
    return *this;
  }
};
void hertz(Text& t,float hz){if(hz>=10000)t.f(hz/1000,0).s("kHz");else if(hz>=1000)t.f(hz/1000,1).s("kHz");else t.f(hz,0).s("Hz");}
void seconds(Text& t,float sec){if(sec<=0)t.s("0ms");else if(sec<1)t.f(sec*1000,0).s("ms");else t.f(sec,sec<10?2:1).s("s");}
void decibels(Text& t,float gain){if(gain<=0)t.s("-inf dB");else t.f(20*log10f(gain),1,true).s("dB");}
float bodyPosition(uint32_t word);
void describe(Host& h,const Control& c,uint32_t word,char* out,unsigned size){
  Text t(out,size);const float v=float(word)*(1.f/65535.f),centre=std::clamp((float(word)-32768.f)/32767.f,-1.f,1.f);
  switch(c.format){
    case fPosition:t.f(1+15*v,1);break;
    case fSpread:t.s("\xf1").f(4*v,1).s(" fr");break;
    case fHarmonics:{const int n=int(nearest(exp2f(8*v)));if(n<=1)t.s("Sine");else t.n(n).s(" harm");break;}
    case fDetune:t.s("\xf1").f(50*v,1).s("c");break;
    case fBeat:t.f(8*v*v,2).s("Hz");break;
    case fOffset:t.f(2400*centre,0,true).s("c");break;
    case fFine:t.f(100*(float(word)-32768.f)/32767.f,0,true).s("c");break;
    case fHz:hertz(t,20*exp2f(9.813781f*v));break;
    case fQ:t.s("Q ").f(.3f*exp2f(4.736966f*v),2);break;
    case fFilterDb:case fEqDb:t.f(12.0412f*std::clamp(2*v-1,-1.f,1.f),1,true).s("dB");break;
    case fTime:seconds(t,Modulators::seconds(uint16_t(word)));break;
    case fLevel:decibels(t,v*v);break;
    case fDegrees:t.f(360*v,0).s(" deg");break;
    case fDrive:t.f(24.08f*v,1,true).s("dB");break;
    case fTune:t.s("x").f(exp2f(3*v),2);break;
    case fRing:t.f(.12f*exp2f(5*v),2).s("s");break;
    case fBodyDb:t.f(18*v,1,true).s("dB");break;
    case fAttackPitch:t.f(1200*W::attackPitchOctaves(uint16_t(word)),0,true).s("c");break;
    // Fades: eighths of a recording frame, shown as time at the attack's rate.
    case fFade:{const float rate=float((h.word(W::AttackFrames)>>14)==W::AttackMono16?W::kLegacyAttackRate:W::kAttackRate),ms=W::attackFadeFrames(uint16_t(word))*1000.f/rate;
      if(!word)t.s("Off");else t.f(ms,ms<10?1:0).s(" ms");break;}
    case fAttackGain:t.f((float(word)-32768.f)*W::kAttackGainDbStep,2,true).s(" dB");break;
    case fStereo:{const float d=2*v-1;if(fabsf(d)<.005f)t.s("Centered");else t.s(d>0?"R +":"L +").f(fabsf(d),2);break;}
    case fWarp:if(W::option(W::WarpMode,uint16_t(h.word(W::WarpMode)))==W::WarpSync)t.s("x").f(1+7*v,2);else t.f(100*v,0).s("%");break;
    case fRate:t.f(.05f*expf(5.991465f*v),2).s("Hz");break;
    case fSmooth:t.f(500*v,0).s("ms");break;
    case fDistDrive:t.f(48.165f*v,1,true).s("dB");break;
    case fDistOut:t.f(word?18.062f*(float(word)-32768.f)/32767.f:0,1,true).s("dB");break;
    case fRoomTime:seconds(t,SynthFx::roomDecay(v));break;
    case fRoomSize:t.f(100*SynthFx::roomScale(v),0).s("%");break;
    case fBpm:t.f(40+200*v,0).s("bpm");break;
    case fChorusHz:t.f(.1f+2.9f*v,2).s("Hz");break;
    case fTimes:t.s("x").f(exp2f(2*(v-.5f)),2);break;
    case fBellHz:hertz(t,SynthFx::eqBellHz(v));break;
    case fLowHz:hertz(t,SynthFx::eqLowHz(v));break;
    case fHighHz:hertz(t,SynthFx::eqHighHz(v));break;
    case fBits:t.f(SynthFx::crusherBits(v),1).s(" bit");break;
    case fCrushHz:hertz(t,SynthFx::crusherHz(v));break;
    // With Sync on the knob picks a note length, and the tempo gives its time.
    case fDelayTime:if(h.fx(SynthFx::kDelayRow2,SynthFx::kDelaySync))t.s(kDelayLengths[SynthFx::delayDivision(word)-1]);else seconds(t,SynthFx::delaySeconds(v));break;
    // The side the repeats start on, and how far they swing.
    case fDelayPingPong:{const float turn=SynthFx::delayTurn(word^0x8000u);if(turn==0)t.s("Off");else t.s(turn>0?"R ":"L ").f(std::max(1.f,100*fabsf(turn)),0).s("%");break;}
    // Which side is late, and by how much.
    case fDelayOffset:{const float late=1000*SynthFx::kDelayOffsetLongest*SynthFx::delayTurn(word^0x8000u);if(late==0)t.s("Off");else t.s(late>0?"R ":"L ").f(fabsf(late),1).s("ms");break;}
    // The side whose repeats take longer, and its time: a note length with Sync on.
    case fDelaySkew:{
      const unsigned stored=word^0x8000u;const bool synced=h.fx(SynthFx::kDelayRow2,SynthFx::kDelaySync);
      if(synced?SynthFx::delaySkewStep(stored)==SynthFx::kDelaySkewNone:word==32768){t.s("Same");break;}
      t.s(SynthFx::delaySkewRight(stored,synced)?"R ":"L ");
      const unsigned time=h.fx(SynthFx::kDelayRow,SynthFx::kDelayTime);
      if(synced)t.s(kDelayLengths[SynthFx::delaySkewDivision(SynthFx::delayDivision(time),stored)-1]);
      else seconds(t,SynthFx::delaySkewSeconds(SynthFx::delaySeconds(float(time)*(1.f/65535.f)),stored));
      break;
    }
    case fDelayTone:if(fabsf(v-.5f)<.004f)t.s("Flat");else if(v<.5f){t.s("Dark ");hertz(t,SynthFx::delayLowHz(v));}else{t.s("Thin ");hertz(t,SynthFx::delayHighHz(v));}break;
    case fGain:if(word==SynthFx::kGainUnity)t.s("0.0dB");else decibels(t,SynthFx::gainOf(v));break;
    case fBend:{const float b=Modulators::bend(uint16_t(word));if(b==0)t.s("Linear");else t.s(b<0?"Fast ":"Slow ").f(100*fabsf(b),0).s("%");break;}
    // SkyBow, as Sync reads the same controls.
    case fAlong:t.f(5+90*v,0).s("%");break;
    case fStringRing:{const float stretch=std::max(0.f,5*v-4);seconds(t,.15f*expf(4.38202663f*v+1.61f*stretch));break;}
    case fStringRelease:seconds(t,v<=.8f?.03f+.7125f*v:.6f*expf(23.028661f*(v-.8f)));break;
    case fHold:if(word>=65535)t.s("Freeze");else t.f(100*v,0).s("%");break;
    case fVolume:t.f(-12+36*v,1,true).s("dB");break;
    case fFine200:t.f(PP::kCents*centre,0,true).s("c");break;
    case fBalance:{const int n=nearest(100*v);if(n==50)t.s("Equal");else if(n<50)t.s("Main ").n(100-2*n).s("%");else t.s("Pair ").n(2*n-100).s("%");break;}
    case fPan:{const int n=nearest(200*v)-100;if(!n)t.s("Center");else t.s(n>0?"Pair R ":"Pair L ").n(n<0?-n:n).s("%");break;}
    // A whole fraction of the string is named beside its harmonic.
    case fTouchPos:{const int node=nearest(6*v);if(fabsf(v-float(node)*(1.f/6))<.002f)t.s("1/").n(node+2).s(" ");t.f(2+6*v,2).s("x");break;}
    case fSurface:{const int n=nearest(200*v)-100;if(!n)t.s("Clean");else t.s(n<0?"Felt ":"Buzz ").n(n<0?-n:n).s("%");break;}
    case fMarbles:{const float fast=std::max(0.f,(v-.8f)*5);if(!word)t.s("Off");else t.f(.5f+29.5f*v+30*fast*fast,1).s("/s");break;}
    case fSpread90:t.f(90*v,0).s("%");break;
    case fBodyMix:if(!word)t.s("Off");else t.f(100*v,0).s("%");break;
    case fBodyTune:t.f(1200*(float(word)-32768.f)*(1.f/32768.f),0,true).s("c");break;
    case fBodyMorph:{const float at=bodyPosition(word);const unsigned bank=std::min<unsigned>(unsigned(at),5);const int mix=nearest(100*(at-float(bank)));
      if(!mix||bank==5)t.s(kBodyBanks[bank]);else if(mix>=100)t.s(kBodyBanks[bank+1]);else t.s("\x1a").s(kBodyShort[bank+1]).s(" ").n(mix).s("%");break;}
    case fBodyDecay:t.f(.1f*exp2f(float(word)*(1.f/11500)),2).s("s");break;
    default:t.f(100*v,0).s("%");break;
  }
}
// ---- Pickers: Basic Shapes or an installed table; a built-in attack or an installed recording.
bool setWord(Host& h,unsigned id,uint32_t value,bool quiet);
void say(const char* text);
unsigned pickFixed(const Control& c){return c.id==1?1:3;}
const char* pickerTitle(const Control& c){return c.id==1?"Table":"Attack sound";}
uint32_t tableWord(Host& h){return h.word(W::TableLow)|h.word(W::TableHigh)<<16;}
uint32_t attackCrcWord(Host& h){return h.word(W::AttackCrcLow)|h.word(W::AttackCrcHigh)<<16;}
int pickCount(Host& h,const Control& c){const int n=h.assets(c.id);return int(pickFixed(c))+(n>0?n:0);}
// The sound's own option: -1 while it is being looked for, -2 when its asset is not installed.
int pickCurrent(Host& h,const Control& c){
  if(c.id==1){const uint32_t crc=tableWord(h);if(!crc)return 0;const int at=h.findAsset(1,crc,0);return at<0?at:1+at;}
  const unsigned shape=W::option(W::TransientShape,uint16_t(h.word(W::TransientShape)));
  if(shape<3)return int(shape);
  const int at=h.findAsset(2,attackCrcWord(h),h.word(W::AttackFrames));return at<0?at:3+at;
}
bool pickName(Host& h,const Control& c,int option,Text& t){
  if(option<0)return false;
  if(c.id==1&&option==0){t.s("Basic Shapes");return true;}
  if(c.id==2&&option<3){t.s(kAttacks[option]);return true;}
  Asset a;if(!h.asset(c.id,unsigned(option)-pickFixed(c),a))return false;
  t.s(a.name);return true;
}
// Plays an option, or the sound's words as the list was opened, once the
// board is free: the table and recording words load if they differ, then the
// attack shape is set. An option whose name is still being read waits for it.
constexpr uint32_t kPreviewDwellMs=250,kJobPatienceMs=4000;
void serviceAssets(Host& h){
  auto& j=s->job;const auto& p=s->picker;
  if(!j.active||h.assetBusy())return;
  if(s->now-j.at>kJobPatienceMs){j={};say("Not available now");return;}
  const Control& c=controls[j.control];
  const auto arrived=[&]{return tableWord(h)==j.table&&attackCrcWord(h)==j.crc&&h.word(W::AttackFrames)==j.descriptor;};
  if(!j.loading){
    j.table=tableWord(h);j.crc=attackCrcWord(h);j.descriptor=uint16_t(h.word(W::AttackFrames));j.shape=uint16_t(h.word(W::TransientShape));
    const int option=j.option;
    if(j.restore||option==p.original){j.table=p.table;j.crc=p.crc;j.descriptor=p.descriptor;j.shape=p.shape;}
    else if(c.id==2&&option<3)j.shape=uint16_t(W::optionValue(W::TransientShape,unsigned(option))); // A built-in is a setting.
    else if(c.id==1&&option==0)j.table=0;
    else{
      Asset a;if(!h.asset(c.id,unsigned(option)-pickFixed(c),a))return;
      if(c.id==1)j.table=a.crc;else{j.crc=a.crc;j.descriptor=a.descriptor;j.shape=uint16_t(W::optionValue(W::TransientShape,3));}
    }
    j.loading=true;
    if(!arrived()&&!h.useAssets(j.table,j.descriptor,j.crc)){j={};say(c.id==1?"Table did not load":"Attack did not load");}
    return;
  }
  // The board kept what it had: say so rather than ask again.
  if(!arrived()){j={};say(c.id==1?"Table did not load":"Attack did not load");return;}
  const uint16_t shape=j.shape;j={};
  setWord(h,W::TransientShape,shape,false);
}
// A ratio's two numbers: LunaWave keeps a word each, SkyBow both in one.
unsigned ratioPart(Host& h,const Control& c,unsigned field){return c.space==BX?bowRatio(h,field):unsigned(h.word(c.id+field));}
unsigned ratioLimit(const Control& c){return c.space==BX?16:32;}
void value(Host& h,const Control& c,char* out,unsigned size){
  Text t(out,size);
  if(c.kind==Pick&&c.id==3){t.s(kExciterNames[bowExciter(h)]);return;}
  if(c.kind==Pick){
    h.assets(c.id); // Showing the row starts reading its list.
    if(h.assetBusy()||(s&&s->job.active)){t.s("Loading...");return;}
    const int option=pickCurrent(h,c);
    if(!pickName(h,c,option,t))t.s(option==-2?"Missing":"...");
    return;
  }
  if(c.kind==Choice||c.kind==Raw||c.kind==Preset)t.s(choiceName(h,c,choice(h,c)));
  else if(c.kind==Order){
    // An effect that is not in the rack has no place in it.
    const unsigned place=effectPlace(h),n=effectsInRack(h);
    if(place<n)t.n(int32_t(place+1)).s(" of ").n(int32_t(n));else t.s("-");
  }else if(c.kind==Ratio)t.n(int32_t(ratioPart(h,c,0))).s(":").n(int32_t(ratioPart(h,c,1)));
  else if(c.kind==Cont)describe(h,c,raw(h,c),out,size);
}

// ---- Motion: routes and the preview of what they do ------------------------
struct RouteView { uint8_t source; int32_t depth; };
void lookRoute(Host& h,unsigned slot){const uint32_t key=h.word(kRouteWords+2*slot);s->routeSource[slot]=uint8_t(key>>8&15);s->routeDestination[slot]=uint8_t(key);s->routeBypassed[slot]=uint8_t(key>>12&1);s->routeRange[slot]=uint8_t(W::keyRange(key));s->routeDepth[slot]=int32_t(h.word(kRouteWords+2*slot+1))-65536;}
// Only the slots in use are read; the ones a shorter table left behind are cleared.
void lookBow(Host& h);
void lookRoutes(Host& h){
  if(s->bow){lookBow(h);return;}
  const unsigned span=std::min<unsigned>(h.routes(),W::kRoutes);
  for(unsigned i=0;i<span;++i)lookRoute(h,i);
  for(unsigned i=span;i<s->span;++i){s->routeSource[i]=W::SourceCount;s->routeDestination[i]=0;s->routeBypassed[i]=0;s->routeRange[i]=0;s->routeDepth[i]=0;}
  s->span=uint16_t(span);
}
// The routes for a visit that only shows them. SkyBow's list is a pass in progress (lookBowSome).
void lookBowSome(Host& h,unsigned targets);
constexpr unsigned kLookTargets=9;  // Controls read on each visit: a pass in six.
void lookSome(Host& h){if(s->bow){s->b->rowsValid=false;lookBowSome(h,kLookTargets);}else lookRoutes(h);}
void look(Host& h){s->in=h.sources();lookSome(h);}
// The rack's connections, as a modifier names them: after the voice's own.
// A rack connection's address among a sound's connections: LunaWave's follow
// its routes; SkyBow's are matrix cells, the delay's after the rest.
unsigned rackConnection(unsigned target,unsigned source){const unsigned index=target*SynthFx::kSources+source;return s->bow?PM::rackCellAt(index):W::kRackConnection+index;}
unsigned rackIndex(unsigned c){return s->bow?PM::rackIndex(c):c-W::kRackConnection;}
RouteView patchRoute(Host&,unsigned slot){return {s->routeSource[slot],s->routeDepth[slot]};}
unsigned patchDestination(Host&,unsigned slot){return s->routeDestination[slot];}
// The snapshot's slots past the span are clear, so loops over it stop there,
// or after the route being given a depth if that lies beyond. A sound uses few
// of its 64 slots, and the rows' meters walk them for every visible row.
unsigned routeSpan(){return std::max<unsigned>(s->span,s->liveRoute>=0&&!s->liveRack?unsigned(s->liveRoute)+1:0u);}
bool patchRouteUsed(Host& h,unsigned slot){const auto r=patchRoute(h,slot);return r.source<W::SourceEnd&&r.source!=W::SourceCount&&(r.depth||(s->liveRoute==int(slot)&&!s->liveRack));}
int heldAt(unsigned connection){for(unsigned i=0;i<s->parkedCount;++i)if(s->parked[i].connection==connection)return int(i);return -1;}
bool rackRouteUsed(const MusicalSpi::FxRack& rack,unsigned target,unsigned source){
  return rack.routes[target][source]||(s->liveRack&&s->liveRoute==int(target*SynthFx::kSources+source))||heldAt(rackConnection(target,source))>=0;
}
float tilted(float v,unsigned mode){return mode==SynthFx::kTiltEitherWay?fabsf(v):mode==SynthFx::kTiltPositive?std::max(v,0.f):mode==SynthFx::kTiltNegative?std::max(-v,0.f):v;}
float sourceValue(Host& h,unsigned source,const Sources& in){
  switch(source){
    case W::Velocity:return s->velocity;case W::Pressure:return in.held?in.pressure:0;case W::ReleaseVelocity:return s->held?0:s->release;
    case W::TiltX:return tilted(in.tiltX,h.fx(SynthFx::kShared,SynthFx::kTiltX));case W::TiltY:return tilted(in.tiltY,h.fx(SynthFx::kShared,SynthFx::kTiltY));
    case W::Envelope1:return s->mod[0].env;case W::Lfo1:return s->mod[0].lfo;case W::Envelope2:return s->mod[1].env;case W::Lfo2:return s->mod[1].lfo;
    case W::Joystick:return in.joystick;case W::Pedal:return in.pedal;
    case W::KeyTracking:return in.keyTracking;default:return 0;
  }
}
// Whether a source swings both ways, as it comes or in a connection's range.
bool bipolar(Host& h,unsigned source,unsigned range=Modulation::SourceRange){
  if(range)return range==Modulation::Bipolar;
  if(source==W::TiltX)return !h.fx(SynthFx::kShared,SynthFx::kTiltX);
  if(source==W::TiltY)return !h.fx(SynthFx::kShared,SynthFx::kTiltY);
  if(source==W::Lfo1)return !modWord(h,0,14);
  if(source==W::Lfo2)return !modWord(h,1,14);
  return source==W::Joystick||source==W::Spring;
}
// What a connection reads of its source now.
float rangedValue(Host& h,unsigned source,unsigned range,const Sources& in){
  Modulation::Sources all;all.value[source]=sourceValue(h,source,in);
  for(unsigned b=0;b<2;++b){all.level[b]=s->mod[b].level;all.unipolar[b]=s->config[b].unipolar;}
  return Modulation::read(all,source,range);
}
// The rack's connections are depth words: a depth and a range.
int32_t fxDepth(Host& h,unsigned target,unsigned source){return Modulation::wordDepth(h.fxRoute(target,source));}
// Where a control sits now, with its routes applied to what the player is doing.
struct Travel { float base,low,high,now; unsigned routes; };
// What a control's connections add up to: now, and at most either way.
struct Reach {
  float sum=0,up=0,down=0;unsigned routes=0;
  void add(Host& h,unsigned source,unsigned range,int32_t depth){
    const float d=float(depth)*(1.f/65536.f);sum+=d*rangedValue(h,source,range,s->in);++routes;
    if(bipolar(h,source,range)){up+=fabsf(d);down+=fabsf(d);}else if(d>0)up+=d;else down-=d;
  }
};
void bowReachOf(Host& h,unsigned target,Reach& reach);
Travel travel(Host& h,const Control& c){
  Travel t{float(raw(h,c))*(1.f/65535.f),0,0,0,0};
  if(c.kind!=Cont){t.low=t.high=t.now=t.base;return t;}
  Reach r;
  if(c.space==P){for(unsigned i=0,n=routeSpan();i<n;++i)if(patchDestination(h,i)==c.id&&patchRouteUsed(h,i)&&!s->routeBypassed[i]){const auto route=patchRoute(h,i);r.add(h,route.source,s->routeRange[i],route.depth);}}
  else if(c.space==F){const int target=SynthFx::target(c.id);if(target>=0)for(unsigned k=0;k<SynthFx::kSources;++k)if(const int32_t word=h.fxRoute(unsigned(target),k))r.add(h,kRackSources[k],Modulation::wordRange(word),Modulation::wordDepth(word));}
  else if(c.space==B)bowReachOf(h,c.id,r);
  t.routes=r.routes;
  t.low=std::clamp(t.base-r.down,0.f,1.f);t.high=std::clamp(t.base+r.up,0.f,1.f);t.now=std::clamp(t.base+r.sum,0.f,1.f);
  return t;
}
float live(Host& h,unsigned control){return travel(h,controls[control]).now;}
unsigned routesFrom(Host& h,unsigned source){unsigned n=0;
  if(s->bow){for(unsigned i=0;i<s->b->linkCount;++i){const BowLink& l=s->b->links[i];n+=!l.held&&l.depth&&unsigned(Modulation::fromPhysical(BW::cellSource(l.cell)))==source;}return n;}
  for(unsigned i=0,end=routeSpan();i<end;++i){const auto r=patchRoute(h,i);if(r.source==source&&r.depth)++n;}return n;}
unsigned connectionCount(Host& h){
  unsigned n=s->bow?s->b->linkCount:0u;
  if(!s->bow)for(unsigned i=0,end=routeSpan();i<end;++i)n+=patchRouteUsed(h,i);
  const auto& rack=h.rack();
  for(unsigned t=0;t<SynthFx::kTargets;++t)
    for(unsigned k=0;k<SynthFx::kSources;++k)n+=rackRouteUsed(rack,t,k);
  return n;
}
int controlForPatch(unsigned id){for(unsigned i=0;i<cCount;++i)if(controls[i].kind==Cont&&controls[i].space==P&&controls[i].id==id)return int(i);return -1;}
int controlForRack(unsigned id){for(unsigned i=0;i<cCount;++i)if(controls[i].kind==Cont&&controls[i].space==F&&controls[i].id==id)return int(i);return -1;}
void say(const char* text){s->notice=text;s->noticeUntil=s->now+1600;}
bool noticing(){return *s->notice&&int32_t(s->noticeUntil-s->now)>0;}

// ---- Undo ------------------------------------------------------------------
void gesture(unsigned what){++s->group;s->groupWhat[s->group&31]=uint8_t(what);}
void record(uint8_t kind,unsigned id,uint32_t before,int32_t extra=0){
  if(s->b)s->b->rowsValid=false;  // What a page shows can follow any change.
  for(unsigned i=s->changes;i&&s->journal[i-1].group==s->group;--i)if(s->journal[i-1].kind==kind&&s->journal[i-1].id==id)return;
  if(s->changes==kJournal){memmove(s->journal,s->journal+1,sizeof(Change)*(kJournal-1));--s->changes;}
  s->journal[s->changes++]={kind,s->group,uint16_t(id),before,extra};
}
// Every edit goes through these: they remember what was there, then ask the host.
bool refused(Host& h){if(h.budgetRejected())say("DSP budget full");else say("Not available now");return false;}
// quiet: a glide. A busy link is tried again without a notice; the budget still speaks.
bool refusedQuietly(Host& h){if(h.budgetRejected())say("DSP budget full");return false;}
bool setWord(Host& h,unsigned id,uint32_t value,bool quiet=false){
  const uint32_t before=word(h,id);if(before==value)return true;
  if(!edit(h,id,value))return quiet?refusedQuietly(h):refused(h);
  record(kWord,id,before);return true;
}
bool setRoute(Host& h,unsigned slot,unsigned source,unsigned destination,int32_t depth){
  const uint32_t key=h.word(kRouteWords+2*slot);const int32_t before=int32_t(h.word(kRouteWords+2*slot+1))-65536;
  // A route edited in place stays bypassed if it was, and keeps its curve and range.
  const bool same=source!=W::SourceCount&&depth&&(key&0xfffu)==W::routeKey(source,destination);
  const bool bypassed=same&&(key>>12&1);
  const uint32_t next=source==W::SourceCount?uint32_t(W::SourceCount)<<8:W::routeKey(source,destination,bypassed,same?W::keyCurve(key):0,same?W::keyRange(key):0);
  if(key==next&&before==depth)return true;
  if(!h.route(slot,next,depth))return refused(h);
  record(kRoute,slot,key,before);lookRoute(h,slot);return true;
}
bool setFx(Host& h,unsigned id,uint32_t value,bool quiet=false){
  const uint16_t before=h.fx(id/4,id%4);if(before==value)return true;
  if(!h.setFx(id/4,id%4,uint16_t(value)))return quiet?refusedQuietly(h):refused(h);
  record(kFxValue,id,before);return true;
}
bool setFxWord(Host& h,unsigned target,unsigned source,int32_t word){
  const int32_t before=h.fxRoute(target,source);if(before==word)return true;
  if(!h.setFxRoute(target,source,word))return refused(h);
  record(kFxRoute,target*SynthFx::kSources+source,0,before);return true;
}
// A new depth keeps the connection's range.
bool setFxRoute(Host& h,unsigned target,unsigned source,int32_t depth){return setFxWord(h,target,source,Modulation::depthWord(depth,Modulation::wordRange(h.fxRoute(target,source))));}
bool setOrder(Host& h,const uint8_t* order){
  const uint32_t before=MusicalSpi::fxOrder(h.rack());
  if(!h.setFxOrder(order))return refused(h);
  record(kFxOrder,0,before);return true;
}
bool setControl(Host& h,const Control& c,uint32_t value,bool quiet=false){
  if(c.space==B)return setBowBase(h,c.id,value,quiet);
  if(c.space==F){
    if(c.format==fDelayPingPong)value=SynthFx::delayPingPongWord(value);
    if(c.format==fDelayOffset||c.format==fDelaySkew)value=SynthFx::delayKnob(value);
    return setFx(h,c.id,c.format==fDistOut?std::max<uint32_t>(1,value):value,quiet);
  }
  return setWord(h,wordOf(c),c.format==fAttackGain?value^0x8000u:value,quiet);
}
#include "sound_editor_skybow.h"
// ---- Matrix: bypass and modifiers -----------------------------------------
// A connection is named as a modifier names it. LunaWave: a route slot (0..63)
// or a rack connection (kRackConnection + target * kSources + source). SkyBow:
// its matrix cell, which numbers the rack's connections the same way.
unsigned connectionOf(const Row& row){return row.kind==rRoute?row.a:rackConnection(row.a,row.b);}
bool onRack(unsigned c){return s->bow?PM::rackCell(c):c>=W::kRackConnection;}
unsigned rackTarget(unsigned c){return rackIndex(c)/SynthFx::kSources;}
unsigned rackColumn(unsigned c){return rackIndex(c)%SynthFx::kSources;}
bool connectionInUse(Host& h,unsigned c){
  if(onRack(c))return rackRouteUsed(h.rack(),rackTarget(c),rackColumn(c));
  if(s->bow)return c<PM::kMoreRack&&(bowDepth(h,c).depth||heldAt(c)>=0||(s->liveRoute==int(c)&&!s->liveRack));
  return c<W::kRoutes&&patchRouteUsed(h,c);
}
unsigned connectionSource(Host& h,unsigned c){return onRack(c)?kRackSources[rackColumn(c)]:s->bow?unsigned(Modulation::fromPhysical(BW::cellSource(c))):patchRoute(h,c).source;}
bool bypassed(Host& h,unsigned c){
  if(onRack(c))return !h.fxRoute(rackTarget(c),rackColumn(c))&&heldAt(c)>=0;
  return s->bow?!bowDepth(h,c).depth&&heldAt(c)>=0:s->routeBypassed[c]!=0;
}
// A rack connection's depth word, bypassed or not.
int32_t rackWord(Host& h,unsigned c){const int32_t word=h.fxRoute(rackTarget(c),rackColumn(c));const int held=heldAt(c);return word||held<0?word:s->parked[held].word;}
int32_t connectionDepth(Host& h,unsigned c){
  if(onRack(c))return Modulation::wordDepth(rackWord(h,c));
  if(!s->bow)return patchRoute(h,c).depth;
  const BowDepth d=bowDepth(h,c);const int held=heldAt(c);
  return d.depth||held<0?d.depth:Modulation::wordDepth(s->parked[held].word);
}
// The control a connection moves, or -1.
int connectionControl(Host& h,unsigned c){
  if(onRack(c))return controlForRack(SynthFx::kTargetIds[rackTarget(c)]);
  return s->bow?controlForBow(BW::cellTarget(c)):controlForPatch(patchDestination(h,c));
}
// The rack runs once for every note: its modifiers read the global sources,
// except input gain's, which each voice applies. SkyBow's body is shared too.
bool globalOnly(unsigned c){return onRack(c)?rackTarget(c)!=W::kRackInputTarget:s->bow&&c>=PM::kBody&&c<PM::kContour;}
unsigned modifierSourceCount(unsigned c){return globalOnly(c)?SynthFx::kSources:sizeof(kPatchSources);}
unsigned modifierSource(unsigned c,unsigned index){return globalOnly(c)?kRackSources[index]:kPatchSources[index];}
// A modifier, wherever its sound keeps it: LunaWave in two words, SkyBow in three of its matrix.
struct Mod {
  uint16_t connection=0;uint8_t source=W::SourceCount,curve=0;int32_t depth=0;
  Mod()=default;
  Mod(unsigned connection,unsigned source,unsigned curve,int32_t depth):connection(uint16_t(connection)),source(uint8_t(source)),curve(uint8_t(curve)),depth(depth){}
};
Mod modifierAt(Host& h,unsigned i){
  if(s->bow){
    const uint16_t* w=h.bowMatrix().modifier(i);
    return w[0]?Mod{w[0]-1u,unsigned(Modulation::fromPhysical(w[1]&15)),unsigned(w[1]>>4),int16_t(w[2])}:Mod{};
  }
  const uint32_t key=h.word(W::kMatrixBase+2*i);
  return {(key&63)|((key>>13)&3)<<6,(key>>6)&15,(key>>10)&7,int32_t(h.word(W::kMatrixBase+2*i+1))-32768};
}
// A modifier on a connection that is gone holds nothing, and its slot is free.
bool modifierLive(Host& h,const Mod& m){return m.source!=W::SourceCount&&connectionInUse(h,m.connection);}
unsigned modifiersOn(Host& h,unsigned c){unsigned n=0;for(unsigned i=0;i<W::kModifiers;++i){const auto m=modifierAt(h,i);n+=m.source!=W::SourceCount&&m.connection==c;}return n;}
int nthModifier(Host& h,unsigned c,unsigned n){for(unsigned i=0;i<W::kModifiers;++i){const auto m=modifierAt(h,i);if(m.source!=W::SourceCount&&m.connection==c&&!n--)return int(i);}return -1;}
int freeModifier(Host& h){for(unsigned i=0;i<W::kModifiers;++i)if(!modifierLive(h,modifierAt(h,i)))return int(i);return -1;}
void putModifier(PM::Patch& matrix,unsigned i,const Mod& m){
  uint16_t* w=matrix.words+PM::kAssignments+3*i;
  if(m.source==W::SourceCount){w[0]=w[1]=w[2]=0;return;}
  w[0]=uint16_t(m.connection+1);w[1]=uint16_t(unsigned(std::max(0,physicalSource(m.source)))|unsigned(m.curve)<<4);w[2]=uint16_t(int16_t(m.depth));
}
// LunaWave, two words: a modifier coming into use is named before its depth,
// one being removed loses its depth first, so every word on the way is a valid
// sound. SkyBow's matrix changes as one.
bool setModifier(Host& h,unsigned i,const Mod& m){
  if(s->bow)return editMatrix(h,[&](PM::Patch& matrix){putModifier(matrix,i,m);});
  const unsigned at=W::kMatrixBase+2*i;const uint32_t key=W::modifierKey(m.connection,m.source,m.curve),depth=uint32_t(m.depth+32768);
  if(m.source==W::SourceCount)return setWord(h,at+1,depth)&&setWord(h,at,key);
  return setWord(h,at,key)&&setWord(h,at+1,depth);
}
// A modifier in use given another depth, or another source or curve. quiet: a glide.
bool setModifierDepth(Host& h,unsigned i,int32_t depth,bool quiet=false){
  if(!s->bow)return setWord(h,W::kMatrixBase+2*i+1,uint32_t(depth+32768),quiet);
  Mod m=modifierAt(h,i);m.depth=depth;
  if(!quiet)return setModifier(h,i,m);
  // A busy link tries again on the next visit, without a notice.
  auto& b=*s->b;b.matrixWas=h.bowMatrix();b.matrixNext=b.matrixWas;putModifier(b.matrixNext,i,m);
  if(!memcmp(&b.matrixNext,&b.matrixWas,sizeof(PM::Patch)))return true;
  if(!h.setBowMatrix(b.matrixNext)){if(h.budgetRejected())say("DSP budget full");return false;}
  record(kMatrix,PM::kAssignments+3*i+2,b.matrixWas.words[PM::kAssignments+3*i+2]);return true;
}
bool setModifierKey(Host& h,unsigned i,const Mod& m){
  return s->bow?setModifier(h,i,m):setWord(h,W::kMatrixBase+2*i,W::modifierKey(m.connection,m.source,m.curve));
}
void clearModifiersOn(Host& h,unsigned c){
  // SkyBow: a connection that goes takes its curve with it too.
  if(s->bow){editMatrix(h,[&](PM::Patch& matrix){moveCell(matrix,c);});return;}
  for(unsigned i=0;i<W::kModifiers;++i){const auto m=modifierAt(h,i);if(m.source!=W::SourceCount&&m.connection==c)setModifier(h,i,Mod{});}
}
// Takes a connection away, bypassed or not, with its curve and modifiers. The
// caller starts the gesture. One that was bypassed leaves its waiting depth for
// Undo, which brings it back switched on.
bool removeConnection(Host& h,unsigned c){
  const int held=heldAt(c);const int32_t waiting=held<0?0:s->parked[held].word;
  if(onRack(c)){
    const unsigned t=rackTarget(c),k=rackColumn(c);
    if(!setFxWord(h,t,k,0))return false;
    if(Modulation::wordDepth(waiting))record(kFxRoute,t*SynthFx::kSources+k,0,waiting);
  }else if(s->bow){
    if(!setBowDepth(h,c,0,0))return false;
    if(Modulation::wordDepth(waiting))recordBowDepth(h,c,Modulation::wordDepth(waiting),Modulation::wordRange(waiting));
  }else{
    // Its modifiers go first: Undo puts the route back before them.
    clearModifiersOn(h,c);
    if(!setRoute(h,c,W::SourceCount,0,0))return false;
    say("Motion removed");return true;
  }
  if(const int still=heldAt(c);still>=0)s->parked[still]=s->parked[--s->parkedCount];
  clearModifiersOn(h,c);if(s->bow)lookBow(h);
  say("Motion removed");return true;
}
// Bypass keeps a connection's depth and modifiers but stops it moving; a save
// leaves it out. A route carries its own bypass; an FX connection's depth
// waits in the session while the board holds 0.
void toggleBypass(Host& h,unsigned c){
  gesture(252);
  if(onRack(c)){
    const unsigned t=rackTarget(c),k=rackColumn(c);const int32_t word=h.fxRoute(t,k);const int held=heldAt(c);
    if(word){
      if(s->parkedCount>=kHeld){say("Too many bypassed");return;}
      if(setFxRoute(h,t,k,0)){s->parked[s->parkedCount++]={uint16_t(c),word};say("Bypassed");}
    }else if(held>=0&&setFxWord(h,t,k,s->parked[held].word)){s->parked[held]=s->parked[--s->parkedCount];say("On");}
    return;
  }
  if(s->bow){
    if(bowDepth(h,c).depth){if(bowHold(h,c)&&heldAt(c)>=0)say("Bypassed");}
    else if(heldAt(c)>=0&&bowRelease(h,c))say("On");
    lookBow(h);return;
  }
  const uint32_t key=h.word(kRouteWords+2*c);const int32_t depth=patchRoute(h,c).depth;const bool was=key>>12&1;
  if(!h.route(c,key^1u<<12,depth)){refused(h);return;}
  record(kRoute,c,key,depth);lookRoute(h,c);say(was?"On":"Bypassed");
}
// A route's curve: how it reads its source. Rack connections have none.
unsigned routeCurveOf(Host& h,unsigned c){return onRack(c)?0:s->bow?bowCurve(h,c):W::keyCurve(h.word(kRouteWords+2*c));}
bool setRouteCurve(Host& h,unsigned c,unsigned curve){
  if(onRack(c)||curve>W::kMatrixCurves)return false;
  if(s->bow)return routeCurveOf(h,c)==curve||setBowCurve(h,c,curve);
  const uint32_t key=h.word(kRouteWords+2*c);const int32_t depth=patchRoute(h,c).depth;
  if(W::keyCurve(key)==curve)return true;
  if(!h.route(c,W::withKeyCurve(key,curve),depth))return refused(h);
  record(kRoute,c,key,depth);lookRoute(h,c);return true;
}
// The ranges a connection offers: an LFO can follow its own switch; the rest
// rise from nothing as they come, or swing about their middle.
bool hasRange(Host& h,unsigned c){return Modulation::ranged(connectionSource(h,c));}
unsigned rangeCount(Host& h,unsigned c){return Modulation::lfoBank(connectionSource(h,c))>=0?3:2;}
unsigned bowRangeOf(Host& h,unsigned c){const BowDepth d=bowDepth(h,c);const int held=heldAt(c);return d.depth||held<0?d.range:Modulation::wordRange(s->parked[held].word);}
unsigned connectionRange(Host& h,unsigned c){
  const unsigned range=onRack(c)?Modulation::wordRange(rackWord(h,c)):s->bow?bowRangeOf(h,c):s->routeRange[c];
  return rangeCount(h,c)==2&&range==Modulation::Unipolar?unsigned(Modulation::SourceRange):range;
}
const char* rangeName(Host& h,unsigned c){
  const unsigned range=connectionRange(h,c);
  return range==Modulation::Bipolar?"Bipolar":range==Modulation::Unipolar||rangeCount(h,c)==2?"Unipolar":"As LFO";
}
bool setConnectionRange(Host& h,unsigned c,unsigned range){
  if(range>=rangeCount(h,c))return false;
  if(connectionRange(h,c)==range)return true;
  if(onRack(c)){
    const int32_t word=Modulation::depthWord(connectionDepth(h,c),range);
    if(!h.fxRoute(rackTarget(c),rackColumn(c))){const int held=heldAt(c);if(held<0)return false;s->parked[held].word=word;return true;}
    return setFxWord(h,rackTarget(c),rackColumn(c),word);
  }
  if(s->bow){
    const BowDepth d=bowDepth(h,c);
    if(!d.depth){const int held=heldAt(c);if(held<0)return false;s->parked[held].word=Modulation::depthWord(Modulation::wordDepth(s->parked[held].word),range);return true;}
    return setBowDepth(h,c,d.depth,range);
  }
  const uint32_t key=h.word(kRouteWords+2*c);const int32_t depth=patchRoute(h,c).depth;
  if(!h.route(c,W::withKeyRange(key,range),depth))return refused(h);
  record(kRoute,c,key,depth);lookRoute(h,c);return true;
}
// The table and the attack sample are assets a sound refers to, not settings: no edit here changes them.
bool asset(unsigned word){return word==W::TableLow||word==W::TableHigh||(word>=W::AttackFrames&&word<=W::AttackCrcHigh);}
void capture(Host& h,W::Patch& out){out=W::Patch{};for(unsigned i=0;i<W::kWords;++i)W::setWord(out,i,h.word(i));}
// SkyBow's copies are made as they are needed: false when there is no memory for one.
bool captureBow(Host& h,std::unique_ptr<BowSnap>& out){
  if(!out)out.reset(new(std::nothrow) BowSnap);
  if(!out){say("Not enough memory");return false;}
  captureBow(h,*out);return true;
}
void startMorph(unsigned kind,bool rack){s->morph=uint8_t(kind);s->morphAt=0;s->morphRefused=s->morphDone=s->morphWaits=0;s->morphPasses=0;s->morphRack=rack;}
enum : uint8_t { mNone, mToOpened, mToEdited, mToTarget, mToReplaced };
const W::Patch& morphTarget(){return s->morph==mToOpened?s->opened:s->morph==mToEdited?s->edited:s->morph==mToReplaced?s->replaced:s->target;}
const BowSnap* bowMorphTarget(){auto& b=*s->b;return s->morph==mToOpened?&b.opened:s->morph==mToEdited?b.edited.get():s->morph==mToReplaced?b.replaced.get():b.target.get();}
// SkyBow's sound moved to a whole copy: its matrix and Sample exciter first,
// then its words a few a visit, as LunaWave's are.
void serviceBowMorph(Host& h){
  const BowSnap* target=bowMorphTarget();
  if(!target){s->morph=mNone;return;}
  const auto wait=[&]{h.budgetRejected();if(++s->morphWaits>300){s->morph=mNone;s->b->target.reset();say("Could not restore it");}};
  if(s->morphAt==0&&!s->morphPasses){
    if(memcmp(&h.bowMatrix(),&target->matrix,sizeof(PM::Patch))&&!h.setBowMatrix(target->matrix)){wait();return;}
    if((h.bowSample()==2)!=target->sample&&(!target->sample||h.bowSample())&&!h.setBowSample(target->sample)){wait();return;}
    s->morphWaits=0;
  }
  unsigned sent=0;
  for(unsigned scanned=0;scanned<96&&sent<6&&s->morphAt<BW::kCount;++scanned){
    const unsigned at=s->morphAt;const uint32_t want=BW::word(target->sound,at);
    if(h.bow(at)!=want){
      if(h.setBow(at,want)){++sent;++s->morphDone;s->morphWaits=0;s->b->rowsValid=false;}
      // Refused for the budget: leave it for the next pass. Otherwise the link is busy: wait here.
      else if(h.budgetRejected()||++s->morphWaits>300){++s->morphRefused;s->morphWaits=0;}
      else return;
    }
    ++s->morphAt;
  }
  if(s->morphAt<BW::kCount)return;
  if(s->morphRefused&&s->morphDone&&++s->morphPasses<8){s->morphAt=0;s->morphRefused=s->morphDone=0;return;}
  if(s->morphRefused)say("Some settings did not fit");
  s->morph=mNone;s->dirtyWord=0;s->b->target.reset();
}
// Bring the live sound to a whole patch a few words per visit. An edit the DSP
// estimate refuses waits for the next pass, when cheaper settings are in; a
// busy link is simply tried again.
void serviceMorph(Host& h){
  if(!s->morph)return;
  if(s->morphRack){
    if(!h.setRack(s->morph==mToOpened?s->rackOpened:s->rackEdited)){h.budgetRejected();if(++s->morphWaits>300){s->morph=mNone;say("Could not restore FX");}return;}
    s->morphRack=false;s->morphWaits=0;
  }
  if(s->bow){serviceBowMorph(h);return;}
  const W::Patch& target=morphTarget();unsigned sent=0;
  for(unsigned scanned=0;scanned<64&&sent<6&&s->morphAt<W::kEdits+W::kRoutes;++scanned){
    const unsigned at=s->morphAt;bool ok=true,tried=false;
    if(asset(at)){}
    else if(at<W::kEdits){const uint32_t want=W::word(target,at);if(h.word(at)!=want){ok=h.edit(at,want);tried=true;}}
    else{
      const unsigned slot=at-W::kEdits;const auto& r=target.routes[slot];const uint32_t key=W::word(target,W::kEdits+2*slot);
      if(h.word(kRouteWords+2*slot)!=key||int32_t(h.word(kRouteWords+2*slot+1))-65536!=r.depth){ok=h.route(slot,key,r.depth);tried=true;}
    }
    if(tried&&ok){++sent;++s->morphDone;s->morphWaits=0;if(at>=W::kEdits)lookRoute(h,at-W::kEdits);}
    else if(tried){
      // Refused for the budget: leave it for the next pass. Otherwise the link is busy: wait here.
      if(h.budgetRejected()||++s->morphWaits>300){++s->morphRefused;s->morphWaits=0;}
      else return;
    }
    ++s->morphAt;
  }
  if(s->morphAt<W::kEdits+W::kRoutes)return;
  // A pass that changed nothing cannot finish what was refused.
  if(s->morphRefused&&s->morphDone&&++s->morphPasses<8){s->morphAt=0;s->morphRefused=s->morphDone=0;return;}
  if(s->morphRefused)say("Some settings did not fit");
  s->morph=mNone;s->dirtyWord=0;
}
bool revert(Host& h,uint8_t group);
void undo(Host& h){
  if(!s->changes){say("Nothing to undo");return;}
  if(s->morph){say("One moment...");return;}
  const uint8_t group=s->journal[s->changes-1].group;
  if(!revert(h,group)){say("Busy. Undo again");return;}
  say("Undone");s->dirtyWord=0;
}
// Takes back a gesture's changes, newest first. False: the link was busy, and
// the rest of the step waits for another try.
bool revert(Host& h,uint8_t group){
  if(s->b)s->b->rowsValid=false;
  // SkyBow's matrix goes back as one: every word of it this gesture changed.
  if(s->bow){
    auto& b=*s->b;b.matrixNext=h.bowMatrix();bool any=false;
    for(unsigned i=s->changes;i&&s->journal[i-1].group==group;--i)if(s->journal[i-1].kind==kMatrix){b.matrixNext.words[s->journal[i-1].id]=uint16_t(s->journal[i-1].before);any=true;}
    if(any&&memcmp(&b.matrixNext,&h.bowMatrix(),sizeof(PM::Patch))&&!h.setBowMatrix(b.matrixNext)&&!h.budgetRejected())return false;
  }
  while(s->changes&&s->journal[s->changes-1].group==group){
    const Change& c=s->journal[s->changes-1];bool ok=true;
    if(c.kind==kWord)ok=edit(h,c.id,c.before);
    else if(c.kind==kMatrix){}
    else if(c.kind==kSample)ok=h.setBowSample(c.before!=0);
    else if(c.kind==kRoute){ok=h.route(c.id,c.before,c.extra);lookRoute(h,c.id);}
    else if(c.kind==kFxValue)ok=h.setFx(c.id/4,c.id%4,uint16_t(c.before));
    else if(c.kind==kFxRoute)ok=h.setFxRoute(c.id/SynthFx::kSources,c.id%SynthFx::kSources,c.extra);
    else if(c.kind==kFxOrder){uint8_t order[SynthFx::kSlots];for(unsigned i=0;i<SynthFx::kSlots;++i)order[i]=uint8_t((c.before>>(4*i))&15);ok=h.setFxOrder(order);}
    else if(c.kind==kPatch&&s->replacedValid&&(!s->bow||s->b->replaced)){s->replacedValid=false;startMorph(mToReplaced,false);}
    // A busy link keeps the rest of the step for another Undo.
    if(!ok&&!h.budgetRejected())return false;
    --s->changes;
  }
  lookRoutes(h);return true;
}
void undoGroup(Host& h,uint8_t group){revert(h,group);}
// The page a control lives on: the first that lists it.
unsigned homePage(unsigned control){
  for(unsigned p=1;p<PageCount;++p)for(unsigned i=0;i<pages[p].count;++i)if(pages[p].rows[i]==control)return p;
  return Hex;
}
const char* undoName(){
  if(!s->changes)return "-";
  const unsigned what=s->groupWhat[s->journal[s->changes-1].group&31];
  return what==254?"Surprise":what==253?"Fresh start":what==252?"Motion":what==251?"FX rack":what<cCount?(controls[what].brief[0]?controls[what].brief:controls[what].kind==Part||controls[what].kind==Pick?pages[homePage(what)].title:controls[what].name):"Change";
}
// The whole patch is about to be replaced: keep it for one Undo.
bool replacing(Host& h,unsigned what){
  if(s->bow){if(!captureBow(h,s->b->replaced)||!captureBow(h,s->b->target))return false;}
  else capture(h,s->replaced);
  s->replacedValid=true;gesture(what);record(kPatch,0,0);return true;
}
const uint8_t kSurprise[]={cPosition,cWarpAmount,cBrightness,cDetune,cWidth,cSpread,cCutoff,cResonance,cAmpA,cAmpD,cAmpS,cAmpR,cSubLevel,cOsc2Level,cDriveAmount,cL1Rate,cL2Rate};
const uint8_t kBowSurprise[]={cSHardness,cSStrikerRes,cSBowSpeed,cSBowForce,cSPosition,cSStiffness,cSLoss,cSContour,cSLeft,cSRight,cSWidth,cSRing,cSRelease,
  cSCoupling,cSPairTone,cSTouch,cSStrength,cSClearance,cSDrive};
// SkyBow: its shown controls and its connections' depths, each nudged, and now and then another material.
void surpriseBow(Host& h){
  if(!replacing(h,254))return;
  BowSnap& target=*s->b->target;const auto nudge=[&](int32_t reach){return int32_t(h.random()%uint32_t(2*reach+1))-reach;};
  for(const uint8_t id:kBowSurprise){
    const Control& c=controls[id];
    if(c.id>=BW::kParameters||!bowShown(h,homePage(id),id)||(s->b->idle>>c.id&1))continue;
    int32_t v=int32_t(target.sound.parameters[c.id])+nudge(11796); // +-18% of the range.
    if(id==cSRing)v=std::max<int32_t>(v,26000);
    target.sound.parameters[c.id]=uint16_t(std::clamp<int32_t>(v,0,65535));
  }
  if(h.random()%5<2){const Named& m=kMaterials[h.random()%8];target.sound.parameters[MusicalSpi::Stiffness]=m.x;target.sound.parameters[MusicalSpi::Loss]=m.y;}
  for(unsigned b=0;b<2;++b){uint16_t& rate=target.sound.settings[(b?PP::kSecondMod:0u)+8];rate=uint16_t(std::clamp<int32_t>(int32_t(rate)+nudge(11796),0,65535));}
  for(unsigned i=0;i<s->b->linkCount;++i){
    const BowLink& l=s->b->links[i];if(l.held||!l.depth)continue;
    int32_t depth=std::clamp<int32_t>(l.depth+nudge(19661),-65536,65536);if(!depth)depth=6554;
    const BW::Place place=BW::place(BW::cellTarget(l.cell),BW::cellSource(l.cell));
    BW::put(target.sound,place.word,place.setting?BW::depthSetting(depth):uint32_t(Modulation::depthWord(depth,l.range)+int32_t(BW::kBias)));
  }
  startMorph(mToTarget,false);say("Rolled! Undo reverts");
}
void surprise(Host& h){
  if(s->bow){surpriseBow(h);return;}
  replacing(h,254);capture(h,s->target);
  for(const uint8_t id:kSurprise){
    const Control& c=controls[id];const unsigned word=wordOf(c);
    const int32_t nudge=int32_t(h.random()%23593)-11796; // +-18% of the range.
    int32_t v=int32_t(W::word(s->target,word))+nudge;
    if(id==cAmpS)v=std::max<int32_t>(v,9830);if(id==cCutoff)v=std::max<int32_t>(v,19660);
    W::setWord(s->target,word,uint32_t(std::clamp<int32_t>(v,0,65535)));
  }
  if(h.random()%5<2)W::setWord(s->target,W::WarpMode,W::optionValue(W::WarpMode,h.random()%7));
  if(h.random()%3==0)W::setWord(s->target,kMod1+9,(h.random()%6)*13107);
  for(auto& r:s->target.routes)if(r.source!=W::SourceCount&&r.depth){r.depth=std::clamp<int32_t>(r.depth+int32_t(h.random()%39322)-19661,-65536,65536);if(!r.depth)r.depth=6554;}
  startMorph(mToTarget,false);say("Rolled! Undo reverts");
}
void fresh(Host& h){
  if(s->bow){
    if(!replacing(h,253))return;
    freshBow(*s->b->target);
    // The body is kept on the rack: it goes back to off with the rest. Its Undo is this gesture's too.
    static const uint16_t body[4]={0,32768,32768,18000};
    for(unsigned i=0;i<4;++i)setFx(h,kBodyRow*4+i,body[i],true);
    s->b->open=0;s->parkedCount=0;
    startMorph(mToTarget,false);say("Plain sound. Undo ok");return;
  }
  replacing(h,253);capture(h,s->target);const W::Patch plain=W::initial();
  // The table and the attack sample stay: they are assets, not settings.
  for(unsigned i=0;i<W::kEdits;++i){
    if(asset(i)||i==W::TransientShape)continue;
    W::setWord(s->target,i,W::word(plain,i));
  }
  for(unsigned i=0;i<W::kRoutes;++i)s->target.routes[i]=plain.routes[i];
  startMorph(mToTarget,false);say("Plain sound. Undo ok");
}
// Compare flips between the sound as it was opened and the edits. A flip
// part-way through the last one simply turns round.
bool rackChanged(const MusicalSpi::FxRack& rack){
  return memcmp(&rack,&s->rackOpened,sizeof(rack))!=0;
}
void compare(Host& h){
  if(s->morph&&s->morph!=mToOpened&&s->morph!=mToEdited){say("One moment...");return;}
  if(!s->comparing){
    if(!s->morph){
      if(s->bow){if(!captureBow(h,s->b->edited))return;}else capture(h,s->edited);
      s->rackEdited=h.rack();
    }
    startMorph(mToOpened,rackChanged(s->rackEdited));s->comparing=true;
  }else{startMorph(mToEdited,rackChanged(s->rackEdited));s->comparing=false;}
  // The Compare row says what is playing. Keep the next action visible.
  s->notice="";
}
void endCompare(Host& h){if(s->comparing)compare(h);}

// ---- Navigation -----------------------------------------------------------
Level& top(){return s->stack[s->depth-1];}
const PageDef& def(){return pages[top().page];}
uint16_t accentOf(unsigned page){return MenuDisplay::accent(pages[page].section);}
void enter(){s->edit=s->pad=false;s->leaning=false;s->working[0]=s->working[1]=false;s->armed=false;s->direction=0;s->liveRoute=-1;s->liveModifier=-1;s->trailCount=0;++s->views;}
void push(unsigned page,unsigned arg=0){
  if(s->depth>=sizeof(s->stack)/sizeof(s->stack[0]))return;
  s->stack[s->depth++]={uint8_t(page),0,0,uint16_t(arg)};s->moved=1;enter();
  // Add motion listens for what moves from now on.
  if(page==Learn){for(float& a:s->activity)a=0;s->learnManual=s->now-1200;s->learnAuto=s->now-1000;}
}
// keep: a list page was left with Select, so what it plays stays; any other
// way out goes back to the asset the list opened with.
void pop(Host& h,bool keep=false){
  if(s->depth<2)return;
  if(top().page==Sound)endCompare(h);
  // The exciter list changed the sound as it was heard: take all of that back.
  if(top().page==Picker&&!keep){if(s->bow)revert(h,s->picker.group);else s->job={true,true,false,s->picker.control,-1,s->now};}
  --s->depth;s->moved=-1;enter();
  if(top().page==Hex){s->hexWait=true;s->hexMoved=false;}
}
// A connection from an envelope or LFO links to its page.
unsigned linkFor(unsigned source){return source==W::Envelope1?cToEnv1:source==W::Lfo1?cToLfo1:source==W::Envelope2?cToEnv2:source==W::Lfo2?cToLfo2:cNone;}
// The FX list keeps one order; the picture above it shows the rack's.
unsigned effectRow(unsigned row){return row+1;}
// The route row that names a connection.
Row connectionRow(unsigned c){return onRack(c)?Row{rFxRoute,uint16_t(rackTarget(c)),uint8_t(rackColumn(c)),0}:Row{rRoute,uint16_t(c),0,0};}
// Walk the visible connections in display order. Keep the cursor between
// rows so scrolling a long list never rescans the prefix for each row.
Row nextRoute(Host& h,unsigned& cursor,unsigned skip){
  const auto& rack=h.rack();
  if(s->bow){
    // SkyBow: the links read for this visit, then the rack's, counted on from them.
    const unsigned links=s->b->linkCount;
    for(;cursor<links;++cursor)if(!skip--)return connectionRow(s->b->links[cursor++].cell);
    for(;cursor<links+SynthFx::kTargets*SynthFx::kSources;++cursor){
      const unsigned at=cursor-links;
      if(rackRouteUsed(rack,at/SynthFx::kSources,at%SynthFx::kSources)&&!skip--){++cursor;return {rFxRoute,uint16_t(at/SynthFx::kSources),uint8_t(at%SynthFx::kSources),0};}
    }
    return {rNothing,0,0,0};
  }
  for(unsigned end=routeSpan();cursor<end;++cursor){
    if(patchRouteUsed(h,cursor)&&!skip--)return connectionRow(cursor++);
  }
  cursor=std::max(cursor,W::kRackConnection);
  while(cursor<W::kConnections){
    const unsigned id=cursor++;
    if(rackRouteUsed(rack,rackTarget(id),rackColumn(id))&&!skip--)return connectionRow(id);
  }
  return {rNothing,0,0,0};
}
// The rows a page shows now. LunaWave's pages always show all of theirs.
void bowRows(Host& h,unsigned page);
unsigned pageRows(Host& h,unsigned page){
  if(!s->bow)return pages[page].count;
  bowRows(h,page);return s->b->rowsCount;
}
int pageRow(Host& h,unsigned page,unsigned index){
  if(!s->bow)return index<pages[page].count?int(pages[page].rows[index]):-1;
  bowRows(h,page);return index<s->b->rowsCount?int(s->b->rows[index]):-1;
}
// The sources a control can take, in the list's order.
unsigned learnCount(Host&,const Control& c){
  if(c.space==F)return SynthFx::kSources;
  if(c.space!=B)return sizeof(kPatchSources);
  unsigned n=0;for(const uint8_t source:kPatchSources)n+=BW::connectable(c.id,unsigned(physicalSource(source)));return n;
}
unsigned learnSource(const Control& c,unsigned index){
  if(c.space==F)return kRackSources[index];
  if(c.space!=B)return kPatchSources[index];
  for(const uint8_t source:kPatchSources)if(BW::connectable(c.id,unsigned(physicalSource(source)))&&!index--)return source;
  return W::SourceCount;
}
// How many exciters the list offers: Sample only while a recording is on the board.
unsigned exciterCount(Host& h){return kExciters+(h.bowSample()?1u:0u);}
unsigned rowCount(Host& h){
  const Level& l=top();
  switch(l.page){
    case Hex:return 0;
    case Fx:return SynthFx::kEffects+2;
    case Sound:return aCount;
    case Learn:return learnCount(h,controls[l.arg]);
    case Routes:return connectionCount(h);
    case Connection:return 3+!onRack(l.arg)+hasRange(h,l.arg)+modifiersOn(h,l.arg)+(linkFor(connectionSource(h,l.arg))!=cNone);
    case Modifier:return mfCount;
    case ModSource:return modifierSourceCount(l.arg);
    case Picker:return controls[l.arg].id==3?exciterCount(h):unsigned(pickCount(h,controls[l.arg]));
    case ControlMotion:{
      const Control& c=controls[l.arg];unsigned n=0;
      if(c.space==P){for(unsigned i=0,end=routeSpan();i<end;++i)n+=patchDestination(h,i)==c.id&&patchRouteUsed(h,i);}
      else if(c.space==B){for(unsigned i=0;i<s->b->linkCount;++i)n+=BW::cellTarget(s->b->links[i].cell)==c.id;}
      else{const int t=SynthFx::target(c.id);for(unsigned k=0;k<SynthFx::kSources;++k)n+=rackRouteUsed(h.rack(),unsigned(t),k);}
      return n+1;}
    default:return pageRows(h,l.page);
  }
}
Row rowAt(Host& h,unsigned index){
  const Level& l=top();
  switch(l.page){
    case Fx:if(index<SynthFx::kEffects)return {rEffect,uint8_t(effectRow(index)),0,0};return {rControl,uint8_t(index==SynthFx::kEffects?cInGain:cOutGain),0,0};
    case Sound:return {rAction,uint8_t(index),0,0};
    case Learn:return {rSource,uint16_t(learnSource(controls[l.arg],index)),uint8_t(index),0};
    case ModSource:return {rSource,uint16_t(modifierSource(l.arg,index)),uint8_t(index),0};
    case Modifier:return {rModField,l.arg,uint8_t(index),0};
    case Picker:return {rOption,uint16_t(index),0,0};
    case Connection:{
      // On, its curve (a route), its range, its modifiers, Add modifier, Remove motion, then the envelope or LFO behind it.
      if(!index)return {rBypass,l.arg,0,0};
      if(!onRack(l.arg)&&!--index)return {rCurve,l.arg,0,0};
      if(hasRange(h,l.arg)&&!--index)return {rRange,l.arg,0,0};
      const unsigned n=modifiersOn(h,l.arg);
      if(index<=n)return {rModifier,uint16_t(nthModifier(h,l.arg,index-1)),0,0};
      if(index==n+1)return {rAddMod,l.arg,0,0};
      if(index==n+2)return {rRemove,l.arg,0,0};
      return {rControl,uint16_t(linkFor(connectionSource(h,l.arg))),0,0};}
    case Routes:{unsigned cursor=0;return nextRoute(h,cursor,index);}
    case ControlMotion:{
      const Control& c=controls[l.arg];
      if(c.space==P){for(unsigned i=0,end=routeSpan();i<end;++i)if(patchDestination(h,i)==c.id&&patchRouteUsed(h,i)&&!index--)return {rRoute,uint16_t(i),0,0};}
      else if(c.space==B){for(unsigned i=0;i<s->b->linkCount;++i)if(BW::cellTarget(s->b->links[i].cell)==c.id&&!index--)return {rRoute,s->b->links[i].cell,0,0};}
      else{const int t=SynthFx::target(c.id);for(unsigned k=0;k<SynthFx::kSources;++k)if(rackRouteUsed(h.rack(),unsigned(t),k)&&!index--)return {rFxRoute,uint8_t(t),uint8_t(k),0};}
      return {rAdd,0,0,0};}
    default:{const int control=pageRow(h,l.page,index);return control<0?Row{rNothing,0,0,0}:Row{rControl,uint16_t(control),0,0};}
  }
}
// Rows on screen: five under a picture, more on list pages.
struct Layout { uint8_t first,rows; };
Layout layout(){
  const unsigned page=top().page;
  if(page==Routes)return {1,10};if(page==Sound)return {4,7};if(page==Learn||page==ModSource)return {3,8};
  return {6,5};
}
unsigned fit(Host& h){
  Level& l=top();const unsigned n=rowCount(h),shown=layout().rows;
  if(n&&l.sel>=n)l.sel=uint16_t(n-1);
  if(l.sel<l.top)l.top=l.sel;else if(l.sel>=l.top+shown)l.top=uint16_t(l.sel-shown+1);
  if(n<=shown)l.top=0;else if(l.top+shown>n)l.top=uint16_t(n-shown);
  return n;
}
void stopEditing(Host& h){
  s->edit=false;s->leaning=false;s->working[0]=false;
  // A modifier left at zero is removed.
  if(s->liveModifier>=0){
    const unsigned i=unsigned(s->liveModifier);const auto m=modifierAt(h,i);
    if(m.source!=W::SourceCount&&!m.depth&&setModifier(h,i,Mod{}))say("Modifier removed");
    s->liveModifier=-1;fit(h);
  }
  // A route left at zero is removed, with its modifiers.
  if(s->liveRoute>=0){
    const unsigned c=s->liveRack?rackConnection(unsigned(s->liveRoute)/SynthFx::kSources,unsigned(s->liveRoute)%SynthFx::kSources):unsigned(s->liveRoute);
    if(!connectionDepth(h,c))removeConnection(h,c);
    s->liveRoute=-1;lookRoutes(h);fit(h);
  }
}
// Pad controls: X then Y. Envelopes hold one corner at a time.
void padControls(Host& h,unsigned& x,unsigned& y){
  const PageDef& d=def();x=y=cNone;
  if(d.pad==pXY){x=d.padX;y=d.padY;if(s->bow)bowPad(h,top().page,x,y);}
  else if(d.pad==pMix)y=rLayers[s->bar];
  else if(d.pad==pEnv){const unsigned a=d.padX;x=a+(s->handle==0?0:s->handle==1?1:3);y=s->handle==1?a+2:a+(d.padX==cAmpA?6:7)+(s->handle?2:0);}
}
// The page's pad, if it has one now: a SkyBow part that is off, or a Sample exciter, has none.
unsigned padKind(Host& h){
  const PageDef& d=def();if(d.pad!=pXY||!s->bow)return d.pad;
  unsigned x,y;padControls(h,x,y);return x==cNone&&y==cNone?unsigned(pNone):unsigned(pXY);
}
bool addMotion(Host& h,unsigned control,unsigned source,unsigned rackIndex){
  const Control& c=controls[control];gesture(252);
  if(c.space==B){
    const int from=physicalSource(source);if(from<0||!BW::connectable(c.id,unsigned(from)))return false;
    const unsigned cell=BW::cell(c.id,unsigned(from));
    // One bypassed there comes back; a new one starts at a quarter, without what waited on its cell.
    if(heldAt(cell)>=0){if(!bowRelease(h,cell))return false;}
    else if(!bowDepth(h,cell).depth){clearModifiersOn(h,cell);if(!setBowDepth(h,cell,16384,0))return false;}
    s->liveRack=false;s->liveRoute=int16_t(cell);lookBow(h);return true;
  }
  if(c.space==F){
    const int t=SynthFx::target(c.id);if(t<0)return false;
    const unsigned connection=rackConnection(unsigned(t),rackIndex);
    if(!h.fxRoute(unsigned(t),rackIndex)){
      // One bypassed there comes back; a new one starts without the old one's modifiers.
      const int held=heldAt(connection);
      if(held>=0){toggleBypass(h,connection);if(heldAt(connection)>=0)return false;}
      else{clearModifiersOn(h,connection);if(!setFxRoute(h,unsigned(t),rackIndex,16384))return false;}
    }
    s->liveRack=true;s->liveRoute=int16_t(unsigned(t)*SynthFx::kSources+rackIndex);return true;
  }
  int slot=-1;
  for(unsigned i=0;i<W::kRoutes;++i){const auto r=patchRoute(h,i);if(r.source==source&&patchDestination(h,i)==c.id&&r.depth){slot=int(i);break;}}
  if(slot<0){
    for(unsigned i=0;i<W::kRoutes&&slot<0;++i){const auto r=patchRoute(h,i);if(r.source==W::SourceCount||r.source>=W::SourceEnd||!r.depth)slot=int(i);}
    if(slot<0){say("DSP budget full");return false;}
    if(!setRoute(h,unsigned(slot),source,c.id,16384))return false;
  }
  s->liveRack=false;s->liveRoute=int16_t(slot);return true;
}
void toggleEffect(Host& h,unsigned id){
  gesture(251);
  const auto& rack=h.rack();
  if(!Effects(rack).contains(id)){
    uint8_t order[SynthFx::kSlots]={};unsigned n=0;
    for(;n<SynthFx::kSlots;++n){order[n]=rack.order[n];if(!order[n])break;}
    if(n>=SynthFx::kSlots){say("The rack is full");return;}
    order[n]=uint8_t(id);
    // A newly added effect starts switched on.
    const unsigned mask=h.fx(SynthFx::kEqRow4,SynthFx::kBypass);
    if(SynthFx::bypassed(mask,id))setFx(h,SynthFx::kEqRow4*4+SynthFx::kBypass,mask&~(1u<<(id-1)));
    setOrder(h,order);return;
  }
  setFx(h,SynthFx::kEqRow4*4+SynthFx::kBypass,h.fx(SynthFx::kEqRow4,SynthFx::kBypass)^(1u<<(id-1)));
}
// The effect whose page is open, how many the rack holds, and its place among
// them: that number when it is not one of them.
unsigned pageEffect(){return top().page-FxDist+1;}
unsigned effectsInRack(Host& h){const auto& order=h.rack().order;unsigned n=0;while(n<SynthFx::kSlots&&order[n])++n;return n;}
unsigned effectPlace(Host& h){
  const auto& order=h.rack().order;unsigned i=0;
  while(i<SynthFx::kSlots&&order[i]&&order[i]!=pageEffect())++i;
  return i;
}
// The effects between its old place and its new one close up; the rest stay where they are.
bool moveEffect(Host& h,unsigned place){
  unsigned at=effectPlace(h);
  if(at>=effectsInRack(h)||place>=effectsInRack(h))return false;
  uint8_t order[SynthFx::kSlots];const auto& now=h.rack().order;
  for(unsigned i=0;i<SynthFx::kSlots;++i)order[i]=now[i];
  for(;at<place;++at)std::swap(order[at],order[at+1]);
  for(;at>place;--at)std::swap(order[at],order[at-1]);
  return setOrder(h,order);
}
Result act(Host& h,unsigned action){
  switch(action){
    case aCompare:compare(h);break;
    case aUndo:endCompare(h);undo(h);break;
    case aSurprise:endCompare(h);if(s->morph)say("One moment...");else surprise(h);break;
    case aFresh:endCompare(h);if(s->morph)say("One moment...");else fresh(h);break;
    case aSave:endCompare(h);return Result::Save;
    case aKeys:h.setKeyControls(!h.keyControls());break;
    case aClose:endCompare(h);return Result::Close;
  }
  return Result::Changed;
}
// ---- Table and attack lists ------------------------------------------------
// The list opens on the sound's own option. Resting on a row plays it; Select
// keeps it and Back (or leaving any other way) goes back to what was there.
void openPicker(Host& h,unsigned control){
  // The exciter list: resting on a row changes the exciter, and Back undoes every change the list made.
  if(controls[control].id==3){
    if(s->morph){say("One moment...");return;}
    auto& p=s->picker;p={};p.control=uint8_t(control);p.original=int16_t(bowExciter(h));
    gesture(control);p.group=s->group;push(Picker,control);
    top().sel=uint16_t(p.original);fit(h);p.row=top().sel;return;
  }
  if(s->job.active||h.assetBusy()){say("One moment...");return;}
  auto& p=s->picker;p={};p.control=uint8_t(control);
  p.table=tableWord(h);p.crc=attackCrcWord(h);p.descriptor=uint16_t(h.word(W::AttackFrames));p.shape=uint16_t(h.word(W::TransientShape));
  gesture(control);push(Picker,control);
}
void servicePicker(Host& h,const Input& in){
  auto& p=s->picker;Level& l=top();const Control& c=controls[p.control];
  if(c.id==3){
    if(l.sel!=p.row){p.row=l.sel;p.movedAt=s->now;p.attempted=-1;}
    const int dead=2047*int(in.deadzone)/100;
    if(!in.valid||int32_t(in.x)*in.x+int32_t(in.y)*in.y>=int32_t(dead)*dead){p.movedAt=s->now;return;}
    if(s->now-p.movedAt<kPreviewDwellMs||int(l.sel)==int(bowExciter(h))||int(l.sel)==p.attempted)return;
    // One refused for the DSP budget is not tried again until the stick moves.
    p.attempted=int16_t(l.sel);setBowExciter(h,l.sel);lookBow(h);return;
  }
  // The sound's own option, once the list can say which it is.
  if(p.original==-1){
    const int at=pickCurrent(h,c);
    if(at!=-1){p.original=int16_t(at);if(!p.touched&&at>=0){l.sel=uint16_t(at);fit(h);p.row=l.sel;}}
  }
  if(l.sel!=p.row){p.row=l.sel;p.touched=true;p.movedAt=s->now;p.attempted=-1;}
  if(p.original==-1||!p.touched||s->job.active||h.assetBusy())return;
  // The dwell starts once the stick is back at centre.
  const int dead=2047*int(in.deadzone)/100;
  if(!in.valid||int32_t(in.x)*in.x+int32_t(in.y)*in.y>=int32_t(dead)*dead){p.movedAt=s->now;return;}
  if(s->now-p.movedAt<kPreviewDwellMs)return;
  const int now=pickCurrent(h,c);
  if(now==-1||int(l.sel)==now||int(l.sel)==p.attempted)return;
  p.attempted=int16_t(l.sel);s->job={true,false,false,p.control,int16_t(l.sel),s->now};
}
// A fresh flick right on the selected row: edit it, open it, or run it.
Result activate(Host& h){
  Level& l=top();const Row row=rowAt(h,l.sel);
  switch(row.kind){
    case rControl:{
      const Control& c=controls[row.a];
      if(c.kind==Link){push(c.id);break;}
      if(c.kind==Part||(c.kind==Switch&&c.space==BX)){gesture(row.a);setBowSwitch(h,c,!switchOn(h,c));lookBow(h);fit(h);break;}
      if(c.kind==Switch){gesture(row.a);setControl(h,c,switchWord(c,!switchOn(h,c)));break;}
      if(c.kind==EffectOn){toggleEffect(h,c.id);break;}
      if(c.kind==Pick){openPicker(h,row.a);break;}
      if(c.kind==Order&&effectPlace(h)>=effectsInRack(h)){say("Turn it on first");break;}
      gesture(row.a);s->edit=true;s->field=0;s->leaning=false;s->working[0]=false;break;}
    case rEffect:push(FxDist+row.a-1);break;
    case rRoute:gesture(252);s->edit=true;s->liveRack=false;s->liveRoute=row.a;s->leaning=false;s->working[0]=false;break;
    case rFxRoute:gesture(252);s->edit=true;s->liveRack=true;s->liveRoute=int16_t(row.a*SynthFx::kSources+row.b);s->leaning=false;s->working[0]=false;break;
    case rAdd:if(movable(controls[l.arg]))push(Learn,l.arg);break;
    case rBypass:toggleBypass(h,row.a);break;
    case rCurve:case rRange:gesture(252);s->edit=true;s->leaning=false;s->working[0]=false;break;
    case rModifier:gesture(252);s->edit=true;s->liveModifier=int8_t(row.a);s->leaning=false;s->working[0]=false;break;
    case rRemove:gesture(252);if(removeConnection(h,row.a)){pop(h);lookRoutes(h);fit(h);}break;
    case rAddMod:if(freeModifier(h)<0)say("All 16 modifiers in use");else push(ModSource,row.a);break;
    case rModField:
      gesture(252);
      if(row.b==mfRemove){if(setModifier(h,row.a,Mod{})){say("Modifier removed");pop(h);fit(h);}break;}
      s->edit=true;s->liveModifier=row.b==mfDepth?int8_t(row.a):int8_t(-1);s->leaning=false;s->working[0]=false;break;
    case rSource:{
      if(l.page==ModSource){
        // A new modifier: half open, and already held on its connection's page.
        const unsigned c=l.arg;const int i=freeModifier(h);if(i<0){say("All 16 modifiers in use");break;}
        gesture(252);if(!setModifier(h,unsigned(i),Mod{c,row.a,0,W::kModifierUnity/2}))break;
        pop(h);const unsigned n=rowCount(h);
        for(unsigned k=0;k<n;++k){const Row r=rowAt(h,k);if(r.kind==rModifier&&r.a==unsigned(i)){top().sel=uint16_t(k);break;}}
        fit(h);s->edit=true;s->liveModifier=int8_t(i);s->leaning=false;s->working[0]=false;break;
      }
      const unsigned control=l.arg,source=row.a,index=row.b;
      if(!addMotion(h,control,source,index))break;
      const int16_t route=s->liveRoute;const bool rack=s->liveRack;
      pop(h);s->liveRoute=route;s->liveRack=rack;
      // Land on the new route, already holding its depth.
      const unsigned n=rowCount(h);
      for(unsigned i=0;i<n;++i){const Row r=rowAt(h,i);if((r.kind==rRoute&&!rack&&r.a==route)||(r.kind==rFxRoute&&rack&&int(r.a*SynthFx::kSources+r.b)==route)){top().sel=uint16_t(i);break;}}
      fit(h);s->edit=true;s->leaning=false;s->working[0]=false;break;}
    case rAction:return act(h,row.a);
    // Select: what the list plays stays, and the list closes.
    case rOption:
      if(controls[l.arg].id==3){if(row.a==bowExciter(h)||setBowExciter(h,row.a)){lookBow(h);pop(h,true);}break;}
      s->job={true,false,false,s->picker.control,int16_t(row.a),s->now};pop(h,true);break;
    default:break;
  }
  return Result::Changed;
}
// Flick right while a value is held: its motion, or a ratio's other number.
void deeper(Host& h){
  const Level l=top();const Row row=rowAt(h,l.sel);
  if(row.kind==rControl){
    const Control& c=controls[row.a];
    if(c.kind==Ratio){s->field^=1;return;}
    if(!movable(c)){say("No motion for this");return;}
    stopEditing(h);push(ControlMotion,row.a);return;
  }
  // A held connection opens its own page: bypass, modifiers and its source.
  if(row.kind==rRoute||row.kind==rFxRoute){
    const unsigned c=connectionOf(row);stopEditing(h);
    if(connectionInUse(h,c))push(Connection,c);
    return;
  }
  if(row.kind==rModifier){
    const unsigned i=row.a;stopEditing(h);
    if(modifierLive(h,modifierAt(h,i)))push(Modifier,i);
  }
}
float deflection(int v,int dead){const int a=v<0?-v:v;if(a<=dead)return 0;const float u=float(a-dead)/float(2047-dead);return v<0?-std::min(u,1.f):std::min(u,1.f);}
// Glide speed, full range per second: a light lean creeps, a full push sweeps.
float speed(float d){const float a=fabsf(d);return a<=0?0:(d<0?-1.f:1.f)*(.04f+.9f*a*a*a);}
// Send a working value, no more often than the link needs.
void sendWorking(Host& h,unsigned slot,const Control& c,bool rackRoute,bool force){
  if(!s->working[slot])return;
  const uint32_t interval=c.space==F||rackRoute?40:15;
  if(!force&&s->now-s->sentAt<interval)return;
  const uint32_t value=uint32_t(nearest(std::clamp(s->work[slot],0.f,65535.f)));
  if(!setControl(h,c,value,true)&&noticing())s->work[slot]=float(raw(h,c));
  s->sentAt=s->now;
}
// One control leaning on one axis: a tap steps, a held lean glides.
// gain eases the glide in from rest.
void lean(Host& h,unsigned slot,const Control& c,float d,float dt,float gain=1){
  if(d==0){if(s->working[slot]){sendWorking(h,slot,c,false,true);s->working[slot]=false;}return;}
  if(!s->working[slot]){s->working[slot]=true;s->work[slot]=float(raw(h,c));}
  if(int32_t(s->detentUntil-s->now)>0)return;
  const float before=s->work[slot];
  s->work[slot]=std::clamp(before+speed(d)*gain*65535.f*dt,0.f,65535.f);
  if(centred(c)&&(before-32768.f)*(s->work[slot]-32768.f)<0){s->work[slot]=32768;s->detentUntil=s->now+250;}
  sendWorking(h,slot,c,false,false);
}
bool setChoice(Host& h,const Control& c,unsigned n){return c.kind==Order?moveEffect(h,n):c.space==BX?setBowChoice(h,c,n):setControl(h,c,choiceWord(c,n));}
bool setRatioPart(Host& h,const Control& c,unsigned field,unsigned value){return c.space==BX?setBowRatio(h,field,value):setWord(h,c.id+field,value);}
void editTick(Host& h,const Input& in,int dead,float dt){
  const Level& l=top();const Row row=rowAt(h,l.sel);
  // Up raises: the stick's y grows downward.
  const int ax=in.x<0?-in.x:in.x,ay=in.y<0?-in.y:in.y;
  const float d=ay>ax?-deflection(in.y,dead):0;
  if(d==0){
    if(s->leaning&&row.kind==rControl&&controls[row.a].kind==Cont)lean(h,0,controls[row.a],0,dt);
    s->leaning=false;return;
  }
  const int step=d>0?1:-1;const bool first=!s->leaning;
  if(first){s->leaning=true;s->leanAt=s->stepAt=s->now;}
  const bool repeat=!first&&fabsf(d)>.5f&&s->now-s->stepAt>=280;
  if(row.kind==rRoute||row.kind==rFxRoute){
    // Depth: -100% to +100%, one percent per tap.
    // LunaWave's routes carry their own bypass; another bypassed connection
    // keeps waiting, at the depth it is given here.
    const bool rack=row.kind==rFxRoute;const unsigned c=connectionOf(row);
    const int held=(rack||s->bow)&&bypassed(h,c)?heldAt(c):-1;
    int32_t depth=connectionDepth(h,c);const int32_t was=depth;
    // A tap that would leave a trace too small to read lands on zero.
    if(first){depth+=step*655;if(depth>-328&&depth<328)depth=0;}
    else if(s->now-s->leanAt>=150){
      if(s->now-s->sentAt<(rack?40u:15u)||int32_t(s->detentUntil-s->now)>0)return;
      depth+=int32_t(speed(d)*std::min(1.f,.2f+float(s->now-s->leanAt-150)*.002f)*65536.f*float(s->now-s->sentAt)*.001f);
    }else return;
    depth=std::clamp<int32_t>(depth,-65536,65536);
    // Zero removes the route: a glide pauses on it.
    if((was<0&&depth>0)||(was>0&&depth<0)){depth=0;s->detentUntil=s->now+250;}
    if(held>=0)s->parked[held].word=Modulation::depthWord(depth,Modulation::wordRange(s->parked[held].word));
    else if(rack)setFxRoute(h,row.a,row.b,depth);
    else if(s->bow)setBowDepth(h,row.a,depth,bowDepth(h,row.a).range,!first);
    else{const auto r=patchRoute(h,row.a);setRoute(h,row.a,r.source,patchDestination(h,row.a),depth);}
    s->sentAt=s->now;return;
  }
  if(row.kind==rModifier||(row.kind==rModField&&row.b==mfDepth)){
    // A modifier's depth: -100% to +100%, as a route's. SkyBow's matrix travels as a few words, so its glide is paced.
    Mod m=modifierAt(h,row.a);const int32_t was=m.depth;
    if(first){m.depth+=step*328;if(m.depth>-164&&m.depth<164)m.depth=0;}
    else if(s->now-s->leanAt>=150){
      if(s->now-s->sentAt<(s->bow?60u:15u)||int32_t(s->detentUntil-s->now)>0)return;
      m.depth+=int32_t(speed(d)*std::min(1.f,.2f+float(s->now-s->leanAt-150)*.002f)*32767.f*float(s->now-s->sentAt)*.001f);
    }else return;
    m.depth=std::clamp<int32_t>(m.depth,-W::kModifierUnity,W::kModifierUnity);
    // Zero leaves the connection as it is: a glide pauses there.
    if((was<0&&m.depth>0)||(was>0&&m.depth<0)){m.depth=0;s->detentUntil=s->now+250;}
    setModifierDepth(h,row.a,m.depth,true);s->sentAt=s->now;return;
  }
  if(row.kind==rCurve){
    // A route's curve steps one option per tap and repeats while held.
    if(!first&&!repeat)return;s->stepAt=s->now;
    const int next=int(routeCurveOf(h,row.a))+step;if(next<0||next>int(W::kMatrixCurves))return;
    setRouteCurve(h,row.a,unsigned(next));return;
  }
  if(row.kind==rRange){
    if(!first&&!repeat)return;s->stepAt=s->now;
    const int next=int(connectionRange(h,row.a))+step;if(next>=0)setConnectionRange(h,row.a,unsigned(next));return;
  }
  if(row.kind==rModField){
    // Source and curve step one option per tap and repeat while held.
    if(!first&&!repeat)return;s->stepAt=s->now;
    Mod m=modifierAt(h,row.a);const unsigned c=m.connection;
    if(row.b==mfCurve){const int next=int(m.curve)+step;if(next<0||next>int(W::kMatrixCurves))return;m.curve=uint8_t(next&7);}
    else if(row.b==mfSource){
      const unsigned n=modifierSourceCount(c);unsigned at=0;while(at<n&&modifierSource(c,at)!=m.source)++at;
      const int next=int(at)+step;if(next<0||next>=int(n))return;m.source=uint8_t(modifierSource(c,unsigned(next))&15);
    }else return;
    setModifierKey(h,row.a,m);return;
  }
  if(row.kind!=rControl)return;
  const Control& c=controls[row.a];
  if(c.kind==Choice||c.kind==Raw||c.kind==Preset||c.kind==Order){
    if(!first&&!repeat)return;s->stepAt=s->now;
    const int next=int(choice(h,c))+step;if(next<0||next>=int(choiceCount(h,c)))return;
    setChoice(h,c,unsigned(next));return;
  }
  if(c.kind==Ratio){
    if(!first&&!repeat)return;s->stepAt=s->now;
    const int next=int(ratioPart(h,c,s->field))+step;if(next<1||next>int(ratioLimit(c)))return;
    setRatioPart(h,c,s->field,unsigned(next));return;
  }
  if(first){
    // One percent of the range, or one step of a control kept in fewer.
    const int32_t was=int32_t(raw(h,c));int32_t next=std::clamp<int32_t>(was+step*(c.space==B?bowTap(c.id):655),0,65535);
    // The delay's Time with Sync on: one note length a flick.
    if(&c==&controls[cDlyTime]&&h.fx(SynthFx::kDelayRow2,SynthFx::kDelaySync))
      next=SynthFx::delayDivisionWord(unsigned(std::clamp<int>(int(SynthFx::delayDivision(unsigned(was)))+step,1,int(SynthFx::kDelayDivisions))));
    // Its Skew with Sync on: one note length a flick.
    if(&c==&controls[cDlySkew]&&h.fx(SynthFx::kDelayRow2,SynthFx::kDelaySync))
      next=int32_t(SynthFx::delayKnob(SynthFx::delaySkewStepWord(unsigned(std::clamp<int>(int(SynthFx::delaySkewStep(SynthFx::delayKnob(unsigned(was))))+step,0,int(SynthFx::kDelaySkewSteps)-1)))));
    if(centred(c)&&(was-32768)*(next-32768)<0)next=32768;
    setControl(h,c,uint32_t(next));s->working[0]=false;s->sentAt=s->now;return;
  }
  if(s->now-s->leanAt<150)return;
  lean(h,0,c,d,dt,std::min(1.f,.2f+float(s->now-s->leanAt-150)*.002f));
}
void padTick(Host& h,const Input& in,int dead,float dt){
  unsigned cx,cy;padControls(h,cx,cy);
  const float dx=deflection(in.x,dead),dy=-deflection(in.y,dead);
  if(dx==0&&dy==0)s->leanAt=s->now;
  const float ramp=std::min(1.f,.3f+float(s->now-s->leanAt)*.0025f);
  if(def().pad==pMix){
    // Sideways picks a layer; up and down set its level.
    if(fabsf(dx)<.3f)s->barArmed=true;
    else if(s->barArmed&&fabsf(dx)>.5f&&fabsf(dx)>fabsf(dy)){
      lean(h,1,controls[cy],0,dt);s->barArmed=false;
      s->bar=uint8_t(std::clamp(int(s->bar)+(dx>0?1:-1),0,4));top().sel=s->bar;fit(h);padControls(h,cx,cy);
    }
  }else if(cx!=cNone)lean(h,0,controls[cx],dx,dt,ramp);
  if(cy!=cNone)lean(h,1,controls[cy],dy,dt,ramp);
  if(def().pad==pXY&&cx!=cNone&&cy!=cNone){
    const float x=s->working[0]?s->work[0]/65535.f:float(raw(h,controls[cx]))/65535.f,y=s->working[1]?s->work[1]/65535.f:float(raw(h,controls[cy]))/65535.f;
    auto& t=s->trail;const unsigned n=s->trailCount;
    if(!n||fabsf(t[n-1].x-x)+fabsf(t[n-1].y-y)>.02f){
      if(n==sizeof(t)/sizeof(t[0])){memmove(&t[0],&t[1],sizeof(t)-sizeof(t[0]));--s->trailCount;}
      t[s->trailCount++]={x,y,s->now};
    }
  }
}
Result click(Host& h){
  Level& l=top();
  if(l.page==Hex){push(Sound);return Result::Changed;}
  if(s->pad){
    unsigned cx,cy;padControls(h,cx,cy);
    if(cx!=cNone)lean(h,0,controls[cx],0,0);if(cy!=cNone)lean(h,1,controls[cy],0,0);
    if(def().pad==pEnv&&s->handle<2){++s->handle;s->trailCount=0;}else s->pad=false;
    return Result::Changed;
  }
  if(s->edit){stopEditing(h);return Result::Changed;}
  if(l.page==Fx){const Row row=rowAt(h,l.sel);if(row.kind==rEffect)toggleEffect(h,row.a);return Result::Changed;}
  if(padKind(h)!=pNone){
    unsigned padX,padY;padControls(h,padX,padY);
    gesture(def().pad==pMix?rLayers[std::min<unsigned>(l.sel,4)]:padX);
    s->pad=true;s->handle=0;s->trailCount=0;s->bar=uint8_t(std::min<unsigned>(l.sel,4));s->working[0]=s->working[1]=false;s->leanAt=s->now;
    if(def().pad==pMix){l.sel=s->bar;fit(h);}
    return Result::Changed;
  }
  // A click on a connection bypasses it, or brings it back.
  if(l.page==ControlMotion||l.page==Routes){const Row row=rowAt(h,l.sel);if(row.kind==rRoute||row.kind==rFxRoute){toggleBypass(h,connectionOf(row));return Result::Changed;}}
  if(l.page==Sound||l.page==Learn||l.page==ControlMotion||l.page==Routes||l.page==Connection||l.page==Modifier||l.page==ModSource||l.page==Picker)return activate(h);
  say("No pad on this page");return Result::Changed;
}
// ---- Key controls -----------------------------------------------------------
// What the fader row holds: the pad's X control while a pad is grabbed, else
// the selected row. A value or a depth is a bar; the rest light a key per option.
enum : uint8_t { fdNone, fdValue, fdOptions, fdSwitch, fdNumber, fdDepth };
struct Fader { uint8_t kind=fdNone,control=cNone,count=0; Row row{rNothing,0,0,0}; };
// Lit keys against the layout's own: an option that is not the chosen one, and a bar's empty track.
constexpr unsigned kKeyDim=128,kKeyTrack=72;
// White lights all three colours, so the centre key runs lower to sit level with the parts.
constexpr unsigned kCentreOn=176,kCentreDim=104;
// A value runs the row end to end. One whose middle means "none", and a depth,
// run out from the middle instead: the centre key, or both centre keys of an
// even row, are exactly none, and kFaderSide keys reach each end.
constexpr int kFaderLow=(kFaderKeys-1)/2,kFaderHigh=kFaderKeys/2,kFaderSide=kFaderLow;
// A key's place on such a row, -1..1.
float faderSigned(unsigned at){return float(int(at)<=kFaderLow?int(at)-kFaderLow:int(at)-kFaderHigh)/float(kFaderSide);}
Fader fader(Host& h){
  Fader f;
  if(top().page==Hex)return f;
  if(s->pad){
    // The Mixer has no X control (sideways picks the layer), so the fader is that layer's level.
    unsigned cx,cy;padControls(h,cx,cy);
    f.control=uint8_t(cx!=cNone?cx:cy);if(f.control!=cNone)f.kind=fdValue;
    return f;
  }
  if(!rowCount(h))return f;
  f.row=rowAt(h,top().sel);
  switch(f.row.kind){
    case rControl:{
      const Control& c=controls[f.row.a];f.control=f.row.a;
      if(c.kind==Cont)f.kind=fdValue;
      else if(c.kind==Choice||c.kind==Raw||c.kind==Preset||c.kind==Order){f.kind=fdOptions;f.count=uint8_t(std::min<unsigned>(choiceCount(h,c),kFaderKeys));}
      else if(c.kind==Switch||c.kind==EffectOn||c.kind==Part){f.kind=fdSwitch;f.count=2;}
      else if(c.kind==Ratio){f.kind=fdNumber;f.count=kFaderKeys;}
      break;}
    case rEffect:case rBypass:f.kind=fdSwitch;f.count=2;break;
    case rCurve:f.kind=fdOptions;f.count=W::kMatrixCurves+1;break;
    case rRange:f.kind=fdOptions;f.count=uint8_t(rangeCount(h,f.row.a));break;
    case rRoute:case rFxRoute:case rModifier:f.kind=fdDepth;break;
    case rModField:
      if(f.row.b==mfDepth)f.kind=fdDepth;
      else if(f.row.b==mfCurve){f.kind=fdOptions;f.count=W::kMatrixCurves+1;}
      else if(f.row.b==mfSource){f.kind=fdOptions;f.count=uint8_t(std::min<unsigned>(modifierSourceCount(modifierAt(h,f.row.a).connection),kFaderKeys));}
      break;
    default:break;
  }
  return f;
}
// The key lit among a row of options: a choice's option, Off then On, or a
// ratio's number from 1. -1: the value is past the keys.
int faderOption(Host& h,const Fader& f){
  if(f.row.kind==rEffect)return effectOn(h,f.row.a)?1:0;
  if(f.row.kind==rBypass)return bypassed(h,f.row.a)?0:1;
  if(f.row.kind==rCurve)return int(routeCurveOf(h,f.row.a));
  if(f.row.kind==rRange)return int(connectionRange(h,f.row.a));
  if(f.row.kind==rModField){
    const auto m=modifierAt(h,f.row.a);if(f.row.b==mfCurve)return int(m.curve);
    const unsigned c=m.connection;for(unsigned i=0;i<modifierSourceCount(c);++i)if(modifierSource(c,i)==m.source)return i<kFaderKeys?int(i):-1;
    return -1;
  }
  const Control& c=controls[f.control];
  if(c.kind==EffectOn)return effectOn(h,c.id)?1:0;
  if(c.kind==Switch||c.kind==Part)return switchOn(h,c)?1:0;
  if(c.kind==Ratio){const uint32_t n=ratioPart(h,c,s->edit?s->field:0u);return n>=1&&n<=kFaderKeys?int(n)-1:-1;}
  return int(choice(h,c));
}
// Where a value or a depth sits along the row, 0..1. middle: its centre means "none".
float faderPosition(Host& h,const Fader& f,bool& middle){
  if(f.kind==fdDepth&&(f.row.kind==rModifier||f.row.kind==rModField)){
    middle=true;return float(modifierAt(h,f.row.a).depth+W::kModifierUnity)*(.5f/float(W::kModifierUnity));
  }
  if(f.kind==fdDepth){
    middle=true;
    const int32_t depth=connectionDepth(h,connectionOf(f.row));
    return float(depth+65536)*(1.f/131072.f);
  }
  const Control& c=controls[f.control];middle=centred(c);
  return float(raw(h,c))*(1.f/65535.f);
}
// Let go of whatever the stick holds: a grabbed pad keeps its last position, a held value closes.
void letGo(Host& h){
  if(s->pad){
    unsigned cx,cy;padControls(h,cx,cy);
    if(cx!=cNone)lean(h,0,controls[cx],0,0);if(cy!=cNone)lean(h,1,controls[cy],0,0);
    s->pad=false;
  }
  if(s->edit)stopEditing(h);
}
// A flower key: straight to a part, from wherever the player is.
void jump(Host& h,unsigned page){
  letGo(h);
  if(top().page==Picker)pop(h);
  if(s->depth>1&&s->stack[1].page==page){
    // Already inside this part: back up to its own page, keeping its row.
    while(s->depth>2)pop(h);
    return;
  }
  if(top().page==Sound)endCompare(h);
  const bool fromHex=s->depth==1;
  s->depth=1;s->hexWait=true;s->hexMoved=false;
  push(page);s->moved=fromHex?1:0; // Between parts is a cut, not a step deeper.
}
// The flower's centre: the sound menu over the page in view, and back again.
void soundMenu(Host& h){
  letGo(h);
  if(top().page==Picker)pop(h);
  if(top().page==Sound){pop(h);return;}
  if(s->depth>=sizeof(s->stack)/sizeof(s->stack[0])){s->depth=1;s->hexWait=true;s->hexMoved=false;}
  push(Sound);
}
// A fader key: the value at that position, that option, or that depth. One undo step per press.
void faderPress(Host& h,unsigned at){
  const Fader f=fader(h);
  switch(f.kind){
    case fdValue:{
      const Control& c=controls[f.control];gesture(f.control);
      // A lean in progress carries on from the new value.
      s->working[0]=s->working[1]=false;
      const float side=faderSigned(at);
      setControl(h,c,uint32_t(nearest(centred(c)?32768.f+side*(side<0?32768.f:32767.f):float(at)*65535.f/float(kFaderKeys-1))));
      break;}
    case fdOptions:{
      if(at>=f.count)break;
      if(f.row.kind==rCurve){gesture(252);setRouteCurve(h,f.row.a,at);break;}
      if(f.row.kind==rRange){gesture(252);setConnectionRange(h,f.row.a,at);break;}
      if(f.row.kind==rModField){
        Mod m=modifierAt(h,f.row.a);const unsigned c=m.connection;
        if(f.row.b==mfCurve)m.curve=uint8_t(at&7);else m.source=uint8_t(modifierSource(c,at)&15);
        gesture(252);setModifierKey(h,f.row.a,m);break;
      }
      const Control& c=controls[f.control];gesture(f.control);setChoice(h,c,at);
      break;}
    case fdSwitch:{
      if(at>1)break;
      const bool on=at==1;
      if(f.row.kind==rEffect){if(effectOn(h,f.row.a)!=on)toggleEffect(h,f.row.a);break;}
      if(f.row.kind==rBypass){if(bypassed(h,f.row.a)==on)toggleBypass(h,f.row.a);break;}
      const Control& c=controls[f.control];
      if(c.kind==EffectOn){if(effectOn(h,c.id)!=on)toggleEffect(h,c.id);break;}
      if(switchOn(h,c)==on)break;
      gesture(f.control);
      if(c.space==BX){setBowSwitch(h,c,on);lookBow(h);fit(h);break;}
      setControl(h,c,switchWord(c,on));
      break;}
    case fdNumber:{
      const Control& c=controls[f.control];gesture(f.control);setRatioPart(h,c,s->edit?s->field:0u,at+1);
      break;}
    case fdDepth:{
      if(f.row.kind==rModifier||f.row.kind==rModField){
        // A modifier at zero is removed, unless the stick holds it.
        const int32_t depth=int32_t(nearest(faderSigned(at)*float(W::kModifierUnity)));gesture(252);
        if(!depth&&!s->edit){if(setModifier(h,f.row.a,Mod{})){say("Modifier removed");fit(h);}}
        else setModifierDepth(h,f.row.a,depth);
        break;
      }
      // The centre is zero; the keys either side step evenly to -100% and +100%.
      const int32_t depth=int32_t(nearest(faderSigned(at)*65536.f));
      gesture(252);
      // Zero removes a route, unless the stick holds it: then it goes when it is let go.
      const unsigned c=connectionOf(f.row);
      if(!depth&&!s->edit){if(removeConnection(h,c)){lookRoutes(h);fit(h);}break;}
      // A key gives a bypassed connection a depth again.
      if(const int held=heldAt(c);held>=0)s->parked[held]=s->parked[--s->parkedCount];
      if(f.row.kind==rFxRoute)setFxRoute(h,f.row.a,f.row.b,depth);
      else if(s->bow){setBowDepth(h,f.row.a,depth,bowDepth(h,f.row.a).range);lookBow(h);fit(h);}
      else{const auto r=patchRoute(h,f.row.a);setRoute(h,f.row.a,r.source,patchDestination(h,f.row.a),depth);}
      break;}
    default:break;
  }
}
// The modulators' preview advances as audio's do, from what main knows of the last key.
void preview(Host& h,float dt){
  const Sources& in=s->in;
  uint16_t words[W::kModSettings];
  for(unsigned b=0;b<2;++b){
    bool changed=!s->modKnown;
    for(unsigned i=0;i<W::kModSettings;++i){words[i]=uint16_t(modWord(h,b,i));changed|=words[i]!=s->modWords[b][i];}
    if(changed){memcpy(s->modWords[b],words,sizeof(words));s->config[b].resolve(words);}
  }
  static const uint8_t ampIds[7]={W::AmpAttack,W::AmpDecay,W::AmpSustain,W::AmpRelease,W::AmpAttackCurve,W::AmpDecayCurve,W::AmpReleaseCurve};
  // SkyBow has no amp envelope: its string rings by itself.
  bool changed=!s->modKnown&&!s->bow;
  if(!s->bow)for(unsigned i=0;i<7;++i){words[i]=uint16_t(h.word(ampIds[i]));changed|=words[i]!=s->ampWords[i];}
  if(changed){
    memcpy(s->ampWords,words,sizeof(s->ampWords));auto& a=s->ampShape;
    a.attack=Modulators::seconds(words[0]);a.decay=Modulators::seconds(words[1]);a.sustain=float(words[2])/65535.f;a.release=Modulators::seconds(words[3]);
    a.attackCurve=Modulators::bend(words[4]);a.decayCurve=Modulators::bend(words[5]);a.releaseCurve=Modulators::bend(words[6]);
  }
  s->modKnown=true;
  const bool strike=in.held&&(!s->held||in.key!=s->key);
  if(strike){s->velocity=in.velocity;s->onAt=s->now;s->struck=true;s->amp.startEnvelope();for(unsigned b=0;b<2;++b)s->mod[b].start(s->config[b],s->now|1u);}
  if(!in.held&&s->held){s->release=in.release;s->offAt=s->now;s->amp.off();s->mod[0].off();s->mod[1].off();}
  s->held=in.held;s->key=in.key;
  s->amp.advanceEnvelope(s->ampShape,dt,s->held);
  for(unsigned b=0;b<2;++b){s->freePhase[b]+=s->config[b].rate*dt;s->freePhase[b]-=floorf(s->freePhase[b]);s->mod[b].advance(s->config[b],dt,s->freePhase[b],s->held);}
  // Which physical source moved, for Add motion.
  const float now[5]={strike?in.velocity:0.f,in.held?in.pressure:0.f,in.tiltX,in.tiltY,in.pedal};
  const float fade=expf(-dt/.6f);
  for(unsigned i=0;i<5;++i){const float d=i?fabsf(now[i]-s->last[i]):now[i];s->last[i]=now[i];s->activity[i]=s->activity[i]*fade+d;}
}
const uint8_t kLearnable[5]={W::Velocity,W::Pressure,W::TiltX,W::TiltY,W::Pedal};
void learn(Host& h){
  if(top().page!=Learn||s->now-s->learnManual<1500)return;
  int best=-1;float most=.2f;for(unsigned i=0;i<5;++i)if(s->activity[i]>most){most=s->activity[i];best=int(i);}
  if(best<0)return;
  const unsigned n=rowCount(h);
  for(unsigned i=0;i<n;++i)if(rowAt(h,i).a==kLearnable[best]){if(top().sel!=i){top().sel=uint16_t(i);fit(h);}s->learnAuto=s->now;return;}
}

// ---- Drawing --------------------------------------------------------------
struct Rect { int x,y,w,h; };
void line(unsigned i,const char* text){unsigned n=0;while(n<21&&text[n]){scene->lines[i][n]=text[n];++n;}scene->lines[i][n]=0;}
void val(unsigned i,const char* text){unsigned n=0;while(n<12&&text[n]){scene->values[i][n]=text[n];++n;}scene->values[i][n]=0;}
uint8_t px(int v){return uint8_t(std::clamp(v,0,255));}
void box(int x,int y,int w,int h,uint16_t color,uint8_t style=Art::Fill){
  if(art->boxes>=Art::kBoxes||w<=0||h<=0||x>=128||y>=128)return;
  if(x<0){w+=x;x=0;}if(y<0){h+=y;y=0;}if(w<=0||h<=0)return;
  art->box[art->boxes++]={px(x),px(y),px(w),px(h),color,style,0};
}
void disc(int x,int y,int r,uint16_t color){if(art->boxes>=Art::kBoxes||x<0||y<0||x>127||y>127)return;art->box[art->boxes++]={px(x),px(y),px(r),0,color,Art::Disc,0};}
void label(int x,int y,const char* text,uint16_t color,uint8_t flags=0){
  if(art->labels>=Art::kLabels||x<0)return;
  auto& l=art->label[art->labels++];l={px(x),px(y),color,flags,{}};
  unsigned n=0;while(n<sizeof(l.text)-1&&text[n]){l.text[n]=text[n];++n;}
}
int width(const char* text,uint8_t flags=0){return int(strlen(text))*(flags&Art::Big?12:flags&Art::Bold?7:6)-1;}
void labelRight(int right,int y,const char* text,uint16_t color,uint8_t flags=0){label(right-width(text,flags),y,text,color,flags);}
void labelCentre(int centre,int y,const char* text,uint16_t color,uint8_t flags=0){label(centre-width(text,flags)/2,y,text,color,flags);}
void segment(int x0,int y0,int x1,int y1,uint16_t color){if(art->lines<Art::kLines)art->line[art->lines++]={px(x0),px(y0),px(x1),px(y1),color};}
// A trace of `count` points from x0. The caller fills the returned ys, then seals it.
uint8_t* trace(int x0,int count,uint16_t color,uint16_t fill=0,int base=0){
  if(art->traces>=Art::kTraces||count<=0)return nullptr;
  unsigned used=0;for(unsigned i=0;i<art->traces;++i)used=std::max<unsigned>(used,art->trace[i].first+art->trace[i].count);
  if(used+unsigned(count)>Art::kPoints||x0<0||x0+count>128)return nullptr;
  art->trace[art->traces]={px(x0),px(count),0,0,uint16_t(used),color,fill,px(base),0};
  return &art->ys[used];
}
void seal(){
  auto& t=art->trace[art->traces++];unsigned lo=255,hi=0;
  for(unsigned i=0;i<t.count;++i){const unsigned y=art->ys[t.first+i];lo=std::min(lo,y);hi=std::max(hi,y);}
  t.top=uint8_t(t.fill?std::min<unsigned>(lo,t.base):lo);t.bottom=uint8_t(t.fill?std::max<unsigned>(hi,t.base):hi);
}
const uint8_t kIcons[6][8]={
  {0x00,0x60,0x90,0x91,0x09,0x09,0x06,0x00},  // Wave
  {0x18,0x66,0x81,0x66,0x99,0x66,0x18,0x00},  // Mixer
  {0x04,0x0a,0xf2,0x02,0x01,0x01,0x01,0x00},  // Filter
  {0x20,0x50,0x50,0x8e,0x81,0x81,0x81,0x00},  // Amp
  {0x10,0x11,0x7c,0x10,0x14,0x0e,0x04,0x00},  // FX
  {0x3c,0x42,0x81,0x99,0x99,0x81,0x42,0x3c}}; // Motion
// SkyBow's first four parts; FX and Motion keep theirs.
const uint8_t kBowIcons[4][8]={
  {0x06,0x0f,0x1e,0x2c,0x40,0x80,0x00,0xff},  // Exciter
  {0x00,0x81,0x99,0xe7,0x81,0x81,0x00,0x00},  // String
  {0x00,0x7e,0x81,0xa5,0xa5,0x81,0x7e,0x00},  // Pickups
  {0x80,0xc0,0xa0,0x90,0x88,0x86,0x81,0xff}}; // Ring
// Fast log2 for the filter picture: within 0.01 over the range drawn.
float fastLog2(float v){
  union{float f;uint32_t u;}b{v};const float e=float(int((b.u>>23)&255)-127);
  b.u=(b.u&0x7fffff)|0x3f800000;const float m=b.f;
  return e+(-.33582878f*m+2.f)*m-.65871759f;
}
// One cycle of the wave the engine reads at a table position, after Warp.
float warped(float x,unsigned mode,float amount){
  const float u=1-x;float y=x;
  switch(mode){
    case W::WarpBendUp:y=1-u*u*u;break;case W::WarpBendDown:y=x*x*x;break;
    case W::WarpSqueeze:y=x<.5f?4*x*x*x:1-4*u*u*u;break;case W::WarpMirror:y=1-fabsf(2*x-1);break;
    case W::WarpDuty:{const float d=1-.8f*amount;return x<d?x/d:1;}
    case W::WarpSync:{const float p=x*(1+7*amount);return p-floorf(p);}
    default:return x;
  }
  return x+(y-x)*amount;
}
bool framesReady(Host& h){
  // A different table: read its frames again.
  const uint32_t table=h.word(W::TableLow)|h.word(W::TableHigh)<<16;
  if(table!=s->table){s->table=table;s->framesKnown=0;}
  if(s->framesKnown==0xffff)return true;
  for(unsigned i=0;i<16;++i)if(!(s->framesKnown&(1u<<i))&&h.frame(i,s->frames[i]))s->framesKnown|=uint16_t(1u<<i);
  if(s->framesKnown==0xffff)s->waveKey=~0u;
  return s->framesKnown==0xffff;
}
float tableSample(float position,float phase){
  const float f=std::clamp(position,0.f,1.f)*15,p=phase*32;const unsigned a=std::min<unsigned>(unsigned(f),14),i=unsigned(p)&31;
  const float t=f-float(a),u=p-floorf(p);
  const float x=float(s->frames[a][i])+(float(s->frames[a][(i+1)&31])-float(s->frames[a][i]))*u;
  const float y=float(s->frames[a+1][i])+(float(s->frames[a+1][(i+1)&31])-float(s->frames[a+1][i]))*u;
  return (x+(y-x)*t)*(1.f/127.f);
}
void waveTrace(uint8_t* ys,int count,float position,unsigned mode,float amount,int baseline,int height){
  const bool sync=mode==W::WarpSync;
  for(int i=0;i<count;++i){
    const float x=float(i)/float(count);float v=tableSample(position,warped(x,mode,amount));
    if(sync)v*=1-x*x*x*x;
    ys[i]=px(baseline-int(nearest(v*float(height))));
  }
}
void heroWave(Host& h,Rect r,bool mini,bool big){
  if(!framesReady(h)){if(!mini)labelCentre(r.x+r.w/2,r.y+r.h/2-4,"Reading wave",kGray);return;}
  const unsigned mode=W::option(W::WarpMode,uint16_t(h.word(W::WarpMode)));
  const float position=live(h,cPosition),amount=mode?live(h,cWarpAmount):0;
  const int traces=mini?3:5,sx=mini?4:big?6:5,sy=mini?5:big?9:6,count=mini?r.w-4-(traces-1)*sx:std::min(96,r.w-8-(traces-1)*sx),height=mini?4:big?12:8;
  const int x0=r.x+(r.w-count-(traces-1)*sx)/2,base=r.y+r.h-height-2;
  // The table behind: a few frames, cached until the warp or table changes.
  const uint32_t key=uint32_t(mode)|uint32_t(nearest(amount*63))<<4|uint32_t(count)<<12|uint32_t(height)<<20|uint32_t(traces)<<26;
  if(key!=s->waveKey&&traces*count<=int(sizeof(s->waveBack))){
    for(int k=0;k<traces;++k)waveTrace(s->waveBack+k*count,count,float(k)/float(traces-1),mode,amount,128,height);
    s->waveKey=key;
  }
  for(int k=traces-1;k>=0;--k){
    uint8_t* ys=trace(x0+k*sx,count,scale(accentOf(Wave),mini?106:132-13*k));if(!ys)break;
    for(int i=0;i<count;++i)ys[i]=px(base-k*sy+int(s->waveBack[k*count+i])-128);
    seal();
  }
  const float at=position*float(traces-1);const int ox=x0+int(nearest(at*float(sx))),oy=base-int(nearest(at*float(sy)));
  if(uint8_t* ys=trace(ox,count,accentOf(Wave))){waveTrace(ys,count,position,mode,amount,oy,height);seal();}
  if(!mini)disc(ox-3,oy,1,kWhite);
}
void heroFilter(Host& h,Rect r,uint16_t color,bool mini){
  const bool off=!switchOn(h,controls[cFilterOn]);
  const unsigned mode=W::option(W::FilterMode,uint16_t(h.word(W::FilterMode)));
  const Travel cut=travel(h,controls[cCutoff]);
  const float q=.3f*exp2f(4.736966f*live(h,cResonance)),k=1/q,gain=W::filterGain(live(h,cFilterGain));
  if(!mini)for(const int hz:{100,1000,10000}){const int x=r.x+int(nearest(log2f(float(hz)/20)/9.813781f*float(r.w-1)));box(x,r.y+1,1,r.h-1,kDim,Art::Dotted);}
  if(cut.routes&&!mini)box(r.x+int(nearest(cut.base*float(r.w-1))),r.y,1,r.h,scale(color,120),uint8_t(Art::Dotted|Art::Under));
  const uint16_t ink=off?scale(color,110):color;
  uint8_t* ys=trace(r.x,r.w,ink,scale(color,off?24:44),r.y+r.h-1);if(!ys)return;
  // u is f / fc; its square steps by a constant ratio per pixel.
  const float step=exp2f(2*9.813781f/float(r.w-1));float u2=exp2f(-2*9.813781f*cut.now);
  for(int x=0;x<r.w;++x,u2*=step){
    float m2=1; // Power response.
    if(!off){
      const float a=(1-u2)*(1-u2),b=k*k*u2,d=a+b+1e-9f;
      switch(mode){
        case W::FilterLow:m2=1/d;break;case W::FilterBand:m2=b/d;break;case W::FilterHigh:m2=u2*u2/d;break;
        case W::FilterNotch:m2=a/d;break;case W::FilterBell:m2=(a+gain*gain*b)/d;break;
        case W::FilterHollow:m2=(a*.25f+.05f)/d/(1+u2*u2);break;
        case W::FilterHighShelf:m2=(1+gain*gain*u2*u2)/(1+u2*u2);break;
        default:m2=(gain*gain+u2*u2)/(1+u2*u2);break;
      }
    }
    const float db=std::clamp(3.0103f*fastLog2(m2+1e-9f),-36.f,24.f);
    ys[x]=px(r.y+r.h-1-int(nearest((db+36)*(1.f/60.f)*float(r.h-1))));
  }
  seal();
  if(!mini&&!off){const int x=r.x+int(nearest(cut.now*float(r.w-1)));box(x-1,r.y+r.h-1,3,1,kWhite);box(x,r.y+r.h-2,1,1,kWhite);}
}
// first: the envelope's Attack control (Decay, Sustain, Release follow it).
void heroEnv(Host& h,Rect r,uint16_t color,unsigned first,int handle,bool mini){
  const bool amp=first==cAmpA;const unsigned bank=first==cE2A?1:0;
  const float a=float(raw(h,controls[first]))/65535.f,d=float(raw(h,controls[first+1]))/65535.f,sus=amp?live(h,first+2):float(raw(h,controls[first+2]))/65535.f,rel=float(raw(h,controls[first+3]))/65535.f;
  const unsigned curves=first+(amp?6:7);
  // Modulators::curve with its exponential taken once per segment.
  const auto bent=[&](unsigned control){const float b=Modulators::bend(uint16_t(raw(h,controls[control])));return b==0?1.f:expf(4*b);};
  const auto curve=[](float x,float k){return k==1?x:x/(x+k*(1-x));};
  const float ac=bent(curves),dc=bent(curves+1),rc=bent(curves+2);
  const int pad=mini?0:3,x0=r.x+pad,wd=r.w-2*pad-1,yb=r.y+r.h-(mini?1:2),yt=r.y+(mini?1:4),hg=yb-yt;
  const float wa=2+float(wd)*.26f*a,wdc=2+float(wd)*.26f*d,ws=float(wd)*.18f,wr=2+float(wd)*.26f*rel;
  const float xa=wa,xd=xa+wdc,xs=xd+ws,xr=xs+wr;const int count=std::min(wd+1,int(xr)+2);
  if(!mini)box(x0,yb,wd+1,1,scale(color,70),Art::Under);
  uint8_t* ys=trace(x0,count,color,scale(color,40),yb);if(!ys)return;
  for(int i=0;i<count;++i){
    const float x=float(i);
    const float level=x<xa?curve(x/wa,ac):x<xd?1+(sus-1)*curve((x-xa)/wdc,dc):x<xs?sus:x<xr?sus*(1-curve((x-xs)/wr,rc)):0;
    ys[i]=px(yb-int(nearest(level*float(hg))));
  }
  seal();
  if(mini)return;
  const int hx[3]={x0+int(nearest(xa)),x0+int(nearest(xd)),x0+int(nearest(xr))},hy[3]={yt,yb-int(nearest(sus*float(hg))),yb};
  for(int i=0;i<3;++i){
    if(i==handle){box(hx[i]-3,hy[i]-3,7,7,0x0000);box(hx[i]-3,hy[i]-3,7,7,kWhite,Art::Frame);box(hx[i]-1,hy[i]-1,3,3,kWhite);}
    else box(hx[i]-1,hy[i]-1,3,3,color);
  }
  // Playhead: where the last key's envelope is now.
  const Modulators::Envelope& e=amp?s->amp:static_cast<const Modulators::Envelope&>(s->mod[bank]);
  if(s->struck&&!e.done()){
    const float as=Modulators::seconds(uint16_t(raw(h,controls[first]))),ds=Modulators::seconds(uint16_t(raw(h,controls[first+1])));
    float x=xd+ws*.5f;
    if(e.stage==Modulators::Envelope::Attack)x=as>0?xa*e.time/as:xa;
    else if(e.stage==Modulators::Envelope::Decay)x=ds>0?xa+wdc*e.time/ds:xd;
    else if(e.stage==Modulators::Envelope::Release){const float rs=Modulators::seconds(uint16_t(raw(h,controls[first+3])));x=xs+(rs>0?wr*std::min(1.f,e.time/rs):wr);}
    else if(e.stage==Modulators::Envelope::Delay)x=0;
    disc(x0+int(nearest(x)),yb-int(nearest(e.env*float(hg))),2,kWhite);
  }
}
void heroLayers(Host& h,Rect r,uint16_t color,int selected,bool mini,bool big){
  static const char* const names[5]={"Os1","Os2","Sub","Nse","Atk"};
  const int gap=mini?2:4,bw=(r.w-gap*6)/5,labels=mini?0:9,top=r.y+(big?2:1),bottom=r.y+r.h-1-labels,hg=bottom-top;
  for(int i=0;i<5;++i){
    const int x=r.x+gap+i*(bw+gap);const bool on=selected==i;
    const Travel t=travel(h,controls[rLayers[i]]);const int fill=int(nearest(t.now*float(hg-2))),base=int(nearest(t.base*float(hg-2)));
    box(x,top,bw,hg,on?kWhite:scale(color,100),Art::Frame);
    if(fill>0)box(x+1,bottom-1-fill,bw-2,fill,on?color:scale(color,170));
    if(!mini&&t.routes)box(x+1,bottom-1-base,bw-2,1,kWhite);
    if(!mini)labelCentre(x+bw/2,bottom+2,names[i],on?kWhite:kGray);
  }
}
float randomStep(unsigned step){uint32_t v=step*2654435761u+12345u;v^=v>>13;v*=0x5bd1e995u;v^=v>>15;return float(v>>8)*(2.f/16777215.f)-1;}
float lfoShape(unsigned shape,float x,unsigned step,float glide){
  switch(shape){
    case 0:{const float y=4*x-2,a=y*(2-fabsf(y));return -(.225f*(a*fabsf(a)-a)+a);}
    case 1:return 1-4*fabsf(x-.5f);case 2:return 2*x-1;case 3:return 1-2*x;case 4:return x<.5f?1.f:-1.f;
    // Random is drawn as it plays: stepped, or eased toward its spline by Smooth.
    default:return Modulators::RandomSteps::curve(randomStep(step+8),randomStep(step+9),randomStep(step+10),randomStep(step+11),x,glide);
  }
}
void heroLfo(Rect r,uint16_t color,unsigned bank,bool mini){
  const Modulators::Config& c=s->config[bank];
  const int pad=mini?0:2,x0=r.x+pad,w=r.w-2*pad,mid=r.y+r.h/2,amp=r.h/2-(mini?1:3);
  if(!mini)box(x0,mid,w,1,kDim,uint8_t(Art::Dotted|Art::Under));
  uint8_t* ys=trace(x0,w,color);if(!ys)return;
  for(int i=0;i<w;++i){
    float p=float(i)/float(w-1)+c.phase;const unsigned step=unsigned(p);p-=floorf(p);
    float v=lfoShape(c.shape,p,step,c.glide);if(c.unipolar)v=.5f+.5f*v;
    ys[i]=px(mid-int(nearest(v*float(amp))));
  }
  seal();
  // The dot rides the one drawn cycle at the LFO's own speed.
  float p=s->mod[bank].phase-c.phase;p-=floorf(p);
  disc(x0+int(p*float(w-1)),mid-int(nearest(s->mod[bank].lfo*float(amp))),mini?1:2,kWhite);
}
void heroMotion(Host& h,Rect r,uint16_t color){
  static const uint8_t first[4]={cE1A,0,cE2A,1};static const uint8_t source[4]={W::Envelope1,W::Lfo1,W::Envelope2,W::Lfo2};
  for(unsigned i=0;i<4;++i){
    const int x=r.x+int(i%2)*65,y=r.y+int(i/2)*24;const unsigned n=routesFrom(h,source[i]);
    char count[6];Text(count,sizeof(count)).s("\x1a").n(int32_t(n));
    label(x+1,y+2,kSourceNames[source[i]],n?kSoft:kGray);label(x+1,y+12,count,n?kRose:kDim);
    const Rect cell{x+33,y+1,28,21};const uint16_t ink=n?color:scale(color,120);
    if(i%2)heroLfo(cell,ink,first[i],true);else heroEnv(h,cell,ink,first[i],-1,true);
  }
}
void heroFx(Host& h,Rect r,uint16_t color,int selected,bool mini){
  const auto& rack=h.rack();const auto& ids=rack.order;
  const unsigned bypass=rack.values[SynthFx::kEqRow4][SynthFx::kBypass];
  unsigned n=0;while(n<SynthFx::kSlots&&ids[n])++n;
  const int bw=mini?5:14,bh=mini?8:13,gap=mini?2:1,x0=r.x+(r.w-int(n)*(bw+gap)+gap)/2,y=r.y+(r.h-bh)/2;
  box(r.x+1,y+bh/2,r.w-2,1,scale(color,110),Art::Under);
  if(!n&&!mini){labelCentre(r.x+r.w/2,r.y+r.h-12,"Empty rack",kGray);return;}
  for(unsigned i=0;i<n;++i){
    const int x=x0+int(i)*(bw+gap);const bool on=!SynthFx::bypassed(bypass,ids[i]);
    box(x,y,bw,bh,on?color:0x0000);box(x,y,bw,bh,int(ids[i])==selected?kWhite:on?color:kDim,Art::Frame);
    if(!mini)label(x+2,y+3,kEffectTags[ids[i]],on?0x0000:kGray);
  }
}
// A curve: n 0 is linear, else the sound's drawn curve n.
void curveWords(Host& h,unsigned n,uint16_t* w){
  if(s->bow){memcpy(w,h.bowMatrix().curve(n-1),W::kCurveWords*sizeof(uint16_t));return;}
  for(unsigned i=0;i<W::kCurveWords;++i)w[i]=uint16_t(h.word(W::kCurveBase+(n-1)*W::kCurveWords+i));
}
float curveValue(Host& h,unsigned n,float x){
  if(!n)return x;
  uint16_t w[W::kCurveWords];curveWords(h,n,w);
  return W::validCurve(w)?W::curveAt(w,x):x;
}
// A small picture of a curve, enough to tell the four apart.
void curveThumb(Host& h,unsigned n,int x,int y,int w,int ht,uint16_t color){
  box(x,y,w,ht,kDark,Art::Frame);
  uint8_t* ys=trace(x+1,w-2,color);if(!ys)return;
  uint16_t words[W::kCurveWords];bool drawn=n>0;
  if(drawn){curveWords(h,n,words);drawn=W::validCurve(words);}
  for(int i=0;i<w-2;++i){const float u=float(i)/float(w-3),v=drawn?W::curveAt(words,u):u;ys[i]=px(y+ht-2-int(nearest(v*float(ht-3))));}
  seal();
}
// The modifier page's picture: its curve large, with the source riding it.
void heroCurve(Host& h,Rect r,uint16_t color,unsigned modifier){
  const auto m=modifierAt(h,modifier);if(m.source==W::SourceCount)return;
  const int x0=r.x+30,w=68,y0=r.y+2,ht=r.h-6;
  curveThumb(h,m.curve,x0,y0,w,ht,color);
  const float v=sourceValue(h,m.source,s->in),a=std::min(fabsf(v),1.f),y=curveValue(h,m.curve,a);
  disc(x0+1+int(nearest(a*float(w-3))),y0+ht-2-int(nearest(y*float(ht-3))),2,kWhite);
  label(r.x+2,y0+ht-9,kSourceBriefs[m.source],kGray);
}
void heroControl(Host& h,Rect r,uint16_t color,unsigned control){
  const Control& c=controls[control];const Travel t=travel(h,c);char text[13];
  const int x0=6,w=115,y=r.y+24;
  describe(h,c,uint32_t(nearest(t.now*65535)),text,sizeof(text));if(strlen(text)>10)text[10]=0;labelCentre(64,r.y+3,text,kWhite,Art::Big);
  box(x0-1,y,w+3,8,kDim,Art::Frame);
  if(t.routes)box(x0+int(nearest(t.low*float(w))),y+1,int(nearest((t.high-t.low)*float(w)))+1,6,scale(kRose,120));
  box(x0+int(nearest(t.base*float(w))),y+1,2,6,color);box(x0+int(nearest(t.now*float(w))),y-1,2,10,kWhite);
  describe(h,c,uint32_t(nearest(t.low*65535)),text,sizeof(text));if(strlen(text)>7)text[7]=0;label(x0,r.y+36,text,kGray);
  describe(h,c,uint32_t(nearest(t.high*65535)),text,sizeof(text));if(strlen(text)>7)text[7]=0;labelRight(x0+w,r.y+36,text,kGray);
}
// The attack that plays, mirrored about a centre line and scaled to its own peak.
void heroAttack(Host& h,Rect r,uint16_t color){
  const uint8_t* peaks=s->attackPeaks;
  if(!h.attackShape(s->attackPeaks)){labelCentre(r.x+r.w/2,r.y+r.h/2-4,"Reading attack",kGray);return;}
  constexpr int columns=int(MusicalSpi::kAttackShapeColumns);
  unsigned most=1;for(int i=0;i<columns;++i)most=std::max<unsigned>(most,peaks[i]);
  const int n=std::min(r.w,columns),x0=r.x+(r.w-n)/2,mid=r.y+r.h/2,reach=r.h/2-2;
  box(x0,mid,n,1,scale(color,90),Art::Under);
  for(const int side:{-1,1}){
    uint8_t* ys=trace(x0,n,color,scale(color,70),mid);if(!ys)return;
    for(int i=0;i<n;++i)ys[i]=px(mid+side*int(nearest(float(peaks[i*columns/n])*float(reach)/float(most))));
    seal();
  }
}
#include "sound_editor_skybow_art.h"
void hero(Host& h,unsigned page,Rect r,uint16_t color,bool mini,bool big){
  const PageDef& d=pages[page];const Level& l=top();
  if(d.hero>=hBowString){heroBow(h,d.hero,r,color,mini,big);return;}
  switch(d.hero){
    case hWave:heroWave(h,r,mini,big);break;
    case hFilter:heroFilter(h,r,color,mini);break;
    case hEnv:heroEnv(h,r,color,d.padX,s->pad&&!mini?int(s->handle):-1,mini);break;
    case hLayers:heroLayers(h,r,color,mini?-1:s->pad?int(s->bar):page==Mixer&&l.sel<5?int(l.sel):-1,mini,big);break;
    case hLfo:heroLfo(r,color,page==Lfo2?1:0,mini);break;
    case hMotion:if(mini)heroLfo(r,color,0,true);else heroMotion(h,r,color);break;
    case hFx:heroFx(h,r,color,mini?-1:page==Fx?(l.sel<SynthFx::kEffects?int(effectRow(l.sel)):-1):int(page-FxDist+1),mini);break;
    default:break;
  }
}
void later(uint8_t kind,unsigned page,Rect r,uint16_t color,bool mini=false,bool big=false,unsigned arg=0){
  picture={kind,uint8_t(page),uint8_t(arg),mini,big,int16_t(r.x),int16_t(r.y),int16_t(r.w),int16_t(r.h),color};
}
// Footer: the left hint, the right hint in the page's colour, and a click hint between.
// With no left hint the click hint takes its place.
void footer(const char* left,const char* middle,const char* right,bool click=true){
  if(noticing()){line(MenuDisplay::kFooter,s->notice);scene->centerMask|=uint16_t(1u<<MenuDisplay::kFooter);scene->rowColor[MenuDisplay::kFooter]=kWhite;return;}
  line(MenuDisplay::kFooter,left);val(MenuDisplay::kFooter,right);
  if(!*middle)return;
  if(!click){labelCentre(64,120,middle,kSoft);return;}
  const int x=*left?58-(width(middle)+7)/2:0;disc(x+2,123,2,kWhite);label(x+7,120,middle,kSoft);
}
// What a flick left does to a held value: a motion or modifier at zero goes.
const char* letGoHint(Host& h,const Row& row){
  const bool zero=row.kind==rRoute||row.kind==rFxRoute?!connectionDepth(h,connectionOf(row)):
    (row.kind==rModifier||(row.kind==rModField&&row.b==mfDepth))&&!modifierAt(h,row.a).depth;
  return zero?"\x1b Remove":"\x1b Done";
}
void routeText(Host& h,const Row& row,bool full,char* name,unsigned size,int32_t& depth){
  Text t(name,size);
  if(row.kind==rRoute&&s->bow){
    const unsigned source=connectionSource(h,row.a);depth=connectionDepth(h,row.a);
    if(!full){t.s(kSourceNames[source]);return;}
    const int c=connectionControl(h,row.a);t.s(kSourceBriefs[source]).s("\x1a").s(c>=0?controlBrief(h,unsigned(c)):"");
  }else if(row.kind==rRoute){
    const auto r=patchRoute(h,row.a);depth=r.depth;
    if(!full){t.s(kSourceNames[r.source]);return;}
    const unsigned dest=patchDestination(h,row.a);const int c=controlForPatch(dest);
    t.s(kSourceBriefs[r.source]).s("\x1a").s(c>=0?controls[c].brief:W::kNames[dest]);
  }else{
    depth=fxDepth(h,row.a,row.b);const unsigned source=kRackSources[row.b];
    if(!full){t.s(kSourceNames[source]);return;}
    const int c=controlForRack(SynthFx::kTargetIds[row.a]);t.s(kSourceBriefs[source]).s("\x1a").s(c>=0?controls[c].brief:"FX");
  }
}
// What a link to one of SkyBow's pages says of it.
void bowLinkText(Host& h,unsigned page,Text& t){
  char value[13];
  switch(page){
    case BowPitch:describe(h,controls[cSOffset],raw(h,controls[cSOffset]),value,sizeof(value));t.s(value).s(" ");break;
    case BowPartner:if(partOn(h,ptPartner))t.n(int32_t(bowRatio(h,0))).s(":").n(int32_t(bowRatio(h,1))).s(" ");else t.s("Off ");break;
    case BowTouch:if(partOn(h,ptTouch)){describe(h,controls[cSTouchPos],raw(h,controls[cSTouchPos]),value,sizeof(value));t.s(value).s(" ");}else t.s("Off ");break;
    case BowContact:if(partOn(h,ptContact))t.s(bowChoiceName(h,controls[cSContactMode],bowChoice(h,controls[cSContactMode]))).s(" ");else t.s("Off ");break;
    case BowDrive:if(partOn(h,ptDrive))t.s(kDrivePlaces[driveModel(h)<3?0:1]).s(" ");else t.s("Off ");break;
    case BowBody:if(partOn(h,ptBody))t.s(kBodyBanks[bowChoice(h,controls[cSBodyBank])]).s(" ");else t.s("Off ");break;
    default:break;
  }
}
Row drawRows(Host& h,unsigned n){
  const Level& l=top();const Layout lay=layout();
  Row selected{rNothing,0,0,0};
  unsigned cursor=0;
  const Effects effects=l.page==Fx?Effects(h.rack()):Effects();
  const bool exciters=l.page==Picker&&controls[l.arg].id==3;
  const int playing=exciters?int(bowExciter(h)):l.page==Picker?pickCurrent(h,controls[l.arg]):-1;
  if(n)scene->selected=int8_t(lay.first+l.sel-l.top);
  if(s->edit)scene->edited=scene->selected;
  for(unsigned i=l.top;i<n&&i<unsigned(l.top)+lay.rows;++i){
    const unsigned at=lay.first+i-l.top;const int y=int(MenuDisplay::lineY(at));const Row row=l.page==Routes?nextRoute(h,cursor,i==l.top?l.top:0):rowAt(h,i);
    if(i==l.sel)selected=row;
    char text[24];
    switch(row.kind){
      case rControl:{
        const Control& c=controls[row.a];const char* name=controlName(h,row.a);line(at,name);
        if(c.kind==Link){
          Text t(text,13);
          if(c.id>=BowExciter)bowLinkText(h,c.id,t);
          else if(c.id==Unison)t.n(int32_t(choice(h,controls[cVoices])+1)).s(" voices ");
          else if(c.id==Pitch)t.n(int32_t(h.word(W::CarrierRatioNum))).s(":").n(int32_t(h.word(W::CarrierRatioDen))).s(" ");
          else if(c.id==Routes)t.n(int32_t(connectionCount(h))).s(" ");
          else if(c.id==Drive)t.s(kDrives[choice(h,controls[cDriveMode])]).s(" ");
          else if(c.id==Body)t.s(kBodies[choice(h,controls[cBodyType])]).s(" ");
          else if(c.id==Lfo1||c.id==Lfo2){const unsigned b=c.id==Lfo2;t.s("\x1a").n(int32_t(routesFrom(h,b?W::Lfo2:W::Lfo1))).s(" ");}
          else if(c.id==Env1||c.id==Env2){const unsigned b=c.id==Env2;t.s("\x1a").n(int32_t(routesFrom(h,b?W::Envelope2:W::Envelope1))).s(" ");}
          t.s("\x10");val(at,text);break;
        }
        if(c.kind==Pick&&c.id==3){Text(text,13).s(kExciterNames[bowExciter(h)]).s(" \x10");val(at,text);break;}
        if(c.kind==Switch||c.kind==EffectOn||c.kind==Part){
          const bool on=c.kind==EffectOn?effectOn(h,c.id):switchOn(h,c);
          val(at,on?"On":"Off");scene->toggleMask|=uint16_t(1u<<at);if(on)scene->toggleOn|=uint16_t(1u<<at);break;
        }
        if(c.kind==Ratio&&s->edit&&i==l.sel){
          // The number being changed stands in the edit box.
          Text t(text,13);t.n(int32_t(ratioPart(h,c,s->field)));val(at,text);
          Text o(text,24);if(s->field)o.s("Ratio  ").n(int32_t(ratioPart(h,c,0))).s(":_");else o.s("Ratio  _:").n(int32_t(ratioPart(h,c,1)));
          line(at,text);break;
        }
        value(h,c,text,13);val(at,text);
        if(c.kind==Cont){
          const Travel t=travel(h,c);scene->meterMask|=uint16_t(1u<<at);scene->meter[at]=uint8_t(nearest(t.base*255));
          if(t.routes){
            // What moves it: its travel on the meter, where it is now, and a mark by its name.
            const int x0=4+int(nearest(t.low*120)),x1=4+int(nearest(t.high*120)),now=4+int(nearest(t.now*119));
            box(x0,y+9,std::max(1,x1-x0),1,kRose);box(now,y+8,2,2,kWhite);
            label(4+int(strlen(name))*6+2,y+1,"~",kRose);
          }
        }
        break;}
      case rEffect:{
        line(at,kEffectNames[row.a]);const bool on=effects.on(row.a);
        val(at,on?"On":"Off");scene->toggleMask|=uint16_t(1u<<at);if(on)scene->toggleOn|=uint16_t(1u<<at);
        const bool present=effects.contains(row.a);
        if(!present)scene->rowColor[at]=kGray;
        if(i==l.sel)footer("\x1b Back",!present?"Add":on?"Off":"On","Open \x1a");
        break;}
      case rRoute:case rFxRoute:{
        const unsigned c=connectionOf(row);int32_t depth=0;routeText(h,row,l.page==Routes,text,22,depth);depth=connectionDepth(h,c);line(at,text);
        // Modifiers on it: a count after its name.
        const unsigned mods=modifiersOn(h,c),nameEnd=4+unsigned(strlen(text))*6;
        if(mods&&nameEnd<80){char count[4];Text(count,sizeof(count)).s("x").n(int32_t(mods));label(int(nameEnd)+2,y+1,count,kRose);}
        const bool off=bypassed(h,c);
        Text t(text,13);t.f(float(depth)*(100.f/65536.f),0,true).s("%");if(off)t.s(" off");val(at,text);
        if(off)scene->rowColor[at]=kGray;
        // Depth either side of a centre mark.
        const int mid=64,end=mid+int(nearest(float(depth)*(56.f/65536.f)));const uint16_t ink=off?kGray:kRose;
        box(8,y+9,113,1,scale(ink,60));box(std::min(mid,end),y+9,std::max(1,std::abs(end-mid)),1,ink);box(mid,y+8,1,2,kGray);
        break;}
      case rCurve:{
        const unsigned curve=routeCurveOf(h,row.a);line(at,"Curve");
        Text t(text,13);if(curve)t.s("Curve ").n(int32_t(curve));else t.s("Linear");val(at,text);
        curveThumb(h,curve,58,y,14,9,kRose);break;}
      case rRange:line(at,"Range");val(at,rangeName(h,row.a));break;
      case rBypass:{
        const bool on=!bypassed(h,row.a);line(at,"On");val(at,on?"On":"Bypassed");
        scene->toggleMask|=uint16_t(1u<<at);if(on)scene->toggleOn|=uint16_t(1u<<at);break;}
      case rModifier:case rModField:{
        const auto m=modifierAt(h,row.a);
        if(row.kind==rModifier){Text(text,22).s("x ").s(kSourceNames[m.source]);line(at,text);}
        else{static const char* const names[mfCount]={"Source","Curve","Depth","Remove"};line(at,names[row.b]);}
        if(row.kind==rModField&&row.b==mfRemove){scene->rowColor[at]=kRose;break;}
        if(row.kind==rModField&&row.b==mfSource){val(at,kSourceNames[m.source]);break;}
        if(row.kind==rModField&&row.b==mfCurve){
          Text t(text,13);if(m.curve)t.s("Curve ").n(int32_t(m.curve));else t.s("Linear");val(at,text);
          curveThumb(h,m.curve,58,y,14,9,kRose);break;
        }
        // Its curve, then its depth on a bar like a route's.
        if(m.curve)curveThumb(h,m.curve,80,y,14,9,kRose);
        Text t(text,13);t.f(float(m.depth)*(100.f/float(W::kModifierUnity)),0,true).s("%");val(at,text);
        const int mid=64,end=mid+int(nearest(float(m.depth)*(56.f/float(W::kModifierUnity))));
        box(8,y+9,113,1,scale(kRose,60));box(std::min(mid,end),y+9,std::max(1,std::abs(end-mid)),1,kRose);box(mid,y+8,1,2,kGray);
        break;}
      case rAddMod:line(at,"+ Add modifier");scene->rowColor[at]=kRose;break;
      case rRemove:line(at,"Remove motion");scene->rowColor[at]=kRose;break;
      case rOption:{
        // The sound's own option is checked; the one playing in its place is marked as heard.
        Text t(text,sizeof(text));
        if(exciters)t.s(kExciterNames[std::min<unsigned>(row.a,kSampleExciter)]);else if(!pickName(h,controls[l.arg],int(row.a),t))t.s("Reading...");
        line(at,text);
        if(int(row.a)==s->picker.original)scene->confirmed=int8_t(at);
        else if(int(row.a)==playing)scene->previewed=int8_t(at);
        break;}
      case rAdd:line(at,"+ Add motion");scene->rowColor[at]=kRose;break;
      case rSource:{
        line(at,kSourceNames[row.a]);const float v=sourceValue(h,row.a,s->in);
        const int x=84,w=38;box(x,y+2,w,5,i==l.sel?kGray:kDim,Art::Frame);
        if(bipolar(h,row.a)){const int c=x+w/2,e=c+int(nearest(v*float(w/2-1)));box(std::min(c,e),y+3,std::abs(e-c)+1,3,kRose);}
        else box(x+1,y+3,int(nearest(std::clamp(v,0.f,1.f)*float(w-2))),3,kRose);
        if(i==l.sel&&s->now-s->learnAuto<800)box(x-2,y,w+4,9,kWhite,Art::Frame);
        break;}
      case rAction:
        line(at,kActionNames[row.a]);
        if(row.a==aCompare){val(at,s->comparing?"As opened":"Edited");}
        else if(row.a==aUndo)val(at,undoName());
        else if(row.a==aKeys){const bool on=h.keyControls();val(at,on?"On":"Off");scene->toggleMask|=uint16_t(1u<<at);if(on)scene->toggleOn|=uint16_t(1u<<at);}
        break;
      default:break;
    }
  }
  if(n>lay.rows){
    const int y0=int(MenuDisplay::lineY(lay.first)),span=int(lay.rows)*10,thumb=std::max(6,span*int(lay.rows)/int(n)),at=y0+(span-thumb)*int(l.top)/int(n-lay.rows);
    box(127,y0,1,span,kDark);box(127,at,1,thumb,kGray);
  }
  return selected;
}
const int16_t kHexX[6]={64,111,111,64,17,17},kHexY[6]={10,37,91,118,91,37};
const int16_t kLabelX[6]={64,108,108,64,21,21},kLabelY[6]={24,45,81,102,81,45};
void drawHex(Host& h){
  scene->section=Section::Settings;
  for(unsigned i=0;i<6;++i)segment(kHexX[i],kHexY[i],kHexX[(i+1)%6],kHexY[(i+1)%6],0x3186);
  for(unsigned i=0;i<6;++i){
    const unsigned page=hexPage(i);const uint16_t color=accentOf(page);const bool on=s->sector==int(i);
    const char* title=pages[page].title;const int w=width(title),x=i==0||i==3?kLabelX[i]-w/2:i<3?kLabelX[i]-w:kLabelX[i];
    disc(kHexX[i],kHexY[i],on?3:2,on?color:scale(color,190));
    if(on)box(x-2,kLabelY[i]-1,w+4,10,MenuDisplay::shade(color),Art::Under);
    label(x,kLabelY[i],title,on?color:kWhite);
    if(art->glyphs<Art::kGlyphs){auto& g=art->glyph[art->glyphs++];g.x=px(x+w/2-4);g.y=px(kLabelY[i]-10);g.color=color;memcpy(g.rows,s->bow&&i<4?kBowIcons[i]:kIcons[i],8);}
  }
  // The middle: the wave as it sounds, or a look at the part the stick points to.
  const Rect middle{36,53,56,20};
  const unsigned preview=hexPage(s->hexMoved&&s->sector>=0?unsigned(s->sector):0u);
  later(picHero,preview,middle,accentOf(preview),true);
  // The quick menu's shape, so say which hexagon this is. What the button does
  // is in the corner, clear of the parts: a click opens the menu, a hold leaves.
  label(1,1,"Edit sound",kLilac,Art::Bold);
  disc(3,113,2,kWhite);label(8,110,"Menu",kSoft);
  if(noticing()){line(MenuDisplay::kFooter,s->notice);scene->centerMask|=uint16_t(1u<<MenuDisplay::kFooter);return;}
  label(1,120,"Hold: home",kSoft);
  char name[sizeof(Art::Label::text)];Text(name,sizeof(name)).s(*h.name()?h.name():engineName());
  labelRight(s->dirty?121:127,120,name,kLilac);if(s->dirty)disc(125,123,1,MenuDisplay::accent(Section::Presets));
}
void drawPad(Host& h,uint16_t color){
  const PageDef& d=def();unsigned cx,cy;padControls(h,cx,cy);char text[24];
  const bool last=d.pad!=pEnv||s->handle==2;
  if(d.pad==pMix){
    const Control& c=controls[cy];Text(text,sizeof(text)).s("\x18\x19 ").s(c.name);line(1,text);scene->rowColor[1]=color;value(h,c,text,13);val(1,text);
    later(picLayers,top().page,{0,24,128,84},color,false,true,s->bar);
    footer("","Done","\x1b\x1a Layer");return;
  }
  static const char* const corner[3]={"Attack","Decay","Release"};
  if(cy!=cNone){const Control& c=controls[cy];Text(text,sizeof(text)).s("\x18\x19 ").s(controlName(h,cy));line(1,text);scene->rowColor[1]=color;value(h,c,text,13);val(1,text);}
  if(cx!=cNone){const Control& c=controls[cx];Text(text,sizeof(text)).s("\x1b\x1a ").s(d.pad==pEnv?corner[s->handle]:controlName(h,cx));line(10,text);scene->rowColor[10]=color;value(h,c,text,13);val(10,text);}
  const Rect r{2,25,124,74};
  box(0,23,128,78,scale(color,90),uint8_t(Art::Frame|Art::Under));
  // Named settings and corner words are read against a dimmer picture.
  const bool marked=s->bow&&(top().page==BowString||top().page==BowExciter);
  if(d.hero!=hFx)later(picHero,top().page,r,d.pad==pEnv?color:scale(color,marked?70:190),false,true);
  if(marked)bowPadMarks(h,top().page,r);
  if(d.pad==pXY){
    const float x=s->working[0]?s->work[0]/65535.f:float(raw(h,controls[cx]))/65535.f,y=s->working[1]?s->work[1]/65535.f:float(raw(h,controls[cy]))/65535.f;
    const int dx=r.x+int(nearest(x*float(r.w-1))),dy=r.y+r.h-1-int(nearest(y*float(r.h-1)));
    for(unsigned i=0;i<s->trailCount;++i){
      const auto& t=s->trail[i];const uint32_t age=s->now-t.at;if(age>=1400)continue;
      box(r.x+int(nearest(t.x*float(r.w-1))),r.y+r.h-1-int(nearest(t.y*float(r.h-1))),1,1,scale(kWhite,240-unsigned(age)*200/1400));
    }
    box(r.x,dy,r.w,1,kGray,Art::Dotted);box(dx,r.y,1,r.h,kGray,Art::Dotted);
    disc(dx,dy,3,0x0000);disc(dx,dy,2,kWhite);
  }
  footer("",last?"Done":"Next","Lean = glide");
}
void drawPicker(Host& h,unsigned n){
  const Level& l=top();const Control& c=controls[l.arg];
  // It wears the colours of the page it opened from.
  const unsigned from=s->stack[s->depth-2].page;const uint16_t color=accentOf(from);
  scene->section=pages[from].section;scene->soundMarkers=true;
  if(c.id==3){
    line(0,"Exciter");
    {const char* parent=pages[from].title;unsigned k=0;while(k<sizeof(scene->crumb)-1&&parent[k]){scene->crumb[k]=parent[k];++k;}scene->crumb[k]=0;}
    later(picHero,BowExciter,{0,13,128,48},color);drawRows(h,n);footer("\x1b Back","","Select \x1a");return;
  }
  line(0,pickerTitle(c));
  {const char* parent=pages[from].title;unsigned n=0;while(n<sizeof(scene->crumb)-1&&parent[n]){scene->crumb[n]=parent[n];++n;}scene->crumb[n]=0;}
  later(picAsset,l.page,{0,13,128,48},color,false,false,c.id);
  drawRows(h,n);
  if(!noticing()&&(s->job.active||h.assetBusy())){line(MenuDisplay::kFooter,s->job.restore?"Going back...":"Loading preview...");return;}
  footer("\x1b Back","","Select \x1a");
}
void drawPage(Host& h,unsigned n){
  const Level& l=top();const PageDef& d=def();const uint16_t color=accentOf(l.page);
  if(l.page==Picker){drawPicker(h,n);return;}
  scene->section=d.section;
  char heading[22];const char* title=l.page==ControlMotion?controlBrief(h,l.arg):d.title;
  if(l.page==Connection||l.page==ModSource){int32_t depth;routeText(h,connectionRow(l.arg),true,heading,sizeof(heading),depth);title=heading;}
  else if(l.page==Modifier){Text(heading,sizeof(heading)).s("x ").s(kSourceNames[modifierAt(h,l.arg).source]);title=heading;}
  line(0,title);
  {const char* parent=l.page==ControlMotion?"Motion":l.page==Sound?"":pages[l.page].parent==Hex?"Sound":pages[d.parent].title;
   unsigned n=0;while(n<sizeof(scene->crumb)-1&&parent[n]){scene->crumb[n]=parent[n];++n;}scene->crumb[n]=0;}
  if(s->pad){drawPad(h,color);return;}
  const Row row=drawRows(h,n);
  switch(l.page){
    case Sound:{
      line(1,*h.name()?h.name():"Unsaved sound");line(2,engineName());scene->rowColor[2]=kLilac;
      char text[13];Text(text,sizeof(text)).s("DSP ").n(int32_t(h.load())).s("%");val(2,text);
      if(s->comparing){line(3,"Hearing it as opened");scene->rowColor[3]=MenuDisplay::accent(Section::Tuning);}
      else if(s->dirty){line(3,"Edited");scene->rowColor[3]=MenuDisplay::accent(Section::Presets);}
      footer("\x1b Back","",row.a==aCompare&&s->comparing?"Edits \x1a":kActionHints[row.a]);return;}
    case Learn:{
      char text[22];Text(text,sizeof(text)).s(controlBrief(h,l.arg)).s(" moved by");line(1,text);
      line(2,"Move one, or pick:");scene->rowColor[2]=kGray;
      footer("\x1b Back","","Pick \x1a");return;}
    case Routes:
      if(!n){line(4,"Nothing moves yet.");line(6,"Edit a control, then");line(7,"flick \x1a for motion.");scene->rowColor[4]=scene->rowColor[6]=scene->rowColor[7]=kGray;scene->centerMask=uint16_t((1u<<4)|(1u<<6)|(1u<<7));}
      if(s->edit)footer(letGoHint(h,row),"\x18\x19","More \x1a",false);else footer("\x1b Back",!n?"":bypassed(h,connectionOf(row))?"On":"Off",!n?"":"Depth \x1a");return;
    case Connection:{
      // The control it moves, as Control motion shows it.
      const unsigned c=l.arg;const int control=connectionControl(h,c);
      if(control>=0)later(picControl,l.page,{0,13,128,48},accentOf(l.page),false,false,unsigned(control));
      const char* right=row.kind==rBypass?"Toggle \x1a":row.kind==rAddMod?"Add \x1a":row.kind==rRemove?"Remove \x1a":row.kind==rControl?"Open \x1a":row.kind==rCurve||row.kind==rRange?(s->edit?"":"Edit \x1a"):s->edit?"Shape \x1a":"Depth \x1a";
      footer(s->edit?letGoHint(h,row):"\x1b Back",s->edit?"\x18\x19":"",right,false);return;}
    case Modifier:{
      later(picCurve,l.page,{0,13,128,48},accentOf(l.page),false,false,l.arg);
      footer(s->edit?letGoHint(h,row):"\x1b Back",s->edit?"\x18\x19":"",row.b==mfRemove?"Remove \x1a":s->edit?"":"Edit \x1a",false);return;}
    case ModSource:{
      line(1,"Scaled by what?");line(2,globalOnly(l.arg)?"Rack: global sources":"Pick a source:");scene->rowColor[2]=kGray;
      footer("\x1b Back","","Pick \x1a");return;}
    case ControlMotion:{
      later(picControl,l.page,{0,13,128,48},accentOf(homePage(l.arg)),false,false,l.arg);
      if(s->edit)footer(letGoHint(h,row),"\x18\x19","More \x1a",false);else footer("\x1b Back",row.kind==rAdd?"":bypassed(h,connectionOf(row))?"On":"Off",row.kind==rAdd?"Add \x1a":"Depth \x1a");return;}
    default:break;
  }
  // A SkyBow part that is off says what it could add, never its stored settings.
  if(const int part=s->bow?pagePart(l.page):-1;part>=0&&!partOn(h,unsigned(part))){
    for(unsigned i=0;i<3;++i){line(2+i,kPartOffers[part][i]);scene->rowColor[2+i]=kGray;scene->centerMask|=uint16_t(1u<<(2+i));}
    footer("\x1b Back","","Toggle \x1a");return;
  }
  later(picHero,l.page,{0,13,128,48},color);
  if(s->edit){
    const Control& c=controls[row.a];
    footer("\x1b Done","\x18\x19",row.kind==rControl&&c.kind==Ratio?"Next \x1a":row.kind==rControl&&movable(c)?"Motion \x1a":"",false);return;
  }
  if(row.kind==rEffect)return; // The row supplied its rack-specific click hint.
  const char* right="Edit \x1a";
  if(row.kind==rControl){const Control& c=controls[row.a];if(c.kind==Link||c.kind==Pick)right="Open \x1a";else if(c.kind==Switch||c.kind==EffectOn||c.kind==Part)right="Toggle \x1a";}
  footer("\x1b Back",padKind(h)!=pNone?"Pad":"",right);
}
}

bool open(Host& host,uint32_t now){
  s.reset(new(std::nothrow) Session);if(!s)return false;
  if(host.engine()==Engine::SkyBow){
    s->bow=true;s->b.reset(new(std::nothrow) BowSession);if(!s->b){s.reset();return false;}
    for(uint8_t& control:s->b->control)control=cNone;
    for(unsigned i=cCount;i--;)if(controls[i].kind==Cont&&controls[i].space==B)s->b->control[controls[i].id]=uint8_t(i);
    captureBow(host,s->b->opened);
  }
  // Slots past the ones in use are never read from the sound: they start empty.
  for(unsigned i=0;i<W::kRoutes;++i){s->routeSource[i]=W::SourceCount;s->routeDestination[i]=0;s->routeDepth[i]=0;}
  s->now=s->tickAt=now;if(!s->bow)capture(host,s->opened);s->rackOpened=host.rack();
  s->stack[0]={Hex,0,0,0};s->depth=1;s->hexWait=true;s->views=1;
  return true;
}
void close(){s.reset();}
bool isOpen(){return bool(s);}
bool edited(){return s&&(s->dirty||s->changes);}  // dirty takes a pass of the sound to notice.
uint8_t view(){return s?s->views:0;}
int8_t move(){return s?s->moved:0;}
uint8_t where(){return s?uint8_t((s->edit?MenuWhere::kEditing:0)|(s->pad?MenuWhere::kPad:0)|(s->comparing?MenuWhere::kComparing:0)):0;}
// SkyBow's hexagon and the pages that share a title with one of LunaWave's take their own names here.
const char* pageName(){
  if(!s)return "";
  const Level& l=top();
  switch(l.page){
    case Hex:return s->bow?"SkyBow":"Hex";
    case ControlMotion:return "Control motion";
    case Picker:return controls[l.arg].id==3?"Exciter list":pickerTitle(controls[l.arg]);
    case BowPitch:return "SkyBow Pitch";
    case BowDrive:return "SkyBow Drive";
    case BowBody:return "SkyBow Body";
    default:return pages[l.page].title;
  }
}

Result update(Host& h,const Input& in,uint32_t now){
  if(!s)return Result::None;
  const float dt=std::min(.1f,float(now-s->tickAt)*.001f);s->now=now;s->tickAt=now;
  // The player's sources every visit; the routes when the stick or a sync can use them.
  s->in=h.sources();
  if(s->morph||in.click||!s->routesSeen||in.x>200||in.x<-200||in.y>200||in.y<-200){if(s->routesSeen)lookSome(h);else lookRoutes(h);s->routesSeen=true;}
  if(s->b)s->b->rowsValid=false;
  // An FX connection given a depth again (Undo, a key, Sync) is no longer bypassed here.
  for(unsigned i=0;i<s->parkedCount;){
    const unsigned c=s->parked[i].connection;
    if(onRack(c)?h.fxRoute(rackTarget(c),rackColumn(c))!=0:bowDepth(h,c).depth!=0)s->parked[i]=s->parked[--s->parkedCount];else ++i;
  }
  // A connection or modifier that went away (Undo, a key, Sync) closes its page.
  while(s->depth>1&&!s->edit&&(((top().page==Connection||top().page==ModSource)&&!connectionInUse(h,top().arg))||(top().page==Modifier&&!modifierLive(h,modifierAt(h,top().arg)))))pop(h);
  preview(h,dt);serviceMorph(h);
  // A table or attack list previews the row the stick rests on.
  if(top().page==Picker)servicePicker(h,in);
  serviceAssets(h);
  // Edited since it was opened? A slice of the patch per visit, a pass every quarter second or so.
  if(!s->dirtyWord){
    s->differs=false;
    const unsigned routes=s->bow?0u:std::max<unsigned>(std::min<unsigned>(h.routes(),W::kRoutes),W::routeExtent(s->opened));
    s->dirtyEnd=uint16_t(s->bow?BW::kCount:W::kEdits+2*routes);
  }
  const unsigned end=std::min<unsigned>(s->dirtyWord+(s->bow?32u:16u),s->dirtyEnd);
  for(unsigned i=s->dirtyWord;i<end&&!s->differs;++i)s->differs=s->bow?h.bow(i)!=BW::word(s->b->opened.sound,i):h.word(i)!=W::word(s->opened,i);
  s->dirtyWord=uint16_t(end);
  if(end==s->dirtyEnd){
    // A bypassed connection is an edit too: the sound holds none while it waits.
    if(s->bow)s->differs=s->differs||memcmp(&h.bowMatrix(),&s->b->opened.matrix,sizeof(PM::Patch))||(h.bowSample()==2)!=s->b->opened.sample;
    s->dirty=s->differs||s->comparing||rackChanged(h.rack());
    s->dirtyWord=0;
  }
  if(!in.valid){s->armed=false;s->direction=0;s->leaning=false;return Result::None;}
  const uint8_t views=s->views;const int dead=2047*int(in.deadzone)/100;
  const int32_t r2=int32_t(in.x)*in.x+int32_t(in.y)*in.y;const bool centred=r2<int32_t(dead)*dead;
  if(!s->armed){if(centred)s->armed=true;else return Result::None;}
  Result result=Result::None;
  if(in.click&&(top().page!=Hex||centred))result=click(h);
  Level& l=top();
  if(views!=s->views){}
  else if(l.page==Hex){
    // As the quick menu: the choice follows a low-passed direction, the ring and centre the stick.
    if(s->hexWait){s->hexFilter.reset();if(centred)s->hexWait=false;}
    else if(s->hexFilter.update(in.x,in.y,now),r2>=HexChoice::kRadius*HexChoice::kRadius){
      const int8_t sector=s->hexFilter.sector();
      if(sector!=s->sector||!s->hexMoved)result=Result::Changed;
      s->sector=sector;s->hexMoved=true;
    }else if(centred&&s->hexMoved){s->hexMoved=false;push(hexPage(unsigned(s->sector)));}
  }else if(s->pad)padTick(h,in,dead,dt);
  else{
    // Fresh flicks act once; up and down repeat while held, as in every list.
    int8_t dir=0;
    const int ax=in.x<0?-in.x:in.x,ay=in.y<0?-in.y:in.y;
    if(!centred)dir=ax>ay?(in.x>0?2:-2):(in.y>0?1:-1);
    const bool sideways=dir==2||dir==-2;
    bool go=false;
    if(!dir)s->direction=0;
    else if(dir!=s->direction){s->direction=dir;s->directionAt=now;s->repeatAt=now+250;go=true;s->sideDone=false;}
    else if(!sideways&&!s->edit&&int32_t(now-s->repeatAt)>=0){s->repeatAt=now+(now-s->directionAt>=900?45:100);go=true;}
    if(s->edit){
      // A held value answers to up and down; a clear sideways flick leaves or
      // goes deeper. It acts when the stick passes half travel, once per push:
      // a real flick leaves the dead zone some polls before it gets that far.
      if(sideways&&ax>1024&&!s->sideDone){s->sideDone=true;if(dir==-2)stopEditing(h);else deeper(h);result=Result::Changed;}
      else{const bool was=s->leaning;editTick(h,in,dead,dt);if(s->leaning!=was)result=Result::Changed;}
    }else if(go){
      // The push that opens a value must not also be read as its next flick.
      result=Result::Changed;s->sideDone=sideways;
      if(dir==-1){if(l.sel)--l.sel;s->learnManual=now;fit(h);}
      else if(dir==1){if(unsigned(l.sel)+1<rowCount(h))++l.sel;s->learnManual=now;fit(h);}
      else if(dir==-2)pop(h);
      else{const Result r=activate(h);if(r!=Result::Changed)result=r;}
    }
    learn(h);
  }
  if(s&&views!=s->views&&result==Result::None)result=Result::Changed;
  return result;
}
void draw(Host& h,Scene& out,Art& list,uint32_t now){
  if(!s)return;
  scene=&out;art=&list;s->now=now;
  list.traces=list.boxes=list.labels=list.glyphs=list.lines=0;picture={};
  out.art=1;look(h);const unsigned n=fit(h);
  const Level& l=top();
  if(l.page==Hex)drawHex(h);else drawPage(h,n);
  if(l.page!=Hex&&s->dirty){
    // Edited since it was opened: a dot after the title.
    const auto header=MenuDisplay::headerLayout(int(strlen(out.lines[0])),int(strlen(out.crumb)));
    const int x=header.end+4;
    if(x<MenuDisplay::kStatusX-2)disc(x,4,1,MenuDisplay::accent(Section::Presets));
  }
}
unsigned keyLights(Host& h,uint8_t* keys,uint16_t* colors){
  if(!s||!h.keyControls())return 0;
  unsigned n=0;
  // The part in view is the page entered from the hexagon, however deep the player has gone since.
  const unsigned part=s->depth>1?s->stack[1].page:unsigned(Hex);
  for(unsigned i=0;i<6;++i){keys[n]=flowerKey(i,h.boardTurn());colors[n++]=scale(accentOf(hexPage(i)),hexPage(i)==part?256:kKeyDim);}
  keys[n]=kFlowerCentre;colors[n++]=scale(kWhite,top().page==Sound?kCentreOn:kCentreDim);
  const Fader f=fader(h);const bool bar=f.kind==fdValue||f.kind==fdDepth;
  const uint16_t color=accentOf(top().page);
  uint16_t lit=0,dim=0;
  if(bar){
    bool middle=false;const float position=faderPosition(h,f,middle);
    int from=0,to=0;
    if(middle){
      // The centre stays lit and the bar grows from it toward the side the value is on.
      const float side=2*position-1;const int steps=std::min(kFaderSide,nearest(fabsf(side)*float(kFaderSide)));
      from=side<0?kFaderLow-steps:kFaderLow;to=side>0?kFaderHigh+steps:kFaderHigh;
    }else to=std::clamp(nearest(position*float(kFaderKeys-1)),0,int(kFaderKeys)-1);
    for(int i=from;i<=to;++i)lit|=uint16_t(1u<<i);
  }else if(f.kind!=fdNone){
    const int on=faderOption(h,f);
    dim=uint16_t((1u<<f.count)-1);if(on>=0&&on<int(f.count))lit=uint16_t(1u<<on);
  }
  for(unsigned i=0;i<kFaderKeys;++i){
    keys[n]=faderKey(i,h.boardTurn());
    colors[n++]=(lit>>i)&1?color:(dim>>i)&1?scale(color,kKeyDim):bar?scale(color,kKeyTrack):0;
  }
  return n;
}
Result keyPress(Host& h,unsigned key,uint32_t now){
  if(!s||!h.keyControls())return Result::None;
  const bool flowerCentre=key==kFlowerCentre,onFader=key>=kFaderFirst&&key<unsigned(kFaderFirst)+kFaderKeys;
  int part=-1;for(unsigned i=0;i<6;++i)if(key==flowerKey(i,h.boardTurn()))part=int(i);
  if(!flowerCentre&&!onFader&&part<0)return Result::None;
  s->now=now;lookRoutes(h);
  if(flowerCentre)soundMenu(h);else if(part>=0)jump(h,hexPage(unsigned(part)));else faderPress(h,faderStep(key,h.boardTurn()));
  return Result::Changed;
}
bool pictureDue(){return s&&picture.kind!=picNone;}
void drawPicture(Host& h,Art& list){
  if(!s||picture.kind==picNone)return;
  const Picture p=picture;picture={};art=&list;
  const Rect r{p.x,p.y,p.w,p.h};
  if(p.kind==picHero)hero(h,p.page,r,p.color,p.mini,p.big);
  else if(p.kind==picLayers)heroLayers(h,r,p.color,p.arg,p.mini,p.big);
  else if(p.kind==picControl)heroControl(h,r,p.color,p.arg);
  else if(p.kind==picCurve)heroCurve(h,r,p.color,p.arg);
  else if(p.kind==picAsset){if(p.arg==1)heroWave(h,r,false,false);else heroAttack(h,r,p.color);}
}
}

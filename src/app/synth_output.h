#pragma once
namespace Arpeggio { struct Config; }
#include <Arduino.h>
#include <memory>
#include "dynamic_tuning.h"
#include "threshold_strike.h"
#include "../content/preview.h"
#include "../scanner/hall_scanner.h"
#include "../synth/protocol.h"
#include "../update/preset_catalog.h"
namespace SynthOutput {
void tuning(const HexBoardContent::Preview& preview);
const SynthTuning::Grid& tuningState();
uint32_t tuningRevision();
struct SamplerStatus {uint32_t loadedBytes=0,totalBytes=0;uint16_t ready=0,total=0;uint8_t phase=0,voices=0;bool streaming=false;};
SamplerStatus samplerStatus();
uint32_t samplerSession();
void observeKeyDampers(const HallScanFrame& frame);
bool samplerResident();
bool readLiveSamplerCatalog(unsigned first,uint8_t* entries);
bool serviceLiveLibraryCatalog(unsigned first,uint8_t* entries,bool& complete);
void cancelSamplerCatalog();
void resumeSampler(bool available,bool changed=false);
struct Expression { uint16_t key = 16383, pressure = 0; uint8_t velocity = 0, release = 0; bool held = false; int32_t logPitchQ24=0; };
Expression expression();
// Output meter for Sync: the loudest output and the lowest limiter gain the
// audio processor reported since the last call. Each is the top half of a
// non-negative float, which orders the same as the float itself. Silent and
// unlimited (0, and 1.0's 0x3f80) while no sound is running.
struct OutputMeter { uint16_t peak = 0, gain = 0x3f80; };
OutputMeter takeMeter();
MonoSynth::Config monoState();
bool configureMono(MonoSynth::Config config);
// Glide and voices as the player changes them, for whichever engine plays.
enum class GlideChange : uint8_t { Done, Busy, Stopped, PolyOnly, TooHeavy };
MonoSynth::Config glide();
GlideChange setGlide(MonoSynth::Config config);
void glidePedal(bool down);  // While it is held, glide is the other way round.
void motion(int16_t x,int16_t y);
void rock(int16_t value,int16_t shake);  // Mod Spring motion inputs.
unsigned springInput();  // ModSpring::Input of the current sound.
void performanceControls(bool sustain,uint16_t expression,int16_t modulation,uint8_t pedalType=0,uint16_t pedalPosition=0);
bool setControllerRoute(unsigned id,unsigned source,int32_t depth);
void controllerState(int32_t* depths);
bool applyControllerRoutes(const int32_t* depths);
bool setTiltRoute(uint8_t id,uint8_t axis,int32_t depth);
bool applyTiltRoutes(const int32_t* depths);
void tiltState(int32_t* depths);
unsigned modulationRouteCount(unsigned source);
void modulationState(uint16_t* settings,int32_t* depths);
bool setModSetting(unsigned id,uint16_t value);
bool setModRoute(unsigned id,unsigned source,int32_t depth);
const PhysicalMatrix::Patch& matrixState();
bool applyMatrix(const PhysicalMatrix::Patch& patch);
// A changed matrix on top of the one audio has: only the words that differ
// travel, so the on-board editor's curve and modifier edits stay light on the link.
bool editMatrix(const PhysicalMatrix::Patch& patch);
// Physical Strings' sound a word at a time (PhysicalWords): its parameters,
// settings and depth words, each checked and admitted as its own setter does.
uint32_t stringsWord(unsigned id);
bool setStringsWord(unsigned id,uint32_t value);
// Physical Strings' DSP estimate for the sound and its rack, percent of capacity.
unsigned stringsLoad();
// Its Sample exciter: 0 no recording on the board, 1 one that is not playing,
// 2 playing. Switching it keeps the recording's gain and direct level.
unsigned stringsSample();
bool setStringsSample(bool on);
bool applyModulation(const uint16_t* settings,const int32_t* depths);
bool active();
bool advancedBegin(unsigned engine,unsigned words=0);
bool advancedWrite(unsigned offset,const uint32_t* words,unsigned count);
bool advancedCommit();
// Generic Engine* transport: the wavetable layout.
// A nonzero engine must match the addressed patch.
bool advancedEdit(unsigned word,uint32_t value);
bool advancedRoute(unsigned index,uint32_t key,int32_t depth);  // key: WavetableSynth::routeKey
bool advancedBusy();
unsigned engineState();
uint32_t engineWord(unsigned id);
unsigned wavetableWordCount();
int loadProgress(); // Core-0 UI snapshot: -1 idle, otherwise 0..99.
// Explicit patch-load maintenance; never called from the render/scanner path.
using PresetLabel=PresetCatalog::Label;
// error: 0 none, 1 failed, 2 folder full, 3 no free folder, 4 favorites full,
// 5 table unavailable, 6 preview would overwrite unsaved PCM.
// Op 57 job outcomes. Favorite repair is a warning on phase 2.
constexpr uint8_t kTableUnavailable=5,kPreviewNeedsPcm=6,kFavoritePending=7,
                  kAttackUnavailable=8,kRecordingUnavailable=9;
// Preset job actions and phases (Sync op 57/58), and where a sound is stored.
// Wire and storage values: never renumber. kIdeaSound is a medium too.
enum PresetAction : uint8_t {kBrowsePresets=0,kReplacePreset=1,kLoadPreset=2,kDeletePreset=3,kSaveNewPreset=4,kRefreshPresets=5,
                             kRelabelPreset=6,kSaveStagedNew=7,kReplaceStaged=8,kUpdatePreset=9}; // kUpdatePreset: TEMPORARY, legacy_sounds.h.
enum PresetPhase : uint8_t {kPresetIdle=0,kPresetWorking=1,kPresetDone=2,kPresetFailed=3};
enum PresetMedium : uint8_t {kAnyMedium=0,kFlashMedium=1,kCardMedium=2,kSamplerMedium=3};
struct PresetJob {uint8_t phase=kPresetIdle,action=kBrowsePresets,medium=kFlashMedium,progress=0,error=0,awaiting=0;uint16_t slot=0;uint32_t mask=0,elapsedMs=0,maxSliceUs=0,heapMin=0;};
// Favorites are shared by every engine and storage medium, at most 32.
struct PresetFavorite {uint16_t slot=0;uint8_t medium=0,engine=2;char name[76]={};PresetCatalog::Identity id;};
constexpr unsigned kPresetFavorites=32;
unsigned presetFavoriteCount();
PresetFavorite presetFavorite(unsigned index);
PresetCatalog::Folder presetFolder(unsigned row);
PresetJob presetJobState();
PresetLabel presetLabel(unsigned slot);
bool requestPresetJob(unsigned action,unsigned slot,unsigned medium,const PresetLabel* label=nullptr,bool replace=true);
bool requestPresetTiming(unsigned slot,unsigned medium);
struct SoundChoice {
 uint16_t slot=0;uint8_t medium=0; // Main flash, SD native, Sampler source, or kIdeaSound.
 PresetCatalog::Identity id={};
 explicit operator bool()const{return medium!=0;}
 bool sameSlot(const SoundChoice& other)const{return slot==other.slot&&medium==other.medium;}
 bool matches(const SoundChoice& other)const{return medium==other.medium&&(id&&other.id?id==other.id:slot==other.slot);}
 bool operator==(const SoundChoice& other)const{return sameSlot(other)&&id==other.id;}
 bool operator!=(const SoundChoice& other)const{return !(*this==other);}
};
// A Sketchbook idea's own copy of a sound no preset holds: medium kIdeaSound,
// slot the idea's id. Its bytes are a preset file's (an attack recording stays
// on the board, named by its CRC32), so it previews, restores and upgrades like
// a preset. Chosen, it plays as an edited sound: no preset is selected.
constexpr uint8_t kIdeaSound=4;
constexpr unsigned kIdeaSoundBytes=6880; // At most.
struct IdeaSounds {
 unsigned (*size)(uint16_t idea,uint8_t& engine)=nullptr; // 0: the idea has no sound of its own.
 bool (*read)(uint16_t idea,unsigned offset,uint8_t* bytes,unsigned count)=nullptr;
};
void setIdeaSounds(const IdeaSounds& source);
// A profile's own copy is the same thing, with an id from here up (Profiles).
constexpr uint16_t kProfileSounds=0xfff0;
void setProfileSounds(const IdeaSounds& source);
// The held sound as an idea keeps it, playing or not; null for a sampler
// instrument, during a preset job, or when it cannot be stored.
std::unique_ptr<uint8_t[]> captureSound(unsigned& size);
SoundChoice selectedPreset();
// Saved name of selectedPreset(); "" for a sampler instrument or an edited or unsaved sound.
const char* selectedPresetName();
// The preset the playing sound was loaded from, edited since or not; "" if none.
const char* loadedPresetName();
// Changes whenever the whole sound is replaced (a preset recall or a complete
// patch from Sync), as single edits do not.
uint32_t soundSerial();
bool auditionHeld();
// Reads the chosen sampler sound's rack and makes it the rack: its own, or an empty one. False when audio did not answer.
bool readSamplerRack();
bool restoreAudition();
void releaseAudition();
bool requestPresetPreview(SoundChoice choice);
// The stored sound the last preview loaded, with its identity (found again if it
// moved); empty for a sampler instrument, a failed preview or a released audition.
SoundChoice previewedPreset();
bool requestPresetSelection(SoundChoice choice);
bool confirmSamplerPreview(SoundChoice choice);
// Chooses the stored sound the held preview is playing without loading it
// again, as a selection would: false if it was not that preview or was edited.
bool confirmPresetPreview(SoundChoice choice);
const char* previewedPresetName(); // previewedPreset()'s saved name.
bool readFlashPresetCatalog(unsigned id,uint8_t* bytes);
void servicePresetJob();
void cancelPresetJob();
void invalidateAudioEngine();
bool beginPresetEdit();
void endPresetEdit();
bool presetEditing();
uint32_t presetMask();
bool metronomeTick(uint8_t velocity,bool accent);
bool saveStartup(const ThresholdStrike::Config& velocity);
bool loadStartup(ThresholdStrike::Config& velocity);
bool restorePresetReference(); // Asynchronous SD/flash recall; falls back to startup snapshot.
void restoreStartupSound();
void start(Stream& out, MusicalSpi::Instrument sound = MusicalSpi::Instrument::Physical);
void benchmark(Stream& out, MusicalSpi::Instrument sound, bool expression = false, unsigned controlHz = 50, unsigned registerMode = 0, unsigned voices = 8, unsigned velocity=0, bool analogPedal=false, bool keyDamper=false);
bool bend(float semitones);
bool retunePitch(uint16_t key, uint8_t tone, int32_t logHzQ24);
bool retuneHz(uint16_t key, uint8_t tone, double hz);
bool setParameter(uint8_t parameter, uint16_t value);

// Audio-board master fade to held silence over `ms`; zero restores full level.
void fadeOutput(unsigned ms);
bool setSamplerParameter(unsigned id,uint16_t value);
bool liveSamplerSettings(uint8_t* header);
void clearSamplerEdits();
bool setRoute(uint8_t parameter, uint8_t source, int32_t depthQ16);
void modelState(uint16_t* values, int32_t* routes);
struct SampleState {unsigned length=0;uint32_t crc=0;bool enabled=false,uploading=false,ready=false;uint16_t gain=32768,direct=65535;SampleProtocol::Loop loop;};
SampleState sampleState();
bool attackStored(unsigned frames,uint32_t crc);
bool attackBegin(unsigned frames,uint32_t crc,unsigned medium);
bool attackWrite(unsigned offset,const int16_t*,unsigned count);
bool attackCommit();void attackCancel();
bool attackRead(unsigned offset,int16_t*,unsigned count);

// Save a sound that is not playing: hold the live sound, let the Web apply the
// other sound's settings (never its sample), store them with a sample streamed
// into the file, then restore. Sessions expire after 30 s without traffic.
bool beginPresetStaging();
void endPresetStaging();
bool presetStaging();
bool requestStagedPreset(bool replace,unsigned slot,unsigned medium,const PresetLabel& label,const SampleState& sample,const Arpeggio::Config* performance=nullptr,int velocity=-1,const DynamicTuning::SoundSettings* ji=nullptr);
bool writeStagedPcm(unsigned offset,const int16_t* values,unsigned count);
bool sampleBegin(unsigned length,uint32_t crc,unsigned medium=0);
bool sampleWrite(unsigned offset,const int16_t* values,unsigned count);
bool sampleCommit();
void sampleCancel();
bool sampleTransferred(unsigned byteOffset,unsigned bytes);
bool sampleConfigure(bool enabled,uint16_t gain,uint16_t direct=65535);
bool sampleLoopConfigure(const SampleProtocol::Loop& loop);
bool sampleRead(unsigned offset,int16_t* values,unsigned count);
bool samplePreview();
bool applyFx(const MusicalSpi::FxRack& rack);
// One change to the rack, sent as a three-event transaction on top of the
// rack audio already has: the on-board editor's glides stay light on the link.
bool editFxValue(unsigned row,unsigned column,uint16_t value);
bool editFxRoute(unsigned target,unsigned source,int32_t depth);
bool editFxOrder(const uint8_t* order);
// Wavetable DSP estimate for the sound and its rack, percent of capacity.
unsigned wavetableLoad();
void tilt(int16_t& x,int16_t& y); // Last motion sample, +-32767.
// One frame (0..15) of the playing wavetable as 32 signed samples, for the
// editor's picture. False while it is not known; asking fetches it.
bool tableShape(unsigned frame,int8_t* samples);
// The attack audio plays as MusicalSpi::kAttackShapeColumns peaks (0..255 of
// full scale) across the recording or built-in, for the pickers' picture.
// False while it is not known; asking fetches it.
bool attackShape(uint8_t* peaks);
// Installed tables (kind 1) and attack samples (kind 2) for the on-board
// pickers: both media's asset indexes, internal flash first, read a page at a
// time in spare reply slots while the synth runs and cached by row.
struct AssetName {uint32_t crc=0;uint16_t descriptor=0;uint8_t flags=0,medium=0;char name[36]={};};
int assetCount(unsigned kind);                                  // -1 while not yet known.
bool assetName(unsigned kind,unsigned index,AssetName& out);    // False while being read.
// The row of the asset with this CRC32 (and attack descriptor): -1 while it
// is being looked for, -2 when no index lists it.
int assetFind(unsigned kind,uint32_t crc,unsigned descriptor);
void assetsChanged();                                           // An index changed: read again.
void printAssetCache(Stream& out);                              // Bench: the pickers' cache.
// Plays the Wavetable sound with this table (0: Basic Shapes) and attack
// sample (0 words: the built-in attacks), fading through the change as a
// recall does and keeping every other setting. False if it cannot start.
bool requestWavetableAssets(uint32_t table,unsigned attackDescriptor,uint32_t attackCrc);
// A recalled Wavetable sound whose table (bit 0) or attack recording (bit 1)
// is not on the board plays without it; 0 when nothing is missing.
unsigned missingAssets();
// The playing sound's words as it is saved: its own table and attack words
// while it plays without them. engineWord is what audio plays.
uint32_t storedWord(unsigned id);
// The names the held Wavetable sound knows its table and attack by, each with
// the CRC32 it names: from its file, the on-board pickers or Sync. A name
// counts only while its CRC32 is the sound's, so it never names another asset.
struct AssetNames {uint32_t tableCrc=0,attackCrc=0;char table[40]={},attack[40]={};};
AssetNames assetNames();             // Only the names that still match the sound.
void nameAssets(const AssetNames&);  // From Sync, for the held sound.
// A stored Wavetable sound's asset words and names, read without loading it
// (stopped synth only): for Sync to tell which assets no sound uses.
struct StoredAssets {uint32_t tableCrc=0,attackCrc=0;uint16_t attackFrames=0;AssetNames names;};
bool storedAssets(unsigned slot,unsigned medium,StoredAssets& out);
bool assetChanging();
// Live core-0 view. Copy only when a snapshot must survive an edit.
const MusicalSpi::FxRack& fxState();
// True once after a wavetable change was refused for the DSP budget.
bool takeBudgetRejection();
bool applyModel(const uint16_t* values, const int32_t* routes);
bool requestStart(MusicalSpi::Instrument sound);
// The synth stopped without being asked to and has not started again since.
bool faultStopped();
// The stop is wanted after all: no automatic restart.
void cancelRecovery();
// Why no synth plays, for the display (at most 21 characters); "" while one plays or starts.
const char* offText();
// Starts a plain LunaWave or SkyBow sound while the synth is stopped; false otherwise.
bool startPlain(MusicalSpi::Instrument sound);
bool requestSamplerStart(unsigned source,bool preview=false);
bool startingSamplerPreview();
bool restoringSamplerAudition();
void requestStop();
bool pending();
MusicalSpi::Instrument selectedInstrument();
float bendSemitones();
void stop();
void holdLease();  // MainStorage::beforeWrite: keeps the synth through a flash write.
void service();
void servicePending();
uint32_t patchSignature();
// The same with its voices and glide: how it sounds when played.
uint32_t soundSignature();
// The voices and glide are not those the chosen preset brought.
bool glideChanged();
bool benchmarkActive();
bool benchmarkCompleted();
bool playable();
void panic();
void status(Stream& out);
void publishMap(const HexBoardContent::Key* keys);
void handleVelocityEvent(const HallVelocityEvent& event);
void releaseLinked();
// toneLogHzQ24: the source tone's own pitch (logHzQ24 may be octaves away);
// Dynamic JI tunes the note as that tone. Zero: the same as logHzQ24.
bool performanceOnPrepared(unsigned slot,int32_t logHzQ24,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp,int32_t toneLogHzQ24=0);
bool performanceOn(unsigned slot,double pitch,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp);
void performanceOff(unsigned slot);
void performancePressure(unsigned slot,uint16_t pressure);
// Sketchbook playback: eight single-tone voices after the arpeggiator's, so
// playback never takes ownership of held keys or arpeggiator notes.
constexpr unsigned kSketchVoices=8;
bool sketchOn(unsigned slot,double pitch,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp);
void sketchOff(unsigned slot);
void sketchPressure(unsigned slot,uint16_t pressure);
bool syncPerformanceClock(unsigned bpm10,bool volumeSync,bool lfoSync,unsigned division);
// Volume Steps' stored tempo (40-240 BPM over 0-65535) and back, in tenths of a BPM.
constexpr unsigned kStepTempoRow=2,kStepTempoColumn=0;
inline uint16_t stepTempoWord(unsigned bpm10){bpm10=bpm10<400?400:bpm10>2400?2400:bpm10;return uint16_t(((bpm10-400u)*65535u+1000u)/2000u);}
inline unsigned stepTempoBpm10(uint16_t word){return 400u+(unsigned(word)*2000u+32767u)/65535u;}
}

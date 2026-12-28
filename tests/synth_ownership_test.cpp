#define HEXBOARD_PRESET_TEST_SD 1
#include "../src/app/audio_update.h"
#include <cassert>
#include "../src/app/synth_output.cpp"
namespace {
ThresholdStrike::Config recalledPresetVelocity;
unsigned presetVelocityRecalls=0;
}
// The arpeggiator a recall asks for, applied by settleArp as released keys would.
Arpeggio::Config playerArp,deferredArp;bool arpDeferred=false;
void settleArp(){if(arpDeferred)playerArp=deferredArp;arpDeferred=false;}
namespace DeviceMenu {
void deferPresetVelocity(const ThresholdStrike::Config& config){recalledPresetVelocity=config;++presetVelocityRecalls;}
void deferPresetPerformance(const Arpeggio::Config& config){deferredArp=config;arpDeferred=true;}
bool pendingPresetPerformance(Arpeggio::Config& config){if(!arpDeferred)return false;config=deferredArp;return true;}
}
namespace Performance {const Arpeggio::Config& config(){return playerArp;}void clear(){}}
#include "preset_card.h"
// The signature is cached behind a raw-state check: every region it covers must
// still change it, and putting a region back must give the original value.
void testSignatureCache(){
  const uint32_t before=SynthOutput::patchSignature();
  assert(SynthOutput::patchSignature()==before);
  auto flip=[&](auto& region){
    auto* bytes=reinterpret_cast<uint8_t*>(&region);
    // Change a byte that is part of the value: the first one, through the signature's own view.
    const uint8_t saved=bytes[0];bytes[0]=uint8_t(saved^0x5a);
    const uint32_t changed=SynthOutput::patchSignature();
    bytes[0]=saved;
    return changed;
  };
  assert(flip(parameters)!=before&&SynthOutput::patchSignature()==before);
  assert(flip(routes)!=before&&SynthOutput::patchSignature()==before);
  assert(flip(tiltRoutes)!=before&&SynthOutput::patchSignature()==before);
  assert(flip(modSettings)!=before&&SynthOutput::patchSignature()==before);
  assert(flip(modRoutes)!=before&&SynthOutput::patchSignature()==before);
  assert(flip(controllerRoutes)!=before&&SynthOutput::patchSignature()==before);
  {const auto saved=fx.values[0][0];fx.values[0][0]=uint16_t(saved^0x5a);assert(SynthOutput::patchSignature()!=before);fx.values[0][0]=saved;assert(SynthOutput::patchSignature()==before);}
  {const auto saved=sampleInfo.crc;sampleInfo.crc^=0x5a;assert(SynthOutput::patchSignature()!=before);sampleInfo.crc=saved;assert(SynthOutput::patchSignature()==before);}
  {const auto saved=monoConfig;const auto whole=SynthOutput::soundSignature();monoConfig.glideMs^=0x5a;monoConfig.flags=MonoSynth::Legato;assert(SynthOutput::patchSignature()==before&&SynthOutput::soundSignature()!=whole);monoConfig=saved;assert(SynthOutput::soundSignature()==whole);}
  // The Wavetable words count while Wavetable is the engine.
  const auto engine=instrument;instrument=MusicalSpi::Instrument::Wavetable;
  const uint32_t wave=SynthOutput::patchSignature();
  {const auto saved=wavetable;wavetable.parameters[WavetableSynth::Cutoff]^=0x5a;assert(SynthOutput::patchSignature()!=wave);wavetable=saved;assert(SynthOutput::patchSignature()==wave);}
  instrument=engine;assert(SynthOutput::patchSignature()==before);
}
int main() {
  UserSettings::begin();
  testSignatureCache();
  // An output fault destroys the audio sampler independently of main's cache.
  audioEngineResident=true;residentEngine=unsigned(MusicalSpi::Instrument::Sampler);residentVoices=16;
  SynthOutput::resumeSampler(true,false);assert(SynthOutput::samplerResident()&&presetWarm);
  SynthOutput::resumeSampler(false,false);assert(!SynthOutput::samplerResident()&&!presetWarm);
  audioEngineResident=true;residentEngine=unsigned(MusicalSpi::Instrument::Physical);residentVoices=8;
  SynthOutput::resumeSampler(false,false);assert(audioEngineResident&&residentEngine==unsigned(MusicalSpi::Instrument::Physical));
  audioEngineResident=false;residentEngine=~0u;residentVoices=0;
  HexBoardContent::Key map[133]={};
  for(auto& item:map){item.count=1;item.tones[0].pitch=60;}
  SynthOutput::publishMap(map);running=true;
  // The transport can accept a demand note before any sampler asset is ready.
  {
   instrument=MusicalSpi::Instrument::Sampler;audioReady=true;
   monoPending=controllerPending=sampleConfigPending=sampleLoopPending=false;
   sampleSync=~0u;samplerLoading.phase=1;
   HallVelocityEvent press;press.type=HallVelocityEventType::NoteOn;press.velocity=90;
   assert(!SynthOutput::playable());
   SynthOutput::handleVelocityEvent(press);
   assert(keys[0].count==1);
   assert(SynthOutput::performanceOnPrepared(0,MusicalSpi::logHzForMidi(67),90,0,2,0));
   MusicalSpi::Event note;
   assert(queue.pop(note)&&note.kind==MusicalSpi::On&&note.reserved==1);
   assert(queue.pop(note)&&note.kind==MusicalSpi::On&&note.reserved==3);
   samplerLoading.phase=3;
   press.key_id=1;SynthOutput::handleVelocityEvent(press);
   assert(!keys[1].count&&!SynthOutput::performanceOnPrepared(1,MusicalSpi::logHzForMidi(67),90,0,2,0));
   // Ready paged banks use their configured held capacity for real key input.
   queue.clear();clearKeys();samplerLoading.phase=2;samplerLoading.voices=Sampler::kHeld;
   for(unsigned key=0;key<Sampler::kHeld;++key){
    press.key_id=key;SynthOutput::handleVelocityEvent(press);
    assert(queue.pop(note)&&note.kind==MusicalSpi::On&&note.id==key+1&&ownsVoice(note.id,note.generation));
   }
   const uint32_t lastGeneration=note.generation;
   press.type=HallVelocityEventType::NoteOff;SynthOutput::handleVelocityEvent(press);
   assert(queue.pop(note)&&note.kind==MusicalSpi::Off&&note.id==Sampler::kHeld&&note.generation==lastGeneration);
   assert(!ownsVoice(note.id,lastGeneration));
   queue.clear();clearKeys();pianoKeyDamping=true;
   press.key_id=132;press.travel16=55705;press.type=HallVelocityEventType::NoteOn;
   SynthOutput::handleVelocityEvent(press);
   assert(queue.pop(note)&&note.kind==MusicalSpi::On&&note.reserved==(MusicalSpi::kPianoKeyTracking|133)&&note.pressure==65535);
   const auto pianoGeneration=note.generation;
   map[132].tones[0].pitch=60+12.0/31;
   SynthOutput::publishMap(map); // A new scale replaces future pitches while the key stays down.
   press.travel16=3277;press.type=HallVelocityEventType::NoteOff;
   SynthOutput::handleVelocityEvent(press);
   assert(queue.pop(note)&&note.kind==MusicalSpi::Off&&note.generation==pianoGeneration&&!note.pressure);
   assert(!ownsVoice(note.id,pianoGeneration)&&damperLift[132]==kPendingDamperSample);
   press.travel16=55705;press.type=HallVelocityEventType::NoteOn;
   SynthOutput::handleVelocityEvent(press);
   assert(queue.pop(note)&&note.kind==MusicalSpi::On&&note.value==MusicalSpi::logHzForMidi(map[132].tones[0].pitch));
   map[132].tones[0].pitch=60;SynthOutput::publishMap(map);
   pianoKeyDamping=false;
   queue.clear();clearKeys();instrument=MusicalSpi::Instrument::Physical;audioReady=false;
   monoPending=controllerPending=sampleConfigPending=sampleLoopPending=true;samplerLoading={};
  }
  // Accent travels independently of gain, even at the lowest click level.
  for(unsigned level:{1u,60u,70u,75u,100u})for(bool accent:{false,true}){
    assert(SynthOutput::metronomeTick(level,accent));MusicalSpi::Event click;
    assert(queue.pop(click)&&click.kind==MusicalSpi::Metronome&&click.velocity==level&&click.id==unsigned(accent));
    MusicalSpi::Frame frame;frame.count=1;frame.events[0]=click;MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
  }
  { // Dynamic JI hears the sustain pedal: C E G one finger at a time are a pure
    // chord, and the pedal's release takes them out of it again.
    const auto before=instrument;instrument=MusicalSpi::Instrument::Wavetable;
    DynamicTuning::configure(true);SynthOutput::performanceControls(true,65535,0,1);
    const unsigned chord[]={40,44,47};double cents[3];
    for(unsigned i=0;i<3;++i){map[chord[i]].tones[0].pitch=20+chord[i];}
    SynthOutput::publishMap(map);queue.clear();
    // Dynamic JI hears each key before the synth plays it, and its release after (MidiOutput).
    for(unsigned i=0;i<3;++i){
      DynamicTuning::press(chord[i],0,MusicalSpi::logHzForMidi(20+chord[i]),millis());
      HallVelocityEvent key;key.type=HallVelocityEventType::NoteOn;key.key_id=uint16_t(chord[i]);key.velocity=90;SynthOutput::handleVelocityEvent(key);
      MusicalSpi::Event on;while(queue.pop(on)&&on.kind!=MusicalSpi::On){}
      cents[i]=double(on.value)/MusicalSpi::kPitchScale*1200;
      key.type=HallVelocityEventType::NoteOff;SynthOutput::handleVelocityEvent(key);DynamicTuning::release(chord[i],millis());
    }
    assert(std::fabs(cents[1]-cents[0]-386.314)<.05&&std::fabs(cents[2]-cents[0]-701.955)<.05);
    assert(DynamicTuning::engine().count()==3&&DynamicTuning::engine().note(0).held);
    SynthOutput::performanceControls(false,65535,0,1);
    for(unsigned i=0;i<3;++i)assert(!DynamicTuning::engine().note(i).held);
    SynthOutput::performanceControls(false,65535,0,0);DynamicTuning::configure(false);
    for(auto k:chord)map[k].tones[0].pitch=60;
    SynthOutput::publishMap(map);queue.clear();clearKeys();instrument=before;
  }
  HallVelocityEvent e;e.type=HallVelocityEventType::NoteOn;e.key_id=0;e.velocity=90;
  SynthOutput::handleVelocityEvent(e);e.key_id=133;SynthOutput::handleVelocityEvent(e);
  assert(keys[0].count==1 && keys[133].count==1 && keys[0].ids[0]!=keys[133].ids[0]);
  SynthOutput::releaseLinked();assert(keys[0].count==1 && keys[133].count==0);
  MusicalSpi::Event wire;
  while(queue.pop(wire))assert(wire.id>=1 && wire.id<=8);
  for(unsigned i=1;i<8;++i){e.key_id=i;SynthOutput::handleVelocityEvent(e);}
  assert(keys[7].count==1);
  e.key_id=8;const auto pending=queue.count;SynthOutput::handleVelocityEvent(e);
  assert(keys[8].count==0 && queue.count==pending && voiceExhausted==1);
  e.key_id=0;e.type=HallVelocityEventType::NoteOff;SynthOutput::handleVelocityEvent(e);
  assert(keys[0].count==0);
  e.key_id=8;e.type=HallVelocityEventType::NoteOn;SynthOutput::handleVelocityEvent(e);
  assert(keys[8].count==1 && keys[8].ids[0]==1);
  map[9].tones[0].pitch=NAN;SynthOutput::publishMap(map);e.key_id=9;
  SynthOutput::handleVelocityEvent(e);assert(keys[9].count==0 && keys[8].count==1);
  SynthOutput::panic();assert(!keys[8].count && queue.count==1);
  map[9].count=5;for(auto& tone:map[9].tones)tone.pitch=60;
  SynthOutput::publishMap(map);SynthOutput::handleVelocityEvent(e);
  assert(keys[9].count==0 && queue.count==1); // Reject before indexing four-tone arrays.

  // Mono captures all held keys, not merely the first eight, and restores
  // captured pitch/pressure on fallback without changing outgoing MIDI.
  // The device's Glide page: off is sent as no glide, and voices change between notes without a restart.
  {using Change=SynthOutput::GlideChange;const auto saved=monoConfig;running=true;queue.clear();clearKeys();
   assert(SynthOutput::setGlide({16,MonoSynth::PolyNearest,70})==Change::Done&&queue.pop(wire)&&wire.value==70);
   assert(SynthOutput::setGlide(SynthOutput::glide().withGlide(false))==Change::Done&&queue.pop(wire)&&wire.id==16&&wire.value==0&&monoConfig.glideMs==70);
   assert(!SynthOutput::configureMono(monoConfig.withMode(MonoSynth::Legato)));
   assert(SynthOutput::setGlide(SynthOutput::glide().withGlide(true).withMode(MonoSynth::Legato))==Change::Done&&queue.pop(wire)&&wire.kind==MusicalSpi::MonoConfig&&(wire.id&3)==MonoSynth::Legato&&wire.value==70&&running&&monoActive());
   const unsigned price=DspBudget::cost(SynthOutput::strings());const auto rack=fx;auto poly=SynthOutput::strings();poly.mono=false;assert(DspBudget::cost(poly)>price);
   for(unsigned i=0;i<SynthFx::kSlots;++i)fx.order[i]=uint8_t(i+1);const auto bow=parameters[MusicalSpi::ExcitationMode];parameters[MusicalSpi::ExcitationMode]=65535;
   int32_t joined[MusicalSpi::kPhysicalParameters][MusicalSpi::kPhysicalSources];memcpy(joined,routes,sizeof(joined));for(auto& row:routes)for(auto& depth:row)depth=1000;
   const bool heavy=[&]{auto p=SynthOutput::strings();p.mono=false;return DspBudget::cost(p)>DspBudget::kLimitUs;}();
   assert(heavy&&SynthOutput::setGlide(monoConfig.withMode(MonoSynth::Poly))==Change::TooHeavy&&monoActive());
   fx=rack;parameters[MusicalSpi::ExcitationMode]=bow;memcpy(routes,joined,sizeof(joined));
   assert(SynthOutput::setGlide(monoConfig.withMode(MonoSynth::Poly))==Change::Done&&!monoActive()&&monoConfig.glides());
   // A glide pedal turns it the other way while held, ahead of the next note, and leaves the sound's own setting alone.
   queue.clear();monoConfig={};const auto untouched=SynthOutput::soundSignature();SynthOutput::glidePedal(true);
   assert(queue.pop(wire)&&wire.kind==MusicalSpi::MonoConfig&&wire.value==MonoSynth::kDefaultGlideMs&&wire.id==(16|MonoSynth::PolyLast<<8));
   SynthOutput::glidePedal(true);assert(!queue.count&&SynthOutput::soundSignature()==untouched&&!SynthOutput::glide().glides());
   assert(SynthOutput::setGlide(MonoSynth::Config{16,MonoSynth::PolyNearest,40})==Change::Done&&queue.pop(wire)&&!wire.value); // Already on: held, it is off.
   SynthOutput::glidePedal(false);assert(queue.pop(wire)&&wire.value==40&&(wire.id>>8)==MonoSynth::PolyNearest&&!queue.count);
   {const auto engine=instrument;instrument=MusicalSpi::Instrument::Sampler;samplerEdits={};SynthOutput::glidePedal(true);
    assert(queue.pop(wire)&&wire.kind==MusicalSpi::Parameter&&wire.id==Sampler::kGlideParameter&&unsigned(wire.value)==MonoSynth::kDefaultGlideMs&&queue.pop(wire)&&wire.id==Sampler::kGlideOffParameter&&!wire.value&&!samplerEdits.mask);
    SynthOutput::glidePedal(false);assert(queue.pop(wire)&&!wire.value&&queue.pop(wire)&&!queue.count);instrument=engine;}
   monoConfig=saved;queue.clear();}
  running=false;assert(SynthOutput::configureMono({16,MonoSynth::PolyNearest,70}));queue.clear();sendMonoConfiguration();assert(queue.pop(wire)&&wire.id==(16|MonoSynth::PolyNearest<<8)&&wire.value==70);
  assert(SynthOutput::configureMono({MonoSynth::Legato|64,0,500}));running=true;queue.clear();clearKeys();sendMonoConfiguration();assert(queue.pop(wire)&&wire.kind==MusicalSpi::MonoConfig&&wire.id==(MonoSynth::Legato|64)&&!monoPending);
  for(unsigned i=0;i<133;++i){map[i].count=1;map[i].tones[0].pitch=40+i*.25;}SynthOutput::publishMap(map);
  for(unsigned i=0;i<24;++i){e.type=HallVelocityEventType::NoteOn;e.key_id=i;e.velocity=90;e.travel16=i*100;SynthOutput::handleVelocityEvent(e);}
  assert(monoSelected.key==23&&monoKeys.keys[0].count&&monoKeys.keys[23].count);
  // A strike's travel is not pressure: a note starts at none until the key reaches the damper.
  unsigned on=0,legato=0;while(queue.pop(wire)){on+=wire.kind==MusicalSpi::On;legato+=wire.kind==MusicalSpi::Legato;assert(wire.kind!=MusicalSpi::On&&wire.kind!=MusicalSpi::Legato&&wire.kind!=MusicalSpi::Pressure||!wire.pressure);}assert(on==1&&legato==23&&!expressionState.pressure);
  const auto captured=monoKeys.keys[22].pitches[0];map[22].tones[0].pitch=100;SynthOutput::publishMap(map);
  e.type=HallVelocityEventType::NoteOff;e.key_id=23;SynthOutput::handleVelocityEvent(e);assert(monoSelected.key==22&&monoSelected.pitch==captured&&!expressionState.pressure);
  assert(SynthOutput::retunePitch(22,0,captured+1234));assert(monoSelected.pitch==captured+1234);
  // An unselected key's continuous pressure is retained without extra traffic.
  queue.clear();e.type=HallVelocityEventType::Pressure;e.key_id=0;e.travel16=555;SynthOutput::handleVelocityEvent(e);assert(!queue.count&&monoKeys.keys[0].pressure==555);
  assert(SynthOutput::configureMono({uint8_t(MonoSynth::Legato|(MonoSynth::Low<<2)),0,0}));assert(monoSelected.key==0&&expressionState.pressure==555);
  map[24].tones[0].pitch=20;SynthOutput::publishMap(map);e.type=HallVelocityEventType::NoteOn;e.key_id=24;e.velocity=70;SynthOutput::handleVelocityEvent(e);assert(monoSelected.key==24&&expressionState.velocity==90);
  assert(SynthOutput::configureMono({uint8_t(MonoSynth::Legato|(MonoSynth::Low<<2)|64),0,0}));map[25].tones[0].pitch=19;SynthOutput::publishMap(map);e.key_id=25;e.velocity=60;SynthOutput::handleVelocityEvent(e);assert(expressionState.velocity==60);
  SynthOutput::panic();assert(!monoSelected.valid()&&!monoKeys.select(0).valid());assert(queue.pop(wire)&&wire.kind==MusicalSpi::Panic);assert(queue.pop(wire)&&wire.kind==MusicalSpi::MonoConfig);SynthOutput::stop();
  ThresholdStrike::Config velocity;assert(SynthOutput::saveStartup(velocity));monoConfig={};assert(SynthOutput::loadStartup(velocity));assert(monoConfig.priority()==MonoSynth::Low&&monoConfig.mode()==MonoSynth::Legato);
  // Current snapshots retain the complete rack; unsupported snapshots do not
  // mutate live state or rewrite storage, even with padding-compatible sizes.
  auto rack=SynthOutput::fxState();rack.order[0]=5;rack.values[0][0]=12345;rack.values[5][0]=32000;rack.routes[11][4]=-30000;
  assert(SynthOutput::applyFx(rack));assert(SynthOutput::saveStartup(velocity));fx={};assert(SynthOutput::loadStartup(velocity));assert(fx.order[0]==5&&fx.routes[11][4]==-30000);
  const auto currentSnapshot=LittleFS.files[StartupPatch::path];auto obsolete=currentSnapshot;obsolete[4]=1;
  LittleFS.files[StartupPatch::path]=obsolete;assert(!SynthOutput::loadStartup(velocity));
  assert(fx.order[0]==5&&fx.values[0][0]==12345&&LittleFS.files[StartupPatch::path]==obsolete);
  LittleFS.files[StartupPatch::path]=currentSnapshot;
  const auto extendSound=[](std::vector<uint8_t>& file,unsigned start){
   PresetCatalog::SoundHeader h;memcpy(&h,file.data()+start,sizeof(h));
   const auto at=start+sizeof(h);
   file.insert(file.begin()+at+h.metadata,{0xe7,0x03,4,0,1,2,3,4});
   h.metadata+=8;h.crc=~StartupPatch::checksum(file.data()+at,file.size()-at);
   memcpy(file.data()+start,&h,sizeof(h));
  };
  extendSound(LittleFS.files[StartupPatch::path],0);
  // One slot the player replaces on purpose: newer or damaged contents never block it.
  assert(SynthOutput::loadStartup(velocity));
  assert(SynthOutput::saveStartup(velocity)&&SynthOutput::loadStartup(velocity));
  LittleFS.files[StartupPatch::path]={1,2,3};
  assert(!SynthOutput::loadStartup(velocity)&&SynthOutput::saveStartup(velocity)&&SynthOutput::loadStartup(velocity));
  LittleFS.files[StartupPatch::path]=currentSnapshot;
  {
   // A new sound of either synth, with no preset behind it: every word plain, and nothing left of the last one.
   PhysicalWords::Sound plain;PhysicalWords::makePlain(plain);
   parameters[MusicalSpi::Stiffness]=60000;routes[3][1]=20000;tiltRoutes[4]=9000;modRoutes[2]=8000;controllerRoutes[1]=7000;modSettings[0]^=1;physicalMatrix.words[0]=1;
   const auto priorArp=playerArp;playerArp.values[Arpeggio::Enabled]=1;playerArp.values[Arpeggio::Bpm10]=990;
   for(const auto kind:{MusicalSpi::Instrument::Physical,MusicalSpi::Instrument::Wavetable}){
    monoConfig={MonoSynth::Legato,0,300};fx.order[0]=5;fx.routes[11][4]=-30000;const auto serial=SynthOutput::soundSerial();
    running=true;assert(!SynthOutput::startPlain(kind)&&SynthOutput::soundSerial()==serial&&fx.order[0]==5);running=false;  // Not over a sound that plays.
    assert(SynthOutput::startPlain(kind)&&SynthOutput::pending()&&SynthOutput::selectedInstrument()==kind&&instrument==kind);
    assert(SynthOutput::soundSerial()!=serial&&!SynthOutput::selectedPreset()&&!*SynthOutput::selectedPresetName()&&monoConfig==MonoSynth::Config{});
    const MusicalSpi::FxRack bare;assert(!memcmp(fx.values,bare.values,sizeof(fx.values))&&!memcmp(fx.routes,bare.routes,sizeof(fx.routes))&&!MusicalSpi::fxOrder(fx));
    assert(!SynthOutput::startPlain(kind));  // One start at a time.
    // The arpeggio is off and the tempo is still the player's.
    Arpeggio::Config next;assert(DeviceMenu::pendingPresetPerformance(next)&&!next.values[Arpeggio::Enabled]&&next.values[Arpeggio::Bpm10]==990);
    pendingAction=0;
   }
   for(unsigned i=0;i<PhysicalWords::kCount;++i)assert(SynthOutput::stringsWord(i)==PhysicalWords::word(plain,i));
   for(const auto word:physicalMatrix.words)assert(!word);
   const auto first=WavetableSynth::initial();for(unsigned i=0;i<WavetableSynth::kEdits;++i)assert(WavetableSynth::word(wavetable,i)==WavetableSynth::word(first,i));
   assert(!SynthOutput::startPlain(MusicalSpi::Instrument::Sampler)&&!SynthOutput::pending());
   playerArp=priorArp;assert(SynthOutput::loadStartup(velocity)&&fx.order[0]==5);
  }
  const auto startupFile=LittleFS.files[StartupPatch::path];
  auto job=[](unsigned action,unsigned slot,const SynthOutput::PresetLabel* label=nullptr,unsigned medium=1){
   assert(SynthOutput::requestPresetJob(action,slot,medium,label));
   for(unsigned step=0;step<2000&&SynthOutput::presetJobState().phase==1;++step)SynthOutput::servicePresetJob();
   return SynthOutput::presetJobState().phase==2;
  };
  SynthOutput::PresetLabel label;strcpy(label.name,"Glass piano");strcpy(label.folder,"Mallets");
  const auto originalResponse=ThresholdStrike::config();
  // A save keeps the sound's own engine, whatever engine the player chose for every sound.
  ThresholdStrike::useSoundEngine(VelocityEngine::Threshold);ThresholdStrike::choosePlayerEngine(uint8_t(VelocityEngine::Fixed));
  assert(ThresholdStrike::config().engine.kind==VelocityEngine::Fixed);
  assert(!SynthOutput::presetMask());assert(job(1,0,&label));assert(SynthOutput::presetMask()==1);
  ThresholdStrike::choosePlayerEngine(ThresholdStrike::kEachSound);ThresholdStrike::useSoundEngine(VelocityEngine::Fixed);
  fx.values[0][0]=23456;assert(job(1,7,&label));assert(SynthOutput::presetMask()==129);
  ThresholdStrike::useSoundEngine(originalResponse.engine.kind);
  const auto recalls=presetVelocityRecalls;
  assert(job(2,0)&&fx.values[0][0]==12345);
  assert(presetVelocityRecalls==recalls+1&&recalledPresetVelocity.engine.kind==VelocityEngine::Threshold);
  assert(job(2,7)&&fx.values[0][0]==23456);
  assert(presetVelocityRecalls==recalls+2&&recalledPresetVelocity.engine.kind==VelocityEngine::Fixed);
  LittleFS.files["/preset-sounds/0/0/7.hbp"].back()^=1;
  assert(!job(2,7)&&fx.values[0][0]==23456);
  assert(presetVelocityRecalls==recalls+2);
  assert(!SynthOutput::requestPresetJob(1,PresetCatalog::kCapacity,1,&label));
  // Dormant PCM is stripped, while an active sample is embedded and restored.
  instrument=MusicalSpi::Instrument::Physical;sampleInfo={};parameters[21]=0;
  sampleInfo.length=64000;sampleInfo.enabled=false;sampleInfo.crc=123;
  assert(job(1,1,&label));const auto small=LittleFS.files["/preset-sounds/0/0/1.hbp"].size();
  sampleInfo.enabled=true;sampleInfo.crc=0;for(unsigned i=0;i<64000;++i)sampleFrames[i]=int16_t(i*37);
  uint32_t crc=~0u;for(auto v:sampleFrames){crc=SampleProtocol::byte(crc,uint8_t(v));crc=SampleProtocol::byte(crc,uint8_t(uint16_t(v)>>8));}sampleInfo.crc=~crc;
  assert(job(1,2,&label));assert(LittleFS.files["/preset-sounds/0/0/2.hbp"].size()==small+128000);
  sampleFrames[0]=sampleFrames[63999]=0;assert(job(2,2));assert(sampleInfo.enabled&&sampleFrames[63999]==int16_t(63999*37));
  const auto originalPcm=sampleInfo.crc;
  sampleFrames[63999]=42;sampleInfo.crc=SampleProtocol::checksum(sampleFrames,64000);
  ThresholdStrike::useSoundEngine(VelocityEngine::Fixed);
  assert(job(1,6,&label));
  ThresholdStrike::useSoundEngine(originalResponse.engine.kind);
  assert(job(2,2));
  // Restoration gives back the held sound's own engine, even when the original
  // PCM must be loaded again from the preset file.
  ThresholdStrike::useSoundEngine(VelocityEngine::Threshold);
  const auto finishAudition=[](){while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();return SynthOutput::presetJobState();};
  assert(SynthOutput::requestPresetPreview({6,1})&&finishAudition().phase==2&&sampleFrames[63999]==42);
  assert(recalledPresetVelocity.engine.kind==VelocityEngine::Fixed);
  assert(SynthOutput::restoreAudition()&&finishAudition().phase==2);
  assert(recalledPresetVelocity.engine.kind==VelocityEngine::Threshold);
  SynthOutput::releaseAudition();
  ThresholdStrike::configure(originalResponse);
  assert(sampleInfo.crc==originalPcm&&sampleFrames[63999]==int16_t(63999*37));
  ++fx.values[0][0]; // The live PCM now belongs to an unsaved patch.
  assert(SynthOutput::requestPresetPreview({6,1})&&finishAudition().error==6);
  assert(SynthOutput::restoreAudition()&&finishAudition().phase==2);
  SynthOutput::releaseAudition();
  assert(sampleInfo.crc==originalPcm&&sampleFrames[63999]==int16_t(63999*37));
  assert(job(3,6));
  assert(job(2,1)&&!sampleInfo.enabled&&!sampleInfo.length);
  assert(job(3,2)&&!(SynthOutput::presetMask()&4));
  assert(job(0,0)&&SynthOutput::presetLabel(0).name[0]);
  AudioUpdate::available=true;fx.values[0][0]=45678;
  assert(job(1,3,&label,2));assert(AudioUpdate::card.files["/3.hbp"].size()==small);
  fx.values[0][0]=1;assert(job(2,3,nullptr,2)&&fx.values[0][0]==45678);
  assert(job(5,0,nullptr,0)&&SynthOutput::presetJobState().medium==2&&SynthOutput::presetLabel(3).name[0]);
  assert(SynthOutput::restorePresetReference());while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();assert(SynthOutput::presetJobState().phase==2&&fx.values[0][0]==45678);
  assert(job(3,3,nullptr,2)&&!AudioUpdate::card.exists("/3.hbp"));
  // More than 128 presets, bounded 32-name cache, independent engine groups.
  AudioUpdate::available=false;
  for(unsigned folder=1;folder<=5;++folder){snprintf(label.folder,sizeof(label.folder),"Bank %u",folder);for(unsigned row=0;row<32;++row){snprintf(label.name,sizeof(label.name),"Sound %u-%u",folder,row);assert(job(4,0,&label));assert(SynthOutput::presetJobState().slot==folder*32+row);}}
  strcpy(label.folder,"Bank 5");assert(!job(4,0,&label)); // Full folder never overwrites.
  assert(job(0,32*5));assert(SynthOutput::presetMask()==0xffffffffu);assert(!strcmp(SynthOutput::presetLabel(191).name,"Sound 5-31"));assert(!SynthOutput::presetLabel(0).name[0]);
  running=true;assert(SynthOutput::requestPresetJob(0,32*5,1));assert(SynthOutput::presetJobState().phase==2&&running);running=false;
  // The retired Juno and DX7 groups hold no sounds; their slots refuse saves.
  strcpy(label.folder,"Pads");strcpy(label.name,"Warm pad");assert(!SynthOutput::requestPresetJob(4,1024,1,&label)&&!SynthOutput::requestPresetJob(1,2048,1,&label));
  // Interrupted publication is recovered from the intent, without a full scan.
  assert(job(1,30*32,&label));assert(SynthOutput::presetJobState().slot==30*32);assert(job(2,30*32));assert(instrument==MusicalSpi::Instrument::Physical);
  assert(PresetCatalog::begin(SynthOutput::catalogDisk,30*32+1));LittleFS.files["/preset-sounds/0/30/1.hbp"]=LittleFS.files["/preset-sounds/0/30/0.hbp"];
  assert(job(5,30*32));assert(SynthOutput::presetMask()==3);assert(!LittleFS.exists("/preset-catalog.journal"));
  strcpy(label.folder,"Last folder");strcpy(label.name,"Highest ID");assert(job(1,1023,&label));assert(job(2,1023));assert(!strcmp(SynthOutput::presetLabel(1023).name,"Highest ID"));assert(SynthOutput::presetMask()==0x80000000u);
  const std::vector<uint8_t> orphan={1,2,3,4};LittleFS.files["/preset-sounds/0/6/0.hbp"]=orphan;strcpy(label.folder,"Unindexed guard");assert(!job(4,0,&label));assert(LittleFS.files["/preset-sounds/0/6/0.hbp"]==orphan);LittleFS.remove("/preset-sounds/0/6/0.hbp");
  AudioUpdate::available=true;AudioUpdate::card.files["/0.hbp"]=orphan;assert(!job(4,0,&label,2));assert(AudioUpdate::card.files["/0.hbp"]==orphan);AudioUpdate::card.remove("/0.hbp");AudioUpdate::available=false;
  PresetCatalog::Directory full;for(unsigned i=0;i<32;++i){full.folders[i].mask=1;snprintf(full.folders[i].name,40,"Full %u",i);PresetCatalog::seal(full.folders[i]);}assert(PresetCatalog::findFolder(full,"Another folder")==-1);
  assert(sizeof(SynthOutput::catalogLabels)==32*78&&sizeof(SynthOutput::catalogDirectory)==1536);
  // Rename, move and favorite a stored sound without loading it.
  {
   instrument=MusicalSpi::Instrument::Physical;sampleInfo={};const auto live=fx.values[0][0];
   const auto stored=LittleFS.files["/preset-sounds/0/0/1.hbp"];
   SynthOutput::PresetLabel l;strcpy(l.name,"Renamed");strcpy(l.folder,"Mallets");l.favorite=1;
   assert(job(6,1,&l));assert(SynthOutput::presetJobState().slot==1&&fx.values[0][0]==live);
   const auto& renamed=LittleFS.files["/preset-sounds/0/0/1.hbp"];assert(renamed.size()==stored.size()&&std::equal(stored.begin()+128,stored.end(),renamed.begin()+128));
   assert(SynthOutput::presetFavoriteCount()==1&&SynthOutput::presetFavorite(0).slot==1&&SynthOutput::presetFavorite(0).medium==1&&!strcmp(SynthOutput::presetFavorite(0).name,"Renamed"));
   assert(job(0,0)&&!strcmp(SynthOutput::presetLabel(1).name,"Renamed")&&SynthOutput::presetLabel(1).favorite);
   strcpy(l.folder,"Moved");assert(job(6,1,&l));const unsigned moved=SynthOutput::presetJobState().slot;assert(moved==6*32);
   assert(!LittleFS.exists("/preset-sounds/0/0/1.hbp")&&SynthOutput::presetFavorite(0).slot==moved);
   assert(job(0,moved)&&!strcmp(SynthOutput::presetLabel(moved).name,"Renamed")&&!strcmp(SynthOutput::presetFolder(6).name,"Moved"));
   strcpy(l.folder,"Bank 1");assert(!job(6,moved,&l)&&SynthOutput::presetJobState().error==2);
   assert(job(2,moved)); // The moved file still verifies and loads.
   // 32 favorites across all engines; a 33rd is refused with its own error.
   for(unsigned slot=32;slot<63;++slot){SynthOutput::PresetLabel f;snprintf(f.name,76,"Sound 1-%u",slot-32);strcpy(f.folder,"Bank 1");f.favorite=1;assert(job(6,slot,&f));}
   assert(SynthOutput::presetFavoriteCount()==32);
   SynthOutput::PresetLabel extra;strcpy(extra.name,"One too many");strcpy(extra.folder,"Bank 1");extra.favorite=1;assert(!job(6,63,&extra)&&SynthOutput::presetJobState().error==4);
   SynthOutput::favoritesLoaded=false;SynthOutput::clearFavorites();assert(SynthOutput::presetFavoriteCount()==32); // Persisted in flash.
   assert(job(3,moved)&&SynthOutput::presetFavoriteCount()==31);
   // SD sounds relabel on the audio processor; favorites are keyed by medium too.
   AudioUpdate::available=true;strcpy(label.folder,"Card");strcpy(label.name,"On card");assert(job(4,0,&label,2));const unsigned card=SynthOutput::presetJobState().slot;
   strcpy(l.name,"Card favorite");strcpy(l.folder,"Card");assert(job(6,card,&l,2));assert(SynthOutput::presetFavoriteCount()==32&&SynthOutput::presetFavorite(31).medium==2);
   assert(job(0,card,nullptr,2)&&!strcmp(SynthOutput::presetLabel(card).name,"Card favorite"));
   strcpy(l.folder,"Card moved");l.favorite=0;assert(job(6,card,&l,2));assert(SynthOutput::presetFavoriteCount()==31&&!AudioUpdate::card.exists(("/"+std::to_string(card)+".hbp").c_str()));
   const unsigned cardMoved=SynthOutput::presetJobState().slot;assert(job(3,cardMoved,nullptr,2));AudioUpdate::available=false;
  }
  // Play known sections but preserve the complete original on downgrade.
  for(const unsigned medium:{1u,2u}){
   AudioUpdate::available=medium==2;
   instrument=MusicalSpi::Instrument::Physical;sampleInfo={};
   SynthOutput::PresetLabel saved;strcpy(saved.name,"Future");strcpy(saved.folder,"Newer");
   assert(job(4,0,&saved,medium));
   const unsigned id=SynthOutput::presetJobState().slot;
   const auto path=medium==2?"/"+std::to_string(id)+".hbp":"/preset-sounds/0/"+std::to_string(PresetCatalog::folder(id))+"/"+std::to_string(id%32)+".hbp";
   auto& disk=medium==2?AudioUpdate::card:LittleFS;
   auto& file=disk.files.at(path);
   PresetCatalog::Label stored;memcpy(&stored,file.data(),sizeof(stored));
   extendSound(file,PresetCatalog::prefixSize(stored));
   const auto future=file;
   assert(job(2,id,nullptr,medium));
   assert(!job(1,id,&saved,medium)&&disk.files.at(path)==future);
   assert(job(3,id,nullptr,medium));
  }
  AudioUpdate::available=false;
  // A favorite index failure after publication must not invite duplicate saves.
  for(const unsigned medium:{1u,2u}){
   AudioUpdate::available=medium==2;
   instrument=MusicalSpi::Instrument::Physical;sampleInfo={};
   const unsigned count=SynthOutput::presetFavoriteCount();
   SynthOutput::PresetLabel saved;strcpy(saved.name,"First take");strcpy(saved.folder,"Repair");saved.favorite=1;
   LittleFS.failRenameDestination=SynthOutput::favoritesPath;
   assert(job(4,0,&saved,medium));
   const unsigned id=SynthOutput::presetJobState().slot;
   assert(SynthOutput::presetJobState().error==SynthOutput::kFavoritePending);
   assert(LittleFS.exists(SynthOutput::relabelPath(medium)));
   LittleFS.failRenameDestination.clear();SynthOutput::favoritesLoaded=false;SynthOutput::clearFavorites();
   assert(job(0,id,nullptr,medium));
   assert(!LittleFS.exists(SynthOutput::relabelPath(medium)));
   assert(SynthOutput::presetFavoriteCount()==count+1&&SynthOutput::presetFavorite(count).slot==id);
   saved.favorite=0;
   LittleFS.failRenameDestination=SynthOutput::favoritesPath;
   assert(job(1,id,&saved,medium));
   LittleFS.failRenameDestination.clear();
   assert(job(0,id,nullptr,medium)&&SynthOutput::presetFavoriteCount()==count);
   assert(job(3,id,nullptr,medium));
  }
  // Reset after either volume publishes the new slot, before the main
  // references are durable. A boot recall completes the move and follows it.
  for(const unsigned medium:{1u,2u}){
   AudioUpdate::available=medium==2;
   instrument=MusicalSpi::Instrument::Physical;sampleInfo={};
   SynthOutput::PresetLabel moved;strcpy(moved.name,"Journal sound");strcpy(moved.folder,"Journal source");
   assert(job(4,0,&moved,medium));const unsigned from=SynthOutput::presetJobState().slot;
   assert(job(2,from,nullptr,medium));
   strcpy(moved.folder,"Journal destination");moved.favorite=1;
   const auto destination=unsigned(PresetCatalog::findFolder(SynthOutput::catalogDirectory,moved.folder))*PresetCatalog::kRows;
   const auto path=[&](unsigned slot){return medium==2?"/"+std::to_string(slot)+".hbp":
      "/preset-sounds/0/"+std::to_string(PresetCatalog::folder(slot))+"/"+std::to_string(slot%32)+".hbp";};
   auto& disk=medium==2?AudioUpdate::card:LittleFS;
   disk.failRenameDestination=path(destination);
   assert(!job(6,from,&moved,medium));
   assert(disk.exists(path(from).c_str())&&!disk.exists(path(destination).c_str()));
   disk.failRenameDestination.clear();
   assert(job(0,from,nullptr,medium)&&!LittleFS.exists(SynthOutput::relabelPath(medium)));

   const unsigned favorites=SynthOutput::presetFavoriteCount();
   LittleFS.failRenameDestination=SynthOutput::favoritesPath;
   assert(!job(6,from,&moved,medium));
   assert(disk.exists(path(from).c_str())&&disk.exists(path(destination).c_str())&&LittleFS.exists(SynthOutput::relabelPath(medium)));
   LittleFS.failRenameDestination.clear();
   SynthOutput::favoritesLoaded=false;SynthOutput::clearFavorites();
   assert(SynthOutput::restorePresetReference());
   while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();
   assert(SynthOutput::presetJobState().phase==2&&SynthOutput::presetJobState().slot==destination);
   assert(!disk.exists(path(from).c_str())&&disk.exists(path(destination).c_str())&&!LittleFS.exists(SynthOutput::relabelPath(medium)));
   assert(SynthOutput::presetFavoriteCount()==favorites+1);
   assert(SynthOutput::presetFavorite(favorites).slot==destination&&SynthOutput::presetFavorite(favorites).medium==medium);
   assert(job(3,destination,nullptr,medium));
  }
  // Stable references survive stale slot hints, including once the hinted
  // position has been reused. A byte-for-byte duplicate is a distinct save.
  for(const unsigned medium:{1u,2u}){
   AudioUpdate::available=medium==2;
   instrument=MusicalSpi::Instrument::Physical;sampleInfo={};
   SynthOutput::PresetLabel sound;strcpy(sound.name,"Identity");strcpy(sound.folder,"Identity source");sound.favorite=1;
   assert(job(4,0,&sound,medium));const unsigned from=SynthOutput::presetJobState().slot;
   assert(job(2,from,nullptr,medium));const auto original=SynthOutput::selectedPreset();
   assert(UserSettings::save());
   assert(original.id);
   assert(job(1,from,&sound,medium)&&job(2,from,nullptr,medium)&&SynthOutput::selectedPreset().id==original.id);
   strcpy(sound.folder,"Identity destination");
   assert(job(6,from,&sound,medium));const unsigned to=SynthOutput::presetJobState().slot;
   assert(from!=to&&SynthOutput::presetFavorite(SynthOutput::presetFavoriteCount()-1).id==original.id);
   strcpy(sound.folder,"Identity source");sound.favorite=0;
   assert(job(1,from,&sound,medium)&&job(2,from,nullptr,medium));
   assert(SynthOutput::selectedPreset().id!=original.id);
   UserSettings::begin(); // The durable record still carries the original slot hint.
   assert(SynthOutput::restorePresetReference()&&finishAudition().phase==2);
   assert(SynthOutput::selectedPreset().slot==to&&SynthOutput::selectedPreset().id==original.id);
   assert(SynthOutput::requestPresetPreview(original)&&finishAudition().phase==2);
   assert(SynthOutput::requestPresetSelection(original)&&finishAudition().phase==2&&SynthOutput::selectedPreset().slot==to);
   SynthOutput::releaseAudition();
   if(medium==2){
    auto card=std::move(AudioUpdate::card.files);
    assert(job(1,from,&sound,medium)); // Another card has the same slot and sound contents.
    assert(SynthOutput::requestPresetSelection(original)&&finishAudition().phase==3);
    AudioUpdate::card.files=std::move(card);
   }
   assert(job(3,to,nullptr,medium));
   assert(SynthOutput::requestPresetSelection(original)&&finishAudition().phase==3);
   assert(job(3,from,nullptr,medium));
  }
  // Load the previous native file and reference layouts, then embed the same
  // migrated identity on relabel without changing the legacy payload.
  {
   AudioUpdate::available=false;
   SynthOutput::PresetLabel sound;strcpy(sound.name,"Legacy");strcpy(sound.folder,"Legacy");sound.favorite=1;
   assert(job(4,0,&sound));const unsigned slot=SynthOutput::presetJobState().slot;
   const unsigned entry=SynthOutput::presetFavoriteCount()-1;
   char path[40],tmp[40],bak[40];SynthOutput::catalogDisk.sound(slot,path,tmp,bak);
   auto& file=LittleFS.files[path];
   PresetCatalog::Label legacy;memcpy(&legacy,file.data(),sizeof(legacy));legacy.reserved=0;PresetCatalog::seal(legacy);
   memcpy(file.data(),&legacy,sizeof(legacy));
   file.erase(file.begin()+sizeof(legacy),file.begin()+sizeof(legacy)+sizeof(PresetCatalog::IdentityRecord));
   assert(PresetCatalog::begin(SynthOutput::catalogDisk,slot)&&PresetCatalog::recover(SynthOutput::catalogDisk,SynthOutput::catalogDirectory));
   struct LegacySelection {uint32_t magic=SynthOutput::kLegacySelection;uint8_t medium=1,reserved=0;uint16_t slot;uint32_t crc;};
   LegacySelection ref;ref.slot=slot;ref.crc=~StartupPatch::checksum(&ref,offsetof(LegacySelection,crc));
   const auto* refBytes=reinterpret_cast<const uint8_t*>(&ref);
   LittleFS.files[SynthOutput::selectionPath].assign(refBytes,refBytes+sizeof(ref));
   const uint32_t head[]={SynthOutput::kLegacyFavoritesMagic,SynthOutput::presetFavoriteCount()};
   const auto* headBytes=reinterpret_cast<const uint8_t*>(head);
   std::vector<uint8_t> legacyFavorites(headBytes,headBytes+sizeof(head));
   for(unsigned i=0;i<SynthOutput::kPresetFavorites;++i){
    const auto favorite=SynthOutput::presetFavorite(i);const auto* bytes=reinterpret_cast<const uint8_t*>(&favorite);
    legacyFavorites.insert(legacyFavorites.end(),bytes,bytes+offsetof(SynthOutput::PresetFavorite,id));
   }
   const auto crc=StartupPatch::checksum(legacyFavorites.data(),legacyFavorites.size());
   const auto* crcBytes=reinterpret_cast<const uint8_t*>(&crc);
   legacyFavorites.insert(legacyFavorites.end(),crcBytes,crcBytes+sizeof(crc));
   LittleFS.files[SynthOutput::favoritesPath]=legacyFavorites;SynthOutput::favoritesLoaded=false;
   assert(!SynthOutput::presetFavorite(entry).id);
   UserSettings::rememberSound(UserSettings::Sound::Unset,0);
   assert(SynthOutput::restorePresetReference()&&finishAudition().phase==2);
   const auto migrated=SynthOutput::selectedPreset();
   assert(migrated.id&&!SynthOutput::presetFavorite(entry).id);
   strcpy(sound.name,"Migrated");assert(job(6,slot,&sound)&&job(2,slot));
   assert(SynthOutput::presetFavorite(entry).id==migrated.id);
   assert(SynthOutput::selectedPreset().id==migrated.id&&job(3,slot));
  }
  // Staged save: store another sound with a streamed sample; the live sound and
  // its sample stay untouched, and the stored file verifies when loaded.
  for(const unsigned medium:{1u,2u}){
   AudioUpdate::available=medium==2;instrument=MusicalSpi::Instrument::Physical;parameters[21]=0;
   for(unsigned i=0;i<2000;++i)sampleFrames[i]=int16_t(i*11);sampleInfo={};sampleInfo.length=2000;sampleInfo.enabled=true;
   uint32_t live=~0u;for(unsigned i=0;i<2000;++i){live=SampleProtocol::byte(live,uint8_t(sampleFrames[i]));live=SampleProtocol::byte(live,uint8_t(uint16_t(sampleFrames[i])>>8));}sampleInfo.crc=~live;
   const auto liveSample=sampleInfo;fx.values[0][0]=111;
   assert(SynthOutput::beginPresetStaging());fx.values[0][0]=222; // The Web applies the other sound's settings.
   std::vector<int16_t> other(1500);uint32_t crc=~0u;for(unsigned i=0;i<other.size();++i){other[i]=int16_t(30000-i*7);crc=SampleProtocol::byte(crc,uint8_t(other[i]));crc=SampleProtocol::byte(crc,uint8_t(uint16_t(other[i])>>8));}
   SynthOutput::SampleState sample;sample.enabled=true;sample.length=other.size();sample.crc=~crc;
   SynthOutput::PresetLabel staged;strcpy(staged.name,"Staged");strcpy(staged.folder,"Staged");
   auto store=[&](const SynthOutput::SampleState& described){
    assert(SynthOutput::requestStagedPreset(false,0,medium,staged,described));
    for(unsigned step=0;step<2000&&SynthOutput::presetJobState().phase==1&&!SynthOutput::presetJobState().awaiting;++step)SynthOutput::servicePresetJob();
    assert(SynthOutput::presetJobState().awaiting);
    for(unsigned at=0;at<other.size();at+=64)SynthOutput::writeStagedPcm(at,other.data()+at,std::min<unsigned>(64,other.size()-at));
    return SynthOutput::presetJobState().phase==2;
   };
   auto wrong=sample;wrong.crc^=1;assert(!store(wrong)&&SynthOutput::presetStaging()); // Bad PCM never publishes.
   assert(store(sample));const unsigned slot=SynthOutput::presetJobState().slot;
   assert(sampleFrames[1999]==int16_t(1999*11)&&sampleInfo.crc==liveSample.crc);
   SynthOutput::endPresetStaging();assert(!SynthOutput::presetStaging()&&fx.values[0][0]==111&&sampleInfo.crc==liveSample.crc&&sampleFrames[5]==55);
   assert(job(2,slot,nullptr,medium)&&fx.values[0][0]==222&&sampleInfo.enabled&&sampleInfo.length==1500&&sampleInfo.crc==~crc&&sampleFrames[1]==other[1]);
   assert(job(3,slot,nullptr,medium));
  }
  AudioUpdate::available=false;
  {const unsigned waveBase=3*PresetCatalog::kPerEngine;
  const auto oldWave=wavetable;
  assert(SynthOutput::beginPresetStaging());
  instrument=MusicalSpi::Instrument::Wavetable;wavetable=WavetableSynth::initial();fx={};monoConfig={};
  wavetable.parameters[WavetableSynth::TableLow]=0x89ab;wavetable.parameters[WavetableSynth::TableHigh]=0x1234;
  wavetable.parameters[WavetableSynth::Frame]=4321;fx.values[0][0]=2312;
  wavetable.parameters[WavetableSynth::Osc1Level]=23456;
  wavetable.parameters[WavetableSynth::AmpVelocity]=0;
  const uint32_t crc=WavetableSynth::tableCrc(wavetable);
  strcpy(label.name,"Durable wavetable");strcpy(label.folder,"Waves");
  assert(!job(1,waveBase,&label)&&SynthOutput::presetJobState().error==5);
  AudioUpdate::tableOnCard=crc;
  assert(SynthOutput::requestStagedPreset(false,waveBase,1,label,{}));
  while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();
  assert(SynthOutput::presetJobState().phase==2&&AudioUpdate::selectedTable==0);
  SynthOutput::endPresetStaging();assert(WavetableSynth::tableCrc(wavetable)==WavetableSynth::tableCrc(oldWave));
  assert(job(0,waveBase)&&SynthOutput::presetLabel(waveBase).engine==7);
  // A staged save stores the Dynamic JI settings Sync sends with the sound, on
  // either medium, or none for a sound without any. The playing sound keeps its own.
  for(const unsigned medium:{1u,2u}){
   AudioUpdate::available=medium==2;auto sound=label;strcpy(sound.name,"Choir pad");strcpy(sound.folder,"Tuned");
   const auto wave=wavetable;const auto was=instrument;instrument=MusicalSpi::Instrument::Wavetable;wavetable.parameters[WavetableSynth::TableLow]=wavetable.parameters[WavetableSynth::TableHigh]=0;
   DynamicTuning::SoundSettings tuned;tuned.purity=65;tuned.glideMs=450;tuned.routes[5]=-300;DynamicTuning::recall({},tuned);
   assert(DynamicTuning::soundChanges()==3&&job(4,waveBase,&sound,medium)&&!DynamicTuning::soundChanges()); // Saved: nothing left to undo.
   const unsigned slot=SynthOutput::presetJobState().slot;
   DynamicTuning::SoundSettings playing;playing.drift=3;DynamicTuning::recall(playing);
   const auto update=[&](const DynamicTuning::SoundSettings* ji,unsigned frame){
    assert(SynthOutput::beginPresetStaging());wavetable.parameters[WavetableSynth::Frame]=uint16_t(frame);
    assert(SynthOutput::requestStagedPreset(true,slot,medium,sound,{},nullptr,-1,ji));while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();
    assert(SynthOutput::presetJobState().phase==2);SynthOutput::endPresetStaging();assert(DynamicTuning::sound()==playing);
    assert(job(2,slot,nullptr,medium)&&wavetable.parameters[WavetableSynth::Frame]==frame);const auto loaded=DynamicTuning::sound();DynamicTuning::recall(playing);return loaded;
   };
   auto edited=tuned;edited.leader=1;assert(update(&edited,1234)==edited&&update(nullptr,2345)==DynamicTuning::SoundSettings{});
   assert(job(3,slot,nullptr,medium));DynamicTuning::recall({});wavetable=wave;instrument=was;
  }
  AudioUpdate::available=false;
  // A saved sound keeps the names its assets go by; one that no longer names
  // the sound's table is dropped, and a stored sound's words read without loading it.
  assert(job(2,waveBase)&&instrument==MusicalSpi::Instrument::Wavetable);
  {SynthOutput::AssetNames n;n.tableCrc=crc;strcpy(n.table,"Rusty Copy");n.attackCrc=0x1234;strcpy(n.attack,"Not this sound's");SynthOutput::nameAssets(n);}
  assert(job(1,waveBase,&label)&&!strcmp(SynthOutput::assetNames().table,"Rusty Copy")&&!SynthOutput::assetNames().attack[0]);
  {SynthOutput::StoredAssets stored;assert(SynthOutput::storedAssets(waveBase,1,stored)&&stored.tableCrc==crc&&!stored.attackCrc&&!strcmp(stored.names.table,"Rusty Copy")&&!stored.names.attack[0]);
   assert(!SynthOutput::storedAssets(0,1,stored)&&!SynthOutput::storedAssets(waveBase,0,stored));}
  SynthOutput::nameAssets({});
  // A table that is not on the board: the sound plays Basic Shapes, still names
  // its own table, and is saved with it, so installing the table restores it.
  AudioUpdate::tableOnCard=0;assert(job(2,waveBase)&&instrument==MusicalSpi::Instrument::Wavetable);
  assert(!strcmp(SynthOutput::assetNames().table,"Rusty Copy")); // From the file: the notice can name it.
  assert(WavetableSynth::tableCrc(wavetable)==0&&SynthOutput::missingAssets()==1&&wavetable.parameters[WavetableSynth::Frame]==4321);
  assert((SynthOutput::storedWord(WavetableSynth::TableLow)|SynthOutput::storedWord(WavetableSynth::TableHigh)<<16)==crc);
  assert(job(1,waveBase,&label)&&SynthOutput::missingAssets()==1);
  AudioUpdate::tableOnCard=crc;
  assert(job(2,waveBase)&&instrument==MusicalSpi::Instrument::Wavetable&&AudioUpdate::selectedTable==crc);
  assert(wavetable.parameters[WavetableSynth::Frame]==4321&&fx.values[0][0]==2312);
  assert(wavetable.parameters[WavetableSynth::Osc1Level]==23456&&wavetable.parameters[WavetableSynth::AmpVelocity]==0);
  assert(SynthOutput::restorePresetReference());while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();
  assert(SynthOutput::presetJobState().phase==2&&SynthOutput::presetJobState().slot==waveBase);
  // A save keeps the sound as it plays: a bypassed route and its modifier are
  // left out, and so is a modifier on a rack connection with no depth.
  {
   namespace W=WavetableSynth;const auto liveWave=wavetable;const auto liveFx=fx;
   wavetable.routes[5]={W::TiltX,W::Cutoff,9000,true};wavetable.routes[6]={W::TiltY,W::Cutoff,7000};
   wavetable.modifiers[2]={5,W::Pressure,0,9000};wavetable.modifiers[4]={6,W::Pressure,0,9000};
   wavetable.modifiers[3]={W::kRackConnection+3,W::Pedal,0,9000};wavetable.modifiers[5]={W::kRackConnection+4,W::Pedal,0,9000};
   fx.routes[0][3]=0;fx.routes[0][4]=12000;assert(W::valid(wavetable));
   assert(job(1,waveBase+1,&label)&&wavetable.routes[5].bypassed&&wavetable.modifiers[3].source==W::Pedal);
   assert(job(2,waveBase+1));
   assert(wavetable.routes[5].source==W::SourceCount&&wavetable.modifiers[2].source==W::SourceCount&&wavetable.modifiers[3].source==W::SourceCount);
   assert(wavetable.routes[6].source==W::TiltY&&wavetable.modifiers[4].source==W::Pressure&&wavetable.modifiers[5].source==W::Pedal);
   wavetable=liveWave;fx=liveFx;
  }
  AudioUpdate::available=true;
  const unsigned finalWave=PresetCatalog::kCapacity-1;
  assert(job(1,finalWave,&label,2)&&job(2,finalWave,nullptr,2)&&SynthOutput::presetLabel(finalWave).engine==7);
  assert(wavetable.parameters[WavetableSynth::Osc1Level]==23456&&wavetable.parameters[WavetableSynth::AmpVelocity]==0);
  AudioUpdate::available=false;instrument=MusicalSpi::Instrument::Physical;}
  // Audition uses the native loader but preserves the existing boot reference
  // and restores a live, edited patch even if it has no catalog identity.
  {
   auto finish=[](){for(unsigned n=0;n<2000&&SynthOutput::presetJobState().phase==1;++n)SynthOutput::servicePresetJob();return SynthOutput::presetJobState().phase==2;};
   const auto initial=UserSettings::get().sound;
   const auto unchanged=[&]{const auto& sound=UserSettings::get().sound;return sound.medium==initial.medium&&sound.slot==initial.slot&&sound.id==initial.id;};
   const auto writes=fake_fs_writes;
   running=false;instrument=MusicalSpi::Instrument::Physical;sampleInfo={};
   fx.values[0][0]=31415;const auto held=SynthOutput::patchSignature();
   const SynthOutput::SoundChoice visible{3072,1};
   // The player's arpeggiator runs; the sound was saved with it off. A preview
   // plays as the selection would, and the restore brings the player's back.
   settleArp();const auto savedArp=playerArp;playerArp.values[Arpeggio::Enabled]=1;playerArp.values[Arpeggio::Bpm10]=900;const auto mine=playerArp;
   const auto sameArp=[](const Arpeggio::Config& a,const Arpeggio::Config& b){for(unsigned i=0;i<Arpeggio::kWords;++i)if(Arpeggio::word(a,i)!=Arpeggio::word(b,i))return false;return true;};
   assert(SynthOutput::requestPresetPreview(visible)&&finish());
   assert(instrument==MusicalSpi::Instrument::Wavetable&&unchanged());
   assert(arpDeferred&&!deferredArp.values[Arpeggio::Enabled]);settleArp();
   assert(SynthOutput::restoreAudition()&&finish());
   assert(recalledPresetVelocity.engine.kind==ThresholdStrike::config().engine.kind);
   assert(arpDeferred&&sameArp(deferredArp,mine));settleArp();
   SynthOutput::releaseAudition();
   // A preview whose arpeggiator is already playing leaves it alone, and so does its restore.
   playerArp=savedArp;
   assert(SynthOutput::requestPresetPreview(visible)&&finish()&&!arpDeferred);
   assert(SynthOutput::restoreAudition()&&finish()&&!arpDeferred);
   SynthOutput::releaseAudition();
   // A restore still due when a preview starts is what the player's arpeggiator is.
   DeviceMenu::deferPresetPerformance(mine);
   assert(SynthOutput::requestPresetPreview(visible)&&finish()&&arpDeferred&&!deferredArp.values[Arpeggio::Enabled]);
   assert(SynthOutput::restoreAudition()&&finish()&&arpDeferred&&sameArp(deferredArp,mine));
   SynthOutput::releaseAudition();arpDeferred=false;playerArp=savedArp;
   assert(SynthOutput::patchSignature()==held&&unchanged());
   assert(SynthOutput::requestPresetPreview(visible)&&finish());
   running=true;
   assert(!SynthOutput::requestPresetSelection({1024,1}));
   assert(SynthOutput::requestPresetSelection(visible));
   assert(unchanged());
   SynthOutput::stop(); // Service the stop request before the host storage slices.
   assert(finish());
   SynthOutput::releaseAudition();
   assert(SynthOutput::selectedPreset().matches(visible));
   assert(!unchanged());
   assert(fake_fs_writes==writes);
  }
  // A Sketchbook idea keeps its own copy of an unsaved sound. It previews and
  // restores like a preset and, chosen, plays as an edited sound: no preset is
  // selected, remembered or written.
  {
   static std::vector<uint8_t> kept[2];
   SynthOutput::setIdeaSounds({[](uint16_t idea,uint8_t& engine)->unsigned{engine=idea?7:2;return unsigned(kept[idea].size());},
     [](uint16_t idea,unsigned at,uint8_t* out,unsigned n){if(at+n>kept[idea].size())return false;memcpy(out,kept[idea].data()+at,n);return true;}});
   auto finish=[](){for(unsigned n=0;n<2000&&SynthOutput::presetJobState().phase==1;++n)SynthOutput::servicePresetJob();return SynthOutput::presetJobState().phase==2;};
   auto capture=[](unsigned idea){unsigned n=0;const auto bytes=SynthOutput::captureSound(n);assert(bytes&&n&&n<=SynthOutput::kIdeaSoundBytes);kept[idea].assign(bytes.get(),bytes.get()+n);};
   const auto writes=fake_fs_writes;const auto remembered=UserSettings::get().sound;
   SynthOutput::stop();running=false;AudioUpdate::tableOnCard=0xABCD1234;
   // Wavetable, with a table and Dynamic JI settings of its own.
   new(&wavetable) WavetableSynth::Patch(WavetableSynth::initial());instrument=MusicalSpi::Instrument::Wavetable;sampleInfo={};
   wavetable.parameters[WavetableSynth::Cutoff]=23456;wavetable.parameters[WavetableSynth::TableLow]=0x1234;wavetable.parameters[WavetableSynth::TableHigh]=0xABCD;
   fx.values[0][0]=1717;auto ji=DynamicTuning::sound();ji.glideMs=321;DynamicTuning::setSound(ji);
   const auto wave=SynthOutput::patchSignature();const auto state=SynthOutput::presetJobState();
   capture(1);
   assert(SynthOutput::patchSignature()==wave&&SynthOutput::presetJobState().slot==state.slot&&SynthOutput::presetJobState().phase==state.phase);
   // Strings, with an attack recording that stays on the board.
   instrument=MusicalSpi::Instrument::Physical;parameters[21]=0;parameters[3]=4321;sampleInfo.length=64000;sampleInfo.enabled=true;sampleInfo.crc=0x99;
   const auto strings=SynthOutput::patchSignature();capture(0);assert(kept[0].size()<4096);
   const auto isWave=[]{return instrument==MusicalSpi::Instrument::Wavetable&&wavetable.parameters[WavetableSynth::Cutoff]==23456&&wavetable.parameters[WavetableSynth::TableLow]==0x1234&&fx.values[0][0]==1717&&DynamicTuning::sound().glideMs==321;};
   assert(SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound})&&finish());
   assert(isWave()&&AudioUpdate::selectedTable==0xABCD1234);
   assert(SynthOutput::previewedPreset()==(SynthOutput::SoundChoice{1,SynthOutput::kIdeaSound})&&!SynthOutput::selectedPreset());
   assert(SynthOutput::restoreAudition()&&finish());SynthOutput::releaseAudition();assert(SynthOutput::patchSignature()==strings);
   assert(SynthOutput::requestPresetSelection({1,SynthOutput::kIdeaSound})&&finish()&&isWave()&&!SynthOutput::selectedPreset());
   assert(SynthOutput::requestPresetSelection({0,SynthOutput::kIdeaSound})&&finish()&&SynthOutput::patchSignature()==strings&&sampleInfo.crc==0x99&&sampleInfo.length==64000);
   const auto& now=UserSettings::get().sound;assert(now.medium==remembered.medium&&now.slot==remembered.slot&&fake_fs_writes==writes);
   // A profile's own copy is read by the same loader, from its own source, and
   // starts the board while the preferences name it.
   SynthOutput::setProfileSounds({[](uint16_t id,uint8_t& engine)->unsigned{engine=7;return id==SynthOutput::kProfileSounds+2?unsigned(kept[1].size()):0;},
     [](uint16_t,unsigned at,uint8_t* out,unsigned n){if(at+n>kept[1].size())return false;memcpy(out,kept[1].data()+at,n);return true;}});
   UserSettings::set(&UserSettings::Values::profileSound,3);
   assert(SynthOutput::restorePresetReference()&&finish()&&isWave()&&!SynthOutput::selectedPreset()&&UserSettings::get().profileSound==3);
   assert(!SynthOutput::requestPresetSelection({SynthOutput::kProfileSounds,SynthOutput::kIdeaSound}));
   {const auto was=UserSettings::get().sound;UserSettings::rememberSound(UserSettings::Sound::Flash,9);assert(!UserSettings::get().profileSound);UserSettings::rememberSound(was.medium,was.slot,was.id,was.path[0]?was.path:nullptr);}
   SynthOutput::setProfileSounds({});
   assert(SynthOutput::requestPresetSelection({0,SynthOutput::kIdeaSound})&&finish()&&SynthOutput::patchSignature()==strings);
   // Damaged: refused, and the sound that was playing stays.
   kept[1].back()^=1;assert(SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound})&&!finish());
   assert(SynthOutput::restoreAudition()&&finish());SynthOutput::releaseAudition();assert(SynthOutput::patchSignature()==strings);kept[1].back()^=1;
   // Its table is missing: it plays without it, as a preset does.
   AudioUpdate::tableOnCard=0;assert(SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound})&&finish()&&SynthOutput::missingAssets()==1);
   // Kept again like that, it keeps its own table's CRC32.
   capture(0);{const unsigned at=sizeof(PresetCatalog::Label)+sizeof(PresetCatalog::SoundHeader);SoundFile::Wavetable w;assert(SoundFile::read(kept[0].data()+at,unsigned(kept[0].size()-at),w)&&WavetableSynth::tableCrc(w.patch)==0xABCD1234);}
   assert(SynthOutput::restoreAudition()&&finish());SynthOutput::releaseAudition();
   // A sampler instrument is kept by its library number.
   instrument=MusicalSpi::Instrument::Sampler;{unsigned n=1;assert(!SynthOutput::captureSound(n)&&!n);}

   // A Wavetable sound restored while the synth stays off has its own table
   // selected again. Staged for a resume that never comes, it left the preview's
   // table selected and audio refused every later start.
   AudioUpdate::tableOnCard=0xABCD1234;new(&wavetable) WavetableSynth::Patch(WavetableSynth::initial());instrument=MusicalSpi::Instrument::Wavetable;sampleInfo={};
   assert(SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound})&&finish()&&AudioUpdate::selectedTable==0xABCD1234);
   assert(SynthOutput::restoreAudition());
   audioEngineResident=true;residentEngine=WavetableSynth::kEngine;SynthOutput::catalogWarmRecall=true; // As after a handoff on the board.
   assert(finish()&&AudioUpdate::selectedTable==0);SynthOutput::releaseAudition();
   audioEngineResident=false;residentEngine=~0u;
   // A load that fails with the synth off starts it again, if the player had it on.
   recovery={};kept[1].back()^=1;running=true;
   assert(SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound}));SynthOutput::stop();
   assert(!finish()&&!running&&SynthOutput::faultStopped()&&recovery.stage==SynthRecovery::Stage::Ask);
   assert(!strcmp(recovery.reason,"sound_load")&&!strcmp(SynthOutput::offText(),"Synth off: load error"));
   // Leaving brings the player's sound back, and one or two lost replies do not stop that.
   kept[1].back()^=1;AudioUpdate::lostChecks=2;
   assert(SynthOutput::restoreAudition()&&finish()&&!AudioUpdate::lostChecks);
   // Every check lost: the restore fails, and the synth is still not left off.
   recovery={};AudioUpdate::lostChecks=3;
   assert(SynthOutput::restoreAudition()&&!finish()&&!AudioUpdate::lostChecks&&SynthOutput::faultStopped());
   SynthOutput::releaseAudition();
   // The player had it off: a failed load or restore leaves it off.
   recovery={};running=false;kept[1].back()^=1;
   assert(SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound})&&!finish()&&!SynthOutput::faultStopped());
   AudioUpdate::lostChecks=3;assert(SynthOutput::restoreAudition()&&!finish()&&!SynthOutput::faultStopped());
   // Nor does a restart already planned outlive a restore to off.
   recovery.loadFailed(0);assert(SynthOutput::restoreAudition()&&finish()&&!SynthOutput::faultStopped());
   SynthOutput::releaseAudition();kept[1].back()^=1;recovery={};
   SynthOutput::setIdeaSounds({});assert(!SynthOutput::requestPresetPreview({1,SynthOutput::kIdeaSound})&&!SynthOutput::auditionHeld());
   DynamicTuning::setSound({});instrument=MusicalSpi::Instrument::Physical;parameters[21]=65535;AudioUpdate::tableOnCard=0;
  }
  {uint32_t a=~0u,b=~0u,ab=~0u;const char x[]="settings",y[]="pcm frames";for(char c:std::string(x)){a=SampleProtocol::byte(a,c);ab=SampleProtocol::byte(ab,c);}for(char c:std::string(y)){b=SampleProtocol::byte(b,c);ab=SampleProtocol::byte(ab,c);}assert(SynthOutput::crcCombine(~a,~b,10)==~ab);}
  assert(LittleFS.files[StartupPatch::path]==startupFile);
  instrument=MusicalSpi::Instrument::Physical;
  assert(SynthOutput::saveStartup(velocity)&&UserSettings::get().sound.medium==UserSettings::Sound::Snapshot);
  // Bass stealing releases captured synth identities only. Old physical key
  // releases must not free an ID that a newer bass note has already reused.
  {
    running=false;instrument=MusicalSpi::Instrument::Physical;monoConfig={};clearKeys();queue.clear();globalBend=0;running=true;
    for(auto& key:map){key={};key.count=1;key.tones[0].pitch=60;}
    auto midiForHz=[](double hz){return 69+12*std::log2(hz/440);};
    map[0].tones[0].pitch=midiForHz(12.25);map[8].tones[0].pitch=midiForHz(14);
    SynthOutput::publishMap(map);
    auto press=[&](unsigned key){HallVelocityEvent e;e.type=HallVelocityEventType::NoteOn;e.key_id=key;e.velocity=100;SynthOutput::handleVelocityEvent(e);};
    auto release=[&](unsigned key){HallVelocityEvent e;e.type=HallVelocityEventType::NoteOff;e.key_id=key;SynthOutput::handleVelocityEvent(e);};
    press(0);for(unsigned key=1;key<8;++key)press(key);queue.clear();
    const auto old=keys[0];press(8);assert(keys[8].count==1&&keys[8].ids[0]==old.ids[0]&&keys[8].generation!=old.generation);
    const auto replacement=keys[8];queue.clear();
    HallVelocityEvent pressure;pressure.type=HallVelocityEventType::Pressure;pressure.key_id=0;pressure.travel16=65535;SynthOutput::handleVelocityEvent(pressure);assert(queue.count==0);
    release(0);assert(ownsVoice(replacement.ids[0],replacement.generation));
    assert(!SynthOutput::retuneHz(0,0,13));
    clearKeys();queue.clear();
    map[10].count=4;map[10].tones[0].pitch=midiForHz(10);map[10].tones[1].pitch=60;map[10].tones[2].pitch=midiForHz(14);map[10].tones[3].pitch=67;SynthOutput::publishMap(map);
    press(0);press(10);assert(keys[10].count==4&&!keys[10].ids[0]&&keys[10].ids[1]&&keys[10].ids[2]&&keys[10].ids[3]);
    release(0);assert(ownsVoice(keys[10].ids[2],keys[10].generation));release(10);for(auto owner:voiceSlots)assert(!owner);
    clearKeys();queue.clear();
    map[11].tones[0].pitch=midiForHz(30.1);map[12].tones[0].pitch=midiForHz(31);SynthOutput::publishMap(map);press(11);press(12);
    assert(SynthOutput::bend(-2));assert(!ownsVoice(keys[11].ids[0],keys[11].generation)&&ownsVoice(keys[12].ids[0],keys[12].generation));
    release(11);assert(ownsVoice(keys[12].ids[0],keys[12].generation));
    clearKeys();queue.clear();globalBend=0;
    map[10].count=2;map[10].tones[0].pitch=midiForHz(30.1);map[10].tones[1].pitch=midiForHz(31);SynthOutput::publishMap(map);press(10);
    assert(SynthOutput::bend(-2));assert(!ownsVoice(keys[10].ids[0],keys[10].generation)&&ownsVoice(keys[10].ids[1],keys[10].generation));
    clearKeys();queue.clear();globalBend=0;
    map[11].tones[0].pitch=midiForHz(29);map[12].tones[0].pitch=midiForHz(std::exp2(std::ceil(MusicalSpi::kPhysicalBassLogHz*MusicalSpi::kPitchScale)/MusicalSpi::kPitchScale));SynthOutput::publishMap(map);press(11);press(12);queue.clear();
    assert(SynthOutput::bend(-.000001f)&&globalBend==0);assert(ownsVoice(keys[11].ids[0],keys[11].generation)&&ownsVoice(keys[12].ids[0],keys[12].generation));
    clearKeys();queue.clear();running=false;
  }
  // A panic may clear the queued USB restore before it reaches audio.
  running=true;
  SynthOutput::fadeOutput(1500);
  SynthOutput::fadeOutput(0);
  SynthOutput::panic();
  SynthOutput::service();
  MusicalSpi::Event next;bool restored=false;
  while(queue.pop(next)) if(next.kind==MusicalSpi::OutputFade && next.value==0) restored=true;
  assert(restored);

}

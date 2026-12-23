#include "../src/app/dynamic_tuning.h"
#include "../src/app/midi_output.cpp"
#include "../src/app/performance.h"
#include "../src/app/user_settings.h"
#include "../src/update/protocol.h"
#include <cstddef>
#include <cstring>
#include <cassert>
#include <LittleFS.h>
int main(){
 UserSettings::begin();
 using namespace Arpeggio;
 MidiOutput::begin();Config config;config.values[Enabled]=1;config.values[Destination]=1;
 assert(Performance::configure(config));
 HexBoardContent::Key map[133]={};map[0].count=2;map[0].tones[0]={60.125,0};map[0].tones[1]={67.25,0};MidiOutput::publishMap(map);
 HallVelocityEvent e;e.type=HallVelocityEventType::NoteOn;e.key_id=0;e.velocity=85;MidiOutput::handleVelocityEvent(e);
 assert(MidiOutput::anyHeld()&&MidiOutput::status().active_notes==0&&Performance::status().notes==2);
 assert(Performance::save()); // An explicit save may run with keys held and the arpeggiator playing.
 Performance::service();Performance::service();assert(MidiOutput::status().active_notes==1);
 e.type=HallVelocityEventType::Pressure;e.travel16=45000;MidiOutput::handleVelocityEvent(e);
 assert(MidiOutput::status().active_notes==1);
 auto off=config;off.values[Enabled]=0;assert(!Performance::configure(off)); // Never strand held direct notes during rerouting.
 e.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(e);
 assert(!MidiOutput::anyHeld()&&MidiOutput::status().active_notes==0&&Performance::status().notes==0);
 config.values[Latch]=1;assert(Performance::configure(config));e.type=HallVelocityEventType::NoteOn;MidiOutput::handleVelocityEvent(e);Performance::service();Performance::service();e.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(e);
 assert(Performance::status().notes==2&&MidiOutput::status().active_notes==1);
 assert(Performance::save()); // Latched arp notes do not block it either.
 Performance::clear();assert(!Performance::status().notes&&!MidiOutput::status().active_notes);
 // The save keeps the arpeggiator with the player's settings, and no velocity engine:
 // that is the player's own choice, apart from it.
 assert(UserSettings::get().arp[Latch]==1&&UserSettings::get().engine==0xff);
 {UserSettings::set(&UserSettings::Values::engine,4);assert(UserSettings::save());UserSettings::begin();assert(UserSettings::get().engine==4);}
 // Before version 3 the byte was the engine saved with the arpeggiator, which sounds
 // replaced: it loads as each sound's own.
 {auto& bytes=LittleFS.files["/user-settings.bin"];bytes[4]=2;bytes[5]=0;
  const size_t n=bytes.size()-4;const uint32_t crc=AudioUpdateProtocol::crc32(bytes.data(),n);memcpy(bytes.data()+n,&crc,4);
  UserSettings::begin();assert(UserSettings::get().engine==0xff&&UserSettings::get().arp[Latch]==1);}
 // The byte for Split ideas was spare, and zero, in release 1.0.3: it loads as 2.5 s.
 {UserSettings::set(&UserSettings::Values::sketchGap,9);assert(UserSettings::save());UserSettings::begin();assert(UserSettings::get().sketchGap==9);
  auto& bytes=LittleFS.files["/user-settings.bin"];bytes[8+offsetof(UserSettings::Values,sketchGap)]=0;
  const size_t n=bytes.size()-4;const uint32_t crc=AudioUpdateProtocol::crc32(bytes.data(),n);memcpy(bytes.data()+n,&crc,4);
  UserSettings::begin();assert(UserSettings::get().sketchGap==UserSettings::kDefaultSketchGap&&UserSettings::get().arp[Latch]==1);}
 // Chord delivery yields between voices; clear cancels every queued note.
 config.values[Mode]=5;assert(Performance::configure(config));
 e.type=HallVelocityEventType::NoteOn;MidiOutput::handleVelocityEvent(e);
 Performance::service();Performance::service();assert(MidiOutput::status().active_notes==1);
 Performance::clear();Performance::service();Performance::service();assert(!MidiOutput::status().active_notes);
 MidiOutput::panic();assert(!MidiOutput::status().active_notes&&!MidiOutput::anyHeld());
 // A synth snapshot load does not release an independently captured MIDI voice.
 config.values[Enabled]=0;config.values[Latch]=0;assert(Performance::configure(config));
 SynthOutput::PresetLabel label;strcpy(label.name,"Test");assert(SynthOutput::requestPresetJob(1,0,1,&label));while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();assert(SynthOutput::presetJobState().phase==2);
 e.type=HallVelocityEventType::NoteOn;MidiOutput::handleVelocityEvent(e);const auto midiHeld=MidiOutput::status().active_notes;assert(midiHeld>0);
 SynthOutput::panic();assert(SynthOutput::requestPresetJob(2,0,1));while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();assert(SynthOutput::presetJobState().phase==2);assert(MidiOutput::anyHeld()&&MidiOutput::status().active_notes==midiHeld);
 e.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(e);assert(!MidiOutput::anyHeld()&&!MidiOutput::status().active_notes);
 {
  // Dynamic JI settings are saved with the sound and recalled with it. Like the
  // arpeggiator's, changing them does not count as an edit of the sound.
  DynamicTuning::SoundSettings ji;ji.movement=1;ji.drift=3;ji.purity=80;ji.glideMs=600;ji.routes[2]=-250;
  const uint32_t plain=SynthOutput::patchSignature();DynamicTuning::setSound(ji);assert(SynthOutput::patchSignature()==plain&&DynamicTuning::soundChanges()==5);
  strcpy(label.name,"Tuned");assert(SynthOutput::requestPresetJob(1,1,1,&label));while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();assert(SynthOutput::presetJobState().phase==2);
  DynamicTuning::setSound({});assert(SynthOutput::requestPresetJob(2,1,1));while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();
  assert(SynthOutput::presetJobState().phase==2&&DynamicTuning::sound()==ji);
  // The sound saved earlier keeps the defaults it was saved with.
  assert(SynthOutput::requestPresetJob(2,0,1));while(SynthOutput::presetJobState().phase==1)SynthOutput::servicePresetJob();
  assert(SynthOutput::presetJobState().phase==2&&DynamicTuning::sound()==DynamicTuning::SoundSettings());
 }
 assert(Performance::configureMetronome({true,4,60}));Performance::service();assert(Performance::metronomeBeat()==1);assert(Performance::configureMetronome({false,4,60}));assert(!Performance::metronomeBeat());

}

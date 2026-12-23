#include "performance.h"
#include "led_power.h"
#include "synth_output.h"
#include "midi_output.h"
#include "user_settings.h"
#include "dynamic_tuning.h"
#include "note_sources.h"
#if defined(ARDUINO_ARCH_RP2040)
#include "power_control.h"
#endif
#include <hardware/timer.h>
#include <pico.h>
namespace {
Arpeggio::Engine engine;
Performance::Timings measured;
struct Sink {
 struct Pending {Arpeggio::Voice voice;uint32_t timestamp=0;bool active=false,synthDone=false;};
 Pending pending[Arpeggio::kVoices];
 bool on(unsigned slot,const Arpeggio::Voice& v,uint32_t timestamp){
  LedPower::idle.activity(millis());
  pending[slot]={v,timestamp,true,false};return true;
 }
 // One transport admission per turn keeps chord bursts within the 100 us job.
 bool drain(){
  for(unsigned slot=0;slot<Arpeggio::kVoices;++slot)if(pending[slot].active){
   auto& p=pending[slot];const auto& v=p.voice;
   if(!p.synthDone&&Performance::synth()&&NoteSources::plays(v.tone.key,NoteSources::ToSynth)){
    const uint32_t begin=time_us_32();SynthOutput::performanceOnPrepared(slot,v.logHzQ24,v.velocity,v.tone.pressure,v.tone.key,p.timestamp,v.tone.logHzQ24);measured.synthOn=std::max(measured.synthOn,time_us_32()-begin);p.synthDone=true;
    if(!Performance::midi())p.active=false;
   }else{p.active=false;if(Performance::midi()&&NoteSources::plays(v.tone.key,NoteSources::ToMidi)){const uint32_t begin=time_us_32();MidiOutput::performanceOnPrepared(slot,v.pitch.midiQ24,v.velocity,v.tone.pressure,v.tone.channel,v.tone.key,v.tone.logHzQ24);measured.midiOn=std::max(measured.midiOn,time_us_32()-begin);}}
   return true;
  }
  return false;
 }
 void off(unsigned slot,const Arpeggio::Voice&){pending[slot].active=false;SynthOutput::performanceOff(slot);MidiOutput::performanceOff(slot);}
 void pressure(unsigned slot,const Arpeggio::Voice& v){if(pending[slot].active){pending[slot].voice.tone.pressure=v.tone.pressure;if(pending[slot].synthDone)SynthOutput::performancePressure(slot,v.tone.pressure);return;}if(Performance::synth())SynthOutput::performancePressure(slot,v.tone.pressure);if(Performance::midi())MidiOutput::performancePressure(slot,v.tone.pressure);}
} sink;
// Dynamic JI hears every tone the arpeggiator holds, as one chord, whichever
// output it plays: its notes and the keys the other output plays follow it.
void syncChord(){
 uint16_t keys[DynamicJI::kMaxNotes];int32_t pitches[DynamicJI::kMaxNotes];unsigned n=0;
 if(Performance::synth()||Performance::midi())for(unsigned i=0;i<engine.poolCount()&&n<DynamicJI::kMaxNotes;++i){const auto& t=engine.poolTone(i);keys[n]=t.key;pitches[n++]=t.logHzQ24;}
 DynamicTuning::holdChord(keys,pitches,n,millis());
}
uint32_t lastClockSync=0,clickAt=0,clickBeats=0;unsigned clickBeat=0;bool clickAnyway=false;Performance::Metronome click;
}
namespace Performance {
const Arpeggio::Config& config(){return engine.config();}
Arpeggio::Status status(){return engine.status();}
Timings timings(){return measured;}
void resetTimings(){measured={};}
bool synth(){return config().values[Arpeggio::Enabled]&&config().values[Arpeggio::Destination]!=1;}
bool midi(){return config().values[Arpeggio::Enabled]&&config().values[Arpeggio::Destination]!=0;}
bool configure(const Arpeggio::Config& c){
 if(!Arpeggio::valid(c))return false;
 const auto& old=config();
 const bool routing=old.values[Arpeggio::Enabled]!=c.values[Arpeggio::Enabled]||old.values[Arpeggio::Destination]!=c.values[Arpeggio::Destination];
 if(routing&&MidiOutput::anyHeld())return false;
 if(routing)MidiOutput::panic();
 engine.configure(c,time_us_32(),sink);syncChord();return true;
}
void input(const HallVelocityEvent& e,const HexBoardContent::Key* key){
 if(e.type==HallVelocityEventType::Reset){clear();return;}
 if(!config().values[Arpeggio::Enabled])return;
 // An incoming note joins the arpeggio only where it plays.
 if(!(synth()&&NoteSources::plays(e.key_id,NoteSources::ToSynth))&&!(midi()&&NoteSources::plays(e.key_id,NoteSources::ToMidi)))return;
 if(e.type==HallVelocityEventType::NoteOn&&key){double pitches[4];uint8_t channels[4];if(key->count>4)return;for(unsigned i=0;i<key->count;++i){pitches[i]=key->tones[i].pitch;channels[i]=key->tones[i].channel;}engine.on(e.key_id,pitches,channels,key->count,e.velocity,e.high_t_us?e.high_t_us:time_us_32(),sink);syncChord();}
 else if(e.type==HallVelocityEventType::NoteOff){engine.off(e.key_id,sink);syncChord();}
 else if(e.type==HallVelocityEventType::Pressure)engine.pressure(e.key_id,e.travel16,sink);
}
void clear(){engine.clear(sink);syncChord();}
void releaseLinked(){engine.removeLinked(NoteSources::kLinked,NoteSources::kIncoming,sink);syncChord();}
void realtime(uint8_t byte){if(byte==0xfa)clickAnyway=false;engine.realtime(byte,time_us_32(),sink);}
void unfollow(){engine.unfollow(sink);}
void tuningPeriod(double cents){engine.period(cents/100);}
Metronome metronome(){return click;}
bool configureMetronome(Metronome value){if(value.beats<1||value.beats>12||value.level<1||value.level>100)return false;if(value.enabled!=click.enabled){clickBeat=0;clickAt=time_us_32();clickBeats=engine.beats();clickAnyway=value.enabled;}click=value;return true;}
unsigned metronomeBeat(){return click.enabled?(clickBeat?clickBeat:click.beats):0;}
// Urgent job: runs between every scheduler job, so it lives in SRAM.
void __not_in_flash_func(service)(){
 const uint32_t now=time_us_32();
 // With a clock to follow, its beats are the clicks; Start is beat one, and Stop
 // is quiet unless the metronome is switched on after it.
 const bool following=engine.clocked();
 const bool beatDue=following?clickBeats!=engine.beats():int32_t(now-clickAt)>=0;
 if(following&&beatDue){clickBeats=engine.beats();if(engine.downbeat())clickBeat=0;clickAt=now;}
 if(click.enabled&&beatDue&&!(following&&engine.transportStopped()&&!clickAnyway)){
  const unsigned beat=600000000u/std::max(400u,unsigned(engine.status().bpm10));
  if(SynthOutput::metronomeTick(uint8_t(std::max(1u,click.level*(clickBeat?80u:127u)/100)),clickBeat==0))
   LedPower::idle.activity(millis());
  clickBeat=(clickBeat+1)%click.beats;clickAt+=beat;if(int32_t(now-clickAt)>=0)clickAt=now+beat;
 }

 // Keep releases/selection and each destination delivery in separate turns.
 if(sink.drain()){measured.engine=std::max(measured.engine,time_us_32()-now);return;}
 engine.service(now,sink);
 measured.engine=std::max(measured.engine,time_us_32()-now);
 if(time_us_32()-now>20||now-lastClockSync<50000)return;lastClockSync=now;
 const unsigned bpm=engine.status().bpm10;
 const auto clockStarted=time_us_32();
 SynthOutput::syncPerformanceClock(bpm,config().values[Arpeggio::VolumeSync],config().values[Arpeggio::LfoSync],config().values[Arpeggio::LfoDivision]);
 measured.clock=std::max(measured.clock,time_us_32()-clockStarted);
}
// The player asks for this save, so it may run while playing; only a synth load or transfer waits.
bool save(){
 if(SynthOutput::pending())return false;
#if defined(ARDUINO_ARCH_RP2040)
 if(!PowerControl::flashAvailable())return false;
#endif
 UserSettings::rememberArp(config());
#if defined(ARDUINO_ARCH_RP2040)
 return PowerControl::saveSettings();
#else
 return UserSettings::save();
#endif
}
void audition(unsigned sourceKeys){const uint8_t channels[]={0,0,0,0};for(unsigned key=0;key<std::min(sourceKeys,2u);++key){const double pitches[]={48.+key*2,55.+key*2,60.+key*2,64.+key*2};engine.on(key,pitches,channels,4,90,time_us_32(),sink);engine.pressure(key,40000,sink);}}
}

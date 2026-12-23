#include "main_storage.h"
#include "performance_controls.h"
#include "led_power.h"
#include "synth_output.h"
#include "midi_output.h"
#include "note_sources.h"
#include "../update/protocol.h"
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <LittleFS.h>
#include <cstring>
namespace {
PerformanceControls::State current;
uint32_t pedalAt=0,at=0;
bool havePedal=false,wasPlay=false,wasRunning=false;
int16_t bend=0,midiBend=0;
StickJobs::Config stick;StickJobs::Flick flick;
StickJobs::Job stepped=StickJobs::Unset;int stepDirection=0;
// Where a job that follows the stick stands: left and right first, unless up and
// down has it too and is pushed further.
int following(StickJobs::Job job,int across,int upDown){
 const int a=stick.across==job?across:0,b=stick.upDown==job?upDown:0;return std::abs(b)>std::abs(a)?b:a;
}
unsigned activityPedal=0;
bool activityPedalValid=false;
struct ExpressionFilter {
 float first=65535,second=65535;uint16_t history[3]={65535,65535,65535};unsigned cursor=0;bool primed=false;
 void reset(){first=second=65535;primed=false;cursor=0;}
 uint16_t next(uint16_t raw){
  if(!primed){for(auto& v:history)v=raw;primed=true;}history[cursor++%3]=raw;
  const unsigned a=history[0],b=history[1],c=history[2];const unsigned median=std::max(std::min(a,b),std::min(std::max(a,b),c));
  // Two 45 ms poles plus a 3-sample median reject ADC noise and spikes.
  first+=.2f*(median-first);second+=.2f*(first-second);
  return uint16_t(std::clamp(std::lround(second),0l,65535l));
 }
} expressionFilter;
constexpr uint16_t kRingOpen=3900;
constexpr const char* path="/pedal.bin",*temporary="/pedal.tmp";
struct Record {uint32_t magic=0x31445048;uint16_t minimum=0,maximum=4095;uint8_t pedal=0,invert=0;uint16_t reserved=0;uint32_t crc=0;};
static_assert(sizeof(Record)==16,"Pedal storage layout");
uint32_t checksum(const Record& r){uint32_t crc=~0u;const auto* bytes=reinterpret_cast<const uint8_t*>(&r);for(unsigned i=0;i<12;++i){crc^=bytes[i];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320u:0);}return ~crc;}
bool storage(){LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));return LittleFS.begin();}
int axis(int value){const int magnitude=std::abs(value);return magnitude<=100?0:(value<0?-1:1)*std::min(32767,(magnitude-100)*32767/1947);}
}
namespace PerformanceControls {
const State& state(){return current;}
void useForGlide(bool on){current.forGlide=on;}
Pedal wiring(){return current.forGlide&&current.config.pedal==Off?Sustain:current.config.pedal;}
bool configure(const Config& value){if(value.pedal>Expression||value.maximum>4095||value.maximum<value.minimum+128)return false;if(value.pedal!=current.config.pedal||value.invert!=current.config.invert||value.minimum!=current.config.minimum||value.maximum!=current.config.maximum)current.stored=false;current.config=value;current.sustain=false;current.expression=65535;expressionFilter.reset();return true;}
bool load(){
 if(!storage())return false;Record r;const bool ok=MainStorage::read(path,&r,sizeof(r));
 if(!ok||r.magic!=Record{}.magic||r.reserved||r.invert>1||r.crc!=checksum(r)||!configure({static_cast<Pedal>(r.pedal),bool(r.invert),r.minimum,r.maximum}))return false;current.stored=true;return true;
}
bool save(){
 if(!storage())return false;Record r;const auto& c=current.config;r.pedal=c.pedal;r.invert=c.invert;r.minimum=c.minimum;r.maximum=c.maximum;r.crc=checksum(r);
 Record old;if(MainStorage::read(path,&old,sizeof(old))&&!memcmp(&r,&old,sizeof(r))){current.stored=true;return true;}
 if(!MainStorage::publish(path,temporary,&r,sizeof(r)))return false;current.stored=true;return true;
}
void configureStick(const StickJobs::Config& config){
 if(!config.valid())return;
 if(config.across!=stick.across||config.upDown!=stick.upDown){current.armed=false;flick.reset();stepped=StickJobs::Unset;}
 stick=config;
}
StickJobs::Job takeStep(int& direction){const auto job=stepped;direction=stepDirection;stepped=StickJobs::Unset;return job;}
void acceptPedal(uint16_t tip,uint16_t ring){if(tip>4095||ring>4095)return;current.tip=tip;current.ring=ring;havePedal=true;pedalAt=millis();}
void service(Joystick::Sample input,bool play){
 const uint32_t now=millis();if(now-at<AudioUpdateProtocol::kPerformanceInputPeriodMs)return;at=now;
 current.valid=havePedal&&now-pedalAt<250;
 unsigned value=65535;
 const bool forGlide=current.forGlide;
 if(wiring()!=Off&&current.valid){value=std::min(65535,std::max(0,(int(current.tip)-current.config.minimum)*65535/int(current.config.maximum-current.config.minimum)));if(current.config.invert)value=65535-value;}
 // A switch goes down and comes up at different places, so a pedal resting
 // between them never chatters. One that stops answering is up.
 const bool wasDown = current.sustain || current.glide;
 bool down=false;
 if((forGlide||current.config.pedal==Sustain)&&current.valid){
  // Pushed forward, an expression pedal reads high; a switch closes low. A
  // plugged one loads the ring's pull-up: without it the tip floats.
  const bool swept=current.config.pedal==Expression;const unsigned travel=swept?65535-value:value;
  down=(!swept||current.ring<kRingOpen)&&(travel<24000||(wasDown&&travel<=41000));
 }
 current.sustain=down&&!forGlide;current.glide=down&&forGlide;
 // Reserve endpoint dead zones for switches and imperfect analog travel.
 const unsigned pedalStep=current.config.pedal==Sustain&&!forGlide&&current.valid?
     (unsigned(62259-std::clamp(int(value),3276,62259))*127+29491)/58983:0;
 if(current.config.pedal==Expression&&!forGlide&&current.valid){const auto filtered=expressionFilter.next(value);const int delta=int(filtered)-current.expression;
  if(std::abs(delta)>=64)current.expression=filtered; // ~0.1% hysteresis, not raw-noise snapping.
  if(value==0&&filtered<16)current.expression=0;else if(value==65535&&filtered>65519)current.expression=65535;
 }else{current.expression=65535;expressionFilter.reset();}
 const bool activePedal = current.valid && wiring() != Off;
 const unsigned pedalPosition = forGlide ? (down ? 65535 : 0) : current.config.pedal == Sustain ? pedalStep * 65535 / 127 : current.expression;
 if (activePedal && (!activityPedalValid || down != wasDown ||
                     std::abs(int(pedalPosition)-int(activityPedal)) >= 2048)) {
  if (activityPedalValid) LedPower::idle.activity(now);
  activityPedal = pedalPosition;
 }
 activityPedalValid = activePedal;
 if(!play||!input.valid||!wasPlay)current.armed=false;
 const int x=int(input.x)-2048,y=int(input.y)-2048;
 if(play&&input.valid&&std::abs(x)<100&&std::abs(y)<100)current.armed=true;
 // The stick reads down as positive; every job rises when it is pushed up.
 const int across=current.armed?axis(x):0,upDown=current.armed?-axis(y):0;
 int16_t nextBend=int16_t(following(StickJobs::Bend,across,upDown)*int(stick.bend)/StickJobs::kMaxBend);
 current.modulation=int16_t(following(StickJobs::Modulation,across,upDown));wasPlay=play&&input.valid;
 if(!current.armed){flick.reset();stepped=StickJobs::Unset;}
 else if(const int way=flick.next(x,y,input.pressed)){
  const uint8_t job=way==1||way==-1?stick.across:stick.upDown;
  if(StickJobs::steps(job)){stepped=StickJobs::Job(job);stepDirection=way>0?1:-1;}
 }
 // A keyboard at MIDI In adds its own pedal, wheel and bend for the outputs it plays.
 const auto& toSynth=NoteSources::controls[0];const auto& toMidi=NoteSources::controls[1];
 const auto added=[](int own,int in){return int16_t(std::clamp(own+in,-32767,32767));};
 const auto further=[](int16_t own,int16_t in){return std::abs(int(in))>std::abs(int(own))?in:own;}; // The stick goes below zero too.
 midiBend=added(nextBend,toMidi.bend);nextBend=added(nextBend,toSynth.bend);
 const bool running=SynthOutput::active();if(nextBend!=bend||(running&&!wasRunning))SynthOutput::bend(2.f*nextBend/32767);bend=nextBend;wasRunning=running;
 // Before this visit's notes: a note struck with the pedal already down glides.
 SynthOutput::glidePedal(current.glide);
 // The pedal's type sets how audio reads the jack, so it goes even while glide has the pedal.
 SynthOutput::performanceControls(current.sustain||toSynth.sustain,current.expression,further(current.modulation,toSynth.modulation),wiring(),toSynth.sustain?uint16_t(65535):uint16_t(pedalStep*65535/127));
#if defined(ARDUINO_ARCH_RP2040)
 MidiOutput::performanceControls(current.sustain||toMidi.sustain,current.expression,further(current.modulation,toMidi.modulation),midiBend);
#endif
}
}

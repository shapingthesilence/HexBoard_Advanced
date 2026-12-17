#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "pitch.h"

// Core-0 musical scheduler. No storage, transport, heap, or scanner dependencies.
namespace Arpeggio {
constexpr unsigned kPool=64,kVoices=8,kSteps=32,kSettings=24,kWords=kSettings+kSteps;
// FormerFollow held Follow preset velocity, which the player's velocity engine
// choice replaced; sounds still carry it, unused.
enum Setting { Enabled,Mode,Division,Timing,Range,Gate,Swing,Latch,Restart,Quantize,
 VelocityMode,Velocity,PressureMode,Pressure,Destination,Clock,FormerFollow,Bpm10,
 PeriodMode,Length,VolumeSync,LfoSync,LfoDivision,Reserved };
struct Step { bool on=true,tie=false;uint8_t velocity=100,probability=100,ratchets=1; };
struct Config {
 uint32_t values[kSettings]={0,0,2,0,1,65,0,0,0,0,0,90,0,32768,0,0,1,1200,0,16,1,0,2,0};
 Step steps[kSteps];
};
inline uint32_t word(const Config& c,unsigned i){if(i<kSettings)return c.values[i];const auto&s=c.steps[i-kSettings];return unsigned(s.on)|(unsigned(s.tie)<<1)|(unsigned(s.velocity)<<2)|(unsigned(s.probability)<<9)|(unsigned(s.ratchets)<<16);}
inline void setWord(Config& c,unsigned i,uint32_t v){if(i<kSettings)c.values[i]=v;else c.steps[i-kSettings]={bool(v&1),bool(v&2),uint8_t((v>>2)&127),uint8_t((v>>9)&127),uint8_t((v>>16)&7)};}
inline bool valid(const Config& c){
 const uint32_t maxima[kSettings]={1,5,5,2,4,100,75,1,1,1,1,127,1,65535,2,1,1,2400,1,32,1,1,5,0};
 for(unsigned i=0;i<kSettings;++i)if(c.values[i]>maxima[i])return false;
 if(!c.values[Range]||c.values[Gate]<5||!c.values[Velocity]||c.values[Bpm10]<400||!c.values[Length])return false;
 for(const auto&s:c.steps)if(s.velocity>127||s.probability>100||!s.ratchets||s.ratchets>4||(s.tie&&s.ratchets!=1))return false;
 return true;
}
struct Tone { double pitch=60;uint16_t key=0,pressure=0;uint8_t velocity=90,channel=0;bool down=true;int32_t midiQ24=0,logHzQ24=0; };
// Conversion to double is lazy for host inspection; hardware uses prepared integers.
struct Pitch {double base=60;int32_t midiQ24=60*(1<<24),offsetQ24=0;operator double()const{return offsetQ24?base+double(offsetQ24)/(1<<24):base;}};
struct Voice { Tone tone;Pitch pitch;uint8_t velocity=90;int32_t logHzQ24=0; };
struct Status { uint32_t steps=0,skipped=0,full=0;uint16_t bpm10=1200;uint8_t step=0,notes=0;bool running=false,limited=false,external=false; };
class Engine {
 Config config_;
 Tone pool_[kPool];uint8_t count_=0,order_[kPool]={};
 Voice voices_[kVoices];uint8_t sounding_=0;
 uint32_t next_=0,off_=0,subNext_=0,stepEnd_=0,lastClock_=0,clockPeriod_=0,origin_=0,random_=0x48584152;
 unsigned position_=0,stepPosition_=0,pattern_=0,ratchet_=0,ratchets_=1,pulses_=0;
 bool started_=false,offPending_=false,externalPlaying_=false,haveClock_=false,tied_=false;
 double period_=12;int32_t periodMidi_=12*(1<<24),periodLog_=1<<24;
 Status status_;
 static bool due(uint32_t now,uint32_t target){return int32_t(now-target)>=0;}
 uint32_t random(){random_^=random_<<13;random_^=random_>>17;random_^=random_<<5;return random_;}
 unsigned held()const{unsigned n=0;for(unsigned i=0;i<count_;++i)n+=pool_[i].down;return n;}
 void sort(){for(unsigned i=0;i<count_;++i)order_[i]=i;std::sort(order_,order_+count_,[this](unsigned a,unsigned b){return pool_[a].pitch<pool_[b].pitch;});status_.notes=count_;}
 uint32_t beat()const{return config_.values[Clock]&&clockPeriod_?clockPeriod_*24:600000000u/config_.values[Bpm10];}
 uint32_t rawDuration(unsigned index)const{
  uint32_t value=beat()>>config_.values[Division];
  if(config_.values[Timing]==1)value=value*3/2;else if(config_.values[Timing]==2)value=value*2/3;
  value=value*(index&1?100-config_.values[Swing]:100+config_.values[Swing])/100;
  return uint32_t(value);
 }
 uint32_t duration(unsigned index)const{
  // At most 250 generated note-ons/sec, counting all chord voices and ratchets.
  const unsigned chord=config_.values[Mode]==5?std::min(unsigned(count_),kVoices):1;
  return std::max<uint32_t>(rawDuration(index),4000u*std::max(1u,chord));
 }
 template<class Sink>void release(Sink& sink){for(unsigned i=0;i<sounding_;++i)sink.off(i,voices_[i]);sounding_=0;offPending_=false;tied_=false;}
 void arm(uint32_t now){position_=pattern_=0;next_=now;started_=true;
  if(config_.values[Quantize]){const auto d=duration(0);next_=origin_+((uint32_t(now-origin_)/d)+1)*d;}
 }
 template<class Sink>void trigger(uint32_t now,uint32_t until,const Step& step,Sink& sink){
  release(sink);if(!count_||!step.on||!step.velocity||random()%100>=step.probability)return;
  unsigned n=config_.values[Mode]==5?std::min(unsigned(count_),kVoices):1;
  unsigned total=count_*config_.values[Range],index=stepPosition_%total;
  if(config_.values[Mode]==1)index=total-1-index;
  else if(config_.values[Mode]==2){const unsigned cycle=total>1?2*total-2:1;const unsigned p=stepPosition_%cycle;index=p<total?p:cycle-p;}

  for(unsigned i=0;i<n;++i){const unsigned at=n>1?i:index%count_;const auto& tone=pool_[config_.values[Mode]==3?at:order_[at]];
   const unsigned octave=n>1?stepPosition_%config_.values[Range]:index/count_;
   const int64_t offset=int64_t(octave)*(config_.values[PeriodMode]?periodMidi_:12*(1<<24));
   const int64_t pitch=int64_t(tone.midiQ24)+offset;
   if(pitch<0||pitch>127LL*(1<<24))continue;
   Voice voice{tone,{tone.pitch,int32_t(pitch),int32_t(offset)},uint8_t(std::max<uint32_t>(1u,std::min<uint32_t>(127u,(config_.values[VelocityMode]?config_.values[Velocity]:tone.velocity)*step.velocity/100))),tone.logHzQ24+int32_t(octave)*(config_.values[PeriodMode]?periodLog_:1<<24)};
   if(config_.values[PressureMode])voice.tone.pressure=config_.values[Pressure];
   if(sink.on(sounding_,voice,now))voices_[sounding_++]=voice;
  }
  off_=now+uint32_t((until-now)*config_.values[Gate]/100);offPending_=true;
 }
 public:
 const Config& config()const{return config_;}
 // The tones it holds, latched ones included (Dynamic JI tunes them as a chord).
 unsigned poolCount()const{return count_;}const Tone& poolTone(unsigned i)const{return pool_[i];}Status status()const{auto s=status_;s.running=started_&&count_&&(!config_.values[Clock]||(externalPlaying_&&haveClock_));s.external=config_.values[Clock]&&haveClock_;s.bpm10=clockPeriod_&&config_.values[Clock]?std::min<uint32_t>(2400u,600000000u/(clockPeriod_*24)):config_.values[Bpm10];return s;}
 uint32_t phaseUs(uint32_t now)const{return (now-origin_)%beat();}
 uint32_t beatUs()const{return beat();}
 void period(double semitones){if(std::isfinite(semitones)&&semitones>0&&semitones<=120){period_=semitones;periodMidi_=MusicalPitch::midiQ24(semitones);periodLog_=int32_t(std::round(semitones/12*(1<<24)));}}
 template<class Sink>void clear(Sink& sink){release(sink);count_=0;started_=false;status_.notes=0;}
 template<class Sink>void configure(const Config& c,uint32_t now,Sink& sink){
  const bool clockChanged=c.values[Clock]!=config_.values[Clock];
  const bool reset=c.values[Enabled]!=config_.values[Enabled]||c.values[Destination]!=config_.values[Destination]||c.values[Clock]!=config_.values[Clock];
  release(sink);
  if(config_.values[Latch]&&!c.values[Latch]){unsigned kept=0;for(unsigned i=0;i<count_;++i)if(pool_[i].down)pool_[kept++]=pool_[i];count_=kept;sort();if(!count_)started_=false;}
  config_=c;if(reset){count_=0;started_=false;status_.notes=0;if(clockChanged){externalPlaying_=false;haveClock_=false;clockPeriod_=0;}if(clockChanged||!c.values[Clock])origin_=now;}
  else if(started_){next_=now+duration(pattern_);ratchet_=ratchets_=1;}
 }
 template<class Sink>void on(uint16_t key,const double* pitches,const uint8_t* channels,unsigned n,uint8_t velocity,uint32_t now,Sink& sink){
  if(!config_.values[Enabled]||!n||n>4)return;
  if(config_.values[Latch]&&!held())clear(sink);
  unsigned existing=0;for(unsigned i=0;i<count_;++i)existing+=pool_[i].key==key;
  if(count_-existing+n>kPool){++status_.full;return;}
  for(unsigned i=0;i<n;++i)if(!std::isfinite(pitches[i])||pitches[i]<0||pitches[i]>127)return;
  for(unsigned i=0;i<count_;)if(pool_[i].key==key){for(unsigned j=i+1;j<count_;++j)pool_[j-1]=pool_[j];--count_;}else ++i;
  for(unsigned i=0;i<n;++i)pool_[count_++]={pitches[i],key,0,velocity,channels[i],true,MusicalPitch::midiQ24(pitches[i]),MusicalPitch::logHzForMidi(pitches[i])};
  sort();if(!started_){arm(now);if(config_.values[Restart])position_=uint32_t(now-origin_)/duration(0);}
 }
 template<class Sink>void off(uint16_t key,Sink& sink){
  for(unsigned i=0;i<count_;)if(pool_[i].key==key){if(config_.values[Latch]){pool_[i++].down=false;}else{for(unsigned j=i+1;j<count_;++j)pool_[j-1]=pool_[j];--count_;}}else ++i;
  sort();if(!count_){release(sink);started_=false;}
 }
 template<class Sink>void removeLinked(Sink& sink){for(unsigned i=0;i<count_;)if(pool_[i].key>=133){for(unsigned j=i+1;j<count_;++j)pool_[j-1]=pool_[j];--count_;}else ++i;release(sink);sort();if(!count_)started_=false;}
 template<class Sink>void pressure(uint16_t key,uint16_t value,Sink& sink){for(unsigned i=0;i<count_;++i)if(pool_[i].key==key)pool_[i].pressure=value;
  if(!config_.values[PressureMode])for(unsigned i=0;i<sounding_;++i)if(voices_[i].tone.key==key){voices_[i].tone.pressure=value;sink.pressure(i,voices_[i]);}}
 template<class Sink>void realtime(uint8_t byte,uint32_t now,Sink& sink){
  if(!config_.values[Clock])return;
  if(byte==0xfa){release(sink);externalPlaying_=true;pulses_=0;origin_=now;position_=pattern_=0;next_=now;}
  else if(byte==0xfb)externalPlaying_=true;
  else if(byte==0xfc){externalPlaying_=false;release(sink);}
  else if(byte==0xf8){if(haveClock_){const uint32_t elapsed=now-lastClock_;if(elapsed>=10416&&elapsed<=62500)clockPeriod_=clockPeriod_?(clockPeriod_*7+elapsed)/8:elapsed;}lastClock_=now;haveClock_=true;
   if(externalPlaying_&&++pulses_%24==0){const int32_t error=int32_t(now-(origin_+beat()));origin_=now;if(started_)next_+=std::max<int32_t>(-2000,std::min<int32_t>(2000,error));}}
 }
 template<class Sink>void service(uint32_t now,Sink& sink){
  if(!config_.values[Enabled])return;
  if(config_.values[Clock]&&(!externalPlaying_||!haveClock_||uint32_t(now-lastClock_)>500000)){if(sounding_)release(sink);if(haveClock_&&uint32_t(now-lastClock_)>500000){externalPlaying_=false;haveClock_=false;}return;}
  if(!started_||!count_)return;
  if(offPending_&&due(now,off_)&&!tied_)release(sink);
  if(due(now,next_)){
   const auto& step=config_.steps[pattern_%config_.values[Length]];
   const uint32_t d=duration(pattern_);if(uint32_t(now-next_)>d){++status_.skipped;next_=now;}
   status_.step=pattern_%config_.values[Length];++status_.steps;
   status_.limited=d!=rawDuration(pattern_);
   stepEnd_=next_+d;ratchets_=std::min<uint32_t>(unsigned(step.ratchets),std::max<uint32_t>(1u,d/(4000u*(config_.values[Mode]==5?std::min(unsigned(count_),kVoices):1u))));ratchet_=1;status_.limited=status_.limited||ratchets_<step.ratchets;
   if(!tied_||!step.on){stepPosition_=config_.values[Mode]==4?random():position_;trigger(now,now+d/ratchets_,step,sink);++position_;}
   tied_=step.tie&&step.on&&sounding_;if(tied_){offPending_=false;}else if(sounding_&&ratchets_==1){off_=now+uint32_t(d*config_.values[Gate]/100);offPending_=true;}
   subNext_=next_+d/ratchets_;next_=stepEnd_;++pattern_;
  }else if(ratchet_<ratchets_&&due(now,subNext_)){
   const auto& step=config_.steps[(pattern_-1)%config_.values[Length]];const auto slice=(stepEnd_-subNext_)/(ratchets_-ratchet_);trigger(now,now+slice,step,sink);++ratchet_;subNext_+=slice;
  }
 }
};
static_assert(sizeof(Engine)<4096,"Keep the complete arp runtime below 4 KiB");
}

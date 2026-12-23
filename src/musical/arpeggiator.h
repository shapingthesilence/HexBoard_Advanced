#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "pitch.h"

// Core-0 musical scheduler. No storage, transport, heap, or scanner dependencies.
namespace Arpeggio {
constexpr unsigned kPool=64,kVoices=8,kSteps=32,kSettings=24,kWords=kSettings+kSteps;
// FormerFollow held Follow preset velocity, which the player's velocity engine
// choice replaced, and FormerClock whether to follow USB clock, now the player's
// Clock setting (MIDI In). Sounds still carry both, unused.
enum Setting { Enabled,Mode,Division,Timing,Range,Gate,Swing,Latch,Restart,Quantize,
 VelocityMode,Velocity,PressureMode,Pressure,Destination,FormerClock,FormerFollow,Bpm10,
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
 bool started_=false,offPending_=false,tied_=false;
 // MIDI clock, while one arrives: its tempo replaces Bpm10. Start waits for the
 // next clock, which is beat one. After Stop, or a clock that ends, what was
 // playing stays silent until Start, Continue or newly pressed keys.
 bool haveClock_=false,starting_=false,stopped_=false,transportStopped_=false,downbeat_=false;uint32_t startAt_=0,beats_=0;
 static constexpr uint32_t kClockLostUs=500000,kFastTickUs=10416,kSlowTickUs=62500; // 240 and 40 BPM.
 // Following, steps keep their place in the beat rather than add up durations,
 // which a jittery clock would walk away from it. Positions count beats in units
 // that every division, dot, triplet and swing divides evenly.
 static constexpr uint32_t kBeat=614400;uint32_t place_=0,beatUs_=0;
 double period_=12;int32_t periodMidi_=12*(1<<24),periodLog_=1<<24;
 Status status_;
 static bool due(uint32_t now,uint32_t target){return int32_t(now-target)>=0;}
 uint32_t random(){random_^=random_<<13;random_^=random_>>17;random_^=random_<<5;return random_;}
 unsigned held()const{unsigned n=0;for(unsigned i=0;i<count_;++i)n+=pool_[i].down;return n;}
 void sort(){for(unsigned i=0;i<count_;++i)order_[i]=i;std::sort(order_,order_+count_,[this](unsigned a,unsigned b){return pool_[a].pitch<pool_[b].pitch;});status_.notes=count_;}
 uint32_t beat()const{return following()?clockBeat():600000000u/config_.values[Bpm10];}
 // The last whole beat's length, which jitter hardly touches, unless the tempo has moved since.
 uint32_t clockBeat()const{const uint32_t now=std::max(kFastTickUs,std::min(kSlowTickUs,clockPeriod_))*24;return beatUs_&&uint32_t(std::abs(int32_t(now-beatUs_)))<beatUs_/50?beatUs_:now;}
 uint32_t placeAt(uint32_t time)const{return beats_*kBeat+uint32_t(int64_t(int32_t(time-origin_))*kBeat/int32_t(beat()));}
 uint32_t rawDuration(unsigned index)const{return stepOf(beat(),index);}
 uint32_t stepOf(uint32_t beat,unsigned index)const{
  uint32_t value=beat>>config_.values[Division];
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
  place_=placeAt(next_);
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
   Voice voice{tone,{tone.pitch,int32_t(pitch),int32_t(offset)},uint8_t(std::max<uint32_t>(1u,std::min<uint32_t>(127u,((config_.values[VelocityMode]?config_.values[Velocity]:tone.velocity)*step.velocity+50)/100))),tone.logHzQ24+int32_t(octave)*(config_.values[PeriodMode]?periodLog_:1<<24)};
   if(config_.values[PressureMode])voice.tone.pressure=config_.values[Pressure];
   if(sink.on(sounding_,voice,now))voices_[sounding_++]=voice;
  }
  off_=now+uint32_t((until-now)*config_.values[Gate]/100);offPending_=true;
 }
 public:
 const Config& config()const{return config_;}
 // The tones it holds, latched ones included (Dynamic JI tunes them as a chord).
 unsigned poolCount()const{return count_;}const Tone& poolTone(unsigned i)const{return pool_[i];}Status status()const{auto s=status_;s.running=started_&&count_&&!stopped_&&!starting_;s.external=following();s.bpm10=following()?std::min<uint32_t>(2400u,(600000000u+clockBeat()/2)/clockBeat()):config_.values[Bpm10];return s;}
 uint32_t phaseUs(uint32_t now)const{return (now-origin_)%beat();}
 uint32_t beatUs()const{return beat();}
 void period(double semitones){if(std::isfinite(semitones)&&semitones>0&&semitones<=120){period_=semitones;periodMidi_=MusicalPitch::midiQ24(semitones);periodLog_=int32_t(std::round(semitones/12*(1<<24)));}}
 template<class Sink>void clear(Sink& sink){release(sink);count_=0;started_=false;status_.notes=0;}
 template<class Sink>void configure(const Config& c,uint32_t now,Sink& sink){
  const bool reset=c.values[Enabled]!=config_.values[Enabled]||c.values[Destination]!=config_.values[Destination];
  release(sink);
  if(config_.values[Latch]&&!c.values[Latch]){unsigned kept=0;for(unsigned i=0;i<count_;++i)if(pool_[i].down)pool_[kept++]=pool_[i];count_=kept;sort();if(!count_)started_=false;}
  config_=c;if(reset){count_=0;started_=false;status_.notes=0;if(!haveClock_)origin_=now;}
  else if(started_){next_=now+duration(pattern_);place_=placeAt(next_);ratchet_=ratchets_=1;}
 }
 template<class Sink>void on(uint16_t key,const double* pitches,const uint8_t* channels,unsigned n,uint8_t velocity,uint32_t now,Sink& sink){
  if(!config_.values[Enabled]||!n||n>4)return;
  if(!held()){stopped_=false;if(config_.values[Latch])clear(sink);}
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
 template<class Sink>void removeLinked(unsigned first,unsigned end,Sink& sink){for(unsigned i=0;i<count_;)if(pool_[i].key>=first&&pool_[i].key<end){for(unsigned j=i+1;j<count_;++j)pool_[j-1]=pool_[j];--count_;}else ++i;release(sink);sort();if(!count_)started_=false;}
 template<class Sink>void pressure(uint16_t key,uint16_t value,Sink& sink){for(unsigned i=0;i<count_;++i)if(pool_[i].key==key)pool_[i].pressure=value;
  if(!config_.values[PressureMode])for(unsigned i=0;i<sounding_;++i)if(voices_[i].tone.key==key){voices_[i].tone.pressure=value;sink.pressure(i,voices_[i]);}}
 bool following()const{return haveClock_&&clockPeriod_;}
 // A clock is arriving, or due after Start, though its tempo may not be known yet.
 bool clocked()const{return haveClock_||starting_;}
 bool transportStopped()const{return transportStopped_;}
 // Counts the followed clock's beats; downbeat: the last one followed Start.
 uint32_t beats()const{return beats_;}
 bool downbeat()const{return downbeat_;}
 // No clock to follow any more, or another one: back to Bpm10.
 template<class Sink>void unfollow(Sink& sink){
  if(haveClock_&&started_)stopped_=true;
  release(sink);haveClock_=starting_=transportStopped_=false;clockPeriod_=beatUs_=0;
 }
 template<class Sink>void realtime(uint8_t byte,uint32_t now,Sink& sink){
  if(byte==0xfa){release(sink);starting_=true;startAt_=now;stopped_=transportStopped_=false;position_=pattern_=0;ratchet_=ratchets_=1;}
  else if(byte==0xfb){if(stopped_&&started_){next_=now;place_=placeAt(now);}stopped_=transportStopped_=false;}
  else if(byte==0xfc){release(sink);starting_=false;stopped_=started_;transportStopped_=true;}
  else if(byte==0xf8){
   const uint32_t elapsed=now-lastClock_;
   // A late tick leaves a short gap after it. Count both, or an uneven clock reads slow.
   if(haveClock_&&(clockPeriod_?elapsed<=2*kSlowTickUs:elapsed>=kFastTickUs*9/10&&elapsed<=kSlowTickUs*11/10))
    clockPeriod_=clockPeriod_?std::max(1u,unsigned(clockPeriod_*7+elapsed+4)/8):elapsed;
   const bool first=!haveClock_||starting_;lastClock_=now;haveClock_=true;
   if(first){downbeat_=starting_;if(starting_)next_=now;starting_=false;origin_=now;pulses_=0;++beats_;place_=placeAt(next_);}
   else if(++pulses_%24==0){
    const uint32_t length=now-origin_;if(length>=24*kFastTickUs/50*49&&length<=24*kSlowTickUs/50*51)beatUs_=length;
    origin_=now;downbeat_=false;++beats_;
    if(started_){const int32_t limit=int32_t(beat()/8),off=int32_t(now+uint32_t(int64_t(int32_t(place_-beats_*kBeat))*int32_t(beat())/int32_t(kBeat))-next_);next_+=std::max(-limit,std::min(limit,off));}
   }
  }
 }
 template<class Sink>void service(uint32_t now,Sink& sink){
  if(haveClock_&&uint32_t(now-lastClock_)>kClockLostUs)unfollow(sink);
  if(starting_&&uint32_t(now-startAt_)>kClockLostUs)starting_=false; // Start, and no clock after it.
  if(!config_.values[Enabled])return;
  if(starting_||stopped_){if(sounding_)release(sink);return;}
  if(!started_||!count_)return;
  if(offPending_&&due(now,off_)&&!tied_)release(sink);
  if(due(now,next_)){
   const auto& step=config_.steps[pattern_%config_.values[Length]];
   const uint32_t d=duration(pattern_);if(uint32_t(now-next_)>d){++status_.skipped;next_=now;place_=placeAt(now);}
   status_.step=pattern_%config_.values[Length];++status_.steps;
   status_.limited=d!=rawDuration(pattern_);
   stepEnd_=next_+d;place_=status_.limited?placeAt(stepEnd_):place_+stepOf(kBeat,pattern_);ratchets_=std::min<uint32_t>(unsigned(step.ratchets),std::max<uint32_t>(1u,d/(4000u*(config_.values[Mode]==5?std::min(unsigned(count_),kVoices):1u))));ratchet_=1;status_.limited=status_.limited||ratchets_<step.ratchets;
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

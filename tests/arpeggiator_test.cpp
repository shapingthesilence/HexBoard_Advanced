#include "../src/musical/arpeggiator.h"
#include <cassert>
#include <utility>
#include <vector>
struct Sink {std::vector<double> pitches;unsigned offs=0,pressures=0;bool on(unsigned,const Arpeggio::Voice& v,uint32_t){pitches.push_back(v.pitch);return true;}void off(unsigned,const Arpeggio::Voice&){++offs;}void pressure(unsigned,const Arpeggio::Voice&){++pressures;}};
int main(){
 // Prepared MIDI words retain tuning resolution while matching the public wire conversion.
 for(unsigned i=0;i<2000;++i){const double pitch=i*127./1999;const auto q=MusicalPitch::midiQ24(pitch);const unsigned note=MusicalPitch::noteForQ24(q),bend=MusicalPitch::bendForQ24(q);assert(note<=127&&bend<=16383);const double represented=note+(int(bend)-8192)/4096.;assert(std::abs(represented-pitch)<.000123);}

 using namespace Arpeggio;Engine e;Sink sink;Config c;c.values[Enabled]=1;assert(valid(c));e.configure(c,0,sink);
 const double pitches[]={64.25,60.1,67.75};const uint8_t channels[]={0,0,0};e.on(3,pitches,channels,3,100,0,sink);e.service(0,sink);assert(sink.pitches.size()==1&&sink.pitches.back()==60.1);
 e.service(82000,sink);assert(sink.offs==1);e.service(125000,sink);assert(sink.pitches.back()==64.25);
 e.pressure(3,40000,sink);assert(sink.pressures==1);e.off(3,sink);assert(!e.status().notes&&!e.status().running);
 c.values[Mode]=2;c.values[Range]=2;c.values[Gate]=100;e.configure(c,0,sink);e.on(1,pitches,channels,3,100,0,sink);for(unsigned i=0;i<12;++i)e.service(i*125000,sink);assert(e.status().steps>=12);
 e.clear(sink);c.values[Latch]=1;e.configure(c,0,sink);e.on(1,pitches,channels,3,100,0,sink);e.off(1,sink);assert(e.status().notes==3);const double next[]={72.7};e.on(2,next,channels,1,80,1,sink);assert(e.status().notes==1);e.clear(sink);
 c.values[Mode]=0;c.values[Range]=2;c.values[PeriodMode]=1;c.values[Latch]=0;e.configure(c,0,sink);e.period(19.01955);e.on(0,next,channels,1,90,0,sink);e.service(0,sink);e.service(125000,sink);assert(std::abs(sink.pitches.back()-91.71955)<1e-5);e.clear(sink);
 c.values[Length]=2;c.steps[0].tie=true;e.configure(c,0,sink);e.on(0,next,channels,1,90,0,sink);auto before=sink.pitches.size();e.service(0,sink);e.service(124999,sink);e.service(125000,sink);assert(sink.pitches.size()==before+1);e.service(250000,sink);assert(sink.pitches.size()==before+2);e.clear(sink);
 c.steps[0].tie=false;e.configure(c,0,sink);
 // MIDI clock. Without one the arpeggio keeps its own tempo; a clock's replaces
 // it, whatever a sound says in its former Clock word, and with no Start needed.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;p.values[Division]=0;p.values[FormerClock]=1;arp.configure(p,0,out);
  arp.on(0,next,channels,1,90,0,out);arp.service(0,out);assert(out.pitches.size()==1&&arp.status().bpm10==1200&&!arp.status().external);
  uint32_t t=1000;const auto clocks=[&](unsigned n,uint32_t period){for(unsigned i=0;i<n;++i){arp.realtime(0xf8,t,out);for(uint32_t at=t;at<t+period;at+=250)arp.service(at,out);t+=period;}};
  clocks(240,31250);assert(arp.following()&&arp.status().external&&arp.status().bpm10==800&&arp.status().running); // 80 BPM: 10 beats.
  auto played=out.pitches.size();clocks(240,31250);assert(out.pitches.size()-played>=9&&out.pitches.size()-played<=11);
  // Stop is quiet, clock or not; Start plays from beat one at the next clock.
  arp.realtime(0xfc,t,out);played=out.pitches.size();clocks(48,31250);assert(out.pitches.size()==played&&!arp.status().running&&arp.transportStopped());
  arp.realtime(0xfa,t,out);const auto beats=arp.beats();arp.service(t+100,out);assert(out.pitches.size()==played);
  clocks(1,31250);assert(out.pitches.size()==played+1&&arp.beats()==beats+1&&arp.downbeat());
  clocks(23,31250);assert(arp.beats()==beats+1);clocks(1,31250);assert(arp.beats()==beats+2&&!arp.downbeat()&&out.pitches.size()==played+2);
  // Continue goes on after Stop; keys pressed anew after it play too.
  arp.realtime(0xfc,t,out);clocks(24,31250);arp.realtime(0xfb,t,out);played=out.pitches.size();clocks(48,31250);assert(out.pitches.size()>=played+2);
  arp.realtime(0xfc,t,out);clocks(24,31250);arp.off(0,out);played=out.pitches.size();arp.on(1,next,channels,1,90,t,out);clocks(48,31250);assert(out.pitches.size()>=played+2);
  // A clock that ends leaves its notes quiet, and the player's own tempo for the next.
  arp.service(t+600000,out);assert(!arp.following()&&!arp.status().running&&arp.status().bpm10==1200);
  arp.off(1,out);arp.on(2,next,channels,1,90,t+700000,out);played=out.pitches.size();arp.service(t+700000,out);assert(arp.status().running&&out.pitches.size()==played+1);
  // Start with no clock after it does not hold the arpeggio for long.
  arp.realtime(0xfa,t+800000,out);arp.service(t+900000,out);assert(!arp.status().running);arp.service(t+1400000,out);assert(arp.status().running);}
 // A steady clock with USB's jitter: steps land with the beats, without drift.
 {struct Times{std::vector<uint32_t> at;bool on(unsigned,const Arpeggio::Voice&,uint32_t t){at.push_back(t);return true;}void off(unsigned,const Arpeggio::Voice&){}void pressure(unsigned,const Arpeggio::Voice&){}};
  Engine arp;Times out;Config p;p.values[Enabled]=1;arp.configure(p,0,out);arp.on(0,next,channels,1,90,0,out);arp.realtime(0xfa,0,out);
  const uint32_t period=19531;uint32_t clock=0,n=0;for(uint32_t t=0;t<60000000;t+=100){if(t>=clock){arp.realtime(0xf8,t,out);++n;clock=n*period+(n*7919%1000);}arp.service(t,out);}
  const uint32_t last=out.at.back(),step=period*6,off=last%step;assert(out.at.size()>500&&(off<4000||off>step-4000));}
 // An uneven clock reads its true tempo on average, from 40 to 240 BPM: a late tick and the short gap after it both count.
 for(const auto& [bpm,jitter]:{std::pair<unsigned,unsigned>{40,2000},{60,10000},{125,10000},{180,10000},{240,1000},{240,8000}}){
  Engine arp;Sink out;const double period=60e6/bpm/24;double total=0;unsigned reads=0,seed=1;
  for(unsigned i=0;i<2400;++i){seed=seed*1103515245u+12345u;arp.realtime(0xf8,1000+uint32_t(i*period)+(seed>>16)%jitter,out);if(i>=240){assert(arp.following());total+=arp.status().bpm10;++reads;}}
  assert(std::abs(total/reads/10-bpm)<bpm*.015);}
 c.values[Mode]=5;c.values[Bpm10]=2400;c.values[Division]=5;for(auto&s:c.steps)s.ratchets=4;e.configure(c,0,sink);e.on(0,pitches,channels,3,90,0,sink);before=sink.pitches.size();for(unsigned t=0;t<1000000;t+=100)e.service(t,sink);assert(sink.pitches.size()-before<=252); // aggregate bounded chord/ratchet throughput
 // Repeats retrigger the same pitch and do not advance the arpeggio.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;p.steps[0].ratchets=4;arp.configure(p,0,out);arp.on(0,pitches,channels,3,90,0,out);for(unsigned t=0;t<125000;t+=100)arp.service(t,out);assert(out.pitches.size()==4);for(auto pitch:out.pitches)assert(pitch==60.1);}
 // Turning Hold off discards released sources and retains keys still physically down.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;p.values[Latch]=1;arp.configure(p,0,out);arp.on(0,next,channels,1,90,0,out);arp.on(1,pitches,channels,3,90,0,out);arp.off(0,out);p.values[Latch]=0;arp.configure(p,1,out);assert(arp.status().notes==3);arp.off(1,out);assert(!arp.status().notes);}
 // Timer rollover, delayed foreground work, and zero-probability rests cannot strand notes or replay a burst.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;arp.configure(p,0xffff0000u,out);arp.on(0,next,channels,1,90,0xffff0000u,out);arp.service(0xffff0000u,out);arp.service(200000,out);assert(arp.status().skipped==1&&out.pitches.size()==2);arp.clear(out);assert(out.offs==2);p.steps[0].probability=0;arp.configure(p,0,out);arp.on(0,next,channels,1,90,0,out);arp.service(0,out);assert(out.pitches.size()==2);}
 // Pool admission is whole-chord and ignores a rejected chord's later release.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;arp.configure(p,0,out);double chord[]={40,44,47,52};uint8_t chan[]={0,0,0,0};for(unsigned key=0;key<16;++key)arp.on(key,chord,chan,4,90,0,out);assert(arp.status().notes==64);arp.on(50,chord,chan,4,90,0,out);assert(arp.status().notes==64&&arp.status().full==1);arp.off(50,out);assert(arp.status().notes==64);arp.clear(out);}
 // A step's accent scales velocity to the nearest step, as Sync's audition does: 91 x 50% plays 46, not 45.
 {struct Velocities{std::vector<unsigned> v;bool on(unsigned,const Arpeggio::Voice& voice,uint32_t){v.push_back(voice.velocity);return true;}void off(unsigned,const Arpeggio::Voice&){}void pressure(unsigned,const Arpeggio::Voice&){}};
  Engine arp;Velocities out;Config p;p.values[Enabled]=1;p.steps[0].velocity=50;arp.configure(p,0,out);arp.on(0,next,channels,1,91,0,out);arp.service(0,out);assert(out.v.size()==1&&out.v[0]==46);}
 auto words=c;for(unsigned i=0;i<kWords;++i)setWord(words,i,word(c,i));assert(valid(words));c.values[Length]=33;assert(!valid(c));c=Config{};c.steps[0].ratchets=5;assert(!valid(c));
}

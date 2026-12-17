#include "../src/musical/arpeggiator.h"
#include <cassert>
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
 c.steps[0].tie=false;c.values[Clock]=1;e.configure(c,0,sink);e.on(0,next,channels,1,90,0,sink);before=sink.pitches.size();e.service(0,sink);assert(sink.pitches.size()==before);e.realtime(0xfa,0,sink);e.realtime(0xf8,1,sink);e.service(1,sink);assert(sink.pitches.size()==before+1);e.service(600000,sink);assert(!e.status().running);e.clear(sink);
 c.values[Clock]=0;c.values[Mode]=5;c.values[Bpm10]=2400;c.values[Division]=5;for(auto&s:c.steps)s.ratchets=4;e.configure(c,0,sink);e.on(0,pitches,channels,3,90,0,sink);before=sink.pitches.size();for(unsigned t=0;t<1000000;t+=100)e.service(t,sink);assert(sink.pitches.size()-before<=252); // aggregate bounded chord/ratchet throughput
 // Repeats retrigger the same pitch and do not advance the arpeggio.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;p.steps[0].ratchets=4;arp.configure(p,0,out);arp.on(0,pitches,channels,3,90,0,out);for(unsigned t=0;t<125000;t+=100)arp.service(t,out);assert(out.pitches.size()==4);for(auto pitch:out.pitches)assert(pitch==60.1);}
 // Turning Hold off discards released sources and retains keys still physically down.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;p.values[Latch]=1;arp.configure(p,0,out);arp.on(0,next,channels,1,90,0,out);arp.on(1,pitches,channels,3,90,0,out);arp.off(0,out);p.values[Latch]=0;arp.configure(p,1,out);assert(arp.status().notes==3);arp.off(1,out);assert(!arp.status().notes);}
 // Timer rollover, delayed foreground work, and zero-probability rests cannot strand notes or replay a burst.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;arp.configure(p,0xffff0000u,out);arp.on(0,next,channels,1,90,0xffff0000u,out);arp.service(0xffff0000u,out);arp.service(200000,out);assert(arp.status().skipped==1&&out.pitches.size()==2);arp.clear(out);assert(out.offs==2);p.steps[0].probability=0;arp.configure(p,0,out);arp.on(0,next,channels,1,90,0,out);arp.service(0,out);assert(out.pitches.size()==2);}
 // Pool admission is whole-chord and ignores a rejected chord's later release.
 {Engine arp;Sink out;Config p;p.values[Enabled]=1;arp.configure(p,0,out);double chord[]={40,44,47,52};uint8_t chan[]={0,0,0,0};for(unsigned key=0;key<16;++key)arp.on(key,chord,chan,4,90,0,out);assert(arp.status().notes==64);arp.on(50,chord,chan,4,90,0,out);assert(arp.status().notes==64&&arp.status().full==1);arp.off(50,out);assert(arp.status().notes==64);arp.clear(out);}
 auto words=c;for(unsigned i=0;i<kWords;++i)setWord(words,i,word(c,i));assert(valid(words));c.values[Length]=33;assert(!valid(c));c=Config{};c.steps[0].ratchets=5;assert(!valid(c));
}

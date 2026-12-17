#include "../src/synth/mono.h"
#include <algorithm>
#include <cassert>
int main(){
 using namespace MonoSynth;Held<274> held;int32_t chord[]={120,80,160},single=100;
 assert(held.on(0,chord,3,90,123));assert(held.on(273,&single,1,80,456));
 assert(held.select(Last).key==273&&held.select(Low).pitch==80&&held.select(High).pitch==160);
 held.off(0);assert(held.select(Low).pitch==100);held.off(273);assert(!held.select(Last).valid());
 for(unsigned i=0;i<274;++i){int32_t p=i;assert(held.on(i,&p,1,100,0));}assert(held.select(Last).key==273);
 for(unsigned i=0;i<274;i+=2)held.off(i);assert(held.select(Low).key==1);held.clear();assert(!held.select(Last).valid());
 Glide glide;Config c{Legato,0,1000};glide.start(8,9,c,.01f);assert(glide.left==100&&glide.offset==-1);float previous=-1;
 for(unsigned i=0;i<100;++i){float v=glide.advance();assert(v>=previous&&v<=0);previous=v;}assert(!glide.left&&glide.offset==0);
 c.flags|=32;glide.start(8,10,c,.01f);assert(glide.left==200);glide.start(8,8,c,.01f);assert(glide.offset==0&&!glide.left);
 assert((!Config{3,0,0}.valid()));assert((!Config{12,0,0}.valid()));assert((!Config{0,0,5001}.valid()));
 // Dynamic JI retunes: a change over half a cent glides from where the note
 // sounds; smaller ones (drift return) move with the glide in progress; zero
 // milliseconds lands at once.
 {
  constexpr float block=128.f/44100,semitone=1.f/12,halfCent=.5f/1200;
  Glide g;retune(g,0,semitone,100,block);assert(std::abs(g.offset+semitone)<1e-6f&&g.left==35);
  for(unsigned i=0;i<10;++i)g.advance();const float mid=g.offset;const unsigned left=g.left;
  retune(g,semitone,semitone+halfCent*.8f,100,block);assert(g.offset==mid&&g.left==left);
  retune(g,semitone,semitone*2,100,block);assert(std::abs(g.offset-(mid-semitone))<1e-6f&&g.left==35);
  while(g.left)g.advance();assert(g.offset==0);
  retune(g,0,semitone,0,block);assert(g.offset==0&&!g.left);
  retune(g,0,semitone,60000,block);assert(g.left==unsigned(std::ceil(kRetuneGlideMaxMs*.001f/block)));
 }
 // A retune during a slide between notes keeps the time the slide has left.
 {
  constexpr float block=128.f/44100,semitone=1.f/12;Config slow{0,PolyLast,1000};Glide g;g.start(0,1,slow,block);const unsigned left=g.left;
  retune(g,1,1+semitone,100,block);assert(g.left==left&&std::abs(g.offset+1+semitone)<1e-6f);while(g.left)g.advance();assert(g.offset==0);
  retune(g,0,semitone,100,block);assert(g.left==35);
 }
 // Poly glide. Slots stand for an engine's voices.
 {
  constexpr unsigned none=99;constexpr float block=.01f;using Slides=PolyGlide<6>;Slides slides;Slides::Note slots[6];uint32_t now=100,age=0;
  const auto play=[&](unsigned slot,float pitch,const Config& c){slides.arrive(now,block,c,[&](unsigned i){return slots[i];});float from=none;const bool slid=slides.start(slot,pitch,c,from);slots[slot]={true,true,++age,pitch};return slid?from:float(none);};
  const auto lift=[&]{for(auto& s:slots)s.held=false;};
  const Config last{16,PolyLast,200},nearest{16,PolyNearest,200},overlapping{0,PolyLast,200};
  assert((last.polyGlide()&&!Config{16,PolyOff,200}.polyGlide()&&!Config{16,PolyLast,0}.polyGlide()&&!Config{Legato,PolyLast,200}.polyGlide()));
  // The first chord has nothing to leave from, and its notes do not slide out of each other.
  for(unsigned i=0;i<3;++i){assert(play(i,float(i*4),last)==none);++now;}
  // Every note of the next leaves from the last one played, or from the nearest.
  now+=50;lift();auto kept=slides;Slides::Note before[6];std::copy(slots,slots+6,before);const auto keptAge=age;
  assert(play(3,1,last)==8&&play(4,9,last)==8);now+=3;assert(play(0,5,last)==8); // Slot 0 was one it could leave from.
  slides=kept;std::copy(before,before+6,slots);age=keptAge;
  assert(play(3,1,nearest)==0&&play(4,9,nearest)==8);now+=3;assert(play(0,5,nearest)==4);
  // A melody over a held chord leaves from the melody or, if nearer, a held note.
  now+=50;assert(play(1,20,nearest)==9);now+=50;slots[1].held=false;assert(play(1,19,nearest)==20);now+=50;assert(play(2,2,nearest)==1);
  // Overlapping keys only: a gap does not slide; a held key does, and the newest wins.
  now+=50;lift();assert(play(0,3,overlapping)==none);now+=50;assert(play(1,7,overlapping)==3);now+=50;slots[1].held=false;assert(play(2,6,overlapping)==3);
  // Slots without a pitch of their own are never left from, and clearing forgets.
  now+=50;for(auto& s:slots)s.pitched=false;assert(play(3,4,last)==none);now+=50;slides.clear();assert(play(4,5,last)==4&&slides.count==1);
  slides.clear();lift();assert(play(5,5,last)==none);
  // The choices travel in one event.
  Config read;assert(Config::read(nearest.wire(),200,read)&&read.poly==PolyNearest&&read.flags==16&&read.glideMs==200);
  assert(!Config::read(3<<8,0,read)&&!Config::read(128,0,read)&&!Config::read(0,-1,read)&&!Config::read(0,5001,read));
 }
 // The player's switch keeps the time, and audio hears no glide while it is off.
 {
  const Config fresh,on=fresh.withGlide(true);assert(!fresh.glides()&&on.glides()&&on.always()&&on.from()==PolyLast&&on.glideMs==kDefaultGlideMs);
  // Choosing Overlapping keys before switching on is kept.
  Config chosen=fresh.offered();assert(!chosen.glides()&&chosen.always()&&chosen.glideMs==100&&chosen.offered()==chosen);chosen.flags=0;assert(chosen.withGlide(true)==(Config{0,PolyLast,100}));
  const Config set{0,PolyNearest,750},off=set.withGlide(false);assert(!off.glides()&&off.valid()&&off.glideMs==750&&off.withGlide(true)==set);
  assert(off.heard()==(Config{0,PolyOff,0})&&set.heard()==set&&off.withTime(80)==(Config{0,PolyNearest,80}));
  assert(!off.withFrom(PolyLast).glides()&&off.withFrom(PolyLast).withGlide(true)==(Config{0,PolyLast,750})&&set.withFrom(PolyLast).glides());
  // A time left from a mono mode stays silent in Poly until glide is switched on; glide that sounds goes along.
  const Config mono{Retrigger,0,300};assert(mono.glides()&&mono.withMode(Poly)==(Config{0,PolyLast,300})&&mono.withGlide(false).withMode(Poly).withMode(Legato).glideMs==300);
  assert(!mono.withGlide(false).withMode(Poly).glides()&&!(Config{0,PolyOff,300}).glides()&&(Config{0,PolyOff,300}).withGlide(true)==(Config{0,PolyLast,300}));
  assert(!(Config{0,kGlideOff|3,0}).valid()&&!(Config{0,8,0}).valid());
 }
}

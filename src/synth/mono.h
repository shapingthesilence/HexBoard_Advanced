#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
// Captured absolute pitches, independent of layout changes and outgoing MIDI.
namespace MonoSynth {
enum Mode: uint8_t { Poly, Retrigger, Legato };
enum Priority: uint8_t { Last, Low, High };
// What a Poly note glides from. Off is what sounds from before Poly glide
// hold, so a glide time left over from a mono mode stays unheard in them.
enum PolyFrom: uint8_t { PolyOff, PolyLast, PolyNearest };
// Beside it: glide is switched off in every mode, and its time is kept. Only
// main knows: audio is sent a sound without glide.
constexpr uint8_t kGlideOff=4;
constexpr uint16_t kDefaultGlideMs=100;
struct Config {
 uint8_t flags=0,poly=PolyOff;uint16_t glideMs=0;
 unsigned mode()const{return flags&3;}unsigned priority()const{return(flags>>2)&3;}
 bool always()const{return flags&16;}bool rate()const{return flags&32;}bool followVelocity()const{return flags&64;}
 unsigned from()const{return poly&3;}
 bool glides()const{return !(poly&kGlideOff)&&glideMs&&(mode()!=Poly||from()!=PolyOff);}
 bool polyGlide()const{return mode()==Poly&&glides();}
 bool valid()const{return flags<128&&mode()<=Legato&&priority()<=High&&from()<=PolyNearest&&poly<=(kGlideOff|PolyNearest)&&glideMs<=5000;}
 bool operator==(const Config& o)const{return flags==o.flags&&poly==o.poly&&glideMs==o.glideMs;}
 // What the player sees and changes. A sound that never had glide offers every
 // note sliding from the last for a tenth of a second, switched off.
 Config offered()const{Config c=*this;if(!glideMs){c.glideMs=kDefaultGlideMs;c.poly|=kGlideOff;if(!from())c.flags|=16;}return c;}
 Config withGlide(bool on)const{
  Config c=offered();if(!on){c.poly|=kGlideOff;return c;}
  c.poly&=3;
  if(mode()==Poly&&!from())c.poly=PolyLast;
  return c;
 }
 Config withTime(uint16_t ms)const{Config c=withGlide(true);c.glideMs=ms;return c;}
 // Choosing what to slide from does not switch glide on.
 Config withFrom(PolyFrom from)const{Config c=*this;c.poly=uint8_t(from|(glides()?0:kGlideOff));return c;}
 // Glide that sounds keeps sounding in another mode.
 Config withMode(Mode mode)const{Config c=*this;c.flags=uint8_t((flags&~3)|mode);return glides()&&!c.glides()?c.withGlide(true):c;}
 // What audio plays.
 Config heard()const{Config c=*this;if(!glides()){c.poly=PolyOff;c.glideMs=0;}return c;}
 // Musical SPI's MonoConfig event carries the choices in its id and the time in its value.
 uint16_t wire()const{return uint16_t(flags|poly<<8);}
 static bool read(uint16_t id,int32_t value,Config& out){const Config c{uint8_t(id),uint8_t(id>>8),uint16_t(value)};if(value<0||value>5000||!c.valid())return false;out=c;return true;}
};
// Fixed memory, no scan-time work. Selection scans only on musical note edges.
template<unsigned capacity> struct Held {
 struct Key {int32_t pitches[4]={};uint16_t pressure=0,previous=capacity,next=capacity;uint8_t velocity=0,count=0;} keys[capacity];
 struct Note {unsigned key=capacity,tone=0;int32_t pitch=0;uint16_t pressure=0;uint8_t velocity=0;bool valid()const{return key<capacity;}};
 unsigned newest=capacity;
 void clear(){for(auto& k:keys)k={};newest=capacity;}
 bool on(unsigned id,const int32_t* pitches,unsigned count,uint8_t velocity,uint16_t pressure){
  if(id>=capacity||keys[id].count||!count||count>4||!velocity)return false;
  auto& k=keys[id];std::copy(pitches,pitches+count,k.pitches);k.count=count;k.velocity=velocity;k.pressure=pressure;k.previous=newest;k.next=capacity;
  if(newest<capacity)keys[newest].next=id;newest=id;return true;
 }
 void off(unsigned id){if(id>=capacity||!keys[id].count)return;auto& k=keys[id];if(k.previous<capacity)keys[k.previous].next=k.next;if(k.next<capacity)keys[k.next].previous=k.previous;if(newest==id)newest=k.previous;k={};}
 Note select(unsigned priority)const{
  Note result;if(newest>=capacity)return result;
  auto take=[&](unsigned id,unsigned tone){const auto& k=keys[id];result={id,tone,k.pitches[tone],k.pressure,k.velocity};};
  take(newest,0);if(priority==Last)return result;
  // Walk newest first so equal pitches retain last-note priority.
  for(unsigned id=newest;id<capacity;id=keys[id].previous)for(unsigned t=0;t<keys[id].count;++t)if(priority==Low?keys[id].pitches[t]<result.pitch:keys[id].pitches[t]>result.pitch)take(id,t);
  return result;
 }
};
struct Glide {
 float offset=0,step=0;uint16_t left=0;bool slide=false; // slide: between notes, not a retune.
 void start(float from,float to,const Config& config,float blockSeconds){
  offset=from-to;float seconds=config.glideMs*.001f*(config.rate()?std::abs(offset):1.f);
  left=seconds>0?uint16_t(std::clamp(std::ceil(seconds/blockSeconds),1.f,65535.f)):0;slide=left!=0;
  if(!left){offset=step=0;return;}step=offset/left;
 }
 float advance(){if(left){offset-=step;if(!--left)offset=0;}return offset;}
};
// A retune that glides (Dynamic JI). The voice sounds at target + offset, so
// a small change (drift return, at most half a cent) simply moves with any
// glide in progress, while a larger one starts a fresh glide from where the
// note sounds now. A note still sliding in from another keeps the time that
// slide has left, if that is longer. Zero milliseconds leaves the glide alone:
// the retune lands as before.
constexpr unsigned kRetuneGlideMaxMs=5000;
inline void retune(Glide& g,float from,float to,unsigned ms,float blockSeconds){
 if(!ms||std::abs(to-from)*1200.f<=.5f)return;
 const uint16_t slide=g.slide?g.left:0;
 Config c;c.glideMs=uint16_t(std::min(ms,kRetuneGlideMaxMs));g.start(from+g.offset,to,c,blockSeconds);
 if(slide>g.left){g.left=slide;g.step=g.offset/slide;}else g.slide=false;
}
// Where a Poly note slides in from. Notes that arrive within kChordSeconds of
// a chord's first are one chord: they share what sounded before it, so its
// notes never slide out of each other.
constexpr float kChordSeconds=.04f;
template<unsigned capacity> struct PolyGlide {
 struct Note {bool pitched=false,held=false;uint32_t age=0;float pitch=0;}; // pitch: where the slot sounds, or last did.
 float from[capacity]={},last=0;uint32_t opened=0;uint16_t of[capacity]={},chord=0;uint8_t count=0;
 void clear(){*this={};}
 // A note arrived, before it takes a slot. at(slot) describes what that slot plays.
 template<class At> void arrive(uint32_t block,float blockSeconds,const Config& config,At&& at){
  if(chord&&float(block-opened)*blockSeconds<kChordSeconds)return;
  count=0;uint32_t newest=0;
  for(unsigned i=0;i<capacity;++i){const Note n=at(i);
   if(!n.pitched||!(n.held||(config.always()&&chord&&of[i]==chord)))continue;
   if(!count||int32_t(n.age-newest)>0){newest=n.age;last=n.pitch;}
   from[count++]=n.pitch;
  }
  if(!++chord)chord=1;
  opened=block;
 }
 // The arrived note starts in this slot: true, with the pitch to leave from, if it slides.
 bool start(unsigned slot,float pitch,const Config& config,float& origin){
  of[slot]=chord;if(!count||!config.polyGlide())return false;
  origin=last;if(config.poly==PolyNearest)for(unsigned i=0;i<count;++i)if(!i||std::abs(from[i]-pitch)<std::abs(origin-pitch))origin=from[i];
  return true;
 }
};
}

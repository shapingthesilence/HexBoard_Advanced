#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <algorithm>
#include <new>
#include "../synth/mono.h"
#include "performance.h"
#include "motion.h"
#include "limits.h"
#include "piano_mix.h"
#include <cmath>

// HBS2-v3 contains audio, zones and optional patch performance. Tuning/layout remain independent.
// All integers are little endian. PCM is interleaved signed 16-bit. Directory
// offsets are absolute; every level uses the base sample clock divided by 2^n.
namespace Sampler {
constexpr uint32_t kMagic=0x32534248,kVersion=3,kRate=44100;
constexpr unsigned kHeaderBytes=128,kAssetBytes=48,kLevelBytes=16,kZoneBytes=48;
constexpr uint32_t kMaximumFileBytes=0x40000000;
// More records (flag bit 5): a section after every other optional record that
// firmware reads by label. Eight bytes open it: 'X', version 1, the number of
// records (U16) and the section's bytes with these eight (U32, a multiple of
// four). Each record opens with its label, its version, flags (bit 0: firmware
// that does not know this label and version must refuse the sound), a zero
// byte and its body's bytes (U32); the body is padded with zeros to four.
// A record this firmware does not know is passed over unless it is required.
constexpr unsigned kMoreHeaderBytes=8,kMoreRecordBytes=8,kMoreMaximumBytes=65536;
constexpr uint8_t kMoreMark='X',kMoreVersion=1,kMoreRequired=1;
// 'G', version 1: two bytes for each zone in order, the group it belongs to
// and the group whose notes silence it (0 for none), in place of the zone
// record's one number that meant both.
constexpr uint8_t kGroupsRecord='G';
// Falls: for each zone, how long a 100 dB fall takes in its decay and in its
// release, as a SoundFont gives them; such a stage falls in a straight line in decibels.
constexpr uint8_t kFallsRecord='F';
inline uint16_t u16(const uint8_t* p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
inline uint32_t u32(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
inline uint32_t crcStep(uint32_t crc,const void* bytes,size_t size){
  static constexpr uint32_t table[16]={0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c};
  const auto* p=static_cast<const uint8_t*>(bytes);while(size--){crc^=*p++;crc=(crc>>4)^table[crc&15];crc=(crc>>4)^table[crc&15];}return crc;
}
inline uint32_t crc32(const void* bytes,size_t size){return ~crcStep(~0u,bytes,size);}
inline uint32_t aligned(uint32_t n){return (n+511u)&~511u;}
// How a note slides in from the one before: its time (milliseconds, or
// milliseconds an octave) and what it leaves from. Zero, as in files from
// before it, never slides.
struct Glide {
  static constexpr unsigned kMaximumMs=5000,kNearest=1<<13,kOverlapping=1<<14,kPerOctave=1<<15;
  uint16_t word=0;bool off=false; // off: switched off, and the word is kept.
  unsigned ms()const{return word&(kNearest-1);}
  bool valid()const{return ms()<=kMaximumMs;}
  MonoSynth::Config config()const{return {uint8_t((word&kOverlapping?0:16)|(word&kPerOctave?32:0)),uint8_t((word&kNearest?MonoSynth::PolyNearest:MonoSynth::PolyLast)|(off?MonoSynth::kGlideOff:0)),uint16_t(ms())};}
  static Glide of(const MonoSynth::Config& c){return {uint16_t(c.glideMs|(c.from()==MonoSynth::PolyNearest?kNearest:0)|(c.always()?0:kOverlapping)|(c.rate()?kPerOctave:0)),(c.poly&MonoSynth::kGlideOff)!=0};}
};
// The header's free bits hold it: four above the held-note reservation (byte
// 106), five above the tails (107), seven above the piano flag (127), and the
// top one of the streamed held notes (126) for off.
inline Glide decodeGlide(const uint8_t* p){return {uint16_t((p[106]>>4)|((p[107]>>3)<<4)|((p[127]>>1)<<9)),(p[126]&128)!=0};}
inline void encodeGlide(uint8_t* p,Glide g){p[106]=uint8_t((p[106]&15)|(g.word&15)<<4);p[107]=uint8_t((p[107]&7)|((g.word>>4)&31)<<3);p[127]=uint8_t((p[127]&1)|(g.word>>9)<<1);p[126]=uint8_t((p[126]&127)|(g.off?128:0));}
struct Header {
  uint32_t total=0,metadata=0,metadataCrc=0,payloadCrc=0,pages=0;bool streaming=false;
  uint16_t assets=0,levels=0,zones=0;uint8_t version=3,heldVoices=kDefaultHeld,tailVoices=kTails;bool hasPerformance=false,hasMotion=false,hasJi=false,hasRack=false,hasMore=false;
  float attack=.005f,decay=.15f,sustain=.8f,release=.3f,cutoff=18000,resonance=.7f,pressure=.5f,space=.1f;
  float roomDecay=1.6f,roomTone=.34090909f,roomWidth=1;
  float ensemble=0,drive=0,velocityCutoff=0;
  float fastRelease=.11f,releaseResponse=.9f,releaseCurve=1.5f,pedalRelease=.15f,pressureGain=0;
  bool pianoDamper=false;
  Glide glide;
  PianoMix pianoMix=kDefaultPianoMix;
  // Amp envelope segment bends (Modulators::curve), -1..1; 0 is a straight line.
  float attackShape=0,decayShape=0,releaseShape=0;
  char name[33]={};
};
struct Asset {
  uint32_t frames=0,loopStart=0,loopEnd=0,crossfade=0;
  int32_t root=0;
  uint16_t firstLevel=0,levels=0;
  uint8_t channels=0,mode=0;
};
struct Level {uint32_t offset=0,frames=0,crc=0;};
struct Zone {
  enum Damper:uint8_t { Normal, Light, None };
  int32_t low=0,high=0;
  uint16_t asset=0,key=65535;
  // choke: the group this zone's notes belong to. cutBy: the group whose notes silence it.
  uint8_t velocityLow=1,velocityHigh=127,choke=0,roundRobin=0;
  float gain=1,pan=0,cutoff=20000,attack=-1,release=-1,decay=-1,sustain=-1,delay=0,hold=0,keyTrack=1;uint8_t velocityCurve=0,fixedVelocity=0;float resonance=-1;int16_t fixedNote=-1;bool fixed=false,colorAssigned=false;uint8_t color[3]={};
  // Stages that fall straight in decibels: their time is that of a 100 dB fall.
  enum Straight:uint8_t { StraightDecay=1, StraightRelease=2 };uint8_t straight=0;
  int16_t tuneCents=0;Damper damper=Normal;uint8_t cutBy=0;
  float tuning()const{return tuneCents*(1.f/1200);}
};
static_assert(sizeof(Zone)==76,"A zone's cut-by group and straight falls ride in padding: the directory must not grow");
inline bool decodeHeader(const uint8_t* p,Header& h){
  if(u32(p)!=kMagic||u16(p+4)!=kVersion||u16(p+6)!=kHeaderBytes||u32(p+8)!=kRate)return false;
  uint8_t checked[kHeaderBytes];memcpy(checked,p,kHeaderBytes);memset(checked+36,0,4);if(crc32(checked,kHeaderBytes)!=u32(p+36))return false;
  h=Header{};h.version=u16(p+4);
  // Keep the original 16+4 reservations. Byte 126 opts a paged bank into
  // a higher held-note count while retaining the four-tail encoding.
  const unsigned held=p[126]&127,fewerHeld=p[106]&15,fewerTails=p[107]&7;
  h.glide=decodeGlide(p);
  if(fewerTails>kTails||(held&&(held<=kDefaultHeld||held>kHeld||fewerHeld))||!h.glide.valid())return false;
  h.pianoDamper=p[127]&1;
  h.heldVoices=held?held:kDefaultHeld-fewerHeld;h.tailVoices=kTails-fewerTails;
  h.roomDecay=u16(p+108)?u16(p+108)/1000.f:1.6f;
  h.roomTone=u16(p+110)?(u16(p+110)-1)/65534.f:.34090909f;
  h.roomWidth=u16(p+112)?(u16(p+112)-1)/65534.f:1;
  if(h.roomDecay<.2f||h.roomDecay>8)return false;
  // Bytes 114-119: signed attack/decay/release bends x32767. Zero (the reserved
  // value in earlier files) is a straight line.
  {float* curves[]={&h.attackShape,&h.decayShape,&h.releaseShape};for(unsigned i=0;i<3;++i){const int16_t c=int16_t(u16(p+114+2*i));if(c==-32768)return false;*curves[i]=c/32767.f;}}
  h.ensemble=u16(p+120)/65535.f;h.drive=u16(p+122)/65535.f;h.velocityCutoff=int16_t(u16(p+124));
  if(std::abs(h.velocityCutoff)>kVelocityCutoffCents)return false;
  {h.fastRelease=u16(p+96)/1000.f;h.releaseResponse=u16(p+98)/65535.f;h.releaseCurve=.25f+u16(p+100)/65535.f*3.75f;h.pedalRelease=u16(p+102)/1000.f;h.pressureGain=u16(p+104)/65535.f;if(h.fastRelease<.005f||h.fastRelease>20||h.pedalRelease<.005f||h.pedalRelease>20)return false;}
  const auto flags=u16(p+18);if(flags&~63u||(flags&10u)==8)return false;h.hasPerformance=flags&2;h.hasMotion=flags&4;h.hasJi=flags&8;h.hasRack=flags&16;h.hasMore=flags&32;
  h.streaming=flags&1;h.pages=u32(p+40);const uint32_t descriptor=u32(p+44);
  if((descriptor&1)!=h.streaming||!decodePianoMix(descriptor,h.pianoMix)||
     (h.streaming?(!h.pages||h.pages>65535):h.pages!=0))return false;
  if(held&&!h.streaming)return false;
  h.assets=u16(p+12);h.levels=u16(p+14);h.zones=u16(p+16);
  if(!h.assets||!h.levels||!h.zones)return false;
  if(h.streaming?(h.assets>kAssets||h.levels!=h.assets||h.zones>kZones):
     (h.assets>kResidentAssets||h.levels>kLevels||h.zones>kResidentZones))return false;
  h.total=u32(p+20);h.metadata=u32(p+24);h.metadataCrc=u32(p+28);h.payloadCrc=u32(p+32);
  const uint32_t minimum=kHeaderBytes+h.assets*kAssetBytes+h.levels*kLevelBytes+h.zones*kZoneBytes+h.pages*4+(h.hasPerformance?kPerformanceBytes:0)+(h.hasJi?kJiBytes:0)+(h.hasMotion?(h.zones+1)*kMotionBytes:0)+(h.hasRack?kRackBytes:0);
  // The more-records section gives its own length, which the directory checks against this.
  const auto whole=[&](uint32_t n){return h.streaming?(n+4095u)&~4095u:aligned(n);};
  if((h.hasMore?h.metadata<whole(minimum+kMoreHeaderBytes)||h.metadata>whole(minimum+kMoreMaximumBytes)||h.metadata!=whole(h.metadata):h.metadata!=whole(minimum))||h.total<h.metadata||h.total>kMaximumFileBytes||(h.streaming&&uint64_t(h.pages)*4096+h.metadata!=h.total))return false;
  h.attack=u16(p+48)/1000.f;h.decay=u16(p+50)/1000.f;h.sustain=u16(p+52)/65535.f;h.release=u16(p+54)/1000.f;
  h.cutoff=u16(p+56);h.resonance=.5f+u16(p+58)/65535.f*3.5f;h.pressure=u16(p+60)/65535.f;h.space=u16(p+62)/65535.f;
  if(h.attack>10||h.decay>20||h.release>20||h.cutoff<40||h.cutoff>20000)return false;
  memcpy(h.name,p+64,32);h.name[32]=0;return true;
}
// A sound whose header is whole but holds what only later firmware reads: a later
// version, or a flag this one does not know.
inline bool newerHeader(const uint8_t* p){
  if(u32(p)!=kMagic||u16(p+6)!=kHeaderBytes)return false;
  uint8_t checked[kHeaderBytes];memcpy(checked,p,kHeaderBytes);memset(checked+36,0,4);
  return crc32(checked,kHeaderBytes)==u32(p+36)&&(u16(p+4)>kVersion||(u16(p+18)&~63u));
}
inline bool decodeJi(const uint8_t* bytes,PatchPerformance& out){
  if(crc32(bytes,kJiSettingsBytes)!=u32(bytes+kJiSettingsBytes))return false;
  out.hasJi=true;memcpy(out.ji,bytes,kJiSettingsBytes);return true; // Main checks the values.
}
inline bool decodeAsset(const uint8_t* p,Asset& a){
  a.frames=u32(p);a.root=int32_t(u32(p+4));a.loopStart=u32(p+8);a.loopEnd=u32(p+12);a.crossfade=u32(p+16);
  a.firstLevel=u16(p+20);a.levels=u16(p+22);a.channels=p[24];a.mode=p[25];
  for(unsigned i=26;i<kAssetBytes;++i)if(p[i])return false;
  // Loop endpoints use source-frame coordinates; pre-rendered levels must
  // preserve loop pitch and phase. Crossfades are baked during preparation.
  return a.frames>=4&&a.frames<=0x10000000&&(a.channels==1||a.channels==2)&&a.levels>=1&&a.levels<=12&&a.root>=0&&a.root<=16*(1<<24)&&a.mode<=3&&!a.crossfade&&((a.mode!=1&&a.mode!=3)?(!a.loopStart&&!a.loopEnd):(a.loopStart<a.loopEnd&&a.loopEnd<=a.frames));
}
inline bool decodeLevel(const uint8_t* p,Level& l){l.offset=u32(p);l.frames=u32(p+4);l.crc=u32(p+8);return !u32(p+12)&&!(l.offset&511)&&l.frames>0;}
inline bool decodeZone(const uint8_t* p,Zone& z){
  z.low=int32_t(u32(p));z.high=int32_t(u32(p+4));z.asset=u16(p+8);z.key=u16(p+10);z.velocityLow=p[12];z.velocityHigh=p[13];z.choke=z.cutBy=p[14];z.roundRobin=p[15];
  z.gain=u16(p+16)/32768.f;z.pan=int16_t(u16(p+18))/32767.f;
  z.fixed=(p[20]&1)!=0;z.damper=Zone::Damper(p[20]>>1);z.colorAssigned=p[24]!=0;memcpy(z.color,p+21,3);if(z.damper>Zone::None||p[24]>1||(!z.colorAssigned&&(p[21]||p[22]||p[23])))return false;{z.attack=u16(p+25)/1000.f;z.release=u16(p+27)/1000.f;z.cutoff=u16(p+29);z.velocityCurve=p[31];if(z.attack>10||z.release>20||z.cutoff<40||z.cutoff>20000||z.velocityCurve>103)return false;}
  {z.decay=u16(p+32)==65535?-1:u16(p+32)/1000.f;z.sustain=z.decay<0?-1:u16(p+34)/65535.f;z.delay=u16(p+36)/1000.f;z.hold=u16(p+38)/1000.f;z.keyTrack=u16(p+40)/100.f;if(z.decay>20||z.delay>10||z.hold>20||z.keyTrack>2)return false;z.resonance=u16(p+42)? .5f+(u16(p+42)-1)/65534.f*3.5f:-1;z.fixedVelocity=p[44];z.fixedNote=p[45]?int16_t(p[45])-1:-1;z.tuneCents=int16_t(u16(p+46));if(z.fixedVelocity>127||p[45]>128||std::abs(z.tuneCents)>1200)return false;}
  return z.low>=-16*(1<<24)&&z.high<=16*(1<<24)&&z.low<=z.high&&z.asset<kAssets&&(z.key==65535||z.key<133)&&z.velocityLow&&z.velocityLow<=z.velocityHigh&&z.velocityHigh<=127&&z.choke<=16&&z.roundRobin<=15&&z.pan>=-1&&z.pan<=1;
}
struct Directory {
  Header header;PatchPerformance performance;Motion motion;const uint8_t* motionBytes=nullptr;
  // The sound's rack record, checked for damage only: main decides whether it can play it.
  const uint8_t* rackBytes=nullptr;
  // Set when the last decode refused a sound for a record only later firmware knows.
  bool newer=false;
  Asset* assets=nullptr;Level* levels=nullptr;Zone* zones=nullptr;
  static constexpr unsigned kPitchBins=64,kVelocityBins=8,kMappedKeys=133;
  uint32_t* zoneMasks=nullptr;
  static constexpr size_t recordsBytes(const Header& h){return sizeof(Asset)*h.assets+sizeof(Level)*h.levels+sizeof(Zone)*h.zones;}
  static constexpr unsigned wordsPerMask(const Header& h){return (h.zones+31)/32;}
  static constexpr size_t masksBytes(const Header& h){
    return h.zones>kResidentZones?(kPitchBins+kVelocityBins+kMappedKeys+1)*wordsPerMask(h)*sizeof(uint32_t):0;
  }
  static constexpr size_t entryBytes(const Header& h){return recordsBytes(h)+masksBytes(h);}
  static unsigned pitchBin(int32_t pitch){return std::clamp<int32_t>(pitch,0,(16<<24)-1)>>22;}
  unsigned keyBin(uint16_t key)const{return std::min<unsigned>(key,kMappedKeys);}
  void bind(const Header& h,void* memory,void(*refill)()=nullptr){
    static_assert(alignof(Asset)==alignof(Level)&&alignof(Level)==alignof(Zone));
    header=h;
    auto* entries=static_cast<uint8_t*>(memory);
    assets=reinterpret_cast<Asset*>(entries);
    levels=reinterpret_cast<Level*>(entries+sizeof(Asset)*h.assets);
    zones=reinterpret_cast<Zone*>(entries+sizeof(Asset)*h.assets+sizeof(Level)*h.levels);
    zoneMasks=masksBytes(h)?reinterpret_cast<uint32_t*>(entries+recordsBytes(h)):nullptr;
    for(unsigned i=0;i<h.assets;++i){new(assets+i) Asset{};if(refill&&i%64==63)refill();}
    for(unsigned i=0;i<h.levels;++i){new(levels+i) Level{};if(refill&&i%64==63)refill();}
    for(unsigned i=0;i<h.zones;++i){new(zones+i) Zone{};if(refill&&i%32==31)refill();}
  }
  // Coarse masks select candidates without changing on-wire order or exact
  // pitch, velocity or physical-key boundary semantics.
  void indexZones(void(*refill)()){
    if(!zoneMasks)return;
    const unsigned words=wordsPerMask(header);
    for(unsigned bin=0;bin<kPitchBins+kVelocityBins+kMappedKeys+1;++bin){
      std::fill_n(zoneMasks+bin*words,words,0u);
      if(refill&&bin%16==15)refill();
    }
    for(unsigned i=0;i<header.zones;++i){
      const auto& z=zones[i];const unsigned word=i/32;const uint32_t bit=uint32_t(1)<<(i%32);
      for(unsigned bin=pitchBin(z.low);bin<=pitchBin(z.high);++bin)zoneMasks[bin*words+word]|=bit;
      for(unsigned bin=z.velocityLow/16;bin<=z.velocityHigh/16;++bin)zoneMasks[(kPitchBins+bin)*words+word]|=bit;
      zoneMasks[(kPitchBins+kVelocityBins+keyBin(z.key))*words+word]|=bit;
      if(refill&&i%32==31)refill();
    }
  }
  template<class Visitor> void visitZones(int32_t pitch,uint8_t velocity,uint16_t key,Visitor visit)const{
    if(!zoneMasks){
      for(unsigned i=0;i<header.zones;++i)if(!visit(i))return;
      return;
    }
    const unsigned words=wordsPerMask(header);
    const auto* p=zoneMasks+pitchBin(pitch)*words;
    const auto* v=zoneMasks+(kPitchBins+std::min<unsigned>(kVelocityBins-1,velocity/16))*words;
    const auto* keys=zoneMasks+(kPitchBins+kVelocityBins)*words;
    const auto* physical=keys+keyBin(key)*words;
    const auto* pitched=keys+kMappedKeys*words;
    for(unsigned word=0;word<words;++word){
      uint32_t candidates=p[word]&v[word]&(physical[word]|pitched[word]);
      while(candidates){
        if(!visit(word*32+__builtin_ctz(candidates)))return;
        candidates&=candidates-1;
      }
    }
  }
  // The more-records section at `p`, with `room` bytes to the end of the metadata.
  bool decodeMore(const uint8_t* p,size_t room,size_t& length){
    if(room<kMoreHeaderBytes||p[0]!=kMoreMark||p[1]!=kMoreVersion)return false;
    const unsigned records=u16(p+2);length=u32(p+4);
    if(length<kMoreHeaderBytes||length>room||length>kMoreMaximumBytes||(length&3))return false;
    size_t at=kMoreHeaderBytes;bool groups=false,falls=false;
    for(unsigned i=0;i<records;++i){
      if(at+kMoreRecordBytes>length)return false;
      const uint8_t label=p[at],version=p[at+1],flags=p[at+2];const uint32_t body=u32(p+at+4);
      if(!label||p[at+3]||body>length-at-kMoreRecordBytes)return false;
      const uint8_t* b=p+at+kMoreRecordBytes;const size_t padded=(size_t(body)+3)&~size_t(3);
      if(padded>length-at-kMoreRecordBytes)return false;
      for(size_t n=body;n<padded;++n)if(b[n])return false;
      if(label==kGroupsRecord&&version==1){
        if(groups||body!=size_t(header.zones)*2)return false;groups=true;
        for(unsigned z=0;z<header.zones;++z){zones[z].choke=b[z*2];zones[z].cutBy=b[z*2+1];}
      }else if(label==kFallsRecord&&version==1){
        // Milliseconds for 100 dB, decay then release; zero leaves that stage as the zone has it.
        if(falls||body!=size_t(header.zones)*4)return false;falls=true;
        for(unsigned z=0;z<header.zones;++z){
          const unsigned decay=u16(b+z*4),release=u16(b+z*4+2);
          if(decay){zones[z].decay=decay/1000.f;zones[z].straight|=Zone::StraightDecay;}
          if(release){zones[z].release=release/1000.f;zones[z].straight|=Zone::StraightRelease;}
        }
      }else if(flags&kMoreRequired){newer=true;return false;}
      at+=kMoreRecordBytes+padded;
    }
    return at==length;
  }
  Motion motionFor(unsigned zone)const{Motion result;if(motionBytes&&zone<header.zones)decodeMotion(motionBytes+zone*kMotionBytes,result);else result=motion;return result;}
  bool decode(const uint8_t* bytes,size_t size,void(*refill)()=nullptr){
    Header decoded;
    newer=false;
    if(!assets||size<kHeaderBytes||!decodeHeader(bytes,decoded)||size<decoded.metadata||
       decoded.assets!=header.assets||decoded.levels!=header.levels||decoded.zones!=header.zones)return false;
    header=decoded;
    uint32_t crc=~0u;
    for(unsigned at=kHeaderBytes;at<header.metadata;){
      const unsigned count=header.metadata-at>1024?1024:header.metadata-at;
      crc=crcStep(crc,bytes+at,count);at+=count;
      if(refill)refill();
    }
    if(~crc!=header.metadataCrc)return false;
    size_t at=kHeaderBytes;
    for(unsigned i=0;i<header.assets;++i,at+=kAssetBytes){if(!decodeAsset(bytes+at,assets[i])||assets[i].firstLevel+assets[i].levels>header.levels)return false;if(refill&&i%64==63)refill();}
    uint32_t previous=header.metadata;
    for(unsigned i=0;i<header.levels;++i,at+=kLevelBytes){if(!decodeLevel(bytes+at,levels[i]))return false;if(refill&&i%64==63)refill();}
    unsigned expectedLevel=0;
    for(unsigned a=0;a<header.assets;++a){const auto& asset=assets[a];if(asset.firstLevel!=expectedLevel)return false;expectedLevel+=asset.levels;for(unsigned n=0;n<asset.levels;++n){const auto& l=levels[asset.firstLevel+n];const uint64_t end=uint64_t(l.offset)+uint64_t(l.frames)*asset.channels*2;
      if(l.frames!=(asset.frames+(1u<<n)-1)/(1u<<n)||l.offset<previous||end>header.total)return false;previous=header.streaming?(uint32_t(end)+4095u)&~4095u:aligned(uint32_t(end));}}
    if(expectedLevel!=header.levels)return false;
    for(unsigned i=0;i<header.zones;++i,at+=kZoneBytes){if(!decodeZone(bytes+at,zones[i])||zones[i].asset>=header.assets)return false;if(refill&&i%32==31)refill();}
    if(header.streaming){for(unsigned i=0;i<header.assets;++i)if(assets[i].levels!=1||(levels[assets[i].firstLevel].offset&4095))return false;at+=header.pages*4;}
    performance={};if(header.hasPerformance){if(at+kPerformanceBytes>header.metadata||crc32(bytes+at,kPerformanceBytes-4)!=u32(bytes+at+kPerformanceBytes-4)||!decodePerformance(bytes+at,performance))return false;at+=kPerformanceBytes;}
    if(header.hasJi){if(at+kJiBytes>header.metadata||!decodeJi(bytes+at,performance))return false;at+=kJiBytes;}
    motion={};motionBytes=nullptr;
    if(header.hasMotion){if(!decodeMotion(bytes+at,motion))return false;at+=kMotionBytes;motionBytes=bytes+at;Motion checked;for(unsigned i=0;i<header.zones;++i,at+=kMotionBytes)if(!decodeMotion(bytes+at,checked))return false;}
    rackBytes=nullptr;
    if(header.hasRack){if(at+kRackBytes>header.metadata||crc32(bytes+at,kRackBytes-4)!=u32(bytes+at+kRackBytes-4))return false;rackBytes=bytes+at;at+=kRackBytes;}
    if(header.hasMore){
      size_t length=0;if(!decodeMore(bytes+at,header.metadata-at,length))return false;
      at+=length;if((header.streaming?(uint32_t(at)+4095u)&~4095u:aligned(uint32_t(at)))!=header.metadata)return false;
    }
    for(;at<header.metadata;++at)if(bytes[at])return false;
    if(previous!=(header.streaming?header.total:aligned(header.total)))return false;
    indexZones(refill);
    return true;
  }
};
}

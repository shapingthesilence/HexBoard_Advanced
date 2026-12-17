#pragma once
#include "format.h"
#include "library.h"
#include <algorithm>
namespace Sampler {
inline bool validSamplerParameter(unsigned id,unsigned value){
 return id<=kLastSamplerParameter&&id!=kResonanceSoloParameter&&value<=65535&&
   (id<kFirstPianoMixParameter||id>kLastPianoMixParameter||value<=pianoMixMaximum(id-kFirstPianoMixParameter))&&
   (id!=kGlideParameter||Glide{uint16_t(value)}.valid())&&(id!=kGlideOffParameter||value<=1)&&
   (id!=kVelocityCutoffParameter||value<=2*kVelocityCutoffCents)&&
   (id!=13||(value>=200&&value<=8000))&&(id!=0||value<=10000)&&
   ((id!=1&&id!=3)||value<=20000)&&(id!=4||(value>=40&&value<=20000))&&
   ((id!=7&&id!=10)||(value>=5&&value<=20000));
}
inline bool editHeaderSetting(uint8_t* header,unsigned id,unsigned value){
 if(!validSamplerParameter(id,value))return false;
 if(id==kGlideParameter||id==kGlideOffParameter){auto g=decodeGlide(header);if(id==kGlideParameter)g.word=uint16_t(value);else g.off=value!=0;encodeGlide(header,g);}
 else if(id>=kFirstPianoMixParameter){
  PianoMix mix;const uint32_t old=u32(header+44);
  if(!decodePianoMix(old,mix))return false;
  mix[id-kFirstPianoMixParameter]=uint8_t(value);
  const uint32_t descriptor=encodePianoMix(old&1,mix);
  for(unsigned i=0;i<4;++i)header[44+i]=descriptor>>(8*i);
 }else{
 // 16-18: attack/decay/release curve words (32768 straight) stored as signed bends.
  static constexpr unsigned offsets[kFirstPianoMixParameter]={48,50,52,54,56,58,60,96,98,100,102,104,62,108,110,112,114,116,118,120,122,124};const unsigned at=offsets[id];if(id==14||id==15)value=1+uint32_t(value)*65534/65535;if(id>=16&&id<=18)value=uint16_t(int16_t(std::clamp(int(value)-32768,-32767,32767)));if(id==kVelocityCutoffParameter)value=uint16_t(int(value)-kVelocityCutoffCents);header[at]=value;header[at+1]=value>>8;
 }
 memset(header+36,0,4);const auto crc=crc32(header,kHeaderBytes);for(unsigned i=0;i<4;++i)header[36+i]=crc>>(8*i);Header checked;return decodeHeader(header,checked);
}
inline bool mutableSettingsByte(unsigned n){return (n>=36&&n<40)||(n>=44&&n<64)||n>=96;}
inline bool sameInstrumentHeader(const uint8_t* a,const uint8_t* b){if((a[44]^b[44])&1)return false;for(unsigned i=0;i<kHeaderBytes;++i)if(!mutableSettingsByte(i)&&a[i]!=b[i])return false;return true;}
inline bool settingsPath(const char* path){
 if(!strcmp(path,"/sampler/active.hbs"))return true;constexpr char prefix[]="/sampler/instruments/";if(strncmp(path,prefix,sizeof(prefix)-1))return false;const char* name=path+sizeof(prefix)-1;const char* slash=strchr(name,'/');if(!slash)return SamplerLibrary::sampleFile(name);
 const unsigned length=slash-name;if(length>SamplerLibrary::kNameBytes)return false;char folder[SamplerLibrary::kNameBytes+1]={};memcpy(folder,name,length);return SamplerLibrary::component(folder)&&SamplerLibrary::sampleFile(slash+1);
}
constexpr unsigned kSettingsJournalBytes=512,kSettingsBefore=164,kSettingsAfter=292,kSettingsCrc=420;
constexpr char kSettingsJournal[]="/sampler/settings-journal.tmp";
inline bool settingsJournal(const uint8_t* p){
 if(u32(p)!=0x4a534248||crc32(p,kSettingsCrc)!=u32(p+kSettingsCrc))return false;for(unsigned i=424;i<512;++i)if(p[i])return false;
 const char* path=reinterpret_cast<const char*>(p+4);unsigned length=0;while(length<160&&path[length])++length;if(length==160||!settingsPath(path))return false;for(unsigned i=length;i<160;++i)if(path[i])return false;
 Header before,after;return decodeHeader(p+kSettingsBefore,before)&&decodeHeader(p+kSettingsAfter,after)&&sameInstrumentHeader(p+kSettingsBefore,p+kSettingsAfter);
}
inline bool makeSettingsJournal(uint8_t* p,const char* path,const uint8_t* before,const uint8_t* after){
 if(strlen(path)>=160)return false;memset(p,0,512);p[0]='H';p[1]='B';p[2]='S';p[3]='J';memcpy(p+4,path,strlen(path));memcpy(p+kSettingsBefore,before,128);memcpy(p+kSettingsAfter,after,128);const auto crc=crc32(p,kSettingsCrc);for(unsigned i=0;i<4;++i)p[kSettingsCrc+i]=crc>>(8*i);return settingsJournal(p);
}
// Recover either complete header after interrupted power. Never change a file
// whose immutable identity differs from this stopped settings transaction.
template<class Disk> __attribute__((noinline)) bool recoverSettingsJournal(Disk& disk,int readMode,int editMode){
 uint8_t journal[512];auto log=disk.open(kSettingsJournal,readMode);if(!log)return false;if(log.size()!=512||log.read(journal,512)!=512||!settingsJournal(journal)){log.close();return disk.remove(kSettingsJournal);}log.close();
 const auto* before=journal+kSettingsBefore;const auto* after=journal+kSettingsAfter;auto file=disk.open(reinterpret_cast<const char*>(journal+4),editMode);uint8_t current[128];if(!file||file.size()!=u32(before+20)||file.read(current,128)!=128||!sameInstrumentHeader(before,current))return false;
 if(memcmp(current,before,128)&&memcmp(current,after,128)){
  Header valid;if(decodeHeader(current,valid))return false; // A different valid edit belongs to its author.
  if(!file.seek(0)||file.write(before,128)!=128)return false;file.flush();if(!file.seek(0)||file.read(current,128)!=128||memcmp(current,before,128))return false;
 }
 file.close();return disk.remove(kSettingsJournal);
}
template<class Disk> bool recoverSettings(Disk& disk,int readMode,int editMode){
 // Ordinary metadata reads must not reserve the journal's large stack frame
 // while SD waits refill the active synth. Only interrupted edits need it.
 return !disk.exists(kSettingsJournal)||recoverSettingsJournal(disk,readMode,editMode);
}
template<class Disk> bool writeSettings(Disk& disk,const char* path,const uint8_t* after,int readMode,int editMode,int createMode){
 if(!recoverSettings(disk,readMode,editMode))return false;auto file=disk.open(path,editMode);uint8_t before[128],journal[512];if(!file||file.read(before,128)!=128||file.size()!=u32(before+20)||!makeSettingsJournal(journal,path,before,after))return false;
 auto log=disk.open(kSettingsJournal,createMode);if(!log)return false;if(log.write(journal,512)!=512){log.close();disk.remove(kSettingsJournal);return false;}log.flush();log.close();
 uint8_t logCheck[512];auto readback=disk.open(kSettingsJournal,readMode);const bool logged=readback&&readback.read(logCheck,512)==512&&!memcmp(logCheck,journal,512);readback.close();if(!logged){disk.remove(kSettingsJournal);return false;}
 const bool wrote=file.seek(0)&&file.write(after,128)==128;file.flush();uint8_t check[128];const bool verified=wrote&&file.seek(0)&&file.read(check,128)==128&&!memcmp(check,after,128);file.close();
 if(!verified){recoverSettings(disk,readMode,editMode);return false;}return disk.remove(kSettingsJournal);
}
}

#pragma once
#include "protocol.h"
#include <stdio.h>
#include <string.h>
// Bounded disk index: only one engine directory and one 32-sound folder are
// resident on main. Slots encode engine/folder/row; library size costs no heap.
namespace PresetCatalog {
constexpr unsigned kRows=32,kFolders=32,kPerEngine=kRows*kFolders,kEngines=4,kCapacity=kPerEngine*kEngines;
// Sound-file header version, shared by main's writer and audio's SD verifier.
constexpr uint32_t kSoundVersion=8;  // Sections (src/app/sound_file.h).
// TEMPORARY: 7 is the raw structures before them, read by legacy_sounds.h on main.
constexpr bool readable(uint32_t version){return version==kSoundVersion||version==7;}
struct SoundHeader {uint32_t magic=0x48535031,version=kSoundVersion,metadata=0,frames=0,crc=0;};
// Groups 1 and 2 held the retired Juno and DX7 sounds. They stay empty so
// every Physical and Wavetable slot keeps its address; engine() reports 0 there.
constexpr bool validEngine(unsigned engine){return engine==2||engine==7;}
constexpr unsigned group(unsigned engine){return engine==7?3:0;}
constexpr unsigned engine(unsigned id){return id/kPerEngine==3?7:id/kPerEngine==0?2:0;}
constexpr unsigned folder(unsigned id){return id/kRows%kFolders;}
constexpr unsigned base(unsigned id){return id/kRows*kRows;}
struct Label {uint32_t magic=0x48504c31,crc=0;uint8_t engine=2,favorite=0;uint16_t reserved=0;char name[76]={},folder[40]={};};
struct Identity {
 uint32_t words[4]={};
 explicit operator bool()const{return words[0]||words[1]||words[2]||words[3];}
 bool operator==(const Identity& other)const{return memcmp(words,other.words,sizeof(words))==0;}
 bool operator!=(const Identity& other)const{return !(*this==other);}
};
struct IdentityRecord {Identity id;uint32_t crc=0;};
static_assert(sizeof(IdentityRecord)==20,"Preset identity disk layout");
// Version 1 adds a checksummed identity after the existing 128-byte label.
// Keep the label size and name layout used by Sync and the library browser.
constexpr uint16_t kIdentityVersion=1;
constexpr unsigned prefixSize(const Label& label){return sizeof(Label)+(label.reserved?sizeof(IdentityRecord):0);}
inline IdentityRecord record(Identity id){return {id,AudioUpdateProtocol::crc32(&id,sizeof(id))};}
inline bool valid(const IdentityRecord& r){return r.id&&r.crc==record(r.id).crc;}
// Legacy files have no persisted identity. Bind a reference to their original
// slot and checked label/payload fingerprints until a rewrite embeds that ID.
inline Identity legacyIdentity(unsigned slot,const Label& label,uint32_t payloadCrc,unsigned frames){
 return {{0x48500000u|slot,label.crc,payloadCrc,frames}};
}
struct Name {char name[76]={};uint8_t engine=2,favorite=0;};
static_assert(sizeof(Name)==78,"Compact name wire size");
struct Folder {uint32_t mask=0;char name[40]={};uint32_t crc=0;};
struct Directory {Folder folders[kFolders];};
static_assert(sizeof(Label)==128&&sizeof(Folder)==48&&sizeof(Directory)==1536,"Catalog disk layout");
inline void seal(Label& p){p.magic=Label{}.magic;p.name[75]=p.folder[39]=0;p.crc=AudioUpdateProtocol::crc32(reinterpret_cast<const uint8_t*>(&p)+8,sizeof(p)-8);}
inline bool valid(const Label& p){return p.magic==Label{}.magic&&p.reserved<=kIdentityVersion&&validEngine(p.engine)&&p.favorite<=1&&!p.name[75]&&!p.folder[39]&&p.crc==AudioUpdateProtocol::crc32(reinterpret_cast<const uint8_t*>(&p)+8,sizeof(p)-8);}
template<class File> bool readLabel(File& file,unsigned slot,Label& label,Identity& id){
 if(!file||file.read(reinterpret_cast<uint8_t*>(&label),sizeof(label))!=sizeof(label)||
    !valid(label)||group(label.engine)!=slot/kPerEngine)return false;
 id={};
 if(!label.reserved)return true;
 IdentityRecord entry;
 if(file.read(reinterpret_cast<uint8_t*>(&entry),sizeof(entry))!=sizeof(entry)||!valid(entry))return false;
 id=entry.id;return true;
}
struct SoundPrefix {Label label;IdentityRecord identity;SoundHeader sound;};
static_assert(offsetof(SoundPrefix,sound)==sizeof(Label)+sizeof(IdentityRecord),"Preset file prefix layout");
template<class Read> bool readPrefix(Read read,unsigned size,unsigned slot,SoundPrefix& prefix){
 auto* bytes=reinterpret_cast<uint8_t*>(&prefix);
 if(size<sizeof(prefix)||!read(0,bytes,sizeof(prefix)))return false;
 if(!valid(prefix.label)||group(prefix.label.engine)!=slot/kPerEngine)return false;
 const unsigned offset=prefixSize(prefix.label);
 if(!prefix.label.reserved)memcpy(&prefix.sound,bytes+offset,sizeof(SoundHeader));
 const auto& sound=prefix.sound;
 if(sound.magic!=SoundHeader{}.magic||!readable(sound.version)||
    uint64_t(offset)+sizeof(SoundHeader)+sound.metadata+uint64_t(sound.frames)*2!=size)return false;
 if(prefix.label.reserved)return valid(prefix.identity);
 prefix.identity=record(legacyIdentity(slot,prefix.label,sound.crc,sound.frames));
 return true;
}
inline bool valid(const Folder& f){return !f.mask?f.name[0]==0&&f.crc==0:!f.name[39]&&f.crc==AudioUpdateProtocol::crc32(&f,44);}
inline void seal(Folder& f){if(!f.mask){f={};return;}f.name[39]=0;f.crc=AudioUpdateProtocol::crc32(&f,44);}
// Disk supplies open/exists/remove/rename plus sound/index/journal paths. The
// same transactional index implementation is exercised on main flash and SD.
template<class Disk> bool load(Disk& disk,unsigned group,Directory& dir){
 if(group>=kEngines)return false;char path[40],tmp[40],bak[40];disk.index(group,path,tmp,bak);
 if(!disk.exists(path)&&disk.exists(bak)&&!disk.rename(bak,path))return false;
 dir={};if(!disk.exists(path))return true;auto f=disk.open(path,"r");
 if(!f||f.size()!=sizeof(dir)||f.read(reinterpret_cast<uint8_t*>(&dir),sizeof(dir))!=sizeof(dir))return false;
 for(const auto& row:dir.folders)if(!valid(row))return false;return true;
}
template<class Disk> bool save(Disk& disk,unsigned group,const Directory& dir){
 char path[40],tmp[40],bak[40];disk.index(group,path,tmp,bak);disk.remove(tmp);auto f=disk.open(tmp,"w");if(!f)return false;
 const auto* bytes=reinterpret_cast<const uint8_t*>(&dir);for(unsigned at=0;at<sizeof(dir);at+=256)if(f.write(bytes+at,256)!=256){f.close();return false;}f.close();
 disk.remove(bak);const bool prior=disk.exists(path);if(prior&&!disk.rename(path,bak))return false;
 if(!disk.rename(tmp,path)){if(prior)disk.rename(bak,path);return false;}disk.remove(bak);return true;
}
struct IdentityPage {Identity ids[kRows];uint32_t crc=0;};
// Scratch belongs to the single catalog owner on each processor. An SD wait
// can refill audio on the same stack.
inline IdentityPage identities;
template<class Disk> void identityPaths(Disk& disk,unsigned slot,char* path,char* tmp,char* bak){
 const unsigned page=base(slot)/kRows;
 const char* root=disk.identityRoot();
 snprintf(path,40,"%s/preset-id-%u.idx",root,page);snprintf(tmp,40,"%s/preset-id-%u.tmp",root,page);snprintf(bak,40,"%s/preset-id-%u.bak",root,page);
}
template<class Disk> bool loadIdentities(Disk& disk,const char* path,const char* bak){
 if(!disk.exists(path)&&disk.exists(bak)&&!disk.rename(bak,path))return false;
 if(!disk.exists(path)){identities={};return true;}
 auto f=disk.open(path,"r");
 return f&&f.size()==sizeof(identities)&&f.read(reinterpret_cast<uint8_t*>(&identities),sizeof(identities))==sizeof(identities)&&
        identities.crc==AudioUpdateProtocol::crc32(identities.ids,sizeof(identities.ids));
}
template<class Disk> [[gnu::noinline]] bool readSlotIdentity(Disk& disk,unsigned slot,Identity& id){
 char path[Disk::kSoundPath],tmp[Disk::kSoundPath],bak[Disk::kSoundPath];disk.sound(slot,path,tmp,bak);
 auto file=disk.open(path,"r");Label label;
 return readLabel(file,slot,label,id);
}
template<class Disk> bool updateIdentity(Disk& disk,unsigned slot,Identity id,uint32_t mask){
 char path[40],tmp[40],bak[40];identityPaths(disk,slot,path,tmp,bak);
 const bool loaded=loadIdentities(disk,path,bak);
 auto& current=identities.ids[slot%kRows];
 if(loaded&&current==id)return true;
 if(!loaded){
  // The checked sound files are authoritative. A damaged derived index
  // must not strand the catalog journal or the rest of the medium.
  identities={};
  mask&=~(uint32_t(1)<<(slot%kRows));
  while(mask){
   const unsigned row=__builtin_ctz(mask);
   readSlotIdentity(disk,base(slot)+row,identities.ids[row]);
   mask&=mask-1;
  }
 }
 current=id;
 identities.crc=AudioUpdateProtocol::crc32(identities.ids,sizeof(identities.ids));
 disk.remove(tmp);auto f=disk.open(tmp,"w");
 const auto* bytes=reinterpret_cast<const uint8_t*>(&identities);
 const bool written=f&&f.write(bytes,sizeof(identities))==sizeof(identities);
 f.close();if(!written)return false;
 disk.remove(bak);const bool prior=disk.exists(path);
 if(prior&&!disk.rename(path,bak))return false;
 if(!disk.rename(tmp,path)){if(prior)disk.rename(bak,path);return false;}
 disk.remove(bak);return true;
}
// One folder per caller slice, with final verification against the sound file.
template<class Disk> unsigned findIdentity(Disk& disk,unsigned first,uint32_t mask,const Identity& id){
 char path[40],tmp[40],bak[40];identityPaths(disk,first,path,tmp,bak);
 if(id&&mask&&loadIdentities(disk,path,bak))
  for(unsigned row=0;row<kRows;++row)if((mask&(uint32_t(1)<<row))&&identities.ids[row]==id)return first+row;
 return kCapacity;
}
struct Journal {uint32_t id=0,crc=0;};
template<class Disk> bool begin(Disk& disk,unsigned id){
 if(id>=kCapacity||!disk.ensure(id))return false;Journal j;j.id=id;j.crc=AudioUpdateProtocol::crc32(&j,4);char path[40],tmp[40];disk.journal(path,tmp);disk.remove(tmp);auto f=disk.open(tmp,"w");const bool ok=f&&f.write(reinterpret_cast<const uint8_t*>(&j),sizeof(j))==sizeof(j);f.close();return ok&&disk.rename(tmp,path);
}
template<class Disk> bool publish(Disk& disk,unsigned id,Directory& dir){
 if(id>=kCapacity||!load(disk,id/kPerEngine,dir))return false;
 char path[Disk::kSoundPath],tmp[Disk::kSoundPath],bak[Disk::kSoundPath];disk.sound(id,path,tmp,bak);
 if(!disk.exists(path)&&disk.exists(bak)&&(!path[0]||!disk.rename(bak,path)))return false;
 auto& row=dir.folders[folder(id)];const uint32_t bit=uint32_t(1)<<(id%kRows);
 Identity identity;
 if(disk.exists(path)){Label label;auto f=disk.open(path,"r");if(!readLabel(f,id,label,identity))return false;
  if(row.mask&&strcmp(row.name,label.folder))return false;memcpy(row.name,label.folder,sizeof(row.name));row.mask|=bit;
 }else row.mask&=~bit;
 seal(row);if(!updateIdentity(disk,id,identity,row.mask)||!save(disk,id/kPerEngine,dir))return false;
 if(disk.exists(bak)&&!disk.remove(bak))return false;disk.journal(path,tmp);disk.remove(path);return true;
}
template<class Disk> bool recover(Disk& disk,Directory& dir){
 char path[40],tmp[40];disk.journal(path,tmp);if(!disk.exists(path))return true;Journal j;auto f=disk.open(path,"r");if(!f||f.size()!=sizeof(j)||f.read(reinterpret_cast<uint8_t*>(&j),sizeof(j))!=sizeof(j)||j.id>=kCapacity||j.crc!=AudioUpdateProtocol::crc32(&j,4))return false;f.close();return publish(disk,j.id,dir);
}
inline int findFolder(const Directory& dir,const char* name){int empty=-1;for(unsigned i=0;i<kFolders;++i){const auto& f=dir.folders[i];if(f.mask&&!strcmp(f.name,name))return i;if(!f.mask&&empty<0)empty=i;}return empty;}
inline int vacant(uint32_t mask){for(unsigned i=0;i<kRows;++i)if(!(mask&(uint32_t(1)<<i)))return i;return -1;}
}

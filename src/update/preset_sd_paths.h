#pragma once
#include "preset_catalog.h"

// The decimal prefixes are stable slot addresses. The text makes the card
// legible in a file browser, and does not have to be parsed to recall a sound.
namespace PresetSdPaths {
constexpr unsigned kPathBytes=144,kComponentBytes=65;
constexpr unsigned kScanLimit=128; // Leave room for files a desktop adds to FAT directories.
inline void component(char* out,unsigned limit,const char* name,const char* fallback){
 unsigned n=0;
 for(;n<limit&&name[n];++n){
  const unsigned c=uint8_t(name[n]);
  out[n]=c<32||c>126||strchr("/\\:*?\"<>|",c)?'_':char(c);
 }
 while(n&&(out[n-1]==' '||out[n-1]=='.'))--n;
 if(n)out[n]=0;
 else strcpy(out,fallback);
}
// Groups 1-2 hold no sounds. Cards written before December 2026 used the second
// names; renameFolders() moves them, and a card it cannot write stays readable.
constexpr const char* kFolders[][2]={{"/presets/SkyBow","/presets/Physical Strings"},{"/presets/Retired",nullptr},
 {"/presets/Retired",nullptr},{"/presets/LunaWave","/presets/Wavetable"}};
template<class SD> const char* groupPath(SD& sd,unsigned id){
 const auto& names=kFolders[id/PresetCatalog::kPerEngine];
 return names[1]&&!sd.exists(names[0])&&sd.exists(names[1])?names[1]:names[0];
}
template<class SD> bool hasEntries(SD& sd,const char* path){
 auto dir=sd.open(path);
 return dir&&dir.isDirectory()&&dir.openNextFile();
}
// Gives an earlier card the current folder names. The card's rename is not
// atomic: power lost inside it can leave the new name as an empty folder, or on
// exFAT an empty file, beside the untouched old folder. Only those leftovers are
// removed. Two folders that both hold something are left as they are.
// Returns false when a folder still needs its new name.
template<class SD> bool renameFolders(SD& sd){
 bool done=true;
 for(const auto& names:kFolders){
  if(!names[1]||!hasEntries(sd,names[1])||hasEntries(sd,names[0]))continue;
  if(sd.exists(names[0])){
   bool folder,empty;
   {auto entry=sd.open(names[0]);folder=entry.isDirectory();empty=folder||(entry&&!entry.size());}
   if(!empty||!(folder?sd.rmdir(names[0]):sd.remove(names[0]))){done=false;continue;}
  }
  if(!sd.rename(names[1],names[0]))done=false;
 }
 return done;
}
inline bool matches(const char* name,unsigned index){
 return name[0]=='0'+index/10&&name[1]=='0'+index%10&&name[2]==' '&&name[3]=='-'&&name[4]==' '&&name[5];
}
inline bool isSound(const char* name){
 const unsigned n=strlen(name);return n>4&&!strcmp(name+n-4,".hbp");
}
template<class SD> class Resolver {
 public:
 explicit Resolver(SD& card):sd(card){}
 void invalidate(){cached=PresetCatalog::kCapacity;}
 bool lookup(unsigned id,char* out){
  if(!folder(id))return false;
  auto dir=sd.open(parent);
  if(!dir||!dir.isDirectory())return false;
  for(unsigned n=0;n<kScanLimit;++n){
   auto file=dir.openNextFile();
   if(!file)break;
   if(!file.isDirectory()&&matches(file.name(),id%PresetCatalog::kRows)&&isSound(file.name())){
    snprintf(out,kPathBytes,"%s/%s",parent,file.name());return true;
   }
  }
  return false;
 }
 bool target(unsigned id,const PresetCatalog::Label& label,char* out,bool create){
  char dir[kPathBytes],text[kComponentBytes];
  const char* group=groupPath(sd,id);
  component(text,sizeof(label.folder)-1,label.folder[0]=='/'&&!label.folder[1]?"":label.folder,"Root");
  snprintf(dir,sizeof(dir),"%s/%02u - %s",group,PresetCatalog::folder(id),text);
  bool exists=folder(id);
  if(create){
   if(!sd.exists(group)&&!sd.mkdir(group))return false;
   // A recycled directory ID can still have an empty directory after a reset.
   if(exists&&strcmp(parent,dir)&&sd.rmdir(parent)){invalidate();exists=false;}
   if(!exists){
    if(!sd.exists(dir)&&!sd.mkdir(dir))return false;
    strcpy(parent,dir);cached=PresetCatalog::base(id);exists=true;
   }
  }
  if(!exists)return false;
  component(text,kComponentBytes-10,label.name,"Preset");
  return snprintf(out,kPathBytes,"%s/%02u - %s.hbp",parent,id%PresetCatalog::kRows,text)<int(kPathBytes);
 }
 void removeEmptyFolder(unsigned id){
  if(folder(id)&&sd.rmdir(parent))invalidate();
 }
 private:
 SD& sd;
 unsigned cached=PresetCatalog::kCapacity;
 char parent[kPathBytes]={};
 bool folder(unsigned id){
  const unsigned base=PresetCatalog::base(id);
  if(cached==base&&sd.exists(parent))return true;
  const char* group=groupPath(sd,id);
  auto dir=sd.open(group);
  if(!dir||!dir.isDirectory())return false;
  for(unsigned n=0;n<kScanLimit;++n){
   auto entry=dir.openNextFile();
   if(!entry)break;
   if(entry.isDirectory()&&matches(entry.name(),PresetCatalog::folder(id))){
    snprintf(parent,sizeof(parent),"%s/%s",group,entry.name());cached=base;return true;
   }
  }
  return false;
 }
};

template<class SD> class CatalogDisk {
 public:
 static constexpr unsigned kSoundPath=kPathBytes;
 CatalogDisk(SD& card,int read,int write):sd(card),resolver(card),readMode(read),writeMode(write){}
 auto open(const char* path,const char* mode){return sd.open(path,*mode=='r'?readMode:writeMode);}
 bool exists(const char* path){return *path&&sd.exists(path);}
 bool remove(const char* path){return sd.remove(path);}
 bool rename(const char* from,const char* to){return sd.rename(from,to);}
 bool ensure(unsigned){return sd.exists("/presets")||sd.mkdir("/presets");}
 void invalidate(){resolver.invalidate();foldersNamed=false;}
 // Once per mounted card, from the probe that precedes every preset job.
 [[gnu::noinline]] void nameFolders(){
  if(!foldersNamed){resolver.invalidate();foldersNamed=renameFolders(sd);}
 }
 const char* identityRoot()const{return "/presets";}
 void index(unsigned group,char* path,char* tmp,char* bak){
  snprintf(path,40,"/presets/catalog-%u.idx",group);
  snprintf(tmp,40,"/presets/catalog-%u.tmp",group);
  snprintf(bak,40,"/presets/catalog-%u.bak",group);
 }
 void journal(char* path,char* tmp){
  strcpy(path,"/presets/catalog.journal");strcpy(tmp,"/presets/catalog.intent");
 }
 void temp(unsigned id,char* out){snprintf(out,kSoundPath,"/presets/.slot-%04u.tmp",id);}
 void sound(unsigned id,char* path,char* tmp,char* bak){
  temp(id,tmp);snprintf(bak,kSoundPath,"/presets/.slot-%04u.bak",id);
  if(resolver.lookup(id,path))return;
  path[0]=0;
  PresetCatalog::Label label;
  if(sd.exists(bak)&&readLabel(bak,id,label))resolver.target(id,label,path,false);
 }
 bool promote(unsigned id,PresetCatalog::Directory& dir){
  // Publication can refill the playing engine during an SD wait. Keep these
  // paths with the single storage owner, outside the audio core's 8 KiB stack.
  auto& path=publication.path;auto& tmp=publication.tmp;
  auto& bak=publication.bak;auto& target=publication.target;
  sound(id,path,tmp,bak);
  PresetCatalog::Label label;
  if(!readLabel(tmp,id,label)||!PresetCatalog::load(*this,id/PresetCatalog::kPerEngine,dir))return false;
  const auto& folder=dir.folders[PresetCatalog::folder(id)];
  if((folder.mask&&strcmp(folder.name,label.folder))||!resolver.target(id,label,target,true))return false;
  if(sd.exists(bak)&&!sd.remove(bak))return false;
  const bool replacing=exists(path);
  if(replacing&&!sd.rename(path,bak))return false;
  if(!sd.rename(tmp,target)){
   if(replacing)sd.rename(bak,path);
   return false;
  }
  return PresetCatalog::publish(*this,id,dir);
 }
 bool discard(unsigned id,PresetCatalog::Directory& dir){
  auto& path=publication.path;auto& tmp=publication.tmp;auto& bak=publication.bak;
  sound(id,path,tmp,bak);
  if(!PresetCatalog::begin(*this,id)||(sd.exists(bak)&&!sd.remove(bak))||
     (exists(path)&&!sd.remove(path))||!PresetCatalog::publish(*this,id,dir))return false;
  resolver.removeEmptyFolder(id);
  return true;
 }
 private:
 SD& sd;
 Resolver<SD> resolver;
 int readMode,writeMode;
 bool foldersNamed=false;
 struct PublicationPaths {char path[kSoundPath],tmp[kSoundPath],bak[kSoundPath],target[kSoundPath];} publication;
 bool readLabel(const char* path,unsigned id,PresetCatalog::Label& label){
  auto file=sd.open(path,readMode);
  PresetCatalog::Identity identity;
  return PresetCatalog::readLabel(file,id,label,identity);
 }
};
}

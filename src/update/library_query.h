#pragma once
#include "preset_catalog.h"
#include "../sampler/library.h"

// CatalogRequest IDs after the existing four-entry sampler pages. Every reply
// fits the same ticketed 144-byte transfer. These IDs do not change disk slots.
namespace LibraryQuery {
constexpr unsigned kMasks=SamplerLibrary::kDirectory+SamplerLibrary::kSlots;
constexpr unsigned kFoldersPerPage=16,kPagesPerGroup=PresetCatalog::kFolders/kFoldersPerPage;
constexpr unsigned kNames=kMasks+PresetCatalog::kEngines*kPagesPerGroup;
constexpr unsigned kSamplerFolders=kNames+PresetCatalog::kCapacity;
constexpr unsigned kSamplerMasks=kSamplerFolders+1;
constexpr unsigned kFolderNames=kSamplerMasks+SamplerLibrary::kFolders;
constexpr unsigned kEnd=kFolderNames+PresetCatalog::kEngines*PresetCatalog::kFolders;
static_assert(kEnd<SamplerLibrary::kFlashSource,"Flash sampler IDs must not overlap native catalog queries");
constexpr unsigned kBytes=4*SamplerLibrary::kWireBytes;
constexpr bool valid(unsigned id){return id<kEnd&&(id>=kMasks||id%4==0);}
constexpr bool nativeId(unsigned id){return (id>=kMasks&&id<kSamplerFolders)||(id>=kFolderNames&&id<kEnd);}
// A preset's name page also carries its library identity (from the record after
// its label), so a browser row can be stored by identity without loading it.
// Empty for a sound saved before identities.
struct Name {char text[22]={};uint8_t engine=0;PresetCatalog::Identity id={};};
static_assert(sizeof(Name)<=kBytes,"A name page fits one catalog reply");
struct FolderSummary {uint32_t mask=0,key=0;};
inline uint32_t folderKey(const char* name){
 if(!name[0]||(name[0]=='/'&&!name[1]))return 0;
 const uint32_t key=AudioUpdateProtocol::crc32(name,strlen(name));return key?key:1;
}
static_assert(kFoldersPerPage*sizeof(FolderSummary)<=kBytes&&5+SamplerLibrary::kFolders*sizeof(uint32_t)<=kBytes,"Catalog reply size");
template<class Disk,class Visit> bool folders(Disk& disk,unsigned group,unsigned first,unsigned count,Visit visit){
 char path[40],tmp[40],bak[40];disk.index(group,path,tmp,bak);
 if(!disk.exists(path)){if(!disk.exists(bak))return true;memcpy(path,bak,strlen(bak)+1);}
 auto file=disk.open(path,"r");if(!file||file.size()!=sizeof(PresetCatalog::Directory)||!file.seek(first*sizeof(PresetCatalog::Folder)))return false;
 for(unsigned i=0;i<count;++i){
  PresetCatalog::Folder folder;
  if(file.read(reinterpret_cast<uint8_t*>(&folder),sizeof(folder))!=sizeof(folder)||!PresetCatalog::valid(folder))return false;
  visit(i,folder);
 }
 return true;
}
template<class Disk> bool name(Disk& disk,unsigned slot,uint8_t* out){
 char path[Disk::kSoundPath],tmp[Disk::kSoundPath],bak[Disk::kSoundPath];disk.sound(slot,path,tmp,bak);
 if(!path[0])return false;
 auto file=disk.open(path,"r");PresetCatalog::Label label;
 if(!file||file.read(reinterpret_cast<uint8_t*>(&label),sizeof(label))!=sizeof(label)||
    !PresetCatalog::valid(label)||PresetCatalog::group(label.engine)!=slot/PresetCatalog::kPerEngine)return false;
 Name value;memcpy(value.text,label.name,sizeof(value.text)-1);value.engine=label.engine;
 PresetCatalog::IdentityRecord record;
 if(label.reserved&&file.read(reinterpret_cast<uint8_t*>(&record),sizeof(record))==sizeof(record)&&PresetCatalog::valid(record))value.id=record.id;
 memcpy(out,&value,sizeof(value));return true;
}
template<class Disk> bool native(Disk& disk,unsigned id,uint8_t* out){
 memset(out,0,kBytes);
 if(id>=kMasks&&id<kNames){
  const unsigned page=id-kMasks;
  return folders(disk,page/kPagesPerGroup,page%kPagesPerGroup*kFoldersPerPage,kFoldersPerPage,[&](unsigned i,const auto& folder){
   const FolderSummary row{folder.mask,folderKey(folder.name)};memcpy(out+i*sizeof(row),&row,sizeof(row));
  });
 }
 if(id>=kFolderNames&&id<kEnd){
  const unsigned folder=id-kFolderNames;
  return folders(disk,folder/PresetCatalog::kFolders,folder%PresetCatalog::kFolders,1,[&](unsigned,const auto& row){
   memcpy(out,row.name,sizeof(row.name));
  });
 }
 return id>=kNames&&id<kSamplerFolders&&name(disk,id-kNames,out);
}
}

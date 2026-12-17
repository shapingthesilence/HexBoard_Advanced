#pragma once
#include "audio_update.h"
#include "synth_output.h"
#include "../update/library_query.h"
#include <memory>
#include <new>
#include <algorithm>

// A rolling name cache and a compact directory cover both media. Folder IDs
// stay stable while pages arrive. Sampler folders are scanned only when opened.
namespace PresetBrowser {
using SynthOutput::SoundChoice;
using LibraryQuery::Name;
constexpr unsigned kNativeGroups=2*PresetCatalog::kEngines,kGroups=kNativeGroups+1;
constexpr unsigned kNoFolder=kGroups*PresetCatalog::kFolders;
constexpr unsigned kNameCache=20;
struct Row {
 SoundChoice sound;
 uint16_t folder=kNoFolder;
 explicit operator bool()const{return sound||folder!=kNoFolder;}
 bool operator==(Row other)const{return sound==other.sound&&folder==other.folder;}
};
enum class View : uint8_t { Root, All, Folder };
class Index {
 public:
 explicit Index(bool released=false):keys(new(std::nothrow) FolderKeys),releasedOnly(released){}
 bool allocated()const{return bool(keys);}
 void root(){view=View::Root;viewFolder=kNoFolder;settled=false;countRows();}
 void all(){view=View::All;viewFolder=kNoFolder;settled=false;countRows();}
 void open(unsigned folder){view=View::Folder;viewFolder=folder;settled=false;countRows();}
 unsigned count()const{return total;}
 bool ready()const{return directoryReady()&&nextSamplerFolder()==PresetCatalog::kFolders;}
 Row at(unsigned row)const{
  Row result;
  visitRows([&](unsigned group,unsigned folder,uint32_t mask,bool heading){
   const unsigned count=heading?1:__builtin_popcount(mask);
   if(row>=count){row-=count;return true;}
   if(heading){result.folder=group*PresetCatalog::kFolders+folder;return false;}
   while(row--)mask&=mask-1;
   const unsigned bit=__builtin_ctz(mask),slot=folder*PresetCatalog::kRows+bit;
   result.sound=group==kNativeGroups?SoundChoice{uint16_t(folder==PresetCatalog::kFolders?bit:slot+SamplerLibrary::kFirstStored),3}:
     SoundChoice{uint16_t(group%PresetCatalog::kEngines*PresetCatalog::kPerEngine+slot),uint8_t(group<PresetCatalog::kEngines?1:2)};
   return false;
  });
  return result;
 }
 Name name(Row row)const{
  if(row.sound.medium==3&&row.sound.slot==0)return Name{"Saved sampler patch",6};
  for(const auto& item:names)if(item.row==row)return item.name;
  return {};
 }
 Name title()const{return viewFolder==kNoFolder?Name{}:name({{},viewFolder});}
 void service(unsigned focus,unsigned first,unsigned visible){
  const bool moved=focus!=lastFocus||first!=lastFirst||visible!=lastVisible;
  if(focus<total&&lastFocus<total&&focus!=lastFocus)forward=focus>lastFocus;
  lastFocus=focus;lastFirst=first;lastVisible=visible;
  if(query==LibraryQuery::kEnd&&settled&&!moved)return;
  if(query==LibraryQuery::kEnd){
   const auto wanted=window(focus,first,visible);
   for(unsigned i=0;i<wanted.count;++i)
    if(!name(wanted.rows[i]).text[0]){requestName(wanted.rows[i]);break;}
   if(query==LibraryQuery::kEnd&&!ready())requestIndex();
   settled=query==LibraryQuery::kEnd;
  }
  if(query==LibraryQuery::kEnd)return;
  uint8_t bytes[LibraryQuery::kBytes]={};
  bool complete=true;
  const bool ok=flash?SynthOutput::readFlashPresetCatalog(query,bytes):AudioUpdate::libraryCatalog(query,bytes,complete);
  if(ok&&!complete)return;
  if(queryRow)acceptName(ok,bytes,window(focus,first,visible));
  else {acceptIndex(ok,bytes);countRows();}
  query=LibraryQuery::kEnd;queryRow={};
 }
 private:
 struct Cached {Row row;Name name;};
 struct Window {
  Row rows[kNameCache];unsigned count=0;
  bool contains(Row row)const{
   for(unsigned i=0;i<count;++i)if(rows[i]==row)return true;
   return false;
  }
  void add(Row row){if(row&&count<kNameCache&&!contains(row))rows[count++]=row;}
 };
 struct FolderKeys {uint32_t values[kGroups][PresetCatalog::kFolders]={};};
 std::unique_ptr<FolderKeys> keys;
 uint32_t masks[kGroups][PresetCatalog::kFolders]={};
 uint32_t headings[kGroups]={},samplerFolders=0,samplerRead=0;
 Cached names[kNameCache];
 unsigned scan=0,total=0,nextName=0,query=LibraryQuery::kEnd;
 uint16_t viewFolder=kNoFolder;
 View view=View::Root;
 bool savedSampler=false,flash=false,forward=true,settled=false;
 unsigned lastFocus=~0u,lastFirst=~0u,lastVisible=0;
 Row queryRow;
 static constexpr unsigned kNativePages=kNativeGroups*LibraryQuery::kPagesPerGroup;
 bool directoryReady()const{return scan>kNativePages;}
 uint32_t key(unsigned folder)const{return keys->values[folder/PresetCatalog::kFolders][folder%PresetCatalog::kFolders];}
 unsigned nextSamplerFolder()const{
  if(view==View::Root||!directoryReady())return PresetCatalog::kFolders;
  uint32_t remaining=samplerFolders&~samplerRead;
  while(remaining){
   const unsigned f=__builtin_ctz(remaining);remaining&=remaining-1;
   if(view==View::All||keys->values[kNativeGroups][f]==key(viewFolder))return f;
  }
  return PresetCatalog::kFolders;
 }
 bool releasedOnly=false;
 bool showGroup(unsigned group)const{
  return !releasedOnly||group==kNativeGroups||
    MusicalSpi::knownInstrument(PresetCatalog::engine(group%PresetCatalog::kEngines*PresetCatalog::kPerEngine));
 }
 template<class Visit> void visitRows(Visit visit)const{
  const uint32_t filter=view==View::Folder?key(viewFolder):0;
  const unsigned samplerLimit=nextSamplerFolder();
  for(unsigned group=0;group<kGroups;++group){
   if(!showGroup(group))continue;
   // The saved sampler patch has no physical folder.
   if(group==kNativeGroups&&directoryReady()&&view!=View::Folder&&savedSampler&&
      !visit(group,PresetCatalog::kFolders,1,false))return;
   for(unsigned f=0;f<PresetCatalog::kFolders;++f){
    const uint32_t mask=masks[group][f],name=keys->values[group][f];
    if(view==View::Root&&name){
     if((headings[group]&(uint32_t(1)<<f))&&!visit(group,f,0,true))return;
    }else if(mask&&(view!=View::Folder||name==filter)){
     if(group==kNativeGroups&&view==View::All&&f>=samplerLimit)return;
     if(!visit(group,f,mask,false))return;
    }
   }
  }
 }
 void countRows(){
  total=0;
  visitRows([&](unsigned,unsigned,uint32_t mask,bool heading){total+=heading?1:__builtin_popcount(mask);return true;});
 }
 void addHeading(unsigned group,unsigned folder,uint32_t name){
  if(!name)return;
  for(unsigned g=0;g<=group;++g){
   uint32_t prior=headings[g];
   while(prior){const unsigned f=__builtin_ctz(prior);prior&=prior-1;if(keys->values[g][f]==name)return;}
  }
  headings[group]|=uint32_t(1)<<folder;
 }
 Window window(unsigned focus,unsigned first,unsigned visible)const{
  Window result;
  result.add({{},viewFolder});
  if(focus<total)result.add(at(focus));
  const unsigned end=std::min(total,first+visible);
  for(unsigned row=first;row<end;++row)result.add(at(row));
  // Six or seven rows ahead cover 270-315 ms at the 45 ms repeat rate.
  // Keep three behind for an immediate reversal.
  const unsigned behind=forward?3:7;
  const unsigned begin=first>behind?first-behind:0;
  const unsigned limit=std::min(total,begin+kNameCache-(viewFolder!=kNoFolder));
  if(forward){
   for(unsigned row=end;row<limit;++row)result.add(at(row));
   for(unsigned row=first;row>begin;)result.add(at(--row));
  }else{
   for(unsigned row=first;row>begin;)result.add(at(--row));
   for(unsigned row=end;row<limit;++row)result.add(at(row));
  }
  return result;
 }
 void cache(Row row,Name value,const Window& wanted){
  if(!wanted.contains(row))return; // A completed page may belong to an old viewport.
  for(auto& item:names)if(item.row==row){item.name=value;return;}
  for(unsigned i=0;i<kNameCache;++i){
   const unsigned index=(nextName+i)%kNameCache;
   if(!names[index].row||!wanted.contains(names[index].row)){
    names[index]={row,value};nextName=(index+1)%kNameCache;return;
   }
  }
 }
 void requestName(Row row){
  queryRow=row;
  if(row.sound){
   flash=row.sound.medium==1;
   query=row.sound.medium==3?(row.sound.slot-2)/4*4:LibraryQuery::kNames+row.sound.slot;
   return;
  }
  const unsigned group=row.folder/PresetCatalog::kFolders,folder=row.folder%PresetCatalog::kFolders;
  flash=group<PresetCatalog::kEngines;
  query=group==kNativeGroups?SamplerLibrary::kDirectory+folder/4*4:
    LibraryQuery::kFolderNames+group%PresetCatalog::kEngines*PresetCatalog::kFolders+folder;
 }
 void acceptName(bool ok,const uint8_t* bytes,const Window& wanted){
  if(queryRow.sound.medium==3&&ok){
   for(unsigned i=0;i<4;++i){
    const Row row{{uint16_t(query+i+2),3}};
    if(name(row).text[0])continue;
    SamplerLibrary::Entry entry;Name value{"Unavailable",6};
    if(SamplerLibrary::decodeEntry(bytes+i*SamplerLibrary::kWireBytes,entry)&&entry.bytes)memcpy(value.text,entry.name,sizeof(value.text)-1);
    cache(row,value,wanted);
   }
   return;
  }
  Name value;
  if(ok){
   if(queryRow.sound)memcpy(&value,bytes,sizeof(value));
   else{
    const unsigned offset=query<LibraryQuery::kMasks?(queryRow.folder%4)*SamplerLibrary::kWireBytes:0;
    memcpy(value.text,bytes+offset,sizeof(value.text)-1);
   }
  }
  if(!value.text[0])strcpy(value.text,ok&&queryRow.sound&&value.engine?"Unnamed":"Unavailable");
  cache(queryRow,value,wanted);
 }
 void requestIndex(){
  flash=scan<PresetCatalog::kEngines*LibraryQuery::kPagesPerGroup;
  if(scan<kNativePages){
   query=LibraryQuery::kMasks+scan%(PresetCatalog::kEngines*LibraryQuery::kPagesPerGroup);
  }else if(scan==kNativePages)query=LibraryQuery::kSamplerFolders;
  else {
   const unsigned folder=nextSamplerFolder();
   if(folder<PresetCatalog::kFolders)query=LibraryQuery::kSamplerMasks+folder;
  }
 }
 void acceptIndex(bool ok,const uint8_t* bytes){
  if(scan<kNativePages){
   if(ok){
    const unsigned group=scan/LibraryQuery::kPagesPerGroup,first=scan%LibraryQuery::kPagesPerGroup*LibraryQuery::kFoldersPerPage;
    for(unsigned i=0;i<LibraryQuery::kFoldersPerPage;++i){
     LibraryQuery::FolderSummary folder;
     memcpy(&folder,bytes+i*sizeof(folder),sizeof(folder));
     masks[group][first+i]=folder.mask;keys->values[group][first+i]=folder.key;
     if(folder.mask&&showGroup(group))addHeading(group,first+i,folder.key);
    }
   }
   ++scan;
  }else if(scan==kNativePages){
   if(ok){
    memcpy(&samplerFolders,bytes,sizeof(samplerFolders));savedSampler=bytes[4];
    for(unsigned f=0;f<PresetCatalog::kFolders;++f)if(samplerFolders&(uint32_t(1)<<f)){
     auto& name=keys->values[kNativeGroups][f];
     memcpy(&name,bytes+5+f*sizeof(name),sizeof(name));
     addHeading(kNativeGroups,f,name);
    }
   }
   ++scan;
  }else{
   const unsigned folder=query-LibraryQuery::kSamplerMasks;
   samplerRead|=uint32_t(1)<<folder;
   if(ok)memcpy(&masks[kNativeGroups][folder],bytes,sizeof(uint32_t));
  }
 }
};
}

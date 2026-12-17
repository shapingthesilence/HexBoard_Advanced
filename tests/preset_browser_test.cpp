#include "../src/app/preset_browser.h"
#include <cassert>
#include <cstdio>
#include <iostream>

namespace {
unsigned nowMs=0,requests=0,activeQuery=LibraryQuery::kEnd,queryDue=0;
bool stalled=false;
bool reply(unsigned id,uint8_t* bytes,bool flash){
 memset(bytes,0,LibraryQuery::kBytes);
 if(id>=LibraryQuery::kMasks&&id<LibraryQuery::kNames){
  const unsigned group=(id-LibraryQuery::kMasks)/LibraryQuery::kPagesPerGroup;
  if((id-LibraryQuery::kMasks)%LibraryQuery::kPagesPerGroup==0){
   LibraryQuery::FolderSummary summary;
   if((flash&&group==0)||(!flash&&group==1))summary.mask=~uint32_t(0);
   memcpy(bytes,&summary,sizeof(summary));
  }
  return true;
 }
 if(id==LibraryQuery::kSamplerFolders){
  const uint32_t mask=3;memcpy(bytes,&mask,sizeof(mask));
  for(unsigned f=0;f<2;++f){
   const uint32_t key=LibraryQuery::folderKey(f?"Sampler two":"Sampler one");
   memcpy(bytes+5+f*4,&key,sizeof(key));
  }
  return true;
 }
 if(id==LibraryQuery::kSamplerMasks||id==LibraryQuery::kSamplerMasks+1){
  const uint32_t mask=0xeeeeeeee;memcpy(bytes,&mask,sizeof(mask));return true;
 }
 if(id>=LibraryQuery::kNames&&id<LibraryQuery::kSamplerFolders){
  const unsigned slot=id-LibraryQuery::kNames;
  const LibraryQuery::Name value=flash?LibraryQuery::Name{"Flash preset",2}:LibraryQuery::Name{"SD preset",4};
  memcpy(bytes,&value,sizeof(value));return slot<2048;
 }
 if(id<SamplerLibrary::kDirectory){
  for(unsigned i=0;i<4;++i){
   if((id+i)%4==0)continue; // Each page includes an unused physical slot.
   auto* entry=bytes+i*SamplerLibrary::kWireBytes;
   snprintf(reinterpret_cast<char*>(entry),32,"Sampler %u",id+i);
   entry[33]=2;
  }
  return true;
 }
 return false;
}
}
namespace SynthOutput {
bool readFlashPresetCatalog(unsigned id,uint8_t* bytes){return reply(id,bytes,true);}
}
namespace AudioUpdate {
bool libraryCatalog(unsigned id,uint8_t* bytes,bool& complete){
 complete=false;
 if(activeQuery!=id){
  activeQuery=id;
  // Include occasional storage waits longer than one 45 ms scroll step.
  queryDue=nowMs+(++requests%13==0?60:12);
 }
 if(stalled||nowMs<queryDue)return true;
 activeQuery=LibraryQuery::kEnd;complete=true;return reply(id,bytes,false);
}
}
int main(){
 PresetBrowser::Index index;assert(index.allocated());index.all();
 unsigned focus=0,first=0;
 const auto service=[&](unsigned elapsed){
  for(unsigned n=0;n<elapsed;++n){index.service(focus,first,10);++nowMs;}
 };
 const auto visible=[&](){
  for(unsigned row=first;row<std::min(first+10,index.count());++row){
   const auto entry=index.at(row);
   if(!index.name(entry).text[0]){
    std::cerr<<"Missing name at "<<row<<" with focus "<<focus<<", viewport "<<first<<", time "<<nowMs<<"\n";
    assert(false);
   }
  }
 };
 service(2500);
 assert(index.ready()&&index.count()==112);visible(); // No saved sampler patch: no built-in sampler row.
 const unsigned settledRequests=requests;
 service(100);assert(requests==settledRequests);
 // The real navigation repeat bottoms out at one row every 45 ms.
 for(focus=1;focus<index.count();++focus){
  if(focus>=first+10)first=focus-9;
  visible();service(45);
 }
 focus=index.count()-1;
 while(focus){
  --focus;
  if(focus<first)first=focus;
  visible();service(45);
 }
 for(unsigned i=0;i<80;++i){
  focus=25+(i%2);first=focus-9;
  service(45);
  if(i>15)visible();
 }
 // A viewport can change while an older request is still in flight.
 // Its completion must not evict names from the new viewport.
 stalled=true;focus=65;first=56;service(1);
 focus=3;first=0;service(1);stalled=false;service(400);visible();
 std::cout<<"Preset names stayed ready at 45 ms scrolling in both directions across flash, SD and sparse sampler pages\n";
}

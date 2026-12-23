#include "library.h"
#include "../app/main_storage.h"
#include "../app/user_settings.h"
#include "factory_geometry.h"
#include <LittleFS.h>
#include <Arduino.h>
#include <hardware/timer.h>
#include <cstring>
#include <algorithm>
#include <memory>
#include <new>
namespace ContentLibrary {
namespace {
struct Bundle {uint32_t size=0,idHash=0;uint16_t order=65535;uint8_t records=0,counts[3]={},flags=0,reserved=0;};
struct Locator {uint32_t metadata=0;uint16_t length=0;uint8_t type=0,flags=0,id[16]={};};
static_assert(sizeof(Locator)==24&&sizeof(Bundle)==16,"Bounded content metadata");
Bundle bundles[kBundles];uint8_t ordered[kBundles];unsigned bundleCount=0;
Locator index[kRecords];Record indexedRoot;unsigned indexed=0;int indexedSlot=-1,selectedSlot=-1;
uint8_t layoutRows[32]={},scaleRows[32]={},layoutRowCount=0,scaleRowCount=0;
unsigned kindCount(const Bundle& b,unsigned kind){return kind<3?b.counts[kind]:b.records?b.records-1-b.counts[0]-b.counts[1]-b.counts[2]:0;}
constexpr const char* catalogPath="/geometry-catalog.hgc",*catalogTemp="/geometry-catalog.tmp",*journalPath="/geometry-catalog.intent";
struct CatalogEntry {Bundle state;Record root;};
struct CatalogHeader {uint32_t magic=0x31434748;uint16_t entries=kBundles,entryBytes=sizeof(CatalogEntry);uint32_t checksum=0;};
File catalogReader;uint32_t catalogReaderAt=0;
uint8_t catalogDirty[kBundles/8]={},verified[kBundles/8]={};bool catalogLoaded=false;
bool catalogBit(const uint8_t* bits,unsigned slot){return (bits[slot/8]>>(slot%8))&1;}
void markCatalogBit(uint8_t* bits,unsigned slot){bits[slot/8]|=1u<<(slot%8);}
uint8_t* buffer=nullptr;
File upload;unsigned uploadSize=0,uploaded=0;bool ready=false;uint32_t maintenance=0;
constexpr const char* temporary="/geometry-upload.tmp";
uint16_t u16(const uint8_t* p){return p[0]|uint16_t(p[1])<<8;}
uint32_t u32(const uint8_t* p){return uint32_t(u16(p))|uint32_t(u16(p+2))<<16;}
uint32_t crc(const uint8_t* p,unsigned n,uint32_t value=~0u){while(n--){value^=*p++;for(unsigned i=0;i<8;++i)value=(value>>1)^((value&1)?0xedb88320u:0);}return value;}
void path(unsigned slot,char* out){snprintf(out,24,"/geometry-%02u.hgb",slot);}
struct Reader {
 File file;const uint8_t* memory=nullptr;unsigned size=0,pos=0;
 bool open(unsigned slot){pos=0;if(!bundleCount&&slot==0){memory=FactoryGeometry::bytes;size=sizeof(FactoryGeometry::bytes);return true;}char name[24];path(slot,name);file=LittleFS.open(name,"r");size=file?file.size():0;return bool(file);}
 bool scratch(){pos=0;file=LittleFS.open(temporary,"r");size=file?file.size():0;return bool(file);}
 bool seek(unsigned at){if(at>size)return false;pos=at;return memory||file.seek(at);}
 bool read(uint8_t* p,unsigned n){if(n>size-pos)return false;if(memory)memcpy(p,memory+pos,n);else if(file.read(p,n)!=n)return false;pos+=n;return true;}
};
bool header(Reader& r,Bundle& b,bool checksum){
 uint8_t h[12];if(r.size<12||r.size>kBundleBytes||!r.read(h,12)||memcmp(h,"HGB\3",4)||!u16(h+4)||u16(h+4)>kRecords)return false;
 b.size=r.size;b.records=u16(h+4);b.order=u16(h+6);const uint32_t expectedCrc=u32(h+8);
 if(checksum){uint32_t sum=~0u;uint8_t part[128];while(r.pos<r.size){unsigned n=std::min<unsigned>(128u,r.size-r.pos);if(!r.read(part,n))return false;sum=crc(part,n,sum);}if(~sum!=expectedCrc)return false;}
 return r.seek(12);
}
bool metadata(Reader& r,Record& v){
 uint8_t h[20],n,len[4];v={};if(!r.read(h,20)||h[1]!=2||h[2]||h[3])return false;
 v.type=h[0];if(v.type!=3&&v.type!=4&&v.type!=5&&v.type!=6&&v.type!=10)return false;
 memcpy(v.id,h+4,16);bool nonzero=false;for(auto b:v.id)nonzero|=b!=0;if(!nonzero)return false;
 if(!r.read(&n,1)||n>=sizeof(v.name)||!r.read(reinterpret_cast<uint8_t*>(v.name),n))return false;
 for(unsigned i=0;i<n;++i)if(uint8_t(v.name[i])<32||uint8_t(v.name[i])>126)return false;
 if(!r.read(&n,1)||n>=sizeof(v.folder)||!r.read(reinterpret_cast<uint8_t*>(v.folder),n)||!r.read(len,4))return false;
 for(unsigned i=0;i<n;++i)if(uint8_t(v.folder[i])<32||uint8_t(v.folder[i])>126)return false;
 v.length=u32(len);v.offset=r.pos;return v.length>=8&&v.length<=kObjectBytes&&r.seek(r.pos+v.length);
}
const uint8_t* field(const uint8_t* data,unsigned n,uint8_t wanted,unsigned size){
 if(n<8)return nullptr;for(unsigned at=8;at+3<=n;){const unsigned len=u16(data+at+1);if(len>n-at-3)return nullptr;if(data[at]==wanted)return len==size?data+at+3:nullptr;at+=3+len;}return nullptr;
}
bool recordAt(Reader& r,unsigned row,Record& out){
 if(row>=indexed||!r.seek(index[row].metadata)||!metadata(r,out))return false;
 out.handle=unsigned(indexedSlot)*256+row;return true;
}
bool recordAt(unsigned row,Record& out){Reader r;return indexedSlot>=0&&r.open(indexedSlot)&&recordAt(r,row,out);}
bool loadIndex(Reader& r,Bundle& bundle,unsigned slot,bool checksum){
 indexed=0;indexedSlot=-1;if(!header(r,bundle,checksum))return false;
 unsigned layouts=0,scales=0,palettes=0;Record v;
 for(unsigned i=0;i<bundle.records;++i){const unsigned at=r.pos;
  if(!metadata(r,v)||(i==0?v.type!=3:v.type==3))return false;
  for(unsigned j=0;j<i;++j)if(!memcmp(v.id,index[j].id,16))return false;
  index[i].metadata=at;index[i].length=v.length;index[i].type=v.type;
  index[i].flags=v.type==10?(!strcmp(v.name,"All Notes")?1:!strcmp(v.name,"None")?2:0):0;
  memcpy(index[i].id,v.id,16);v.handle=slot*256+i;if(!i)indexedRoot=v;
  layouts+=v.type==4;scales+=v.type==10;palettes+=v.type==5;
 }
 if(r.pos!=r.size||!layouts||layouts>32||!scales||scales>32||palettes>1)return false;
 bundle.counts[0]=layouts;bundle.counts[1]=scales;bundle.counts[2]=palettes;
 indexed=bundle.records;indexedSlot=slot;bundle.idHash=~crc(indexedRoot.id,16);
 layoutRowCount=scaleRowCount=0;bool allNotes=false;
 for(unsigned i=0;i<indexed;++i)allNotes|=index[i].flags==1;
 for(unsigned i=0;i<indexed;++i){
  if(index[i].type==4)layoutRows[layoutRowCount++]=i;
  else if(index[i].type==10&&(!allNotes||index[i].flags!=2))scaleRows[scaleRowCount++]=i;
 }
 return true;
}
bool ensureIndex(unsigned slot){if(indexedSlot==int(slot))return true;Reader r;Bundle b;const bool ok=r.open(slot)&&loadIndex(r,b,slot,bundleCount&&!catalogBit(verified,slot));if(ok)markCatalogBit(verified,slot);return ok;}
bool rootAt(unsigned slot,Record& out){
 if(catalogLoaded&&bundles[slot].flags&&!catalogBit(catalogDirty,slot)){
  if(!catalogReader)catalogReader=LittleFS.open(catalogPath,"r");catalogReaderAt=millis();auto& file=catalogReader;const unsigned at=sizeof(CatalogHeader)+slot*sizeof(CatalogEntry)+sizeof(Bundle);
  if(file&&file.seek(at)&&file.read(reinterpret_cast<uint8_t*>(&out),sizeof(out))==sizeof(out)){out.handle=slot*256;return true;}
 }
 Reader r;Bundle b;if(!r.open(slot)||!header(r,b,false)||!metadata(r,out))return false;out.handle=slot*256;return true;
}
bool validCatalogEntry(const CatalogEntry& e,unsigned slot){
 const auto& b=e.state;const auto& r=e.root;if(!b.flags)return !b.records;
 return b.flags==1&&!b.reserved&&b.records>=3&&b.counts[0]&&b.counts[0]<=32&&b.counts[1]&&b.counts[1]<=32&&b.counts[2]<=1&&b.records>=1+b.counts[0]+b.counts[1]+b.counts[2]&&b.size>=12&&b.size<=kBundleBytes&&b.idHash==~crc(r.id,16)&&r.type==3&&r.handle==slot*256&&r.name[19]==0&&r.folder[19]==0&&r.offset<=b.size&&r.length<=b.size-r.offset;
}
bool loadCatalog(){
 File file=LittleFS.open(catalogPath,"r");CatalogHeader h;
 if(!file||file.size()!=sizeof(h)+kBundles*sizeof(CatalogEntry)||file.read(reinterpret_cast<uint8_t*>(&h),sizeof(h))!=sizeof(h)||h.magic!=CatalogHeader{}.magic||h.entries!=kBundles||h.entryBytes!=sizeof(CatalogEntry))return false;
 uint32_t sum=~0u;for(unsigned slot=0;slot<kBundles;++slot){CatalogEntry e;if(file.read(reinterpret_cast<uint8_t*>(&e),sizeof(e))!=sizeof(e)||!validCatalogEntry(e,slot))return false;sum=crc(reinterpret_cast<uint8_t*>(&e),sizeof(e),sum);bundles[slot]=e.state;}
 return ~sum==h.checksum;
}
bool intent(unsigned slot){
 catalogReader.close();catalogReader={};
 uint32_t data[2]={slot,~uint32_t(slot)};File f=MainStorage::create(journalPath);const bool ok=f&&f.write(reinterpret_cast<uint8_t*>(data),sizeof(data))==sizeof(data);f.close();return ok;
}
bool publishCatalog(){
 File old=LittleFS.open(catalogPath,"r"),file=MainStorage::create(catalogTemp);CatalogHeader h;if(!file||file.write(reinterpret_cast<uint8_t*>(&h),sizeof(h))!=sizeof(h))return false;
 uint32_t sum=~0u;
 for(unsigned slot=0;slot<kBundles;++slot){CatalogEntry e{};if(slot%32==0)MainStorage::willWrite();
  if(bundles[slot].flags){e.state=bundles[slot];bool cached=false;
   if(catalogLoaded&&!catalogBit(catalogDirty,slot)&&old&&old.seek(sizeof(h)+slot*sizeof(e)+sizeof(Bundle)))cached=old.read(reinterpret_cast<uint8_t*>(&e.root),sizeof(e.root))==sizeof(e.root);
   if(!cached&&!rootAt(slot,e.root))return false;
  }
  sum=crc(reinterpret_cast<uint8_t*>(&e),sizeof(e),sum);if(file.write(reinterpret_cast<uint8_t*>(&e),sizeof(e))!=sizeof(e))return false;
 }
 h.checksum=~sum;if(!file.seek(0)||file.write(reinterpret_cast<uint8_t*>(&h),sizeof(h))!=sizeof(h))return false;file.close();old.close();
 if(!MainStorage::rename(catalogTemp,catalogPath))return false;catalogLoaded=true;memset(catalogDirty,0,sizeof(catalogDirty));MainStorage::remove(journalPath);return true;
}
bool body(Reader& r,const Record& v){return r.seek(v.offset)&&r.read(buffer,v.length)&&!memcmp(buffer,"HBS1",4)&&buffer[4]==v.type&&buffer[5]==2&&!buffer[6]&&!buffer[7]&&field(buffer,v.length,2,16)&&!memcmp(field(buffer,v.length,2,16),v.id,16);}
bool layoutReference(Reader& r,const Record& v,uint8_t* id,bool& present){
 present=false;if(!r.seek(v.offset+8))return false;
 for(unsigned at=8;at<v.length;){uint8_t h[3];if(v.length-at<3||!r.read(h,3))return false;unsigned n=u16(h+1);at+=3;if(n>v.length-at)return false;
  if(h[0]==0x21){uint8_t ref[19];if(n!=19||!r.read(ref,19)||ref[0]!=4)return false;memcpy(id,ref+3,16);present=true;return true;}
  at+=n;if(!r.seek(v.offset+at))return false;
 }return true;
}
bool validate(Reader& r){
 // Only an explicit bundle commit validates, so its checker is borrowed from the heap for this call.
 const std::unique_ptr<HexBoardContent::Preview> owned(new(std::nothrow) HexBoardContent::Preview);
 const auto checker=owned.get();if(!checker)return false;
 checker->defaults();unsigned cycle=0;Record v;
 for(unsigned i=0;i<indexed;++i){if(index[i].type==6)continue;
  if(!recordAt(r,i,v)||!body(r,v)||!checker->apply(v.type,buffer,v.length))return false;
  if(v.type==3)cycle=checker->divisions();
  if(v.type==5||v.type==10){const auto* c=field(buffer,v.length,0x21,2);if(!c||u16(c)!=cycle)return false;}
 }
 for(unsigned i=0;i<indexed;++i)if(index[i].type==6){
  if(!recordAt(r,i,v)||!body(r,v))return false;const auto* ref=field(buffer,v.length,0x21,19);unsigned layout=0;
  if(ref){if(*ref!=4)return false;for(unsigned j=0;j<indexed;++j)if(index[j].type==4&&!memcmp(ref+3,index[j].id,16)){layout=j;break;}if(!layout)return false;}
  else for(unsigned j=0;j<indexed;++j)if(index[j].type==4){layout=j;break;}
  Record linked;if(!recordAt(r,layout,linked)||!body(r,linked)||!checker->apply(4,buffer,linked.length)||!recordAt(r,i,v)||!body(r,v)||!checker->apply(6,buffer,v.length))return false;
 }
 return true;
}
void sort(){bundleCount=0;for(unsigned s=0;s<kBundles;++s)if(bundles[s].flags)ordered[bundleCount++]=s;
 for(unsigned i=1;i<bundleCount;++i){auto s=ordered[i];unsigned j=i;while(j&&bundles[ordered[j-1]].order>bundles[s].order){ordered[j]=ordered[j-1];--j;}ordered[j]=s;}
}
unsigned orderCount(const uint8_t* bytes,unsigned length){if(length<12||memcmp(bytes,"HGO",3)||bytes[6]||bytes[7])return kBundles+1;if(bytes[3]==1&&!bytes[5])return bytes[4];if(bytes[3]==2)return u16(bytes+4);return kBundles+1;}
int slotForId(const uint8_t* id){const uint32_t hash=~crc(id,16);Record root;for(unsigned slot=0;slot<kBundles;++slot)if(bundles[slot].flags&&bundles[slot].idHash==hash&&rootAt(slot,root)&&!memcmp(root.id,id,16))return slot;return -1;}
void loadOrder(){
 File f=LittleFS.open("/geometry-order.hgo","r");uint8_t h[12];if(!f||f.read(h,sizeof(h))!=sizeof(h))return;
 const unsigned n=orderCount(h,sizeof(h));if(n>kBundles||f.size()!=12+n*16)return;
 uint16_t order[kBundles];for(unsigned slot=0;slot<kBundles;++slot)order[slot]=bundles[slot].order;
 uint8_t seen[kBundles/8]={},id[16];uint32_t sum=~0u;
 for(unsigned i=0;i<n;++i){if(f.read(id,16)!=16)return;sum=crc(id,16,sum);const int slot=slotForId(id);if(slot<0||catalogBit(seen,slot))continue;markCatalogBit(seen,slot);order[slot]=i;}
 if(~sum!=u32(h+8))return;for(unsigned slot=0;slot<kBundles;++slot)bundles[slot].order=order[slot];sort();
}
void restoreIndex(){indexedSlot=-1;if(selectedSlot>=0)ensureIndex(selectedSlot);}
bool matches(const Record& v,uint8_t type,int layout,const char* folder){
 if(v.type!=type||(*folder&&strcmp(folder,v.folder)))return false;
 if(type==6&&layout>=0){Reader r;uint8_t id[16];bool present;Record l;
  if(!r.open(v.handle/256)||!layoutReference(r,v,id,present)||!lookup(4,layout,l))return false;return !present||!memcmp(id,l.id,16);
 }
 return true;
}
}
bool writable(){return ready;}
bool readOnly(uint16_t handle){return !bundleCount||!ready||!bundles[handle/256].flags;}
void begin(uint8_t* scratch){
 catalogReader.close();catalogReader={};
 invalidateBrowse();buffer=scratch;indexedSlot=selectedSlot=-1;bundleCount=0;memset(catalogDirty,0,sizeof(catalogDirty));memset(verified,0,sizeof(verified));for(auto& b:bundles)b={};
 LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));ready=LittleFS.begin();catalogLoaded=ready&&loadCatalog();
 uint32_t journal[2]={};File pending=ready?LittleFS.open(journalPath,"r"):File{};
 const bool haveIntent=pending&&pending.read(reinterpret_cast<uint8_t*>(journal),sizeof(journal))==sizeof(journal)&&journal[0]<kBundles&&journal[1]==~journal[0];pending.close();
 for(unsigned slot=0;slot<kBundles;++slot){
  if(catalogLoaded&&(!haveIntent||journal[0]!=slot))continue;
  bundles[slot]={};if(!ready)continue;char name[24];path(slot,name);Reader r;r.file=LittleFS.open(name,"r");r.size=r.file?r.file.size():0;
  if(r.file&&loadIndex(r,bundles[slot],slot,true)){bundles[slot].flags=1;markCatalogBit(verified,slot);}else bundles[slot]={};
  if(haveIntent&&journal[0]==slot)markCatalogBit(catalogDirty,slot);
 }
 sort();indexedSlot=-1;
 if(!bundleCount){Reader r;Bundle b;if(r.open(0)&&loadIndex(r,b,0,true)){bundles[0]=b;}}
 // Order is streamed: no whole-library name or 4 KiB stack buffer.
 if(ready)loadOrder();
}
unsigned count(uint8_t type,int tuning,int layout,const char* folder,unsigned slotLimit){
 if(type==3){if(!*folder){if(slotLimit==kBundles)return bundleCount?bundleCount:1;unsigned n=0;for(unsigned slot=0;slot<std::min(kBundles,slotLimit);++slot)n+=bundles[slot].flags!=0;return n?n:!bundleCount;}unsigned n=0;for(unsigned i=0;i<(bundleCount?bundleCount:1);++i){Record root;if((bundleCount?ordered[i]:0)<slotLimit&&rootAt(bundleCount?ordered[i]:0,root))n+=!strcmp(folder,root.folder);}return n;}
 const int kind=type==4?0:type==10?1:type==5?2:type==6?3:-1;if(kind<0)return 0;
 if(!*folder&&layout<0){if(tuning>=0){unsigned slot=unsigned(tuning)/256;return slot<kBundles?kindCount(bundles[slot],kind):0;}unsigned n=0;for(unsigned i=0;i<(bundleCount?bundleCount:1);++i)if((bundleCount?ordered[i]:0)<slotLimit)n+=kindCount(bundles[bundleCount?ordered[i]:0],kind);return n;}
 unsigned n=0;Record v;for(unsigned at=0;at<(bundleCount?bundleCount:1);++at){unsigned slot=bundleCount?ordered[at]:0;if(slot>=slotLimit||(tuning>=0&&unsigned(tuning)/256!=slot))continue;if(!ensureIndex(slot))continue;
  for(unsigned i=0;i<indexed;++i)if(index[i].type==type&&recordAt(i,v)&&matches(v,type,layout,folder))++n;
 }return n;
}
bool item(uint8_t type,unsigned ordinal,Record& out,int tuning,int layout,const char* folder,unsigned slotLimit){
 if(type==3){if(!*folder){for(unsigned i=0;i<(bundleCount?bundleCount:1);++i){const unsigned slot=bundleCount?ordered[i]:0;if(slot>=slotLimit)continue;if(!ordinal--)return rootAt(slot,out);}return false;}for(unsigned i=0;i<(bundleCount?bundleCount:1);++i){Record root;if((bundleCount?ordered[i]:0)>=slotLimit||!rootAt(bundleCount?ordered[i]:0,root))continue;if(*folder&&strcmp(folder,root.folder))continue;if(!ordinal--){out=root;return true;}}return false;}
 for(unsigned at=0;at<(bundleCount?bundleCount:1);++at){unsigned slot=bundleCount?ordered[at]:0;if(slot>=slotLimit||(tuning>=0&&unsigned(tuning)/256!=slot))continue;
  const int kind=type==4?0:type==10?1:type==5?2:type==6?3:-1;
  if(!*folder&&layout<0&&kind>=0&&ordinal>=kindCount(bundles[slot],kind)){ordinal-=kindCount(bundles[slot],kind);continue;}
  if(!ensureIndex(slot))continue;Reader r;if(!r.open(slot))return false;
  for(unsigned i=0;i<indexed;++i)if(index[i].type==type){Record v;if(!recordAt(r,i,v))return false;if(matches(v,type,layout,folder)&&!ordinal--){out=v;return true;}}
 }return false;
}
bool lookup(uint8_t type,uint16_t handle,Record& out){
 if(type==12){Record root;if(!lookup(3,handle,root))return false;out=root;out.type=12;out.offset=0;Reader r;if(!r.open(handle/256))return false;out.length=r.size;return true;}
 unsigned slot=handle/256,record=handle%256;if(slot>=kBundles||(!bundles[slot].flags&&(bundleCount||slot)))return false;
 if(!record)return type==3&&rootAt(slot,out);
 if(!ensureIndex(slot)||record>=indexed||index[record].type!=type)return false;return recordAt(record,out);
}
unsigned read(const Record& v,unsigned offset,uint8_t* bytes,unsigned length){
 if(offset>v.length)return 0;Reader r;if(!r.open(v.handle/256)||!r.seek(v.offset+offset))return 0;
 length=std::min<unsigned>(length,v.length-offset);return r.read(bytes,length)?length:0;
}
bool beginWrite(unsigned bytes){if(!ready||bytes<12||bytes>kBundleBytes)return false;const auto started=time_us_32();upload=MainStorage::create(temporary);maintenance=std::max(maintenance,uint32_t(time_us_32()-started));uploadSize=bytes;uploaded=0;return bool(upload);}
bool append(const uint8_t* bytes,unsigned length){
 if(!upload||length>uploadSize-uploaded)return false;const auto started=time_us_32();MainStorage::willWrite();bool ok=upload.write(bytes,length)==length;maintenance=std::max(maintenance,uint32_t(time_us_32()-started));if(ok)uploaded+=length;return ok;
}
void abort(){const auto started=time_us_32();if(upload)upload.close();maintenance=std::max(maintenance,uint32_t(time_us_32()-started));upload={};uploadSize=uploaded=0;/* Orphan temp is ignored, never repaired at boot. */}
bool commit(uint8_t* tuningId){
 if(!upload||uploaded!=uploadSize)return false;const auto started=time_us_32();upload.close();upload={};
 Reader r;Bundle b;bool ok=r.scratch()&&loadIndex(r,b,0,true)&&validate(r);r.file.close();int slot=-1;
 if(ok){slot=slotForId(indexedRoot.id);
  if(slot<0)for(unsigned s=0;s<kBundles;++s)if(!bundles[s].flags){char candidate[24];path(s,candidate);if(!LittleFS.exists(candidate)){slot=s;break;}}
  ok=slot>=0;
 }
 if(ok&&tuningId)memcpy(tuningId,indexedRoot.id,16);
 if(ok){char dest[24];path(slot,dest);ok=intent(slot)&&MainStorage::rename(temporary,dest);if(ok){b.flags=1;bundles[slot]=b;markCatalogBit(catalogDirty,slot);markCatalogBit(verified,slot);sort();ok=publishCatalog();}}
 restoreIndex();invalidateBrowse();maintenance=std::max(maintenance,uint32_t(time_us_32()-started));return ok;
}
bool erase(uint16_t handle){if(!ready||handle/256>=kBundles||handle%256||!bundles[handle/256].flags)return false;char name[24];path(handle/256,name);const auto started=time_us_32();bool ok=intent(handle/256)&&MainStorage::remove(name);maintenance=std::max(maintenance,uint32_t(time_us_32()-started));if(ok){if(selectedSlot==int(handle/256))selectedSlot=-1;bundles[handle/256]={};markCatalogBit(catalogDirty,handle/256);sort();indexedSlot=-1;ok=publishCatalog();if(!bundleCount){Reader r;Bundle b;if(r.open(0)&&loadIndex(r,b,0,true))bundles[0]=b;}}if(ok)invalidateBrowse();return ok;}
bool saveOrder(const uint8_t* bytes,unsigned length){
 const unsigned n=orderCount(bytes,length);
 if(!ready||n>kBundles||n!=bundleCount||length!=12+n*16||~crc(bytes+12,length-12)!=u32(bytes+8))return false;
 uint8_t seen[kBundles/8]={};for(unsigned i=0;i<n;++i){const int slot=slotForId(bytes+12+i*16);if(slot<0||catalogBit(seen,slot))return false;markCatalogBit(seen,slot);}
 const auto started=time_us_32();File f=MainStorage::create("/geometry-order.tmp");bool ok=f&&f.write(bytes,length)==length;f.close();if(ok)ok=MainStorage::rename("/geometry-order.tmp","/geometry-order.hgo");
 if(ok){for(unsigned i=0;i<n;++i)bundles[slotForId(bytes+12+i*16)].order=i;sort();invalidateBrowse();}
 maintenance=std::max(maintenance,uint32_t(time_us_32()-started));return ok;
}
// Legacy catalogs may retain the old all-notes alias. Keep its raw bytes for
// lossless export, but offer only All Notes in the device picker.
bool visibleScale(unsigned row){if(index[row].flags!=2)return true;for(unsigned i=0;i<indexed;++i)if(index[i].flags==1)return false;return true;}
bool plan(uint8_t category,unsigned ordinal,const uint8_t* tuningId,const uint8_t* layoutId,const uint8_t* scaleId,Plan& out){
 int slot=selectedSlot;if(category==2){Record root;if(!item(3,ordinal,root))return false;slot=root.handle/256;}
 if(slot<0){Record root;if(!item(3,0,root))return false;slot=root.handle/256;}
 if(!ensureIndex(slot))return false;out={};out.tuning=slot*256;unsigned layout=0,scale=0,color=0,map=0;
 for(unsigned i=1;i<indexed;++i){const auto& v=index[i];if(v.type==4&&(!layout||!memcmp(v.id,layoutId,16)))layout=i;
  if(v.type==10&&visibleScale(i)&&(!scale||!memcmp(v.id,scaleId,16)))scale=i;if(v.type==5)color=i;}
 if(category==1||category==3){uint8_t type=category==1?4:10;unsigned found=0;for(unsigned i=1;i<indexed;++i)if(index[i].type==type&&visibleScale(i)){if(!ordinal--){found=i;break;}}if(!found)return false;if(category==1)layout=found;else scale=found;}
 if(!layout||!scale)return false;Reader r;if(!r.open(slot))return false;Record v;
 for(unsigned i=1;i<indexed;++i)if(index[i].type==6){uint8_t id[16];bool present;if(!recordAt(r,i,v)||!layoutReference(r,v,id,present))return false;if(!present||!memcmp(id,index[layout].id,16)){map=i;break;}}
 for(unsigned row:{0u,layout,color,scale,map}){if(!row&&out.count)continue;if(!recordAt(r,row,out.records[out.count]))return false;++out.count;}
 out.layout=slot*256+layout;out.scale=slot*256+scale;(void)tuningId;return true;
}
void selectionRevision();
void selected(const Plan& p){const int previous=selectedSlot;selectedSlot=p.tuning/256;ensureIndex(selectedSlot);if(previous!=selectedSlot)selectionRevision();}
void adopt(const uint8_t* tuningId){const auto ordinal=tuningIndex(tuningId);selectedSlot=ordinal<(bundleCount?bundleCount:1)?(bundleCount?ordered[ordinal]:0):-1;if(selectedSlot>=0)ensureIndex(selectedSlot);selectionRevision();}
unsigned selectedCount(uint8_t type){if(selectedSlot<0)return 0;if(indexedSlot!=selectedSlot)return type==4?bundles[selectedSlot].counts[0]:type==10?bundles[selectedSlot].counts[1]:0;if(type==4)return layoutRowCount;if(type==10)return scaleRowCount;unsigned n=0;for(unsigned i=0;i<indexed;++i)n+=index[i].type==type;return n;}
unsigned selectedRow(uint8_t type,unsigned ordinal){if(type==4)return ordinal<layoutRowCount?layoutRows[ordinal]:kRecords;if(type==10)return ordinal<scaleRowCount?scaleRows[ordinal]:kRecords;for(unsigned i=0;i<indexed;++i)if(index[i].type==type&&!ordinal--)return i;return kRecords;}
const Record* selectedItem(uint8_t type,unsigned ordinal){static Record result;if(selectedSlot<0||!ensureIndex(selectedSlot))return nullptr;return recordAt(selectedRow(type,ordinal),result)?&result:nullptr;}
unsigned selectedIndex(uint8_t type,const uint8_t* id){if(selectedSlot<0||!ensureIndex(selectedSlot))return selectedCount(type);const auto count=selectedCount(type);for(unsigned i=0;i<count;++i)if(!memcmp(index[selectedRow(type,i)].id,id,16))return i;return count;}
unsigned tuningIndex(const uint8_t* id){const uint32_t hash=~crc(id,16);Record root;for(unsigned i=0;i<(bundleCount?bundleCount:1);++i){const unsigned slot=bundleCount?ordered[i]:0;if(bundles[slot].idHash==hash&&rootAt(slot,root)&&!memcmp(root.id,id,16))return i;}return bundleCount?bundleCount:1;}
struct Selection {uint32_t magic=0x48534333;uint8_t ids[48]={};uint16_t key=0xffff;uint8_t lock=0,colorMode=0xff;uint32_t crc=0;};
bool selectable(const uint8_t* t,const uint8_t* l,const uint8_t* s){
 if(selectedSlot<0||!ensureIndex(selectedSlot)||memcmp(index[0].id,t,16))return false;
 bool layout=false,scale=false;for(unsigned i=1;i<indexed;++i){layout|=index[i].type==4&&!memcmp(index[i].id,l,16);scale|=index[i].type==10&&!memcmp(index[i].id,s,16);}return layout&&scale;
}
bool saveSelection(const uint8_t* t,const uint8_t* l,const uint8_t* s,unsigned key,bool lock,unsigned colorMode){
 if(!ready||!selectable(t,l,s))return false;
 Selection v;v.key=key;v.lock=lock;v.colorMode=colorMode;memcpy(v.ids,t,16);memcpy(v.ids+16,l,16);memcpy(v.ids+32,s,16);v.crc=~crc(reinterpret_cast<const uint8_t*>(&v),sizeof(v)-4);
 const auto started=time_us_32();File f=MainStorage::create("/geometry-selection.tmp");bool ok=f&&f.write(reinterpret_cast<uint8_t*>(&v),sizeof(v))==sizeof(v);f.close();if(ok)ok=MainStorage::rename("/geometry-selection.tmp","/geometry-selection.bin");maintenance=std::max(maintenance,uint32_t(time_us_32()-started));return ok;
}
UserSettings::Geometry startupSelection(){
 Selection v;File f=LittleFS.open("/geometry-selection.bin","r");bool saved=false;
 if(f&&f.size()==sizeof(v)){
  saved=f.read(reinterpret_cast<uint8_t*>(&v),sizeof(v))==sizeof(v)&&v.magic==Selection{}.magic&&v.lock<=1&&(v.key==0xffff||v.key<1024)&&v.crc==~crc(reinterpret_cast<uint8_t*>(&v),sizeof(v)-4);
  saved=saved&&(v.colorMode<8||v.colorMode==0xff);
 }

 UserSettings::Geometry selection;
 if(saved){memcpy(selection.ids,v.ids,sizeof(v.ids));selection.key=v.key;selection.lock=v.lock;selection.color=v.colorMode;}
 return selection;
}
bool startup(Plan& out,const UserSettings::Geometry* selection){
 const auto v=selection?*selection:startupSelection();
 const unsigned ordinal=tuningIndex(v.ids[0]);
 const bool saved=ordinal<count(3);
 uint8_t empty[16]={};
 const bool ok=plan(2,saved?ordinal:0,saved?v.ids[0]:empty,saved?v.ids[1]:empty,saved?v.ids[2]:empty,out);
 if(ok){out.key=saved?v.key:0xffff;out.lock=saved&&v.lock;out.colorMode=saved?v.color:0xff;}
 return ok;
}

namespace {
struct FolderIndex {uint32_t hash=0;uint16_t count=0;uint8_t source=0,root=0;};
struct NameRow {char name[20]={};uint16_t handle=0;uint8_t turn=0,spare=0;};
FolderIndex folders[kBundles];uint8_t rowFolders[kBundles];NameRow names[LibraryBrowser::kPageRows];
LibraryBrowser::Page namePage;unsigned browseCategory=0,sourceCount=0,scanned=0,groups=0,rootRows=0,contentRevision=1;
char lastFolderName[20]={};unsigned lastFolder=0;
unsigned preferredRow=0;int activeFolder=-1;bool browseError=false;uint32_t browseRevision=0;
uint32_t nameHash(const char* s){uint32_t h=2166136261u;while(*s){h^=uint8_t(*s++);h*=16777619u;}return h;}
bool sourceRecord(unsigned ordinal,Record& out){
 if(browseCategory==2)return ordinal<(bundleCount?bundleCount:1)&&rootAt(bundleCount?ordered[ordinal]:0,out);
 const auto* item=selectedItem(browseCategory==1?4:10,ordinal);if(!item)return false;out=*item;return true;
}
bool rootPath(const char* name){return !name[0]||!strcmp(name,"/");}
unsigned mappedOrdinal(unsigned row){
 for(unsigned i=0;i<scanned;++i){const auto group=rowFolders[i];
  if(activeFolder<0?(folders[group].root||folders[group].source==i):group==activeFolder)if(!row--)return i;
 }return sourceCount;
}
bool folderRow(unsigned row){const auto ordinal=mappedOrdinal(row);return activeFolder<0&&ordinal<scanned&&!folders[rowFolders[ordinal]].root;}
// A layout's device rotation (0x27), read from its body's field headers: a
// few small reads, beside the metadata read that found the record.
uint8_t layoutTurn(const Record& v){
 Reader r;uint8_t h[3];if(v.type!=4||!r.open(v.handle/256)||!r.seek(v.offset+8))return 0;
 for(unsigned at=8,n=0;at+3<=v.length&&n<64;++n){
  if(!r.read(h,3))return 0;const unsigned len=u16(h+1);if(len>v.length-at-3)return 0;
  if(h[0]==0x27){uint8_t turn=0;return len==1&&r.read(&turn,1)&&turn<4?turn:0;}
  at+=3+len;if(!r.seek(v.offset+at))return 0;
 }
 return 0;
}
// Per bundle: the turn of the layout choosing its tuning would open (plan()).
constexpr uint8_t kTurnUnread=0xff,kTurnFailed=0xfe;
uint8_t bundleTurns[kBundles],turnLayout[16]={};unsigned turnsReadAt=~0u;
struct TurnScan {int slot=-1;unsigned record=0,records=0,at=0;uint8_t turn=0;bool found=false;} turnScan;
void resetTurns(){memset(bundleTurns,kTurnUnread,sizeof(bundleTurns));turnScan={};turnsReadAt=~0u;}
unsigned rowSlot(unsigned row){return bundleCount?ordered[mappedOrdinal(row)]:0;}
// At most four records of one visible row's bundle per visit.
void serviceTurns(){
 const unsigned page=unsigned(activeFolder+1)<<16|preferredRow;if(turnsReadAt==page)return;
 const unsigned last=std::min(preferredRow+10,activeFolder<0?rootRows:unsigned(folders[activeFolder].count));
 for(unsigned row=preferredRow;row<last;++row){
  if(folderRow(row))continue;const unsigned slot=rowSlot(row);if(bundleTurns[slot]!=kTurnUnread)continue;
  auto& t=turnScan;if(t.slot!=int(slot)){t={};t.slot=int(slot);}
  Reader r;Bundle b;bool ok=r.open(slot);
  if(ok&&!t.record){ok=header(r,b,false);t.records=b.records;}else ok=ok&&r.seek(t.at);
  for(unsigned n=0;ok&&n<4&&t.record<t.records;++n,++t.record){
   Record v;if(!metadata(r,v)){ok=false;break;}
   v.handle=uint16_t(slot*256+t.record);if(v.type!=4)continue;
   const bool chosen=!memcmp(v.id,turnLayout,16);if(!t.found||chosen)t.turn=layoutTurn(v);
   t.found=true;if(chosen){t.record=t.records;break;}
  }
  t.at=r.pos;if(!ok)bundleTurns[slot]=kTurnFailed;else if(t.record>=t.records)bundleTurns[slot]=t.turn;
  return;
 }
 turnsReadAt=page;
}
void publishName(unsigned row,const Record& record,bool folder){if(!namePage.contains(row))return;auto& n=names[row-namePage.first];n.turn=!folder&&browseCategory==1?layoutTurn(record):0;memcpy(n.name,folder?record.folder:record.name,sizeof(n.name));n.name[19]=0;n.handle=record.handle;if(folder&&!n.name[0])strcpy(n.name,"Unfiled");if(!folder&&browseCategory==3&&!strcmp(n.name,"None"))strcpy(n.name,"All Notes");namePage.publish(row);}
Reader prepareReader;int preparing=-1;uint32_t prepareCrc=~0u,prepareExpected=0;
}
void selectionRevision(){++contentRevision;if(browseCategory==2)browseRevision=contentRevision;else browseCategory=0;}
void browseLayout(const uint8_t* id){if(memcmp(turnLayout,id,16)){memcpy(turnLayout,id,16);resetTurns();}}
void invalidateBrowse(){resetTurns();++contentRevision;browseCategory=0;browseRevision=0;preparing=-1;prepareReader.file.close();prepareReader={};}
unsigned revision(){return contentRevision;}
void browse(unsigned category,int folder,unsigned row){
 if(category<1||category>3)return;
 if(category!=browseCategory||browseRevision!=contentRevision){browseCategory=category;browseRevision=contentRevision;sourceCount=category==2?(bundleCount?bundleCount:1):selectedCount(category==1?4:10);scanned=groups=rootRows=0;lastFolderName[0]=0;activeFolder=-1;browseError=false;namePage={};memset(names,0,sizeof(names));}
 if(folder>=int(groups))folder=-1;
 const unsigned items=folder<0?rootRows:folders[folder].count;
 if(folder!=activeFolder){activeFolder=folder;namePage={};memset(names,0,sizeof(names));}
 row=items?std::min(row,items-1):0;preferredRow=row>=9?row-9:0;
 const unsigned base=row<32?0:(row-16)/16*16;const int shift=int(base)-int(namePage.first);
 if(shift>=32||shift<=-32)memset(names,0,sizeof(names));
 else if(shift>0){memmove(names,names+shift,(32-shift)*sizeof(NameRow));memset(names+32-shift,0,shift*sizeof(NameRow));}
 else if(shift<0){const unsigned n=-shift;memmove(names+n,names,(32-n)*sizeof(NameRow));memset(names,0,n*sizeof(NameRow));}
 namePage.slide(items,base);
}
void serviceBrowse(){
 if(catalogReader&&millis()-catalogReaderAt>250){catalogReader.close();catalogReader={};}
 if(!browseCategory||browseError)return;
 if(!scanned&&browseCategory!=2&&selectedSlot>=0){if(!ensureIndex(selectedSlot)){browseError=true;return;}sourceCount=selectedCount(browseCategory==1?4:10);}
 // At most three metadata reads per scheduler visit. No full-library pass in
 // a joystick poll or display formatter. The active playable map is separate.
 for(unsigned work=0;work<3;++work){
  const int missing=namePage.nextVisible(preferredRow);
  if(scanned<sourceCount&&activeFolder<0&&missing>=0&&unsigned(missing)<rootRows){Record first;if(!sourceRecord(mappedOrdinal(missing),first)){browseError=true;return;}publishName(missing,first,folderRow(missing));continue;}
  if(scanned<sourceCount){Record v;if(!sourceRecord(scanned,v)){browseError=true;return;}
   const auto hash=nameHash(v.folder);unsigned group=groups&&folders[lastFolder].hash==hash&&!strcmp(lastFolderName,v.folder)?lastFolder:0;
   for(;group<groups;++group)if(folders[group].hash==hash){if(group==lastFolder&&!strcmp(lastFolderName,v.folder))break;Record first;if(!sourceRecord(folders[group].source,first)){browseError=true;return;}if(!strcmp(first.folder,v.folder))break;}
   const bool newGroup=group==groups;
   if(newGroup){folders[group]={hash,0,uint8_t(scanned),uint8_t(rootPath(v.folder))};++groups;}
   if(newGroup||folders[group].root){const auto row=rootRows++;if(activeFolder<0){namePage.total=rootRows;publishName(row,v,!folders[group].root);}}
   memcpy(lastFolderName,v.folder,sizeof(lastFolderName));lastFolder=group;++folders[group].count;rowFolders[scanned++]=group;continue;
  }
  const int row=namePage.nextVisible(preferredRow);if(row<0){if(browseCategory==2)serviceTurns();return;}Record v;
  if(!sourceRecord(mappedOrdinal(row),v)){browseError=true;namePage.publish(row,false);return;}publishName(row,v,folderRow(row));
 }
}
unsigned browseLoaded(){return __builtin_popcount(namePage.ready);}
unsigned browseFirst(){return namePage.first;}
unsigned browseCount(){return activeFolder<0?rootRows:folders[activeFolder].count;}
int browseTurn(unsigned row){
 if(!namePage.available(row)||browseError)return -1;if(browseCategory!=2)return names[row-namePage.first].turn;
 const uint8_t turn=folderRow(row)?kTurnFailed:bundleTurns[rowSlot(row)];return turn<4?turn:-1;
}
const char* browseName(unsigned row){if(!namePage.available(row))return browseError?"Unavailable":"Loading...";return names[row-namePage.first].name;}
bool browseReady(){return browseCategory&&!browseError&&scanned==sourceCount&&namePage.complete();}
bool browseFailed(){return browseError;}
unsigned browseOrdinal(unsigned row){return mappedOrdinal(row);}
int browseFolder(){return activeFolder;}
unsigned folderCount(){return groups;}
unsigned browseRowForOrdinal(unsigned ordinal){if(activeFolder<0&&ordinal<scanned&&!folders[rowFolders[ordinal]].root)ordinal=folders[rowFolders[ordinal]].source;for(unsigned row=0;row<browseCount();++row)if(mappedOrdinal(row)==ordinal)return row;return browseCount();}
bool browseIsFolder(unsigned row){return folderRow(row);}
int folderForOrdinal(unsigned category,unsigned ordinal){return category==browseCategory&&ordinal<scanned?(folders[rowFolders[ordinal]].root?-1:int(rowFolders[ordinal])):int(groups);}
void cancelPrepare(){prepareReader.file.close();prepareReader={};preparing=-1;}
int prepare(unsigned category,unsigned ordinal){
 unsigned slot=selectedSlot<0?0:unsigned(selectedSlot);
 if(category==2){if(ordinal>=(bundleCount?bundleCount:1))return -1;slot=bundleCount?ordered[ordinal]:0;}
 if(!bundleCount||catalogBit(verified,slot))return 1;
 if(preparing!=int(slot)){prepareReader.file.close();prepareReader={};if(!prepareReader.open(slot))return -1;uint8_t h[12];Bundle b;if(!prepareReader.read(h,12)||!prepareReader.seek(0)||!header(prepareReader,b,false))return -1;prepareExpected=u32(h+8);prepareCrc=~0u;preparing=slot;}
 uint8_t bytes[512];const unsigned n=std::min<unsigned>(sizeof(bytes),prepareReader.size-prepareReader.pos);
 if(!prepareReader.read(bytes,n)){preparing=-1;prepareReader={};return -1;}prepareCrc=crc(bytes,n,prepareCrc);
 if(prepareReader.pos<prepareReader.size)return 0;
 const bool ok=~prepareCrc==prepareExpected;prepareReader.file.close();prepareReader={};preparing=-1;if(ok)markCatalogBit(verified,slot);return ok?1:-1;
}

uint32_t maintenanceMaxUs(){return maintenance;}
}

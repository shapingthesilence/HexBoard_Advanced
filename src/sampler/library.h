#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
namespace SamplerLibrary {
constexpr unsigned kSlots=32,kFolders=32,kCapacity=kSlots*kFolders,kDirectory=kCapacity,kFirstStored=2,kWireBytes=36;
struct Entry {char name[33]={};uint32_t bytes=0;};
constexpr unsigned kFlashSource=8192;
inline bool validSource(unsigned source){return source<2*kFlashSource && source%kFlashSource<kCapacity+kFirstStored && source!=kFlashSource+1;}
constexpr unsigned kPathBytes=160,kNameBytes=64,kScanLimit=256;
inline bool component(const char* name,unsigned maximum=kNameBytes){
 if(!name||!*name||*name=='.')return false;unsigned n=0;for(;name[n];++n)if(n>=maximum||name[n]<32||name[n]>126||strchr("/\\:*?\"<>|",name[n]))return false;return name[n-1]!=' '&&name[n-1]!='.';
}
inline bool sampleFile(const char* name){const auto n=strlen(name);return component(name)&&n>4&&!strcmp(name+n-4,".hbs");}
inline bool accentFile(const char* name){const auto n=strlen(name);return component(name)&&n>4&&!strcmp(name+n-4,".hba");}
inline bool namedPath(const char* folder,const char* file,char* out,unsigned capacity){if(!component(folder)||!component(file))return false;const int n=snprintf(out,capacity,"/sampler/instruments/%s/%s",folder,file);return n>0&&unsigned(n)<capacity;}
inline bool instrumentPath(const char* path){
 constexpr char root[]="/sampler/instruments/";
 if(strncmp(path,root,sizeof(root)-1))return false;
 const char* first=path+sizeof(root)-1;
 const char* slash=strchr(first,'/');
 if(!slash)return sampleFile(first);
 const auto size=slash-first;
 if(!size||size>kNameBytes||!sampleFile(slash+1))return false;
 char folder[kNameBytes+1]={};
 memcpy(folder,first,size);
 return component(folder);
}
// Enumerate real SD names. Slot IDs identify positions in this stopped snapshot,
// not filenames. A refresh is required after external additions/removals.
template<class Disk> bool folderPath(Disk& disk,unsigned id,char* out,unsigned capacity){
 if(id>=kFolders)return false;auto dir=disk.open("/sampler/instruments");if(!dir||!dir.isDirectory())return false;
 // Loose named sounds form an implicit first folder; existing cards need no
 // manual rearrangement. It shares the same first-32 and total-folder bounds.
 bool loose=false;for(unsigned scanned=0;scanned<kScanLimit;++scanned){auto f=dir.openNextFile();if(!f)break;if(!f.isDirectory()&&sampleFile(f.name())){loose=true;break;}}
 if(loose){if(!id){const int n=snprintf(out,capacity,"/sampler/instruments");return n>0&&unsigned(n)<capacity;}--id;}
 dir=disk.open("/sampler/instruments");if(!dir)return false;
 for(unsigned scanned=0;scanned<kScanLimit;++scanned){auto f=dir.openNextFile();if(!f)break;if(!f.isDirectory()||!component(f.name()))continue;if(id--==0){const int n=snprintf(out,capacity,"/sampler/instruments/%s",f.name());return n>0&&unsigned(n)<capacity;}}return false;
}
template<class Disk> bool sourcePath(Disk& disk,unsigned source,char* out,unsigned capacity){
 if(!validSource(source)||source==1)return false;if(!source){const int n=snprintf(out,capacity,"/sampler/active.hbs");return n>0&&unsigned(n)<capacity;}
 char folder[kPathBytes];if(!folderPath(disk,(source-2)/32,folder,sizeof(folder)))return false;auto dir=disk.open(folder);if(!dir)return false;unsigned slot=(source-2)%32;
 for(unsigned scanned=0;scanned<kScanLimit;++scanned){auto f=dir.openNextFile();if(!f)break;if(f.isDirectory()||!sampleFile(f.name()))continue;if(slot--==0){const int n=snprintf(out,capacity,"%s/%s",folder,f.name());return n>0&&unsigned(n)<capacity;}}return false;
}
// Catalog pages enumerate once for all requested rows, rather than resolving
// each slot by reopening and rescanning its parent directories.
template<class Disk,class Visit> void folderPage(Disk& disk,unsigned first,unsigned count,Visit visit){
 if(first>=kFolders||!count||first+count>kFolders)return;
 auto dir=disk.open("/sampler/instruments");if(!dir||!dir.isDirectory())return;
 bool loose=false;for(unsigned n=0;n<kScanLimit;++n){auto f=dir.openNextFile();if(!f)break;if(!f.isDirectory()&&sampleFile(f.name())){loose=true;break;}}
 unsigned slot=0;
 if(loose){if(!first)visit(0,"/sampler/instruments");++slot;}
 dir=disk.open("/sampler/instruments");if(!dir)return;
 for(unsigned n=0;n<kScanLimit&&slot<first+count;++n){auto f=dir.openNextFile();if(!f)break;if(!f.isDirectory()||!component(f.name()))continue;
  if(slot>=first){char path[kPathBytes];const int length=snprintf(path,sizeof(path),"/sampler/instruments/%s",f.name());if(length>0&&unsigned(length)<sizeof(path))visit(slot,path);}++slot;}
}
template<class Disk,class Visit> void sourcePage(Disk& disk,unsigned first,unsigned count,Visit visit){
 if(first>=kCapacity||!count||first%kSlots+count>kSlots)return;
 char folder[kPathBytes];if(!folderPath(disk,first/kSlots,folder,sizeof(folder)))return;
 auto dir=disk.open(folder);if(!dir)return;unsigned slot=0;
 const unsigned begin=first%kSlots;
 for(unsigned n=0;n<kScanLimit&&slot<begin+count;++n){auto f=dir.openNextFile();if(!f)break;if(f.isDirectory()||!sampleFile(f.name()))continue;
  if(slot>=begin){char path[kPathBytes];const int length=snprintf(path,sizeof(path),"%s/%s",folder,f.name());if(length>0&&unsigned(length)<sizeof(path))visit(first-begin+slot,f,path);}++slot;}
}
inline bool decodeEntry(const uint8_t* wire,Entry& entry){
 entry={};entry.bytes=uint32_t(wire[32])|uint32_t(wire[33])<<8|uint32_t(wire[34])<<16|uint32_t(wire[35])<<24;
 if(entry.bytes&&(entry.bytes<512||(entry.bytes&511)||entry.bytes>0x40000000))return false;
 bool ended=false;for(unsigned n=0;n<32;++n){const auto c=wire[n];if(!c)ended=true;if(c&&ended)return false;if(c&&(c<32||c>126))return false;entry.name[n]=c;}
 return entry.bytes?entry.name[0]!=0:!entry.name[0];
}
// The library's root lists the saved sampler patch (source 0) above the SD
// folders. Source 1 is reserved and never listed: it needs files on an SD card.
constexpr unsigned kFixedRows=1;
struct Catalog {
 Entry entries[kSlots];unsigned base=0;bool directories=false;uint8_t loaded=0;bool ready=false,failed=false;
 unsigned count()const{unsigned n=directories?kFixedRows:0;for(const auto& e:entries)n+=e.bytes!=0;return n;}
 unsigned source(unsigned row)const{if(directories){if(row<kFixedRows)return row;row-=kFixedRows;}for(unsigned i=0;i<kSlots;++i)if(entries[i].bytes&&!row--)return base+i+kFirstStored;return 0;}
 const char* name(unsigned row)const{if(row>=count())return "";const auto id=source(row);return directories&&id==0?"Saved sampler patch":entries[id-kFirstStored-base].name;}
 bool page(unsigned first,uint8_t* bytes)const{
  if(!ready||first%4||first+4>kSlots)return false;memset(bytes,0,4*kWireBytes);
  for(unsigned i=0;i<4;++i){const auto& e=entries[first+i];memcpy(bytes+i*kWireBytes,e.name,32);for(unsigned n=0;n<4;++n)bytes[i*kWireBytes+32+n]=e.bytes>>(8*n);}return true;
 }
 bool append(unsigned first,const uint8_t* bytes,unsigned count){
  if(first!=loaded||!count||count>4||first+count>kSlots)return false;
  Entry decoded[4];for(unsigned i=0;i<count;++i)if(!decodeEntry(bytes+i*kWireBytes,decoded[i]))return false;
  for(unsigned i=0;i<count;++i)entries[first+i]=decoded[i];loaded+=count;ready=loaded==kSlots;return true;
 }
};
}

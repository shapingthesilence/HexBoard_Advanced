#pragma once
#include "sample_protocol.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

// One stopped storage transaction, independent of file size. Only verified
// temporary files may be published by the owning store. File must be opened
// read/write; byte-identical retries never advance the checksum twice.
template<class File> struct BufferedAssetWriter {
 static constexpr unsigned kCapacity=4096;
 File file;
 std::unique_ptr<uint8_t[]> bytes;
 uint32_t expected=0,received=0,checksum=0,crc=~0u,flushed=0,writes=0;
 unsigned buffered=0,peak=0;
 uint32_t allocations=0,frees=0;
 unsigned workspaceBytes()const{return bytes?kCapacity:0;}
 void releaseWorkspace(){if(bytes){bytes.reset();++frees;}}
 void abort(){file.close();releaseWorkspace();expected=received=flushed=buffered=0;crc=~0u;}
 bool begin(File next,uint32_t length,uint32_t sum){
  abort();if(!next||!length)return false;
  bytes.reset(new(std::nothrow) uint8_t[kCapacity]);if(!bytes){next.close();return false;}++allocations;
  file=std::move(next);expected=length;checksum=sum;writes=peak=0;return true;
 }
 bool flush(){
  if(!buffered)return true;
  if(file.write(bytes.get(),buffered)!=buffered)return false;
  flushed+=buffered;buffered=0;++writes;return true;
 }
 bool append(uint32_t offset,const uint8_t* data,unsigned count){
  if(!file||!count||offset>received||offset>expected||count>expected-offset)return false;
  if(offset<received){
   if(count>received-offset)return false;
   uint8_t prior[256];unsigned at=0;
   while(at<count){
    const unsigned n=std::min<unsigned>(sizeof(prior),count-at);
    for(unsigned i=0;i<n;){
     const uint32_t pos=offset+at+i;const unsigned take=std::min<unsigned>(n-i,pos<flushed?flushed-pos:received-pos);
     if(pos<flushed){if(!file.seek(pos)||file.read(prior+i,take)!=int(take)){file.seek(flushed);return false;}}
     else memcpy(prior+i,bytes.get()+pos-flushed,take);
     i+=take;
    }
    if(memcmp(prior,data+at,n)){file.seek(flushed);return false;}at+=n;
   }
   return file.seek(flushed);
  }
  unsigned at=0;
  while(at<count){
   const unsigned n=std::min(count-at,kCapacity-buffered);
   memcpy(bytes.get()+buffered,data+at,n);
   for(unsigned i=0;i<n;++i)crc=SampleProtocol::byte(crc,data[at+i]);
   buffered+=n;received+=n;at+=n;peak=std::max(peak,buffered);
   if(buffered==kCapacity&&!flush())return false;
  }return true;
 }
 bool finish(){
  if(!file||received!=expected||~crc!=checksum||!flush())return false;
  file.flush();if(file.size()!=expected||!file.seek(0))return false;
  uint8_t check[256];uint32_t verified=~0u;
  for(uint32_t at=0;at<expected;){const unsigned n=std::min<uint32_t>(sizeof(check),expected-at);if(file.read(check,n)!=int(n))return false;for(unsigned i=0;i<n;++i)verified=SampleProtocol::byte(verified,check[i]);at+=n;}
  file.close();releaseWorkspace();return ~verified==checksum;
 }
};

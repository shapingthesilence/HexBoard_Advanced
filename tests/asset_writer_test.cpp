#include "../src/synth/asset_writer.h"
#include <cassert>
#include <vector>
#include <memory>
#include <iostream>
struct Disk {std::vector<uint8_t> bytes;bool failWrite=false,failRead=false;unsigned calls=0;};
struct File {
 std::shared_ptr<Disk> disk;unsigned at=0;
 explicit operator bool()const{return bool(disk);}
 unsigned write(const uint8_t* p,unsigned n){if(disk->failWrite)return 0;++disk->calls;if(at+n>disk->bytes.size())disk->bytes.resize(at+n);memcpy(disk->bytes.data()+at,p,n);at+=n;return n;}
 int read(uint8_t* p,unsigned n){if(disk->failRead||n>disk->bytes.size()-at)return 0;memcpy(p,disk->bytes.data()+at,n);at+=n;return n;}
 bool seek(unsigned n){if(n>disk->bytes.size())return false;at=n;return true;}
 unsigned size(){return disk->bytes.size();}void flush(){}void close(){disk.reset();}
};
static uint32_t checksum(const std::vector<uint8_t>& p){uint32_t c=~0u;for(auto b:p)c=SampleProtocol::byte(c,b);return ~c;}
int main(){
 static_assert(sizeof(BufferedAssetWriter<File>)<1024,"Idle writer must not retain its upload workspace");
 for(unsigned length:{128000u,134720u,1048576u,8u*1048576,32u*1048576}){
  std::vector<uint8_t> data(length);for(unsigned i=0;i<length;++i)data[i]=uint8_t(i*17+(i>>9));
  auto disk=std::make_shared<Disk>();BufferedAssetWriter<File> writer;
  assert(writer.begin(File{disk},length,checksum(data)));
  assert(writer.workspaceBytes()==4096&&writer.allocations==1&&writer.frees==0);
  for(unsigned at=0;at<length;){const unsigned n=std::min(256u,length-at);assert(!writer.append(at+1,data.data()+at,n));assert(writer.append(at,data.data()+at,n));assert(writer.append(at,data.data()+at,n));auto bad=data[at];data[at]^=1;assert(!writer.append(at,data.data()+at,n));data[at]=bad;at+=n;}
  assert(writer.finish()&&disk->bytes==data&&writer.peak==4096);
  assert(!writer.workspaceBytes()&&writer.allocations==writer.frees);
  assert(disk->calls==(length+4095)/4096);
 }
 auto disk=std::make_shared<Disk>();BufferedAssetWriter<File> writer;uint8_t data[4096]={};
 std::vector<uint8_t> expected(sizeof(data));const auto sum=checksum(expected);
 assert(writer.begin(File{disk},4096,sum));assert(!writer.finish());
 assert(!writer.append(0,data,4097));assert(writer.append(0,data,4096));
 disk->bytes[9]^=1;assert(!writer.finish());writer.abort();assert(!writer.append(0,data,1));
 disk=std::make_shared<Disk>();assert(writer.begin(File{disk},4096,sum));disk->failWrite=true;assert(!writer.append(0,data,4096));writer.abort();
 disk=std::make_shared<Disk>();assert(writer.begin(File{disk},4096,sum^1));assert(writer.append(0,data,4096)&&!writer.finish());
 disk=std::make_shared<Disk>();assert(writer.begin(File{disk},4096,sum));assert(writer.append(0,data,4096));disk->failRead=true;assert(!writer.finish());
 writer.abort();assert(!writer.workspaceBytes()&&writer.allocations==writer.frees);
 std::cout<<"Bounded asset writes, 32 MiB transfer, retry identity, readback CRC and storage failures passed\n";
}

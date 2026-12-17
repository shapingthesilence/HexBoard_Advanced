#include "../src/synth/serial_asset_protocol.h"
#include <cassert>
#include <vector>
#include <iostream>
using namespace SerialAssetProtocol;
int main(){
 for(unsigned n:{1u,256u,4096u}){
  std::vector<uint8_t> frame(kHeader+n+4);put(frame.data(),kMagic);put(frame.data()+4,123);put(frame.data()+8,32768);frame[12]=n;frame[13]=n>>8;frame[14]=2;
  for(unsigned i=0;i<n;++i)frame[kHeader+i]=uint8_t(i*17);
  put(frame.data()+frame.size()-4,crc(frame.data(),frame.size()-4));
  assert(valid(frame.data(),frame.size(),123,2));assert(!valid(frame.data(),frame.size()-1,123,2));assert(!valid(frame.data(),frame.size(),124,2));assert(!valid(frame.data(),frame.size(),123,1));
  frame[16]^=1;assert(!valid(frame.data(),frame.size(),123,2));frame[16]^=1;
  frame[15]=1;assert(!valid(frame.data(),frame.size(),123,2));frame[15]=0;
  frame[13]=17;assert(!header(frame.data(),123,2));
 }
 uint8_t ack[kReply];reply(ack,123,4096,0,180000);assert(u32(ack)==kAck&&u32(ack+4)==123&&u32(ack+8)==4096&&u32(ack+16)==180000&&u32(ack+20)==crc(ack,20));
 std::cout<<"Serial asset framing, generation/kind isolation, bounds and CRC passed\n";
}

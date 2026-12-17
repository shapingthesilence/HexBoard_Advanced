#include <cassert>
#include <algorithm>
#include <iostream>
#include <vector>
#include "../src/update/protocol.h"
using namespace AudioUpdateProtocol;
int main() {
  // Relay all 16 pages of a full diagnostic report, including a short final
  // page, without trusting inconsistent totals or out-of-frame lengths.
  for (uint32_t total : {2049u, 3073u, kDiagnosticBytes}) {
    uint32_t offset=0;
    for (unsigned page=0; offset<total; ++page) {
      assert(page<kDiagnosticPages); Frame reply;
      reply.arg0=offset; reply.arg1=total;
      reply.length=std::min<uint32_t>(sizeof(reply.data), total-offset);
      assert(validDiagnosticPage(reply,offset,total));
      Frame bad=reply; ++bad.arg0; assert(!validDiagnosticPage(bad,offset,total));
      bad=reply; ++bad.arg1; assert(!validDiagnosticPage(bad,offset,total));
      bad=reply; bad.length=257; assert(!validDiagnosticPage(bad,offset,total));
      offset+=reply.length;
    }
    Frame end; end.arg0=total; end.arg1=total; end.length=1;
    assert(!validDiagnosticPage(end,total,total));
  }
  Frame oversized; oversized.arg1=kDiagnosticBytes+1; oversized.length=256;
  assert(!validDiagnosticPage(oversized,0,kDiagnosticBytes+1));
  assert(crc32("123456789",9)==0xcbf43926);
  // The zero-tail CRC matches the full frame CRC for every payload length.
  static_assert(crcZeroBytes(0)==1u<<31,"x^0 is the multiplicative identity");
  for(uint32_t length=0;length<=256;++length){
    Frame z;z.sequence=0x9e3779b9u*length;z.op=Inputs;z.arg0=length*7;z.arg1=~length;z.length=length;
    for(uint32_t i=0;i<length;++i)z.data[i]=uint8_t(i*31+length);
    assert(crc32ZeroTail(z,length,crcZeroBytes(256-length))==crc32(&z,offsetof(Frame,crc)));
  }
  Frame request;request.sequence=41;request.op=Inputs;request.arg0=2;sealZeroTail<0>(request);assert(valid(request)&&validZeroTail<0>(request));
  Frame reply;reply.sequence=41;reply.length=17;reply.data[16]=9;seal(reply);assert(validZeroTail<17>(reply));
  reply.data[200]=1;seal(reply);assert(valid(reply)&&!validZeroTail<17>(reply)); // Nonzero padding needs the full check.
  reply.data[200]=0;seal(reply);reply.data[3]^=4;assert(!validZeroTail<17>(reply)&&!valid(reply));
  reply.data[3]^=4;reply.length=18;assert(!validZeroTail<17>(reply));
  assert(!validSize(0) && !validSize(255) && !validSize(kLimit+256) && validSize(kLimit));
  assert(kLimit==4*1024*1024-8192 && kLimit%4096==0);
  assert(kMainApplicationBytes>kLimit);
  FlashTransfer transfer;
  Frame f; f.op=Data; f.length=256; memset(f.data,0x5a,sizeof(f.data));seal(f);
  assert(transfer.append(f)==NotReady && transfer.begin(255,0)==BadSize);
  assert(transfer.begin(4352,1234)==Ok);
  f.data[0]^=1;assert(transfer.append(f)==BadFrame && transfer.received==0);f.data[0]^=1;
  assert(transfer.append(f)==Ok && transfer.received==256);
  assert(transfer.append(f)==BadOffset && transfer.received==256); // No duplicate programming.
  assert(transfer.check(1234)==NotReady);
  for(unsigned offset=256;offset<4096;offset+=256){f.arg0=offset;seal(f);assert(transfer.append(f)==Ok);}
  assert(transfer.sectorReady() && transfer.buffered==4096);
  f.arg0=4096;seal(f);assert(transfer.append(f)==BadOffset); // Must publish the previous sector first.
  transfer.buffered=0; // Successful ROM programming consumes the buffered sector.
  assert(transfer.append(f)==Ok && transfer.sectorReady());
  assert(transfer.check(1234)==NotReady); // Last partial sector must also reach flash.
  transfer.padSector();assert(transfer.sector[255]==0x5a && transfer.sector[256]==255 && transfer.sector[4095]==255);
  transfer.buffered=0;
  assert(transfer.check(1234)==Ok && transfer.check(1235)==BadCrc);
  assert(transfer.append(f)==BadOffset);
  assert(transfer.begin(kLimit,42)==Ok); // Same bounded storage for every valid image size.
  for(uint32_t offset=0;offset<kLimit;offset+=256){
    f.arg0=offset;seal(f);assert(transfer.append(f)==Ok);
    if(transfer.sectorReady())transfer.buffered=0;
  }
  assert(transfer.complete() && transfer.check(42)==Ok);
  assert(transfer.begin(0,0)==BadSize && transfer.append(f)==NotReady);
  std::cout << "Audio update CRC, sector bounds, ordered publication and commit gates passed\n";
}

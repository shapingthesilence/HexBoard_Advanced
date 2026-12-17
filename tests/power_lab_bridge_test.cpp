#include <cassert>
#include "../src/update/power_lab_bridge.h"

int main() {
  using namespace AudioUpdateProtocol;
  using namespace PowerLabBridge;
  const uint8_t line[]="led sample 32 255 0 0";
  assert(commandText(line,sizeof(line)-1));
  assert(!commandText(line,sizeof(line)));
  const uint8_t injected[]="led status\nbootloader";
  assert(!commandText(injected,sizeof(injected)-1));
  uint8_t large[kCommandBytes+1];
  memset(large,'a',sizeof(large));
  assert(commandText(large,kCommandBytes));
  assert(!commandText(large,sizeof(large)));

  Reply reply{};
  Frame first;
  first.op=kReplyOp;
  first.arg0=12;
  first.length=256;
  memset(first.data,'b',sizeof(first.data));
  seal(first);
  assert(valid(first)&&reply.accept(first,12));
  assert(reply.accept(first,12)); // Duplicate delivery does not append a second copy.
  assert(!reply.accept(first,13)&&reply.size==256);
  Frame wrong=first;
  wrong.arg1=257;
  assert(!reply.accept(wrong,12));
  wrong=first;
  wrong.arg1=kLastPage;
  assert(!reply.accept(wrong,12));
  wrong=first;
  wrong.data[0]='z';
  assert(!reply.accept(wrong,12));
  Frame last;
  last.arg0=12;
  last.arg1=256|kLastPage;
  last.length=1;
  last.data[0]='\n';
  assert(reply.accept(last,12)&&reply.complete&&reply.size==257);
  assert(reply.accept(last,12));
  assert(reply.data[256]=='\n');
  first.arg1=257;
  assert(!reply.accept(first,12));

  reply.reset();
  for(unsigned offset=0;offset<kReplyBytes;offset+=sizeof(first.data)){
    first.arg1=offset;
    assert(reply.accept(first,12));
  }
  first.arg1=kReplyBytes;
  assert(!reply.accept(first,12));
  assert(reply.size==kReplyBytes&&!reply.complete);
}

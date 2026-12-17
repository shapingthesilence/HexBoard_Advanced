#pragma once

#include "protocol.h"

namespace PowerLabBridge {
constexpr uint32_t kReplyOp=57;
constexpr uint8_t kVersion=1;
// Stopped Inputs: joystick 0-4, battery word 5-8, pedal 9-12, sample 13-16, CRATE 17-18.
constexpr unsigned kInputBytes=19,kCommandBytes=80,kReplyBytes=2048;
constexpr uint32_t kCommandLeaseMs=3000;
constexpr uint32_t kLastPage=1u<<31;

inline bool commandText(const uint8_t* bytes,unsigned size) {
  if(!size||size>kCommandBytes)return false;
  for(unsigned i=0;i<size;++i)if(bytes[i]<32||bytes[i]>126)return false;
  return true;
}

struct Reply {
  uint8_t data[kReplyBytes];
  unsigned size=0;
  bool complete=false;

  void reset(){size=0;complete=false;}
  bool accept(const AudioUpdateProtocol::Frame& frame,uint32_t ticket) {
    const uint32_t offset=frame.arg1&~kLastPage;
    if(!ticket||frame.arg0!=ticket||offset>size||frame.length>sizeof(frame.data)||
       frame.length>sizeof(data)-offset||(!frame.length&&!(frame.arg1&kLastPage)))return false;
    if(offset<size) {
      return frame.length<=size-offset&&
        bool(frame.arg1&kLastPage)==(complete&&offset+frame.length==size)&&
        !memcmp(data+offset,frame.data,frame.length);
    }
    if(complete)return !frame.length&&(frame.arg1&kLastPage);
    memcpy(data+size,frame.data,frame.length);
    size+=frame.length;
    complete=frame.arg1&kLastPage;
    return true;
  }
};
}

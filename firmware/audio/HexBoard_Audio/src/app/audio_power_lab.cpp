#include "audio_power_lab.h"
#include <Arduino.h>

namespace {
PowerLabBridge::Reply response;
char command[PowerLabBridge::kCommandBytes];
unsigned length=0,sent=0,chunks=0;
uint32_t ticket=0,started=0;
bool submitted=false;
const char* failure=nullptr;
constexpr uint32_t kReplyMs=30000;
}

namespace AudioPowerLab {
void submit(const char* text,bool music,Stream& out) {
  if(ticket){out.println("lab,result=busy");return;}
  if(music){out.println("lab,result=stop_instrument_first");return;}
  const auto count=strlen(text);
  if(count>sizeof(command)||!PowerLabBridge::commandText(reinterpret_cast<const uint8_t*>(text),count)){
    out.println("lab,result=invalid_command");return;
  }
  memcpy(command,text,count);length=count;
  ticket=micros()|1u;started=millis();sent=chunks=0;submitted=false;failure=nullptr;response.reset();
}

void offer(const AudioUpdateProtocol::Frame& request,AudioUpdateProtocol::Frame& reply) {
  if(!ticket||response.complete||failure||
     request.length!=1||request.data[0]!=PowerLabBridge::kVersion||
     millis()-started>=PowerLabBridge::kCommandLeaseMs)return;
  reply.arg0=ticket;
  memcpy(reply.data+PowerLabBridge::kInputBytes,command,length);
  reply.length=PowerLabBridge::kInputBytes+length;
  submitted=true;
}

bool accept(const AudioUpdateProtocol::Frame& frame) {
  return !failure&&response.accept(frame,ticket);
}

void serviceUsb() {
  if(!ticket)return;
  if(!Serial){ticket=0;return;}
  auto& out=Serial;
  if(!response.complete&&!failure) {
    if(millis()-started<(submitted?kReplyMs:PowerLabBridge::kCommandLeaseMs))return;
    failure=submitted?"main_reply_timeout":"main_unavailable";
  }

  // One bounded write per visit. An escaped chunk cannot be mistaken for a
  // native audio diagnostic or unsolicited codec/charger status line.
  if(!failure&&sent<response.size) {
    char line[64];
    unsigned used=snprintf(line,sizeof(line),"lab,data=%u,",chunks),next=sent;
    while(next<response.size&&used+5<sizeof(line)){
      const uint8_t c=response.data[next++];
      if(c=='\r')continue;
      if(c=='%'||c<=32||c>126){
        constexpr char hex[]="0123456789ABCDEF";
        line[used++]='%';line[used++]=hex[c>>4];line[used++]=hex[c&15];
      }else line[used++]=char(c);
    }
    line[used++]='\n';
    if(out.availableForWrite()>=int(used)){
      if(out.write(reinterpret_cast<const uint8_t*>(line),used)==used){sent=next;++chunks;}
    }
    return;
  }
  if(out.availableForWrite()<48)return;
  if(failure){out.print("lab,result=");out.println(failure);}
  else{out.print("lab,result=ok,chunks=");out.println(chunks);}
  ticket=0;
}
}

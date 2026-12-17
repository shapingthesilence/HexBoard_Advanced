#pragma once
// Explicit bench build only. No production routing or scanner injection.
#include <Arduino.h>
#include <hardware/uart.h>
#include <hardware/gpio.h>
#include <hardware/timer.h>
#include "../config/hardware.h"
#ifndef HEXBOARD_BENCH_PEER
#include "wired_io.h"
#endif
namespace TwoBoardBench {
inline bool initialized=false, active=false, driving=false;
inline uint32_t until=0, nextMidi=0, nextLink=0, previous=0;
inline uint32_t midiCount=0, linkCount=0, received=0, errors=0, overruns=0;
inline uint32_t lateMidi=0, lateLink=0, gap=0, rtt=0, sentAt=0;
inline uint8_t tx[16], rx[16], txPos=16, rxPos=0, midi[3], midiPos=0;
inline uint32_t replyAt=0;
__attribute__((always_inline)) inline uint16_t crc(const uint8_t* p, unsigned n) {
  uint16_t c=0xffff;
  while(n--) { c^=uint16_t(*p++)<<8; for(unsigned i=0;i<8;++i) c=c&0x8000 ? (c<<1)^0x1021 : c<<1; }
  return c;
}
__attribute__((always_inline)) inline void message(uint32_t n, uint8_t* p) {
  const uint8_t key=32+(n/5)%64;
  const uint8_t status[5]={0x90,0xa0,0xe0,0xb0,0x80};
  p[0]=status[n%5]; p[1]=n%5==3 ? 1 : n%5==2 ? n%128 : key;
  p[2]=n%5==4 ? 64 : 1+(n/128)%126;
}
inline void begin() {
  if(initialized) return;
#ifndef HEXBOARD_BENCH_PEER
  WiredIo::begin();
#else
  using namespace HexBoardHardware;
  pinMode(kPinLinkDe,OUTPUT); digitalWrite(kPinLinkDe,LOW);
  pinMode(kPinLinkTermination,OUTPUT); digitalWrite(kPinLinkTermination,HIGH);
  gpio_set_function(kPinLinkTx,GPIO_FUNC_UART); gpio_set_function(kPinLinkRx,GPIO_FUNC_UART);
  // RP2350 GPIO26/27 use the auxiliary TX/RX function, not RTS/CTS.
  gpio_set_function(kPinMidiTx,GPIO_FUNC_UART_AUX); gpio_set_function(kPinMidiRx,GPIO_FUNC_UART_AUX);
  uart_init(uart0,115200); uart_init(uart1,31250);
  uart_set_fifo_enabled(uart0,true); uart_set_fifo_enabled(uart1,true);
#endif
  initialized=true;
}
inline void status() {
  Serial.printf("twoboard,active=%u,midi=%lu,link=%lu,received=%lu,errors=%lu,overruns=%lu,midi_late_us=%lu,link_late_us=%lu,service_gap_us=%lu,rtt_max_us=%lu,link1_raw=%u\n",
    active,midiCount,linkCount,received,errors,overruns,lateMidi,lateLink,gap,rtt,digitalRead(HexBoardHardware::kPinLinkSense1));
}
inline void start() {
  begin(); midiCount=linkCount=received=errors=overruns=lateMidi=lateLink=gap=rtt=0;
  rxPos=midiPos=0; txPos=16; replyAt=0;
  #ifdef HEXBOARD_BENCH_PEER
  while(uart_is_readable(uart0)) (void)uart_get_hw(uart0)->dr; while(uart_is_readable(uart1)) (void)uart_get_hw(uart1)->dr;
#else
  uint8_t discarded; while(WiredIo::readLink(discarded)){}
#endif
  const uint32_t now=time_us_32(); nextMidi=nextLink=now+10000; previous=now; until=now+60000000; active=true;
}
inline bool command(const char* name, char*& tail) {
  if(strcmp(name,"twoboard")) return false;
  char* a=strtok_r(nullptr," \t",&tail);
  if(a&&!strcmp(a,"start")) start();
  else if(a&&!strcmp(a,"stop")) active=false;
  status(); return true;
}
__attribute__((always_inline)) inline void packet(uint32_t n) {
  tx[0]=0xa5; tx[1]=0x5a; tx[2]=1;
  for(unsigned i=0;i<4;++i) tx[3+i]=n>>(8*i);
  for(unsigned i=7;i<14;++i) tx[i]=uint8_t(n+i*17);
  uint16_t c=crc(tx,14); tx[14]=c; tx[15]=c>>8; txPos=0;
}
inline void __attribute__((noinline, section(".time_critical.two_board_service"))) service() {
  if(!initialized) return;
  uint32_t now=time_us_32();
  if(active) { uint32_t g=now-previous; if(g>gap) gap=g; previous=now; }
  // Drain bounded bytes; RE# stays enabled, so discard local TX echo.
  for(unsigned i=0;i<64;++i) {
    uint8_t b;
#ifdef HEXBOARD_BENCH_PEER
    if(!uart_is_readable(uart0)) break;
    uint32_t raw=uart_get_hw(uart0)->dr; if(raw&0xf00) { if(raw&0x800) ++overruns; ++errors; } b=raw; if(driving) continue;
#else
    if(!WiredIo::readLink(b)) break;
#endif
    if(rxPos==0 && b!=0xa5) continue;
    if(rxPos==1 && b!=0x5a) { rxPos=b==0xa5 ? 1 : 0; continue; }
    rx[rxPos++]=b;
    if(rxPos==16) {
      rxPos=0;
      if(crc(rx,14)!=(uint16_t(rx[14])|(uint16_t(rx[15])<<8))) { ++errors; continue; }
      uint32_t n=0; for(unsigned j=0;j<4;++j) n|=uint32_t(rx[3+j])<<(8*j);
#ifdef HEXBOARD_BENCH_PEER
      if(rx[2]!=1 || n!=received) ++errors;
      ++received; memcpy(tx,rx,16); tx[2]=2; uint16_t c=crc(tx,14); tx[14]=c; tx[15]=c>>8;
      // Main releases DE from the UART completion timer (20-us margin).
      // Keep a 100-us guard; the old 2-ms polled-foreground workaround is gone.
      replyAt=now+100;
#else
      if(rx[2]!=2 || n!=received) ++errors;
      ++received; uint32_t elapsed=now-sentAt; if(elapsed>rtt) rtt=elapsed;
#endif
    }
  }
#ifdef HEXBOARD_BENCH_PEER
  for(unsigned i=0;i<64 && uart_is_readable(uart1);++i) {
    uint32_t raw=uart_get_hw(uart1)->dr; if(raw&0xf00) { if(raw&0x800) ++overruns; ++errors; } uint8_t b=raw;
    if(b>=0xf8) continue;
    if(b&0x80) { if(midiPos) ++errors; midiPos=0; }
    midi[midiPos++]=b;
    if(midiPos==3) { uint8_t expected[3]; message(midiCount,expected); if(midi[0]!=expected[0] || midi[1]!=expected[1] || midi[2]!=expected[2]) ++errors; ++midiCount; midiPos=0; }
  }
  if(replyAt && int32_t(now-replyAt)>=0 && !driving) { txPos=0; replyAt=0; ++linkCount; }
#else
  if(active && int32_t(now-until)>=0) active=false;
  if(active && int32_t(now-nextMidi)>=0) {
    uint32_t late=now-nextMidi; if(late>lateMidi) lateMidi=late;
    uint8_t p[3]; message(midiCount,p);
    // Idle FIFO has space for all three bytes; never wait for wire completion.
    if(!WiredIo::midi(p,3)) { ++errors; return; }
    ++midiCount; nextMidi+=2000;
  }
  if(active && int32_t(now-nextLink)>=0 && !WiredIo::linkBusy() && txPos==16) {
    uint32_t late=now-nextLink; if(late>lateLink) lateLink=late;
    if(linkCount!=received) ++errors;
    packet(linkCount);
    if(WiredIo::link(tx,16)) { ++linkCount;txPos=16;sentAt=now;nextLink+=10000; }
  }
#endif
#ifdef HEXBOARD_BENCH_PEER
  if(txPos<16 && !driving) { gpio_put(HexBoardHardware::kPinLinkDe,true); driving=true; }
  for(unsigned i=0;i<16 && txPos<16 && uart_is_writable(uart0);++i) uart_putc_raw(uart0,tx[txPos++]);
  if(driving && txPos==16 && !(uart_get_hw(uart0)->fr & UART_UARTFR_BUSY_BITS)) {
    for(unsigned i=0;i<32 && uart_is_readable(uart0);++i) (void)uart_get_hw(uart0)->dr;
    gpio_put(HexBoardHardware::kPinLinkDe,false); driving=false;
  }
#endif
}
}

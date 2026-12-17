#pragma once
#include <stdint.h>
#include <stddef.h>
#include <vector>
struct FakeAudioWire {
 uint8_t regs[4][128] = {};
 uint8_t page=0, reg=0;
 uint32_t clock=100000;
 void setClock(uint32_t hz){clock=hz;}
 bool fail=false;
 int shortRead=-1;
 std::vector<uint8_t> tx;
 void beginTransmission(unsigned) { tx.clear(); }
 void write(uint8_t v) { tx.push_back(v); }
 uint8_t endTransmission() {
  if(fail) return 2;
  reg=tx[0];
  if(tx.size()==2) {
   if(reg==0) page=tx[1];
   else regs[page][reg]=tx[1];
  }
  return 0;
 }
 size_t requestFrom(uint8_t, size_t n) { return shortRead>=0?shortRead:n; }
 int read() { return reg==0?page:regs[page][reg]; }
};
inline FakeAudioWire Wire;

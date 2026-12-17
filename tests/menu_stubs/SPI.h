#pragma once
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#define NOPIN 255
#define MSBFIRST 1
#define SPI_MODE0 0
struct SPISettings {SPISettings(unsigned,unsigned,unsigned){}};
struct FakeSpi {
 bool pending=false,reject=false,transaction=false;
 unsigned attempts=0,aborts=0;
 const uint8_t* active=nullptr;
 std::vector<uint8_t> copy,commands;
 void setRX(unsigned pin){assert(pin==NOPIN);}
 void setSCK(unsigned){} void setTX(unsigned){} void begin(){}
 void beginTransaction(SPISettings){assert(!transaction);transaction=true;}
 void endTransaction(){assert(transaction);transaction=false;}
 uint8_t transfer(uint8_t value){assert(!pending);commands.push_back(value);return 0;}
 bool transferAsync(const void* data,void*,unsigned n){
   assert(!pending&&transaction);++attempts;if(reject)return false;
   active=static_cast<const uint8_t*>(data);copy.assign(active,active+n);pending=true;return true;
 }
 bool finishedAsync(){return !pending;}
 void abortAsync(){++aborts;pending=false;}
 void complete(){assert(pending);assert(!memcmp(active,copy.data(),copy.size()));pending=false;}
};
inline FakeSpi SPI1;

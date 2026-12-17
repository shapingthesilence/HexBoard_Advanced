#include "console_output.h"
#include "serial_asset.h"
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/timer.h>
#include <USB.h>
#include <pico/mutex.h>
#include <tusb.h>
#include "main_scheduler.h"
namespace {
constexpr unsigned capacity=8192; // Commands print at most a few KiB; console_dropped reports any overflow.
uint8_t bytes[capacity];
unsigned head=0,tail=0,count=0;
uint8_t input[256];
unsigned inputHead=0,inputTail=0,inputCount=0;
uint32_t lost=0;
unsigned quantum=0;
uint32_t checkpoint=0;
ConsoleOutput::Buffer output;
}
namespace ConsoleOutput {
Buffer& stream() { return output; }
void Buffer::begin(unsigned long baud) { Serial.begin(baud); }
int Buffer::available() { return inputCount; }
int Buffer::read() { if(!inputCount)return -1;const uint8_t b=input[inputTail];inputTail=(inputTail+1)%256;--inputCount;return b; }
int Buffer::peek() { return inputCount?input[inputTail]:-1; }
Buffer::operator bool() { return tud_cdc_connected(); }
int Buffer::availableForWrite() { return capacity-count; }
size_t __not_in_flash_func(Buffer::write)(uint8_t byte) {
  if(SerialAsset::active())return 0; // Dedicated binary session; diagnostics resume after DTR closes.
  if((++quantum&31)==0 && time_us_32()-checkpoint>=100) {
    checkpoint=time_us_32();MainScheduler::serviceUrgent();
  }
  if (count==capacity) { ++lost; return 0; }
  bytes[head]=byte; head=(head+1)%capacity; ++count; return 1;
}
void service() {
  if(!mutex_try_enter(&USB.mutex,nullptr))return;
  // The core's USB IRQ services TinyUSB. Don't call tud_task repeatedly while
  // reading/formating a command, and never wait for host endpoint credit.
  const bool connected=tud_cdc_connected();
  if(!connected&&SerialAsset::active()){tud_cdc_read_flush();SerialAsset::disconnected();inputHead=inputTail=inputCount=0;}
  unsigned n=tud_cdc_available();
  if(!connected){tud_cdc_read_flush();n=0;}
  if(SerialAsset::active()){
    // Drain the core's complete 256-byte CDC FIFO during paused bulk work.
    // Reading only one USB packet per scheduler slice throttles the host.
    uint8_t chunk[256];if(n>sizeof(chunk))n=sizeof(chunk);
    if(n){n=tud_cdc_read(chunk,n);SerialAsset::receive(chunk,n);}
    n=0;
  }
  if(n>64)n=64;
  if(n>256-inputCount)n=256-inputCount;
  if(n>256-inputHead)n=256-inputHead;
  if(n){n=tud_cdc_read(input+inputHead,n);inputHead=(inputHead+n)%256;inputCount+=n;}
  n=tud_cdc_connected()?tud_cdc_write_available():0;
  if (n>64) n=64;
  if (n>count) n=count;
  if (n>capacity-tail) n=capacity-tail;
  if(n){const unsigned written=tud_cdc_write(bytes+tail,n);tail=(tail+written)%capacity;count-=written;tud_cdc_write_flush();}
  mutex_exit(&USB.mutex);
}
bool writeBinary(const uint8_t* data,unsigned size){
 if(size>capacity-count)return false;
 for(unsigned i=0;i<size;++i){bytes[head]=data[i];head=(head+1)%capacity;++count;}return true;
}
void Buffer::flush() {
  const uint32_t start=time_us_32();
  while(count && Serial && time_us_32()-start<25000) service();
  Serial.flush();
}
uint32_t dropped() { return lost; }
}
#else
namespace ConsoleOutput { void service() {} uint32_t dropped() { return 0; } }
#endif

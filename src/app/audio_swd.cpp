#include "audio_swd.h"
#include "device_menu.h"
#include "board_bringup.h"
#include "../config/hardware.h"
#include "../update/protocol.h"
#include "../update/swd_call.h"
#include <hardware/gpio.h>
#include <hardware/timer.h>
#include <initializer_list>
#if defined(HEXBOARD_BUNDLE)
#include "audio_loader.h"
#endif

// RP2350 ADIv6: Cortex-M33 APs 0x2000/0x4000, RP-AP 0x80000.
// APv2 MEM-AP registers are at +0xd00 (not the RP2040 APv1 addresses).
namespace {
using namespace HexBoardHardware;
constexpr uint32_t kRam = 0x20000000, kBuffer = 0x20001000;
constexpr uint32_t kDhcsr = 0xe000edf0;
const char* error = "none";
const char* lastFailure = "none";
uint32_t apBase = 0x2000;
Stream* trace = nullptr;
uint32_t memoryAddress = 0, transferValue = 0;
uint8_t transferRegister = 0, transferAck = 0;
bool transferAp = false, transferRead = false;
const char* stage = "connect";

void clockBit(bool bit) {
  gpio_put(kPinAudioSwclk, false); gpio_put(kPinAudioSwdio, bit);
  busy_wait_us_32(1); gpio_put(kPinAudioSwclk, true); busy_wait_us_32(1);
}
bool readBit() {
  gpio_put(kPinAudioSwclk, false); busy_wait_us_32(1);
  gpio_put(kPinAudioSwclk, true); const bool bit = gpio_get(kPinAudioSwdio);
  busy_wait_us_32(1); return bit;
}
void writeBits(uint32_t value, unsigned count) { for (unsigned i = 0; i < count; ++i) clockBit((value >> i) & 1u); }
uint32_t readBits(unsigned count) { uint32_t value = 0; for (unsigned i = 0; i < count; ++i) value |= uint32_t(readBit()) << i; return value; }
void turnToRead() { gpio_set_dir(kPinAudioSwdio, GPIO_IN); readBit(); }
void turnToWrite() { readBit(); gpio_put(kPinAudioSwdio, false); gpio_set_dir(kPinAudioSwdio, GPIO_OUT); }
void resetLine() { gpio_set_dir(kPinAudioSwdio, GPIO_OUT); writeBits(~0u,32); writeBits(~0u,32); writeBits(0,8); }
bool transfer(bool ap, bool read, uint8_t address, uint32_t& data) {
  transferAp=ap;transferRead=read;transferRegister=address;transferAck=0;transferValue=read?0:data;
  const uint8_t bits = uint8_t(ap) | (uint8_t(read) << 1) | (address & 0x0c);
  const uint8_t header = 0x81 | (bits << 1) | (__builtin_parity(bits) << 5);
  for (unsigned retry = 0; retry < 100; ++retry) {
    writeBits(header, 8); turnToRead();
    const uint32_t ack = readBits(3);
    transferAck=ack;
    if (ack != 1) {
      turnToWrite(); writeBits(0,8);
      if (ack == 2) { busy_wait_us_32(10); continue; }
      error = ack == 4 ? "swd_fault" : "swd_no_ack"; return false;
    }
    if (read) {
      data = readBits(32); const bool parity = readBit();
      transferValue=data;
      turnToWrite(); writeBits(0,8);
      if (parity != bool(__builtin_parity(data))) { error = "swd_parity"; return false; }
    } else {
      turnToWrite(); writeBits(data,32); clockBit(__builtin_parity(data)); writeBits(0,8);
    }
    return true;
  }
  error = "swd_wait_timeout"; return false;
}
bool dpWrite(uint8_t reg, uint32_t value) { return transfer(false,false,reg,value); }
bool dpRead(uint8_t reg, uint32_t& value) { return transfer(false,true,reg,value); }
bool select(uint32_t address) { return dpWrite(8,address & ~15u); }
bool apWriteAt(uint32_t address, uint32_t value) {
  uint32_t discard;
  return select(address) && transfer(true,false,address & 12u,value) && dpRead(12,discard);
}
bool apReadAt(uint32_t address, uint32_t& value) {
  uint32_t discard;
  return select(address) && transfer(true,true,address & 12u,discard) && dpRead(12,value);
}
bool memWrite(uint32_t address, uint32_t value) {
  memoryAddress=address;
  return apWriteAt(apBase+0xd04,address) && apWriteAt(apBase+0xd0c,value);
}
bool memRead(uint32_t address, uint32_t& value) {
  memoryAddress=address;
  return apWriteAt(apBase+0xd04,address) && apReadAt(apBase+0xd0c,value);
}
bool halfRead(uint32_t address, uint16_t& value) {
  uint32_t word;
  if (!memRead(address & ~3u,word)) return false;
  value = word >> ((address & 2u)*8); return true;
}
bool waitBits(uint32_t address, uint32_t mask, uint32_t expected, uint32_t timeout) {
  const uint32_t start = millis(); uint32_t value;
  do {
    if (!memRead(address,value)) return false;
    if ((value & mask) == expected) return true;
    delay(1);
  } while (millis()-start < timeout);
  error = "swd_core_timeout"; return false;
}
bool coreWrite(uint8_t reg, uint32_t value) {
  return memWrite(kDhcsr+8,value) && memWrite(kDhcsr+4,0x10000u|reg) && waitBits(kDhcsr,1u<<16,1u<<16,100);
}
bool coreRead(uint8_t reg, uint32_t& value) {
  return memWrite(kDhcsr+4,reg) && waitBits(kDhcsr,1u<<16,1u<<16,100) && memRead(kDhcsr+8,value);
}
bool call(uint32_t function, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t& result, uint32_t timeout = 3000) {
  if (!(function & 1u) || function >= 0x10000) { error = "swd_invalid_rom_function"; return false; }
  if (!coreWrite(0,a) || !coreWrite(1,b) || !coreWrite(2,c) || !coreWrite(3,d) || !coreWrite(4,function) ||
      !coreWrite(13,0x20080000) || !coreWrite(16,0x01000000) || !coreWrite(15,kRam|1u) ||
      !memWrite(kDhcsr,0xa05f0001) || !waitBits(kDhcsr,1u<<17,1u<<17,timeout)) return false;
  uint32_t pc;
  if (!coreRead(15,pc)) return false;
  if ((pc & ~1u) != kRam+kReturnOffset) {
    if (trace) {
      trace->print("swd,call_pc="); trace->print(pc,HEX);
      trace->print(",function="); trace->print(function,HEX);
      uint32_t value=0; coreRead(16,value); trace->print(",xpsr="); trace->print(value,HEX);
      memRead(0xe000ed28,value); trace->print(",cfsr="); trace->print(value,HEX);
      memRead(0xe000ed2c,value); trace->print(",hfsr="); trace->print(value,HEX);
      coreRead(13,value); uint32_t faultpc=0; memRead(value+24,faultpc);
      trace->print(",stacked_pc="); trace->println(faultpc,HEX);
    }
    error = "swd_rom_call_fault"; return false;
  }
  return coreRead(0,result);
}
bool connect(uint32_t& id) {
  error = "none";
  stage="connect";memoryAddress=0;transferValue=0;
  gpio_init(kPinAudioSwclk); gpio_set_dir(kPinAudioSwclk, GPIO_OUT);
  gpio_init(kPinAudioSwdio); gpio_set_dir(kPinAudioSwdio, GPIO_OUT);
  resetLine(); writeBits(0xe79e,16); resetLine();
  if (!dpRead(0,id)) {
    // Arm selection alert, dormant-to-SWD activation.
    gpio_set_dir(kPinAudioSwdio, GPIO_OUT); writeBits(0xff,8);
    for (uint32_t word : {0x6209f392u,0x86852d95u,0xe3ddafe9u,0x19bc0ea2u}) writeBits(word,32);
    writeBits(0,4); writeBits(0x1a,8); resetLine();
    if (!dpRead(0,id)) return false;
  }
  if (id != 0x4c013477) { error = "swd_not_rp2350"; return false; }
  // Set SELECT1=0 through DP bank 5, then return to DP bank 0.
  if (!dpWrite(8,5) || !dpWrite(4,0) || !dpWrite(8,0) || !dpWrite(0,0x1e) || !dpWrite(4,0x50000000)) return false;
  const uint32_t start = millis(); uint32_t power;
  do {
    if (!dpRead(4,power)) return false;
    if ((power & 0xa0000000) == 0xa0000000) return true;
    delay(1);
  } while (millis()-start < 1000);
  error = "swd_debug_power_timeout"; return false;
}
bool prepare() {
  stage="rescue";
  // Rescue stops both cores in ROM even when flash is blank or damaged.
  if (!apWriteAt(0x80000,0x80000000) || !apWriteAt(0x80000,0)) return false;
  delay(20);
  if (!dpWrite(0,0x1e) || !dpWrite(4,0x50000000)) return false;
  for (uint32_t base : {0x4000u,0x2000u}) {
    stage=base==0x4000?"halt_core1":"halt_core0";
    apBase = base;
    if (!apWriteAt(apBase+0xd00,0xa3000002) || !memWrite(kDhcsr,0xa05f0003) || !waitBits(kDhcsr,1u<<17,1u<<17,1000)) return false;
  }
  // Rescue ROM can leave SRAM execute-never in its MPU configuration.
  // This maintenance context is discarded by the final hardware reset.
  uint32_t mpu=0;
  stage="read_mpu";
  if (!memRead(0xe000ed94,mpu)) return false;
  if (trace) { trace->print("swd,mpu_before="); trace->println(mpu,HEX); }
  stage="disable_mpu";if(!memWrite(0xe000ed94,0))return false;
  stage="clear_cfsr";if(!memWrite(0xe000ed28,0xffffffff))return false;
  stage="clear_hfsr";if(!memWrite(0xe000ed2c,0xffffffff))return false;
  stage="set_control";if(!coreWrite(20,1))return false;
  uint32_t magic;
  stage="rom_identity";if (!memRead(0x10,magic)) return false;
  if ((magic & 0xffffff) != 0x02754d) { error = "swd_rom_identity"; return false; }
  for (uint32_t i=0; i<sizeof(kCallStub); i+=4) {
    stage="write_call_stub";
    uint32_t word = 0; memcpy(&word,kCallStub+i,4);
    if (!memWrite(kRam+i,word)) return false;
  }
  return true;
}
bool symbol(const char* tag, uint32_t& address) {
  uint16_t lookup;
  if (!halfRead(0x16,lookup)) return false; // RP2350 Arm ROM lookup pointer.
  return call(lookup,uint8_t(tag[0])|(uint32_t(uint8_t(tag[1]))<<8),4,0,0,address) && address && address < 0x10000 && (address & 1);
}
void release() {
  // Clear core halt requests before pulsing RUN so a probe never leaves the
  // existing audio firmware stopped in debug after the test.
  for (uint32_t base : {0x2000u,0x4000u}) {
    apBase=base;
    apWriteAt(apBase+0xd00,0xa3000002);
    memWrite(kDhcsr,0xa05f0000);
  }
  gpio_set_dir(kPinAudioSwdio,GPIO_IN); gpio_set_dir(kPinAudioSwclk,GPIO_IN);
  BoardBringup::resetAudio();
}
void fail(Stream& out) {
  lastFailure=error;out.print("swd,result=fail,reason=");out.print(error);
  out.print(",stage=");out.print(stage);out.print(",memory_address=");out.print(memoryAddress,HEX);
  out.print(",port=");out.print(transferAp?"ap":"dp");out.print(",read=");out.print(transferRead);
  out.print(",register=");out.print(transferRegister,HEX);out.print(",ack=");out.print(transferAck);
  out.print(",read_value=");out.print(transferValue,HEX);
  out.print(",run_raw=");out.print(gpio_get(kPinAudioRun));
  out.print(",audio_irq_raw=");out.println(gpio_get(kPinAudioIrq));release();
}
}
namespace AudioSwd {
const char* lastError() { return lastFailure; }
void diagnose(Stream& out) {
  trace=&out;uint32_t id=0;
  if(!connect(id)){fail(out);return;}
  apBase=0x2000;stage="diagnostic_halt";
  if(!apWriteAt(apBase+0xd00,0xa3000002)||!memWrite(kDhcsr,0xa05f0003)||!waitBits(kDhcsr,1u<<17,1u<<17,1000)){fail(out);return;}
  const uint8_t registers[]={15,16,2,3,13};
  const char* labels[]={"pc","xpsr","r2","r3","sp"};uint32_t stack=0;
  for(unsigned i=0;i<5;++i){
    stage=labels[i];uint32_t value=0;
    if(!coreRead(registers[i],value)){fail(out);return;}
    out.print("swd,core_register=");out.print(labels[i]);out.print(",value=");out.println(value,HEX);
    if(i==4)stack=value;
  }
  // A failed or invalid SP cannot be used to manufacture a fault frame.
  if(stack>=0x20000000&&stack<=0x20081fe0){
    stage="read_stack";
    for(unsigned i=0;i<256&&stack+i*4<0x20082000;++i){uint32_t value=0;if(!memRead(stack+i*4,value)){fail(out);return;}out.print("swd,stack_word=");out.print(i);out.print(",value=");out.println(value,HEX);}
  }
  // Include the scratch-X floor to expose data overwritten by a deep stack.
  for(uint32_t address:{0xe000ed28u,0xe000ed2cu,0xe000ed38u,0x20080000u,0x20080004u,0x10000000u,0x10003000u,0x10003004u,0x1000300cu,0x40020008u,0x40010048u,0x4008800cu,0xd0000010u,0x4002805cu}){
    stage="diagnostic_memory";uint32_t value=0;
    if(!memRead(address,value)){fail(out);return;}
    out.print("swd,read_ok=1,address=");out.print(address,HEX);out.print(",value=");out.println(value,HEX);
  }
  release();
}
void probe(Stream& out) {
  trace = &out;
  uint32_t id;
  BoardBringup::setDacReleased(false);
  if (!connect(id) || !prepare()) { fail(out); return; }
  uint32_t cpuid;
  if (!memRead(0xe000ed00,cpuid)) { fail(out); return; }
  release();
  out.print("swd,result=pass,dpidr="); out.print(id,HEX);
  out.print(",cpuid="); out.print(cpuid,HEX); out.println(",audio_reset=1,flash_written=0");
}
bool bootstrap(Stream& out) {
  trace = &out;
#if !defined(HEXBOARD_BUNDLE)
  out.println("swd,result=fail,reason=no_embedded_loader_build_compile_bundle");
  return false;
#else
  uint32_t id;
  BoardBringup::setDacReleased(false);
  if (!connect(id) || !prepare()) { fail(out); return false; }
  // Calling the ROM lookup also runs the RCP initialization in our trampoline.
  uint32_t flush;
  stage="rom_lookup";if (!symbol("FC",flush)) { fail(out); return false; }
  stage="write_loader";for (uint32_t i=0;i<sizeof(AudioLoader::bytes);i+=4) {
    if((i&255)==0)DeviceMenu::serviceAudioUpdate();
    uint32_t word; memcpy(&word,AudioLoader::bytes+i,4);
    if (!memWrite(AudioLoader::address+i,word)) { fail(out); return false; }
  }
  stage="verify_loader";for (uint32_t i=0;i<sizeof(AudioLoader::bytes);i+=4) {
    if((i&255)==0)DeviceMenu::serviceAudioUpdate();
    uint32_t actual,expected; memcpy(&expected,AudioLoader::bytes+i,4);
    if (!memRead(AudioLoader::address+i,actual) || actual!=expected) { error="swd_loader_ram_verify"; fail(out); return false; }
  }
  stage="start_loader";if (!coreWrite(13,0x20080000) || !coreWrite(16,0x01000000) || !coreWrite(15,AudioLoader::address|1u) || !memWrite(kDhcsr,0xa05f0001)) {
    fail(out); return false;
  }
  gpio_set_dir(kPinAudioSwdio,GPIO_IN); gpio_set_dir(kPinAudioSwclk,GPIO_IN);
  out.print("swd,result=pass,test=ram_loader,bytes="); out.println(sizeof(AudioLoader::bytes));
  return true;
#endif
}
}

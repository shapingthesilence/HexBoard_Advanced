// No flash, USB, Arduino runtime, heap, interrupts or second-core work.
// Loaded by main over SWD into SRAM at 0x20060000. Payload staging uses a
// single 4 KiB sector buffer; SPI handoff and SWD use this same implementation.
#include <stddef.h>
#include <stdint.h>
#define _u(x) x##u
#include <hardware/regs/addressmap.h>
#include <hardware/regs/clocks.h>
#include <hardware/regs/resets.h>
#include <hardware/regs/spi.h>
#include <hardware/regs/sio.h>
#include <hardware/regs/io_bank0.h>
#include <hardware/regs/pads_bank0.h>
#include "../../src/config/hardware.h"
#include "../../src/update/protocol.h"
#include "../../src/update/flash_writer.h"

extern "C" void* memcpy(void* dst, const void* src, size_t n) {
  auto* d=static_cast<volatile uint8_t*>(dst); auto* s=static_cast<const uint8_t*>(src);
  for (size_t i=0;i<n;++i) d[i]=s[i]; return dst;
}
extern "C" void* memset(void* dst, int value, size_t n) {
  auto* d=static_cast<volatile uint8_t*>(dst); for (size_t i=0;i<n;++i) d[i]=value; return dst;
}
extern "C" void __aeabi_memclr4(void* dst, size_t n) { memset(dst,0,n); }
extern "C" void __aeabi_memcpy(void* dst,const void* src,size_t n) { memcpy(dst,src,n); }
namespace {
using namespace HexBoardAudioHardware;
using namespace AudioUpdateProtocol;
volatile uint32_t& reg(uint32_t address) { return *reinterpret_cast<volatile uint32_t*>(address); }
void pin(uint32_t number,uint32_t function,bool output=false) {
  reg(IO_BANK0_BASE+IO_BANK0_GPIO0_CTRL_OFFSET+number*8)=function;
  reg(PADS_BANK0_BASE+PADS_BANK0_GPIO0_OFFSET+number*4)=PADS_BANK0_GPIO0_IE_BITS|0x30; // input enable, no isolation
  if (output) reg(SIO_BASE+SIO_GPIO_OE_SET_OFFSET)=1u<<number;
}
void ready(bool high) { reg(SIO_BASE+(high?SIO_GPIO_OUT_SET_OFFSET:SIO_GPIO_OUT_CLR_OFFSET))=1u<<kPinAudioIrq; }
}
extern "C" [[noreturn]] __attribute__((section(".entry"))) void loader_start() {
  using namespace HexBoardAudioHardware; using namespace AudioUpdateProtocol;
  __asm volatile("cpsid i" ::: "memory");
  const uint32_t mask=RESETS_RESET_SPI1_BITS|RESETS_RESET_IO_BANK0_BITS|RESETS_RESET_PADS_BANK0_BITS;
  // SPI RESET_DONE cannot assert until its peripheral clock is running.
  reg(CLOCKS_BASE+CLOCKS_CLK_PERI_CTRL_OFFSET)=CLOCKS_CLK_PERI_CTRL_ENABLE_BITS; // clk_sys
  reg(RESETS_BASE+0x2000)=mask; // reset FIFOs when entered from running firmware
  reg(RESETS_BASE+0x3000)=mask; // Atomic reset clear
  while ((reg(RESETS_BASE+RESETS_RESET_DONE_OFFSET)&mask)!=mask) {}
  reg(SIO_BASE+SIO_GPIO_OUT_CLR_OFFSET)=(1u<<kPinAudioIrq)|(1u<<kPinChargeEnable);
  pin(kPinAudioIrq,5,true); pin(kPinChargeEnable,5,true); pin(kPinMainIrq,5);
  pin(kPinMainMosi,1); pin(kPinMainMiso,1); pin(kPinMainSck,1); pin(kPinMainCs,1);
  reg(SPI1_BASE+SPI_SSPCR1_OFFSET)=0;
  reg(SPI1_BASE+SPI_SSPCR0_OFFSET)=7|(kSpiMode & 1 ? SPI_SSPCR0_SPH_BITS : 0); // 8 bits, mode 1: continuous CS across packet
  reg(SPI1_BASE+SPI_SSPCPSR_OFFSET)=2;
  reg(SPI1_BASE+SPI_SSPCR1_OFFSET)=SPI_SSPCR1_MS_BITS|SPI_SSPCR1_SSE_BITS;
  while(reg(SIO_BASE+SIO_GPIO_IN_OFFSET)&(1u<<kPinMainIrq)) {}
  Frame request,reply; seal(reply);
  FlashTransfer staging;
  auto rom=AudioFlashWriter::resolve();
  while (true) {
    auto* rx=reinterpret_cast<uint8_t*>(&request);
    const auto* tx=reinterpret_cast<const uint8_t*>(&reply);
    size_t sent=0,got=0;
    // Fill FIFO before asserting ready; keep filling as the master clocks.
    while (sent<sizeof(Frame) && (reg(SPI1_BASE+SPI_SSPSR_OFFSET)&SPI_SSPSR_TNF_BITS)) reg(SPI1_BASE+SPI_SSPDR_OFFSET)=tx[sent++];
    ready(true);
    while (got<sizeof(Frame)) {
      if (sent<sizeof(Frame) && (reg(SPI1_BASE+SPI_SSPSR_OFFSET)&SPI_SSPSR_TNF_BITS)) reg(SPI1_BASE+SPI_SSPDR_OFFSET)=tx[sent++];
      if (reg(SPI1_BASE+SPI_SSPSR_OFFSET)&SPI_SSPSR_RNE_BITS) rx[got++]=reg(SPI1_BASE+SPI_SSPDR_OFFSET);
    }
    ready(false);
    if (!(valid(request)&&request.op==Poll)) {
      reply={}; reply.sequence=request.sequence;
      Result result=Ok;
      if (!valid(request)) result=BadFrame;
      else switch (request.op) {
        case Probe: reply.arg0=0; break; // SRAM loader, no running flash image.
        case Begin:
          result=staging.begin(request.arg0,request.arg1);
          break;
        case Data:
          result=staging.append(request);
          if(result==Ok && staging.sectorReady()) {
            const unsigned offset=staging.received-staging.buffered;
            staging.padSector();
            if(!AudioFlashWriter::valid(rom))result=NotReady;
            else {
              rom.connect();rom.exit();rom.erase(offset,4096,4096,0x20);
              rom.program(offset,staging.sector,4096);rom.flush();rom.enter();staging.buffered=0;
            }
          }
          reply.arg0=staging.received;break;
        case Commit:
          result=staging.complete()?staging.check(crc32(reinterpret_cast<const void*>(0x10000000),staging.size)):NotReady;
          if(result==Ok && AudioFlashWriter::valid(rom)) {
            rom.reboot(0x104,10,0x10000000,0);
            while(true)__asm volatile("nop");
          }
          break;
        case Abort: staging.size=staging.received=staging.buffered=0;break;
        default: result=BadFrame;
      }
      reply.op=result; seal(reply);
    }
    while (reg(SIO_BASE+SIO_GPIO_IN_OFFSET)&(1u<<kPinMainIrq)) {}
  }
}

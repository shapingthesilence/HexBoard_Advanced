#include "wired_io.h"
#include "spsc_ring.h"
#include "../config/hardware.h"
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/uart.h>
#include <hardware/irq.h>
#include <hardware/timer.h>
#include <hardware/gpio.h>
#include <hardware/structs/nvic.h>
namespace {
struct LinkByte { uint32_t time;uint8_t byte; };
SpscRing<LinkByte,256> linkRx;
SpscRing<uint8_t,256> midiRx;
SpscRing<uint8_t,WiredIo::kMidiCapacity> midiTx;
bool initialized=false;
volatile bool driving=false;
int alarm=-1;
uint32_t releaseAt=0;
uint32_t linkBaud=115200;
uint32_t requestedBaud=115200;
uint32_t configuredBaud=115200;
void applyBaud() {
  if(initialized && !driving && requestedBaud!=configuredBaud) {
    linkBaud=uart_set_baudrate(uart0,requestedBaud);
    configuredBaud=requestedBaud;
  }
}
struct {
  volatile uint32_t rxErrors=0,rxDropped=0,txRejected=0,midiBytes=0,linkBytes=0;
  volatile uint32_t irqMaxUs=0,turnaroundLateUs=0;
} counters;
void __not_in_flash_func(releaseLink)() {
  timer_hw->intr=1u<<alarm;
  if(uart_get_hw(uart0)->fr & UART_UARTFR_BUSY_BITS) {
    timer_hw->alarm[alarm]=time_us_32()+20;return;
  }
  // RE# is always enabled. Consume only our echo before changing DE; the peer
  // cannot start its reply until after this pin goes low and the guard expires.
  for(unsigned i=0;i<32 && uart_is_readable(uart0);++i) (void)uart_get_hw(uart0)->dr;
  gpio_put(HexBoardHardware::kPinLinkDe,false);driving=false;
  const uint32_t late=time_us_32()-releaseAt;
  if(late>counters.turnaroundLateUs)counters.turnaroundLateUs=late;
}
void __not_in_flash_func(linkIrq)() {
  const uint32_t start=time_us_32();
  for(unsigned i=0;i<32 && uart_is_readable(uart0);++i) {
    uint32_t v=uart_get_hw(uart0)->dr;
    if(v&0xf00)++counters.rxErrors;
    if(!driving && !linkRx.push({time_us_32(),uint8_t(v)}))++counters.rxDropped;
  }
  uart_get_hw(uart0)->icr=UART_UARTICR_RTIC_BITS;
  const uint32_t elapsed=time_us_32()-start;
  if(elapsed>counters.irqMaxUs)counters.irqMaxUs=elapsed;
}
void __not_in_flash_func(midiIrq)() {
  const uint32_t start=time_us_32();
  for(unsigned i=0;i<32 && uart_is_readable(uart1);++i) {
    uint32_t v=uart_get_hw(uart1)->dr;
    if(v&0xf00)++counters.rxErrors;
    if(!midiRx.push(uint8_t(v)))++counters.rxDropped;
  }
  uart_get_hw(uart1)->icr=UART_UARTICR_RTIC_BITS;
  uint8_t byte;
  for(unsigned i=0;i<32 && uart_is_writable(uart1);++i) {
    if(!midiTx.pop(byte)) {
      hw_clear_bits(&uart_get_hw(uart1)->imsc,UART_UARTIMSC_TXIM_BITS);break;
    }
    uart_get_hw(uart1)->dr=byte;++counters.midiBytes;
  }
  const uint32_t elapsed=time_us_32()-start;
  if(elapsed>counters.irqMaxUs)counters.irqMaxUs=elapsed;
}
}
namespace WiredIo {
void begin() {
  if(initialized)return;
  using namespace HexBoardHardware;
  gpio_init(kPinLinkDe);gpio_set_dir(kPinLinkDe,true);gpio_put(kPinLinkDe,false);
  gpio_init(kPinLinkSense1);gpio_set_dir(kPinLinkSense1,false);
  gpio_init(kPinLinkSense2);gpio_set_dir(kPinLinkSense2,false);
  gpio_init(kPinLinkTermination);gpio_set_dir(kPinLinkTermination,true);
  // An intermediate node with both jacks occupied is not a bus end.
  gpio_put(kPinLinkTermination,!gpio_get(kPinLinkSense1)!=!gpio_get(kPinLinkSense2));
  gpio_set_function(kPinLinkTx,GPIO_FUNC_UART);gpio_set_function(kPinLinkRx,GPIO_FUNC_UART);
  gpio_set_function(kPinMidiTx,GPIO_FUNC_UART_AUX);gpio_set_function(kPinMidiRx,GPIO_FUNC_UART_AUX);
  linkBaud=uart_init(uart0,115200);uart_init(uart1,31250);
  uart_set_fifo_enabled(uart0,true);uart_set_fifo_enabled(uart1,true);
  alarm=hardware_alarm_claim_unused(false);
  if(alarm<0)return; // Fail closed: never drive a bus without a completion path.
  const unsigned timerIrq=TIMER_ALARM_IRQ_NUM(timer_hw,unsigned(alarm));
  irq_set_exclusive_handler(timerIrq,releaseLink);irq_set_priority(timerIrq,0x40);
  hw_set_bits(&timer_hw->inte,1u<<alarm);irq_set_enabled(timerIrq,true);
  irq_set_exclusive_handler(UART0_IRQ,linkIrq);irq_set_priority(UART0_IRQ,0x40);
  irq_set_exclusive_handler(UART1_IRQ,midiIrq);irq_set_priority(UART1_IRQ,0x40);
  uart_set_irq_enables(uart0,true,false);uart_set_irq_enables(uart1,true,false);
  irq_set_enabled(UART0_IRQ,true);irq_set_enabled(UART1_IRQ,true);
  initialized=true;
}
bool __not_in_flash_func(midi)(const uint8_t* bytes,unsigned n) {
  if(!initialized || !n || n>3 || !midiTx.push(bytes,n)) {++counters.txRejected;return false;}
  hw_set_bits(&uart_get_hw(uart1)->imsc,UART_UARTIMSC_TXIM_BITS);
  // PL011 TX interrupts are threshold transitions; enabling an empty FIFO
  // does not reliably create that transition. Kick the handler for a new batch.
  nvic_hw->ispr[UART1_IRQ/32]=1u<<(UART1_IRQ%32);return true;
}
bool __not_in_flash_func(link)(const uint8_t* bytes,unsigned n) {
  if(!initialized || driving || !n || n>32 || (uart_get_hw(uart0)->fr&UART_UARTFR_BUSY_BITS))return false;
  applyBaud();
  driving=true;gpio_put(HexBoardHardware::kPinLinkDe,true);
  // Idle hardware FIFO has 32 slots. Whole packet fits; no blocking writes.
  for(unsigned i=0;i<n;++i)uart_get_hw(uart0)->dr=bytes[i];
  counters.linkBytes+=n;
  releaseAt=time_us_32()+(n*10000000u+linkBaud-1)/linkBaud+20;
  timer_hw->alarm[alarm]=releaseAt;
  return true;
}
bool readLink(uint8_t& byte,uint32_t* receivedUs) {
  LinkByte captured;if(!linkRx.pop(captured))return false;
  byte=captured.byte;if(receivedUs)*receivedUs=captured.time;return true;
}
void setLinkBaud(uint32_t baud){requestedBaud=baud;applyBaud();}
bool __not_in_flash_func(readMidi)(uint8_t& byte) { return midiRx.pop(byte); }
bool linkBusy() {applyBaud();return driving;}
bool midiIdle(){return !(uart_get_hw(uart1)->fr&UART_UARTFR_BUSY_BITS);}
unsigned midiAvailable() {return initialized?midiTx.available():0;}
Status status() {return {counters.rxErrors,counters.rxDropped,counters.txRejected,
  counters.midiBytes,counters.linkBytes,counters.irqMaxUs,counters.turnaroundLateUs};}
}
#else
namespace WiredIo {
void begin(){} bool midi(const uint8_t*,unsigned){return true;}
void setLinkBaud(uint32_t){}
bool link(const uint8_t*,unsigned){return false;}bool readLink(uint8_t&,uint32_t*){return false;}
bool readMidi(uint8_t&){return false;}bool linkBusy(){return false;}
bool midiIdle(){return true;}
unsigned midiAvailable(){return kMidiCapacity;}Status status(){return {};}
}
#endif

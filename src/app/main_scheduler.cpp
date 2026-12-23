#include "main_scheduler.h"
#include "scheduler_policy.h"
#include "synth_output.h"
#include "performance.h"
#include "midi_transport.h"
#include "midi_in.h"
#include "board_bringup.h"
#include "threshold_strike.h"
#include "motion.h"
#include "power_control.h"
#include "web_control.h"
#include "led_diagnostics.h"
#include "device_menu.h"
#include "serial_console.h"
#include "console_output.h"
#include "wired_io.h"
#include "wired_midi.h"
#include "board_link.h"
#include "profiles.h"
#include "sketchbook.h"
#include "fault_guard.h"
#include <hardware/timer.h>
#include <hardware/structs/busctrl.h>
#include <malloc.h>
#ifdef HEXBOARD_TWO_BOARD_BENCH
#include "two_board_bench.h"
#endif
namespace {
extern "C" uint32_t __scratch_y_end__[];
constexpr uint32_t kStackPaint=0x5ce7c4a5u;
using Scheduling::Job;
template<class T,size_t N> constexpr size_t countOf(T(&)[N]){return N;}
#ifdef HEXBOARD_TWO_BOARD_BENCH
void serviceWired(){if(TwoBoardBench::active)TwoBoardBench::service();else BoardLink::service();}
#else
constexpr auto serviceWired=BoardLink::service;
#endif
// Both keep whole setups in main storage and are idle but for their own work.
void serviceKept(){Sketchbook::service();Profiles::service(millis());}
// Each job names its own entry point. The enums index these tables.
enum Periodic : uint8_t { PowerJob, CalibrationJob, MotionJob, WebJob, LedJob, MenuJob, ConsoleJob, ConsoleTxJob, SynthSetupJob, SketchJob };
Job jobs[]={
  {"power",1000,100,PowerControl::service}, {"calibration",893,100,BoardBringup::service}, {"motion",100,100,Motion::service},
  {"web",100,100,WebControl::service}, {"led",500,150,LedDiagnostics::service}, {"menu",1000,100,DeviceMenu::loop},
  {"console",250,100,SerialConsole::loop}, {"console_tx",100,100,ConsoleOutput::service},
  {"synth_setup",1000,100,SynthOutput::servicePending}, {"sketch",2000,150,serviceKept}};
enum Urgent : uint8_t { EventsJob, ArpJob, SpiJob, UsbMidiJob, WiredJob, SketchPlayJob, MidiInJob };
Job urgent[]={ {"events",0,100,ThresholdStrike::serviceEvents}, {"arp",0,100,Performance::service}, {"spi",0,150,SynthOutput::service},
  {"usb_midi",0,100,MidiTransport::service}, {"wired",0,100,serviceWired}, {"sketch_play",0,100,Sketchbook::serviceUrgent}, {"midi_in",0,150,MidiIn::service} };
// Fault-record ids: urgent jobs from 1, periodic jobs after them.
constexpr uint8_t kPeriodicIds=1+countOf(urgent);
const char* jobName(unsigned id){
  if(id>=1&&id<kPeriodicIds)return urgent[id-1].name;
  if(id>=kPeriodicIds&&id<kPeriodicIds+countOf(jobs))return jobs[id-kPeriodicIds].name;
  return "?";
}
uint32_t previous=0,maxGap=0,violations=0;
bool entered=false, initialized=false;
// Nested calls (a job waiting inside another) keep the outer ids for the fault record.
void __not_in_flash_func(measured)(Job& job,uint8_t id) {
  const uint32_t outer=FaultGuard::jobs;FaultGuard::jobs=outer<<8|id;
  const uint32_t now=time_us_32(); job.run(); job.complete(now,time_us_32()-now);
  FaultGuard::jobs=outer;
}
void __not_in_flash_func(runUrgent)(Urgent job){measured(urgent[job],uint8_t(1+job));}
}
namespace MainScheduler {
void markStack(){
  FaultGuard::armCore0();
  auto* sp=static_cast<uint32_t*>(__builtin_frame_address(0));
  for(auto* p=__scratch_y_end__;p+64<sp;++p)*p=kStackPaint;
}
uint32_t stackFree(){
  const auto* sp=static_cast<const uint32_t*>(__builtin_frame_address(0));
  const auto* p=__scratch_y_end__;
  while(p<sp&&*p==kStackPaint)++p;
  return (p-__scratch_y_end__)*sizeof(uint32_t);
}
void reset() {
  const uint32_t now=time_us_32();
  for(auto& j:jobs) { j.calls=j.maximum=j.overruns=j.late=0;j.total=0;j.next=now; }
  for(auto& j:urgent) { j.calls=j.maximum=j.overruns=j.late=0;j.total=0;j.next=now; }
  previous=0;maxGap=violations=0;
}
void begin() {
  // The isolated scanner still shares SRAM/peripheral arbitration with core 0.
  // Prioritize its processor requests to preserve the completed-frame deadline.
  hw_set_bits(&busctrl_hw->priority,BUSCTRL_BUS_PRIORITY_PROC1_BITS);
  WiredIo::begin(); initialized=true; reset();
}
void __not_in_flash_func(serviceUrgent)() {
  if(entered || !initialized) return;
  entered=true;
  const uint32_t now=time_us_32();
  if(previous) { const uint32_t gap=now-previous;if(gap>maxGap)maxGap=gap;if(gap>500)++violations; }
  previous=now;
  runUrgent(EventsJob);
  runUrgent(MidiInJob);
  runUrgent(ArpJob);
  runUrgent(SketchPlayJob);
  // The sink the player hears goes first.
  if(SynthOutput::active()) { runUrgent(SpiJob); runUrgent(UsbMidiJob); }
  else { runUrgent(UsbMidiJob); runUrgent(SpiJob); }
  runUrgent(WiredJob);
  WiredMidi::service();
  entered=false;
}
void __not_in_flash_func(service)() {
  serviceUrgent();
  const int chosen=Scheduling::select(jobs,countOf(jobs),time_us_32());
  if(chosen<0) return;
  if(chosen==LedJob)jobs[chosen].period=LedDiagnostics::servicePeriodUs();
  measured(jobs[chosen],uint8_t(kPeriodicIds+chosen));
  // A 2 KiB OLED strip takes about 1,030 µs in SPI mode 0, longer than the
  // 1 ms period; return when it drains, not one period after its launch visit.
  if(chosen==MenuJob){const uint32_t now=time_us_32();uint32_t at;if(DeviceMenu::nextVisit(now,at))jobs[chosen].revisit(now,at);}
  serviceUrgent();
}
void printStatus(Stream& out) {
  out.print("scheduler,gap_max_us=");out.print(maxGap);
  out.print(",gap_over_500=");out.print(violations);
  out.print(",console_dropped=");out.println(ConsoleOutput::dropped());
#if defined(ARDUINO_ARCH_RP2040)
  // heap_high is the most heap ever claimed since boot (the allocator does not
  // hand small releases back), so it shows the peak without sampling.
  const struct mallinfo heap=mallinfo();
  out.print("scheduler_memory,heap_span=");out.print(rp2040.getTotalHeap());
  out.print(",heap_used=");out.print(heap.uordblks);
  out.print(",heap_high=");out.print(heap.arena);
  out.print(",stack_free=");out.println(stackFree());
#endif
  // What stopped the previous run, if it ended in a fault: the jobs read outermost first.
  const auto& fault=FaultGuard::previous();
  out.print("scheduler_fault,kind=");out.print(!fault.valid?"none":fault.stack?"stack_overflow":"hard_fault");
  if(fault.valid){
    out.print(",core=");out.print(fault.core);out.print(",jobs=");
    bool any=false;
    for(int shift=24;shift>=0;shift-=8){const unsigned id=(fault.jobs>>shift)&0xff;if(!id)continue;if(any)out.print('>');out.print(jobName(id));any=true;}
    if(!any)out.print("none");
    out.print(",pc=0x");out.print(fault.pc,HEX);out.print(",lr=0x");out.print(fault.lr,HEX);
  }
  out.println();
  const auto io=WiredIo::status();
  out.print("scheduler_io,rx_errors=");out.print(io.rxErrors);
  out.print(",rx_dropped=");out.print(io.rxDropped);
  out.print(",tx_rejected=");out.print(io.txRejected);
  out.print(",irq_max_us=");out.print(io.irqMaxUs);
  out.print(",turnaround_late_us=");out.println(io.turnaroundLateUs);
  for(const auto& j:urgent) {
    out.print("scheduler_job,name=");out.print(j.name);out.print(",calls=");out.print(j.calls);
    out.print(",mean_us=");out.print(j.calls?uint32_t(j.total/j.calls):0);
    out.print(",max_us=");out.print(j.maximum);out.print(",budget_us=");out.print(j.budget);
    out.print(",overruns=");out.println(j.overruns);
  }
  for(const auto& j:jobs) {
    out.print("scheduler_job,name=");out.print(j.name);out.print(",calls=");out.print(j.calls);
    out.print(",mean_us=");out.print(j.calls?uint32_t(j.total/j.calls):0);
    out.print(",max_us=");out.print(j.maximum);out.print(",budget_us=");out.print(j.budget);
    out.print(",overruns=");out.print(j.overruns);out.print(",late_us=");out.println(j.late);
  }
}
}

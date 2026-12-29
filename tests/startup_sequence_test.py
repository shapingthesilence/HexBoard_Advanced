#!/usr/bin/env python3
"""Run the real setup/console/updater entry points with a disconnected USB host.

Extract only these hardware-orchestration functions so their production bodies
can run against a tiny transport fixture, without stubbing every console command.
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent.parent


def function(path, signature):
    source = (root / path).read_text()
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


fixture = r'''
#include <cassert>
#include <cstring>
#include <string>
#include <cstdint>
#include "src/app/led_power.h"
#include "src/update/protocol.h"
#include "src/sampler/library.h"
#include "src/synth/serial_asset_protocol.h"
using namespace AudioUpdateProtocol;
bool connected=false,scanner=false,scheduler=false,checked=false;
unsigned clockMs=0,installs=0,starts=0,messages=0;
bool pins[3]={};
constexpr unsigned kPinAudioIrq=2,kPinAudioCs=3,kPinMainIrq=4;
constexpr bool HIGH=true,LOW=false;
bool mainIrq=false;
void digitalWrite(unsigned pin,bool high){if(pin==kPinMainIrq)mainIrq=high;}
const char* lastResult="not_run";
const char* failure="none";
struct Stream {
 void begin(unsigned){}operator bool(){return connected;}
 void println(const char*){++messages;}
} Serial;
constexpr unsigned kSerialBaud=115200;
int digitalRead(unsigned pin){return pins[pin];}
unsigned millis(){return clockMs;}
uint32_t time_us_32(){return clockMs*1000;}
void delay(unsigned ms){clockMs+=ms;}
void printHelp(){++messages;}void printStatus(){++messages;}
namespace BoardBringup {
 void begin(){scanner=false;}
 bool scannerStartRequested(){return scanner;}
 void requestScannerStart(){assert(checked&&!scheduler&&installs==1);scanner=true;++starts;}
}
namespace MidiOutput {void begin(){}void setEnabled(bool){}}
namespace MidiIn {void begin(){}}
namespace LedDiagnostics {
 struct Config{bool power_enabled=true;} leds;
 Config config(){return leds;}
 void setPowerEnabled(bool enabled){leds.power_enabled=enabled;}
 void begin(){leds={};}void service(){}
}
namespace DeviceMenu {void begin(){}bool serviceAudioUpdate(){return false;}}
namespace ConsoleOutput {void service(){}}
namespace Joystick {void cancel(){}}
namespace WebControl {void begin(){checked=true;}}
namespace Sketchbook {bool started=false;void begin(){assert(checked);started=true;}}
namespace Profiles {bool started=false;void begin(){assert(checked);started=true;}}
namespace Motion {void begin(){}}
// While a command runs in place, the fake audio board answers by moving its line at each urgent service.
bool autoAudio=false;
namespace MainStorage {void (*beforeWrite)()=nullptr;}
namespace SynthOutput {void holdLease(){}}
namespace MainScheduler {void markStack(){}void begin(){scheduler=true;}void serviceUrgent(){if(autoAudio)pins[kPinAudioIrq]=!pins[kPinAudioIrq];}}
namespace PowerControl {
 void begin(){}
 void service(){assert(scheduler&&checked&&scanner);}
}
namespace AudioImage {constexpr unsigned size=512;}
bool samplerResident=false,otherEngine=false,selectionOk=true,performanceOk=true,selectionChanged=false,live=false;
unsigned selections=0,engineStops=0,performanceReads=0,chosen=0;
namespace SynthOutput {
 bool active(){return live;}bool pending(){return false;}
 bool readLiveSamplerCatalog(unsigned first,uint8_t* bytes){assert(live&&otherEngine&&first==1024);memset(bytes,42,144);return true;}
 bool samplerResident(){return ::samplerResident;}
 void resumeSampler(bool available,bool changed){::samplerResident=available;selectionChanged=changed;}
}
namespace SamplerLibrary {
 void noteSelection(unsigned source){chosen=source;}
 void notePath(const uint8_t*,unsigned){}
 bool restorePerformance(){++performanceReads;return performanceOk;}
 bool restoreRack(){return true;}
}
namespace AudioUpdate {
 constexpr unsigned kStagingClockHz=8000000,kControlClockHz=100000;
 bool installingImage=false;
 void installAtClock(Stream&,bool,bool,unsigned){assert(!scanner);++installs;LedDiagnostics::setPowerEnabled(false);}
 void install(Stream&,bool,bool=false);
 INSTALL_BODY
 AUTOMATIC_BODY
 void begin(){}
 bool samplerInstrument(unsigned source,const char* path=nullptr);
 void diagnostic(const char* text,Stream&){assert(!strcmp(text,"engine stop"));otherEngine=false;samplerResident=false;++engineStops;}
 enum class Step : uint8_t { Pending, Done, Failed };
 STEP_PHASE
 STEPPED_COMMAND;
 SteppedCommand stepped;
 uint32_t sequence=0;
 // A fake audio board: it keeps the last command and answers the poll for it.
 uint32_t commandSequence=0,commandOp=0,commandArg0=0,commandArg1=0,transfers=0,replyOp=Ok;bool corruptReply=false;
 void initializeBus(){mainIrq=false;}
 unsigned blocks=0,blockBytes=0;uint32_t storageUntil=0;
 struct BulkMetrics {uint32_t blocks=0;uint64_t beginUs=0,stageUs=0,wireUs=0,replyUs=0;} bulkMeasurements;
 bool transferBlock(const uint8_t*,unsigned size){mainIrq=true;++blocks;blockBytes=size;return true;}
 void transferFrame(Frame& request,Frame& response,uint32_t,unsigned){
  mainIrq=true;++transfers;
  if(request.op!=Poll){commandSequence=request.sequence;commandOp=request.op;commandArg0=request.arg0;commandArg1=request.arg1;return;}
  response={};response.op=replyOp;response.sequence=commandSequence;response.arg0=commandArg0;response.arg1=2;
  if(autoAudio&&commandOp==AssetCatalog){assert(commandArg1==4);response.arg1=0;response.length=144;if(!selectionOk)response.op=NotReady;}
  if(autoAudio&&commandOp==AssetSource){assert(!otherEngine);++selections;response.arg1=samplerResident?2:0;if(!selectionOk)response.op=NotReady;}
  seal(response);if(corruptReply)response.arg0^=1;
 }
 Frame& stepRequest();Step stepService();
 LINK_SEND_BODY
 WAITING_BODY
 FINISH_BODY
 COMMAND_BODY
 STEP_REQUEST_BODY
 STEP_SEND_BODY
 STEP_CANCEL_BODY
 STEP_SERVICE_BODY
 SAMPLER_BEGIN_BODY
 SAMPLER_END_BODY
 SAMPLER_BODY
 CATALOG_BODY
 BULK_BODY
}
namespace SerialConsole {CONSOLE_BODY}
SETUP_BODY
int main(){
 // Exercise every advertisement with both a connected serial host and no host.
 // The old USB wait started playback here before setup could check the image.
 for(bool host:{false,true})for(bool out1:{false,true})for(bool out2:{false,true}){
  connected=host;pins[1]=out1;pins[2]=out2;
  scheduler=checked=scanner=false;clockMs=installs=starts=messages=0;
  lastResult="not_run";failure="none";
  Sketchbook::started=Profiles::started=false;
  setup();assert(MainStorage::beforeWrite==SynthOutput::holdLease&&scheduler&&checked&&Sketchbook::started&&Profiles::started&&scanner&&starts==1&&clockMs==0&&messages>=2);
  assert(installs==1&&LedDiagnostics::config().power_enabled);
  PowerControl::service();assert(starts==1&&scanner);
  AudioUpdate::automatic(Serial); // An automatic late check must never interrupt playback.
  assert(installs==1&&!strcmp(failure,"none")&&!strcmp(lastResult,"deferred_playback"));
 }
 // An explicit update also preserves requested LED-off state.
 scanner=false;LedDiagnostics::setPowerEnabled(false);AudioUpdate::install(Serial,true);
 assert(!LedDiagnostics::config().power_enabled);
 // Both hostless power-button playback and USB instrument selection use one
 // transaction: stop a previous synth first, preserve a resident sampler on failure.
 // These run the real command in place against the fake audio board.
 autoAudio=true;pins[kPinAudioIrq]=true;
 otherEngine=true;assert(AudioUpdate::samplerInstrument(3));
 assert(engineStops==1&&selections==1&&chosen==3&&performanceReads==1);
 samplerResident=true;assert(AudioUpdate::samplerInstrument(4));
 assert(engineStops==1&&selections==2&&chosen==4&&selectionChanged);
 selectionOk=false;assert(!AudioUpdate::samplerInstrument(5));
 assert(samplerResident&&engineStops==1&&selections==3&&chosen==4&&performanceReads==2);
 selectionOk=true;performanceOk=false;assert(!AudioUpdate::samplerInstrument(6));
 assert(engineStops==1&&selections==4&&performanceReads==3);
 uint8_t entries[144];samplerResident=false;otherEngine=true;
 assert(AudioUpdate::readSamplerCatalog(1024,entries)&&engineStops==1&&otherEngine);
 otherEngine=false;samplerResident=true;assert(AudioUpdate::readSamplerCatalog(1028,entries)&&engineStops==1);
 live=otherEngine=true;assert(AudioUpdate::readSamplerCatalog(1024,entries)&&engineStops==1&&entries[143]==42);
 autoAudio=false;live=false;
 // A bulk block follows its staging command through the same handshake, and
 // its reply must answer that staging command.
 {uint8_t block[64]={};uint32_t received=0;autoAudio=true;pins[kPinAudioIrq]=true;const auto before=AudioUpdate::transfers;
  assert(AudioUpdate::bulkAsset(block,sizeof(block),received)&&received==sizeof(block));
  assert(AudioUpdate::blocks==1&&AudioUpdate::blockBytes==sizeof(block)&&AudioUpdate::transfers==before+3&&AudioUpdate::bulkMeasurements.blocks==1&&!mainIrq);
  AudioUpdate::replyOp=NotReady;assert(!AudioUpdate::bulkAsset(block,sizeof(block),received)&&AudioUpdate::blocks==1);AudioUpdate::replyOp=Ok; // A refused stage sends no block.
  autoAudio=false;}
 // A frame audio answers by restarting completes without a poll: one transfer.
 {Frame restart,ignored;restart.op=Commit;autoAudio=true;pins[kPinAudioIrq]=true;const auto before=AudioUpdate::transfers;
  assert(AudioUpdate::exchange(restart,ignored)&&AudioUpdate::transfers==before+1&&!mainIrq);autoAudio=false;}
 // The stepped command the synth start waits on across scheduler visits: send
 // when audio is ready, its acknowledgement, the result poll, then the reply.
 using AudioUpdate::Step;using AudioUpdate::transfers;transfers=0;
 const auto service=[](bool ready){pins[kPinAudioIrq]=ready;return AudioUpdate::stepService();};
 assert(service(true)==Step::Failed&&!AudioUpdate::stepCancel()); // Nothing queued.
 selectionChanged=false;
 assert(AudioUpdate::samplerInstrumentBegin(9,nullptr)&&!mainIrq&&transfers==0);
 assert(service(false)==Step::Pending&&transfers==0);           // Audio not ready: nothing is sent.
 assert(service(true)==Step::Pending&&mainIrq&&transfers==1);   // Sent; not yet acknowledged.
 assert(service(true)==Step::Pending&&transfers==1);            // Still waiting: one frame per command.
 assert(service(false)==Step::Pending&&!mainIrq);               // Acknowledged: wait for the result.
 assert(service(true)==Step::Pending&&mainIrq&&transfers==2);   // Result ready: the poll goes out.
 assert(service(false)==Step::Pending&&!mainIrq);               // Poll acknowledged.
 assert(service(true)==Step::Done&&transfers==2);
 assert(AudioUpdate::samplerInstrumentEnd(Step::Done,9)&&chosen==9&&selectionChanged&&!AudioUpdate::samplerInstrumentEnd(Step::Done,8));
 // A prompt reply needs two visits: line changes that already hold are taken in the same one.
 AudioUpdate::samplerInstrumentBegin(11,nullptr);
 pins[kPinAudioIrq]=true;assert(AudioUpdate::stepService()==Step::Pending);
 pins[kPinAudioIrq]=false;assert(AudioUpdate::stepService()==Step::Pending&&!mainIrq);
 pins[kPinAudioIrq]=true;assert(AudioUpdate::stepService()==Step::Pending&&transfers==4);
 pins[kPinAudioIrq]=false;assert(AudioUpdate::stepService()==Step::Pending);
 pins[kPinAudioIrq]=true;assert(AudioUpdate::stepService()==Step::Done&&AudioUpdate::samplerInstrumentEnd(Step::Done,11));
 // A refusal keeps audio's reply; a damaged one does not count as a reply.
 const auto exchange=[&]{service(true);service(false);service(true);service(false);return service(true);};
 AudioUpdate::replyOp=NotReady;AudioUpdate::samplerInstrumentBegin(12,nullptr);
 assert(exchange()==Step::Failed&&AudioUpdate::stepped.response.op==NotReady&&!strcmp(failure,"audio_rejected_command")&&chosen==11);
 AudioUpdate::replyOp=Ok;AudioUpdate::corruptReply=true;AudioUpdate::samplerInstrumentBegin(12,nullptr);
 assert(exchange()==Step::Failed&&!strcmp(failure,"response_crc_or_sequence")&&!AudioUpdate::samplerInstrumentEnd(Step::Failed,12));
 AudioUpdate::corruptReply=false;
 // Each wait has its own limit; a timeout releases the lines and the command.
 AudioUpdate::samplerInstrumentBegin(13,nullptr);assert(service(true)==Step::Pending&&mainIrq);
 clockMs+=5000;assert(service(true)==Step::Failed&&!mainIrq&&!strcmp(failure,"audio_no_ack")&&service(true)==Step::Failed);
 AudioUpdate::samplerInstrumentBegin(13,nullptr);service(true);service(false);clockMs+=14999;assert(service(false)==Step::Pending);
 clockMs+=1;assert(service(false)==Step::Failed&&!strcmp(failure,"audio_not_ready"));
 // Cancelling mid-command releases the lines; an invalid path queues nothing.
 AudioUpdate::samplerInstrumentBegin(14,nullptr);assert(service(true)==Step::Pending&&mainIrq);
 assert(AudioUpdate::stepCancel()&&!mainIrq&&!AudioUpdate::stepCancel()&&service(true)==Step::Failed);
 const auto sent=transfers;assert(!AudioUpdate::samplerInstrumentBegin(15,"not/an/instrument")&&service(true)==Step::Failed&&transfers==sent);
}
'''
fixture = fixture.replace('STEP_REQUEST_BODY', function('src/app/audio_update.cpp', 'Frame& stepRequest(){'))
fixture = fixture.replace('LINK_SEND_BODY', function('src/app/audio_update.cpp', 'void linkSend(uint32_t processingMs){'))
fixture = fixture.replace('WAITING_BODY', function('src/app/audio_update.cpp', 'void serviceWhileWaiting(){'))
fixture = fixture.replace('FINISH_BODY', function('src/app/audio_update.cpp', 'Step finish(){'))
fixture = fixture.replace('COMMAND_BODY', function('src/app/audio_update.cpp', 'bool command(Frame& packet, Frame& response,')
                          + '\n ' + function('src/app/audio_update.cpp', 'bool exchange(Frame& packet, Frame& response) {'))
fixture = fixture.replace('STEP_SEND_BODY', function('src/app/audio_update.cpp', 'void stepSend(uint32_t processingMs){'))
fixture = fixture.replace('STEP_CANCEL_BODY', function('src/app/audio_update.cpp', 'bool stepCancel(){'))
fixture = fixture.replace('STEP_SERVICE_BODY', function('src/app/audio_update.cpp', 'Step stepService(){'))
fixture = fixture.replace('SAMPLER_BEGIN_BODY', function('src/app/audio_update.cpp', 'bool samplerInstrumentBegin(unsigned source,const char* path){'))
fixture = fixture.replace('SAMPLER_END_BODY', function('src/app/audio_update.cpp', 'bool samplerInstrumentEnd(Step result,unsigned source){'))
fixture = fixture.replace('STEP_PHASE', function('src/app/audio_update.cpp', 'enum class StepPhase : uint8_t {')+';')
fixture = fixture.replace('STEPPED_COMMAND', function('src/app/audio_update.cpp', 'struct SteppedCommand {'))
fixture = fixture.replace('SAMPLER_BODY', function('src/app/audio_update.cpp', 'bool samplerInstrument(unsigned source,const char* path)'))
fixture = fixture.replace('CATALOG_BODY', function('src/app/audio_update.cpp', 'bool readSamplerCatalog(unsigned first,uint8_t* entries)'))
fixture = fixture.replace('BULK_BODY', function('src/app/audio_update.cpp', 'bool bulkAsset(const uint8_t* bytes,unsigned size,uint32_t& received){'))
fixture = fixture.replace('INSTALL_BODY', function('src/app/audio_update.cpp', 'void install(Stream& out, bool onlyIfDifferent, bool forceBootstrap)'))
fixture = fixture.replace('AUTOMATIC_BODY', function('src/app/audio_update.cpp', 'void automatic(Stream& out)'))
fixture = fixture.replace('CONSOLE_BODY', function('src/app/serial_console.cpp', 'void begin()'))
fixture = fixture.replace('SETUP_BODY', function('HexBoard_Advanced.ino', 'void setup()'))
flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-I', str(root)]
if sys.platform == 'darwin':
    sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
    flags += ['-isystem', str(Path(sdk) / 'usr/include/c++/v1')]
with tempfile.TemporaryDirectory(prefix='hexboard-startup-') as directory:
    source = Path(directory) / 'startup.cpp'
    source.write_text(fixture)
    binary = str(Path(directory) / 'startup')
    subprocess.run([os.environ.get('CXX', 'c++'), *flags, str(source), '-o', binary], check=True)
    subprocess.run([binary], check=True)
print('Actual startup entry points: hostless USB/battery, update ordering, the audio command in place and stepped, refusals, timeouts and cancellation passed')

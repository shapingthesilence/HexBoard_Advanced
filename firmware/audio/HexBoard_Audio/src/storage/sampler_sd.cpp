#include "sampler_sd.h"
#include "../config/hardware.h"
#include <hardware/clocks.h>
namespace SamplerSD {
Disk disk;
bool Disk::begin(){
 using namespace HexBoardAudioHardware;
 if(digitalRead(kPinCardDetect)){end();return false;}
 if(mounted&&card.type())return true;
 end();const float divider=clock_get_hz(clk_sys)/100000000.f; // Four PIO clocks / SD clock: 25 MHz.
 mounted=card.begin(PioSdioConfig(kPinSdSck,kPinSdMosi,kPinSdMiso,divider))&&volume.begin(&card);
 if(!mounted)end();return mounted;
}
void Disk::end(){volume.end();card.end();mounted=false;}
}

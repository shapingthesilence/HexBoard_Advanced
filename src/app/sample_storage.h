#pragma once
#include "audio_update.h"
#include "../synth/sample_protocol.h"
#include <cstring>
#if !defined(ARDUINO_ARCH_RP2040)
#include <vector>
// Host transport substitute: ownership/preset tests can inject recordings
// without an RP2350 SPI peripheral. This array is never linked into firmware.
namespace { int16_t sampleFrames[SampleProtocol::kFrames]={}; }
namespace { std::vector<int16_t> sampleRollback; }
#endif
namespace SampleStorage {
inline void abort(){
#if defined(ARDUINO_ARCH_RP2040)
 unsigned n=0;AudioUpdate::exciter(AudioUpdateProtocol::kExciterAbort,0,0,nullptr,n);
#else
 if(!sampleRollback.empty()){memcpy(sampleFrames,sampleRollback.data(),sizeof(sampleFrames));sampleRollback.clear();}
#endif
}
inline bool begin(unsigned frames,uint32_t crc,unsigned medium=0){
#if defined(ARDUINO_ARCH_RP2040)
 uint8_t data=medium;unsigned n=1;return AudioUpdate::exciter(AudioUpdateProtocol::kExciterBegin,frames,crc,&data,n);
#else
 (void)frames;(void)crc;(void)medium;if(sampleRollback.empty())sampleRollback.assign(sampleFrames,sampleFrames+SampleProtocol::kFrames);return true;
#endif
}
inline bool write(unsigned offset,const uint8_t* bytes,unsigned count){
#if defined(ARDUINO_ARCH_RP2040)
 if(count>256)return false;uint8_t data[256];memcpy(data,bytes,count);unsigned n=count;return AudioUpdate::exciter(AudioUpdateProtocol::kExciterData,offset,0,data,n);
#else
 if(offset>sizeof(sampleFrames)||count>sizeof(sampleFrames)-offset)return false;memcpy(reinterpret_cast<uint8_t*>(sampleFrames)+offset,bytes,count);return true;
#endif
}
inline bool commit(){
#if defined(ARDUINO_ARCH_RP2040)
 unsigned n=0;return AudioUpdate::exciter(AudioUpdateProtocol::kExciterCommit,0,0,nullptr,n);
#else
 sampleRollback.clear();return true;
#endif
}
inline bool select(unsigned frames,uint32_t crc,bool verify=false){
#if defined(ARDUINO_ARCH_RP2040)
 uint8_t mode=1;unsigned n=verify?1:0;return AudioUpdate::exciter(AudioUpdateProtocol::kExciterLoad,frames,crc,&mode,n);
#else
 (void)frames;(void)crc;(void)verify;return true;
#endif
}
inline bool read(unsigned frames,uint32_t crc,unsigned offset,uint8_t* bytes,unsigned count){
 if(offset>frames*2||count>frames*2-offset||count>256)return false;
#if defined(ARDUINO_ARCH_RP2040)
 uint32_t args[2]={frames,count};uint8_t data[256];memcpy(data,args,sizeof(args));unsigned n=sizeof(args);
 if(!AudioUpdate::exciter(AudioUpdateProtocol::kExciterRead,offset,crc,data,n)||n!=count)return false;memcpy(bytes,data,n);return true;
#else
 (void)crc;memcpy(bytes,reinterpret_cast<uint8_t*>(sampleFrames)+offset,count);return true;
#endif
}
}

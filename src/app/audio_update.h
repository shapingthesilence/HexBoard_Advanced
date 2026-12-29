#pragma once
#include <Arduino.h>
#include "../sampler/performance.h"
#include "../update/protocol.h"
#include "../synth/protocol.h"
namespace AudioUpdate {bool samplerSource(bool piano);bool samplerInstrument(unsigned source,const char* path=nullptr);bool samplerCatalog(unsigned first,uint8_t* entries,bool& complete);bool readSamplerCatalog(unsigned first,uint8_t* entries);bool samplerPerformance(Sampler::PatchPerformance&); }
namespace AudioUpdate {bool libraryCatalog(unsigned first,uint8_t* entries,bool& complete);}
namespace AudioUpdate { bool samplerSettings(uint8_t* header,bool write=false); bool samplerAsset(unsigned operation,uint32_t offset,uint32_t checksum,const uint8_t* data,unsigned length,uint32_t& received); void status(Stream& out); void probe(Stream& out); void install(Stream& out, bool onlyIfDifferent = false, bool forceBootstrap = false); void automatic(Stream& out); void diagnostic(const char* text, Stream& out); }
namespace AudioUpdate {
enum class MusicStart { Started, NotReady, Failed };
#if defined(ARDUINO_ARCH_RP2040)
// The one command every exchange with audio runs through. A caller that waits
// across scheduler visits fills stepRequest(), stepSend()s it, then calls
// stepService() each visit until it stops returning Pending. The blocking
// operations below run the same command in place. One request is in flight at
// a time; the live session must already be stopped, and nothing else may use
// the audio link until the reply is taken or cancelled.
enum class Step : uint8_t { Pending, Done, Failed };
AudioUpdateProtocol::Frame& stepRequest();
void stepSend(uint32_t processingMs = 15000);
Step stepService();                             // Done only for a valid Ok reply to this request.
const AudioUpdateProtocol::Frame& stepReply();  // The audio reply, also after a refusal.
const char* stepFailure();
bool stepActive();
bool stepCancel();
bool stepText(const char* text);                // A diagnostic text command...
Step stepTextService(Stream& out);              // ...whose paged reply prints to `out`.
// Requests with a reply to read. Each Begin queues one; pass stepService()'s
// result to its End.
void warmEngineBegin(unsigned target, uint32_t selector);
bool warmEngineEnd(Step result, unsigned target, uint32_t& prepareUs);
void checkWavetableBegin(uint32_t crc, AudioUpdateProtocol::TableCheck mode = AudioUpdateProtocol::TableCheck::Selected);
void exciterLoadBegin(unsigned frames, uint32_t crc);
bool samplerInstrumentBegin(unsigned source, const char* path); // False for an invalid path; nothing is queued.
bool samplerInstrumentEnd(Step result, unsigned source);
void samplerPerformanceBegin();
bool samplerPerformanceEnd(Step result, Sampler::PatchPerformance& value);
// The selected sound's rack: its own, or the default (empty) one when it stores
// none or stores one this firmware cannot play. False when audio did not answer.
void samplerRackBegin();
bool samplerRackEnd(Step result, MusicalSpi::FxRack& rack);
bool samplerRack(MusicalSpi::FxRack& rack);  // Both, in place, with the synth stopped.
void samplerColorsBegin(unsigned key);                          // 32 keys from `key`.
bool samplerColorsEnd(Step result, unsigned key, uint8_t* colors);
bool cacheSamplerSettingsBegin();                               // False when there is nothing to read.
bool cacheSamplerSettingsEnd(Step result);                      // True for a piano with key damping.
void enterMusicBegin(uint32_t session, const uint32_t* presetRecall);
MusicStart enterMusicEnd(Step result, Stream& out);
#endif
}
namespace AudioUpdate { bool warmEngine(unsigned target,uint32_t selector,uint32_t& prepareUs); bool checkWavetable(uint32_t crc,AudioUpdateProtocol::TableCheck mode=AudioUpdateProtocol::TableCheck::Selected); }
namespace Sampler { struct Glide; }
namespace AudioUpdate { bool playingSamplerGlide(Sampler::Glide& glide); bool playingSamplerSettings(uint8_t* header); }

namespace AudioUpdate { bool presetFile(unsigned operation,unsigned slot,uint32_t offset,uint8_t* data,unsigned& length,uint32_t& result); }

namespace AudioUpdate { bool wavetableAsset(unsigned operation,uint32_t offset,uint32_t checksum,const uint8_t* data,unsigned length,uint32_t& result); }
namespace AudioUpdate {
bool exciter(unsigned operation,uint32_t offset,uint32_t checksum,uint8_t* data,unsigned& length);
bool assetStorage(unsigned medium,bool format,uint32_t& freeBytes,uint32_t& totalBytes);
// Shared asset index on one medium (asset_index.h). data/length carry the
// request's bytes in and the reply's out; arg0/arg1 return the reply's words.
bool assetIndex(unsigned request,unsigned medium,unsigned kind,uint32_t start,uint8_t* data,unsigned& length,uint32_t& arg0,uint32_t& arg1);
bool bulkAsset(const uint8_t* frame,unsigned bytes,uint32_t& received);
bool storageBusy(); // Paused asset session owns SPI; expires if its host leaves.
bool powerLabReply(uint32_t ticket,const uint8_t* data,unsigned bytes);
struct BulkMetrics {uint32_t blocks=0;uint64_t beginUs=0,stageUs=0,wireUs=0,replyUs=0;};
BulkMetrics bulkMetrics();
}

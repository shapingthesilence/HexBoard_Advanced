#pragma once
#include <cstdint>
#include <cstddef>

// Stopped setup resolves FAT/exFAT extents. Playback service performs only
// bounded SDIO command polling and a preallocated PIO/DMA page transfer.
// No filesystem calls, allocation or waiting for a card token during playback.
namespace SamplerReader {
constexpr unsigned kFiles=128,kExtents=2048;
bool mount(bool flash=false);
bool map(const char* path,unsigned& file);
uint32_t size(unsigned file);
bool setupRead(unsigned file,uint32_t offset,void* bytes,unsigned count);
bool start(unsigned file,uint32_t alignedOffset,bool sequential=true);
bool startPage(unsigned file,uint32_t alignedOffset);
// Bounded asynchronous CMD12 completion before a resident load is published.
int finish();
// 0 pending, 1 complete (512 bytes at data()), -1 failed.
int poll();
const uint8_t* data();
// Core-0 publication only, after CRC validation and after SD DMA is idle.
void copyPage(void* destination,const void* source,unsigned bytes);
uint32_t dmaPublications();
// Stopped control path: discard the in-flight sector and finish CMD12, keeping maps.
bool quiesce();
void close();
const char* error();
uint32_t sectors();
#ifdef HEXBOARD_HOST_TEST
// Deterministic latency/failure injection; never used by production firmware.
void testDelay(unsigned polls);
void testFailAfter(int sectors);
#endif
}

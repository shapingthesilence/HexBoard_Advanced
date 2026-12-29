#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Bench maintenance and USB diagnostic relay only; no synth/event protocol.
namespace AudioUpdateProtocol {
// PL022 slave mode 0 needs CS edges per word. Mode 1 permits a whole frame
// under one CS assertion; main, RAM loader and running audio must agree.
constexpr uint8_t kSpiMode = 1;
constexpr uint32_t kPerformanceInputPeriodMs = 10;
constexpr uint32_t kMagic = 0x48585532;
// Main keeps 2 MiB LittleFS. Audio has 12 MiB LittleFS; Arduino-Pico
// reserves the final 8 KiB outside both regions. Keep this erase-aligned
// audio boundary enforced by the host validator and freestanding loader.
constexpr uint32_t kMainApplicationBytes = 14336 * 1024 - 8192;
constexpr uint32_t kLimit = 4088 * 1024;
static_assert(kLimit % 4096 == 0, "Audio erase sectors must not overlap LittleFS");
constexpr uint32_t kRunningRevision = 42;
enum Op : uint32_t { Poll = 0, Probe = 1, Begin = 2, Data = 3, Commit = 4, Reboot = 5, Abort = 6, Diagnostic = 7, DiagnosticRead = 8, Music = 9, EnterLoader = 10, Inputs = 11, AssetBegin=12, AssetData=13, AssetCommit=14, AssetAbort=15, AssetColors=16, AssetSource=17, PresetProbe=18, PresetOpen=19, PresetRead=20, PresetBegin=21, PresetData=22, PresetCommit=23, PresetClose=24, PresetDelete=25, PresetPrepare=26, PresetPrepared=27, PresetPcmBegin=28, PresetPcmData=29, PresetPcmCommit=30, PresetDirectory=31, PresetNames=32, AssetCatalog=33, AssetLibraryBegin=34, AssetLibraryManage=35, AssetPerformance=36, AssetSettings=37, PresetRelabel=38, PresetRelabelState=39, TableBegin=40, TableData=41, TableCommit=42, TableAbort=43, TableSelect=44 };
constexpr uint32_t kWarmEngine = 45;
constexpr uint32_t kCheckTable = 46;
constexpr uint32_t kResumePreset = 47;
constexpr uint32_t kAssetStorage=48,kExciterBegin=49,kExciterData=50,
 kExciterCommit=51,kExciterRead=52,kExciterLoad=53,kExciterAbort=54;
constexpr uint32_t kAssetBulk=55;
constexpr uint32_t kPresetFindIdentity=56;
// Shared asset index (asset_index.h): arg0 = request | medium << 8 | kind << 16.
constexpr uint32_t kAssetIndex=58;  // 57 is PowerLabBridge::kReplyOp.
// The selected sampler sound's rack record (Sampler::kRackBytes), or nothing when it stores none.
constexpr uint32_t kAssetRack=59;
enum class WarmFailure : uint32_t { None, HandoffMissing, TableChanged, OutputNotPaused, EnginePrepare, OutputStage };
enum class TableCheck : uint32_t { Selected, Durable, SelectDurable, StageDurable };
enum Result : uint32_t { Ok = 0, BadFrame = 1, BadSize = 2, NoMemory = 3, BadOffset = 4, BadCrc = 5, NotReady = 6, VerifyFailed = 7 };
struct Frame {
  uint32_t magic = kMagic, sequence = 0, op = Poll, arg0 = 0, arg1 = 0, length = 0;
  uint8_t data[256] = {};
  uint32_t crc = 0;
};
static_assert(sizeof(Frame) == 284, "Wire frame must have no padding");
// Complete multi-line audio status grows as lifetime counters gain digits.
// Shared bound keeps the producer buffer and controller's paged relay aligned.
constexpr unsigned kDiagnosticBytes = 4096;
constexpr unsigned kDiagnosticPages = kDiagnosticBytes / sizeof(Frame::data);
inline bool validDiagnosticPage(const Frame& frame, uint32_t offset, uint32_t total) {
  return total && total <= kDiagnosticBytes && offset < total &&
    frame.arg0 == offset && frame.arg1 == total && frame.length &&
    frame.length <= sizeof(frame.data) && frame.length <= total - offset;
}
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,section(".time_critical.hexboard_crc")))
#endif
inline uint32_t crc32(const void* data, size_t size) {
  const auto* p = static_cast<const uint8_t*>(data);
  uint32_t crc = ~0u;
  // Four-bit table stays in SRAM; eight branchless bit steps become two lookups.
  static uint32_t table[16] = {0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c};
  for (size_t i = 0; i < size; ++i) {
    crc ^= p[i]; crc = (crc >> 4) ^ table[crc & 15]; crc = (crc >> 4) ^ table[crc & 15];
  }
  return ~crc;
}
inline void seal(Frame& f) { f.crc = crc32(&f, offsetof(Frame, crc)); }
inline bool valid(const Frame& f) { return f.magic == kMagic && f.length <= 256 && f.crc == crc32(&f, offsetof(Frame, crc)); }
// Reflected CRC-32 register arithmetic (zlib crc32_combine). Multiplying the
// register by x^(8n) mod P is exactly n appended zero bytes.
constexpr uint32_t crcMultiply(uint32_t a, uint32_t b) {
  uint32_t product = 0;
  for (uint32_t m = 1u << 31; m; m >>= 1) {
    if (a & m) product ^= b;
    b = (b & 1) ? (b >> 1) ^ 0xedb88320u : b >> 1;
  }
  return product;
}
constexpr uint32_t crcZeroBytes(uint32_t n) {
  uint32_t result = 1u << 31, power = 1u << 23; // x^0 and x^8, reflected.
  for (; n; n >>= 1) {
    if (n & 1) result = crcMultiply(power, result);
    power = crcMultiply(power, power);
  }
  return result;
}
// Exact crc32 of a frame whose data after `length` bytes is zero, as in every
// value-initialized frame: walk the header and payload, multiply in the tail.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,section(".time_critical.hexboard_crc_tail")))
#endif
inline uint32_t crc32ZeroTail(const Frame& f, uint32_t length, uint32_t tail) {
  static uint32_t table[16] = {0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c};
  const auto* p = reinterpret_cast<const uint8_t*>(&f);
  uint32_t crc = ~0u;
  for (size_t i = 0; i < offsetof(Frame, data) + length; ++i) {
    crc ^= p[i]; crc = (crc >> 4) ^ table[crc & 15]; crc = (crc >> 4) ^ table[crc & 15];
  }
  return ~crcMultiply(tail, crc);
}
template <uint32_t Length> inline uint32_t crc32ZeroTail(const Frame& f) {
  static_assert(Length <= sizeof(Frame::data), "Payload exceeds frame");
  constexpr uint32_t tail = crcZeroBytes(sizeof(Frame::data) - Length);
  return crc32ZeroTail(f, Length, tail);
}
template <uint32_t Length> inline void sealZeroTail(Frame& f) { f.length = Length; f.crc = crc32ZeroTail<Length>(f); }
// False for a corrupt frame or nonzero padding; callers may fall back to valid().
template <uint32_t Length> inline bool validZeroTail(const Frame& f) {
  return f.magic == kMagic && f.length == Length && f.crc == crc32ZeroTail<Length>(f);
}
inline bool validSize(uint32_t n) { return n >= 256 && n <= kLimit && n % 256 == 0; }
// One sector of sequential, frame-checked data. Main validates its immutable
// source before Begin; the SRAM loader verifies programmed flash before reboot.
struct FlashTransfer {
  uint8_t sector[4096] = {};
  uint32_t size = 0, expectedCrc = 0, received = 0;
  unsigned buffered = 0;
  Result begin(uint32_t bytes, uint32_t checksum) {
    size = received = buffered = 0;
    if (!validSize(bytes)) return BadSize;
    size = bytes; expectedCrc = checksum;
    return Ok;
  }
  Result append(const Frame& f) {
    if (!size) return NotReady;
    if (!valid(f) || f.op != Data) return BadFrame;
    if (f.arg0 != received || f.length != 256 || received > size ||
        f.length > size - received || buffered > sizeof(sector) - f.length) return BadOffset;
    memcpy(sector + buffered, f.data, f.length);
    buffered += f.length; received += f.length;
    return Ok;
  }
  bool sectorReady() const { return buffered && (buffered == sizeof(sector) || received == size); }
  void padSector() { memset(sector + buffered, 255, sizeof(sector) - buffered); }
  bool complete() const { return size && received == size && !buffered; }
  Result check(uint32_t flashCrc) const {
    if (!complete()) return NotReady;
    return flashCrc == expectedCrc ? Ok : BadCrc;
  }
};
}

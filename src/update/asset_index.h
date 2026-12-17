#pragma once
#include "protocol.h"
#include "../synth/wavetable_asset.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
// Shared sound assets. Tables and attack samples
// stay where they are stored now, named by CRC32 (/wavetables/<crc>.hwt and
// /exciters/<crc>-<words>.pcm); this index, one per medium, gives each a
// 128-bit identity, a name, a collection and a factory flag. The identity is
// the first 16 bytes of SHA-256 over the kind byte, the 16-bit descriptor
// (little-endian) and the asset's bytes; it mirrors Sync's
// web/src/advanced/synth/assets/identity.mjs. Audio core 0 owns the index:
// it is read and rewritten only in muted maintenance or bounded page reads.
namespace AssetIndex {
enum Kind : uint8_t { Table = 1, Attack = 2 };
constexpr unsigned kKinds = 2, kNameBytes = 40, kCollectionBytes = 28, kCapacity = 384;
constexpr uint8_t kFactory = 1;
struct Record {
  uint8_t kind = 0, flags = 0; uint16_t descriptor = 0; uint32_t crc = 0;
  uint8_t id[16] = {};
  char name[kNameBytes] = {}, collection[kCollectionBytes] = {};
  uint32_t check = 0;
};
static_assert(sizeof(Record) == 96, "Asset index record layout");
// counts[kind-1] records of each kind follow, tables first, each kind by name.
struct Header { uint32_t magic = 0x31494148, version = 1; uint16_t counts[kKinds] = {}; uint32_t reserved = 0; };
static_assert(sizeof(Header) == 16, "Asset index header layout");
constexpr const char* kDirectory = "/assets";
constexpr const char* kPath = "/assets/index.hai";
constexpr const char* kTemporary = "/assets/index.tmp";
constexpr const char* kBackup = "/assets/index.bak";

// Table descriptors: the format version (2, HWT2). Development only, removed
// with Sync's table update: 0 lists an HWT1 table stored before HWT2, which
// nothing plays; Sync replaces each with an HWT2 table and erases it.
constexpr unsigned kTableFormat = 2, kLegacyTable = 0, kLegacyTableBytes = 134720;
// Attack descriptors: encoding (0 Mono16, 1 Mono32, 2 Stereo32) << 14 | words.
// WavetableSynth::kAttackWords and kLegacyAttackWords (checked in asset_library.cpp).
constexpr unsigned kMaxAttackWords = 16382, kLegacyAttackWords = 4096;
constexpr bool validDescriptor(unsigned kind, unsigned d) {
  return kind == Table ? d == kTableFormat || d == kLegacyTable : kind == Attack && (d >> 14) <= 2 && (d & 0x3fff) >= 2 &&
    (d & 0x3fff) <= ((d >> 14) == 0 ? kLegacyAttackWords : kMaxAttackWords) && ((d >> 14) != 2 || (d & 1) == 0);
}
constexpr unsigned bytes(const Record& r) { return r.kind == Table ? (r.descriptor == kLegacyTable ? kLegacyTableBytes : unsigned(WavetableAsset::kBytes)) : 2u * (r.descriptor & 0x3fff); }
inline unsigned checkBytes() { return offsetof(Record, check); }
inline void seal(Record& r) { r.name[kNameBytes - 1] = r.collection[kCollectionBytes - 1] = 0; r.check = AudioUpdateProtocol::crc32(&r, checkBytes()); }
inline bool valid(const Record& r) {
  return (r.kind == Table || r.kind == Attack) && r.flags <= kFactory && validDescriptor(r.kind, r.descriptor) && r.crc &&
    r.name[0] && !r.name[kNameBytes - 1] && !r.collection[kCollectionBytes - 1] && r.check == AudioUpdateProtocol::crc32(&r, checkBytes());
}
inline bool sameId(const Record& a, const Record& b) { return memcmp(a.id, b.id, sizeof(a.id)) == 0; }
inline int compareText(const char* a, const char* b) {
  for (;; ++a, ++b) { const int x = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a, y = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b; if (x != y || !x) return x - y; }
}
// Index order: kind, then name (ASCII case folded), then identity.
inline bool before(const Record& a, const Record& b) {
  if (a.kind != b.kind) return a.kind < b.kind;
  const int n = compareText(a.name, b.name); if (n) return n < 0;
  return memcmp(a.id, b.id, sizeof(a.id)) < 0;
}
inline void path(const Record& r, char (&out)[48]) {
  if (r.kind == Table) snprintf(out, sizeof(out), "/wavetables/%08lx.hwt", static_cast<unsigned long>(r.crc));
  else snprintf(out, sizeof(out), "/exciters/%08lx-%u.pcm", static_cast<unsigned long>(r.crc), unsigned(r.descriptor & 0x3fff));
}

// SHA-256 (FIPS 180-4), streaming, in a few hundred bytes of state.
class Sha256 {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint8_t block[64] = {}; unsigned fill = 0; uint64_t total = 0;
  static uint32_t rotr(uint32_t x, unsigned n) { return x >> n | x << (32 - n); }
  void compress() {
    static const uint32_t k[64] = {
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i) w[i] = uint32_t(block[4*i]) << 24 | uint32_t(block[4*i+1]) << 16 | uint32_t(block[4*i+2]) << 8 | block[4*i+3];
    for (unsigned i = 16; i < 64; ++i) w[i] = (rotr(w[i-15], 7) ^ rotr(w[i-15], 18) ^ w[i-15] >> 3) + (rotr(w[i-2], 17) ^ rotr(w[i-2], 19) ^ w[i-2] >> 10) + w[i-7] + w[i-16];
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], x = h[7];
    for (unsigned i = 0; i < 64; ++i) {
      const uint32_t t1 = x + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
      const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      x = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += x;
  }
 public:
  void update(const uint8_t* p, unsigned n) {
    total += n;
    while (n) { const unsigned m = n < 64 - fill ? n : 64 - fill; memcpy(block + fill, p, m); fill += m; p += m; n -= m; if (fill == 64) { compress(); fill = 0; } }
  }
  void finish(uint8_t (&out)[32]) {
    const uint64_t bits = total * 8; const uint8_t pad = 0x80, zero = 0;
    update(&pad, 1); while (fill != 56) update(&zero, 1);
    for (int i = 7; i >= 0; --i) block[63 - i] = uint8_t(bits >> (8 * i));
    compress();
    for (unsigned i = 0; i < 8; ++i) { out[4*i] = h[i] >> 24; out[4*i+1] = h[i] >> 16; out[4*i+2] = h[i] >> 8; out[4*i+3] = h[i]; }
  }
};
/** Begins an asset's identity: the kind byte and descriptor; the caller adds the bytes. */
inline Sha256 identity(unsigned kind, unsigned descriptor) { Sha256 h; const uint8_t head[3] = {uint8_t(kind), uint8_t(descriptor), uint8_t(descriptor >> 8)}; h.update(head, 3); return h; }
inline void finishIdentity(Sha256& h, uint8_t (&id)[16]) { uint8_t full[32]; h.finish(full); memcpy(id, full, sizeof(id)); }

// The index file. Disk is AudioAssets::Disk or a host test double: open(path,
// mode) with O_* flags, exists, remove, rename, mkdir. A complete index is
// written beside the old one and renamed into place; a backup bridges the
// moment between, and the next read restores it if that moment was cut short.
template<class Disk> bool recover(Disk& disk) {
  if (!disk.exists(kPath) && disk.exists(kBackup) && !disk.rename(kBackup, kPath)) return false;
  return true;
}
template<class Disk> bool header(Disk& disk, Header& out) {
  out = {};
  if (!recover(disk)) return false;
  if (!disk.exists(kPath)) return true;
  auto f = disk.open(kPath, O_RDONLY);
  if (!f || f.read(reinterpret_cast<uint8_t*>(&out), sizeof(out)) != int(sizeof(out))) return false;
  const unsigned count = unsigned(out.counts[0]) + out.counts[1];
  return out.magic == Header{}.magic && out.version == 1 && !out.reserved && count <= kCapacity && f.size() == sizeof(Header) + count * sizeof(Record);
}
/** Records [start, start+count) of one kind, in index order. */
template<class Disk> bool page(Disk& disk, unsigned kind, unsigned start, Record* out, unsigned count, unsigned& got, Header& h) {
  got = 0;
  if ((kind != Table && kind != Attack) || !header(disk, h)) return false;
  const unsigned total = h.counts[kind - 1], first = kind == Table ? 0 : h.counts[0];
  if (start >= total) return true;
  auto f = disk.open(kPath, O_RDONLY);
  if (!f || !f.seek(sizeof(Header) + (first + start) * sizeof(Record))) return false;
  for (; got < count && start + got < total; ++got) {
    if (f.read(reinterpret_cast<uint8_t*>(out + got), sizeof(Record)) != int(sizeof(Record)) || !valid(out[got]) || out[got].kind != kind) return false;
  }
  return true;
}
/** Visits every record in order; stops early when visit returns false. */
template<class Disk, class Visit> bool each(Disk& disk, Visit visit) {
  Header h; if (!header(disk, h)) return false;
  if (!disk.exists(kPath)) return true;
  auto f = disk.open(kPath, O_RDONLY); if (!f || !f.seek(sizeof(Header))) return false;
  const unsigned count = unsigned(h.counts[0]) + h.counts[1];
  for (unsigned i = 0; i < count; ++i) {
    Record r; if (f.read(reinterpret_cast<uint8_t*>(&r), sizeof(r)) != int(sizeof(r)) || !valid(r) || r.kind != (i < h.counts[0] ? Table : Attack)) return false;
    if (!visit(r)) break;
  }
  return true;
}
enum class Change : uint8_t { Done, Failed, Full, Conflict, Missing };
/** Writes the index with `add` in its place (replacing the record with the
 * same identity) and without the record whose identity is `drop`. Another
 * asset of the same kind and file name (CRC32 and length) is a conflict. */
template<class Disk> Change rewrite(Disk& disk, const Record* add, const uint8_t* drop) {
  Header old; if (!header(disk, old)) return Change::Failed;
  bool replacing = false, dropping = false, conflict = false;
  if (!each(disk, [&](const Record& r) {
    if (add && sameId(r, *add)) replacing = true;
    else if (add && r.kind == add->kind && r.crc == add->crc && bytes(r) == bytes(*add)) conflict = true;
    if (drop && memcmp(r.id, drop, 16) == 0) dropping = true;
    return true;
  })) return Change::Failed;
  if (conflict) return Change::Conflict;
  if (drop && !dropping) return Change::Missing;
  Header next = old;
  if (add && !replacing) { if (unsigned(old.counts[0]) + old.counts[1] >= kCapacity) return Change::Full; ++next.counts[add->kind - 1]; }
  if (dropping) { Record gone{}; each(disk, [&](const Record& r) { if (memcmp(r.id, drop, 16)) return true; gone = r; return false; }); --next.counts[gone.kind - 1]; }
  if (!disk.exists(kDirectory) && !disk.mkdir(kDirectory)) return Change::Failed;
  if (disk.exists(kTemporary) && !disk.remove(kTemporary)) return Change::Failed;
  bool ok = true;
  {
    auto out = disk.open(kTemporary, O_RDWR | O_CREAT | O_TRUNC);
    if (!out || out.write(reinterpret_cast<const uint8_t*>(&next), sizeof(next)) != sizeof(next)) return Change::Failed;
    bool placed = !add;
    const auto write = [&](const Record& r) { ok = ok && out.write(reinterpret_cast<const uint8_t*>(&r), sizeof(r)) == sizeof(r); };
    ok = each(disk, [&](const Record& r) {
      if ((add && sameId(r, *add)) || (drop && memcmp(r.id, drop, 16) == 0)) return true;
      if (!placed && before(*add, r)) { write(*add); placed = true; }
      write(r); return ok;
    }) && ok;
    if (!placed) write(*add);
    out.flush(); out.close();
  }
  if (!ok) { disk.remove(kTemporary); return Change::Failed; }
  if (disk.exists(kBackup) && !disk.remove(kBackup)) return Change::Failed;
  if (disk.exists(kPath) && !disk.rename(kPath, kBackup)) return Change::Failed;
  if (!disk.rename(kTemporary, kPath)) { disk.rename(kBackup, kPath); return Change::Failed; }
  disk.remove(kBackup);
  return Change::Done;
}
template<class Disk> bool find(Disk& disk, const uint8_t* id, Record& out) {
  bool found = false;
  return each(disk, [&](const Record& r) { if (memcmp(r.id, id, 16)) return true; out = r; found = true; return false; }) && found;
}
}

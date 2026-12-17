#include "asset_library.h"
// AudioAssets brings the O_* file flags the index uses.
#include "../storage/audio_assets.h"
#include "../update/asset_index.h"
#include "sample_protocol.h"
#include "wavetable_patch.h"
static_assert(AssetIndex::kMaxAttackWords==WavetableSynth::kAttackWords&&AssetIndex::kLegacyAttackWords==WavetableSynth::kLegacyAttackWords,"Attack limits");
#include <cstdio>
#include <cstdlib>
#include "synth_memory.h"
namespace {
using namespace AudioUpdateProtocol;
using AssetIndex::Record;
// The file must be whole and its bytes must give the record's identity and CRC32.
bool matches(AudioAssets::Disk& disk, const Record& r, void (*refill)()) {
  char path[48]; AssetIndex::path(r, path);
  auto file = disk.open(path);
  if (!file || file.size() != AssetIndex::bytes(r)) return false;
  auto hash = AssetIndex::identity(r.kind, r.descriptor);
  uint8_t data[256]; uint32_t crc = ~0u, header = 0;
  for (unsigned at = 0, size = AssetIndex::bytes(r); at < size;) {
    const unsigned n = std::min<unsigned>(sizeof(data), size - at);
    if (file.read(data, n) != int(n)) return false;
    hash.update(data, n);
    if (r.kind == AssetIndex::Attack) for (unsigned i = 0; i < n; ++i) crc = SampleProtocol::byte(crc, data[i]);
    else if (!at) memcpy(&header, data + 12, 4); // HWT1 payload CRC.
    at += n; if (refill) refill();
  }
  uint8_t id[16]; AssetIndex::finishIdentity(hash, id);
  return !memcmp(id, r.id, sizeof(id)) && (r.kind == AssetIndex::Attack ? ~crc : header) == r.crc;
}
// "0123abcd.hwt" or "0123abcd-800.pcm".
bool parse(const char* name, unsigned kind, uint32_t& crc, unsigned& words) {
  char* end = nullptr; if (!name || name[0] == '.' || strlen(name) < 12) return false;
  crc = strtoul(name, &end, 16); if (end != name + 8 || !crc) return false;
  if (kind == AssetIndex::Table) { words = 0; return !strcmp(end, ".hwt"); }
  if (*end != '-') return false;
  words = strtoul(end + 1, &end, 10); return words && !strcmp(end, ".pcm");
}
}
namespace AssetLibrary {
// The pickers' names, copied from each medium's index into PSRAM while sound
// is stopped (at boot and after every change). Requests while sound plays read
// only this copy: SD waits render audio on top of whatever waits, and the
// renderer needs nearly all of core 0's scratch stack.
struct NameRow {uint32_t crc;uint16_t descriptor;uint8_t flags,kind;char name[kRowNameBytes];};
static_assert(sizeof(NameRow)==kNameRowBytes,"Names travel as stored");
struct Names {NameRow* rows=nullptr;uint16_t counts[2]={};};
Names lists[2];
extern uint8_t loadResult[2];
void loadNames(unsigned medium){
  auto& n=lists[medium];SynthMemory::release(n.rows);n={};
  auto& disk=AudioAssets::disk(AudioAssets::Medium(medium));
  loadResult[medium]=1;if(!disk.begin()||!AssetIndex::recover(disk))return;
  loadResult[medium]=2;auto f=disk.open(AssetIndex::kPath);if(!f)return;
  loadResult[medium]=3;
  AssetIndex::Header h;
  if(f.read(reinterpret_cast<uint8_t*>(&h),sizeof(h))!=int(sizeof(h))||h.magic!=AssetIndex::Header{}.magic||h.version!=1)return;
  const unsigned total=unsigned(h.counts[0])+h.counts[1];
  if(!total||total>AssetIndex::kCapacity||f.size()!=sizeof(h)+total*sizeof(Record))return;
  loadResult[medium]=4;auto* rows=static_cast<NameRow*>(SynthMemory::allocateWith(total*sizeof(NameRow),1));if(!rows)return;
  loadResult[medium]=5;
  // Development only (removed with Sync's table update): HWT1 tables stay
  // listed for Sync to replace, but the pickers leave them out.
  unsigned kept=0,legacy=0;
  for(unsigned i=0;i<total;++i){
    Record r;
    if(f.read(reinterpret_cast<uint8_t*>(&r),sizeof(r))!=int(sizeof(r))||!AssetIndex::valid(r)||r.kind!=(i<h.counts[0]?AssetIndex::Table:AssetIndex::Attack)){SynthMemory::release(rows);return;}
    if(r.kind==AssetIndex::Table&&r.descriptor==AssetIndex::kLegacyTable){++legacy;continue;}
    NameRow& row=rows[kept++];row={};row.crc=r.crc;row.descriptor=r.descriptor;row.flags=r.flags;row.kind=r.kind;memcpy(row.name,r.name,kRowNameBytes-1);
  }
  n.rows=rows;n.counts[0]=uint16_t(h.counts[0]-legacy);n.counts[1]=h.counts[1];loadResult[medium]=9;
}
}
namespace AssetLibrary {
uint8_t loadResult[2]={};
void begin(){loadNames(0);loadNames(1);}
void status(Print& out){
  for(unsigned m=0;m<2;++m){out.print(m?"asset_names,medium=flash":"asset_names,medium=sd");out.print(",tables=");out.print(lists[m].counts[0]);out.print(",attacks=");out.print(lists[m].counts[1]);out.print(",loaded=");out.print(lists[m].rows!=nullptr);out.print(",result=");out.println(loadResult[m]);}
}
[[gnu::noinline]] bool names(unsigned medium,unsigned kind,unsigned start,uint32_t find,unsigned descriptor,uint8_t* out){
  static_assert(8+kNameRows*kNameRowBytes<=144,"A names page fits one catalog reply");
  memset(out,0,8+kNameRows*kNameRowBytes);
  if(medium>1||(kind!=AssetIndex::Table&&kind!=AssetIndex::Attack))return false;
  const auto& n=lists[medium];const unsigned count=n.counts[kind-1];
  const NameRow* rows=n.rows?n.rows+(kind==AssetIndex::Table?0:n.counts[0]):nullptr;
  out[0]=uint8_t(count);out[1]=uint8_t(count>>8);
  if(find){
    unsigned at=count;
    for(unsigned i=0;i<count;++i)if(rows[i].crc==find&&(kind==AssetIndex::Table||rows[i].descriptor==descriptor)){at=i;break;}
    start=at;
  }
  out[2]=uint8_t(start);out[3]=uint8_t(start>>8);
  unsigned k=0;
  for(;k<kNameRows&&start+k<count;++k)memcpy(out+8+k*kNameRowBytes,rows+start+k,kNameRowBytes);
  out[4]=uint8_t(k);return true;
}
[[gnu::noinline]] Result command(const Frame& r, Frame& reply, void (*refill)()) {
  const unsigned request = r.arg0 & 255, medium = r.arg0 >> 8 & 255, kind = r.arg0 >> 16 & 255;
  if (medium > 1 || AudioAssets::owner() != AudioAssets::Owner::None) return medium > 1 ? BadSize : NotReady;
  auto& disk = AudioAssets::disk(AudioAssets::Medium(medium));
  if (!disk.begin()) return NotReady;
  switch (request) {
    case Page: {
      Record rows[2]; unsigned got = 0; AssetIndex::Header h;
      if (r.length || !AssetIndex::page(disk, kind, r.arg1, rows, 2, got, h)) return r.length ? BadSize : NotReady;
      memcpy(reply.data, h.counts, 4); reply.data[4] = uint8_t(got);
      memcpy(reply.data + 8, rows, got * sizeof(Record)); reply.length = 8 + got * sizeof(Record);
      return Ok;
    }
    case Put: {
      Record add; if (r.length != sizeof(add)) return BadSize;
      memcpy(&add, r.data, sizeof(add));
      if (!AssetIndex::valid(add)) return BadSize;
      // Listed already: its file was checked then, and its name stays as it is (Rename changes it).
      Record listed; if (AssetIndex::find(disk, add.id, listed)) { reply.arg0 = uint32_t(AssetIndex::Change::Done); return Ok; }
      if (!matches(disk, add, refill)) return VerifyFailed;
      reply.arg0 = uint32_t(AssetIndex::rewrite(disk, &add, nullptr));
      loadNames(medium);return Ok;
    }
    case Erase: case Rename: {
      if (r.length != (request == Erase ? 16u : 16u + AssetIndex::kNameBytes)) return BadSize;
      Record found; if (!AssetIndex::find(disk, r.data, found)) { reply.arg0 = uint32_t(AssetIndex::Change::Missing); return Ok; }
      if (request == Rename) {
        memcpy(found.name, r.data + 16, AssetIndex::kNameBytes); AssetIndex::seal(found);
        if (!AssetIndex::valid(found)) return BadSize;
        reply.arg0 = uint32_t(AssetIndex::rewrite(disk, &found, nullptr)); loadNames(medium); return Ok;
      }
      // The index goes first: a file left behind is only unused space.
      const auto change = AssetIndex::rewrite(disk, nullptr, r.data); reply.arg0 = uint32_t(change);
      if (change == AssetIndex::Change::Done) { char path[48]; AssetIndex::path(found, path); disk.remove(path); }
      loadNames(medium); return Ok;
    }
    case Files: {
      if (r.length || (kind != AssetIndex::Table && kind != AssetIndex::Attack)) return BadSize;
      auto dir = disk.open(kind == AssetIndex::Table ? "/wavetables" : "/exciters");
      unsigned seen = 0, n = 0; reply.arg1 = 0;
      if (dir && dir.isDirectory()) for (auto f = dir.openNextFile(); f; f = dir.openNextFile()) {
        uint32_t crc; unsigned words;
        if (f.isDirectory() || !parse(f.name(), kind, crc, words) || words > AssetIndex::kMaxAttackWords) continue;
        if (seen++ < r.arg1) continue;
        if (n == 40) { reply.arg1 = 1; break; }
        memcpy(reply.data + 6 * n, &crc, 4); const uint16_t w = uint16_t(words); memcpy(reply.data + 6 * n + 4, &w, 2); ++n;
        if (refill) refill();
      }
      reply.arg0 = n; reply.length = 6 * n; return Ok;
    }
  }
  return BadFrame;
}
}

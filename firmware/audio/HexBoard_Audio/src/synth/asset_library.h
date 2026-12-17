#pragma once
#include "../update/protocol.h"
#include <Print.h>
// Audio core 0: the index of shared tables and attack samples on each medium
// (src/update/asset_index.h). kAssetIndex requests page through it, register
// an asset already stored on the medium (checking its identity against its
// bytes the first time; a listed asset keeps its record), rename or erase one, and list the asset files on a medium so
// Sync can register those that predate the index.
namespace AssetLibrary {
enum Request : uint8_t { Page = 0, Put = 1, Erase = 2, Rename = 3, Files = 4 };
// Copies both media's names into PSRAM; at boot, before any sound.
void begin();
// Bench: what the pickers' copy holds for each medium.
void status(Print& out);
// A page of names for the on-board pickers, read while sound plays from the
// PSRAM copy (no storage access): count (u16), first row (u16), rows (u8), three
// reserved bytes, then up to three 44-byte rows of CRC32, descriptor (u16),
// flags, kind and a 36-byte name. find nonzero: start at that CRC32 (and
// attack descriptor) instead, with no rows when it is not listed.
constexpr unsigned kNameRows=3,kNameRowBytes=44,kRowNameBytes=36;
bool names(unsigned medium,unsigned kind,unsigned start,uint32_t find,unsigned descriptor,uint8_t* out);
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame&, AudioUpdateProtocol::Frame&, void (*refill)() = nullptr);
}

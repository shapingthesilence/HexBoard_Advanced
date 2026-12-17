#!/usr/bin/env python3
"""Embed validated audio UF2 payload in a main firmware build (not concatenated UF2s)."""
from pathlib import Path
import struct
import sys
import zlib
import re

# Use the firmware's checked-in limit; uploader and validator must agree.
_protocol = (Path(__file__).resolve().parent.parent / 'src/update/protocol.h').read_text()
IMAGE_LIMIT = int(re.search(r'kLimit = (\d+) \* 1024;', _protocol)[1]) * 1024

def payload(uf2):
    if not uf2 or len(uf2) % 512:
        raise ValueError('UF2 size is invalid')
    pages = {}
    total = None
    compatibility_block = False
    seen = set()
    for off in range(0, len(uf2), 512):
        magic0, magic1, flags, address, size, number, count, family = struct.unpack_from('<8I', uf2, off)
        if (magic0, magic1, struct.unpack_from('<I', uf2, off + 508)[0]) != (0x0A324655, 0x9E5D5157, 0x0AB16F30):
            raise ValueError('Bad UF2 magic')
        # picotool emits RP2350-E10 workaround blocks (the "absolute" family,
        # aimed past the image at 0x10ffff00) before the image. They are not part
        # of the audio flash payload, and their block numbering differs between
        # picotool builds (macOS and Linux), so any number of them is skipped.
        if family == 0xe48bff57 and address == 0x10ffff00 and size == 256:
            compatibility_block = True
            continue
        if total is None: total = count
        if flags != 0x2000 or family != 0xe48bff59 or size != 256 or count != total or number >= total or number in seen:
            raise ValueError('Expected unpartitioned RP2350 ARM-S UF2 with unique blocks: block %d has flags 0x%x, family 0x%x, '
                             'address 0x%x, size %d, number %d of %d' % (off // 512, flags, family, address, size, number, count))
        if address < 0x10000000 or address >= 0x10000000 + IMAGE_LIMIT or address % 256 or address in pages:
            raise ValueError('Audio image exceeds the flash updater limit or overlaps')
        seen.add(number)
        pages[address] = uf2[off + 32:off + 32 + size]
    if not pages or len(seen) != total:
        raise ValueError("Incomplete audio UF2")
    end = max(pages) + 256
    # Unused linker gaps are erased bytes; reject missing blocks inside otherwise
    # contiguous Arduino image rather than silently accepting damaged downloads.
    if set(pages) != set(range(0x10000000, end, 256)):
        raise ValueError('Audio UF2 contains missing pages')
    return b''.join(pages[a] for a in sorted(pages))

def main():
    image = payload(Path(sys.argv[1]).read_bytes())
    dest = Path(sys.argv[2]); dest.mkdir(parents=True, exist_ok=True)
    rows = [','.join(f'0x{b:02x}' for b in image[i:i+32]) for i in range(0, len(image), 32)]
    crc = zlib.crc32(image)
    (dest / 'audio_image.h').write_text('#pragma once\n#include <stdint.h>\nnamespace AudioImage {\n'
        f'constexpr uint32_t size = {len(image)}, crc = 0x{crc:08x};\n'
        'alignas(4) const uint8_t bytes[] = {\n' + ',\n'.join(rows) + '\n};\n}\n')
    print(f'Embedded audio: {len(image)} bytes, CRC32 {crc:08x}')
if __name__ == '__main__': main()

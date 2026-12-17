#!/usr/bin/env python3
"""Build a deterministic HBS2 bank for sampler capacity tests."""
import argparse
import math
import struct
import zlib
from pathlib import Path
from sfz_stream import PAGE, performance_record, verify


def write_bank(path, recordings, zones, *, stereo=False, seconds=0, held=16, tails=4):
    channels = 2 if stereo else 1
    frames = round(44100 * seconds) if seconds else 512
    recording_pages = (frames * channels * 2 + PAGE - 1) // PAGE
    pages = recordings * recording_pages
    levels_at = 128 + recordings * 48
    zones_at = levels_at + recordings * 16
    crc_at = zones_at + zones * 48
    end = crc_at + pages * 4
    metadata = ((end + 184 + PAGE - 1) // PAGE) * PAGE
    header = bytearray(metadata)
    struct.pack_into('<IHHI4HII', header, 0, 0x32534248, 3, 128, 44100, recordings,
                     recordings, zones, 3, metadata + pages * PAGE, metadata)
    struct.pack_into('<II8H', header, 40, pages, 1, 4, 5, 65535, 900, 18000, 0, 30000, 0)
    header[64:85] = b'Sampler qualification'
    struct.pack_into('<5H', header, 96, 250, 0, 21845, 250, 0)
    header[106], header[107] = max(0, 16 - held), 4 - tails
    if held > 16:
        header[126] = held
    header[end:end + 184] = performance_record()

    path.parent.mkdir(parents=True, exist_ok=True)
    payload_crc = 0
    with path.open('wb') as output:
        output.seek(metadata)
        for asset in range(recordings):
            note = 60 + asset % 36
            root = round(math.log2(440 * 2 ** ((note - 69) / 12)) * (1 << 24))
            loop_start, loop_end, mode = (frames // 5, frames * 3 // 5, 3) if seconds else (0, 0, 0)
            struct.pack_into('<IiIIIHHBB', header, 128 + asset * 48, frames, root,
                             loop_start, loop_end, 0, asset, 1, channels, mode)
            cycle = []
            for n in range(256):
                cycle.append(round(3500 * math.sin((n + asset) * math.tau / 256)))
                if stereo:
                    cycle.append(round(2900 * math.sin((n + asset + 17) * math.tau / 256)))
            pcm = (struct.pack(f'<{len(cycle)}h', *cycle) * ((frames + 255) // 256))[:frames * channels * 2]
            struct.pack_into('<III', header, levels_at + asset * 16, output.tell(), frames, zlib.crc32(pcm))
            padded = pcm.ljust(recording_pages * PAGE, b'\0')
            for page in range(recording_pages):
                struct.pack_into('<I', header, crc_at + (asset * recording_pages + page) * 4,
                                 zlib.crc32(padded[page * PAGE:(page + 1) * PAGE]))
            output.write(padded)
            payload_crc = zlib.crc32(padded, payload_crc)
        for zone in range(zones):
            asset = zone % recordings
            if seconds:
                low = 60 + asset - .5
                high = low + 1
                minimum, maximum = 1, 127
            else:
                low = 15 + zone // 41 - .5
                high = low + 1
                minimum = (zone % 41) * 3 + 1
                maximum = min(127, minimum + (6 if zone % 41 == 40 else 2))
            pitch = lambda n: round(math.log2(440 * 2 ** ((n - 69) / 12)) * (1 << 24))
            at = zones_at + zone * 48
            struct.pack_into('<iiHHBBBBHh', header, at, pitch(low), pitch(high) - 1, asset, 65535,
                             minimum, maximum, 0, 0, 16384, 0)
            header[at + 20] = 0 if seconds else 1
            struct.pack_into('<HHHB5H', header, at + 25, 4, 900, 18000, 0, 5, 65535, 0, 0, 100)
        struct.pack_into('<II', header, 28, zlib.crc32(header[128:]), payload_crc)
        struct.pack_into('<I', header, 36, zlib.crc32(header[:128]))
        output.seek(0)
        output.write(header)
    verify(path)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('path', type=Path)
    p.add_argument('--recordings', type=int, default=1800)
    p.add_argument('--zones', type=int, default=4096)
    p.add_argument('--seconds', type=float, default=0)
    p.add_argument('--stereo', action='store_true')
    p.add_argument('--held', type=int, choices=range(1,25), default=16)
    p.add_argument('--tails', type=int, choices=range(5), default=4)
    args = p.parse_args()
    if args.seconds and (args.recordings!=args.zones or not 1<=args.recordings<=36):
        p.error('A sustained test bank needs one zone per recording, up to 36')
    write_bank(args.path, args.recordings, args.zones, stereo=args.stereo, seconds=args.seconds, held=args.held, tails=args.tails)

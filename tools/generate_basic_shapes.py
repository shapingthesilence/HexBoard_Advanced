#!/usr/bin/env python3
"""Build the analytic Basic Shapes bank as HWT2 and a flash initializer."""
from pathlib import Path
import math
import struct
import sys
import zlib

LEVEL_BITS = (10, 10, 10, 9, 9, 8, 8, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 6)
FRAMES = 16
TOP = 256 * math.sqrt(2)


def harmonics(h):
    odd = h % 2 == 1
    return (
        float(h == 1),
        (8 / math.pi**2) * (-1 if h // 2 % 2 else 1) / h**2 if odd else 0,
        (2 / math.pi) * (1 if odd else -1) / h,
        4 / (math.pi * h) if odd else 0,
    )


def render_level(level, bits):
    count = 1 << bits
    cut = TOP / 2 ** (level / 2)
    samples = [[0.0] * count for _ in range(FRAMES)]
    for h in range(1, min(int(cut), count // 2 - 1) + 1):
        # Half-octave raised cosine, as Sync prepares tables (prepare.mjs).
        start = max(cut / math.sqrt(2), 1)
        taper = 1 if h <= start else .5 + .5 * math.cos(2 * math.pi * math.log2(h / start))
        anchors = harmonics(h)
        cycle = [math.sin(math.tau * h * i / count) * taper for i in range(count)]
        for f, frame in enumerate(samples):
            x = 3 * f / (FRAMES - 1)
            a = min(2, int(x))
            gain = anchors[a] + (x - a) * (anchors[a + 1] - anchors[a])
            if abs(gain * taper) >= 1e-6:
                for i, value in enumerate(cycle):
                    frame[i] += value * gain
    return samples


def build():
    levels = [render_level(level, bits) for level, bits in enumerate(LEVEL_BITS)]
    # Match the old device-generated bank's brightest-level normalization.
    scale = 30000 / max(abs(sample) for frame in levels[0] for sample in frame)
    payload = bytearray()
    for level in levels:
        for frame in level:
            pcm = [max(-32767, min(32767, round(sample * scale))) for sample in frame]
            payload.extend(struct.pack(f"<{len(pcm) + 1}h", *pcm, pcm[0]))
    crc = zlib.crc32(payload)
    return struct.pack("<8I", 0x32545748, 2, len(payload), crc, FRAMES, len(levels), 0, 0) + payload


def write(output):
    bank = build()
    output.mkdir(parents=True, exist_ok=True)
    (output / "basic-shapes.hwt").write_bytes(bank)
    # Arduino places this const object in XIP flash. The HWT header is included.
    lines = ["#pragma once", "#include <cstdint>", "alignas(4) static const uint8_t kBasicShapes[] = {"]
    lines.extend("  " + ",".join(f"0x{byte:02x}" for byte in bank[at:at+24]) + ","
                 for at in range(0, len(bank), 24))
    (output / "basic_shapes.h").write_text("\n".join([*lines, "};", ""]))


if __name__ == "__main__":
    write(Path(sys.argv[1]))

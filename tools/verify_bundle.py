#!/usr/bin/env python3
"""Fail a bundle build if either embedded payload was dropped/misconfigured."""
from pathlib import Path
import sys
from prepare_bundle import payload
image=payload(Path(sys.argv[1]).read_bytes())
loader=Path(sys.argv[2]).read_bytes()
main=Path(sys.argv[3]).read_bytes()
if image not in main or loader not in main:
    raise SystemExit('Bundle verification failed: audio image or SRAM loader missing from main binary')
print(f'Bundle verified: audio {len(image)} bytes + SRAM loader {len(loader)} bytes are embedded in main')

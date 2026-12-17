#!/usr/bin/env python3
"""Insert the checked-in engine overlay into a build-local Arduino linker map."""
from pathlib import Path
import sys

if len(sys.argv) != 2:
    raise SystemExit('Usage: prepare_engine_linker.py LINKER_MAP')
path = Path(sys.argv[1])
script = path.read_text()
marker = '    .heap (NOLOAD):'
if script.count(marker) != 1 or '__hb_engine_begin' in script:
    raise SystemExit('Arduino linker layout changed; review engine workspace placement')
fragment = (Path(__file__).resolve().parent.parent / 'firmware/audio/engine_overlay.ld').read_text()
sections = fragment[fragment.index('SECTIONS {') + len('SECTIONS {'):fragment.rindex('}')]
hot_end = '        *(.time_critical*)'
bss_start = '    .tbss (NOLOAD) : {\n        . = ALIGN(4);'
if script.count(hot_end) != 1 or script.count(bss_start) != 1:
    raise SystemExit('Arduino RAM code/BSS layout changed; review bank placement')
# Keep the qualified SRAM bank phase of shared software-float routines and
# the engines' shared state after removing the physical code/globals from .data.
# Pin the generic Thumb libgcc sections selected by Arduino's soft-float ABI.
# Both entry points start at offset zero in these input sections.
# The shared reverb kernel keeps its qualified phase too (stripe offset 16).
script = script.replace(hot_end, '        . = ALIGN(32) + 16;\n        *(.time_critical.shared_reverb_kernel)\n' + hot_end + '\n        . = ALIGN(32) + 4;\n        *libgcc.a:addsf3.o(.text*)\n        . = ALIGN(32);\n        *libgcc.a:mulsf3.o(.text*)\n')
script = script.replace(bss_start, '    .tbss (NOLOAD) : {\n        . = ALIGN(32) + 24; /* shared state bank phase */')
path.write_text(script.replace(marker, sections + '\n' + marker))
print('Engine linker: fixed SRAM physical code load image + reclaimable workspace')

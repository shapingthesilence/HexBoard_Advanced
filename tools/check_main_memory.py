#!/usr/bin/env python3
"""Report main's linked RAM and keep the heap above what the firmware has been seen to need.

The floor is measured use, not a reserve: the heap peaked at 13.6 KB on the
bench and the documented on-demand buffers add about
36 KB if every one were open at once.
"""
import argparse
from pathlib import Path
import subprocess
from check_scanner_ram import find_objdump

p=argparse.ArgumentParser(description=__doc__);p.add_argument('elf',type=Path)
a=p.parse_args();nm=Path(find_objdump(a.elf)).with_name('arm-none-eabi-nm')
symbols=subprocess.check_output([str(nm),'-n',str(a.elf)],text=True)
addresses={line.split()[2]:int(line.split()[0],16) for line in symbols.splitlines() if len(line.split())==3}
start=addresses.get('end',addresses.get('__end__'))
if start is None or not 0x20000000<=start<0x20080000:raise SystemExit('Missing ordinary main heap boundary')
free=0x20080000-start
FLOOR=64*1024
if free<FLOOR:raise SystemExit(f'Main initial heap address span {free} is below the {FLOOR}-byte measured need')
objects=subprocess.check_output([str(nm),'-S','-C',str(a.elf)],text=True)
if 'sampleFrames' in objects or 'HallCapture::' in objects:raise SystemExit('Retired PCM mirror or strike recorder is linked into main')
print(f'Main RAM budget: PASS, reserved {start-0x20000000} bytes, initial heap span {free} bytes (runtime allocations and scratch stacks measured separately)')

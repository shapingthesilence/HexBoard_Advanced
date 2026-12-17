#!/usr/bin/env python3
"""Reject an audio image that can fetch clock code from XIP during QMI setup."""
from pathlib import Path
import re
import subprocess
import sys
from check_scanner_ram import find_objdump

elf = Path(sys.argv[1])
objdump = find_objdump(elf)
symbols = subprocess.check_output([objdump.replace('objdump', 'nm'), str(elf)], text=True)
clock = re.search(r'^([0-9a-f]+) T clock_get_hz$', symbols, re.M)
wrapper = '__wrap__Z19psram_reinit_timingm'
if not clock or not 0x20000000 <= int(clock[1], 16) < 0x20082000 or wrapper not in symbols:
    raise SystemExit('Audio runtime audit: FAIL (SRAM clock getter or PSRAM timing wrapper missing)')
disassembly = subprocess.check_output([objdump, '-d', '-C', str(elf)], text=True)
body = re.search(r'<psram_init\(unsigned int\)>:\n(.*?)(?=^[0-9a-f]+ <)', disassembly, re.S | re.M)
if not body or not re.search(r'\bbl\s+' + clock[1] + r' <clock_get_hz>', body[1]):
    raise SystemExit('Audio runtime audit: FAIL (PSRAM setup must call SRAM clock getter directly)')
print('Audio runtime audit: PASS, QMI setup calls clock getter directly in SRAM')

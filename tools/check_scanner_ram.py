#!/usr/bin/env python3
"""Reject direct XIP code dependencies reachable from the linked scanner loop.

Checks direct ARM branches and linker veneers; rejects indirect calls/jumps.
Does not prove data residency, IRQ behavior, or flash lockout safety. Hardware
load tests remain required. No source-name allowlist can hide a flash callee.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess


def audit(disassembly):
    blocks = {}
    for match in re.finditer(r'^([0-9a-f]+) <([^\n]+)>:\n(.*?)(?=^[0-9a-f]+ <|\Z)', disassembly, re.M | re.S):
        blocks[int(match[1], 16)] = (match[2], match[3])
    roots = [a for a, (n, _) in blocks.items() if n == 'HallScannerRuntime::loop()']
    wrappers = [a for a, (n, _) in blocks.items() if n in ('loop1', 'loop1()')]
    if not roots or not wrappers:
        return ['scanner entry or core-1 wrapper symbol missing'], 0
    roots += wrappers
    pending, seen, errors = roots.copy(), set(), []
    while pending:
        address = pending.pop()
        if address in seen:
            continue
        seen.add(address)
        name, body = blocks[address]
        if not 0x20000000 <= address < 0x20082000:
            errors.append(f'non-SRAM code: {name} at 0x{address:08x}')
        for line in body.splitlines():
            target = re.search(r'\b(?:blx?|b(?:eq|ne|cs|cc|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)?)(?:\.[nw])?\s+([0-9a-f]+)\s+<([^\n]+)>', line)
            if target:
                dest = int(target[1], 16)
                if dest in blocks:
                    pending.append(dest)
                elif not (target[2].startswith(name + '+') and 0x20000000 <= dest < 0x20082000):
                    errors.append(f'unresolved branch from {name}: {line.strip()}')
            if re.search(r'\b(?:blx|bx)\s+(?!lr\b)(?:r\d+|ip|fp|sl)\b', line):
                errors.append(f'indirect branch in {name}: {line.strip()}')
        if 'veneer' in name:
            targets = re.findall(r'\.word\s+0x([0-9a-f]+)', body)
            if not targets:
                errors.append(f'unrecognized veneer: {name}')
            for value in targets:
                dest = int(value, 16) & ~1
                if dest in blocks:
                    pending.append(dest)
                else:
                    errors.append(f'unresolved veneer: {name} -> 0x{dest:08x}')
    return sorted(set(errors)), len(seen)


def find_objdump(elf):
    installed = shutil.which('arm-none-eabi-objdump')
    if installed:
        return installed
    options = json.loads((elf.parent / 'build.options.json').read_text())
    for folder in options['hardwareFolders'].split(','):
        package = Path(folder).parents[2]
        candidates = sorted((package / 'tools/pqt-gcc').glob('*/bin/arm-none-eabi-objdump'), reverse=True)
        if candidates:
            return str(candidates[0])
    raise RuntimeError('Set --objdump to the Arduino ARM objdump executable')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('--objdump')
    args = parser.parse_args()
    text = subprocess.check_output([args.objdump or find_objdump(args.elf), '-d', '-C', str(args.elf)], text=True)
    errors, count = audit(text)
    for error in errors:
        print(error)
    print(f'Scanner RAM code audit: {"FAIL" if errors else "PASS"}, {count} reachable symbols')
    raise SystemExit(bool(errors))

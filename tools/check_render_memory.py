#!/usr/bin/env python3
"""Audit the linked audio render paths, including overlays sharing one SRAM address."""
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
from pathlib import Path
import re
import subprocess

from check_scanner_ram import find_objdump

# Worker and rack callbacks are dispatched through pointers. Physical engines
# also select a kernel image (one per exciter) at run time. Audit every
# linked choice independently.
ROOTS = ('PhysicalModel::render(', 'PhysicalModel::mix()',
         '(anonymous namespace)::fetch(void*', 'WavetableEngine::render(', 'SamplerEngine::render(', '(anonymous namespace)::block()',
         '(anonymous namespace)::physicalOutput(', 'WavetableEngine::renderWorker()',
         'SamplerEngine::renderWorker()', '(anonymous namespace)::renderUpperStrings()',
         'SynthRack::process(float*', 'WavetableEngine::rackScale(', 'WavetableEngine::rackLfo()',
         *(f'(anonymous namespace)::render{exciter}(' for exciter in ('Strike', 'Sample', 'CleanBow', 'NaturalBow')))
BRANCH = re.compile(r'\b(?:blx?|cbn?z\s+\w+,|b(?:eq|ne|cs|cc|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)?)(?:\.[nw])?\s+([0-9a-f]+)\s+<')
INDIRECT = re.compile(r'\btb[bh]\s+|\b(?:blx|bx)\s+(?!lr\b)\w+|\b(?:ldr(?:\.w)?|mov)\s+pc,')
INSTRUCTION = re.compile(r'^\s*([0-9a-f]+):\s+([0-9a-f]{4,8}(?: [0-9a-f]{4})?)\s+([^\s]+)\s*(.*)$')
TERMINATOR = re.compile(r'^(?:b(?:\.[nw])?|bx|udf|bkpt|tbb|tbh)$')
HEADER = re.compile(r'^([0-9a-f]+) <(.+)>:$')
# Review calls into these services, but keep event intake, diagnostics and
# allocator internals outside the DSP graph.
# Replacing the Physical kernel image silences every voice first (muted
# maintenance on an exciter change), so its panic/copy path is not DSP.
# Starting a note that waited for a stolen voice's fade (VoiceSteal) is note
# intake, like event dispatch: control rate on core 0 before the render jobs.
BOUNDARIES = {'panic', '__assert_func', 'abort', '(anonymous namespace)::replaceExciter()',
              'fiprintf', 'iprintf', 'malloc', 'free',
              '(anonymous namespace)::serviceSteals((anonymous namespace)::Runtime&)', 
              'Sampler::Renderer::serviceSteals()', 'PhysicalEngine::serviceSteals()'}
REQUIRED_RAM = {'__wrap_exp2f', '__wrap_exp', '__wrap___aeabi_dmul', '__wrap_expf', '__wrap_logf', '__wrap_log2f',
                '__wrap_sinf', '__wrap_cosf', '__wrap_tanf', '(anonymous namespace)::chorusDelay(long*, SynthDelay::Line*, long const*, long, unsigned int)',
                '__wrap___aeabi_d2f', '__aeabi_f2d', 'exptab0', 'exptab1', 'exptab2'}
FLASH = range(0x10000000, 0x11000000)


# Whose image a resident function enters, by its name.
ENGINE_IMAGES = (('SamplerEngine::', '.hb_sampler_code'), ('Sampler::', '.hb_sampler_code'),
                 ('WavetableEngine::', '.hb_wavetable_code'),
                 ('PhysicalEngine::', '.hb_physical_code'), ('PhysicalModel::', '.hb_physical_code'))


def inspect(disassembly, symbols, roots=ROOTS, required_ram=REQUIRED_RAM):
    # Key by output section as well as VMA. objdump's printed destination
    # *names* can refer to another overlay at the very same address.
    blocks = {}
    section = key = None
    for line in disassembly.splitlines():
        if line.startswith('Disassembly of section '):
            section = line.split()[-1][:-1]
            key = None
        elif match := HEADER.match(line):
            key = section, int(match[1], 16)
            blocks[key] = match[2], []
        elif key and line.strip():
            blocks[key][1].append(line)
    owners = defaultdict(dict)
    for (sec, addr), (_, lines) in blocks.items():
        for line in lines:
            if instruction := re.match(r'^\s*([0-9a-f]+):\s+[0-9a-f]{4}', line):
                owners[int(instruction[1], 16)][sec] = (sec, addr)
    # Include untyped assembly table labels as well as C/C++ objects.
    labels, ram, functions = {}, set(), set()
    for line in symbols.splitlines():
        match = re.match(r'^([0-9a-f]+)\s+.*?\s+(\.\w+)\s+([0-9a-f]+)\s+(?:\.hidden )?(.+)$', line)
        if match and re.search(r'\sF\s', line):
            functions.add((match[2], int(match[1], 16)))
        # Resident SRAM code, or an engine image copied into SRAM (engine_overlay.ld).
        if match and (match[2] == '.data' or match[2].startswith('.hb_')) and 0x20000000 <= int(match[1], 16) < 0x20082000:
            ram.add(match[4])
        if match and int(match[1], 16) in FLASH and not match[4].startswith('.'):
            labels[int(match[1], 16)] = match[4], int(match[3], 16)
    addresses = sorted(labels)

    def data_name(address):
        i = bisect_right(addresses, address) - 1
        if i >= 0:
            start = addresses[i]
            name, size = labels[start]
            if address == start or address - start < size:
                return name
        return None

    errors, findings, visited = set(), set(), set()
    pending = []
    errors.update('missing SRAM symbol ' + name for name in required_ram - ram)
    for prefix in roots:
        matches = [key for key, (name, _) in blocks.items() if name.startswith(prefix)]
        if not matches:
            errors.add('missing root ' + prefix)
        pending.extend(matches)
        findings.update('entry ' + blocks[key][0] for key in matches if key[1] in FLASH)
    if 'R_ARM_ABS32' not in disassembly:
        errors.add('missing linked relocations (--emit-relocs required)')

    while pending:
        key = pending.pop()
        if key in visited:
            continue
        visited.add(key)
        section, start = key
        name, lines = blocks[key]
        if name in BOUNDARIES:
            continue

        def follow(dest, origin_section=section, veneers=()):
            choices = owners.get(dest, {})
            targets = [choices[origin_section]] if origin_section in choices else choices.values()
            # Resident code of one engine calls only that engine's image: the
            # other engines' images sit at the same addresses and are not loaded.
            if origin_section not in choices:
                for prefix, image in ENGINE_IMAGES:
                    if name.startswith(prefix) and image in choices:
                        targets = [choices[image]]
                        break
            # The four Physical kernels call their resident common code.
            # In this address range other engines can have an unrelated
            # instruction (even the literal half of a veneer) at the same PC.
            if origin_section in {'.hb_physical_natural', '.hb_physical_clean', '.hb_physical_sample', '.hb_physical_strike'} and ('.hb_physical_code', dest) in functions:
                targets = [('.hb_physical_code', dest)]
            if not targets:
                errors.add(f'unresolved branch {name} -> {dest:#x}')
            for target in targets:
                if target == key:
                    continue
                target_name, body = blocks[target]
                if target_name.endswith('_veneer'):
                    # ARM linker trampoline: ldr.w pc, [pc]; .word target | 1
                    words = [int(m[1], 16) for line in body
                             if (m := re.search(r'\.word\s+0x([0-9a-f]+)', line))]
                    if (target in veneers or len(words) != 1 or
                            not any(re.search(r'\bldr\.w\s+pc, \[pc\]', line) for line in body)):
                        errors.add('unknown veneer ' + target_name)
                    else:
                        if dest in FLASH and start not in FLASH:
                            findings.add(f'{name} -> flash veneer {target_name}')
                        follow(words[0] & ~1, target[0], (*veneers, target))
                    continue
                if dest in FLASH:
                    findings.add(f'{name} -> code {target_name}')
                pending.append(target)

        indirect = Counter()
        word = None
        unnamed = set()
        last = None
        for line in lines:
            if 'R_ARM_' in line:
                kind = line.split('R_ARM_', 1)[1].split()[0]
                if kind == 'REL32' and word is not None:
                    site = int(line.split(':')[0], 16)
                    follow(((site + word) & 0xffffffff) & ~1)
                elif kind in ('ABS32', 'TARGET1'):
                    if word is None:
                        errors.add(f'unreadable pointer in {name}: {line.strip()}')
                    elif word in FLASH:
                        label = data_name(word)
                        if label is None:
                            unnamed.add(word)
                        else:
                            findings.add(f'{name} -> data {label}')
                elif kind not in ('THM_CALL', 'THM_JUMP24', 'THM_JUMP19'):
                    errors.add(f'review {kind} relocation in {name}')
                continue
            if instruction := INSTRUCTION.match(line):
                last = instruction
            literal = re.search(r'\.word\s+0x([0-9a-f]+)', line)
            word = int(literal[1], 16) if literal else None
            if branch := BRANCH.search(line):
                follow(int(branch[1], 16))
            elif match := INDIRECT.search(line):
                indirect[match[0].split()[0]] += 1
        # Assembly functions can fall through into a separately named entry.
        # Only consider contiguous executable instructions in the same section.
        if last:
            address, encoded, opcode, operands = last.groups()
            end = int(address, 16) + len(encoded.replace(' ', '')) // 2
            transfers_pc = bool(re.search(r'^(?:pop|ldm).*\bpc\b|^(?:ldr|mov).*\s+pc,', opcode + ' ' + operands))
            if ((section, end) in blocks and (section, end) not in functions and
                    not opcode.startswith(('.', 'nop')) and
                    not TERMINATOR.fullmatch(opcode) and not transfers_pc):
                follow(end)
        if unnamed:
            findings.add(f'{name} -> data unnamed flash literals ({len(unnamed)})')
        for operation, sites in indirect.items():
            findings.add(f'{name} -> indirect {operation} ({sites} sites)')
    return findings, errors, len(visited)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    args = parser.parse_args()
    tool = find_objdump(args.elf)
    def dump(flags):
        return subprocess.check_output([tool, flags, '-C', str(args.elf)], text=True)
    findings, errors, count = inspect(dump('-dr'), dump('-t'))
    policy = Path(__file__).with_name('render_memory_review.txt')
    reviewed = {line for line in policy.read_text().splitlines() if line and not line.startswith('#')}
    for finding in sorted(findings - reviewed):
        errors.add('review ' + finding)
    for line in sorted(errors):
        print(line)
    print(f'Render memory audit: {"FAIL" if errors else "PASS"}, {count} reachable symbols, {len(findings)} findings')
    raise SystemExit(bool(errors))

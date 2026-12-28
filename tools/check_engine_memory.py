#!/usr/bin/env python3
"""Audit the engine images, their shared SRAM region, flash load images and resident runtime."""
import argparse
from collections import defaultdict
import re
import subprocess
from pathlib import Path

# Physical kernel images: exciter -> output section and render root.
EXCITERS = (('strike', 'Strike'), ('sample', 'Sample'), ('clean', 'CleanBow'), ('natural', 'NaturalBow'))
IMAGES = [(e, f'.hb_physical_{e}', f'render{name}(') for e, name in EXCITERS]
from check_scanner_ram import find_objdump

# Static SRAM budget. Engines claim the audio heap in whole 4 KiB pages, so
# every page of static SRAM (.data, .bss, RAM code) is a page less for every
# engine. With exact-length reverb lines Wavetable started with 27,104 bytes
# free at 73 pages; four of those pages were given to static SRAM, which keeps
# about 10 KB for Wavetable's start (December 7, 2026). On December 9 the
# per-engine code images raised the heap to 82 pages and the HWT2 playback
# bank took 39,968 bytes of what that freed; the floor rose to 76 pages to
# keep the same room. Attacks doubled to 16,382 words (32,764 bytes of the
# Wavetable workspace, 16,380 more) and the floor rose to 80 pages. Going below
# the floor needs a Wavetable cold start on a board and a new floor here.
HEAP_PAGE = 4096
HEAP_FLOOR_PAGES = 80


# Engine images share one SRAM region (engine_overlay.ld). Group -> output sections.
GROUPS = {'rack': ('.hb_rack_code',), 'sampler': ('.hb_sampler_code',),
          'physical': ('.hb_physical_code', *(section for _, section, _ in IMAGES)),
          'wavetable': ('.hb_wavetable_code',)}
IMAGE_SECTIONS = {section: group for group, sections in GROUPS.items() for section in sections}
# Code an image may call without review: its own group and, for the two rack
# engines, the rack that is copied in with them.
MAY_CALL = {'rack': {'rack'}, 'sampler': {'sampler'}, 'physical': {'physical', 'rack'}, 'wavetable': {'wavetable', 'rack'}}
# Functions that must run from each image, so no engine-only code is left
# resident and no hot path falls back to flash.
PLACEMENT = {
    '.hb_physical_code': ('(anonymous namespace)::injectWave(', '(anonymous namespace)::impactPulse(',
                          'PhysicalModulation::advance(', 'PhysicalModulation::beginBlock(', '(anonymous namespace)::targets(',
                          'PhysicalModel::render(', 'PhysicalModel::mix(', '(anonymous namespace)::physicalOutput('),
    '.hb_wavetable_code': ('(anonymous namespace)::renderFrames(', '(anonymous namespace)::renderVoice(', '(anonymous namespace)::renderCore(',
                           '(anonymous namespace)::mixOutput('),
    '.hb_rack_code': ('SynthRack::process(', 'SynthRack::channelEffects(', 'SynthRack::globalLfo(', '(anonymous namespace)::chorusDelay(',
                      'SynthReverb::State::process(long*', 'RackDelay::process(', 'RackDelay::read(', 'RackDelay::write('),
    '.hb_sampler_code': ('Sampler::Renderer::prepareBlock(', 'SamplerEngine::mixOutput(', 'void Sampler::Renderer::render<0u>()',
                         '(anonymous namespace)::fetch(void*', 'Sampler::pageCrc32(', 'SamplerReader::copyPage(',
                         'SynthReverb::State::process(float*'),
}
# Engine-session state placed in each engine's image (HB_*_DATA).
DATA_PLACEMENT = {
    '.hb_physical_code': ('(anonymous namespace)::owners', '(anonymous namespace)::sustained', '(anonymous namespace)::stealPending'),
    '.hb_wavetable_code': ('(anonymous namespace)::transfer', '(anonymous namespace)::warpCurve', '(anonymous namespace)::drawnDrive'),
}
# Code every engine runs stays resident in static SRAM.
SHARED = ('SynthReverb::run(', '(anonymous namespace)::fill()', '(anonymous namespace)::musicDmaIrq()')
# Engine lifecycle and dispatch run while images are replaced; never reclaimable.
LIFECYCLE = ('EngineMemory::', 'SynthRender::', 'WavetableEngine::renderWorker(', 'SamplerEngine::renderWorker(',
             '(anonymous namespace)::renderUpperStrings(', 'SynthEngine::worker(', 'SynthEngine::stop(', 'SynthEngine::render(', 'PhysicalEngine::render(', 'PhysicalEngine::stop(')
SRAM = range(0x20000000, 0x20080000)
FLASH = range(0x10000000, 0x10E00000)


def audit(sections_text, symbols_text):
    sections = {}
    for name, size, address, load in re.findall(r'^\s*\d+\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)', sections_text, re.M):
        sections[name] = tuple(int(x, 16) for x in (size, address, load))
    symbols = {}
    for line in symbols_text.splitlines():
        fields = line.split()
        if fields and re.fullmatch('[0-9a-f]{8}', fields[0]):
            symbols[fields[-1]] = int(fields[0], 16)
    errors = []
    for name, phase in {'__aeabi_fadd':4, '__aeabi_fmul':0}.items():
        if symbols.get(name, -1) % 32 != phase:
            errors.append(f'shared SRAM bank phase changed: {name}')
    needed = [*IMAGE_SECTIONS, '.hb_engine_data', '.hb_engine_spare', '.heap']
    if any(name not in sections for name in needed): return ['engine image/data sections missing'], {}
    rack, sampler, common, wavetable = (sections[s] for s in ('.hb_rack_code', '.hb_sampler_code', '.hb_physical_code', '.hb_wavetable_code'))
    kernels = [sections[section] for _, section, _ in IMAGES]
    data, spare, heap = sections['.hb_engine_data'], sections['.hb_engine_spare'], sections['.heap']
    begin = rack[1]
    rack_end, common_end = rack[1]+rack[0], common[1]+common[0]
    slot = max(k[0] for k in kernels)
    slot_end = common_end + slot
    data_end = data[1] + data[0]
    wavetable_end, sampler_end = wavetable[1]+wavetable[0], sampler[1]+sampler[0]
    end = spare[1] + spare[0]
    if heap[0] < HEAP_FLOOR_PAGES*HEAP_PAGE:
        errors.append(f'static SRAM over budget: heap {heap[0]} bytes is below {HEAP_FLOOR_PAGES} pages')
    # Geometry: rack and Sampler at the region start; Physical common code and
    # Wavetable after the rack; one exciter kernel after Physical's common code.
    if sampler[1] != begin: errors.append('sampler image does not start the engine region')
    if common[1] != rack_end or wavetable[1] != rack_end: errors.append('physical and wavetable images do not follow the rack')
    if any(k[1] != common_end for k in kernels): errors.append('exciter kernels do not follow physical common code')
    if not (slot_end <= data[1] <= slot_end+32): errors.append('physical data does not follow the kernel slot')
    if end < max(data_end, wavetable_end, sampler_end) or spare[1] < data_end: errors.append('engine region does not cover every engine')
    if begin % 32 or rack_end % 32 or common_end % 32 or data[1] % 32 or end % 16: errors.append('engine image alignment')
    if not (begin in SRAM and end <= SRAM.stop): errors.append('engine region is not internal SRAM')
    expected = {'__hb_engine_begin': begin, '__hb_rack_begin': begin, '__hb_rack_end': rack_end, '__hb_rack_load': rack[2],
                '__hb_sampler_end': sampler_end, '__hb_sampler_load': sampler[2],
                '__hb_physical_begin': rack_end, '__hb_physical_end': common_end, '__hb_physical_load': common[2],
                '__hb_kernel_begin': common_end, '__hb_kernel_end': slot_end,
                **{f'__hb_{name}_end': common_end+k[0] for (name, _, _), k in zip(IMAGES, kernels)},
                **{f'__hb_{name}_load': k[2] for (name, _, _), k in zip(IMAGES, kernels)},
                '__hb_wavetable_end': wavetable_end, '__hb_wavetable_load': wavetable[2],
                '__hb_physical_data_end': data_end, '__hb_engine_end': end}
    for name, value in expected.items():
        if symbols.get(name) != value: errors.append(f'{name} does not match linked image boundaries')
    heap_start = symbols.get('end', 0)
    if not (heap_start == symbols.get('__end__') and end <= heap_start <= end+52):
        errors.append('ordinary heap overlaps workspace or wastes excessive alignment')
    images = sorted((sections[s] for s in IMAGE_SECTIONS), key=lambda s: s[2])
    for size, _, source in images:
        if not (size and source in FLASH and source+size <= FLASH.stop): errors.append('code load image is not in application flash')
    if any(a[2]+a[0] > b[2] for a, b in zip(images, images[1:])): errors.append('flash image load addresses overlap')
    if symbols.get('__bss_end__', end) > begin or symbols.get('__data_end__', end) > begin:
        errors.append('startup copy/zero region overlaps engine region')
    flash_end = sections.get('.flash_end', (0, 0, 0))
    if flash_end[1]+flash_end[0] < max(k[2]+k[0] for k in images): errors.append('code load image not covered by firmware payload')
    found = set()
    for line in symbols_text.splitlines():
        match = re.match(r'^([0-9a-f]+)\s+\w+\s+F\s+(\S+)\s+[0-9a-f]+\s+(.+)', line)
        if not match: continue
        address, section, name = int(match[1], 16), match[2], match[3]
        for _, kernel, root in IMAGES:
            if root in name:
                found.add(root)
                if section != kernel: errors.append(f'physical hot function not in its kernel image: {name}')
        for image, roots in PLACEMENT.items():
            for root in roots:
                if name.startswith(root) or (root.startswith('(') and root in name):
                    found.add(root)
                    if section != image: errors.append(f'engine hot function not in {image}: {name}')
    for line in symbols_text.splitlines():
        match = re.match(r'^([0-9a-f]+)\s+\w+\s+O\s+(\S+)\s+[0-9a-f]+\s+(.+)', line)
        if not match: continue
        section, name = match[2], match[3]
        for image, names in DATA_PLACEMENT.items():
            if name in names:
                found.add(name)
                if section != image: errors.append(f'engine session state not in {image}: {name}')
    for line in symbols_text.splitlines():
        match = re.match(r'^([0-9a-f]+)\s+\w+\s+F\s+(\S+)\s+[0-9a-f]+\s+(.+)', line)
        if not match: continue
        address, section, name = int(match[1], 16), match[2], match[3]
        for root in SHARED:
            if root in name:
                found.add(root)
                if not (address in SRAM and address < begin): errors.append(f'shared hot function is not resident SRAM: {name}')
        if any(root in name for root in LIFECYCLE) and begin <= address < end:
            errors.append(f'replacement/runtime function is reclaimable: {name}')
    missing = {root for _, _, root in IMAGES} | {r for roots in PLACEMENT.values() for r in roots} | set(SHARED) | {n for names in DATA_PLACEMENT.values() for n in names}
    if missing - found: errors.append('engine hot function roots missing: ' + ', '.join(sorted(missing - found)))
    reusable = end - begin
    footprints = {'physical': data_end-begin, 'wavetable': wavetable_end-begin, 'sampler': sampler_end-begin}
    sizes = {'rack_bytes': rack[0], 'physical_common_bytes': common[0], 'kernel_slot_bytes': slot,
             **{f'{name}_bytes': k[0] for (name, _, _), k in zip(IMAGES, kernels)},
             'wavetable_bytes': wavetable[0], 'sampler_bytes': sampler[0], 'physical_data_bytes': data[0],
             'reusable_bytes': reusable, **{f'{engine}_pool_bytes': reusable-used for engine, used in footprints.items()},
             'heap_bytes': heap[0], 'heap_pages': heap[0]//HEAP_PAGE, 'page_slack_bytes': heap[0]%HEAP_PAGE,
             'static_budget_bytes': heap[0]-HEAP_FLOOR_PAGES*HEAP_PAGE}
    return errors, sizes


HEADER = re.compile(r'^([0-9a-f]+) <(.+)>:$')
RELOCATION = re.compile(r'^\s*[0-9a-f]+:\s+R_ARM_(\w+)\s+(.+?)(?:[+-]0x[0-9a-f]+)?$')


def entries(disassembly, symbols_text):
    """Calls and pointers into an engine image from code outside it. Each one
    runs only while that engine is selected, so each is reviewed by name."""
    where, spans = defaultdict(set), defaultdict(list)
    for line in symbols_text.splitlines():
        match = re.match(r'^([0-9a-f]+)\s+.*?\s(\.\S+)\s+([0-9a-f]+)\s+(?:\.hidden )?(.+)$', line)
        if match:
            where[match[4]].add(match[2])
            spans[match[2]].append((int(match[1], 16), int(match[3], 16), match[4]))
    def named(section, address):
        # A section-relative relocation (local data): ARM keeps the addend in
        # the word itself, so name the object that word points into.
        if address is None: return section
        hits = [name for start, size, name in spans[section] if start <= address < start + max(size, 1) and not name.startswith('.')]
        return hits[0] if hits else section
    found, section, caller, word = set(), None, None, None
    for line in disassembly.splitlines():
        if literal := re.search(r'\.word\s+0x([0-9a-f]+)', line):
            word = int(literal[1], 16)
        elif not line.lstrip().startswith(tuple('0123456789abcdef')) or 'R_ARM_' not in line:
            word = None if 'R_ARM_' not in line else word
        if line.startswith('Disassembly of section '):
            section, caller = line.split()[-1][:-1], None
        elif match := HEADER.match(line):
            caller = match[2]
        elif caller and (match := RELOCATION.match(line)):
            target = match[2].strip()
            if target.startswith('__hb_'): continue  # Image boundaries, not code.
            targets = {target} if target.startswith('.') else where.get(target, set())
            for target_section in targets:
                group = IMAGE_SECTIONS.get(target_section)
                if group is None: continue
                own = IMAGE_SECTIONS.get(section)
                if own and group in MAY_CALL[own]: continue
                label = named(target_section, word) if target.startswith('.') else target
                found.add(f'{caller} -> {group}: {label}')
    return found


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    args = parser.parse_args()
    objdump = find_objdump(args.elf)
    symbols_text = subprocess.check_output([objdump, '-t', '-C', str(args.elf)], text=True)
    errors, sizes = audit(subprocess.check_output([objdump, '-h', str(args.elf)], text=True), symbols_text)
    review = Path(__file__).with_name('engine_image_entries.txt')
    reviewed = {line for line in review.read_text().splitlines() if line and not line.startswith('#')}
    found = entries(subprocess.check_output([objdump, '-dr', '-C', str(args.elf)], text=True), symbols_text)
    errors += [f'review engine image entry {entry}' for entry in sorted(found - reviewed)]
    for error in errors: print(error)
    print(f'Engine RAM audit: {"FAIL" if errors else "PASS"}, {len(found)} image entries, {sizes}')
    raise SystemExit(bool(errors))

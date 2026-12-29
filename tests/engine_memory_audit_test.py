import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
from check_engine_memory import audit, entries, PLACEMENT, SHARED, DATA_PLACEMENT, HEAP_FLOOR_PAGES, HEAP_PAGE

IMAGES = [(e, f'render{name}()') for e, name in (('strike', 'Strike'), ('sample', 'Sample'), ('clean', 'CleanBow'), ('natural', 'NaturalBow'))]
BEGIN = 0x20001000

def layout(kernel_sizes=None, rack=0x400, common=0x800, wavetable=0x1000, sampler=0xc00, heap=336428):
    """Linked sections/symbols: the rack at the region start, then Physical
    common code, the Wavetable image and the Sampler image, then the exciter
    kernels and Physical's data, then the spare pool."""
    kernel_sizes = kernel_sizes or {'strike': 0x1000}
    sizes = [kernel_sizes.get(name, 0x800) for name, _ in IMAGES]
    rack_end, common_end = BEGIN + rack, BEGIN + rack + common
    slot_end = common_end + max(sizes)
    data, data_size = slot_end, 0x1000
    end = max(data + data_size, rack_end + wavetable, rack_end + sampler)
    load = 0x10010000
    lines, values, n = [], {}, 0
    def section(name, size, address):
        nonlocal load, n
        lines.append(f'{n} {name} {size:08x} {address:08x} {load:08x}'); n += 1
        start = load; load += size; return start
    values['__hb_rack_load'] = section('.hb_rack_code', rack, BEGIN)
    values['__hb_physical_load'] = section('.hb_physical_code', common, rack_end)
    values['__hb_wavetable_load'] = section('.hb_wavetable_code', wavetable, rack_end)
    values['__hb_sampler_load'] = section('.hb_sampler_code', sampler, rack_end)
    for (name, _), size in zip(IMAGES, sizes):
        values[f'__hb_{name}_load'] = section(f'.hb_physical_{name}', size, common_end)
        values[f'__hb_{name}_end'] = common_end + size
    lines += [f'{n} .hb_engine_data {data_size:08x} {data:08x} {load:08x}',
              f'{n+1} .hb_engine_spare {end-data-data_size:08x} {data+data_size:08x} {load:08x}',
              f'{n+2} .heap {heap:08x} {end:08x} {end:08x}',
              f'{n+3} .flash_end 00000014 {load+0x400:08x} {load+0x400:08x}']
    values.update({'__hb_engine_begin': BEGIN, '__hb_rack_begin': BEGIN, '__hb_rack_end': rack_end,
                   '__hb_sampler_end': rack_end + sampler, '__hb_physical_begin': rack_end, '__hb_physical_end': common_end,
                   '__hb_kernel_begin': common_end, '__hb_kernel_end': slot_end, '__hb_wavetable_end': rack_end + wavetable,
                   '__hb_physical_data_end': data + data_size, '__hb_engine_end': end, '__end__': end, 'end': end,
                   '__bss_end__': BEGIN, '__data_end__': 0x20000800,
                   '__aeabi_fadd': 0x20000104, '__aeabi_fmul': 0x20000200})
    addresses = {'.hb_rack_code': BEGIN, '.hb_sampler_code': rack_end, '.hb_physical_code': rack_end, '.hb_wavetable_code': rack_end}
    functions = [f'{common_end:08x} l F .hb_physical_{name} 00000010 {root}' for name, root in IMAGES]
    for image, roots in PLACEMENT.items():
        functions += [f'{addresses[image]+16*i:08x} l F {image} 00000010 {root}' for i, root in enumerate(roots)]
    functions += [f'{0x20000300+16*i:08x} l F .data 00000010 {root}' for i, root in enumerate(SHARED)]
    for image, names in DATA_PLACEMENT.items():
        functions += [f'{addresses[image]+0x200+16*i:08x} l O {image} 00000010 {name}' for i, name in enumerate(names)]
    functions.append('10000100 g F .text 00000010 EngineMemory::begin(EngineMemory::Code)')
    symbols = '\n'.join(f'{value:08x} g .test 00000000 {name}' for name, value in values.items()) + '\n' + '\n'.join(functions)
    return '\n'.join(lines), symbols

class EngineLayoutTest(unittest.TestCase):
    def setUp(self):
        self.sections, self.symbols = layout()
    def test_valid(self):
        errors, sizes = audit(self.sections, self.symbols)
        self.assertEqual(errors, [])
        # Each engine's pool is the region less the images it loads.
        self.assertEqual(sizes['physical_pool_bytes'], 0)
        self.assertEqual(sizes['wavetable_pool_bytes'], sizes['reusable_bytes'] - 0x400 - 0x1000)
        self.assertEqual(sizes['sampler_pool_bytes'], sizes['reusable_bytes'] - 0x400 - 0xc00)
    def test_wavetable_reuses_physical_common_code(self):
        sizes = audit(*layout(common=0x2000))[1]
        self.assertEqual(sizes['wavetable_pool_bytes'], audit(*layout())[1]['wavetable_pool_bytes'] + 0x1800)
    def test_static_sram_budget(self):
        errors, sizes = audit(*layout(heap=HEAP_FLOOR_PAGES*HEAP_PAGE))
        self.assertEqual(errors, [])
        self.assertEqual((sizes['heap_pages'], sizes['static_budget_bytes']), (HEAP_FLOOR_PAGES, 0))
        self.assertTrue(audit(*layout(heap=HEAP_FLOOR_PAGES*HEAP_PAGE-1))[0])
    def test_engine_code_cannot_stay_resident(self):
        for image, roots in PLACEMENT.items():
            moved = self.symbols.replace(f' l F {image} 00000010 {roots[0]}', f' l F .data 00000010 {roots[0]}')
            self.assertTrue(audit(self.sections, moved)[0], image)
    def test_engine_code_cannot_fall_back_to_flash(self):
        root = PLACEMENT['.hb_sampler_code'][0]
        self.assertTrue(audit(self.sections, self.symbols.replace(f' l F .hb_sampler_code 00000010 {root}', f' l F .text 00000010 {root}'))[0])
    def test_engine_session_state_cannot_stay_resident(self):
        name = DATA_PLACEMENT['.hb_wavetable_code'][0]
        self.assertTrue(audit(self.sections, self.symbols.replace(f' l O .hb_wavetable_code 00000010 {name}', f' l O .bss 00000010 {name}'))[0])
    def test_shared_code_stays_resident(self):
        self.assertTrue(audit(self.sections, self.symbols.replace(f'20000300 l F .data 00000010 {SHARED[0]}', f'{BEGIN:08x} l F .hb_rack_code 00000010 {SHARED[0]}'))[0])
    def test_kernel_slot_follows_largest_exciter(self):
        errors, sizes = audit(*layout({'strike': 0x800, 'natural': 0x1000}))
        self.assertEqual(errors, [])
        self.assertEqual(sizes['kernel_slot_bytes'], 0x1000)
    def test_every_exciter_image_required(self):
        self.assertTrue(audit(self.sections.replace('.hb_physical_natural', '.hb_physical_other'), self.symbols)[0])
    def test_hot_path_cannot_fall_back_to_flash(self):
        self.assertTrue(audit(self.sections, self.symbols.replace(' l F .hb_physical_natural', ' l F .text'))[0])
    def test_images_follow_the_rack(self):
        self.assertTrue(audit(self.sections.replace(f'.hb_sampler_code 00000c00 {BEGIN+0x400:08x}', f'.hb_sampler_code 00000c00 {BEGIN+0x410:08x}'), self.symbols)[0])
    def test_missing_load_image(self):
        flash_end = self.sections.splitlines()[-1].split()[3]
        self.assertTrue(audit(self.sections.replace(f'{flash_end} {flash_end}', '10010000 10010000'), self.symbols)[0])
    def test_startup_zero_overlap(self):
        self.assertTrue(audit(self.sections, self.symbols.replace(f'{BEGIN:08x} g .test 00000000 __bss_end__', f'{BEGIN+0x1000:08x} g .test 00000000 __bss_end__'))[0])
    def test_loader_must_remain_resident(self):
        self.assertTrue(audit(self.sections, self.symbols.replace('10000100 g F .text', f'{BEGIN+0x100:08x} g F .hb_rack_code'))[0])
    def test_bank_phase(self):
        self.assertTrue(audit(self.sections, self.symbols.replace('20000104 g .test', '2000010c g .test'))[0])

class ImageEntryTest(unittest.TestCase):
    SYMBOLS = '\n'.join(['20001000 l F .hb_rack_code 00000010 SynthRack::process(long*, unsigned int)',
                         '20001000 l F .hb_sampler_code 00000010 SamplerEngine::mixOutput(Runtime&)',
                         '20001400 l F .hb_physical_code 00000010 PhysicalModel::mix()',
                         '10000100 g F .text 00000010 SynthEngine::render()'])
    def dump(self, section, caller, target):
        return f'Disassembly of section {section}:\n\n00000000 <{caller}>:\n   0:\tf000 f800 \tbl\t0 <x>\n\t\t\t0: R_ARM_THM_CALL\t{target}\n'
    def test_resident_dispatch_into_an_image_is_reviewed(self):
        self.assertEqual(entries(self.dump('.text', 'SynthEngine::render()', 'PhysicalModel::mix()'), self.SYMBOLS), {'SynthEngine::render() -> physical: PhysicalModel::mix()'})
    def test_engines_may_call_their_own_images_and_the_rack(self):
        self.assertEqual(entries(self.dump('.hb_physical_code', 'block', 'SynthRack::process(long*, unsigned int)'), self.SYMBOLS), set())
    def test_sampler_may_call_the_rack(self):
        self.assertEqual(entries(self.dump('.hb_sampler_code', 'room', 'SynthRack::process(long*, unsigned int)'), self.SYMBOLS), set())
    def test_boundaries_are_not_entries(self):
        self.assertEqual(entries(self.dump('.text', 'EngineMemory::begin', '__hb_rack_end'), self.SYMBOLS + '\n20001400 g .hb_rack_code 00000000 __hb_rack_end'), set())

if __name__ == '__main__': unittest.main()

"""Linked hot-path regressions that cannot be checked by root symbol placement."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from check_render_memory import inspect

DISASSEMBLY = """Disassembly of section .hb_physical_strike:
20021000 <other>:
20021000: 4770       bx lr
Disassembly of section .hb_wavetable_code:
20021000 <render>:
20021000: f000 f802  bl 20021008 <trig_veneer>
20021004: 4798       blx r3
20021006: 4770       bx lr
20021008 <trig_veneer>:
20021008: f85f f000  ldr.w pc, [pc]
2002100c: 10000001   .word 0x10000001
Disassembly of section .text:
10000000 <trig>:
10000000: f000 f802  bl 10000008 <reduce>
10000004: 4770       bx lr
10000008 <reduce>:
10000008: 4770       bx lr
1000000c: 10010004   .word 0x10010004
            1000000c: R_ARM_ABS32 .rodata
"""
SYMBOLS = '10010000 l     O .rodata 00000010 coefficients\n'


class RenderMemoryAuditTest(unittest.TestCase):
    def test_veneer_math_table_and_callback(self):
        findings, errors, _ = inspect(DISASSEMBLY, SYMBOLS, ('render',), set())
        self.assertEqual(errors, set())
        self.assertEqual(findings, {'render -> code trig', 'trig -> code reduce',
                                    'reduce -> data coefficients', 'render -> indirect blx (1 sites)'})

    def test_an_engines_resident_code_enters_only_its_own_image(self):
        # Sampler and Wavetable images share an address after the rack; only one is ever loaded.
        disassembly = """Disassembly of section .hb_sampler_code:
20021000 <mix>:
20021000: 4770       bx lr
Disassembly of section .hb_wavetable_code:
20021000 <voices>:
20021000: f000 f802  bl 20021008 <sine_veneer>
20021004: 4770       bx lr
20021008 <sine_veneer>:
20021008: f85f f000  ldr.w pc, [pc]
2002100c: 10000001   .word 0x10000001
Disassembly of section .text:
10000000 <sine>:
10000000: 4770       bx lr
10000004: 10010004   .word 0x10010004
            10000004: R_ARM_ABS32 .rodata
10000010 <SamplerEngine::render()>:
10000010: f021 f7f6  bl 20021000 <mix>
10000014: 4770       bx lr
10000020 <shared()>:
10000020: f021 f7ee  bl 20021000 <mix>
10000024: 4770       bx lr
"""
        findings, errors, _ = inspect(disassembly, SYMBOLS, ('SamplerEngine::render()',), set())
        self.assertEqual(errors, set())
        self.assertEqual(findings, {'entry SamplerEngine::render()'})
        # Code that names no engine is still followed into every image at that address.
        findings, _, _ = inspect(disassembly, SYMBOLS, ('shared()',), set())
        self.assertIn('voices -> code sine', findings)

    def test_other_overlay_at_same_address_has_no_flash_edge(self):
        findings, errors, _ = inspect(DISASSEMBLY, SYMBOLS, ('other',), set())
        self.assertEqual((findings, errors), (set(), set()))

    def test_physical_kernel_uses_resident_common_function(self):
        text = DISASSEMBLY.replace("20021000: 4770       bx lr", "20021000: f000 f802  bl 20021008 <common>")
        text += "Disassembly of section .hb_physical_code:\n20021008 <common>:\n20021008: 4770       bx lr\n"
        symbols = SYMBOLS + "20021008 l     F .hb_physical_code 00000002 common\n"
        findings, errors, _ = inspect(text, symbols, ('other',), set())
        self.assertEqual((findings, errors), (set(), set()))

    def test_fail_closed(self):
        damaged = DISASSEMBLY.replace('.word 0x10000001', '.short 0').replace('R_ARM_ABS32', 'R_ARM_NEW')
        _, errors, _ = inspect(damaged, SYMBOLS, ('render', 'missing'), {'coefficients'})
        self.assertIn('unknown veneer trig_veneer', errors)
        self.assertIn('missing root missing', errors)
        self.assertIn('missing SRAM symbol coefficients', errors)
        self.assertTrue(any('missing linked relocations' in e for e in errors))


if __name__ == '__main__':
    unittest.main()

import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from check_scanner_ram import audit as check_binary

def audit(text):
    return check_binary(text + '\n20000200 <loop1>:\n20000200: f000 f800 bl 20000000 <HallScannerRuntime::loop()>\n20000204: e7fc b.n 20000200 <loop1>\n')

class RamAuditTests(unittest.TestCase):
    def test_direct_flash(self):
        text = '''20000000 <HallScannerRuntime::loop()>:
20000000: f000 f800 bl 10000100 <memset>
10000100 <memset>:
10000100: 4770 bx lr
'''
        self.assertIn('non-SRAM', '\n'.join(audit(text)[0]))
    def test_veneer_flash(self):
        text = '''20000000 <HallScannerRuntime::loop()>:
20000000: f000 f800 bl 20000100 <__memset_veneer>
20000100 <__memset_veneer>:
20000100: f85f f000 ldr.w pc, [pc]
20000104: 10000101 .word 0x10000101
10000100 <memset>:
10000100: 4770 bx lr
'''
        self.assertIn('non-SRAM', '\n'.join(audit(text)[0]))
    def test_ram_and_local_branch(self):
        text = '''20000000 <HallScannerRuntime::loop()>:
20000000: d100 bne.n 20000004 <HallScannerRuntime::loop()+0x4>
20000002: f000 f800 bl 20000100 <helper()>
20000004: 4770 bx lr
20000100 <helper()>:
20000100: 4770 bx lr
'''
        self.assertEqual(audit(text), ([], 3))
    def test_indirect(self):
        self.assertTrue(audit('20000000 <HallScannerRuntime::loop()>:\n20000000: 4798 blx r3\n')[0])
    def test_missing_entry(self): self.assertTrue(audit('')[0])
    def test_missing_wrapper(self):
        self.assertTrue(check_binary('20000000 <HallScannerRuntime::loop()>:\n20000000: 4770 bx lr\n')[0])
    def test_unresolved(self):
        self.assertTrue(audit('20000000 <HallScannerRuntime::loop()>:\n20000000: f000 f800 bl 10001000 <missing>\n')[0])

if __name__ == '__main__': unittest.main()

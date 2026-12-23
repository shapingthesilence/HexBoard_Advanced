import importlib.util
from pathlib import Path
import struct
import subprocess
import unittest
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
spec=importlib.util.spec_from_file_location('bundle',Path(__file__).resolve().parent.parent/'tools/prepare_bundle.py')
bundle=importlib.util.module_from_spec(spec);spec.loader.exec_module(bundle)
def block(index=0,count=2,address=0x10000000,family=0xe48bff59):
    b=bytearray(512);struct.pack_into('<8I',b,0,0x0a324655,0x9e5d5157,0x2000,address,256,index,count,family)
    b[32:288]=bytes([index%256])*256;struct.pack_into('<I',b,508,0x0ab16f30);return b
class BundleTest(unittest.TestCase):
    def test_release_runs_host_once_and_builds_all_images(self):
        root = Path(__file__).resolve().parents[1]
        plan = subprocess.check_output(['make', '-n', 'check-release', 'BUILD_DIR=out', 'MAIN_BUILD_DIR=out/main'], cwd=root, text=True)
        self.assertEqual(plan.count('tests/run_host_tests.py'), 1)
        for image in ('main', 'audio', 'bundle'):
            self.assertEqual(plan.count(f'--build-path "out/{image}"'), 1)
        self.assertEqual(plan.count('tools/verify_bundle.py'), 1)

    def test_good(self):
        self.assertEqual(bundle.payload(block()+block(1,address=0x10000100)),bytes(256)+bytes([1])*256)
    def test_reject(self):
        for image in [b'',block(),block()+block(),block(count=1,address=0x20000000),block(count=1,family=0xe48bff5a),
                      block()+block(1,address=0x10000200),block()+block(2,address=0x10000100),bytes(512)]:
            with self.assertRaises(ValueError):bundle.payload(image)
    def test_e10_blocks(self):
        # picotool's RP2350-E10 workaround blocks are skipped however they are numbered (macOS and Linux builds differ).
        image=block()+block(1,address=0x10000100)
        for numbering in [(0,2),(0,1),(1,2)]:
            e10=block(numbering[0],numbering[1],0x10ffff00,0xe48bff57)
            self.assertEqual(bundle.payload(e10+image),bytes(256)+bytes([1])*256)
        self.assertEqual(bundle.payload(block(0,2,0x10ffff00,0xe48bff57)+block(1,2,0x10ffff00,0xe48bff57)+image),bytes(256)+bytes([1])*256)
        with self.assertRaises(ValueError):bundle.payload(block(0,2,0x10000000,0xe48bff57)+image)  # Only aimed past the image.
    def test_large_audio_and_limit(self):
        count = 1024 * 1024 // 256
        image = b''.join(block(i,count,0x10000000+i*256) for i in range(count))
        self.assertEqual(len(bundle.payload(image)), 1024 * 1024)
        with self.assertRaises(ValueError):
            bundle.payload(block(count=1,address=0x10000000+bundle.IMAGE_LIMIT))
if __name__=='__main__':unittest.main()

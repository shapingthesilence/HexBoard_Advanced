"""SDK publication must validate dependencies and leave installed cores intact."""
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('project_arduino', Path(__file__).resolve().parents[1] / 'tools/arduino_cli.py')
cli = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cli)


class PicoSdkTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.core = self.root / 'installed/6.2.0'
        for name in ('lib/rp2350', 'include/rp2350/pico_base/pico', 'pico-sdk/lib/tinyusb', 'cores'):
            (self.core / name).mkdir(parents=True)
        (self.core / 'lib/rp2350/libpico.a').write_bytes(b'installed-runtime')
        (self.core / 'include/rp2350/pico_base/pico/version.h').write_bytes(b'installed-version')
        (self.core / 'pico-sdk/lib/tinyusb/header.h').write_bytes(b'arduino-usb-pin')
        self.cache = self.root / 'build/dependencies/pico-sdk-2.3.1'
        self.cache.mkdir(parents=True)
        archive = self.cache / 'source.tar.gz'
        with tarfile.open(archive, 'w:gz') as out:
            for name, data in [('src/header.h', b'new-sdk-header')]:
                member = tarfile.TarInfo('pico-sdk-2.3.1/' + name)
                member.size = len(data)
                out.addfile(member, io.BytesIO(data))
            member = tarfile.TarInfo('pico-sdk-2.3.1/lib')
            member.type = tarfile.DIRTYPE
            member.mode = 0o755
            out.addfile(member)
        (self.cache / 'libpico.a').write_bytes(b'new-runtime')
        (self.cache / 'version.h').write_bytes(b'new-version')
        files = {'source.tar.gz': {}, 'libpico.a': {'path': 'lib/rp2350/libpico.a'},
                 'version.h': {'path': 'include/rp2350/pico_base/pico/version.h'}}
        for name, entry in files.items():
            entry['sha256'] = hashlib.sha256((self.cache / name).read_bytes()).hexdigest()
        manifest = self.root / 'manifest.json'
        manifest.write_text(json.dumps({'version': '2.3.1', 'arduino_core': '6.2.0', 'files': files}))
        self.patches = [patch.object(cli, 'ROOT', self.root), patch.object(cli, 'MANIFEST', manifest),
                        patch.object(cli.subprocess, 'check_output', return_value='runtime.platform.path=' + str(self.core))]
        for p in self.patches:
            p.start()
        self.original = {str(p.relative_to(self.core)): p.read_bytes() for p in self.core.rglob('*') if p.is_file()}

    def tearDown(self):
        for name, data in self.original.items():
            self.assertEqual((self.core / name).read_bytes(), data)
        for p in reversed(self.patches):
            p.stop()
        self.temp.cleanup()

    def test_matching_runtime_headers_and_arduino_library_pin(self):
        platform = cli.prepare('fake-cli')
        self.assertEqual((platform / 'lib/rp2350/libpico.a').read_bytes(), b'new-runtime')
        self.assertEqual((platform / 'include/rp2350/pico_base/pico/version.h').read_bytes(), b'new-version')
        self.assertEqual((platform / 'pico-sdk/src/header.h').read_bytes(), b'new-sdk-header')
        self.assertEqual((platform / 'pico-sdk/lib/tinyusb/header.h').read_bytes(), b'arduino-usb-pin')
        self.assertEqual(cli.prepare('fake-cli'), platform)

    def test_corrupt_dependency_cannot_publish(self):
        (self.cache / 'libpico.a').write_bytes(b'corrupt')
        with self.assertRaisesRegex(RuntimeError, 'hash mismatch'):
            cli.prepare('fake-cli')
        self.assertFalse((self.root / 'build/pico-sdk-2.3.1/ready').exists())

    def test_partial_setup_is_rebuilt(self):
        destination = self.root / 'build/pico-sdk-2.3.1'
        destination.mkdir()
        (destination / 'incomplete').write_text('interrupted')
        platform = cli.prepare('fake-cli')
        self.assertTrue((platform.parent / 'ready').is_file())
        self.assertFalse((destination / 'incomplete').exists())

    def test_unreviewed_framework_cannot_publish(self):
        with patch.object(cli.subprocess, 'check_output', return_value='runtime.platform.path=/some/other/6.3.0'):
            with self.assertRaisesRegex(RuntimeError, 'Review'):
                cli.prepare('fake-cli')
        self.assertFalse((self.root / 'build/pico-sdk-2.3.1/ready').exists())


if __name__ == '__main__':
    unittest.main()

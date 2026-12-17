#!/usr/bin/env python3
"""Arduino-Pico 6.2.0 with a pinned, project-local Pico SDK 2.3.1 runtime.

Keep installed packages untouched. SDK source and the matching Arduino-Pico
RP2350 archive/generated headers are hash-checked; Arduino's existing USB,
allocator and platform integration stay selected. HEXBOARD_PICO_SDK=installed
selects the unmodified installation for explicit baseline comparisons.
"""
import hashlib
import fcntl
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / 'tools/pico_sdk.json'


def prepare_locked(cli):
    manifest = json.loads(MANIFEST.read_text())
    raw = subprocess.check_output([cli, 'compile', '--show-properties=expanded',
        '--fqbn', 'rp2040:rp2040:generic_rp2350', str(ROOT)], text=True)
    props = dict(line.split('=', 1) for line in raw.splitlines() if '=' in line)
    base = Path(props['runtime.platform.path'])
    if base.name != manifest['arduino_core']:
        raise RuntimeError('Review tools/pico_sdk.json for this Arduino-Pico version: ' + str(base))
    destination = ROOT / 'build' / ('pico-sdk-' + manifest['version'])
    platform = destination / 'platform'
    fingerprint = hashlib.sha256(MANIFEST.read_bytes() + Path(__file__).read_bytes() + str(base).encode()).hexdigest()
    stamp = destination / 'ready'
    if stamp.is_file() and stamp.read_text() == fingerprint:
        return platform
    cache = ROOT / 'build/dependencies' / ('pico-sdk-' + manifest['version'])
    cache.mkdir(parents=True, exist_ok=True)
    for name, spec in manifest['files'].items():
        path = cache / name
        if not path.is_file():
            url = spec.get('url') or ('https://raw.githubusercontent.com/earlephilhower/arduino-pico/' +
                manifest['arduino_revision'] + '/' + spec['path'])
            staged = path.with_suffix('.download')
            try:
                urllib.request.urlretrieve(url, staged)
                staged.replace(path)
            finally:
                staged.unlink(missing_ok=True)
        if hashlib.sha256(path.read_bytes()).hexdigest() != spec['sha256']:
            raise RuntimeError('Pico SDK dependency hash mismatch: ' + str(path))
    if destination.exists():
        shutil.rmtree(destination)
    platform.mkdir(parents=True)
    for child in base.iterdir():
        if child.name not in ('pico-sdk', 'include', 'lib'):
            (platform / child.name).symlink_to(child, target_is_directory=child.is_dir())
    # Real directory trees with symlinked files let us replace selected files
    # without writing through a directory symlink into the installed core.
    def link_file(src, dst):
        os.symlink(src, dst)
        return dst
    for name in ('include', 'lib'):
        shutil.copytree(base / name, platform / name, symlinks=True, copy_function=link_file)
    with tarfile.open(cache / 'source.tar.gz') as archive:
        for member in archive.getmembers():
            parts = Path(member.name).parts
            if not parts or '..' in parts or Path(member.name).is_absolute():
                raise RuntimeError('Invalid SDK archive path')
        if sys.version_info >= (3, 12):
            archive.extractall(destination, filter='data')
        else:
            archive.extractall(destination)
    source = destination / ('pico-sdk-' + manifest['version'])
    source.rename(platform / 'pico-sdk')
    # Arduino owns these library integrations. Preserve its source headers
    # and pins (wireless stacks are unused here); SDK 2.3.1 did not update TinyUSB.
    for child in (base / 'pico-sdk/lib').iterdir():
        target = platform / 'pico-sdk/lib' / child.name
        if target.is_dir() and not any(target.iterdir()):
            target.rmdir()
        if not target.exists():
            target.symlink_to(child, target_is_directory=child.is_dir())
    for name, spec in manifest['files'].items():
        if 'path' in spec:
            target = platform / spec['path']
            target.unlink(missing_ok=True)
            shutil.copy2(cache / name, target)
    stamp.write_text(fingerprint)
    return platform


def prepare(cli):
    lock = ROOT / 'build/dependencies/pico-sdk.lock'
    lock.parent.mkdir(parents=True, exist_ok=True)
    with lock.open('a') as handle:
        fcntl.flock(handle, fcntl.LOCK_EX)
        return prepare_locked(cli)


def main():
    cli = os.environ.get('HEXBOARD_ARDUINO_CLI', 'arduino-cli')
    args = sys.argv[1:]
    if args and args[0] == 'compile' and os.environ.get('HEXBOARD_PICO_SDK') != 'installed':
        args += ['--build-property', 'runtime.platform.path=' + str(prepare(cli))]
    return subprocess.call([cli, *args])


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        raise SystemExit('Project Pico SDK setup failed: ' + str(error))

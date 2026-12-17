#!/usr/bin/env python3
"""Generate the firmware's invariant Q15 sampler filter bank."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def write(output):
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    flags = ['-std=c++17', '-O2', '-ffp-contract=off']
    if sys.platform == 'darwin':
        sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
        headers = Path(sdk) / 'usr/include/c++/v1'
        if headers.is_dir():
            flags += ['-isystem', str(headers)]
    with tempfile.TemporaryDirectory(dir=output) as temp:
        binary = Path(temp) / 'sampler-kernels'
        source = Path(__file__).with_suffix('.cpp')
        subprocess.run([os.environ.get('CXX', 'c++'), *flags, str(source), '-o', str(binary)], check=True)
        header = Path(temp) / 'sampler_kernels.h'
        with header.open('wb') as stream:
            subprocess.run([str(binary)], stdout=stream, check=True)
        header.replace(output / header.name)


if __name__ == '__main__':
    write(Path(sys.argv[1]))

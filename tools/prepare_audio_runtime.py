#!/usr/bin/env python3
"""Place QMI startup and measured render math sections in SRAM using local SDK objects."""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
out = Path(sys.argv[1]).resolve()
out.mkdir(parents=True, exist_ok=True)
cli = sys.argv[2] if len(sys.argv) > 2 else 'arduino-cli'
raw = subprocess.check_output([cli, 'compile', '--show-properties=expanded',
    '--build-path', str(out / 'properties'), '--fqbn', 'rp2040:rp2040:generic_rp2350',
    str(root)], text=True)
props = dict(line.split('=', 1) for line in raw.splitlines() if '=' in line)
core, tool = Path(props['runtime.platform.path']), Path(props['compiler.path'])
# Only rename selected function/data sections. All other sections of each SDK
# object keep the default placement and normal linker garbage collection.
def place(member, output, names):
    obj = out / output
    obj.write_bytes(subprocess.check_output([str(tool / 'arm-none-eabi-ar'), 'p',
        str(core / 'lib/rp2350/libpico.a'), member]))
    listing = subprocess.check_output([str(tool / 'arm-none-eabi-objdump'), '-h', str(obj)], text=True)
    sections = {line.split()[1] for line in listing.splitlines() if line.split() and line.split()[0].isdigit()}
    args = []
    for name in names:
        section = '.text.' + name
        if section not in sections:
            raise SystemExit(f'SDK section {member}:{section} changed; review audio RAM placement')
        args.extend(['--rename-section', f'{section}=.time_critical.audio_{name}'])
    subprocess.run([str(tool / 'arm-none-eabi-objcopy'), *args, str(obj)], check=True)

place('clocks.c.o', 'audio_clocks.o', ['clock_get_hz'])
place('float_math.c.o', 'float_math.o', ['__wrap_exp2f', '__wrap_log2f'])
# Per-voice control math every block: envelopes and body poles (expf, sinf,
# cosf), wavetable level choice (log2f -> logf) and filter coefficients (tanf).
place('float_sci_m33_vfp.S.o', 'float_sci.o', ['__wrap_expf', '__wrap_logf', '__wrap_fsin_fcos', 'frrcore_v', '__wrap_tanf'])
place('double_aeabi_dcp.S.o', 'double_aeabi.o', ['__wrap___aeabi_dmul', '__wrap___aeabi_d2f'])
place('double_sci_m33.S.o', 'double_sci.o', ['__wrap_exp', 'exptab'])

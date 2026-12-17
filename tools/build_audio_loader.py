#!/usr/bin/env python3
"""Build the freestanding RP2350 SRAM SPI loader with the installed Arduino toolchain."""
from pathlib import Path
import subprocess
import sys

root=Path(__file__).resolve().parent.parent
out=Path(sys.argv[1]).resolve(); out.mkdir(parents=True,exist_ok=True)
props=subprocess.check_output([sys.argv[2] if len(sys.argv)>2 else 'arduino-cli','compile','--show-properties=expanded','--build-path',str(out/'properties'),'--fqbn','rp2040:rp2040:generic_rp2350',str(root)],text=True)
props=dict(line.split('=',1) for line in props.splitlines() if '=' in line)
core=Path(props['runtime.platform.path'])
tool=Path(props['compiler.path'])
# hardware.h currently needs only integer types; this also catches accidental
# future Arduino dependencies instead of silently linking the runtime.
elf=out/'audio_loader.elf'; binary=out/'audio_loader.bin'
subprocess.run([str(tool/'arm-none-eabi-g++'),'-Os','-mcpu=cortex-m33','-mthumb','-mfloat-abi=soft','-std=c++17',
    '-DHEXBOARD_FREESTANDING=1','-ffreestanding','-fno-exceptions','-fno-rtti','-fno-unwind-tables','-fno-asynchronous-unwind-tables','-fno-builtin','-nostdlib',
    '-I'+str(core/'pico-sdk/src/rp2350/hardware_regs/include'),
    '-Wl,-T,'+str(root/'firmware/audio-loader/loader.ld'),'-Wl,--build-id=none',
    str(root/'firmware/audio-loader/loader.cpp'),'-o',str(elf)],check=True)
subprocess.run([str(tool/'arm-none-eabi-objcopy'),'-O','binary',str(elf),str(binary)],check=True)
b=binary.read_bytes(); b+=b'\0'*(-len(b)%4)
(out/'audio_loader.h').write_text('#pragma once\nnamespace AudioLoader {\nconstexpr uint32_t address=0x20060000;\n'
    'alignas(4) const uint8_t bytes[] = {'+','.join(f'0x{x:02x}' for x in b)+'};\n}\n')
print(f'SRAM loader: {len(b)} bytes')

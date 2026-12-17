#!/usr/bin/env python3
"""Upload a main UF2 without requiring a mounted RP2350 volume (locked macOS)."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import termios
import time

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--port',required=True)
p.add_argument('--image',default='build/bundle/HexBoard_Advanced.ino.uf2')
p.add_argument('--output',default='build/bench/picotool-upload')
a=p.parse_args()
image=Path(a.image);out=Path(a.output);out.mkdir(parents=True,exist_ok=True)
data=image.read_bytes()
if not data or len(data)%512:raise SystemExit('Invalid UF2 length')
# Firmware-only main image: do not allow a filesystem/factory UF2 here.
for at in range(0,len(data),512):
 magic0,magic1,flags,address,length,_,_,family=struct.unpack_from('<8I',data,at)
 if (magic0,magic1)!=(0x0a324655,0x9e5d5157):raise SystemExit('Invalid UF2 magic')
 if family==0xe48bff57:continue  # picotool compatibility block
 if family!=0xe48bff59 or flags!=0x2000 or length!=256 or address<0x10000000 or address+length>0x10dfe000:
  raise SystemExit('UF2 is not a main firmware-only application image')
tools=list((Path.home()/'Library/Arduino15/packages/rp2040/tools').glob('pqt-picotool/*/picotool'))
if not tools:raise SystemExit('Installed picotool not found')
tool=str(tools[-1]);report={'passed':False,'port':a.port,'image':str(image.resolve()),'sha256':hashlib.sha256(data).hexdigest(),'reset':'1200-baud touch','transport':'picotool load -v -x','requires_mounted_volume':False}
try:
 # Release the music lease before USB reset. Closing the descriptor before the
 # touch is also necessary on macOS; do not leave another monitor connected.
 from bench_serial import Device
 device=Device(a.port,out/'serial.log')
 try:device.query('synth stop');device.query('mode off')
 finally:device.close()
 fd=os.open(a.port,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK)
 try:
  attrs=termios.tcgetattr(fd);attrs[4]=attrs[5]=termios.B1200
  termios.tcsetattr(fd,termios.TCSANOW,attrs)
 finally:os.close(fd)
 for _ in range(80):
  info=subprocess.run([tool,'info'],capture_output=True,text=True)
  if info.returncode==0:break
  time.sleep(.25)
 else:raise RuntimeError('No unique BOOTSEL device appeared after the touch')
 (out/'bootloader-info.txt').write_text(info.stdout+info.stderr)
 with (out/'load.log').open('w') as log:
  subprocess.run([tool,'load','-v','-x',str(image)],stdout=log,stderr=subprocess.STDOUT,check=True)
 report['passed']=True
 print('Main firmware loaded, verified and started with picotool; no mounted volume required.')
finally:
 (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')

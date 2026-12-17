#!/usr/bin/env python3
"""Small POSIX USB-serial bench helper; no third-party packages required."""
import os, select, termios, time
from pathlib import Path

class Device:
    def __init__(self, port, log):
        self.port, self.log, self.buffer = port, log, ''
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self.fd)
        attrs[0] = attrs[1] = attrs[3] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[4] = attrs[5] = termios.B115200
        attrs[6][termios.VMIN] = attrs[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
    def record(self, direction, line):
        text = f'{time.strftime("%Y-%m-%dT%H:%M:%S")} [{self.port}] {direction} {line}'
        print(text, flush=True)
        with self.log.open('a') as f: f.write(text + '\n')
    def query(self, command, done=None, timeout=10):
        self.record('>', command)
        os.write(self.fd, (command+'\n').encode())
        end, last, lines = time.monotonic()+timeout, time.monotonic(), []
        while time.monotonic() < end:
            if not select.select([self.fd], [], [], .1)[0]:
                if done is None and lines and time.monotonic()-last > .3: return lines
                continue
            try: raw = os.read(self.fd, 65536)
            except BlockingIOError: continue
            if not raw: continue
            self.buffer += raw.decode(errors='replace'); last = time.monotonic()
            while '\n' in self.buffer:
                line, self.buffer = self.buffer.split('\n', 1); line = line.strip()
                if not line: continue
                self.record('<', line); lines.append(line)
                if done and done(line): return lines
        raise TimeoutError(f'{command}: no complete response')
    def close(self):
        os.close(self.fd)

if __name__ == '__main__':
    import argparse
    p=argparse.ArgumentParser(); p.add_argument('port'); p.add_argument('commands',nargs='+'); p.add_argument('--log',default='build/bench/serial.log'); p.add_argument('--wait-prefix'); a=p.parse_args()
    log=Path(a.log); log.parent.mkdir(parents=True,exist_ok=True)
    d=Device(a.port,log)
    try:
        for c in a.commands:
            prefix = a.wait_prefix or ('updater,result=' if c in ('updater install','updater recover')
                      else 'psram,result=' if c == 'psram test'
                      else 'sd,result=' if c == 'sd test'
                      else 'bootloader,' if c == 'bootloader' else None)
            end = (lambda line, prefix=prefix: line.startswith(prefix)) if prefix else None
            d.query(c,end,120 if end else 30)
    finally:d.close()

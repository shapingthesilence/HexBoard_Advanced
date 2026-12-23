#!/usr/bin/env python3
"""Audit scheduler hot entry residency and fully inline transport IRQs.

Foreground callbacks may call flash-resident application code. The stricter
scanner audit independently rejects every reachable XIP code dependency.
"""
import argparse,re,subprocess
from pathlib import Path
from check_scanner_ram import find_objdump

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('elf',type=Path)
a=p.parse_args()
listing=subprocess.check_output([find_objdump(a.elf),'-d','-C',str(a.elf)],text=True)
blocks={m[2]:(int(m[1],16),m[3]) for m in re.finditer(r'^([0-9a-f]+) <([^\n]+)>:\n(.*?)(?=^[0-9a-f]+ <|\Z)',listing,re.M|re.S)}
irqs=['(anonymous namespace)::'+n+'()' for n in ['releaseLink','linkIrq','midiIrq']]
hot=['MainScheduler::service()','MainScheduler::serviceUrgent()','SynthOutput::service()',
     'MidiTransport::service()','BoardLink::service()','WiredMidi::service()',
     # Per-frame calibration job: frame copy, capture, damper tracking and diagnostics.
     'BoardBringup::service()','HallScannerRuntime::copyLatestFrame(HallScanFrame&)',
     'Calibration::update(HallScanFrame const&)','Calibration::revision()',
     'SynthOutput::observeKeyDampers(HallScanFrame const&)','ThresholdStrike::serviceDiagnostics()',
     'HallScannerRuntime::velocityDiagnostics()',
     # Urgent jobs that run between every periodic job.
     'ThresholdStrike::serviceEvents()','Performance::service()','MidiIn::service()','WiredIo::readMidi(unsigned char&)',
     'HallScannerRuntime::popVelocityEvent(HallVelocityEvent&)',
     # A note-on waits for Dynamic JI's solve.
     'DynamicTuning::press(unsigned int, unsigned int, long, unsigned long)',
     'DynamicJI::Engine::solve(unsigned long, int)',
     'DynamicJI::Engine::scoreCandidate(DynamicJI::Engine::Search&, unsigned int, float) const']
errors=[]
for name in irqs+hot:
    if name not in blocks:
        errors.append('missing hot symbol: '+name);continue
    address,body=blocks[name]
    if not 0x20000000<=address<0x20082000:errors.append('non-SRAM hot entry: '+name)
    if name in irqs:
        for line in body.splitlines():
            if re.search(r'\bblx?(?:\.[nw])?\s',line):errors.append('IRQ call: '+name+' '+line.strip())
            branch=re.search(r'\bb(?:eq|ne|cs|cc|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)?(?:\.[nw])?\s+([0-9a-f]+)\s+<([^>]+)>',line)
            if branch and not branch[2].startswith(name+'+'):
                errors.append('IRQ external branch: '+name+' '+line.strip())
for error in errors:print(error)
print('Scheduler SRAM/IRQ audit: '+('FAIL' if errors else 'PASS'))
raise SystemExit(bool(errors))

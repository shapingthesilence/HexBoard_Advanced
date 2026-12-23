#!/usr/bin/env python3
"""Main-USB-only scanner gate. No calibration/storage writes or audio USB access."""
import argparse
import hashlib
import json
import subprocess
import time
from pathlib import Path
from bench_serial import Device

ROOT = Path(__file__).resolve().parent.parent


def fields(line):
    return dict(part.split('=', 1) for part in line.split(',') if '=' in part)


def query_fields(device, command, prefix, *, startup=False):
    # USB can enumerate before the bundled audio update finishes. Only extend
    # the normal timeout on evidence of an update, never for a silent board.
    def reply(line):
        return line.startswith((prefix, 'error,'))
    line = device.query(command, lambda line: reply(line) or (startup and line.startswith('updater,stage=')), 5)[-1]
    if line.startswith('updater,stage='):
        line = device.query(command, reply, 120)[-1]
    if line.startswith('error,'):
        raise RuntimeError(line)
    return fields(line)


def assess_snapshot(sample, limits):
    """Validate a whole producer window, including bounded processing overlap."""
    required = ('frame', 'settle_us', 'timing_epoch', 'window_frames', 'window_overruns',
                'window_invalid_frames', 'period_min_us', 'period_max_us',
                'jitter_pp_us', 'jitter_samples', 'valid', 'processed',
                'queue_dropped', 'queue_gaps', 'window_slack_min_us',
                'window_scan_max_us', *limits.keys())
    if any(k not in sample for k in required):
        return ['firmware lacks complete window telemetry']
    try:
        if any(not 0 <= int(sample[k]) <= 0xffffffff for k in required):
            return ['invalid unsigned telemetry']
    except (ValueError, TypeError):
        return ['invalid numeric telemetry']
    errors = []
    for key, maximum in limits.items():
        if int(sample[key]) > maximum:
            errors.append(f'{key} exceeds {maximum}: {sample[key]}')
    if int(sample['settle_us']) != 30:
        errors.append('settle must remain 30 us')
    if sample.get('timing_state') != 'measuring':
        errors.append('scanner timing not measuring')
    if int(sample['valid']) != 133 or int(sample['processed']) != 133:
        errors.append('incomplete key frame')
    if int(sample['period_min_us']) <= 0:
        errors.append('invalid minimum period')
    if int(sample['period_max_us']) - int(sample['period_min_us']) != int(sample['jitter_pp_us']):
        errors.append('inconsistent period extrema and jitter')
    # Completion includes final-column processing during the next frame's
    # first settle. It must remain within that one window, never drift into
    # subsequent columns/frames. The producer's minimum slack separately
    # includes publication and next-frame setup, not only key processing.
    if int(sample['window_scan_max_us']) > int(sample['period_min_us']) + int(sample['settle_us']):
        errors.append('processing completion exceeds next-frame settle window')
    if int(sample['window_slack_min_us']) == 0:
        errors.append('no measured column settle headroom')
    return errors


def assess(samples, epoch, limits, seconds):
    """Fail closed: an empty/stale/truncated measurement never qualifies."""
    errors = []
    if len(samples) < 2:
        return ['insufficient snapshots']
    for sample in samples:
        snapshot_errors = assess_snapshot(sample, limits)
        # Stop before comparing malformed/missing values across snapshots.
        if any(e in snapshot_errors for e in ('firmware lacks complete window telemetry',
                                              'invalid unsigned telemetry', 'invalid numeric telemetry')):
            return snapshot_errors
        errors.extend(snapshot_errors)
        if int(sample['timing_epoch']) != epoch:
            errors.append('timing epoch changed or reset was not acknowledged')

    for previous, current in zip(samples, samples[1:]):
        if int(current['frame']) <= int(previous['frame']):
            errors.append('scanner stalled or restarted')
        if int(current['window_frames']) <= int(previous['window_frames']):
            errors.append('measurement window stalled or restarted')
        if int(current['frame']) - int(previous['frame']) != int(current['window_frames']) - int(previous['window_frames']):
            errors.append('frame progress and processed window disagree')
        if int(current['window_slack_min_us']) > int(previous['window_slack_min_us']):
            errors.append('minimum settle headroom increased during the measurement window')
        for key in ('window_overruns', 'window_invalid_frames', 'window_scan_max_us',
                    'period_max_us', 'jitter_samples', 'queue_dropped', 'queue_gaps'):
            if key in previous and key in current and int(current[key]) < int(previous[key]):
                errors.append(f'{key} decreased during the measurement window')
    last = samples[-1]
    if int(last['window_frames']) < seconds * 1_000_000 / limits['period_max_us'] * .9:
        errors.append('insufficient measured frames for requested duration')
    if int(last['window_frames']) != int(last['jitter_samples']):
        errors.append('period and frame window counts disagree')
    if int(last['period_min_us']) <= 0:
        errors.append('invalid minimum period')
    if int(last['period_max_us']) - int(last['period_min_us']) != int(last['jitter_pp_us']):
        errors.append('inconsistent period extrema and jitter')
    return sorted(set(errors))


def run(args):
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)
    limits = json.loads((ROOT / 'tests/scanner_limits.json').read_text())
    report = {'schema': 1, 'port': args.port, 'seconds_per_phase': args.seconds,
              'limits': limits, 'phases': [], 'passed': False,
              'completion_rule': 'completion within next-frame 30 us settle; positive window minimum slack required',
              'scope': 'idle sensing and serial reads, LEDs as found; physical playing, flash writes and audio not qualified',
              'commit': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
              'dirty': bool(subprocess.check_output(['git', 'status', '--porcelain'], cwd=ROOT))}
    binary = ROOT / 'build/main/HexBoard_Advanced.ino.bin'
    if binary.exists():
        report['local_build_sha256'] = hashlib.sha256(binary.read_bytes()).hexdigest()
        report['build_identity_note'] = 'Local artifact hash; runner does not prove installed image matches.'
    device = Device(args.port, output / 'serial.log')
    original = None
    original_settle = None

    def query(command, prefix, **options):
        return query_fields(device, command, prefix, **options)

    try:
        identity = query('board status', 'board,firmware=', startup=True)
        if not identity.get('firmware', '').startswith('p2-main-'):
            raise RuntimeError('Selected port is not the Advanced main processor')
        report['identity'] = identity
        report['calibration'] = query('cal status', 'cal,status=', startup=True)
        original = query('status', 'status,mode=')
        query('mode off', 'status,mode=')
        # The LEDs stay as found and are recorded. The explicit web-load mode
        # covers the port's brightness-4 mapped colors, with unchanged scanner limits.
        led = query('led status', 'led,status,')
        report['led'] = {key: led.get(key) for key in ('power', 'rail_on', 'brightness', 'animation', 'web_colors', 'estimated_ma')}
        if getattr(args, 'web_load', False):
            if led.get('power') != '1' or led.get('web_colors') != '1' or led.get('brightness') != '4':
                raise RuntimeError('Web load requires active mapped colors at brightness 4')
            report['scope'] = 'main USB previews, mapped LEDs at brightness 4 and serial reads; physical playing, flash writes and audio not qualified'
            report['web_before'] = query('web status', 'web,status,')
            report['midi_before'] = query('midi status', 'midi,status,')
        query('scan start', 'scan,start=')
        # First read includes every measured frame since the one-second warm-up;
        # do not reset away evidence of late startup instability.
        time.sleep(1.15)
        scan = query('scan', 'scan,backend=')
        report['startup_snapshot'] = scan
        report['startup_observed'] = identity.get('scanner_requested') == '0'
        startup_errors = []
        if report['startup_observed']:
            startup_errors = ['startup ' + error for error in assess_snapshot(scan, limits)]
        report['startup_errors'] = startup_errors
        original_settle = int(scan['settle_us'])
        if args.settle is not None:
            query(f'scan settle {args.settle}', 'scan,backend=')
            time.sleep(.1)
        report['settle_us'] = args.settle if args.settle is not None else original_settle
        report['velocity_before'] = query('velocity status', 'velocity,status,')
        for name in ('idle', 'serial_reads'):
            reset = query('scan reset', 'scan,')
            if reset.get('reset') != 'requested' or 'epoch' not in reset:
                raise RuntimeError('Install window-telemetry firmware before running this gate')
            epoch = int(reset['epoch'])
            deadline = time.monotonic() + 3
            while True:
                scan = query('scan', 'scan,backend=')
                if int(scan.get('timing_epoch', -1)) == epoch and int(scan.get('window_frames', 0)) > 0:
                    break
                if time.monotonic() > deadline:
                    raise RuntimeError('Timing reset was not acknowledged')
                time.sleep(.02)
            samples = [scan]
            start = time.monotonic()
            while time.monotonic() - start < args.seconds:
                if name == 'serial_reads':
                    query('board inputs', 'board_inputs,')
                    query('velocity status', 'velocity,status,')
                    query('midi status', 'midi,status,')
                else:
                    time.sleep(.25)
                samples.append(query('scan', 'scan,backend='))
            errors = assess(samples, epoch, limits, args.seconds)
            report['phases'].append({'name': name, 'elapsed_s': time.monotonic()-start,
                                     'errors': errors, 'snapshots': samples})
        report['velocity_after'] = query('velocity status', 'velocity,status,')
        report['calibration_after'] = query('cal status', 'cal,status=')
        report['calibration_changed'] = any(report['calibration'].get(key) != report['calibration_after'].get(key)
                                            for key in ('status', 'valid', 'inactive'))
        before = int(report['velocity_before']['dropped_events'])
        after = int(report['velocity_after']['dropped_events'])
        report['event_drops_delta'] = after - before
        report['passed'] = not startup_errors and not any(p['errors'] for p in report['phases']) and after == before and not report['calibration_changed']
        if getattr(args, 'web_load', False):
            report['web_after'] = query('web status', 'web,status,')
            report['midi_after'] = query('midi status', 'midi,status,')
            report['preview_delta'] = int(report['web_after']['applied']) - int(report['web_before']['applied'])
            report['web_errors_delta'] = int(report['web_after']['errors']) - int(report['web_before']['errors'])
            report['transport_rejected_delta'] = int(report['midi_after']['transport_rejected']) - int(report['midi_before']['transport_rejected'])
            report['passed'] &= report['preview_delta'] > 1 and report['web_errors_delta'] == 0 and report['transport_rejected_delta'] == 0
    except Exception as error:
        report['error'] = str(error)
    finally:
        try:
            if args.settle is not None and original_settle is not None:
                query(f'scan settle {original_settle}', 'scan,backend=')
            if original is not None:
                query(f'mode {original["mode"]}', 'status,mode=')
        except Exception as error:
            report['restore_error'] = str(error)
            report['passed'] = False
        device.close()
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'{"PASS" if report["passed"] else "FAIL"}: {output / "report.json"}')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    parser.add_argument('--seconds', type=int, default=15)
    parser.add_argument('--settle', type=int, choices=range(5, 1001), metavar='5..1000')
    parser.add_argument('--output', default='build/bench/scanner-regression')
    parser.add_argument('--web-load', action='store_true', help='Require concurrent RAM preview traffic and brightness-4 web LEDs; preserves baseline ceilings')
    args = parser.parse_args()
    if args.seconds < 3:
        parser.error('--seconds must be at least 3')
    raise SystemExit(run(args))

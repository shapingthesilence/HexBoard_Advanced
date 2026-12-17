#!/usr/bin/env python3
"""Prepare the CC0 FreePats KW piano for direct SD copying and SFZ audition.

The prepared bank is a streaming-development asset, NOT a resident HBS2 patch.
Only the documented KW SFZ subset is accepted. No dependency executes code from
the downloaded library. Preparation needs NumPy; verify/copy use stdlib only.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import struct
import tempfile
import wave

RATE = 44100
BEND_CENTS = 200
SOURCE_URL = 'https://freepats.zenvoid.org/Piano/acoustic-grand-piano.html#UprightKW'
ARCHIVE_URL = 'https://freepats.zenvoid.org/Piano/UprightPianoKW/UprightPianoKW-SFZ-20220221.7z'
SUPPORTED = {'ampeg_release', 'width', 'lovel', 'hivel', 'loop_mode', 'lokey',
             'hikey', 'pitch_keycenter', 'key', 'sample', 'loop_start', 'loop_end',
             'fil_type', 'cutoff'}


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def contained(root, relative):
    root = Path(root).resolve()
    relative = Path(relative)
    if relative.is_absolute() or '..' in relative.parts:
        raise ValueError('Bank paths must stay within their directory')
    result = (root / relative).resolve()
    if not result.is_relative_to(root):
        raise ValueError('Bank path escapes its directory')
    return result


def regions(path):
    """Fail closed outside the small, explicitly supported numeric KW subset."""
    text = re.sub(r'//[^\n]*', '', Path(path).read_text())
    global_values, group_values, region_values, result = {}, {}, None, []

    def finish():
        if region_values is None:
            return
        r = {**global_values, **group_values, **region_values}
        if set(r) - SUPPORTED:
            raise ValueError(f'Unsupported SFZ opcodes: {sorted(set(r) - SUPPORTED)}')
        if 'sample' not in r:
            raise ValueError('Region needs a sample')
        if 'key' in r:
            r['lokey'] = r['hikey'] = r['pitch_keycenter'] = r['key']
        values = {'low': int(r.get('lokey', 0)), 'high': int(r.get('hikey', 127)),
                  'root': int(r.get('pitch_keycenter', 60)),
                  'velocity_low': int(r.get('lovel', 1)), 'velocity_high': int(r.get('hivel', 127)),
                  'sample': r['sample'], 'release': float(r.get('ampeg_release', .6)),
                  'loop': r.get('loop_mode', 'no_loop'), 'width': float(r.get('width', 100)),
                  'filter': r.get('fil_type'), 'cutoff': float(r.get('cutoff', 20000))}
        if not (0 <= values['low'] <= values['high'] <= 127 and 0 <= values['root'] <= 127
                and 1 <= values['velocity_low'] <= values['velocity_high'] <= 127
                and 0 <= values['release'] <= 20 and values['width'] == 100
                and values['filter'] in (None, 'lpf_2p') and 40 <= values['cutoff'] <= 20000
                and values['loop'] in ('no_loop', 'loop_continuous')):
            raise ValueError('Unsupported SFZ region values')
        if values['loop'] == 'loop_continuous':
            # SFZ loop_end is inclusive; internal manifests use exclusive ends.
            values['loop_start'] = int(r['loop_start'])
            values['loop_end'] = int(r['loop_end']) + 1
            if not 0 <= values['loop_start'] < values['loop_end']:
                raise ValueError('Invalid SFZ loop')
        result.append(values)

    scope = None
    token = re.compile(r'<[^>]+>|[A-Za-z_][A-Za-z_0-9]*=[^\s<>]+')
    at = 0
    for match in token.finditer(text):
        if text[at:match.start()].strip():
            raise ValueError('Unsupported SFZ syntax (includes and expressions are not accepted)')
        at = match.end()
        value = match.group()
        if value.startswith('<'):
            finish()
            region_values = None
            if value == '<global>':
                global_values, group_values, scope = {}, {}, 'global'
            elif value == '<group>':
                group_values, scope = {}, 'group'
            elif value == '<region>':
                region_values, scope = {}, 'region'
            else:
                raise ValueError(f'Unsupported SFZ section: {value}')
        else:
            key, item = value.split('=', 1)
            if key not in SUPPORTED or scope is None:
                raise ValueError(f'Unsupported SFZ opcode: {key}')
            {'global': global_values, 'group': group_values, 'region': region_values}[scope][key] = item
    if text[at:].strip():
        raise ValueError('Unsupported trailing SFZ syntax')
    finish()
    if not result or len(result) > 256:
        raise ValueError('Use 1–256 regions')
    for r in result:
        if not contained(Path(path).parent, r['sample']).is_file():
            raise ValueError(f'Missing source: {r["sample"]}')
    return result


def read_wav(path):
    import numpy as np
    data = Path(path).read_bytes()
    if data[:4] != b'RIFF' or data[8:12] != b'WAVE' or len(data) < 12:
        raise ValueError('Use a complete WAV')
    limit = struct.unpack_from('<I', data, 4)[0] + 8
    if limit > len(data):
        raise ValueError('Truncated WAV')
    fmt = pcm = None
    at = 12
    while at + 8 <= limit:
        tag, size = struct.unpack_from('<4sI', data, at)
        end = at + 8 + size
        if end > limit:
            raise ValueError('Truncated WAV chunk')
        if tag == b'fmt ':
            fmt = data[at+8:end]
        elif tag == b'data':
            pcm = data[at+8:end]
        at = end + (size & 1)
    if fmt is None or len(fmt) < 16 or pcm is None:
        raise ValueError('Missing WAV format or samples')
    kind, channels, sr, byte_rate, block, bits = struct.unpack_from('<HHIIHH', fmt)
    if kind == 65534:
        if len(fmt) < 40 or struct.unpack_from('<H', fmt, 16)[0] != 22 or fmt[26:40] != bytes.fromhex('000000001000800000aa00389b71'):
            raise ValueError('Unsupported extensible WAV subformat')
        valid_bits, mask = struct.unpack_from('<HI', fmt, 18)
        kind = struct.unpack_from('<H', fmt, 24)[0]
        if valid_bits != bits or mask not in (0, 4 if channels == 1 else 3):
            raise ValueError('Unsupported WAV channel layout/valid bits')
    if channels not in (1, 2) or not 8000 <= sr <= 192000 or block != channels * bits // 8 or byte_rate != sr * block or len(pcm) % block:
        raise ValueError('Unsupported WAV format')
    if kind == 1 and bits == 16:
        values = np.frombuffer(pcm, dtype='<i2').astype(np.float64) / 32768
    elif kind == 1 and bits == 24:
        b = np.frombuffer(pcm, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        values = ((b[:, 0] | b[:, 1] << 8 | b[:, 2] << 16) << 8 >> 8).astype(np.float64) / 8388608
    elif kind == 1 and bits == 32:
        values = np.frombuffer(pcm, dtype='<i4').astype(np.float64) / 2147483648
    elif kind == 3 and bits == 32:
        values = np.frombuffer(pcm, dtype='<f4').astype(np.float64)
    else:
        raise ValueError('Use PCM16/24/32 or float32 WAV')
    values = values.reshape(-1, channels)
    if len(values) < 4 or not np.all(np.isfinite(values)):
        raise ValueError('Invalid recording')
    return values, sr


def render_note(values, sr, semitones, residual_cents=BEND_CENTS):
    """Offline zero-padded Fourier SRC; remove unrepresentable source content.

    16 kHz output passband with 2 kHz cosine transition, guarded for the
    declared upward residual. Padding separates finite-recording boundaries;
    it does not assert that arbitrary authored loop seams are band limited.
    """
    import numpy as np
    pitch = 2 ** (semitones / 12)
    ratio = sr * pitch / RATE
    guard = 2 ** (residual_cents / 1200)
    pad = sr // 2
    padded = np.pad(values, ((pad, pad), (0, 0)))
    count = len(padded)
    target = max(4, round(count / ratio))
    # Derive the real conversion ratio after integer FFT length rounding.
    actual_ratio = count / target
    frequencies = np.fft.rfftfreq(count, 1 / sr)
    stop = min(sr / 2, (18000 / guard) / pitch)
    start = min(sr * .45, (16000 / guard) / pitch)
    weight = np.ones_like(frequencies)
    weight[frequencies >= stop] = 0
    middle = (frequencies > start) & (frequencies < stop)
    weight[middle] = .5 + .5 * np.cos(np.pi * (frequencies[middle] - start) / (stop - start))
    spectrum = np.fft.rfft(padded, axis=0) * weight[:, None]
    converted = np.zeros((target // 2 + 1, values.shape[1]), dtype=np.complex128)
    copied = min(len(converted), len(spectrum))
    converted[:copied] = spectrum[:copied]
    # Nyquist is zero under the guarded taper for these supported conversions.
    converted[-1] = 0
    audio = np.fft.irfft(converted, n=target, axis=0) / actual_ratio
    begin = round(pad / actual_ratio)
    frames = max(4, round(len(values) / actual_ratio))
    audio = audio[begin:begin+frames].copy()
    fade = min(len(audio) // 2, 44)
    audio[:fade] *= np.linspace(0, 1, fade)[:, None]
    audio[-fade:] *= np.linspace(1, 0, fade)[:, None]
    return audio, actual_ratio


def write_wav(path, values, seed=1):
    import numpy as np
    rng = np.random.default_rng(seed)
    noise = rng.random(values.shape) - rng.random(values.shape)
    pcm = np.rint(values * 32768 + noise).clip(-32768, 32767).astype('<i2')
    with wave.open(str(path), 'wb') as output:
        output.setparams((values.shape[1], 2, RATE, 0, 'NONE', 'not compressed'))
        output.writeframes(pcm.tobytes())


def prepare(sfz, destination, archive=None):
    import numpy as np
    sfz, destination = Path(sfz).resolve(), Path(destination).resolve()
    if destination.exists():
        raise ValueError('Choose a new output folder; existing banks are never replaced')
    source_regions = regions(sfz)
    destination.parent.mkdir(parents=True, exist_ok=True)
    # Assemble off to the side, then rename only after checksums are complete.
    with tempfile.TemporaryDirectory(prefix='.piano-', dir=destination.parent) as temp:
        bank = Path(temp) / 'bank'
        (bank / 'pcm').mkdir(parents=True)
        (bank / 'original').mkdir()
        shutil.copytree(sfz.parent, bank / 'original', dirs_exist_ok=True)
        prepared = []
        sfz_lines = ['// HexBoard offline piano experiment; one prepared recording per note.',
                     '// Exact 12-TET notes use unity-rate reads. Streaming firmware is pending.']
        # Group by source so all derivatives use one shared, peak-safe gain.
        sources = sorted({r['sample'] for r in source_regions})
        for index, name in enumerate(sources):
            values, sr = read_wav(contained(sfz.parent, name))
            variants = []
            for r in (r for r in source_regions if r['sample'] == name):
                if r['loop'] == 'loop_continuous' and r['loop_end'] > len(values):
                    raise ValueError('Loop extends beyond recording')
                for note in range(r['low'], r['high'] + 1):
                    audio, ratio = render_note(values, sr, note - r['root'])
                    variants.append((r, note, audio, ratio))
            peak = max(float(np.max(np.abs(v[2]))) for v in variants)
            gain = min(1., .98 / max(peak, 1e-30))
            for r, note, audio, ratio in variants:
                key = f'n{note:03d}-v{r["velocity_low"]:03d}-{r["velocity_high"]:03d}'
                relative = f'pcm/{key}.wav'
                if (bank / relative).exists():
                    raise ValueError('Overlapping key/velocity mapping is unsupported')
                write_wav(bank / relative, audio * gain, note + r['velocity_low'] * 128)
                region = {**r, 'source': name, 'source_root': r['root'], 'sample': relative,
                          'low': note, 'high': note, 'root': note, 'frames': len(audio),
                          'channels': audio.shape[1], 'source_frames_per_frame': ratio,
                          'rendered_root_midi': r['root'] + 12*math.log2(ratio*RATE/sr),
                          'preparation_gain': gain, 'residual_cents': [-BEND_CENTS, BEND_CENTS]}
                line = (f'<region> key={note} lovel={r["velocity_low"]} hivel={r["velocity_high"]} '
                        f'sample={relative} ampeg_release={r["release"]} loop_mode={r["loop"]}')
                if r['loop'] == 'loop_continuous':
                    region['loop_start'] = round(r['loop_start'] / ratio)
                    region['loop_end'] = round(r['loop_end'] / ratio)
                    if not 0 <= region['loop_start'] < region['loop_end'] <= len(audio):
                        raise ValueError('Converted loop out of bounds')
                    line += f' loop_start={region["loop_start"]} loop_end={region["loop_end"]-1}'
                if r['filter']:
                    line += f' fil_type={r["filter"]} cutoff={r["cutoff"]:g}'
                prepared.append(region)
                sfz_lines.append(line)
            print(f'{index+1}/{len(sources)} {name}', flush=True)
        (bank / 'Upright-KW-prepared.sfz').write_text('\n'.join(sfz_lines) + '\n')
        count = len(prepared)
        for velocity in range(1, 128):
            for note in range(21, 109):
                matches = sum(r['low'] == note and r['velocity_low'] <= velocity <= r['velocity_high'] for r in prepared)
                if matches != 1:
                    raise ValueError(f'Expected one piano region at note {note}, velocity {velocity}')
        manifest = {'format': 'hexboard-sampler-preparation', 'version': 2,
                    'id': 'freepats-upright-kw-20220221-semitones-v2',
                    'name': 'Upright Piano KW — offline note experiment',
                    'device_ready': False, 'requires': ['streaming-reader', 'region-loops', 'prepared-note-selection'],
                    'source_url': SOURCE_URL, 'archive_url': ARCHIVE_URL,
                    'archive_sha256': digest(archive) if archive else None,
                    'license': 'CC0-1.0', 'sample_rate': RATE, 'pcm_bits': 16,
                    'pitch_preparation': {'spacing_semitones': 1, 'passband_hz': 16000,
                                          'stopband_hz': 18000, 'upward_guard_cents': BEND_CENTS,
                                          'method': 'zero-padded Fourier SRC; 500 ms boundary padding',
                                          'loop_seams_qualified': False, 'residual_reader_qualified': False},
                    'regions': prepared,
                    'budget': {'prepared_pcm_bytes': sum(r['frames']*r['channels']*2 for r in prepared),
                               'attack_100ms_bytes': sum(min(r['frames'], 4410)*r['channels']*2 for r in prepared),
                               'read_ahead_20x64k_bytes': 20*65536,
                               'unity_stereo_20_readers_bytes_per_second': 20*RATE*2*2},
                    'region_count': count}
        (bank / 'bank.json').write_text(json.dumps(manifest, indent=2) + '\n')
        (bank / 'README.txt').write_text(
            'Upright Piano KW / CC0-1.0 / FreePats 2022-02-21\n'
            'Original recordings, SFZ and license are in original/.\n'
            'Prepared PCM16 stereo WAVs and the audition SFZ are in this folder.\n'
            'This is a streaming-development bank, NOT a resident HBS2 patch.\n'
            'Current HexBoard firmware cannot load this full piano yet.\n'
            'Use Upright-KW-prepared.sfz in an SFZ player for listening.\n'
            'Loop seams, residual microtuning/bends and device timing remain unqualified.\n'
            'Copy the entire folder to /sampler/libraries/ on the SD card later.\n'
            'Do not replace /sampler/active.hbs with bank.json or an SFZ.\n')
        checksums = {p.relative_to(bank).as_posix(): digest(p) for p in sorted(bank.rglob('*')) if p.is_file()}
        (bank / 'checksums.json').write_text(json.dumps(checksums, indent=2) + '\n')
        verify(bank)
        bank.rename(destination)
    print(json.dumps(manifest['budget'], indent=2))


def verify(bank):
    bank = Path(bank)
    checksums = json.loads((bank / 'checksums.json').read_text())
    files = {p.relative_to(bank).as_posix() for p in bank.rglob('*') if p.is_file()}
    if files != set(checksums) | {'checksums.json'}:
        raise ValueError('Bank has missing or unexpected files')
    for relative, expected in checksums.items():
        path = contained(bank, relative)
        if not path.is_file() or digest(path) != expected:
            raise ValueError(f'Checksum mismatch: {relative}')
    return json.loads((bank / 'bank.json').read_text())


def copy_bank(bank, card):
    manifest = verify(bank)
    card = Path(card).resolve()
    if not card.is_dir():
        raise ValueError('Card mount must be an existing directory')
    parent = contained(card, 'sampler/libraries')
    parent.mkdir(parents=True, exist_ok=True)
    bank_id = manifest['id']
    if not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,95}', bank_id):
        raise ValueError('Invalid library ID')
    target = parent / bank_id
    if target.exists():
        raise ValueError('Library already exists on card; no files were replaced')
    required = sum(p.stat().st_size for p in Path(bank).rglob('*') if p.is_file())
    if shutil.disk_usage(card).free < required + 1024*1024:
        raise ValueError('Insufficient card space')
    with tempfile.TemporaryDirectory(prefix='.incoming-', dir=parent) as temp:
        staged = Path(temp) / 'bank'
        shutil.copytree(bank, staged)
        verify(staged)
        staged.rename(target)
    print(f'Copied and verified {target}. Active sound was not changed.')


def audition(bank, destination):
    """Short offline listening sketch, not a device/polyphony benchmark."""
    import numpy as np
    manifest = verify(bank)
    destination = Path(destination)
    if destination.exists():
        raise ValueError('Audition destination already exists')
    chords = [(48, 55, 60, 64, 67), (45, 52, 57, 60, 64),
              (41, 48, 53, 57, 60), (43, 50, 55, 59, 62)] * 2
    output = np.zeros((18*RATE, 2))
    for bar, chord in enumerate(chords):
        velocity = 64 if bar < 4 else 105
        events = [(bar*2, chord[0]-12, 1.25)]
        events += [(bar*2+i*.3, note, .65) for i, note in enumerate(chord)]
        if bar >= 4:
            events += [(bar*2, note, 1.2) for note in chord[1:]]
        for when, note, held in events:
            region = next(r for r in manifest['regions'] if r['low'] == note
                          and r['velocity_low'] <= velocity <= r['velocity_high'])
            audio, _ = read_wav(contained(bank, region['sample']))
            release = region['release']
            frames = min(len(audio), round((held+release)*RATE))
            clip = audio[:frames].copy()
            if region['filter']:
                # Preserve the authored musical low-pass for this listening
                # sketch; this does not qualify the future device filter.
                n = 1 << (len(clip)+RATE-1).bit_length()
                z = np.exp(-2j*np.pi*np.fft.rfftfreq(n))
                omega = 2*np.pi*region['cutoff']/RATE
                alpha, cosine = math.sin(omega)/math.sqrt(2), math.cos(omega)
                b0 = (1-cosine)/2
                response = b0*(1+2*z+z*z)/((1+alpha)-2*cosine*z+(1-alpha)*z*z)
                clip = np.fft.irfft(np.fft.rfft(clip, n=n, axis=0)*response[:, None], n=n, axis=0)[:frames]
            envelope = np.minimum(1., np.arange(frames)/(RATE*.003))
            envelope *= np.clip((held+release-np.arange(frames)/RATE)/release, 0, 1)
            clip *= envelope[:, None] * velocity/127 * .3
            begin = round(when*RATE)
            count = min(frames, len(output)-begin)
            output[begin:begin+count] += clip[:count]
    gain = min(1., .98/max(float(np.max(np.abs(output))), 1e-30))
    write_wav(destination, output*gain, 0x4858)
    print(f'Wrote {destination}: 18 s offline listening sketch; no device timing claim.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    p = commands.add_parser('prepare')
    p.add_argument('sfz', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--archive', type=Path)
    p = commands.add_parser('verify')
    p.add_argument('bank', type=Path)
    p = commands.add_parser('copy')
    p.add_argument('bank', type=Path)
    p.add_argument('card', type=Path)
    p = commands.add_parser('audition')
    p.add_argument('bank', type=Path)
    p.add_argument('output', type=Path)
    args = parser.parse_args()
    try:
        if args.command == 'prepare':
            prepare(args.sfz, args.output, args.archive)
        elif args.command == 'verify':
            result = verify(args.bank)
            print(f'Verified {result["region_count"]} regions: {result["name"]}')
        elif args.command == 'copy':
            copy_bank(args.bank, args.card)
        else:
            audition(args.bank, args.output)
    except (ValueError, KeyError, OSError, ImportError) as error:
        parser.exit(1, f'{error}\n')

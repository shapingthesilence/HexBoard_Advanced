#!/usr/bin/env python3
"""Exercise firmware logic with inert hardware stubs; does not measure hardware timing."""
import os
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import shutil

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--group', choices=('all', 'controller', 'audio', 'tools'), default='all')
parser.add_argument('--suite', action='append', default=[], metavar='NAME', help='Run only named suites; repeat to select several')
parser.add_argument('--list', action='store_true', help='List suites without building or running')
args = parser.parse_args()
suites = {
    'asset_writer':['tests/asset_writer_test.cpp'],
    'asset_index':['tests/asset_index_test.cpp'],
    'serial_asset_protocol':['tests/serial_asset_protocol_test.cpp'],
    'mod_spring':['tests/mod_spring_test.cpp'],
    'modulation':['tests/modulation_test.cpp'],
    'motion_rock':['tests/motion_rock_test.cpp'],
    'content_browse':['tests/content_browse_test.cpp','src/content/library.cpp','src/content/preview.cpp','src/content/tuning.cpp'],
    'content_library':['tests/content_library_test.cpp','src/content/library.cpp','src/content/preview.cpp','src/content/tuning.cpp'],
    'battery_status': ['tests/battery_status_test.cpp'],
    'preset_browser': ['tests/preset_browser_test.cpp'],
    'device_menu': ['tests/device_menu_test.cpp','src/app/sound_editor.cpp'],
    'sound_editor': ['tests/sound_editor_test.cpp','src/app/sound_editor.cpp'],
    'sound_editor_skybow': ['tests/sound_editor_skybow_test.cpp','src/app/sound_editor.cpp'],
    'sampler_library': ['tests/sampler_library_test.cpp'],
    'sampler_library_job': ['tests/sampler_library_job_test.cpp'],
    'preset_sd_paths': ['tests/preset_sd_paths_test.cpp'],
    'sampler_directory': ['tests/sampler_directory_test.cpp'],
    'sampler_rack_record': ['tests/sampler_rack_record_test.cpp'],
    'device_calibration': ['tests/device_calibration_test.cpp','src/calibration/linearization_lut.cpp'],
    'menu_display': ['tests/menu_display_test.cpp','src/app/menu_display.cpp'],
    'menu_navigation': ['tests/menu_navigation_test.cpp'],
    'sketchbook': ['tests/sketchbook_test.cpp'],
    'sketchbook_store': ['tests/sketchbook_store_test.cpp'],
    'synth_recovery': ['tests/synth_recovery_test.cpp'],
    'sketch_setup': ['tests/sketch_setup_test.cpp'],
    'player_profiles': ['tests/player_profiles_test.cpp'],
    'activity': ['tests/activity_test.cpp'],
    'performance': ['tests/performance_test.cpp','src/app/synth_output.cpp','src/musical/layout.cpp','src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/app/wired_io.cpp','src/content/preview.cpp','src/content/tuning.cpp','src/app/performance.cpp'],
    'arpeggiator': ['tests/arpeggiator_test.cpp'],
    'dynamic_ji': ['tests/dynamic_ji_test.cpp', 'src/musical/dynamic_ji.cpp'],
    'dynamic_tuning': ['tests/dynamic_tuning_test.cpp', 'src/app/dynamic_tuning.cpp', 'src/musical/dynamic_ji.cpp'],
    'wavetable_patch': ['tests/wavetable_patch_test.cpp'],
    'engine_memory': ['tests/engine_memory_test.cpp', 'firmware/audio/HexBoard_Audio/src/synth/engine_memory.cpp'],
    'string_body': ['tests/string_body_test.cpp'],
    'rack_filter': ['tests/rack_filter_test.cpp'],
    'wavetable_asset': ['tests/wavetable_asset_test.cpp','firmware/audio/HexBoard_Audio/src/synth/wavetable_store.cpp','firmware/audio/HexBoard_Audio/src/synth/wavetable_engine.cpp'],
    'wavetable_dsp': ['tests/wavetable_dsp_test.cpp'],
    'wavetable_pitch': ['tests/wavetable_pitch_test.cpp'],
    'dsp_budget': ['tests/dsp_budget_test.cpp'],
    'wavetable_engine': ['tests/wavetable_engine_test.cpp', 'firmware/audio/HexBoard_Audio/src/synth/wavetable_engine.cpp', 'firmware/audio/HexBoard_Audio/src/synth/wavetable_store.cpp'],
    'render_quality': ['tests/render_quality_test.cpp'],
    'mono': ['tests/mono_test.cpp'],
    'modulation_sources': ['tests/modulation_sources_test.cpp'],
    'scheduler': ['tests/scheduler_test.cpp'],
    'link_protocol': ['tests/link_protocol_test.cpp'],
    'midi_jack': ['tests/midi_jack_test_test.cpp'],
    'midi_input': ['tests/midi_input_test.cpp'],
    # Notes, controls and clock from the jack and USB, through to the synth, lights and MIDI output.
    'midi_in': ['tests/midi_in_test.cpp', 'src/app/midi_in.cpp', 'src/app/midi_output.cpp', 'src/app/performance.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/app/user_settings.cpp', 'src/app/joystick.cpp', 'src/app/performance_controls.cpp', 'src/musical/layout.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp', 'src/calibration/linearization_lut.cpp', 'tests/synth_runtime_stubs.cpp'],
    'board_link': ['tests/board_link_test.cpp'],
    'midi_transport': ['tests/midi_transport_test.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp'],
    'midi_release_reserve': ['tests/midi_release_reserve_test.cpp', 'src/musical/layout.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/app/wired_io.cpp', 'src/app/synth_output.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp'],
    'synth_ownership': ['tests/synth_ownership_test.cpp'],
    'sound_file': ['tests/sound_file_test.cpp'],
    'musical_spi': ['tests/musical_spi_test.cpp'],
    'startup_patch': ['tests/startup_patch_test.cpp'],
    'power_control': ['tests/power_control_test.cpp', 'src/musical/layout.cpp'],
    'power_lab_bridge': ['tests/power_lab_bridge_test.cpp'],
    'calibration_lab': ['tests/calibration_lab_test.cpp', 'src/calibration/linearization_lut.cpp'],
    'hall_calibration': ['tests/hall_calibration_test.cpp', 'src/calibration/linearization_lut.cpp'],
    'power_button': ['tests/power_button_test.cpp'],
    'tuning': ['tests/tuning_test.cpp', 'src/content/tuning.cpp'],
    'swd_transport': ['tests/swd_transport_test.cpp'],
    'performance_controls': ['tests/performance_controls_test.cpp','src/app/performance_controls.cpp'],
    'joystick_calibration': ['tests/joystick_calibration_test.cpp'],
    'joystick': ['tests/joystick_test.cpp', 'src/app/joystick.cpp'],
    'main_storage': ['tests/main_storage_test.cpp'],
    'audio_update': ['tests/audio_update_test.cpp'],
    'bringup': ['tests/board_bringup_test.cpp'],
    'engines': ['tests/velocity_engine_test.cpp'],
    'scanner': ['tests/scanner_reliability_test.cpp', 'src/calibration/linearization_lut.cpp'],
    'midi': ['tests/midi_recovery_test.cpp', 'src/musical/layout.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp'],
    # Dynamic JI over USB MIDI and the MIDI OUT jack, with the synth stopped.
    'midi_ji': ['tests/midi_ji_test.cpp', 'src/musical/layout.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp'],
    'midi_mpe': ['tests/midi_mpe_test.cpp', 'src/musical/layout.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp'],
    'preview': ['tests/preview_test.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp'],
    'note_display': ['tests/note_display_test.cpp'],
    'ring_label': ['tests/ring_label_test.cpp'],
    'web_control': ['src/content/library.cpp','src/app/motion.cpp', 'tests/web_control_test.cpp', 'src/app/midi_output.cpp', 'src/app/midi_transport.cpp', 'src/app/wired_midi.cpp', 'src/app/wired_io.cpp', 'src/musical/layout.cpp', 'src/content/preview.cpp', 'src/content/tuning.cpp'],
    'profiles': ['tests/velocity_profile_test.cpp', 'src/calibration/linearization_lut.cpp'],
    'led_animation': ['tests/led_animation_test.cpp'],
    'led_pipeline':['tests/led_pipeline_test.cpp','src/app/led_transport.cpp'],
    'led': ['tests/led_noise_test.cpp', 'src/app/led_transport.cpp'],
}
audio_suites = {'wavetable_asset','rack_filter', 'wavetable_dsp', 'wavetable_engine', 'engine_memory', 'string_body', 'render_quality', 'modulation_sources'}
shared_suites = {'mod_spring', 'modulation', 'mono', 'wavetable_pitch', 'dsp_budget', 'wavetable_patch', 'musical_spi', 'synth_ownership', 'sound_file', 'startup_patch'}
extra_groups = {
    'controller': {'startup_sequence', 'scanner_regression', 'scanner_ram'},
    'audio': {'sampler_prepare', 'sampler', 'sampler_stream', 'audio_output',
              'battery_wake', 'battery_monitor', 'synth_engine', 'engine_memory_audit', 'render_memory_audit'},
    'tools': {'tool_syntax',
              'bundle', 'pico_sdk'},
}
groups = {
    'controller': (set(suites) - audio_suites) | extra_groups['controller'],
    'audio': audio_suites | shared_suites | extra_groups['audio'],
    'tools': extra_groups['tools'],
}
groups['all'] = set().union(*groups.values())
unknown = set(args.suite) - groups['all']
if unknown:
    parser.error('Unknown suite(s): ' + ', '.join(sorted(unknown)))
selected = set(args.suite) if args.suite else groups[args.group]
if not selected <= groups[args.group]:
    parser.error('Selected suites do not belong to group ' + args.group)
if args.list:
    for name in sorted(selected):
        print(name)
    raise SystemExit(0)
def enabled(*names):
    return bool(selected.intersection(names))
needs_compiler = bool(selected & (set(suites) | {'sampler', 'sampler_stream', 'audio_output', 'battery_wake', 'battery_monitor', 'synth_engine'}))
print('Host regression suites: ' + ', '.join(sorted(selected)), flush=True)
if enabled('startup_sequence'):
    subprocess.run([sys.executable, str(root / 'tests/startup_sequence_test.py')], cwd=root, check=True)
if enabled('tuning', 'preview', 'content_library', 'content_browse', 'web_control'):
    for directory in ('tuning', 'preview'):
        fixture_root = root / 'tests/fixtures' / directory
        for name, expected in json.loads((fixture_root / 'manifest.json').read_text())['files'].items():
            if hashlib.sha256((fixture_root / name).read_bytes()).hexdigest() != expected:
                raise RuntimeError(f'{directory} fixture hash changed: {name}')
compiler = os.environ.get('CXX', 'c++')
flags = ['-std=c++17', '-O2', '-pthread', '-Wall', '-Wextra', '-Itests/host_stubs']
if sys.platform == 'darwin' and needs_compiler:
    sdk = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
    headers = Path(sdk) / 'usr/include/c++/v1'
    if headers.is_dir():
        flags += ['-isystem', str(headers)]
suites = {name: sources for name, sources in suites.items() if name in selected}
with tempfile.TemporaryDirectory(prefix='hexboard-tests-') as temp:
    flags.append('-I'+temp)
    if enabled('wavetable_engine', 'wavetable_asset', 'synth_engine'):
        subprocess.run([sys.executable, 'tools/generate_basic_shapes.py', temp], cwd=root, check=True)
    if enabled('sampler', 'sampler_stream', 'synth_engine'):
        subprocess.run([sys.executable, 'tools/generate_sampler_kernels.py', temp], cwd=root, check=True)
    if enabled('sampler_prepare', 'sampler', 'sampler_stream'):
        sampler_fixtures=Path(temp)/'sampler-fixtures'
        subprocess.run(['node','tests/sampler_prepare_test.mjs',str(sampler_fixtures)],cwd=root,check=True)
        if enabled('sampler_stream'):
            subprocess.run([sys.executable,'tests/sampler_stream_fixtures.py',str(sampler_fixtures)],cwd=root,check=True)
            subprocess.run([sys.executable,'tools/sampler/capacity_fixture.py',str(sampler_fixtures/'stream-large.hbs')],cwd=root,check=True)
            subprocess.run([sys.executable,'tools/sampler/capacity_fixture.py',str(sampler_fixtures/'stream-fits.hbs'),
                            '--recordings','6','--zones','6','--seconds','2'],cwd=root,check=True)
            subprocess.run([sys.executable,'tools/sampler/capacity_fixture.py',str(sampler_fixtures/'stream-poly.hbs'),
                            '--recordings','28','--zones','28','--seconds','2.2','--stereo','--held','24'],cwd=root,check=True)
        if enabled('sampler'):
            sampler_binary=str(Path(temp)/'sampler-test')
            subprocess.run([compiler,*flags,'-DHEXBOARD_HOST_TEST','tests/sampler_test.cpp','firmware/audio/HexBoard_Audio/src/synth/sampler_engine.cpp','firmware/audio/HexBoard_Audio/src/synth/sampler_reader.cpp','-o',sampler_binary],cwd=root,check=True)
            subprocess.run([sampler_binary,str(sampler_fixtures)],cwd=root,check=True)
        if enabled('sampler_stream'):
            stream_binary=str(Path(temp)/'sampler-stream-test')
            subprocess.run([compiler,*flags,'-DHEXBOARD_HOST_TEST','tests/sampler_stream_test.cpp','firmware/audio/HexBoard_Audio/src/synth/sampler_engine.cpp','firmware/audio/HexBoard_Audio/src/synth/sampler_reader.cpp','-o',stream_binary],cwd=root,check=True)
            subprocess.run([stream_binary,str(sampler_fixtures)],cwd=root,check=True)
    if enabled('audio_output', 'battery_wake', 'battery_monitor'):
        audio_dir = Path(temp) / 'app'
        audio_dir.mkdir()
        config_dir = Path(temp) / 'config'
        config_dir.mkdir()
        for name in ('metronome_click.h', 'audio_output_test.h', 'audio_output_test.cpp', 'battery_wake.h', 'battery_wake.cpp', 'charge_current.h', 'battery_monitor.h', 'battery_monitor.cpp'):
            shutil.copy2(root / 'firmware/audio/HexBoard_Audio/src/app' / name, audio_dir / name)
        shutil.copy2(root / 'src/config/hardware.h', config_dir / 'hardware.h')
        update_dir=Path(temp)/'update';update_dir.mkdir()
        shutil.copy2(root/'src/update/listening_levels.h',update_dir/'listening_levels.h')
        synth_dir=Path(temp)/'synth';synth_dir.mkdir(exist_ok=True)
        shutil.copy2(root/'firmware/audio/HexBoard_Audio/src/synth/output_limiter.h',synth_dir/'output_limiter.h')
        if enabled('audio_output'):
            audio_binary = str(Path(temp) / 'audio_output_test')
            subprocess.run([compiler, '-Itests/audio_stubs', '-I' + str(audio_dir), *flags,
                            'tests/audio_output_bench_test.cpp', '-o', audio_binary], cwd=root, check=True)
            subprocess.run([audio_binary], cwd=root, check=True)
        shutil.copy2(root/'src/update/automatic_charge.h',update_dir/'automatic_charge.h')
        shutil.copy2(root/'src/update/power_budget.h',update_dir/'power_budget.h')
        if enabled('battery_wake'):
            wake_binary = str(Path(temp) / 'battery_wake_test')
            subprocess.run([compiler, '-Itests/audio_stubs', '-I' + str(audio_dir), *flags,
                            'tests/battery_wake_test.cpp', '-o', wake_binary], cwd=root, check=True)
            subprocess.run([wake_binary], cwd=root, check=True)
        shutil.copy2(root/'src/update/battery_status.h',update_dir/'battery_status.h')
        if enabled('battery_monitor'):
            battery_binary=str(Path(temp)/'battery_monitor_test')
            subprocess.run([compiler,'-I'+str(audio_dir),*flags,'tests/battery_monitor_test.cpp','-o',battery_binary],cwd=root,check=True)
            subprocess.run([battery_binary],cwd=root,check=True)
            presence_binary=str(Path(temp)/'battery_presence_test')
            subprocess.run([compiler,'-Itests/audio_stubs','-I'+str(audio_dir),*flags,'tests/battery_presence_test.cpp','-o',presence_binary],cwd=root,check=True)
            subprocess.run([presence_binary],cwd=root,check=True)
    if enabled('synth_engine'):
        synth_dir = root / 'firmware/audio/HexBoard_Audio/src/synth'
        engine_binary = str(Path(temp) / 'synth_engine_test')
        subprocess.run([compiler, *flags, '-DHEXBOARD_HOST_TEST', '-I' + str(synth_dir),
                        'tests/synth_engine_test.cpp', *(str(synth_dir / name) for name in (
                            'synth_engine.cpp', 'physical_engine.cpp', 'modulation_sources.cpp', 'physical_model.cpp', 'sampler_engine.cpp', 'sampler_reader.cpp',
                            'wavetable_engine.cpp', 'wavetable_store.cpp', 'rack.cpp', 'synth_memory.cpp', 'engine_memory.cpp')),
                        '-o', engine_binary], cwd=root, check=True)
        subprocess.run([engine_binary], cwd=root, check=True)
    for name, sources in suites.items():
        if name in ('midi', 'midi_ji', 'midi_mpe', 'web_control', 'profiles'): sources.append('src/app/synth_output.cpp')
        if 'src/app/synth_output.cpp' in sources or name in ('synth_ownership','sound_file','legacy_sounds'):
            sources.append('tests/synth_runtime_stubs.cpp')
            if 'src/content/tuning.cpp' not in sources: sources.append('src/content/tuning.cpp')
            if 'src/calibration/linearization_lut.cpp' not in sources: sources.append('src/calibration/linearization_lut.cpp')
        if 'src/app/synth_output.cpp' in sources: sources.extend(['src/app/joystick.cpp','src/app/performance_controls.cpp'])
        if 'src/app/synth_output.cpp' in sources or name in ('device_menu','power_control','sampler_library_job','synth_ownership','sound_file','legacy_sounds'):
            sources.append('src/app/user_settings.cpp')
        if name in ('midi','midi_ji','midi_mpe','web_control','midi_release_reserve'): sources.append('src/app/performance.cpp')
        # Dynamic JI sits on the synth note path and hears the arpeggiator's chord.
        if ('src/app/synth_output.cpp' in sources or 'src/app/performance.cpp' in sources or name in ('power_control','synth_ownership','sound_file','legacy_sounds','device_menu','sketch_setup','sampler_library_job')) and 'src/app/dynamic_tuning.cpp' not in sources:
            sources.extend(['src/app/dynamic_tuning.cpp','src/musical/dynamic_ji.cpp'])
        binary = str(Path(temp) / name)
        subprocess.run([compiler, *(['-Itests/menu_stubs'] if name == 'menu_display' else []), *flags, *(['-DHEXBOARD_HOST_TEST'] if name in ('engine_memory', 'wavetable_engine','wavetable_asset') else []), *sources, '-o', binary], cwd=root, check=True)
        if name=='wavetable_asset':
            fixture=str(Path(temp)/'import.hwt')
            subprocess.run(['node','tests/wavetable_asset_fixture.mjs',fixture],cwd=root,check=True)
            subprocess.run([binary,fixture],cwd=root,check=True)
        elif name=='dsp_budget':  # Sync's estimate prices the same sounds.
            sounds=str(Path(temp)/'sounds.json')
            subprocess.run([binary,sounds],cwd=root,check=True)
            subprocess.run(['node','tests/dsp_budget_sync.mjs',sounds],cwd=root,check=True)
        else: subprocess.run([binary], cwd=root, check=True)
scripts = {
    **{name: [sys.executable, 'tests/' + name + '_test.py'] for name in
       ('bundle', 'scanner_regression', 'scanner_ram', 'engine_memory_audit', 'render_memory_audit', 'pico_sdk')},
}
for name, command in scripts.items():
    if enabled(name):
        subprocess.run(command, cwd=root, check=True)
print('Host regression passed: ' + ', '.join(sorted(selected)), flush=True)

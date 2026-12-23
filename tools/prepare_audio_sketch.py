#!/usr/bin/env python3
"""Stage the audio sketch and canonical shared pin map for Arduino CLI."""
from pathlib import Path
from generate_basic_shapes import write as write_basic_shapes
from generate_sampler_kernels import write as write_sampler_kernels
import shutil
import sys

root = Path(__file__).resolve().parent.parent
destination = Path(sys.argv[1]).resolve()
source = root / "firmware/audio/HexBoard_Audio"
if len(sys.argv) != 2:
    raise SystemExit('Usage: prepare_audio_sketch.py DESTINATION')
if destination == source or source in destination.parents or destination in source.parents:
    raise SystemExit("Staging directory must be separate from source")
# Restage from scratch so a source file that was deleted is not still compiled.
# copy2 keeps source timestamps, so Arduino's incremental build still applies.
if destination.exists():
    shutil.rmtree(destination)
shutil.copytree(source, destination)
generated = destination.parent.parent / "generated"
write_basic_shapes(generated)
shutil.copy2(generated / "basic_shapes.h", destination / "src/synth/basic_shapes.h")
write_sampler_kernels(generated)
shutil.copy2(generated / "sampler_kernels.h", destination / "src/synth/sampler_kernels.h")
config = destination / "src/config"
config.mkdir(parents=True, exist_ok=True)
shutil.copy2(root / "src/config/hardware.h", config / "hardware.h")
shutil.copytree(root / "src/update", destination / "src/update", dirs_exist_ok=True)
shutil.copy2(destination.parent.parent / "generated/audio_loader.h", destination / "src/update/audio_loader.h")
shutil.copytree(root / "src/sampler", destination / "src/sampler", dirs_exist_ok=True)
shutil.copy2(root / "src/synth/protocol.h", destination / "src/synth/protocol.h")
shutil.copy2(root / "src/synth/catalog_transfer.h", destination / "src/synth/catalog_transfer.h")
(destination / "src/musical").mkdir(parents=True, exist_ok=True)
shutil.copy2(root / "src/musical/pitch.h", destination / "src/musical/pitch.h")
shutil.copy2(root / "src/synth/wavetable_asset.h", destination / "src/synth/wavetable_asset.h")
shutil.copy2(root / "src/synth/wavetable_patch.h", destination / "src/synth/wavetable_patch.h")
shutil.copy2(root / "src/synth/tuning_grid.h", destination / "src/synth/tuning_grid.h")
shutil.copy2(root / "src/synth/wavetable_pitch.h", destination / "src/synth/wavetable_pitch.h")
shutil.copy2(root / "src/synth/voice_selection.h", destination / "src/synth/voice_selection.h")
shutil.copy2(root / "src/synth/voice_steal.h", destination / "src/synth/voice_steal.h")
shutil.copy2(root / "src/synth/modulators.h", destination / "src/synth/modulators.h")
shutil.copy2(root / "src/synth/physical_matrix.h", destination / "src/synth/physical_matrix.h")
shutil.copy2(root / "src/synth/modulation.h", destination / "src/synth/modulation.h")
shutil.copy2(root / "src/synth/mod_spring.h", destination / "src/synth/mod_spring.h")
shutil.copy2(root / "src/synth/pressure_step.h", destination / "src/synth/pressure_step.h")
shutil.copy2(root / "src/synth/memory_caps.h", destination / "src/synth/memory_caps.h")
shutil.copy2(root / "src/synth/sample_protocol.h", destination / "src/synth/sample_protocol.h")
shutil.copy2(root / "src/synth/asset_writer.h", destination / "src/synth/asset_writer.h")
shutil.copy2(root / "src/synth/serial_asset_protocol.h", destination / "src/synth/serial_asset_protocol.h")
shutil.copy2(root / "src/synth/fx_rack.h", destination / "src/synth/fx_rack.h")
shutil.copy2(root / "src/synth/mono.h", destination / "src/synth/mono.h")
print(f"Staged audio sketch: {destination}")

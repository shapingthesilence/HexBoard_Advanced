#!/usr/bin/env python3
"""Stage only what the main firmware compiles for Arduino CLI.

Arduino copies every source-like file under the sketch folder into its build
path, hidden folders included. Built from the repository root, that is a copy of
every Git worktree in .claude/worktrees for each build folder.
"""
from pathlib import Path
import shutil
import sys

if len(sys.argv) != 2:
    raise SystemExit('Usage: prepare_main_sketch.py DESTINATION')
root = Path(__file__).resolve().parent.parent
destination = Path(sys.argv[1]).resolve()
# Arduino needs the folder and the .ino to share a name.
if destination.name != 'HexBoard_Advanced' or destination == root or destination in root.parents:
    raise SystemExit('Staging directory must be a separate folder named HexBoard_Advanced')
# Restage from scratch so a source file that was deleted is not still compiled.
# copy2 keeps source timestamps, so Arduino's incremental build still applies.
if destination.exists():
    shutil.rmtree(destination)
destination.mkdir(parents=True)
shutil.copy2(root / 'HexBoard_Advanced.ino', destination / 'HexBoard_Advanced.ino')
shutil.copytree(root / 'src', destination / 'src')
print(f'Staged main sketch: {destination}')

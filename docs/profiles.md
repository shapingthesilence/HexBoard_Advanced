# Profiles

Eight places on the board, each keeping a whole way of playing. The player saves
and loads them in Setup → Profiles; Sync lists and renames them. `src/app/profiles.*`
owns them on main core 0. They are not the velocity profiles, which hold key
response and which Sync's Calibration calls touch profiles.

## What a profile keeps

| Kept | Left to the board |
|---|---|
| The sound: its preset, or its own copy when no preset holds it as it plays | Key and joystick calibration, velocity and pressure curves, the velocity engine choice |
| Tuning, layout, scale, key, Scale Lock, transposition and color mode | Volume |
| Arpeggiator (on or off too), metronome beats and level | Brightness, animation, contrast and LED power |
| Dynamic JI: its switch, the tuning's ratios, the sound's settings and the player's own, and whose apply | Power, charging and sleep |
| Pedal type, direction, range and Use pedal for glide | The stick's jobs, hold time and dead zone, Turn screen, Note display, Split sketches |
| USB and TRS MIDI switches | MPE, bend range, note channels and aftertouch, which match the synth that listens |
| | The libraries and the Sketchbook |

A profile saved with the synth off keeps no sound, and loading it stops the
synth. A SkyBow recording stays on the board, named by its CRC, as in a
Sketchbook idea; a sampler instrument is kept by its library number.

## Saving and loading

Only Save here changes a profile. The board goes on remembering its current state
in the user settings, as without profiles. Saving is a write the player asks for,
so it may run with keys held.

A load needs the keys released. It hands the sound and content to
`SketchSetup::keep`, the way Recall setup does, then waits until the sound, the
content and the arpeggiator the sound brings have arrived, and puts the rest
back over them (`apply`). After 25 s it gives up and leaves the rest alone.
A preset or tuning that is gone says so; the rest still loads.

`UserSettings::profile` is the profile last loaded or saved, for the mark in the
list. `profileSound` names the profile whose own copy of a sound is playing: the
board starts with it. Choosing any stored sound clears it, and so does clearing
that profile.

## Files

`/profile-1.hpf` to `/profile-8.hpf` in main storage: a 16-byte header (`HPF1`,
version, record bytes, sound bytes, CRC-32 of the record), the record, then the
sound's bytes as a preset file holds them, with their own checksum. The record
only grows at its end: older ones load with the newer fields at their defaults,
and longer ones from newer firmware load the part this firmware knows. A new file
is written beside the old and renamed over it.

A profile is named after its sound and tuning, in 16 characters. A name given in
Sync stays when the place is saved again.

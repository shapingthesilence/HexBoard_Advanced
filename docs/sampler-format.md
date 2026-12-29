# Current sampler file format: HBS2-v3

Keep shipped HBS2-v3 banks readable. Only version 3 is supported. Regenerate
earlier development banks from source.

All fields are little-endian, with a 128-byte header, 48-byte asset records,
16-byte level records and **48-byte zone records**. PCM is signed 16-bit interleaved.
Resident levels align to 512 bytes; mono/stereo streaming assets have one level, 4096-byte
pages and a CRC32 table. Metadata contains all directories, page CRCs, an optional
184-byte performance record, then zero alignment padding. Header, metadata, payload,
levels and streaming pages retain their independent CRC checks.

Header version is 3 at offset 4. Flags at 18 use bit 0 for streaming and bit 1 for
performance; bit 2 includes the motion records, bit 4 the effects rack and bit 5 the further records, all described below. Offsets 96/98/100/102/104 hold fast-release milliseconds, release-response
U16, release curve mapped from .25–4 to U16, pedal-up milliseconds and pressure-gain
U16. Existing header offset 62 stores optional room-reverb amount U16 (zero bypasses). Byte 106 reserves held slots away from the standard 16 (0–15 means 16–1 held voices); byte 107 reserves release slots away from four (0–4 means 4–0 tails). U16 offsets 108/110/112 store room decay ms (200–8000), tone and width. Zero decay uses 1600 ms; zero tone/width uses the original room defaults. Nonzero tone/width encodes 0–1 as 1–65535. Signed I16 offsets 114/116/118 store the amp envelope's attack, decay and release bends ×32767 (−32767..32767; −32768 is invalid); zero, as in earlier files, is a straight segment. Offsets 120/122/124 store Ensemble, Drive and velocity cutoff; byte 126 raises a streamed bank's held voices above 16. The amp envelope is the shared block-rate `Modulators` envelope with per-sample gain ramps across each 128-frame block. Header settings 16–18 edit the bends live and through the journaled header transaction. These reservations are CRC-protected, apply to resident and streamed instruments, and do not change PCM or allocate different render windows. They can be changed by the same stopped, journaled header transaction as room settings; a changed profile clears old voices and updates ready/loading admission. A zero reservation retains the standard profile. The spare bits of three bytes hold one glide word, low bits first: the high four of byte 106, the high five of byte 107 and the high seven of byte 127 (whose low bit is piano damping). The word is 13 bits of milliseconds, 0–5,000, then nearest note (8192), overlapping keys only (16384) and time an octave (32768); zero never slides. It is live parameter 27. The top bit of byte 126 is live parameter 28: glide is switched off, and the word is kept. Firmware and Sync from before December 14 refuse a file that uses it.
`src/sampler/format.h` is the authoritative checked decoder.

The U32 storage descriptor at offset 44 uses bit 0 for paged PCM. Bit 31
marks an explicit piano mix. Bits 1–7, 8–14, 15–21 and 22–28 hold the key
return, pedal noise, string release and sympathetic resonance trims,
respectively. Bits 29–30 are zero. A trim of 0 mutes, and values 1–121
represent −48 to +12 dB in 0.5 dB steps. Sympathetic resonance also accepts
122–127 for +16 to +36 dB in 4 dB steps. A descriptor without bit 31 keeps
bits 1–30 clear and uses defaults of −20, −22, 0 and 0 dB. Live parameter
IDs 22–25 and the journaled header save share this encoding. A saved trim
preserves the storage mode, PCM identity and matching piano companion. Live
parameter 26 is a resonance solo audition: 1 replaces the dry piano and
accents with the sympathetic modes and lifts their dampers, and 0 restores
normal output. It is never stored, and every engine start clears it.

Zones retain note/velocity/key/choke/round-robin/gain/pan/color fields at 0–24.
Byte 14 is the zone's group, 0–16 (0 for none): a note silences the sounding
zones of its own group. A sound whose groups do more than that carries them in a
[groups record](#further-records) and leaves byte 14 zero. Byte 15 is the zone's
place among zones that overlap it, 0–15. Overlapping zones are alternates: one
plays for each note, in the order of the places present, lowest first, and each
semitone keeps its own count, so a key played again steps through its alternates
whatever was played between. Alternates that share a place, as files from before
places were honoured have them, take turns in file order.
Attack/release milliseconds, cutoff Hz and velocity curve occupy 25/27/29/31.
New fields are decay ms at 32 (65535 inherits global decay/sustain), sustain U16 at
34, delay ms at 36, hold ms at 38, and key tracking percent at 40 (0–200). Bytes
42–43 encode resonance Q .5–4 as 1–65535 (zero inherits global Q); byte 44 is fixed velocity 1–127 (zero follows input); byte 45 is fixed MIDI envelope key plus one (zero follows input); 46–47 hold signed tuning in cents (±1200). Byte 20 holds the fixed-pitch bit and, above it, the damper (0 normal, 1 light, 2 none). Zone pitch ranges are inclusive integer log2-Hz bounds; web authoring
uses half-open MIDI ranges and subtracts one from each encoded upper bound.

Asset modes are 0 natural playback, 1 continuous loop with envelope release,
2 one-shot, and 3 sustain loop that exits to its recorded tail on release. Loop-end
is exclusive. Crossfades are baked into PCM. Resident mip loops must preserve source
phase/pitch; the web encoder routes interior loops to the SD profile.

The performance record follows the zone/page-CRC tables: version 1 byte at 0,
velocity engine 0–4 at 1, zero at 2–3, 24 U16 arp settings at 4, 32 packed U32 steps
at 52, and CRC32 over bytes 0–179 at 180. Settings use the existing shared arp schema.
This record's schema version is independent of the enclosing HBS version. Arp word 16 once held
Follow preset velocity and is unused; loading never changes the player's engine choice.


## Optional motion records

Flag bit 2 appends one 64-byte global motion record followed by one effective
record per zone, after the optional performance record. Metadata CRC covers all
records. An absent motion table means disabled motion; the same checked v3 reader
handles this optional feature, without a second format/migration reader.

Each record has version 1 at byte 0, vibrato depth source at 1 (0 automatic,
1 modulation envelope, 2 pressure, 3 strike velocity), waveform at 2 (0 sine,
1 triangle), and zero at 3. U16 millisecond fields: delay 4, attack 6, hold 8,
decay 10, release 14, vibrato delay 24/fade 26, LFO delay 30/fade 32 (0–20000).
Sustain U16 is at 12. Signed cents routes are envelope→pitch 16 (±12000),
envelope→filter 18 (±12000), LFO→pitch 34 (±1200), LFO→filter 36 (±12000).
Vibrato rate at 20 and LFO rate at 28 use Hz×100, 0–2000. Vibrato depth at 22
is 0–200 cents. Signed tremolo depth at 38 uses dB×100, ±2400. Zero LFO output has unity gain, including delay/fade. Signed
key-to-time cents at 40/42 affect volume hold/decay and 44/46 affect modulation
hold/decay; all are ±1200 per key around MIDI 60. Bytes 48–63 are zero.

Region records already contain effective inherited motion. Immutable wire records
remain in PSRAM metadata; each active voice decodes its captured region once into
SRAM at note-on. No per-block PSRAM modulation lookup or playback allocation is
required. Modulation is evaluated once per 128-frame block, separately from the
sample-rate volume envelope. Pitch-copy preparation includes the combined worst
positive excursion of envelope, vibrato and LFO, plus the existing bend margin.

## Optional effects rack

Flag bit 4 (16) appends one 256-byte record after the motion records, or after
the JI or performance record when there are none: the sound's rack, the one
SkyBow and LunaWave play through (`src/sampler/rack_record.h`).

| Offset | Bytes | Field |
| ---: | ---: | --- |
| 0 | 1 | `R` |
| 1 | 1 | Version, 1 |
| 2 | 1 | Connections stored, 0 to 9 |
| 3 | 1 | 0 |
| 4 | 8 | Order: effect ids, 0 after the last |
| 12 | 128 | Values: 16 rows of four 16-bit words, as `MusicalSpi::FxRack` holds them |
| 140 | 32 | Volume Steps levels, 16 words |
| 172 | 72 | Connections, 8 bytes each: control id, source id, two zero bytes and a signed 32-bit depth, with the ids a synth sound file uses |
| 244 | 8 | 0 |
| 252 | 4 | CRC-32 of bytes 0 to 251 |

Validation checks the record's checksum with the file; a damaged record fails
the file. The audio processor serves the record for the chosen sound (link
operation `kAssetRack`, 59) and the main processor makes it the rack when the
sound is chosen. A sound without the record, or with one of a later version or
with values this firmware refuses, plays through an empty rack: a sampler sound
never inherits the rack of the synth that played before it. A connection to a
control or source this firmware lacks is left out and the rest load.

The Delay keeps its lines in the external RAM the sampler gives its page
cache, so the sampler starts the rack without them: a Delay in the order passes
its input through, and Sync does not write one. The rack's Reverb plays through
the room network the sampler already holds; the sound's own Room rests while a
Reverb is in the order. A rack with nothing in the order, input and output gain
at unity and no change fading is skipped whole. Firmware before the rack was
hosted in the sampler refuses flag bit 4, so only sounds that carry a rack
need the newer firmware; Sync leaves the record out when the rack changes
nothing.

Sync prices a sound's effects and held voices against one budget and lowers
the held voices to fit (measurements); the firmware
does not check it. Sync's editor no longer writes the header's own Room,
Ensemble and Drive: it turns them into the rack's Reverb, Ensemble and
Distortion, set to what the board played, when it opens a sound. The firmware
still plays them from files that carry them.

## Further records

Flag bit 5 (32) appends a section after the rack record, or after whichever
optional record is last: records the firmware reads by label. A later addition
to the format is one more record here. Firmware passes over a record whose
label or version it does not know, unless the record is marked as one that must
be understood; then it refuses the sound (`needs_newer_firmware` in the loader's
status). Sync leaves the section out when it would hold nothing, so a sound
plays on firmware from before the section unless it needs a record.

| Offset | Bytes | Field |
| ---: | ---: | --- |
| 0 | 1 | `X` |
| 1 | 1 | Version, 1 |
| 2 | 2 | Number of records |
| 4 | 4 | Bytes in the section, these eight included: a multiple of four, at most 65,536 |

Each record:

| Offset | Bytes | Field |
| ---: | ---: | --- |
| 0 | 1 | Label, not zero |
| 1 | 1 | Version of this label's layout |
| 2 | 1 | Flags. Bit 0: firmware that does not know this label and version refuses the sound. Other bits are ignored |
| 3 | 1 | 0 |
| 4 | 4 | Bytes in the body |
| 8 | | The body, padded with zeros to a multiple of four |

The header's metadata length is the section's end rounded up as before (4,096
bytes for a paged sound, 512 otherwise); the bytes between are zero. The
metadata CRC covers the section. A section whose records do not end where it
says, or whose padding is not zero, fails the file. Sync keeps records it does
not know when it opens a sound and writes them back.

**Groups (`G`, version 1).** Two bytes for each zone, in zone order: the group
the zone's notes belong to, and the group whose notes silence it, each 0–255
with 0 for none. It replaces byte 14 of every zone record. A closed hi-hat in
group 1 that nothing silences is `1, 0`; the open hi-hat it silences is `2, 1`.
A second groups record, or one whose length is not twice the zone count, fails
the file. Sync writes it only when some zone is silenced by a group other than
its own or a group number passes 16.

**Falls (`F`, version 1).** Four bytes for each zone, in zone order: two U16
times in milliseconds, how long a fall of 100 dB takes in the zone's decay and
in its release. A stage with a time here falls in a straight line in decibels,
as a SoundFont plays it:

- The decay falls at that rate from full level and ends at the sustain level
  (after `time x depth / 100`, the sustain's depth in dB capped at 100). Key
  scaling of the decay scales the time.
- The release falls at that rate from the level the note has when it is let
  go, and ends 100 dB under full level. Velocity and the pedal shorten the time
  as they shorten any release. A choke keeps its 3 ms line.
- Zero leaves the stage as the zone record has it. The times replace the zone
  record's decay and release, which a writer fills with the nearest stages of
  the ordinary kind (Sync's `curvedTimes`), so firmware that passes the record
  over plays those. A time may reach 65,535 ms, past the 20 s a zone record holds.
- A fall quicker than 100 dB in about 33 ms (ten blocks) is played as the
  ordinary stage of that length.

A second falls record, or one whose length is not four times the zone count,
fails the file. The record is not marked as one that must be understood.
Firmware reads it from 1.0.14. SoundFont players take a decay or release time
as that of 96 dB (full scale to silence); Sync writes that time times 100/96.

## Optional piano accents

The `.hba` companion uses the same basename and storage directory as its `.hbs`
piano. It contains mono PCM16 at 22,050 Hz and is at most 128 KiB, with its
total length aligned to 512 bytes. The 24-byte little-endian header holds
`HBA1`, total bytes, the parent's HBS PCM CRC32, the companion CRC32 over bytes
24 onward, U16 clip count, U16 sample rate and a reserved zero U32.

Up to 24 records follow. Each 12-byte record holds the absolute U32 PCM
offset, U16 frame count, U8 kind, U8 MIDI root and a reserved zero U32.
Kinds 0–3 are pedal down, pedal up, mechanical key return and pitched string
release. Each kind is present. Clip PCM is contiguous in record order, with
padding at the end of the file. Pitch transposition applies to string releases.

Named USB installation verifies the parent file and the companion checksum
before publishing the companion. The playback loader verifies those identities
again and preloads the clips before playback. Instrument enumeration still
uses `.hbs` files. The companion stays optional when playback needs the space
for its musical sample cache.

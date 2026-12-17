# Code derived from AMY

HexBoard Advanced no longer builds or links [AMY](https://github.com/shorepine/amy).
Its engines are the project's own. Three pieces of the audio firmware began as
AMY code (version 1.2.200, MIT, see [LICENSE](LICENSE)) and keep that notice:

- `firmware/audio/HexBoard_Audio/src/synth/reverb.h`: the Stautner-Puckette
  reverb network, its tap lengths and its lowpass, rewritten for exact-length
  lines.
- `firmware/audio/HexBoard_Audio/src/synth/rack.cpp`: the chorus's modulated
  delay kernel (`chorusDelay`).
- `firmware/audio/HexBoard_Audio/src/synth/fixed_sample.h`: the signed 8.23
  sample format those two use.

Physical Strings' level envelope keeps the shape AMY's default envelope had.

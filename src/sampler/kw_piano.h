#pragma once
#include <cstdint>
namespace Sampler {
// CC0 FreePats Upright Piano KW 2022-02-21. Original stereo PCM24 recordings
// remain on SD; this compact profile shares seven mono roots per layer.
// CRCs cover the complete original WAV data chunks, including trailing frames.
// Source and license: https://freepats.zenvoid.org/Piano/acoustic-grand-piano.html#UprightKW
struct PianoSample {const char* name;unsigned root;uint32_t loopStart,loopEnd;unsigned cutoff;uint32_t crc;};
constexpr PianoSample kPianoSamples[]={
  {"A0vL.wav",21,244730,333809,20000,0x04ef53bdu},
  {"C2vL.wav",36,397535,510387,20000,0x453243f7u},
  {"D#3vL.wav",51,188513,255625,1500,0x83526976u},
  {"F#4vL.wav",66,151730,255602,20000,0xe3e275e1u},
  {"A5vL.wav",81,0,0,20000,0x76519d7eu},
  {"C7vL.wav",96,0,0,20000,0xc49d8087u},
  {"C8vL.wav",108,0,0,20000,0xf0511b0eu},
  {"A0vH.wav",21,226952,310217,20000,0xf4d5c3ccu},
  {"C2vH.wav",36,256636,376578,20000,0x9bf94d35u},
  {"D#3vH.wav",51,162986,240315,20000,0x65d85e81u},
  {"F#4vH.wav",66,138527,185331,20000,0x5292e4adu},
  {"A5vH.wav",81,0,0,20000,0xd28f4390u},
  {"C7vH.wav",96,0,0,20000,0x75c480cau},
  {"C8vH.wav",108,0,0,20000,0xda9c0c56u}
};
constexpr unsigned kPianoCount=sizeof(kPianoSamples)/sizeof(kPianoSamples[0]);
}

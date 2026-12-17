#pragma once
// The one audio format every engine renders: 44.1 kHz in blocks of 128 frames.
namespace SynthAudio {
constexpr unsigned kSampleRate = 44100, kBlockBits = 7, kBlockFrames = 1u << kBlockBits;
}

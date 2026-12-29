#pragma once

namespace Sampler {
constexpr unsigned kStreamPage=4096,kStreamSlots=8*1024*1024/kStreamPage;
// Every recording needs a pinned page. The cache checks each bank's
// actual page demand, including its refill reserve.
constexpr unsigned kAssets=kStreamSlots,kZones=4096;
constexpr unsigned kResidentAssets=128,kLevels=1536,kResidentZones=256;
constexpr unsigned kDefaultHeld=16,kHeld=24,kTails=4,kVoices=kHeld+kTails;
// One turn count for each semitone of the sixteen octaves a zone can cover.
constexpr unsigned kRoundRobinNotes=16*12+1;
constexpr unsigned kEnsembleParameter=19,kDriveParameter=20,kVelocityCutoffParameter=21;
constexpr unsigned kFirstPianoMixParameter=22,kLastPianoMixParameter=25;
// Live audition only: never stored, never replayed after a restart.
constexpr unsigned kResonanceSoloParameter=26;
constexpr unsigned kGlideParameter=27,kGlideOffParameter=28,kLastSamplerParameter=28;
constexpr int kVelocityCutoffCents=4800;
}

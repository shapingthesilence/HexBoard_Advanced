#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// Attack fades baked into the playing copy of a recording when a sound loads
// or its attack settings change, so the voice loop plays a plain clip. Fades
// shape the recording's own frames, exactly as Sync's import editor shaped a
// clip: min(1, j / in, (frames - 1 - j) / out) at played frame j, where in and
// out are the fade words in eighths of a frame, at most the region. Reverse
// fades in from the region's end. The untouched recording stays in `source`
// (PSRAM); a new bake first restores every frame an earlier one changed, so
// it costs only the fades. plan() queues the work; step() does up to a budget
// of frames, so a change while playing spreads over a few blocks.
namespace AttackBake {
struct Span { unsigned begin = 0, end = 0; };   // Frames, end exclusive.
struct Settings {
  unsigned start = 0, frames = 0; uint16_t in = 0, out = 0; bool reverse = false;
  bool operator==(const Settings& o) const { return start == o.start && frames == o.frames && in == o.in && out == o.out && reverse == o.reverse; }
};
// Restores are recording frames; bakes are played frames of the target.
struct Work { Span span; bool bake = false; };
struct State {
  Settings target; bool valid = false;
  Span dirty[4]; unsigned dirtyCount = 0;   // Frames that may differ from the recording.
  Work work[6]; unsigned workCount = 0, at = 0, offset = 0;
  float in = 0, out = 0, last = 0;
};

inline float fade(unsigned j, float last, float in, float out) {
  float f = 1.f;
  if (in > 0) f = std::min(f, float(j) / in);
  if (out > 0) f = std::min(f, (last - float(j)) / out);
  return std::max(0.f, f);
}
inline bool busy(const State& s) { return s.at < s.workCount; }
// The playing copy was just reloaded from the recording: nothing is baked.
inline void reset(State& s) { s = {}; }
inline Span recordingSpan(const Settings& t, Span played) {
  return t.reverse ? Span{t.start + t.frames - played.end, t.start + t.frames - played.begin} : Span{t.start + played.begin, t.start + played.end};
}
// Queues the change to `next`. Returns whether there is work.
inline bool plan(State& s, const Settings& next) {
  if (s.valid && s.target == next) return busy(s);
  // Everything an earlier bake touched, finished or not, goes back first
  // (more than two spans merge into one that covers them).
  Span restore[4]; unsigned restores = 0;
  for (unsigned i = 0; i < s.dirtyCount; ++i) restore[restores++] = s.dirty[i];
  if (restores > 2) {
    Span all{~0u, 0}; for (unsigned i = 0; i < restores; ++i) if (restore[i].end > restore[i].begin) { all.begin = std::min(all.begin, restore[i].begin); all.end = std::max(all.end, restore[i].end); }
    restores = 0; if (all.end > all.begin) restore[restores++] = all;
  }
  s.target = next; s.valid = true; s.workCount = s.at = s.offset = 0; s.dirtyCount = 0;
  for (unsigned i = 0; i < restores; ++i) if (restore[i].end > restore[i].begin) { s.work[s.workCount++] = {restore[i], false}; s.dirty[s.dirtyCount++] = restore[i]; }
  const unsigned frames = next.frames;
  if (frames >= 2 && (next.in || next.out)) {
    s.last = float(frames - 1); s.in = std::min(s.last, next.in * .125f); s.out = std::min(s.last, next.out * .125f);
    // Played frames below `in` and above `last - out` are faded.
    const unsigned inEnd = next.in ? std::min(frames, unsigned(std::ceil(s.in)) + 1) : 0;
    const unsigned outBegin = next.out ? unsigned(std::max(0.f, std::floor(s.last - s.out))) : frames;
    Span played[2] = {{0, inEnd}, {outBegin, frames}};
    if (inEnd >= outBegin) { played[0] = {0, frames}; played[1] = {}; }
    for (const Span& p : played) if (p.end > p.begin) {
      s.work[s.workCount++] = {p, true};
      if (s.dirtyCount < 4) s.dirty[s.dirtyCount++] = recordingSpan(next, p);
    }
  }
  return busy(s);
}
// Does up to `budget` frames of queued work; returns the frames done.
inline unsigned step(State& s, int16_t* play, const int16_t* source, unsigned channels, unsigned budget) {
  unsigned done = 0;
  while (s.at < s.workCount && done < budget) {
    const Work& w = s.work[s.at];
    const unsigned begin = w.span.begin + s.offset, count = std::min(w.span.end - begin, budget - done);
    if (!w.bake) std::memcpy(play + begin * channels, source + begin * channels, count * channels * sizeof(int16_t));
    else for (unsigned j = begin; j < begin + count; ++j) {
      const float f = fade(j, s.last, s.in, s.out);
      const unsigned frame = s.target.start + (s.target.reverse ? s.target.frames - 1 - j : j);
      for (unsigned c = 0; c < channels; ++c) {
        const float v = float(source[frame * channels + c]) * f;
        play[frame * channels + c] = int16_t(v < 0 ? v - .5f : v + .5f);
      }
    }
    done += count; s.offset += count;
    if (begin + count >= w.span.end) { ++s.at; s.offset = 0; }
  }
  if (!busy(s)) {   // Only the new fades now differ from the recording.
    unsigned kept = 0;
    for (unsigned i = 0; i < s.workCount; ++i) if (s.work[i].bake) s.dirty[kept++] = recordingSpan(s.target, s.work[i].span);
    s.dirtyCount = kept; s.workCount = s.at = 0;
  }
  return done;
}
// The whole change at once (loading, or a host test).
inline unsigned bake(State& s, int16_t* play, const int16_t* source, unsigned channels, const Settings& next) {
  unsigned done = 0; if (plan(s, next)) done = step(s, play, source, channels, ~0u); return done;
}
}  // namespace AttackBake

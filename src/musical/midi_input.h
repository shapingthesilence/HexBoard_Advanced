#pragma once
#include <stdint.h>
#include <algorithm>

// What arrives at the MIDI inputs, before it means anything to the board: whole
// messages from bytes, and which of them are only our own coming back. Fixed
// memory; no transport, storage or clock of its own.
namespace MidiInput {
struct Message {
  uint8_t status = 0, a = 0, b = 0;
  uint8_t kind() const { return status & 0xf0; }
  uint8_t channel() const { return (status & 15) + 1; }
  bool noteOn() const { return kind() == 0x90 && b; }
  bool noteOff() const { return kind() == 0x80 || (kind() == 0x90 && !b); }
};
constexpr unsigned dataBytes(uint8_t status) {
  return status < 0x80 ? 0 : (status & 0xe0) == 0xc0 ? 1 : status < 0xf0 ? 2 : 0;
}

// A serial MIDI stream. Running status holds until a system message; SysEx and
// the system messages the board has no use for pass by unread.
class Parser {
 public:
  enum Result : uint8_t { None, Channel, Realtime };
  Result feed(uint8_t byte, Message& out) {
    if (byte >= 0xf8) {  // May fall inside any other message.
      out = {byte, 0, 0};
      return Realtime;
    }
    if (byte & 0x80) {
      status_ = byte < 0xf0 ? byte : 0;
      have_ = 0;
      return None;
    }
    if (!status_) return None;
    data_[have_++] = byte;
    if (have_ < dataBytes(status_)) return None;
    out = {status_, data_[0], have_ > 1 ? data_[1] : uint8_t(0)};
    have_ = 0;
    return Channel;
  }
  void reset() { status_ = have_ = 0; }

 private:
  uint8_t status_ = 0, have_ = 0, data_[2] = {};
};

// Music programs often send a port's notes straight back to it. With USB as both
// input and output, such a note would play again, and go round for ever. Each
// message sent is remembered for a while; one like it that arrives is its echo.
//
// An echo comes while the note it copies still sounds, or right after a short
// one. A repeat the player means comes later, after a note off, and plays. What
// is dropped never outnumbers what was sent, so an own note that is taken for an
// echo has its release delayed until the echo's, and never sticks.
class EchoGuard {
 public:
  static constexpr uint32_t kShortMs = 60;     // An echo's delay, for a note already over...
  static constexpr uint32_t kForgetMs = 1000;  // An echo this late is not coming.
  static constexpr uint32_t kLoopMs = 10000;   // How long one echo proves a loop.
  // ...unless a loop is proven: then as late as twice its slowest echo, and kShortMs.
  // One late echo let through comes back shorter, and so is missed again.
  uint32_t shortMs(uint32_t now) const { return looping(now) ? std::min(kForgetMs, kShortMs + 2 * lag_) : kShortMs; }

  void sent(const Message& m, uint32_t now) {
    if (m.noteOn()) {
      Note* place = &notes_[0];
      for (auto& n : notes_) {
        if (!live(n, now)) { place = &n; break; }
        if (int32_t(n.at - place->at) < 0) place = &n;
      }
      *place = {m, now, 0, true, false, false};
    } else if (m.noteOff()) {
      Note* oldest = nullptr;
      for (auto& n : notes_)
        if (live(n, now) && !n.ended && same(n.on, m) && (!oldest || int32_t(n.at - oldest->at) < 0)) oldest = &n;
      if (oldest) { oldest->ended = true; oldest->endedAt = now; }
    } else {
      controls_[(first_ + count_) % kControls] = {m, now};
      if (count_ < kControls) ++count_; else first_ = (first_ + 1) % kControls;
    }
  }

  // Whether an arriving message is our own. Asks once for each.
  bool echo(const Message& m, uint32_t now) {
    if (m.noteOn()) {
      Note* found = nullptr;
      for (auto& n : notes_)
        if (live(n, now) && !n.echoed && same(n.on, m) && n.on.b == m.b &&
            (!n.ended || now - n.at <= shortMs(now)) && (!found || int32_t(n.at - found->at) < 0)) found = &n;
      if (!found) return false;
      found->echoed = true;
      // Only an echo sure without the loop proves it and times it. A repeated
      // note taken for a late one must not keep a loop alive that has ended.
      const uint32_t late = now - found->at;
      if (!found->ended || late <= kShortMs) {
        lag_ = std::max(looping(now) ? lag_ : 0, late);
        proof(now);
      }
      return true;
    }
    if (m.noteOff()) {
      Note* found = nullptr;
      for (auto& n : notes_)
        if (live(n, now) && n.echoed && n.ended && same(n.on, m) && (!found || int32_t(n.at - found->at) < 0)) found = &n;
      if (!found) return false;
      found->used = false;
      return true;
    }
    // Controls look alike whoever moved them, so only a loop that notes have
    // shown makes them echoes. They come back in the order they went.
    if (!looping(now)) return false;
    for (unsigned i = 0; i < count_; ++i) {
      const auto& c = controls_[(first_ + i) % kControls];
      if (now - c.at > kForgetMs || c.m.status != m.status || c.m.a != m.a || c.m.b != m.b) continue;
      first_ = (first_ + i + 1) % kControls;
      count_ -= i + 1;
      return true;
    }
    return false;
  }
  bool looping(uint32_t now) const { return seen_ && now - seenAt_ < kLoopMs; }
  void clear() { *this = EchoGuard{}; }

 private:
  static constexpr unsigned kNotes = 48, kControls = 128;
  struct Note {
    Message on;
    uint32_t at = 0, endedAt = 0;
    bool used = false, ended = false, echoed = false;
  };
  struct Control { Message m; uint32_t at = 0; };
  static bool same(const Message& x, const Message& y) { return x.channel() == y.channel() && x.a == y.a; }
  static bool live(const Note& n, uint32_t now) { return n.used && !(n.ended && now - n.endedAt > kForgetMs); }
  void proof(uint32_t now) { seen_ = true; seenAt_ = now; }
  Note notes_[kNotes];
  Control controls_[kControls];
  unsigned first_ = 0, count_ = 0;
  uint32_t seenAt_ = 0, lag_ = 0;
  bool seen_ = false;
};
}  // namespace MidiInput

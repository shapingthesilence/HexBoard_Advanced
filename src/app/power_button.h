#pragma once
#include <stdint.h>

// Pure button timing; core 0 owns GPIO, LEDs and power actions.
class PowerButtonTiming {
 public:
  enum class Event { None, On, Off };
  static constexpr uint32_t kOnHoldMs = 500, kOffHoldMs = 2000;
  void begin(bool pressed, uint32_t now) {
    raw_ = pressed; stable_ = false; consumed_ = false; running_ = false; edge_ = now;
  }
  void start(bool pressed, uint32_t now) {
    begin(pressed, now);
    running_ = true;
    stable_ = consumed_ = pressed;
  }
  Event update(bool pressed, uint32_t now) {
    if (pressed != raw_) { raw_ = pressed; edge_ = now; }
    if (uint32_t(now - edge_) >= 30 && stable_ != raw_) {
      stable_ = raw_;
      if (!stable_) consumed_ = false;
    }
    if (!raw_ || !stable_ || consumed_) return Event::None;
    const uint32_t threshold = running_ ? kOffHoldMs : kOnHoldMs;
    if (uint32_t(now - edge_) < threshold) return Event::None;
    consumed_ = true;
    running_ = !running_;
    return running_ ? Event::On : Event::Off;
  }
  bool running() const { return running_; }
  // A press while running that has not acted yet: it becomes Off at
  // heldSince() + kOffHoldMs unless released first.
  bool holding() const { return running_ && raw_ && stable_ && !consumed_; }
  uint32_t heldSince() const { return edge_; }
  // A firmware power-off (idle on battery) makes the next long press On.
  void stop(bool pressed = false) { running_ = false; consumed_ = pressed; }
 private:
  bool raw_ = false, stable_ = false, consumed_ = false, running_ = false;
  uint32_t edge_ = 0;
};

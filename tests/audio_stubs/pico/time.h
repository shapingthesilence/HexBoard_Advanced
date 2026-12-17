#pragma once
#include <stdint.h>
using alarm_id_t = int;
using alarm_callback_t = int64_t (*)(alarm_id_t, void*);
inline alarm_callback_t fake_alarm_callback = nullptr;
inline bool fake_alarm_failure = false;
inline uint32_t fake_alarm_ms = 0;
inline int fake_alarm_cancels = 0;
inline alarm_id_t add_alarm_in_ms(uint32_t ms, alarm_callback_t cb, void*, bool) {
  fake_alarm_ms = ms;
  if (fake_alarm_failure) return -1;
  fake_alarm_callback = cb;
  return 1;
}
inline bool cancel_alarm(alarm_id_t) { ++fake_alarm_cancels; fake_alarm_callback = nullptr; return true; }

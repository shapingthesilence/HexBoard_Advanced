#pragma once
#include <stdint.h>
inline uint32_t fake_micros = 0;
inline uint32_t time_us_32() { return ++fake_micros; }
inline void busy_wait_us_32(uint32_t) {}

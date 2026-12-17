#pragma once
#include <stdint.h>
inline uint32_t time_us_32() { static uint32_t now = 0; return ++now; }
inline void busy_wait_us_32(uint32_t) {}

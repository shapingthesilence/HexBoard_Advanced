#pragma once
#include "../host_stubs/Arduino.h"
#include <initializer_list>
inline uint32_t fake_audio_micros = 0;
inline uint32_t micros() { return fake_audio_micros; }

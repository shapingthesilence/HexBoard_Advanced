#pragma once
#include "adc.h"
enum { RESET_ADC = 0 };
inline unsigned fake_adc_block_resets = 0;
inline void reset_unreset_block_num_wait_blocking(unsigned) { ++fake_adc_block_resets; fake_adc = {}; }

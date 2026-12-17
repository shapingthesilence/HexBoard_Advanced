#pragma once
inline unsigned fake_pwm_level = 0;
inline unsigned pwm_gpio_to_slice_num(unsigned) { return 1; }
inline void pwm_set_enabled(unsigned, bool) {}
inline void pwm_set_wrap(unsigned, unsigned) {}
inline void pwm_set_clkdiv(unsigned, float) {}
inline void pwm_set_gpio_level(unsigned, unsigned level) { fake_pwm_level = level; }

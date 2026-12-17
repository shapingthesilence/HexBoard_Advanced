#pragma once
#define GPIO_OUT true
#define GPIO_IN false
inline bool fake_gpio_value[48] = {};
inline bool fake_gpio_output[48] = {};
inline void gpio_init(unsigned pin) { fake_gpio_output[pin] = false; }
inline void (*fake_gpio_write_hook)(unsigned,bool) = nullptr;
inline bool (*fake_gpio_read_hook)(unsigned) = nullptr;
inline void gpio_put(unsigned pin, bool value) { fake_gpio_value[pin] = value; if(fake_gpio_write_hook)fake_gpio_write_hook(pin,value); }
inline bool gpio_get(unsigned pin) { return fake_gpio_read_hook?fake_gpio_read_hook(pin):fake_gpio_value[pin]; }
inline void gpio_set_dir(unsigned pin, bool output) { fake_gpio_output[pin] = output; }

#define GPIO_FUNC_SIO 5
#define GPIO_FUNC_PWM 4
inline unsigned fake_gpio_function[48] = {};
inline void gpio_set_function(unsigned pin, unsigned fn) { fake_gpio_function[pin] = fn; }

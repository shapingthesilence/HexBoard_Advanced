#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <hardware/gpio.h>
using uint = unsigned int;
#define __FIRSTANALOGGPIO 40
inline void (*fake_delay_hook)(uint32_t) = nullptr;
inline void delay(uint32_t ms) { if (fake_delay_hook) fake_delay_hook(ms); }
struct Stream {
  virtual ~Stream() = default;
  virtual int available() { return 0; }
  virtual int read() { return -1; }
  virtual int peek() { return -1; }
  virtual void flush() {}
  virtual size_t write(uint8_t) { return 1; }
  void print(const char* text) { while (*text) write(static_cast<uint8_t>(*text++)); }
  void print(char* text) { print(static_cast<const char*>(text)); }
  template<class T> void print(T value) { print(std::to_string(value).c_str()); }
  template<class T> void print(T, int) {}
  template<class T> void println(T value) { print(value); println(); }
  template<class T> void println(T,int) {}
  void println() { write('\r'); write('\n'); }
};
#define OUTPUT 1
#define INPUT 0
#define INPUT_PULLUP 2
#define INPUT_PULLDOWN 3
#define HEX 16
#define LOW 0
#define HIGH 1
inline void pinMode(unsigned pin, unsigned mode) { fake_gpio_output[pin] = mode == OUTPUT; }
inline void digitalWrite(unsigned pin, unsigned value) { fake_gpio_value[pin] = value; }
inline int digitalRead(unsigned pin) { return fake_gpio_value[pin]; }
// The board core's chip services; the ID is an example.
struct FakeChip { const char* getChipID() { return "0123456789ABCDEF"; } };
inline FakeChip rp2040;
inline uint32_t fake_millis = 1000;
inline uint32_t millis() { return fake_millis; }

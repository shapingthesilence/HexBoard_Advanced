#pragma once
#include <Arduino.h>
#include <vector>
inline bool fake_i2s_begin = true;
inline bool fake_i2s_running = false;
inline bool fake_i2s_underflow = false;
inline unsigned fake_i2s_sample_rate = 0;
inline std::vector<int32_t> fake_i2s_samples;
struct I2S {
 I2S(int, unsigned, unsigned) {}
 void setBitsPerSample(int) {}
 void setBuffers(int, int, int) {}
 bool begin(int rate) { fake_i2s_sample_rate = rate; fake_i2s_running = fake_i2s_begin; return fake_i2s_begin; }
 void end() { fake_i2s_running = false; }
 int availableForWrite() { return 2048; }
 size_t write(int32_t x, bool) { fake_i2s_samples.push_back(x); return 1; }
 size_t write(const uint8_t* data, size_t bytes) {
  const auto* samples = reinterpret_cast<const int32_t*>(data);
  fake_i2s_samples.insert(fake_i2s_samples.end(), samples, samples + bytes / 4);
  return bytes;
 }
 bool getUnderflow() { bool v=fake_i2s_underflow; fake_i2s_underflow=false; return v; }
};

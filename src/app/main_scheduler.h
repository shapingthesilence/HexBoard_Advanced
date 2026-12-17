#pragma once
#include <Arduino.h>
namespace MainScheduler {
void markStack();
uint32_t stackFree();
void begin();
void service();
void serviceUrgent();
void reset();
void printStatus(Stream& out);
}

#pragma once
#include <Arduino.h>
namespace AudioSwd {
const char* lastError();
void diagnose(Stream& out);
void probe(Stream& out); // Resets audio; never erases flash.
bool bootstrap(Stream& out);
}

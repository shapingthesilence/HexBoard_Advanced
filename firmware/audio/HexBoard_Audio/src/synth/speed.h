#pragma once
// The Arduino core builds for size. A render file includes this first, and the
// rest of that file is built for speed: -O3, with ordinary IEEE arithmetic.
// Host builds keep their own flags.
#if defined(ARDUINO_ARCH_RP2040) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("O3")
#endif

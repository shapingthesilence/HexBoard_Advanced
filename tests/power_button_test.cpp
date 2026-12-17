#include <cassert>
#include <iostream>
#include "../src/app/power_button.h"
int main() {
  using Event = PowerButtonTiming::Event;
  PowerButtonTiming b;
  b.begin(true, 0);
  assert(b.update(true, 499) == Event::None);
  assert(b.update(true, 500) == Event::On && b.running());
  assert(b.update(true, 2500) == Event::None); // One long press cannot start then stop.
  b.update(false, 2600); b.update(false, 2630);
  b.update(true, 2700);
  assert(b.update(true, 4699) == Event::None);
  assert(b.update(true, 4700) == Event::Off && !b.running());
  assert(b.update(true, 6000) == Event::None);
  b.update(false, 6100); b.update(false, 6130);
  b.update(true, 6200); b.update(false, 6220); b.update(false, 6300);
  assert(!b.running()); // Contact bounce/short press cannot start.
  b.begin(false, 0xFFFFFF00u);
  b.update(true, 0xFFFFFF10u);
  assert(b.update(true, uint32_t(0xFFFFFF10u + 500u)) == Event::On);
  b.start(true, 0);
  assert(b.running() && !b.holding());
  assert(b.update(true, 2500) == Event::None);
  b.update(false, 2501); b.update(false, 2531);
  b.update(true, 2600);
  assert(b.update(true, 4600) == Event::Off);
  std::cout << "Power button: thresholds, release gate, bounce, and timer rollover passed\n";
}

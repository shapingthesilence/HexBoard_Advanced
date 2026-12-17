#include <cassert>
#include <vector>
#include "../src/app/main_storage.cpp"

int main() {
  std::vector<uint32_t> flash(2 * 1024 * 1024 / sizeof(uint32_t), UINT32_MAX);
  LittleFS.beginAllowed = false;
  assert(mountMainStorage(flash.data(), flash.size()));
  assert(!LittleFS.autoFormat);
  assert(LittleFS.formatCalls == 1);

  // Simulate an ordinary reboot or update with an existing calibration.
  flash.front() = 0;
  LittleFS.files["/joystick.bin"] = {1, 2, 3};
  assert(mountMainStorage(flash.data(), flash.size()));
  assert(LittleFS.formatCalls == 1);
  assert(LittleFS.files.at("/joystick.bin") == std::vector<uint8_t>({1, 2, 3}));

  // Both metadata blocks can be blank on a damaged filesystem.
  LittleFS.beginAllowed = false;
  flash.front() = UINT32_MAX;
  flash.back() = 0;
  assert(!mountMainStorage(flash.data(), flash.size()));
  assert(LittleFS.formatCalls == 1);
  assert(LittleFS.files.count("/joystick.bin") == 1);
  assert(!mountMainStorage(nullptr, 0));
  assert(LittleFS.formatCalls == 1);

  flash.back() = UINT32_MAX;
  LittleFS.formatAllowed = false;
  assert(!mountMainStorage(flash.data(), flash.size()));
  assert(LittleFS.formatCalls == 2);
  LittleFS.formatAllowed = true;
  LittleFS.mountAfterFormat = false;
  assert(!mountMainStorage(flash.data(), flash.size()));
  assert(LittleFS.formatCalls == 3);
}

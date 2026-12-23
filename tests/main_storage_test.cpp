#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../src/app/main_storage.cpp"

// The synth is warned before every change, and nothing else changes files.
static unsigned warned = 0;
static void writesAreAnnounced() {
  MainStorage::beforeWrite = [] { ++warned; };
  LittleFS.files.clear();
  assert(!MainStorage::remove("/a") && !warned); // Nothing to erase.
  { File f = MainStorage::create("/a"); }
  assert(warned == 1 && MainStorage::rename("/a", "/b") && warned == 2 && MainStorage::remove("/b") && warned == 3);
  const uint32_t record = 7;
  assert(MainStorage::publish("/a", "/a.tmp", &record, sizeof(record), true) && warned == 5);
  MainStorage::beforeWrite = nullptr;
  for (const auto& entry : std::filesystem::recursive_directory_iterator("src")) {
    if (!entry.is_regular_file() || entry.path().filename() == "main_storage.h") continue;
    std::ifstream in(entry.path());
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    assert(text.find("LittleFS.remove(") == std::string::npos && text.find("LittleFS.rename(") == std::string::npos);
    for (size_t at = 0; (at = text.find("LittleFS.open(", at)) != std::string::npos; ++at)
      assert(text.substr(at, text.find(';', at) - at).find("\"w\"") == std::string::npos);
  }
}

int main() {
  writesAreAnnounced();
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

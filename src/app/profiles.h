#pragma once
#include <stdint.h>

// Core 0 only. The player's profiles: eight places, each keeping a whole way of
// playing: the sound, the tuning, layout and scale, and the
// arpeggiator, metronome, Dynamic JI, pedal and MIDI settings. Only save()
// changes one. Calibration, volume, brightness, power and how the board is held
// belong to the board and are in none.
namespace Profiles {
constexpr unsigned kCount = 8;
constexpr unsigned kNameBytes = 17, kTextBytes = 20;  // Text, ended by a zero.
struct Info {
  bool used = false;
  char name[kNameBytes] = {};
  char sound[kTextBytes] = {}, tuning[kTextBytes] = {}, layout[kTextBytes] = {}, scale[kTextBytes] = {};
};
void begin();                       // After storage mount: reads what each place holds.
void service(uint32_t now);         // Finishes a load.
const Info& info(unsigned index);
unsigned current();                 // 1..8: the profile last loaded or saved; 0 none.
uint32_t revision();                // Changes when a profile, or the current one, does.
// Each returns "" once done (load: started), else a short notice. Saving may run
// with keys held, as the player asks for it; loading needs them released.
const char* save(unsigned index);
const char* load(unsigned index);
const char* clear(unsigned index);
const char* rename(unsigned index, const char* name);
bool validName(const char* name);   // 1 to 16 printable characters, no space at either end.
bool loading();
constexpr const char* kLoaded = "Profile loaded";
const char* takeNotice();           // How the last load ended, once ("" when none): kLoaded, or what went wrong.
}

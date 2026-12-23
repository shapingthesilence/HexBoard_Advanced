#pragma once
#include "joystick.h"
#include "stick_jobs.h"
#include <stdint.h>
namespace PerformanceControls {
enum Pedal:uint8_t { Off,Sustain,Expression };
struct Config { Pedal pedal=Off;bool invert=false;uint16_t minimum=0,maximum=4095; };
struct State {Config config;uint16_t tip=0,ring=0,expression=65535;int16_t modulation=0;bool valid=false,sustain=false,armed=false,stored=false;
 // forGlide: the player's pedal switches glide instead of its own job; glide: it is down.
 bool forGlide=false,glide=false;};
const State& state();
bool configure(const Config& config);
// The Glide page's Use pedal. Any pedal will do, set up or not.
void useForGlide(bool on);
Pedal wiring(); // What the jack is read as.
bool load();
bool save(); // Explicit maintenance only: audio stopped, or keys released.
// What the stick does while the performance controls play. A changed job starts
// once the stick has been back at centre.
void configureStick(const StickJobs::Config& config);
// A flick of a job that steps, once: the job, or Unset; direction is +-1.
StickJobs::Job takeStep(int& direction);
void acceptPedal(uint16_t tip,uint16_t ring);
void service(Joystick::Sample input,bool play); // Main core 0 only, at most 100 Hz.
}

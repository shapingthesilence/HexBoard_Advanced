#pragma once
#include <Arduino.h>
#include <stdint.h>
namespace Motion {
struct State { bool detected=false,valid=false; uint8_t address=0; float x=0,y=0,z=0,roll=0,pitch=0; int16_t tiltX=0,tiltY=0,rock=0,shake=0;uint32_t samples=0,errors=0,overruns=0,stale=0,maxReadUs=0,maxTiltUs=0,maxRockUs=0; };
void begin();void service();State state();void zero();void status(Stream&);
bool busy();
// Tilt and Rock follow the player: the quarter turns clockwise the board is held at.
void turn(unsigned quarters);
// Largest-magnitude Rock (or Shake) since the previous call (signed, +/-32767).
int16_t takeRock(bool shake=false);
}

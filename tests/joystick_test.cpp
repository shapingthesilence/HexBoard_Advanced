#include <cassert>
#include <Arduino.h>
#include <LittleFS.h>
#include "../src/app/joystick_calibration.h"
#include "../src/app/joystick.h"
#include "../src/synth/protocol.h"
namespace SynthOutput { bool active(){return false;} }
int main(){
  MusicalSpi::Frame f;f.count=1;f.events[0].kind=MusicalSpi::JoystickInput;
  f.events[0].id=4095;f.events[0].pressure=4095;f.events[0].velocity=1;
  MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
  f.events[0].id=4096;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
  assert(!Joystick::sample().valid);
  Joystick::accept(2048,4095,true);
  auto s=Joystick::sample();assert(s.valid&&s.x==2048&&s.y==0&&s.pressed);
  Joystick::accept(4096,0,false);assert(Joystick::sample().x==2048);
  fake_millis+=249;assert(Joystick::sample().valid);
  ++fake_millis;assert(!Joystick::sample().valid);
  Joystick::accept(0,0,false);assert(Joystick::sample().valid&&!Joystick::sample().pressed&&Joystick::sample().y==4095);
  fake_millis+=10;assert(Joystick::accept(2048,2048,false,41));
  const auto cadence=Joystick::inputStats();
  fake_millis+=5;assert(!Joystick::accept(2048,2048,false,41));
  fake_millis+=5;assert(Joystick::accept(2048,2048,false,42));
  assert(Joystick::inputStats().samples==cadence.samples+1&&Joystick::inputStats().lastGapMs==10);
  const auto original=Joystick::profile();
  assert(!Joystick::loadCalibration()&&LittleFS.files.empty());
  const JoystickCalibration::Profile custom{2200,1900,700,3700,500,3400};
  assert(Joystick::saveCalibration(custom));
  auto mapped=Joystick::calibrated({2200,1900,false,true,42});
  assert(mapped.x==2048&&mapped.y==2048&&mapped.valid&&mapped.received==42);
  mapped=Joystick::calibrated({0,4095,true,false,43});assert(mapped.x==0&&mapped.y==4095&&mapped.pressed&&!mapped.valid);
  const auto bytes=LittleFS.files["/joystick.bin"];
  LittleFS.renameAllowed=false;assert(!Joystick::saveCalibration(original));
  assert(LittleFS.files["/joystick.bin"]==bytes&&Joystick::profile().centerX==2200);
  LittleFS.renameAllowed=true;assert(Joystick::saveCalibration(original));
  LittleFS.files["/joystick.bin"]=bytes;assert(Joystick::loadCalibration()&&Joystick::profile().centerX==2200);
  LittleFS.files["/joystick.bin"][7]^=1;assert(!Joystick::loadCalibration()&&Joystick::profile().centerX==2200);
  LittleFS.files["/joystick.bin"].resize(4);assert(!Joystick::loadCalibration());
  auto invalid=custom;invalid.minX=2300;assert(!Joystick::saveCalibration(invalid));
  // A learned center band reads exactly centered across rest positions.
  const JoystickCalibration::Profile banded{2200,1900,700,3700,500,3400,40,30};
  assert(Joystick::saveCalibration(banded)&&LittleFS.files["/joystick.bin"].size()==24);
  mapped=Joystick::calibrated({2235,1875,false,true,44});assert(mapped.x==2048&&mapped.y==2048);
  assert(Joystick::calibrated({2241,1900,false,true,44}).x>2048&&Joystick::calibrated({3700,500,false,true,44}).x==4095);
  assert(Joystick::calibrated({2200,500,false,true,44}).y==0);
  invalid=banded;invalid.bandX=JoystickCalibration::kMaxBand+1;assert(!Joystick::saveCalibration(invalid));
  // Superseded 20-byte development records are not read.
  LittleFS.files["/joystick.bin"].resize(20);assert(!Joystick::loadCalibration()&&Joystick::profile().bandX==40);
}

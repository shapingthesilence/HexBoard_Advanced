#pragma once
#include "../musical/arpeggiator.h"
#include "../scanner/hall_scanner.h"
#include "../content/preview.h"
namespace Performance {
const Arpeggio::Config& config();
Arpeggio::Status status();
struct Timings {uint32_t engine=0,synthOn=0,midiOn=0,clock=0;};
Timings timings();
void resetTimings();
bool configure(const Arpeggio::Config& config);
void input(const HallVelocityEvent& event,const HexBoardContent::Key* mapped=nullptr);
struct Metronome {bool enabled=false;uint8_t beats=4,level=60;};
Metronome metronome();
bool configureMetronome(Metronome value);
unsigned metronomeBeat();
void service();
void clear();
void releaseLinked();
void realtime(uint8_t byte); // The followed input's clock, Start, Continue and Stop.
void unfollow(); // That input's clock is no longer the one.
void tuningPeriod(double cents);
bool synth();
bool midi();
bool save();
// Serial-only deterministic source chord for integrated scheduler qualification.
void audition(unsigned sourceKeys=1);
}

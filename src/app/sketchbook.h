#pragma once
#include <Arduino.h>
#include "sketchbook_core.h"
namespace SynthOutput { struct SoundChoice; }

// Core 0 only. Always-on capture of local key events, kept ideas, their
// storage in /sketch/, synth playback and the LED ghost.
namespace Sketchbook {
void begin();          // After storage mount: capture hook and word lists.
void serviceUrgent();  // Playback dispatch; bounded, cheap when idle.
void service();        // Index scan, LED ghost levels and deferred writes.
void standby();        // Power-off: stop playback and write pending ideas.
bool saveQuietIdea(uint32_t now); // Called by main flash admission.
void setupChanged();   // Clear capture and playback for a different musical setup.
void soundStopped();   // Synth panic or stop: ends playback.
// Both spare a playback still loading its own setup: its loads cause them.

enum class Keep : uint8_t { Kept, Nothing, Full, Busy };
Keep keep(uint32_t now);
// The Kept card's idea (the newest kept idea while the card is open).
// A new name for the open card. Stepping the other way returns through the
// names already offered; past either end of them it offers a new one.
bool reroll(int direction=1);
// Earlier: one phrase further back, up to SketchbookCore::kEarlierSteps; then back to the latest.
bool earlier();
bool earlierReturns();   // The next Earlier returns to the latest phrase.
void cardClosed();
uint16_t cardId();

struct Info {
  uint16_t id=0,events=0;uint32_t durationMs=0,serial=0;
  char name[SketchbookCore::kNameBytes]={},sound[SketchbookCore::kTextBytes]={},tuning[SketchbookCore::kTextBytes]={};
  uint8_t instrument=0;bool pending=false;
  bool notesOnly=false,saveFailed=false;
  bool patch=false;                // Carries its own copy of an unsaved sound.
};
bool requestSave(uint16_t id); // Explicit write on the next storage visit.
bool ready();                      // Index scan finished.
unsigned count();
uint32_t revision();                // Changes when a visible idea changes.
bool info(unsigned index,Info& out); // Newest first.
int indexOf(uint16_t id);
bool roll(uint16_t id,SketchbookCore::Roll& out);

// Play first previews the idea's sound, tuning and layout over the player's
// (SketchSetup) and starts once they load. They stay while the menu holds them
// or the idea plays; then the player's setup comes back. A sound plays the idea
// with that sound in place of its own (the sound browser choosing one for it).
bool play(uint16_t id,bool loop,const SynthOutput::SoundChoice* sound=nullptr);
void stop();
uint16_t playingId();              // Also while its setup loads.
bool loading();                    // The playing idea waits for its setup.
bool looping();
void setLooping(bool loop);
uint32_t position();               // Milliseconds into the playing idea.
void holdSetup(bool hold);         // The menu shows the Sketchbook: keep a previewed setup.
const char* takeNotice();          // A setup that could not load, once ("" when none).
const char* recall(uint16_t id);   // Keeps the idea's setup: "" when started, else a short notice.
bool remove(uint16_t id);
// The saved sound the idea plays with: false when it carries its own copy of an
// unsaved one, or (ideas kept before that) none at all.
bool sound(uint16_t id,SynthOutput::SoundChoice& out);
// Gives the idea another sound, shown by name in its engine's colour. A pending idea
// changes in RAM; a stored one is rewritten by service(), a write the player asked
// for, keys held or not. False while an earlier change still waits.
bool setSound(uint16_t id,const SynthOutput::SoundChoice& sound,const char* name,uint8_t engine);
bool rename(uint16_t id,const char* name);
// Sync: stored events in idea order.
bool readEvents(uint16_t id,unsigned first,SketchbookCore::Event* out,unsigned capacity,unsigned& n,unsigned& total);

// Word lists: 0 adjectives, 1 nouns. Staged edits replace both lists at commit.
const SketchbookCore::WordList& words(unsigned list);
bool beginWords();
bool addWords(unsigned list,const char* text,unsigned n);
bool commitWords();
bool writable();                   // A write the player asks for can run now, keys held or not.
uint32_t freeKiB();

// Performance screen: the tape of the last 20 s, and a count that rises with every key pressed.
void tape(uint32_t now,SketchbookCore::Tape& out);
uint32_t heard();

void printStatus(Stream& out);
void printIdeas(Stream& out);
// Bench: a short synthetic phrase in the capture ring, as if just played.
void demo(uint32_t now);
}

#pragma once
#include <stdint.h>
#include "menu_display.h"
#include "../synth/protocol.h"

// On-board sound editor for LunaWave (Wavetable) and SkyBow (Physical Strings):
// each synth's pages and controls, the stick grammar they share, and the Scene
// and Art each page draws. Pure core-0 logic. The host owns the sound: every
// value is read from it and every edit goes through it, so the editor never
// holds a second copy of the live patch.
//
// Both synths have six parts around the Sound hexagon, in the same places and
// colours. LunaWave: Wave, Mixer, Filter, Amp, FX, Motion. SkyBow: Exciter,
// String, Pickups, Ring, FX, Motion. FX, Motion, connections, the sound menu
// and the key controls are the same code for both.
//
// Stick grammar. Flick up/down moves between rows; flick right goes deeper (a
// value: edit it, then its motion); flick left steps back. While a value is
// being edited, leaning up or down changes it: a tap is one step, a light lean
// creeps and a full push sweeps. A click grabs the page's pad, where the stick
// is an XY surface for the page's two main controls, and a second click lets
// go. The Sound hexagon uses the quick menu's gesture: push toward a part and
// let go to open it; a click at its centre opens the sound menu.
namespace SoundEditor {
// What the instrument knows about the player now, for the live pictures and
// for choosing a source by moving it. Tilt and joystick run -1..1, the rest 0..1.
struct Sources {
  float velocity=0,pressure=0,release=0,tiltX=0,tiltY=0,joystick=0,pedal=0;
  bool held=false;
  uint16_t key=0xffff; // The key those values belong to; a change is a new strike.
  float keyTracking=0;
};
// The synth a session edits: whichever plays when it opens.
enum class Engine : uint8_t { LunaWave, SkyBow };
// An installed table or attack sample, as the pickers list it.
struct Asset { uint32_t crc=0; uint16_t descriptor=0; bool factory=false; char name[36]={}; };
struct Host {
  virtual Engine engine(){return Engine::LunaWave;}
  // SkyBow's sound a word at a time (PhysicalWords: parameters, settings and
  // depth words), its curves and modifiers as one matrix, and its Sample
  // exciter: 0 no recording on the board, 1 one that is not playing, 2 playing.
  virtual uint32_t bow(unsigned){return 0;}
  virtual bool setBow(unsigned,uint32_t){return false;}
  virtual const PhysicalMatrix::Patch& bowMatrix(){static const PhysicalMatrix::Patch none;return none;}
  virtual bool setBowMatrix(const PhysicalMatrix::Patch&){return false;}
  virtual unsigned bowSample(){return 0;}
  virtual bool setBowSample(bool){return false;}
  // Wavetable patch words in the engine transport's order: parameters, both
  // modulator banks, then each route's key (WavetableSynth::routeKey) and depth + 65536.
  virtual uint32_t word(unsigned id)=0;
  virtual bool edit(unsigned id,uint32_t value)=0;
  virtual bool route(unsigned slot,unsigned key,int32_t depth)=0;
  // Route slots in use: one past the highest one that holds a route, and at
  // least the first sixteen. The editor skips unused trailing slots.
  virtual unsigned routes()=0;
  // One live view for a draw. Mutations always go through the validated setters.
  virtual const MusicalSpi::FxRack& rack()=0;
  uint16_t fx(unsigned row,unsigned column){return row<MusicalSpi::kFxRows&&column<MusicalSpi::kFxParameters?rack().values[row][column]:0;}
  virtual bool setFx(unsigned row,unsigned column,uint16_t value)=0;
  // The rack's connections are Modulation depth words: a depth and its range.
  int32_t fxRoute(unsigned target,unsigned source){return target<SynthFx::kTargets&&source<SynthFx::kSources?rack().routes[target][source]:0;}
  virtual bool setFxRoute(unsigned target,unsigned source,int32_t word)=0;
  virtual bool setFxOrder(const uint8_t* order)=0;     // SynthFx::kSlots ids, 0 past the end.
  virtual bool setRack(const MusicalSpi::FxRack& rack)=0;
  // True once after an edit was refused because the sound would not fit the DSP estimate.
  virtual bool budgetRejected()=0;
  virtual unsigned load()=0;                           // DSP estimate, percent of capacity.
  virtual Sources sources()=0;
  virtual const char* name()=0;                        // The sound's saved name; "" if it has none.
  // One wavetable frame (0..15) as 32 signed samples; false while it is not known.
  virtual bool frame(unsigned index,int8_t* samples)=0;
  // The attack that plays, as MusicalSpi::kAttackShapeColumns peaks (0..255);
  // false while it is not known.
  virtual bool attackShape(uint8_t* peaks)=0;
  virtual uint32_t random()=0;
  // The player's Key controls preference, kept with the other saved settings.
  // Installed tables (kind 1) and attack samples (kind 2): how many (-1 while
  // unknown), one by its place in the list (false while it is read), and the
  // place of the one with this CRC32 and attack descriptor (-1 while looking,
  // -2 when it is not installed).
  virtual int assets(unsigned kind)=0;
  virtual bool asset(unsigned kind,unsigned index,Asset& out)=0;
  virtual int findAsset(unsigned kind,uint32_t crc,unsigned descriptor)=0;
  // Plays the sound with this table (0: Basic Shapes) and attack sample (0
  // words: none), fading through the change; busy until it has.
  virtual bool useAssets(uint32_t table,unsigned attackDescriptor,uint32_t attackCrc)=0;
  virtual bool assetBusy()=0;
  virtual bool keyControls()=0;
  virtual void setKeyControls(bool on)=0;
  virtual unsigned boardTurn()=0; // Quarter turns clockwise the board is held at, with the screen turned to match.
  virtual ~Host()=default;
};
// Stick position around centre (down and right positive, as the menu reads it).
// click: a tap of the stick button. valid: the stick is connected and has
// returned to centre since the page was entered.
struct Input { int16_t x=0,y=0; bool click=false,valid=false; uint8_t deadzone=15; };
enum class Result : uint8_t { None, Changed, Close, Save };
// A session remembers the sound as it was opened, for Compare and Undo.
bool open(Host& host,uint32_t now);  // False: no memory for a session.
void close();
bool isOpen();
bool edited();  // The open session has changed its sound.
Result update(Host& host,const Input& in,uint32_t now);
// draw() fills the Scene and the page's rows and marks; the page's picture is
// left for drawPicture(), so the two can take a visit each. Nothing may show
// the art between them.
void draw(Host& host,MenuDisplay::Scene& scene,MenuDisplay::Art& art,uint32_t now);
bool pictureDue();
void drawPicture(Host& host,MenuDisplay::Art& art);
// Page identity for the slide between pages: view() changes with the page,
// move() is +1 deeper, -1 back, 0 a cut.
uint8_t view();
int8_t move();
// Bench and the manual: the current page's title. LunaWave's hexagon is "Hex"
// and SkyBow's "SkyBow"; SkyBow's Pitch, Drive and Body are "SkyBow Pitch" and so on.
const char* pageName();
// MenuWhere flags for the session: kEditing (a value is held), kPad, kComparing.
uint8_t where();

// Key controls. With the player's option on, sixteen lit keys are editor
// controls instead of notes while the editor is on screen: a flower of seven
// (its centre opens the sound menu, the six around it jump to the six parts)
// and one row as a fader for the control in focus. They are a shortcut: the
// stick reaches everything they do. Keys are the board's logical Hall keys.
// The host decides which presses reach keyPress() and lights the keys.
//
// The flower is at the top left of the keys, beside the display (which sits
// left of the third and fourth rows). The fader is the top row: its nine keys
// have one centre key, for a quick "none", and steps of an eighth. A ten-key
// row works too (both middle keys are then the centre). On the default layout
// every note under the flower exists elsewhere on the board, and the top row
// holds its highest notes.
constexpr uint8_t kFlowerCentre=20;
constexpr uint8_t kFlowerKeys[6]={11,21,30,29,19,10}; // Clockwise from the upper right: the six parts in the hexagon's order.
// The key for a part (in that order) with the board turned `turn` quarters
// clockwise. The parts turn back around the flower to follow the screen: after
// a quarter turn either way each key lies exactly where its part is on the
// hexagon; upright or upside down it is 30 degrees clockwise of it.
constexpr uint8_t flowerKey(unsigned part,unsigned turn){constexpr uint8_t steps[4]={0,4,3,1};return kFlowerKeys[(part+steps[turn&3])%6];}
constexpr uint8_t kFaderFirst=0,kFaderKeys=9;         // Left to right, upright.
// The fader's key for a step (0 lowest) with the board turned `turn` quarters
// clockwise, and the step for a key: always left to right or bottom to top as
// the player sees it. A quarter clockwise puts the row's left end at the top,
// and a half turn puts it at the right, so both run the other way.
constexpr uint8_t faderKey(unsigned step,unsigned turn){return uint8_t(kFaderFirst+((turn&3)==1||(turn&3)==2?kFaderKeys-1-step:step));}
constexpr unsigned faderStep(unsigned key,unsigned turn){return faderKey(key-kFaderFirst,turn)-kFaderFirst;}
constexpr unsigned kControlKeys=7+kFaderKeys;
// The playable keys that ring the flower. They stay notes; the host dims their
// layout colour while the flower is lit, so it stands out.
constexpr uint8_t kFlowerRing[]={9,12,22,28,31,38,39,40};
// The keys borrowed now and each one's colour (RGB565, as the display draws
// it; black is a borrowed key with nothing to show). Fills up to kControlKeys
// of each; 0 when the editor is closed or the option is off.
unsigned keyLights(Host& host,uint8_t* keys,uint16_t* colors);
// A borrowed key was struck. Other keys do nothing.
Result keyPress(Host& host,unsigned key,uint32_t now);
}

#pragma once
#include <stdint.h>
#include "ring_label.h"
namespace SketchbookCore { struct RollNote; }
namespace MenuDisplay {
constexpr unsigned kRows=12,kRowHeight=10,kVisibleOptions=10,kFooter=11;
constexpr unsigned lineY(unsigned line){return line?12+(line-1)*kRowHeight:0;}
// The status icons own the right of the header, even during page slides.
constexpr int kStatusX=90;
struct HeaderLayout { bool bold,crumb; int end; };
constexpr HeaderLayout headerLayout(int title,int parent){
  const int bold=title*7-1,plain=title*6-1,crumb=parent?parent*6+8:0;
  if(1+crumb+bold<kStatusX)return {true,parent>0,1+crumb+bold};
  if(parent&&1+crumb+plain<kStatusX)return {false,true,1+crumb+plain};
  const bool strong=1+bold<kStatusX;
  return {strong,false,1+(strong?bold:plain)};
}
constexpr unsigned kFooterY=120; // Bottom eight pixels, independent of row spacing.
constexpr unsigned kStripRows=8,kStrips=128/kStripRows; // One 2 KiB DMA strip per visit.
constexpr uint32_t kSpiHz=20000000; // 150 MHz clk_peri yields 18.75 MHz, inside the SSD1351 20 MHz limit.
enum class Section : uint8_t { Performance, Presets, Layout, Tuning, Scale, Colors, Settings, Sketchbook };
constexpr uint16_t accent(Section s){return s==Section::Sketchbook?0xf738:s==Section::Presets?0xfbaf:s==Section::Layout?0x6f34:s==Section::Tuning?0xfd68:s==Section::Scale?0x4e9f:s==Section::Colors?0xfbb5:s==Section::Settings?0xb57f:0x07ff;}
constexpr uint16_t shade(uint16_t c){return ((c&0xf800)>>2&0xf800)|((c&0x07e0)>>2&0x07e0)|((c&0x001f)>>2);}
constexpr int16_t kFull=1000;    // Tween progress scale; the seated quick menu.
constexpr int16_t kPressed=1088; // Quick-menu hexagon locked about 6% inside its seat.
// Tween curves, applied to time progress.
constexpr int16_t kLinear=0,kEaseIn=1,kEaseOut=2,kPop=3;
// Time-driven value: `from` at `start`, eased to `to` after `duration` ms. The
// renderer evaluates it when a frame latches, so motion follows wall time, not
// frame rate. A zero duration holds `to`.
struct Tween { uint32_t start=0; uint16_t duration=0; int16_t from=0,to=0,curve=kLinear; };
inline bool settled(const Tween& t,uint32_t now){return !t.duration||int32_t(now-t.start)>=int32_t(t.duration);}
inline int32_t curved(int16_t curve,int32_t p){
  const int32_t u=kFull-p,u2=u*u/kFull;
  if(curve==kEaseIn)return (p+3*(p*p/kFull))/4;  // Accelerates from quarter to 1.75x mean speed.
  if(curve==kEaseOut)return kFull-u2;
  if(curve==kPop)return kFull-4*(u2*u/kFull)+3*u2; // At target by 25%, ~25% overshoot, settles.
  return p;
}
inline int16_t value(const Tween& t,uint32_t now){ // Position on screen, after the curve.
  if(settled(t,now))return t.to;
  if(int32_t(now-t.start)<=0)return t.from;
  const int32_t p=int32_t(now-t.start)*kFull/int32_t(t.duration);
  return int16_t(t.from+int32_t(t.to-t.from)*curved(t.curve,p)/kFull);
}
// Text snapshot is copied only at frame boundaries; no half-old screens.
struct Scene { char lines[kRows][22]={},values[kRows][13]={}; int8_t loadProgress=-1;bool patchLoading=false;Section section=Section::Performance; int8_t confirmed=-1,previewed=-1,selected=-1,sector=-1,edited=-1,progress=-1; bool pie=false,input=false; bool stick=false,stickCentered=false; int8_t stickX=0,stickY=0; uint8_t stickStep=0; int8_t batteryPercent=-1; bool charging=false,chargeKnown=false;int8_t volumeStep=-1;bool volumeOverlay=false,volumeMuted=false; uint16_t rowColor[kRows]={}; bool soundMarkers=false;
  char crumb[13]={};               // Parent shown before the header title.
  uint16_t toggleMask=0,toggleOn=0; // Lines drawn with a switch instead of their value text.
  uint16_t meterMask=0; uint8_t meter[kRows]={}; // 0..255 position within a numeric setting's range.
  uint16_t shimmerMask=0;          // Lines whose text is an in-progress notice.
  uint8_t moveSerial=0; int8_t move=0; // A new serial slides the page: +1 deeper, -1 back, 0 cut.
  uint8_t flashSerial=0;           // A new serial flashes the selected row (Select/Toggle feedback).
  int8_t crumbIcon=-1;             // Parent section icon (quick-menu category) when its name does not fit.
  uint16_t stickTargets=0;         // Joystick plot: rim sectors reached, clockwise from up.
  uint16_t centerMask=0;           // Lines drawn horizontally centered.
  uint8_t stickProgress=0;         // Joystick plot: hold-still progress, percent.
  uint8_t stickBand=0;             // Joystick plot: centered-target radius, pixels.
  uint8_t stickFlags=0;            // kStick* flags.
  uint8_t stickPulse=0;            // Ready glow phase; a new value redraws.
  uint8_t chargeLimit=0;           // Charge-limit marker on the battery icon; 0 or 100 hides it.
  uint8_t power=0;                 // kPower* artwork drawn with this page's text.
  uint8_t saverLevel=0;            // Power saver percentage for the gauge tick; 0 hides it.
  uint8_t powerFlags=0;            // kPower* flags for the status chip, sweep and battery icon.
  int16_t chargeRate=-32768;       // Gauge rate, 0.1 %/hr; -32768 unknown.
  bool headphones=false;           // Sound preview marker: headphones, else speaker.
  uint8_t art=0;                   // Nonzero: the page shows the sound editor's art (setArt).
  uint32_t powerSince=0;           // millis() when a power card or shutdown began.
  Tween reveal{0,0,kFull,kFull};  // Quick-menu hexagon: 0 on Performance's ring, kFull seated, kPressed held.
  uint8_t sketch=0;                // kSketch* artwork drawn with this page's text.
  uint8_t sketchRollCount=0;       // Notes in sketchRoll.
  int16_t sketchPlayhead=-1;       // Roll position 0-255 while playing (tape: where a keep starts), -1 none.
  uint16_t sketchSoundColor=0;     // Engine colour for the sound name.
  uint8_t sketchCountdown=0;       // Kept card time left, 0-255.
  uint8_t sketchFlags=0;           // kSketchSounding.
  uint32_t sketchSince=0;          // millis() when the card opened (bracket and roll reveal).
  uint8_t sketchRoll[32][4]={};    // x0, x1, y (0 low), level; all 0-255.
  // A resting page's static content (see rest()): restHide lines fade out as
  // the panel dims, restDim lines fade to half, then out after kTapeOnlyMs.
  // kRestStatus in restHide takes the status icons too.
  uint16_t restHide=0,restDim=0;
  // A turn mark at a row's right, before any marker: how the board would turn
  // for that row's layout (kTurn*), 0 none.
  uint8_t turn[kRows]={};
  // Nonzero: the whole screen shows how to turn the board (kTurn*), from turnSince.
  // turnFrom is how it is held now: quarter turns clockwise.
  uint8_t turnCard=0,turnFrom=0;
  // Nonzero: the page draws where the status icons sit, so they are left out
  // (Performance while the played notes show).
  uint8_t noStatus=0;
  uint8_t alert=0;                 // Nonzero: an error pop-up (Alerts::Code).
  uint32_t turnSince=0;
  uint8_t icon[kRows]={};          // kIcon* before a row's label, in the label's colour; 0 none.
  uint8_t ring=0;                  // Nonzero: Performance's ring (setRing) and its tape beside it.
  uint8_t keepHint=0;              // The footer's value is the Sketchbook's: a notebook before it, in paper.
  uint8_t spare[2]={};
};
// Scenes are compared bytewise at frame boundaries; keep the layout padding-free.
static_assert(sizeof(Scene)==716&&sizeof(Tween)==12,"Scene layout has padding");
// Turn marks: a quarter turn clockwise, a half turn, a quarter turn anticlockwise.
constexpr uint8_t kTurnClockwise=1,kTurnAround=2,kTurnAnticlockwise=3;
// The turn card, drawn the way the board is held now: it fades in, a picture
// of the board turns the way to turn it under a growing arrow, holds, and
// fades to black. Then the screen and stick turn and the page fades in.
void setTurnKeys(const uint16_t* colors); // Each of the 133 keys' light, RGB565, 0 dark; read as the card draws.
constexpr uint32_t kTurnFadeInMs=120,kTurnStartMs=300,kTurnSpinMs=650,kTurnHoldUntilMs=1250,kTurnCardMs=1500;
// Sketchbook artwork. The card draws its own name, roll, sound and hint lines
// (2-3 name, 9 sound/duration, 10 hint); list and idea pages draw the roll above
// the sound line (4 list, 5 idea), whose value is the tuning in amber.
constexpr uint8_t kSketchCard=1,kSketchNotice=2,kSketchList=3,kSketchIdea=4;
// Row icons: the quick menu's own for a sound, a layout and a tuning, its
// hexagon for the menu, and the Sketchbook's notebook.
constexpr uint8_t kIconSound=1,kIconLayout=2,kIconTuning=3,kIconMenu=5,kIconSketchbook=6;
// Performance's recorder, right of the ring: line 6 is the Recording row, and
// the tape below it scrolls the last 20 s over the phrase's length (its value). Its notes are too many to
// copy with every Scene: sketchRollCount says how many, and setTape() names the
// caller's array, which a frame copies when it latches the scene. A tape note's
// level is velocity/2 in its low six bits plus the flags below (as SketchbookCore's).
constexpr uint8_t kSketchTape=5,kSketchSounding=1,kTapePhrase=0x80,kTapeSounding=0x40;
constexpr int kTapeLeft=60,kTapeRight=127,kTapeTop=74,kTapeBase=107;
void setTape(const SketchbookCore::RollNote* notes); // Kept current with each Scene; up to kTapeNotes.
// Performance's ring: a hexagon whose one turn, clockwise from the top, is the
// tuning's octave (or whatever it repeats at) from middle C. Dots mark the
// tuning's steps in their key lights' colours, and the notes held now light up
// and join into the chord's shape. Holding the stick grows it into the quick
// menu's hexagon. Places are 0 to kRingTurn-1; notes are in order of place.
// Two notes purely in tune are joined by a white line, and with none held the
// key and scale stand in the middle.
struct Ring {
  static constexpr unsigned kSteps=72,kNotes=16,kTurn=1536;
  struct Dot { uint16_t place,color; };
  uint8_t steps=0,notes=0,key=0xff,cycle=1; // key: the step the scale starts on, again every cycle steps.
  Dot step[kSteps]={},note[kNotes]={};
  uint16_t pure[kNotes]={};       // For each note, a bit for every later one it is in tune with.
  uint16_t split=0;               // The label's rows before this are the key's.
  RingLabel::Label label={};      // Centred on the ring.
};
static_assert(sizeof(Ring)==6+sizeof(Ring::Dot)*(Ring::kSteps+Ring::kNotes)+2*Ring::kNotes+sizeof(RingLabel::Label),"The ring is compared bytewise");
void setRing(const Ring* ring); // Kept current with each Scene whose ring is set.
constexpr int kRingX=27,kRingY=88,kRingR=28,kMenuR=54; // At rest, and the menu's radius about (64,64).
// The reveal's stages, in its own units (0 to kFull): the page clears, then the
// ring grows, then the menu's names light. No two texts are ever lit together.
constexpr int kClearFrom=40,kClearTo=330,kGrowFrom=240,kNamesFrom=740;
static_assert(kClearTo<kNamesFrom,"The page clears before the menu's names light");
// Sound editor art: a small display list drawn over a page's rows. The editor
// fills it while it formats the Scene (scene.art set). A frame latches both
// together and redraws only the rows of the items that changed. Pixels, with
// the page's slide applied by the renderer.
struct Art {
  static constexpr unsigned kTraces=10,kBoxes=56,kLabels=24,kGlyphs=6,kLines=6,kPoints=640;
  // One y per x from x0, joined into a line. A nonzero fill colours each
  // column from the line to base, either side. top and bottom bound the rows it covers.
  struct Trace { uint8_t x0,count,top,bottom; uint16_t first,color,fill; uint8_t base,spare; };
  // Fill and Frame are rectangles; Dotted is a one-pixel line of every other
  // pixel along the longer side; Disc is centred on x,y with radius w. Under
  // draws a box before the traces instead of after them.
  enum : uint8_t { Fill, Frame, Dotted, Disc, Under=0x80 };
  struct Box { uint8_t x,y,w,h; uint16_t color; uint8_t style,spare; };
  enum : uint8_t { Bold=1, Big=2 };
  struct Label { uint8_t x,y; uint16_t color; uint8_t flags; char text[11]; };
  struct Glyph { uint8_t x,y; uint16_t color; uint8_t rows[8]; }; // 8x8, most significant bit left.
  struct Line { uint8_t x0,y0,x1,y1; uint16_t color; };
  uint8_t traces=0,boxes=0,labels=0,glyphs=0,lines=0,spare[3]={};
  Trace trace[kTraces]; Box box[kBoxes]; Label label[kLabels]; Glyph glyph[kGlyphs]; Line line[kLines]; uint8_t ys[kPoints];
};
static_assert(sizeof(Art::Trace)==12&&sizeof(Art::Box)==8&&sizeof(Art::Label)==16&&sizeof(Art::Glyph)==12&&sizeof(Art::Line)==6,"Art items are compared bytewise");
void setArt(const Art* art); // Kept current with each Scene whose art is set.
constexpr uint32_t kSketchOpenMs=280,kSketchRevealMs=600;
// Power artwork. The gauge sits between the Power page's settings and its rate
// rows (lines 8-9); cards keep their text on lines 5-9 below a battery glyph.
constexpr uint8_t kPowerGauge=1,kPowerWarning=2,kPowerSaver=3,kPowerShutdown=4,kPowerOff=5,kPowerHold=6,kPowerDrain=7;
constexpr uint8_t kPowerCharging=1,kPowerHeld=2,kPowerSaving=4,kPowerBattery=8;
// kPowerOff after a completed button hold: the collapse starts at once.
constexpr uint8_t kPowerLocked=16;
// The battery lost charge on USB and charging is stopped: every page marks the battery icon.
constexpr uint8_t kPowerDraining=32;
// No battery is fitted: every page crosses out the battery icon.
constexpr uint8_t kPowerAbsent=64;
// Card and shutdown timing from powerSince, milliseconds.
constexpr uint32_t kPowerLockMs=280,kPowerLedFadeMs=1500;
// Power-button hold: the ring fills and brackets close over this, ending at the
// moment the hold locks in and the collapse begins.
constexpr uint32_t kPowerHoldMs=1800;
constexpr uint32_t kOffCaptionMs=250,kCollapseAtMs=2500,kCollapseLineMs=2800,kCollapseDotMs=3150,kCollapseEndMs=3650;
// Joystick plot geometry and stickStep values: guided steps, then done and the boot check.
constexpr int kStickX=64,kStickY=72,kStickRadius=28;
constexpr uint8_t kStickCenterStep=0,kStickRimStep=1,kStickTestStep=2,kStickDoneStep=3,kStickCheckStep=4;
constexpr uint8_t kStickCursor=1,kStickReady=2,kStickSaved=4;
struct Status { uint32_t frames=0,retries=0,strips=0; bool ready=false,fault=false,blanked=false; uint8_t contrast=255; };
Status status();
enum class PowerSample : uint8_t { Normal, Off, Black, Sparse, Quarter, Full, Refresh };
void setPowerSample(PowerSample mode, uint8_t contrast);
PowerSample powerSample();
bool powerSampleReady();
void activity(); // Keeps the panel lit: a joystick action, or something worth watching.
// The Performance page stays lit while notes play, so it dims instead once the
// stick has been left alone: touched() marks a stick action that is not
// playing (on Performance, only a click), and rest(true)
// says the page showing is one to dim. Over the hardware dim, the page's
// static content leaves (Scene::restHide, restDim), and after kTapeOnlyMs of
// resting only what moves stays lit.
constexpr uint16_t kRestStatus=uint16_t(1u<<kRows);
constexpr uint32_t kTapeOnlyMs=120000;
void touched();
void rest(bool dimmable);
// How long without activity before the panel turns off. The sound editor keeps
// it on longer, resting dimmed, so a sound can be played between edits.
constexpr uint32_t kSleepMs=30000,kEditorSleepMs=60000;
void sleepAfter(uint32_t ms);
void begin();
void service(const Scene& scene);
// Turns the picture to orientation `quarters` (0-3, kRemap), between frames:
// the panel goes dark, redraws turned and fades back in. Before the first
// frame it only sets the panel's starting orientation.
void orient(uint8_t quarters);
uint8_t orientation(); // The orientation on the panel now.
// While a strip is in flight, `at` (micros) is when its DMA and SPI drain, so
// the next visit completes it instead of finding it a few bytes short.
bool transferDue(uint32_t now,uint32_t& at);
uint32_t spiHz(); // Achieved OLED SPI clock after begin().
}

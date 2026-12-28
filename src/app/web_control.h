#pragma once
#include <Arduino.h>
#include "activity.h"
namespace WebControl {
bool synthEditorAttached();
void begin();
void service();
void stop();
bool restoreContent();
bool startupContentPending();
void restorePerformanceSettings();
uint16_t work(); // Activity bits for a Sync session, transfer, queued save and content loading.
unsigned currentContentIndex(unsigned category);
unsigned previewContentIndex(unsigned category);
// Saved name of the audible layout (1), tuning (2) or scale (3); "" while it is unsaved.
const char* activeContentName(unsigned category);
unsigned contentCount(unsigned category);
void browseContent(unsigned category,int folder=-1,unsigned row=0);
unsigned contentBrowseLoaded();
unsigned contentBrowseFirst();
int contentBrowseFolder();
unsigned contentBrowseCount();
const char* contentBrowseName(unsigned row);
// Device rotation of a Layout list row, or of the layout a Tuning list row would
// open with (quarter turns), -1 while unknown.
int contentBrowseTurn(unsigned row);
// The chosen layout's device rotation, -1 before content first applies. It
// changes when a layout is chosen (here, from Sync or by a Sketchbook recall),
// never while the list previews one.
int layoutTurn();
bool contentBrowseReady();
bool contentBrowseFailed();
unsigned contentBrowseOrdinal(unsigned row);
unsigned contentBrowseRow(unsigned ordinal);
bool contentBrowseIsFolder(unsigned row);
int contentFolderFor(unsigned category,unsigned ordinal);
const char* contentName(unsigned category,unsigned ordinal);
bool selectContent(unsigned category,unsigned ordinal);
// Browsing uses the same atomic RAM map publication, with cancellable work.
bool previewContent(unsigned category,unsigned ordinal);
void pauseContentPreview(bool paused);
void cancelContentPreview();
void endContentPreview();
bool saveSettings();
// Preferences, arpeggiator and content as on a new board, then saved. Keys must
// be released. DeviceMenu::restoreDefaults() applies what the menu owns.
bool restoreDefaults();
// Sketchbook: the audible tuning/layout/scale and its recall. Recall loads
// the content by ID with its key, colour mode, lock and transposition; it writes nothing itself.
struct Setup { uint8_t tuning[16]={},layout[16]={},scale[16]={};uint16_t key=0;uint8_t color=0;bool lock=false;int16_t transpose=0;char tuningName[20]={}; };
bool activeSetup(Setup& out);
bool recallSetup(const Setup& setup);
// Previews a whole setup over the selection, which endContentPreview() brings
// back. 1 started (or nothing to load), 0 busy, -1 tuning, layout or scale missing.
int previewSetup(const Setup& setup);
bool contentApplying();      // Content is being read or resolved.
const char* contentKeyLabel();
// The note display: a degree's name in the tuning that is playing, and whether
// that tuning has twelve equal steps, where chords have their usual names.
void contentDegreeLabel(unsigned degree,char* out,unsigned size);
bool contentTwelveEqual();
unsigned contentKeyDegree();
bool contentScaleLock();
bool toggleContentScaleLock();
bool adjustContentScale(int delta,bool lockRow);
int contentTranspose();                 // Tuning steps.
int contentMaxTranspose();              // How far it goes either way in this tuning.
bool adjustContentTranspose(int delta); // Tuning steps; stops at the ends of its range.
unsigned contentDivisions();            // Tuning steps to the octave, or whatever the tuning repeats at.
// Performance's ring: where a pitch (Q8.24 MIDI) falls in the tuning's octave,
// 0 to 1535 clockwise from middle C, and a step's place and light colour
// (RGB565, dim where the scale leaves the step out).
uint16_t contentRingPlace(int32_t pitch);
unsigned contentRingSteps();
void contentRingStep(unsigned degree,uint16_t& place,uint16_t& color);
unsigned contentColorMode();
const char* contentColorModeName();
bool adjustContentColorMode(int delta);
// The audible tuning's ratios for Dynamic JI (a JiRatios choice), remembered
// with that tuning. False when it has no such choice.
bool chooseRatios(uint8_t choice);
const char* contentOperationStatus();
int contentLoadProgress(); // -1 idle, otherwise 0..99; presentation never blocks work.
void printStatus(Stream& out);
}  // namespace WebControl

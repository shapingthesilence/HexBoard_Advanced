#pragma once
#include <stdint.h>
#include "hex_choice.h"

// Pure core-0 navigation state: no display, transport, allocation or persistence.
namespace MenuNavigation {
// Clockwise from the top; retain stable content/category IDs.
constexpr uint8_t kQuickCategories[]={0,2,1,3,5,4};
enum class Page : uint8_t { Performance, Quick, Content, Settings, Diagnostics, Lights, Midi, Expression, Arpeggiator, Calibration, JoystickCalibration, Pedal, Synth, Presets, SavePreset, ConfirmPreset, Metronome, PresetEngines, PresetFolders, ContentFolders, SamplerInstruments, SamplerFolders, PresetFavorites, PresetLibrary, PresetAll, PresetLibraryFolder, StickCheck, Power, Sketchbook, SketchIdea, SoundEdit, DynamicJi, RetuneMotion, PurityMotion, Glide, RestoreDefaults, Profiles, ProfileSlot, Stick, StickTry, MidiIn, CalibrateKeys, NewSound };
constexpr unsigned kPages=unsigned(Page::NewSound)+1;
// What a right flick does on a row: run it, flip it, or open its value to
// change. The settings pages are a table (menu_rows.h), which supplies these;
// tableRows is 0 for the lists and screens that are not in it.
enum class Kind : uint8_t { Action, Switch, Value };
unsigned tableRows(Page page);
Kind tableKind(Page page,unsigned row);
// Sketchbook idea page rows.
namespace IdeaRow {
enum : uint8_t { Play, Loop, Sound, Recall, Delete, Count };
}
// Rows above the Scale list's items.
namespace ScaleRow {
enum : uint8_t { Transpose, Key, Lock, Count };
}
constexpr bool presetSubpage(Page p){return p==Page::PresetFavorites||p==Page::PresetAll||p==Page::PresetLibraryFolder;}
// Keep: a double-click on Performance (Sketchbook). Click: a tap in the sound
// editor, which reads the stick itself.
enum class Action : uint8_t { None, Select, Toggle, Increase, Decrease, Back, Keep, Click };
struct Input { int16_t x=0,y=0; bool pressed=false,valid=false; };
class State {
 public:
  Page page=Page::Performance,parent=Page::Quick;
  uint8_t category=0;uint16_t row=0,contentRows=1;
  int8_t sector=-1;
  uint8_t deadzone=15;
  bool editing=false;
  // The Sketchbook Kept card is over this page: fresh flicks drive it.
  bool card=false;
  // A list where a double-click keeps too (the player's sound browser).
  bool keeps=false;
  // Page change made by the last update(): +1 deeper, -1 back, 0 none or hold toggle.
  int8_t move=0;
  // holdMs is the player's (Setup > Stick > Hold time). A click is shorter than
  // kClickMs, and than a short hold by 50 ms, so a hold abandoned part-way is not one.
  static constexpr uint32_t kHoldMs=500,kClickMs=300,kDoubleClickMs=400;
  uint16_t holdMs=kHoldMs;
  uint32_t clickMs() const{return holdMs<kClickMs+50?holdMs-50:kClickMs;}
  // Quick-menu choices need half travel. At 10 ms input the spring return and
  // its overshoot cross the inner ring in a sample or two, in any direction.
  static constexpr int32_t kQuickSelectRadius=HexChoice::kRadius;
  bool holding() const{return held_;}       // Button held since holdStart(); holdMs toggles the menu.
  uint32_t holdStart() const{return pressedAt_;}
  static unsigned rowCount(Page page){
    if(const unsigned rows=tableRows(page))return rows;
    switch(page){case Page::PresetEngines:return 4;case Page::PresetFolders:case Page::Presets:case Page::SavePreset:return 32;case Page::SketchIdea:return IdeaRow::Count;default:return 1;}
  }
  static Kind kind(Page p,unsigned row,unsigned category=0){
    // Tuning lists start with the Dynamic JI switch; Scale lists with Transpose, Key and Scale Lock.
    if(p==Page::Content||p==Page::ContentFolders)return category==2&&row==0?Kind::Switch:category==3&&row<ScaleRow::Count?(row==ScaleRow::Lock?Kind::Switch:Kind::Value):Kind::Action;
    if(p==Page::SketchIdea)return row==IdeaRow::Loop?Kind::Switch:Kind::Action;
    return tableKind(p,row);
  }
  void wake(){editing=false;armed_=false;buttonReady_=false;held_=false;direction_=0;sector=-1;clickAt_=0;hex_.reset();}
  void requireCenter(){armed_=false;direction_=0;hex_.reset();}
  // Back to a page, on the row it was left on. Every way back comes through
  // here, so no page has to remember its own; a list that has since shrunk
  // clamps the row as it counts itself.
  void returnTo(Page to){
    page=to;row=rows_[unsigned(to)];
    if(const unsigned rows=tableRows(to))if(row>=rows)row=uint16_t(rows-1);
    editing=false;sector=-1;requireCenter();
  }
  // The first of the rows on screen, when a page shows so many at once: each
  // page keeps its scroll too, so going back shows the rows that were there.
  unsigned firstVisible(unsigned shown){
    auto& first=tops_[unsigned(page)];
    if(row<first)first=row;else if(row>=first+shown)first=uint16_t(row-(shown-1));
    return first;
  }
  bool centred() const{return armed_;}       // Back at centre since the page was entered.
  // How long the stick has been held one way.
  uint32_t heldFor(uint32_t now) const{return direction_?now-directionAt_:0;}
  Action update(Input in,uint32_t now) {
    move=0;rows_[unsigned(page)]=row;
    if(!in.valid) { armed_=false;buttonReady_=false;held_=false;direction_=0;sector=-1;return Action::None; }
    const int32_t r=int32_t(in.x)*in.x+int32_t(in.y)*in.y;
    const int32_t dead=2048*deadzone/100;
    const bool centered=r<dead*dead;
    // A tap is a quick press and release; a click is a tap with the stick centred.
    const bool tap=held_&&!in.pressed&&now-pressedAt_<clickMs(),click=tap&&centered;
    if(!in.pressed) { buttonReady_=true;held_=false; }
    if(in.pressed&&buttonReady_&&!held_) {held_=true;pressedAt_=now;}
    if(held_&&in.pressed&&now-pressedAt_>=holdMs) {
      // The same everywhere, the sound editor included: out to Performance, then the quick menu.
      move=page==Page::Performance||page==Page::Quick?0:-1;
      page=page==Page::Performance?Page::Quick:Page::Performance;
      row=0;editing=false;sector=-1;armed_=false;buttonReady_=false;held_=false;direction_=0;clickAt_=0;hex_.reset();
      return Action::None;
    }
    // Keep: a double tap on Performance, wherever the stick is (it may be
    // bending), or in a list that keeps. A single tap means nothing there.
    if((page==Page::Performance||keeps)&&tap){
      if(clickAt_&&now-clickAt_<=kDoubleClickMs){clickAt_=0;cardCenter_=!centered;return Action::Keep;}
      clickAt_=now|1;return Action::None;
    }
    if(!armed_) {if(centered&&!in.pressed)armed_=true;return Action::None;}
    if(page==Page::SketchIdea&&click)return Action::Click;
    // The sound editor reads the stick itself, and trying the stick plays it:
    // only their clicks come from here.
    if(page==Page::SoundEdit||page==Page::StickTry){direction_=0;return tap?Action::Click:Action::None;}
    if(page==Page::Performance||(keeps&&card)){
      if(!card){direction_=0;return Action::None;}
      // A card opened mid-bend waits for the stick to centre before taking flicks.
      if(cardCenter_){if(!centered){direction_=0;return Action::None;}cardCenter_=false;}
      int8_t dir=0;
      if(!centered)dir=(in.x>0?in.x:-in.x)>(in.y>0?in.y:-in.y)?(in.x>0?2:-2):(in.y>0?1:-1);
      if(!dir||dir==direction_){direction_=dir;return Action::None;}
      direction_=dir;
      return dir==-2?Action::Back:dir==2?Action::Select:dir<0?Action::Increase:Action::Decrease;
    }
    if(page==Page::Quick) {
      // The hexagon's centre: a click opens the Sketchbook.
      if(click&&sector<0){move=1;page=Page::Sketchbook;parent=Page::Quick;row=0;requireCenter();return Action::None;}
      // The direction is low-passed: a brief excursion toward a neighbour cannot change the choice.
      hex_.update(in.x,in.y,now);
      if(centered) {
        if(sector>=0) {move=1;category=kQuickCategories[sector];page=category==0?Page::Synth:category==5?Page::Settings:category==4?Page::Lights:Page::ContentFolders;parent=Page::Quick;row=0;sector=-1;}
      } else if(r>=kQuickSelectRadius*kQuickSelectRadius)sector=hex_.sector();
      return Action::None;
    }
    int8_t dir=0;
    if(!centered)dir=(in.x>0?in.x:-in.x)>(in.y>0?in.y:-in.y)?(in.x>0?2:-2):(in.y>0?1:-1);
    if(!dir){direction_=0;return Action::None;}
    if(dir==direction_) {
      if((dir==2||dir==-2)||int32_t(now-nextRepeat_)<0)return Action::None;
      nextRepeat_=now+(now-directionAt_>=900?45:100);
    }else {direction_=dir;directionAt_=now;nextRepeat_=now+250;}
    if(page==Page::Calibration){
      if(dir==-2)return Action::Back;
      if(dir==2)return Action::Select;
      return dir<0?Action::Increase:Action::Decrease;
    }
    if(editing){
      if(dir==-2){editing=false;return Action::None;}
      if(dir==-1)return Action::Increase;
      if(dir==1)return Action::Decrease;
      return Action::None;
    }
    if(dir==-2) {
      move=-1;
      returnTo(page==Page::ProfileSlot?Page::Profiles:(page==Page::Profiles||page==Page::Stick||page==Page::CalibrateKeys)?Page::Settings:page==Page::MidiIn?Page::Midi:page==Page::RetuneMotion||page==Page::PurityMotion?Page::DynamicJi:page==Page::SketchIdea?Page::Sketchbook:page==Page::Sketchbook?(parent==Page::Performance?Page::Performance:Page::Quick):page==Page::PresetLibrary?Page::Synth:presetSubpage(page)?Page::PresetLibrary:page==Page::Synth?Page::Quick:page==Page::ConfirmPreset?Page::SavePreset:(page==Page::Presets||page==Page::SavePreset)?Page::PresetFolders:page==Page::SamplerInstruments?Page::SamplerFolders:(page==Page::PresetFolders||page==Page::SamplerFolders)?Page::PresetEngines:(page==Page::PresetEngines||page==Page::Metronome)?Page::Synth:page==Page::Content?Page::ContentFolders:(page==Page::Settings||page==Page::ContentFolders)?Page::Quick:parent);
    } else if(dir==2){const Kind k=kind(page,row,category);if(k==Kind::Switch)return Action::Toggle;if(k==Kind::Value){editing=true;return Action::None;}return Action::Select;}
    else {const unsigned count=(page==Page::Content||page==Page::ContentFolders||page==Page::SamplerInstruments||page==Page::SamplerFolders||page==Page::PresetFolders||page==Page::Presets||page==Page::SavePreset||presetSubpage(page)||page==Page::PresetLibrary||page==Page::Sketchbook)?contentRows:rowCount(page);if(dir>0){if(row+1<count)++row;}else if(row)--row;}
    return Action::None;
  }
 private:
  bool armed_=false,buttonReady_=false,held_=false;
  int8_t direction_=0;
  uint32_t pressedAt_=0,directionAt_=0,nextRepeat_=0,clickAt_=0;
  bool cardCenter_=false;
  uint16_t rows_[kPages]={},tops_[kPages]={}; // Each page's row when last seen, and its first on screen.
  HexChoice::Filter hex_;
};
}

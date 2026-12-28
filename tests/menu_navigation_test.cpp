#include <cassert>
#include <initializer_list>
#include "../src/app/menu_navigation.h"
using namespace MenuNavigation;
// A table of pages in the menu's shape (the real one is menu_rows.h): eleven
// Settings rows with one switch and one value, a MIDI switch over an action,
// and a Metronome switch over values. Every other page in it is plain actions.
constexpr unsigned kSettings=11,kSwitch=4,kValue=5;
namespace MenuNavigation {
unsigned tableRows(Page p){return p==Page::Settings?kSettings:p==Page::Midi?2:p==Page::Metronome?4:p==Page::Synth||p==Page::Power||p==Page::Lights||p==Page::DynamicJi?3:0;}
Kind tableKind(Page p,unsigned row){
  if(p==Page::Settings)return row==kSwitch?Kind::Switch:row==kValue?Kind::Value:Kind::Action;
  if(p==Page::Midi)return row?Kind::Action:Kind::Switch;
  if(p==Page::Metronome)return row?Kind::Value:Kind::Switch;
  return Kind::Action;
}
}
int main(){
  {State samples;samples.page=Page::PresetEngines;assert(State::rowCount(samples.page)==4);samples.row=2;samples.update({0,0,false,true},0);assert(samples.update({1800,0,false,true},1)==Action::Select);
   samples.page=Page::SamplerInstruments;samples.contentRows=33;samples.row=32;samples.requireCenter();samples.update({0,0,false,true},2);samples.update({0,1800,false,true},3);assert(samples.row==32);samples.update({0,0,false,true},4);samples.update({-1800,0,false,true},5);assert(samples.page==Page::SamplerFolders);samples.update({0,0,false,true},6);samples.update({0,0,false,true},7);samples.update({-1800,0,false,true},8);assert(samples.page==Page::PresetEngines);}

  {State hub;hub.page=Page::Quick;hub.update({0,0,false,true},0);hub.update({0,-1800,false,true},1);hub.update({0,0,false,true},2);assert(hub.page==Page::Synth);
   hub.update({0,0,false,true},3);assert(hub.update({1800,0,false,true},4)==Action::Select&&!hub.editing);
   hub.page=Page::Metronome;hub.row=0;hub.requireCenter();hub.update({0,0,false,true},5);assert(hub.update({1800,0,false,true},6)==Action::Toggle);
   hub.requireCenter();hub.update({0,0,false,true},7);hub.update({-1800,0,false,true},8);assert(hub.page==Page::Synth);
  }

  State s;uint32_t t=0;
  auto send=[&](int x,int y,bool button=false,bool valid=true,uint32_t dt=1){t+=dt;return s.update({int16_t(x),int16_t(y),button,valid},t);};
  send(0,0);send(0,0,true);send(0,0,true,true,499);assert(s.page==Page::Performance);
  send(0,0,true);assert(s.page==Page::Quick);
  send(0,0,true,true,1000);assert(s.page==Page::Quick); // One transition per hold.
  send(0,0);send(-1700,900);assert(s.sector==4);
  send(0,0);assert(s.page==Page::Settings&&s.row==0);
  s.row=kValue;
  assert(send(1800,0)==Action::None&&s.editing);assert(send(1800,0,true,true,900)==Action::None);
  send(0,0);assert(send(0,-1800)==Action::Increase);send(0,0);send(-1800,0);assert(!s.editing&&s.page==Page::Settings);
  s.row=0;
  send(0,0);send(0,1800);assert(s.row==1);
  send(0,1800,false,true,249);assert(s.row==1);
  send(0,1800,false,true,1);assert(s.row==2);
  send(0,0,false,false);send(1800,0);assert(s.row==2); // Loss requires center.
  send(0,0);assert(send(1800,0)==Action::Select&&!s.editing);send(0,0); // Pages open; nothing toggles here.
  send(0,0);send(-1800,0);assert(s.page==Page::Quick);
  send(1800,0);assert(s.sector==-1);send(0,0);send(1800,0);assert(s.sector==1);
  send(0,0,false,false);send(0,0);assert(s.page==Page::Quick); // No stale release commit.
  send(0,0,true);send(0,0,true,true,500);assert(s.page==Page::Performance);
  // The player's hold time, from a quarter of a second to one. A short hold
  // shortens a click with it, so letting go of a hold early is still not a click.
  for(const uint16_t ms:{uint16_t(250),uint16_t(300),uint16_t(500),uint16_t(1000)}){
    State h;h.holdMs=ms;uint32_t at=0;const auto go=[&](bool button,uint32_t dt){at+=dt;return h.update({0,0,button,true},at);};
    go(false,1);go(true,1);go(true,ms-1);assert(h.page==Page::Performance);go(true,1);assert(h.page==Page::Quick);go(false,10);
    assert(h.clickMs()<ms&&h.clickMs()>=200&&h.clickMs()<=300);
    go(true,1);assert(go(false,h.clickMs())==Action::None&&h.page==Page::Quick);
    go(true,1);go(false,h.clickMs()-1);assert(h.page==Page::Sketchbook);
  }
  State scale;scale.page=Page::Content;scale.category=3;scale.contentRows=20;scale.update({0,0,false,true},0);scale.update({1800,0,false,true},1);assert(scale.editing);
  scale.update({0,0,false,true},2);assert(scale.update({0,-1800,false,true},3)==Action::Increase);scale.update({0,0,false,true},4);scale.update({-1800,0,false,true},5);assert(!scale.editing&&scale.row==0);
  // Scale lists start with Transpose, Key and Scale Lock, Tuning lists with Dynamic JI; layouts have neither.
  for(auto list:{Page::Content,Page::ContentFolders})assert(State::kind(list,0,3)==Kind::Value&&State::kind(list,1,3)==Kind::Value&&State::kind(list,2,3)==Kind::Switch&&State::kind(list,3,3)==Kind::Action&&
    State::kind(list,0,2)==Kind::Switch&&State::kind(list,1,2)==Kind::Action&&State::kind(list,0,1)==Kind::Action);
  State binary;binary.page=Page::Midi;binary.update({0,0,false,true},0);
  assert(binary.update({1800,0,false,true},1)==Action::Toggle&&!binary.editing);
  assert(binary.update({1800,0,false,true},1000)==Action::None); // No held-right repeat.
  binary.update({0,0,false,true},1001);assert(binary.update({1800,0,false,true},1002)==Action::Toggle);
  binary.update({0,0,false,true},1003);binary.update({0,1800,false,true},1004);assert(binary.row==1&&!binary.editing);
  State fast;fast.page=Page::Settings;fast.update({0,0,false,true},0);
  fast.update({0,1800,false,true},1);assert(fast.row==1);
  fast.update({0,1800,false,true},250);assert(fast.row==1);
  fast.update({0,1800,false,true},251);assert(fast.row==2);
  fast.update({0,1800,false,true},351);assert(fast.row==3);
  fast.update({0,1800,false,true},901);assert(fast.row==4);
  fast.update({0,1800,false,true},946);assert(fast.row==5);
  State longList;longList.page=Page::Settings;longList.update({0,0,false,true},0);
  for(unsigned n=0;n<kSettings;++n){longList.update({0,1800,false,true},n*2+1);longList.update({0,0,false,true},n*2+2);}
  assert(longList.row==kSettings-1);
  {State power;power.page=Page::Power;power.parent=Page::Settings;power.update({0,0,false,true},0);
   power.update({-1800,0,false,true},1);assert(power.page==Page::Settings);}
  // A motion page returns to Dynamic JI, which returns to the list that opened it.
  for(auto motion:{Page::RetuneMotion,Page::PurityMotion}){State ji;ji.page=motion;ji.parent=Page::Content;ji.update({0,0,false,true},0);ji.update({-1800,0,false,true},1);assert(ji.page==Page::DynamicJi);
   ji.update({0,0,false,true},2);ji.update({-1800,0,false,true},3);assert(ji.page==Page::Content);}
  // Back lands on the row that was left, on every page on the way out; a table
  // that lost rows meanwhile clamps, and the quick menu opens a page at its top.
  {State b;uint32_t at=0;auto go=[&](int x,int y){at+=10;b.update({0,0,false,true},at);at+=10;const auto a=b.update({int16_t(x),int16_t(y),false,true},at);at+=10;b.update({0,0,false,true},at);return a;};
   b.page=Page::Settings;for(unsigned i=0;i<7;++i)go(0,1800);assert(b.row==7&&go(1800,0)==Action::Select);
   b.parent=Page::Settings;b.page=Page::Power;b.row=0;go(0,1800);go(0,1800);assert(b.row==2);
   go(-1800,0);assert(b.page==Page::Settings&&b.row==7&&b.move==0);
   go(-1800,0);assert(b.page==Page::Quick);go(-1774,1024);assert(b.page==Page::Settings&&b.row==0);
   b.page=Page::Synth;b.row=2;go(0,0);b.page=Page::PresetLibrary;b.row=0;b.contentRows=9;go(0,1800);go(0,1800);go(0,1800);assert(b.row==3);
   b.page=Page::PresetLibraryFolder;b.row=0;go(0,1800);go(-1800,0);assert(b.page==Page::PresetLibrary&&b.row==3);go(-1800,0);assert(b.page==Page::Synth&&b.row==2);
   b.row=40;b.update({0,0,false,true},at+1);b.returnTo(Page::Synth);assert(b.row==2);}
  State calibration;calibration.page=Page::Calibration;calibration.update({0,0,false,true},0);
  assert(calibration.update({1800,0,false,true},1)==Action::Select);
  assert(calibration.update({1800,0,false,true},1000)==Action::None);
  calibration.update({0,0,false,true},1001);assert(calibration.update({0,-1800,false,true},1002)==Action::Increase);
  calibration.update({0,0,false,true},1003);assert(calibration.update({0,1800,false,true},1004)==Action::Decrease);
  calibration.update({0,0,false,true},1005);assert(calibration.update({-1800,0,false,true},1006)==Action::Back&&calibration.page==Page::Calibration);
  longList.page=Page::Midi;longList.parent=Page::Settings;longList.row=1;
  longList.update({-1800,0,false,true},30);assert(longList.page==Page::Settings&&longList.row==kSettings-1); // The row it was left on.
  longList.wake();longList.update({1800,0,true,true},31);longList.update({1800,0,true,true},900);
  assert(longList.page==Page::Settings); // Wake press cannot toggle/change a hidden menu.
  State colors;colors.page=Page::Lights;colors.update({0,0,false,true},0);colors.update({-1800,0,false,true},1);assert(colors.page==Page::Quick);
  // Wrap-safe hold timing and a held button during reconnection.
  State w;w.update({0,0,true,true},0xfffffff0);w.update({0,0,true,true},600);assert(w.page==Page::Performance);
  w.update({0,0,false,true},0xfffffff0);w.update({0,0,true,true},0xfffffff1);
  w.update({0,0,true,true},485);assert(w.page==Page::Quick);
  for(int i=0;i<6;++i){State p;p.page=Page::Quick;p.update({0,0,false,true},0);
    const int16_t x[]={0,1774,1774,0,-1774,-1774},y[]={-2048,-1024,1024,2047,1024,-1024};
    p.update({x[i],y[i],false,true},1);assert(p.sector==i);
    p.update({0,0,false,true},2);assert(p.category==kQuickCategories[i]);
    const Page pages[]={Page::Synth,Page::ContentFolders,Page::ContentFolders,Page::ContentFolders,Page::Settings,Page::Lights};
    assert(p.page==pages[i]);}
  // Sketchbook: a double tap keeps, wherever the stick is; slow taps and held
  // presses do not. The quick menu's centre click opens the Sketchbook.
  {State k;uint32_t at=0;auto go=[&](int x,int y,bool b,uint32_t dt){at+=dt;return k.update({int16_t(x),int16_t(y),b,true},at);};
   go(0,0,false,1);go(0,0,true,10);assert(go(0,0,false,80)==Action::None);
   go(0,0,true,100);assert(go(0,0,false,80)==Action::Keep);
   go(0,0,true,600);assert(go(0,0,false,80)==Action::None);go(0,0,true,500);assert(go(0,0,false,80)==Action::None); // Too slow.
   go(0,0,true,100);go(0,0,true,500);assert(k.page==Page::Quick);go(0,0,false,10);assert(k.page==Page::Quick); // A hold is not a click.
   go(0,0,true,100);go(0,0,true,320);assert(go(0,0,false,10)==Action::None&&k.page==Page::Quick); // Nor is an abandoned hold.
   go(0,0,true,100);assert(go(0,0,false,80)==Action::None&&k.page==Page::Sketchbook&&k.parent==Page::Quick&&k.move==1);
   k.contentRows=3;go(0,0,false,10);go(0,1800,false,10);assert(k.row==1);go(0,0,false,10);
   assert(go(1800,0,false,10)==Action::Select);k.page=Page::SketchIdea;k.row=0;k.requireCenter();go(0,0,false,10);
   go(0,1800,false,10);assert(k.row==1);go(0,0,false,10);assert(go(1800,0,false,10)==Action::Toggle); // Loop.
   for(unsigned i=0;i<4;++i){go(0,0,false,10);go(0,1800,false,10);}assert(k.row==MenuNavigation::IdeaRow::Delete); // Clamped at the last row.
   go(0,0,false,10);go(-1800,0,false,10);assert(k.page==Page::Sketchbook);go(0,0,false,10);go(-1800,0,false,10);assert(k.page==Page::Quick);
   // Tapping while bending still keeps; the card then waits for the stick to centre.
   {State m;uint32_t mt=0;auto in=[&](int x,int y,bool b,uint32_t dt){mt+=dt;return m.update({int16_t(x),int16_t(y),b,true},mt);};
    in(0,0,false,1);in(1800,300,true,10);assert(in(1800,300,false,80)==Action::None);
    in(-1800,0,true,100);assert(in(-1800,0,false,80)==Action::Keep&&m.page==Page::Performance);
    m.card=true;assert(in(-1800,0,false,10)==Action::None&&in(1800,0,false,10)==Action::None&&in(0,1800,false,10)==Action::None);
    assert(in(0,0,false,10)==Action::None&&in(0,-1800,false,10)==Action::Increase);
    // In the quick menu the centre still needs a centred click.
    State q;uint32_t qt=0;auto qin=[&](int x,int y,bool b,uint32_t dt){qt+=dt;return q.update({int16_t(x),int16_t(y),b,true},qt);};
    q.page=Page::Quick;qin(0,0,false,1);qin(1800,0,true,10);qin(1800,0,false,80);assert(q.page==Page::Quick);}
   // Card flicks: fresh edges only, and only while the card is up.
   State c;uint32_t ct=0;auto flick=[&](int x,int y){ct+=10;return c.update({int16_t(x),int16_t(y),false,true},ct);};
   flick(0,0);assert(flick(0,-1800)==Action::None);c.card=true;flick(0,0);
   assert(flick(0,-1800)==Action::Increase&&flick(0,-1800)==Action::None);flick(0,0);assert(flick(0,1800)==Action::Decrease);flick(0,0);
   assert(flick(-1800,0)==Action::Back);flick(0,0);assert(flick(1800,0)==Action::Select&&c.page==Page::Performance);
   // Back from a Sketchbook opened by the card returns to Performance.
   c.page=Page::Sketchbook;c.parent=Page::Performance;c.requireCenter();flick(0,0);flick(-1800,0);assert(c.page==Page::Performance);}
  // The player's sound list keeps too: a single tap means nothing, a double tap
  // keeps, and the card over the list takes flicks in place of the rows.
  {State l;uint32_t lt=0;auto go=[&](int x,int y,bool b,uint32_t dt){lt+=dt;return l.update({int16_t(x),int16_t(y),b,true},lt);};
   l.page=Page::PresetAll;l.contentRows=5;l.row=2;go(0,0,false,1);
   go(0,0,true,10);assert(go(0,0,false,80)==Action::None&&l.page==Page::PresetAll);
   go(0,0,true,100);assert(go(0,0,false,80)==Action::None); // Not a list that keeps.
   l.keeps=true;go(0,0,false,500);
   go(0,0,true,10);assert(go(0,0,false,80)==Action::None);
   go(0,0,true,100);assert(go(0,0,false,80)==Action::Keep&&l.page==Page::PresetAll&&l.row==2);
   l.card=true;go(0,0,false,10);
   assert(go(0,1800,false,10)==Action::Decrease&&l.row==2);go(0,0,false,10);
   assert(go(-1800,0,false,10)==Action::Back&&l.page==Page::PresetAll);go(0,0,false,10);
   l.card=false;assert(go(0,1800,false,10)==Action::None&&l.row==3);go(0,0,false,10);
   assert(go(-1800,0,false,10)==Action::None&&l.page==Page::PresetLibrary);}
  {
    // The sound editor reads the stick itself: navigation hands it clicks and
    // keeps the hold, which leaves the editor the way it leaves any page.
    State e;uint32_t t=0;auto go=[&](int x,int y,bool b,uint32_t dt){t+=dt;return e.update({int16_t(x),int16_t(y),b,true},t);};
    e.page=Page::SoundEdit;e.requireCenter();
    assert(!e.centred()&&go(1800,0,false,10)==Action::None&&!e.centred()); // The flick that opened it is not read.
    go(0,0,false,10);assert(e.centred());
    assert(go(1800,0,false,10)==Action::None&&go(-1800,0,false,10)==Action::None&&go(0,1800,false,10)==Action::None&&e.page==Page::SoundEdit&&e.row==0);
    go(0,0,true,10);assert(go(0,0,false,80)==Action::Click);
    go(1500,900,true,10);assert(go(1500,900,false,80)==Action::Click); // The stick may be out: a pad lets go with a click.
    go(0,0,true,10);go(0,0,true,320);assert(go(0,0,false,10)==Action::None); // Too slow for a click.
    go(0,0,true,10);go(0,0,true,500);assert(e.page==Page::Performance&&e.move==-1);go(0,0,false,10);
    // From Performance the next hold opens the quick menu, never the editor again.
    go(0,0,true,10);go(0,0,true,500);assert(e.page==Page::Quick&&e.move==0);
  }
  // Only half travel picks a quick sector; the release path keeps it.
  {State q;q.page=Page::Quick;q.update({0,0,false,true},0);
   q.update({0,-700,false,true},1);assert(q.sector==-1);q.update({0,0,false,true},2);assert(q.page==Page::Quick);
   q.update({0,-1800,false,true},3);assert(q.sector==0);
   q.update({600,-500,false,true},4);q.update({-400,700,false,true},5);assert(q.sector==0); // Return and overshoot.
   q.update({0,0,false,true},6);assert(q.page==Page::Synth);
   // Sliding along the rim still changes it, once the new direction is held (10 ms input).
   State rim;rim.page=Page::Quick;rim.update({0,0,false,true},0);
   rim.update({0,-1800,false,true},10);for(uint32_t t=20;t<=160;t+=10)rim.update({1600,-900,false,true},t);assert(rim.sector==1);
   rim.update({-300,400,false,true},170);rim.update({0,0,false,true},180);assert(rim.category==kQuickCategories[1]);
   // The direction is low-passed: a brief excursion toward a neighbour does not change the choice.
   State blip;blip.page=Page::Quick;blip.update({0,0,false,true},0);
   for(uint32_t t=10;t<=150;t+=10)blip.update({0,-1800,false,true},t);
   for(uint32_t t=160;t<=190;t+=10)blip.update({1600,-900,false,true},t);assert(blip.sector==0);
   blip.update({0,0,false,true},200);assert(blip.page==Page::Synth);
   // Two arrow keys (up and right, between Synth and Tuning) let go 30 ms apart still choose Tuning.
   State keys;keys.page=Page::Quick;keys.update({0,0,false,true},0);
   for(uint32_t t=10;t<=200;t+=10)keys.update({1900,-1900,false,true},t);assert(keys.sector==1);
   for(uint32_t t=210;t<=230;t+=10)keys.update({0,-1900,false,true},t);
   keys.update({0,0,false,true},240);assert(keys.category==kQuickCategories[1]);}
}

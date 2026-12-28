#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "sound_editor_fake.h"
#include "../src/app/menu_where.h"

// The on-board sound editor on a SkyBow sound, with main's validation and DSP
// admission: its six parts in LunaWave's places, every page and row inside the
// display's limits, the exciter list and the pad's connections, the parts that
// switch on and off, connections wherever the sound keeps them, and undo,
// compare, surprise and start fresh.
namespace {
namespace BW=PhysicalWords;namespace PP=PhysicalPitch;namespace PM=PhysicalMatrix;
using SoundEditor::Result;
FakeBow sound;
MenuDisplay::Scene scene;MenuDisplay::Art art;
uint32_t now=1000;
constexpr int kFull=2047;
Result step(int x=0,int y=0,bool click=false){
  SoundEditor::Input in;in.x=int16_t(x);in.y=int16_t(y);in.click=click;in.valid=true;
  now+=10;return SoundEditor::update(sound,in,now);
}
Result rest(unsigned ticks=4){Result r=Result::None;for(unsigned i=0;i<ticks;++i){const Result got=step();if(got!=Result::None)r=got;}return r;}
Result flick(int x,int y,unsigned ticks=3){
  Result r=Result::None;
  for(unsigned i=0;i<ticks;++i){const Result got=step(x,y);if(got!=Result::None&&got!=Result::Changed)r=got;else if(r==Result::None)r=got;}
  const Result after=rest();return r==Result::None?after:r;
}
Result right(){return flick(kFull,0);} Result left(){return flick(-kFull,0);}
Result up(){return flick(0,-kFull);} Result down(){return flick(0,kFull);}
Result click(){const Result r=step(0,0,true);rest();return r;}
void lean(int x,int y,unsigned ms){for(unsigned i=0;i<ms/10;++i)step(x,y);rest();}
// Draw the current page and check it stays inside what the display list holds.
void draw(){
  scene={};art={};SoundEditor::draw(sound,scene,art,now);
  SoundEditor::drawPicture(sound,art);assert(!SoundEditor::pictureDue());
  assert(scene.art==1);
  assert(art.traces<=MenuDisplay::Art::kTraces&&art.boxes<=MenuDisplay::Art::kBoxes&&art.labels<=MenuDisplay::Art::kLabels);
  assert(art.glyphs<=MenuDisplay::Art::kGlyphs&&art.lines<=MenuDisplay::Art::kLines);
  for(unsigned i=0;i<art.traces;++i){
    const auto& t=art.trace[i];
    assert(t.count&&t.first+t.count<=MenuDisplay::Art::kPoints&&t.x0+t.count<=128&&t.top<=t.bottom&&t.bottom<128);
  }
  for(unsigned i=0;i<art.labels;++i)assert(std::strlen(art.label[i].text)<sizeof(art.label[i].text));
  for(unsigned i=0;i<MenuDisplay::kRows;++i)assert(std::strlen(scene.lines[i])<=21&&std::strlen(scene.values[i])<=12);
}
bool page(const char* name){return !std::strcmp(SoundEditor::pageName(),name);}
const char* row(){draw();return scene.selected<0?"":scene.lines[scene.selected];}
const char* shown(){draw();return scene.selected<0?"":scene.values[scene.selected];}
bool on(){draw();return scene.toggleOn>>scene.selected&1;}
const char* footerRight(){return scene.values[MenuDisplay::kFooter];}
// Push toward a part of the hexagon (0 at the top, clockwise) and let go.
void part(unsigned sector){
  static const int x[6]={0,1773,1773,0,-1773,-1773},y[6]={-2047,-1023,1023,2047,1023,-1023};
  assert(page("SkyBow"));for(unsigned i=0;i<4;++i)step(x[sector],y[sector]);rest();
}
void home(){
  for(unsigned i=0;i<12&&!page("SkyBow");++i)left();
  if(!page("SkyBow"))std::printf("Stuck on %s (where %u)\n",SoundEditor::pageName(),unsigned(SoundEditor::where()));
  assert(page("SkyBow"));
}
// The row with this label on the page in view.
void pick(const char* name){
  for(unsigned i=0;i<24;++i)up();
  for(unsigned i=0;i<24;++i){if(!std::strcmp(row(),name))return;down();}
  std::printf("No row %s on %s\n",name,SoundEditor::pageName());assert(false);
}
bool has(const char* name){
  for(unsigned i=0;i<24;++i)up();
  for(unsigned i=0;i<24;++i){if(!std::strcmp(row(),name))return true;const std::string before=row();down();if(before==row())break;}
  return false;
}
unsigned rows(){
  for(unsigned i=0;i<24;++i)up();
  unsigned n=1;
  for(;n<30;++n){const std::string text=row();const int before=scene.selected;down();draw();if(scene.selected==before&&text==scene.lines[scene.selected])break;}
  return n;
}
uint32_t parameter(unsigned id){return sound.strings.parameters[id];}
uint32_t setting(unsigned id){return sound.strings.settings[id];}
void reopen(){SoundEditor::close();sound=FakeBow{};assert(SoundEditor::open(sound,now));rest();}
// One tap up on the held value.
void tap(int y=-kFull){step(0,y);rest();}
int modifiers(){int n=0;for(unsigned i=0;i<PM::kModifiers;++i)n+=sound.matrix.modifier(i)[0]!=0;return n;}
// A matrix with anything in it holds four curves.
void curved(){for(unsigned c=0;c<WavetableSynth::kMatrixCurves;++c)WavetableSynth::presetCurve(c,sound.matrix.words+PM::kCurveBase+c*WavetableSynth::kCurveWords);}
// A settings word holds a depth in fifteen bits: a quarter comes back within a step.
bool quarter(int32_t depth){return depth>=16382&&depth<=16386;}
int curves(){int n=0;for(unsigned i=0;i<PM::kAssignments;++i)n+=sound.matrix.words[i]!=0;return n;}
}
int main(){
  using namespace MusicalSpi;
  reopen();assert(SoundEditor::isOpen()&&page("SkyBow"));draw();
  // The hexagon: SkyBow's six parts, its name, and the string in the middle.
  {
    bool exciter=false,ring=false,name=false,title=false;
    for(unsigned i=0;i<art.labels;++i){
      exciter|=!std::strcmp(art.label[i].text,"Exciter");ring|=!std::strcmp(art.label[i].text,"Ring");
      name|=!std::strcmp(art.label[i].text,"Wire Harp");title|=!std::strcmp(art.label[i].text,"Edit sound");
    }
    assert(exciter&&ring&&name&&title&&art.glyphs==6&&art.lines==6&&art.traces==3);
    static const char* const names[6]={"Exciter","String","Pickups","Ring","FX","Motion"};
    for(unsigned i=0;i<6;++i){
      const uint8_t view=SoundEditor::view();
      part(i);assert(page(names[i])&&SoundEditor::view()!=view&&SoundEditor::move()==1);draw();
      assert(!std::strcmp(scene.lines[0],names[i])&&!std::strcmp(scene.crumb,"Sound"));
      left();assert(page("SkyBow")&&SoundEditor::move()==-1);
    }
  }
  // Every page and every row draws inside the display's limits, held or not, and on its pad.
  {
    const auto walk=[&](const char* title){
      assert(page(title));const unsigned n=rows();
      for(unsigned i=0;i<24;++i)up();
      for(unsigned i=0;i<n;++i){draw();assert(scene.selected>=6&&scene.selected<=10);down();}
      click();draw();click();click();click();rest();if(!page(title)){left();}assert(page(title));
    };
    part(0);walk("Exciter");home();
    part(1);walk("String");
    for(const char* sub:{"Pitch","Partner","Touch","Contact"}){const char* name=std::strcmp(sub,"Pitch")?sub:"SkyBow Pitch";pick(sub);right();assert(page(name));walk(name);
      // Switched on, a part shows its controls and its own picture.
      if(std::strcmp(sub,"Pitch")){pick("On");assert(!on());right();assert(on());walk(name);}
      left();assert(page("String"));}
    home();
    part(2);walk("Pickups");
    for(const char* sub:{"Drive","Body"}){const std::string name=std::string("SkyBow ")+sub;pick(sub);right();assert(page(name.c_str()));walk(name.c_str());pick("On");right();assert(on());walk(name.c_str());left();}
    home();
    part(3);walk("Ring");home();
    part(4);assert(page("FX"));draw();home();
    part(5);walk("Motion");for(const char* sub:{"Env 1","LFO 1","Env 2","LFO 2"}){pick(sub);right();assert(page(sub));walk(sub);left();}
    home();
  }
  reopen();
  // Exciter: a strike shows its striker; the named strikers set both of its controls.
  {
    part(0);assert(page("Exciter")&&rows()==5);
    assert(has("Striker")&&has("Hardness")&&has("Resonance")&&has("Position")&&!has("Bow speed")&&!has("Direct"));
    pick("Exciter");assert(!std::strcmp(shown(),"Strike \x10"));
    pick("Striker");assert(!std::strcmp(shown(),"Plastic")||!std::strcmp(shown(),"Custom"));
    right();tap(kFull);left();  // One option down the list from wherever it was.
    pick("Striker");right();for(unsigned i=0;i<6;++i)tap(kFull);for(unsigned i=0;i<1;++i)tap();left();
    assert(!std::strcmp(shown(),"Wood")&&parameter(Hardness)==23000&&parameter(StrikerResonance)==9800);
    // A value: one tap is one percent, and its text reads as Sync's.
    pick("Position");const uint32_t was=parameter(ExcitationPosition);right();draw();assert(scene.edited==scene.selected);tap();
    assert(parameter(ExcitationPosition)==was+655);left();draw();assert(scene.edited<0);
    assert(std::string(shown()).find('%')!=std::string::npos);
    // The pad: Hardness across, Resonance up.
    click();draw();assert(SoundEditor::where()&MenuWhere::kPad);
    assert(std::string(scene.lines[10]).find("Hardness")!=std::string::npos&&std::string(scene.lines[1]).find("Resonance")!=std::string::npos);
    const uint32_t hard=parameter(Hardness),ringing=parameter(StrikerResonance);
    lean(kFull,0,300);assert(parameter(Hardness)>hard&&parameter(StrikerResonance)==ringing);
    lean(0,-kFull,300);assert(parameter(StrikerResonance)>ringing);
    click();assert(!(SoundEditor::where()&MenuWhere::kPad));
    home();
  }
  reopen();
  // The exciter list: resting on a row plays it, Back takes everything back, Select keeps it.
  {
    // A connection on the pad follows it: Velocity on Hardness becomes Velocity on Bow speed.
    sound.strings.routes[3*Hardness+0]=20000;sound.matrix.words[0]=uint16_t(BW::cell(Hardness,0)|2u<<10);curved();assert(sound.matrix.valid());
    SoundEditor::close();assert(SoundEditor::open(sound,now));rest();
    part(0);pick("Exciter");right();assert(page("Exciter list"));draw();
    assert(!std::strcmp(scene.lines[0],"Exciter")&&scene.confirmed==scene.selected&&!std::strcmp(scene.lines[scene.selected],"Strike"));
    assert(rows()==13);  // No Sample while no recording is on the board.
    for(unsigned i=0;i<24;++i)up();
    for(unsigned i=0;i<11;++i)down();assert(!std::strcmp(row(),"Natural bow"));
    assert(parameter(ExcitationMode)==0);rest(40);  // The dwell.
    assert(parameter(ExcitationMode)==32768&&sound.strings.routes[3*Hardness]==0&&sound.strings.routes[3*BowSpeed]==20000);
    assert((sound.matrix.words[0]&1023u)==BW::cell(BowSpeed,0)&&sound.matrix.words[0]>>10==2);
    draw();assert(scene.previewed==scene.selected&&scene.confirmed<0);
    left();assert(page("Exciter"));
    assert(parameter(ExcitationMode)==0&&sound.strings.routes[3*Hardness]==20000&&sound.strings.routes[3*BowSpeed]==0&&(sound.matrix.words[0]&1023u)==BW::cell(Hardness,0));
    // Select keeps it, and the page then shows the bow's own controls and names.
    right();for(unsigned i=0;i<8;++i)down();assert(!std::strcmp(row(),"Reed"));right();assert(page("Exciter"));
    assert(parameter(ExcitationMode)==kReed&&sound.strings.routes[3*BowSpeed]==20000);
    assert(rows()==5&&has("Embouchure")&&has("Breath")&&has("Color drift")&&!has("Striker")&&!has("Hardness"));
    pick("Exciter");assert(!std::strcmp(shown(),"Reed \x10"));
    click();draw();assert(std::string(scene.lines[10]).find("Embouchure")!=std::string::npos&&std::string(scene.lines[1]).find("Breath")!=std::string::npos);click();
    // One Undo takes the whole choice back.
    home();click();assert(page("Sound"));pick("Undo");assert(!std::strcmp(shown(),"Exciter"));right();
    assert(parameter(ExcitationMode)==0&&sound.strings.routes[3*Hardness]==20000&&sound.strings.routes[3*BowSpeed]==0);
    home();
    // With a recording on the board, Sample is offered and plays it.
    sound.recording=1;part(0);pick("Exciter");right();assert(rows()==14);
    for(unsigned i=0;i<24;++i)down();assert(!std::strcmp(row(),"Sample"));right();
    assert(sound.recording==2&&page("Exciter")&&rows()==3&&has("Direct")&&!has("Hardness"));
    click();draw();assert(!(SoundEditor::where()&MenuWhere::kPad));  // A sample has no pad.
    home();
  }
  reopen();
  // String: materials, and the controls kept outside the parameters.
  {
    part(1);pick("Material");right();for(unsigned i=0;i<10;++i)tap(kFull);left();
    assert(!std::strcmp(shown(),"Nylon")&&parameter(Stiffness)==1300&&parameter(Loss)==19000);
    pick("Stiffness");right();tap();left();assert(parameter(Stiffness)==1955);pick("Material");assert(!std::strcmp(shown(),"Custom"));
    pick("Contour");right();tap();left();assert(setting(PP::kContour)==655);
    // Pitch: Offset moves a semitone a tap, Fine a percent of 200 cents either way.
    pick("Pitch");assert(!std::strcmp(shown(),"0c \x10"));right();assert(page("SkyBow Pitch")&&rows()==3);
    pick("Offset");right();tap();tap();left();assert(setting(PP::kCoarse)==PP::kSemitones+2&&!std::strcmp(shown(),"+200c"));
    right();tap(kFull);tap(kFull);tap(kFull);left();assert(setting(PP::kCoarse)==PP::kSemitones-1&&!std::strcmp(shown(),"-100c"));
    pick("Fine");right();tap();left();assert(setting(PP::kPitch)==32768+655&&!std::strcmp(shown(),"+4c"));
    assert(has("Irregularity"));
    left();assert(page("String"));
    // Partner: off, it says what it would add and shows only its switch.
    pick("Partner");assert(!std::strcmp(shown(),"Off \x10"));right();assert(page("Partner")&&rows()==1);
    draw();for(unsigned i=2;i<5;++i)assert(scene.lines[i][std::strlen(scene.lines[i])-1]!=' '&&std::strlen(scene.lines[i])>10);
    assert(!std::strcmp(scene.lines[2],"Adds a second string")&&!std::strcmp(scene.lines[4],"Couple it or feed it.")&&(scene.centerMask>>2&1)&&!std::strcmp(footerRight(),"Toggle \x1a")&&art.traces==0);
    click();draw();assert(!(SoundEditor::where()&MenuWhere::kPad));
    right();assert(setting(PP::kPartner)==PP::kRatioBase+16*2+1&&rows()==15);
    pick("Ratio");assert(!std::strcmp(shown(),"3:2"));right();draw();assert(!std::strcmp(scene.lines[scene.selected],"Ratio  _:2"));tap();
    right();draw();assert(!std::strcmp(scene.lines[scene.selected],"Ratio  4:_"));tap();left();
    assert(!std::strcmp(shown(),"4:3")&&setting(PP::kPartner)==PP::kRatioBase+16*3+2);
    pick("Follow String");assert(on());right();assert(!on()&&setting(PP::kPartnerAlone)==1);right();assert(setting(PP::kPartnerAlone)==0);
    pick("Balance");assert(!std::strcmp(shown(),"Equal"));right();tap();left();assert(setting(PP::kPartnerMix)==51&&!std::strcmp(shown(),"Pair 2%"));
    pick("Pan");assert(!std::strcmp(shown(),"Center"));right();tap();left();assert(setting(PP::kPartnerPan)==PP::kPanCentre+2&&!std::strcmp(shown(),"Pair R 2%"));
    pick("Width");assert(!std::strcmp(shown(),"0%"));right();tap();left();assert(setting(PP::extension(PP::PairWidth))==655);
    pick("Feed");right();tap();left();assert(setting(PP::extension(PP::PairFeed))==655);
    pick("Coupling");right();tap();left();assert(parameter(PreparationPosition)==kPhysicalDefaults[PreparationPosition]+655);
    // Solo: Balance all the way to Partner, with what moves Balance resting.
    sound.strings.settings[BW::place(BW::PartnerMix,1).word-BW::kSettings]=uint16_t(BW::depthSetting(20000));
    pick("Solo");assert(!on());right();assert(on()&&setting(PP::kPartnerMix)==100&&BW::settingDepth(setting(BW::place(BW::PartnerMix,1).word-BW::kSettings))==0);
    right();assert(!on()&&setting(PP::kPartnerMix)==51&&BW::settingDepth(setting(BW::place(BW::PartnerMix,1).word-BW::kSettings))>19990);
    // Off again, its ratio waits for the next time.
    pick("On");right();assert(setting(PP::kPartner)==0&&rows()==1);right();assert(setting(PP::kPartner)==PP::kRatioBase+16*3+2);
    left();
    // Touch: its amount, Position (which leaves the old fixed fractions) and Surface.
    pick("Touch");right();assert(rows()==1);right();assert(parameter(Preparation)==32768&&rows()==4);
    sound.strings.settings[PP::kTouchNode]=2;pick("Position");assert(!std::strcmp(shown(),"1/4 4.00x"));
    right();tap();left();assert(setting(PP::kTouchNode)==7&&setting(PP::extension(PP::Sweep))==21845+655);
    pick("Surface");assert(!std::strcmp(shown(),"Clean"));right();tap();left();assert(setting(PP::kSurface)==2&&!std::strcmp(shown(),"Buzz 2%"));
    right();tap(kFull);tap(kFull);left();assert(setting(PP::kSurface)==102&&!std::strcmp(shown(),"Felt 2%"));
    pick("On");right();assert(parameter(Preparation)==0&&setting(PP::kSurface)==0&&rows()==1);right();assert(parameter(Preparation)==32768);
    left();
    // Contact: each mode brings its own controls.
    pick("Contact");right();right();assert(contactMode(uint16_t(parameter(ContactMode)))==2&&rows()==8);
    assert(has("Clearance")&&has("Gravity")&&has("Damping")&&!has("Marbles"));
    pick("Mode");assert(!std::strcmp(shown(),"Rattle"));right();tap();left();assert(contactMode(uint16_t(parameter(ContactMode)))==3&&!std::strcmp(shown(),"Mute"));
    assert(rows()==6&&!has("Gravity"));
    pick("Mode");right();tap();left();assert(contactMode(uint16_t(parameter(ContactMode)))==4&&rows()==11&&has("Drop center")&&has("Marble")&&!has("Clearance"));
    // Marbles fall on from where they are when their rate changes, and wherever the clock is: none jumps.
    {
      int was[7]={},most=0,fell=0;
      const auto look=[&](bool compare){
        draw();unsigned n=0;
        for(unsigned i=0;i<art.boxes&&n<7;++i){
          if(art.box[i].style!=MenuDisplay::Art::Disc)continue;
          const int y=art.box[i].y,d=y-was[n];was[n++]=y;
          if(compare&&d>=0){most=std::max(most,d);fell+=d;}  // Upward is a marble starting again at the top.
          else if(compare)assert(-d>10);
        }
        assert(n==7);
      };
      const uint16_t rate=uint16_t(parameter(MarbleRate));now=19000;step();look(false);
      for(unsigned i=0;i<200;++i){sound.strings.parameters[MarbleRate]=uint16_t(i%2?65535-i*40:i*300);step();look(true);}
      assert(now>20000&&most<=2&&fell>50);sound.strings.parameters[MarbleRate]=rate;
    }
    pick("Starts");assert(!std::strcmp(shown(),"Note on"));right();tap();left();assert(parameter(ContactStart)==65535&&!std::strcmp(shown(),"Note off"));
    click();draw();assert(std::string(scene.lines[10]).find("Drop center")!=std::string::npos);click();
    home();
  }
  reopen();
  // Pickups, Drive and Body. Body's controls live on the rack.
  {
    part(2);pick("Type");right();tap();left();assert(setting(PP::kPickup)==1&&!std::strcmp(shown(),"Bright"));
    pick("Drive");right();right();assert(parameter(Drive)==22000&&rows()==4);
    pick("Where");assert(!std::strcmp(shown(),"Bridge"));pick("Character");right();tap();tap();tap();left();assert(parameter(DriveCharacter)==kBridgeWarm+2&&!std::strcmp(shown(),"Fold"));
    pick("Where");right();tap();left();assert(parameter(DriveCharacter)==kPickupWarm+2);
    pick("Character");right();for(unsigned i=0;i<5;++i)tap();left();assert(parameter(DriveCharacter)==kPickupFuzz&&!std::strcmp(shown(),"Fuzz"));
    pick("Where");right();tap(kFull);left();assert(parameter(DriveCharacter)==kBridgeWarm);  // The bridge has no Fuzz.
    left();pick("Body");right();assert(rows()==1);right();assert(sound.effects.values[4][0]==26000&&rows()==6);
    // The rack's own default sits between two banks; a named bank is its middle.
    pick("Body");assert(!std::strcmp(shown(),"Symp D+A"));right();tap(kFull);tap(kFull);left();assert(!std::strcmp(shown(),"Ceramic")&&sound.effects.values[4][2]==16384);
    pick("Tune");assert(!std::strcmp(shown(),"0c"));right();tap();left();assert(sound.effects.values[4][1]==32768-655&&!std::strcmp(shown(),"+24c"));
    pick("Morph");right();tap();left();assert(sound.effects.values[4][2]==16384+655);
    // A body is shared by every note: only the rack's sources can move it.
    pick("Mix");right();right();assert(page("Control motion"));right();assert(page("Add motion")&&rows()==7);
    home();
    part(3);assert(rows()==4);pick("Volume");assert(!std::strcmp(shown(),"0.0dB"));pick("Hold");right();lean(0,-kFull,1500);left();assert(!std::strcmp(shown(),"Freeze"));
    home();
  }
  reopen();
  // Motion: connections in every table the sound keeps them in.
  {
    // The sound starts with three that play; Pressure on Clearance waits while Contact is off.
    part(5);pick("All motion");assert(!std::strcmp(shown(),"3 \x10"));right();draw();
    assert(!std::strcmp(scene.lines[1],"Rel\x1aRelease")&&!std::strcmp(scene.lines[2],"Press\x1aL pickup")&&!std::strcmp(scene.lines[3],"Press\x1aR pickup"));
    home();
    const auto connect=[&](const char* control,const char* source){
      pick(control);right();right();assert(page("Control motion"));pick("+ Add motion");right();assert(page("Add motion"));
      pick(source);right();assert(page("Control motion"));draw();assert(scene.edited==scene.selected);
    };
    // A depth word: Velocity on Stiffness, at a quarter, already held.
    part(1);connect("Stiffness","Velocity");assert(sound.strings.routes[3*Stiffness]==16384);
    tap();assert(sound.strings.routes[3*Stiffness]==16384+655);
    // Its own page: bypass, curve, range and modifiers.
    right();assert(page("Connection"));draw();assert(!std::strcmp(scene.lines[0],"Vel\x1aStiffness"));
    pick("On");right();assert(sound.strings.routes[3*Stiffness]==0);draw();assert(!std::strcmp(scene.values[scene.selected],"Bypassed"));
    right();assert(sound.strings.routes[3*Stiffness]==16384+655);
    pick("Curve");right();tap();left();assert(curves()==1&&(sound.matrix.words[0]&1023u)==BW::cell(Stiffness,0)&&sound.matrix.words[0]>>10==1);
    pick("Range");assert(!std::strcmp(shown(),"Unipolar"));right();tap();left();assert(Modulation::wordRange(sound.strings.routes[3*Stiffness])==Modulation::Bipolar&&!std::strcmp(shown(),"Bipolar"));
    pick("+ Add modifier");right();assert(page("Scaled by"));pick("Pressure");right();assert(page("Connection")&&modifiers()==1);
    assert(sound.matrix.modifier(0)[0]==BW::cell(Stiffness,0)+1&&(sound.matrix.modifier(0)[1]&15)==1&&int16_t(sound.matrix.modifier(0)[2])==WavetableSynth::kModifierUnity/2);
    tap();assert(int16_t(sound.matrix.modifier(0)[2])==WavetableSynth::kModifierUnity/2+328);
    right();assert(page("Modifier"));pick("Curve");right();tap();left();assert(sound.matrix.modifier(0)[1]>>4==1);
    pick("Remove");right();assert(page("Connection")&&modifiers()==0);
    left();assert(page("Control motion"));
    // Remove motion takes it away with its curve, range and modifiers, playing
    // or bypassed, and one Undo brings back all of it.
    for(const bool off:{false,true}){
      const auto route=sound.strings.routes[3*Stiffness];const auto matrix=sound.matrix;assert(route);
      if(off){pick("Velocity");click();assert(!sound.strings.routes[3*Stiffness]);}
      pick("Velocity");right();right();assert(page("Connection"));pick("Remove motion");right();assert(page("Control motion"));
      assert(!sound.strings.routes[3*Stiffness]&&curves()==0);draw();assert(!std::strcmp(scene.lines[scene.selected],"+ Add motion")&&rows()==1);
      home();click();pick("Undo");right();left();rest();
      assert(sound.strings.routes[3*Stiffness]==route&&!std::memcmp(&sound.matrix,&matrix,sizeof(matrix)));
      part(1);pick("Stiffness");right();right();assert(page("Control motion")&&rows()==2);
    }
    // A bypassed one leaned past zero stops there as a playing one does, and goes when it is let go.
    {
      const auto route=sound.strings.routes[3*Stiffness];const auto matrix=sound.matrix;
      pick("Velocity");click();right();for(unsigned i=0;i<120&&std::strcmp(shown(),"0% off");++i){tap(kFull);draw();}
      assert(!std::strcmp(shown(),"0% off")&&!sound.strings.routes[3*Stiffness]);
      left();rest();draw();assert(!std::strcmp(scene.lines[scene.selected],"+ Add motion")&&rows()==1&&curves()==0);
      sound.strings.routes[3*Stiffness]=route;sound.matrix=matrix;rest();rest();
    }
    // Taken to zero and let go, it goes, with its curve.
    sound.strings.routes[3*Stiffness]=Modulation::depthWord(655,Modulation::Bipolar);rest();
    pick("Velocity");right();tap(kFull);draw();assert(!std::strcmp(scene.lines[scene.selected],"Velocity"));  // Still listed while it is held.
    left();rest();assert(sound.strings.routes[3*Stiffness]==0&&curves()==0);draw();assert(!std::strcmp(scene.lines[scene.selected],"+ Add motion"));
    left();
    // The settings block: Env 2, Mod Spring and Key tracking, and everything on Pitch.
    connect("Stiffness","Env 2");assert(quarter(BW::settingDepth(setting(PP::secondRouteWord(Stiffness,0)))));
    right();pick("Range");right();tap();left();assert(PP::storedRange(sound.strings.settings,PP::secondRangeIndex(Stiffness,0))==Modulation::Bipolar);left();left();
    connect("Stiffness","Mod Spring");assert(quarter(BW::settingDepth(setting(PP::kSpringRoutes+Stiffness))));left();left();
    connect("Stiffness","Key tracking");assert(quarter(BW::settingDepth(setting(PP::kKeyRoutes+Stiffness))));left();left();
    connect("Stiffness","X tilt");assert(sound.strings.tilt[2*Stiffness]==16384);left();left();
    connect("Stiffness","LFO 1");assert(sound.strings.modulation[2*Stiffness+1]==16384);left();left();
    connect("Stiffness","Joystick");assert(sound.strings.controllers[2*Stiffness]==16384);left();left();
    pick("Pitch");right();connect("Fine","Pressure");assert(quarter(BW::settingDepth(setting(PP::pitchRouteWord(1)))));left();left();
    connect("Offset","LFO 2");assert(quarter(BW::settingDepth(setting(PP::kCoarseRoutes+11))));left();left();left();
    pick("Contour");right();right();right();pick("Env 1");right();assert(quarter(BW::settingDepth(setting(PP::kContourRoutes+5))));
    // A connection far up the matrix opens its own page like any other, and takes a curve.
    assert(BW::cell(BW::Contour,5)>255);right();assert(page("Connection"));draw();assert(!std::strcmp(scene.lines[0],"Env 1\x1a" "Contour"));
    pick("On");right();assert(BW::settingDepth(setting(PP::kContourRoutes+5))==0);right();assert(quarter(BW::settingDepth(setting(PP::kContourRoutes+5))));
    pick("Curve");right();tap();tap();left();assert(curves()==1&&(sound.matrix.words[0]&1023u)==BW::cell(BW::Contour,5)&&sound.matrix.words[0]>>10==2&&sound.matrix.valid());
    home();
    // All motion lists them with the three it began with, and counts the envelopes' and LFOs' own.
    part(5);pick("All motion");assert(!std::strcmp(shown(),"12 \x10"));pick("LFO 1");assert(!std::strcmp(shown(),"\x1a" "1 \x10"));pick("Env 2");assert(!std::strcmp(shown(),"\x1a" "1 \x10"));
    pick("All motion");right();assert(rows()==12);
    // A click bypasses the one in focus, and a second brings it back.
    for(unsigned i=0;i<24;++i)up();draw();assert(!std::strcmp(scene.lines[1],"Rel\x1aRelease"));
    assert(sound.strings.routes[3*ReleaseTime+2]==-20800);
    click();assert(sound.strings.routes[3*ReleaseTime+2]==0);draw();assert(std::string(scene.values[1]).find("off")!=std::string::npos);
    click();assert(sound.strings.routes[3*ReleaseTime+2]==-20800);
    home();
    // A control out of use takes its connections out of sight: a bow has no Hardness.
    sound.strings.routes[3*Hardness]=9000;part(5);pick("All motion");assert(!std::strcmp(shown(),"13 \x10"));
    // A change from outside (Sync) shows within a few draws: the list is read a few controls a visit.
    sound.strings.parameters[ExcitationMode]=65535;rest();for(unsigned i=0;i<12;++i)draw();assert(!std::strcmp(shown(),"12 \x10"));
    home();
  }
  reopen();
  // The sound menu: Undo, Compare, Surprise me, Start fresh.
  {
    part(1);pick("Loss");right();tap();left();assert(parameter(Loss)==kPhysicalDefaults[Loss]+655);
    pick("Partner");right();right();left();assert(setting(PP::kPartner));
    home();draw();
    click();assert(page("Sound"));draw();
    assert(!std::strcmp(scene.lines[1],"Wire Harp")&&!std::strcmp(scene.lines[2],"SkyBow")&&std::string(scene.values[2]).find("DSP")==0&&!std::strcmp(scene.lines[3],"Edited"));
    // Compare flips to the sound as opened, and back.
    pick("Compare");right();rest(400);assert(parameter(Loss)==kPhysicalDefaults[Loss]&&!setting(PP::kPartner));draw();assert(!std::strcmp(scene.values[scene.selected],"As opened"));
    right();rest(400);assert(parameter(Loss)==kPhysicalDefaults[Loss]+655&&setting(PP::kPartner));
    // Undo steps back a gesture at a time.
    pick("Undo");assert(!std::strcmp(shown(),"Partner"));right();assert(!setting(PP::kPartner));assert(!std::strcmp(shown(),"Loss"));right();assert(parameter(Loss)==kPhysicalDefaults[Loss]);
    draw();assert(!std::strcmp(scene.values[scene.selected],"-"));
    // Surprise me nudges the sound; Undo brings all of it back.
    const auto before=sound.strings;
    pick("Surprise me");right();rest(400);assert(std::memcmp(&before,&sound.strings,sizeof(before)));
    pick("Undo");assert(!std::strcmp(shown(),"Surprise"));right();rest(400);assert(!std::memcmp(&before,&sound.strings,sizeof(before)));
    // Start fresh: one plucked string with nothing added.
    sound.effects.values[4][0]=30000;sound.matrix.words[0]=uint16_t(BW::cell(Stiffness,1)|1u<<10);curved();
    pick("Start fresh");right();rest(400);
    assert(parameter(ExcitationMode)==kPluck&&parameter(Drive)==0&&sound.strings.routes[3*PickupPosition+1]==0&&sound.effects.values[4][0]==0&&sound.matrix.empty());
    pick("Undo");right();rest(400);assert(!std::memcmp(&before,&sound.strings,sizeof(before))&&sound.effects.values[4][0]==30000&&sound.matrix.words[0]);
    assert(step()!=Result::Save);pick("Save sound");assert(right()==Result::Save);
    pick("Close editor");assert(right()==Result::Close);
  }
  reopen();
  // A change the DSP estimate refuses says so and leaves the sound as it was.
  {
    sound.strings.parameters[ExcitationMode]=kReed;sound.strings.parameters[Drive]=30000;sound.strings.parameters[DriveCharacter]=kPickupFuzz;
    sound.strings.parameters[ContactMode]=65535;sound.strings.parameters[Irregularity]=20000;sound.strings.settings[PP::extension(PP::Regeneration)]=20000;
    sound.strings.settings[PP::extension(PP::PairFeed)]=20000;sound.strings.settings[PP::extension(PP::PairAM)]=20000;
    SoundEditor::close();assert(SoundEditor::open(sound,now));rest();
    assert(sound.cost()<=DspBudget::kLimitUs);
    sound.strings.settings[PP::kPartner]=289;
    assert(sound.cost()>DspBudget::kLimitUs);  // Partner also wakes Feed and AM.
    sound.strings.settings[PP::kPartner]=0;
    part(1);pick("Partner");right();right();draw();
    assert(!setting(PP::kPartner)&&!std::strcmp(scene.lines[MenuDisplay::kFooter],"DSP budget full")&&rows()==1);
    home();
  }
  reopen();
  // Key controls: the flower's six keys are SkyBow's six parts, and the fader holds the row in focus.
  {
    using SoundEditor::kFlowerKeys;using SoundEditor::kFlowerCentre;using SoundEditor::kFaderFirst;
    sound.keys=true;
    uint8_t keys[SoundEditor::kControlKeys];uint16_t colors[SoundEditor::kControlKeys];
    const auto press=[&](unsigned key){const Result r=SoundEditor::keyPress(sound,key,now);rest();return r;};
    assert(SoundEditor::keyLights(sound,keys,colors)==SoundEditor::kControlKeys);
    static const char* const names[6]={"Exciter","String","Pickups","Ring","FX","Motion"};
    for(unsigned i=0;i<6;++i){assert(press(kFlowerKeys[i])==Result::Changed&&page(names[i]));draw();}
    press(kFlowerKeys[1]);pick("Stiffness");press(kFaderFirst+8);assert(parameter(Stiffness)==65535);press(kFaderFirst);assert(parameter(Stiffness)==0);
    pick("Material");press(kFaderFirst+3);assert(!std::strcmp(shown(),"Glass"));
    pick("Partner");right();pick("On");press(kFaderFirst+1);assert(setting(PP::kPartner));press(kFaderFirst);assert(!setting(PP::kPartner));
    press(kFaderFirst+1);pick("Ratio");press(kFaderFirst+4);assert(!std::strcmp(shown(),"5:2"));
    // A centred value runs out from the middle key.
    pick("Balance");press(kFaderFirst+4);assert(setting(PP::kPartnerMix)==50);press(kFaderFirst+8);assert(setting(PP::kPartnerMix)==100);
    press(kFlowerCentre);assert(page("Sound"));press(kFlowerCentre);assert(page("Partner"));
    SoundEditor::keyLights(sound,keys,colors);
    home();
  }
  // Edited or not: the dot follows the sound, a bypass included.
  {
    reopen();rest(100);draw();part(3);rest(100);draw();
    const auto dots=[&]{draw();unsigned n=0;for(unsigned i=0;i<art.boxes;++i)n+=art.box[i].style==MenuDisplay::Art::Disc&&art.box[i].y==4;return n;};
    assert(dots()==0);pick("Ring");right();tap();left();rest(100);assert(dots()==1);right();tap(kFull);left();rest(100);assert(dots()==0);
    home();
  }
  SoundEditor::close();assert(!SoundEditor::isOpen());
  return 0;
}

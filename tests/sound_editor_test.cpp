#include <cassert>
#include <cstring>
#include <string>
#include "sound_editor_fake.h"

// The on-board sound editor against a Wavetable patch with main's validation
// and DSP admission: the stick grammar, every page's drawing limits, motion,
// the FX rack, and undo, compare, surprise and start fresh.
namespace {
namespace W=WavetableSynth;
using SoundEditor::Result;
FakeSound sound;
MenuDisplay::Scene scene;MenuDisplay::Art art;
uint32_t now=1000;
constexpr int kFull=2047;
Result step(int x=0,int y=0,bool click=false){
  SoundEditor::Input in;in.x=int16_t(x);in.y=int16_t(y);in.click=click;in.valid=true;
  now+=10;return SoundEditor::update(sound,in,now);
}
Result rest(unsigned ticks=4){Result r=Result::None;for(unsigned i=0;i<ticks;++i){const Result got=step();if(got!=Result::None)r=got;}return r;}
// A flick: out for a few ticks, then back to centre. Returns what it caused.
Result flick(int x,int y,unsigned ticks=3){
  Result r=Result::None;
  for(unsigned i=0;i<ticks;++i){const Result got=step(x,y);if(got!=Result::None&&got!=Result::Changed)r=got;else if(r==Result::None)r=got;}
  const Result after=rest();return r==Result::None?after:r;
}
Result right(){return flick(kFull,0);} Result left(){return flick(-kFull,0);}
Result up(){return flick(0,-kFull);} Result down(){return flick(0,kFull);}
Result click(){const Result r=step(0,0,true);rest();return r;}
// A flick as a hand makes it: the stick takes several polls to travel out,
// leaving the dead zone well before half travel, then springs back.
void sweep(int x,int y){
  for(int i=1;i<=8;++i)step(x*i/8,y*i/8);
  step(x,y);
  for(int i=7;i>=0;--i)step(x*i/8,y*i/8);
  rest();
}
void lean(int x,int y,unsigned ms){for(unsigned i=0;i<ms/10;++i)step(x,y);rest();}
// Draw the current page and check it stays inside what the display list holds.
void draw(){
  scene={};art={};SoundEditor::draw(sound,scene,art,now);
  // The picture comes in a second step and is never left half-asked.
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
const char* footerLeft(){return scene.lines[MenuDisplay::kFooter];}
const char* footerRight(){return scene.values[MenuDisplay::kFooter];}
// Push toward a part of the hexagon (0 Wave, clockwise) and let go.
void part(unsigned sector){
  static const int x[6]={0,1773,1773,0,-1773,-1773},y[6]={-2047,-1023,1023,2047,1023,-1023};
  assert(page("Hex"));for(unsigned i=0;i<4;++i)step(x[sector],y[sector]);rest();
}
void home(){for(unsigned i=0;i<8&&!page("Hex");++i)left();assert(page("Hex"));}
uint16_t word(unsigned id){return uint16_t(sound.word(id));}
// The Menu hint touches no part's name or picture, no trace and no side of the hexagon.
void menuHintIsClear(){
  int x=-1,y=0;for(unsigned i=0;i<art.labels;++i)if(!std::strcmp(art.label[i].text,"Menu")){x=art.label[i].x;y=art.label[i].y;}
  assert(x>=0);const int left=x-7,right=x+24,top=y-2,bottom=y+8;
  for(unsigned i=0;i<art.labels;++i){
    const auto& l=art.label[i];if(!std::strcmp(l.text,"Menu"))continue;
    const int w=int(std::strlen(l.text))*(l.flags&MenuDisplay::Art::Bold?7:6);assert(l.x>right||l.x+w<left||l.y>bottom||l.y+8<top);
  }
  for(unsigned i=0;i<art.glyphs;++i){const auto& g=art.glyph[i];assert(g.x>right||g.x+8<left||g.y>bottom||g.y+8<top);}
  for(unsigned i=0;i<art.traces;++i){const auto& a=art.trace[i];assert(a.x0>right||a.x0+a.count<left||a.top>bottom||a.bottom<top);}
  for(unsigned i=0;i<art.lines;++i){
    const auto& l=art.line[i];
    for(int k=0;k<=64;++k){const int px=l.x0+(l.x1-l.x0)*k/64,py=l.y0+(l.y1-l.y0)*k/64;assert(px<left||px>right||py<top||py>bottom);}
  }
}
void reopen(){SoundEditor::close();sound=FakeSound{};assert(SoundEditor::open(sound,now));rest();}
}
int main(){
  assert(!SoundEditor::isOpen()&&SoundEditor::update(sound,{},now)==Result::None);
  reopen();assert(SoundEditor::isOpen()&&page("Hex"));draw();
  assert(art.lines==6&&art.glyphs==6&&!scene.lines[0][0]);

  // The hexagon says what it is and how to leave: it has the quick menu's shape.
  {
    bool title=false,homeHint=false;
    for(unsigned i=0;i<art.labels;++i){
      const auto& l=art.label[i];
      if(l.y<11)assert(l.x+std::strlen(l.text)*(l.flags&MenuDisplay::Art::Bold?7:6)<=MenuDisplay::kStatusX);
      title|=!std::strcmp(l.text,"Edit sound");
      homeHint|=!std::strcmp(l.text,"Hold: home")&&l.y==MenuDisplay::kFooterY;
    }
    assert(title&&homeHint);
    // What a click does stands above what a hold does, clear of every part and the picture.
    menuHintIsClear();
    assert(art.traces&&art.trace[art.traces-1].color==art.glyph[0].color);
  }
  // A held value lets go on a flick left and opens its motion on a flick
  // right when the stick travels out over several polls, as a hand moves it.
  {
    part(0);assert(page("Wave"));draw();assert(!std::strcmp(footerLeft(),"\x1b Back"));
    assert(art.traces&&art.trace[art.traces-1].color==MenuDisplay::accent(scene.section));
    sweep(kFull,0);draw();assert(page("Wave")&&!std::strcmp(footerLeft(),"\x1b Done")); // One push holds the value and goes no deeper.
    sweep(-kFull,0);draw();assert(page("Wave")&&!std::strcmp(footerLeft(),"\x1b Back")); // Left lets go, and only that.
    sweep(kFull,0);sweep(kFull,0);assert(page("Control motion"));
    sweep(-kFull,0);assert(page("Wave"));
    // A push that stays inside half travel neither leaves nor goes deeper.
    sweep(kFull,0);for(unsigned i=0;i<6;++i)step(900,0);rest();draw();assert(page("Wave")&&!std::strcmp(footerLeft(),"\x1b Done"));
    for(unsigned i=0;i<6;++i)step(-900,0);rest();draw();assert(!std::strcmp(footerLeft(),"\x1b Done"));
    // Leaning the value with the stick drifting sideways still reads as a lean.
    const uint16_t before=word(W::Frame);for(unsigned i=0;i<30;++i)step(700,-kFull);rest();assert(word(W::Frame)>before&&page("Wave"));
    sweep(-kFull,0);home();reopen();
  }
  // The hexagon: six parts clockwise from the top; pushing shows the part, letting go opens it.
  {
    const char* names[6]={"Wave","Mixer","Filter","Amp","FX","Motion"};
    for(unsigned i=0;i<6;++i){
      const uint8_t view=SoundEditor::view();
      part(i);assert(page(names[i])&&SoundEditor::view()!=view&&SoundEditor::move()==1);draw();
      assert(!std::strcmp(scene.lines[0],names[i])&&!std::strcmp(scene.crumb,"Sound")&&!std::strcmp(footerLeft(),"\x1b Back"));
      left();assert(page("Hex")&&SoundEditor::move()==-1);
    }
    // The direction is low-passed: held toward Wave, a 30 ms slip toward Layers still opens Wave.
    for(unsigned i=0;i<15;++i)step(0,-kFull);for(unsigned i=0;i<3;++i)step(1773,-1023);rest();assert(page("Wave"));left();assert(page("Hex"));
    // A push that returns inside the half-travel ring changes nothing.
    for(unsigned i=0;i<4;++i)step(600,0);rest();assert(page("Hex"));
    // Coming back with the stick still out does not reopen a part.
    part(2);for(unsigned i=0;i<3;++i)step(-kFull,0);assert(page("Hex"));for(unsigned i=0;i<6;++i)step(-kFull,0);rest();assert(page("Hex"));
  }

  // Rows: up and down move, right edits, a tap is one percent, left is done.
  {
    part(2);draw();assert(!std::strcmp(scene.lines[6],"Cutoff")&&scene.selected==6&&scene.edited<0&&!std::strcmp(footerRight(),"Edit \x1a"));
    sound.patch.parameters[W::Cutoff]=40000;
    assert(right()==Result::Changed);draw();assert(scene.edited==6&&!std::strcmp(footerLeft(),"\x1b Done")&&!std::strcmp(footerRight(),"Motion \x1a"));
    down();assert(word(W::Cutoff)==40000-655);up();up();assert(word(W::Cutoff)==40000+655);
    // A held push sweeps; a light lean creeps.
    const uint16_t before=word(W::Cutoff);lean(0,-kFull,400);const uint16_t swept=word(W::Cutoff);assert(swept>before+6000);
    lean(0,-700,400);assert(word(W::Cutoff)>swept&&word(W::Cutoff)<swept+2500);
    lean(0,kFull,3000);assert(word(W::Cutoff)==0);
    left();draw();assert(scene.edited<0&&page("Filter"));
    // Lists stop at their ends and scroll under the picture.
    for(unsigned i=0;i<12;++i)down();draw();assert(scene.selected==10&&!std::strcmp(scene.lines[10],"Body"));
    for(unsigned i=0;i<12;++i)up();draw();assert(scene.selected==6&&!std::strcmp(scene.lines[6],"Cutoff"));
    // A choice steps through its options and stops at the last.
    down();down();right();for(unsigned i=0;i<9;++i)up();assert(W::option(W::FilterMode,word(W::FilterMode))==7);
    draw();assert(!std::strcmp(scene.values[8],"Low shelf"));
    for(unsigned i=0;i<9;++i)down();assert(W::option(W::FilterMode,word(W::FilterMode))==0);
    // Choices take no motion.
    right();draw();assert(page("Filter")&&!std::strcmp(footerLeft(),"No motion for this"));
    left();home();
  }

  // The switch row toggles on a flick; links open their page and come back to their row.
  {
    part(2);for(unsigned i=0;i<6;++i)down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Filter")&&(scene.toggleOn&(1u<<scene.selected)));
    right();assert(W::option(W::FilterBypass,word(W::FilterBypass))==1);draw();assert(!(scene.toggleOn&(1u<<scene.selected)));
    right();assert(W::option(W::FilterBypass,word(W::FilterBypass))==0);
    down();right();assert(page("Drive"));draw();assert(!std::strcmp(scene.crumb,"Filter"));
    left();assert(page("Filter"));draw();assert(!std::strcmp(scene.lines[scene.selected],"Drive"));
    home();
  }

  // A ratio edits one number at a time.
  {
    part(0);for(unsigned i=0;i<5;++i)down();right();assert(page("Pitch"));
    right();up();up();assert(word(W::CarrierRatioNum)==3&&word(W::CarrierRatioDen)==1);
    draw();assert(!std::strcmp(scene.values[6],"3")&&!std::strcmp(footerRight(),"Next \x1a"));
    right();up();assert(word(W::CarrierRatioDen)==2);down();down();assert(word(W::CarrierRatioDen)==1);
    left();draw();assert(!std::strcmp(scene.values[6],"3:1"));
    home();
  }

  // The pad: a click grabs it, the stick moves two controls, a click lets go.
  {
    sound.patch.parameters[W::Cutoff]=30000;sound.patch.parameters[W::Resonance]=20000;
    part(2);assert(click()==Result::Changed);draw();
    assert(!std::strcmp(scene.lines[10],"\x1b\x1a Cutoff")&&!std::strcmp(scene.lines[1],"\x18\x19 Resonance")&&scene.selected<0);
    lean(kFull,-kFull,300);assert(word(W::Cutoff)>30000&&word(W::Resonance)>20000);
    const uint16_t cutoff=word(W::Cutoff);lean(0,kFull,200);assert(word(W::Cutoff)==cutoff&&word(W::Resonance)<20000+20000);
    // Flicks do not leave a grabbed pad.
    lean(-kFull,0,100);assert(page("Filter"));draw();assert(scene.selected<0);
    click();draw();assert(scene.selected==6);
    home();
    // Envelope pads hold one corner at a time: attack, decay with sustain, release.
    part(3);const uint16_t attack=word(W::AmpAttack),decay=word(W::AmpDecay),sustain=word(W::AmpSustain),release=word(W::AmpRelease);
    click();lean(kFull,0,200);assert(word(W::AmpAttack)>attack&&word(W::AmpDecay)==decay);
    click();lean(kFull,kFull,200);assert(word(W::AmpDecay)>decay&&word(W::AmpSustain)<sustain);
    click();lean(-kFull,-kFull,200);assert(word(W::AmpRelease)<release&&word(W::AmpReleaseCurve)>Modulators::kLinear);
    draw();click();draw();assert(scene.selected==6);
    home();
    // Layers: sideways picks a layer, up and down set its level.
    part(1);click();const uint16_t osc2=word(W::Osc2Level);
    for(unsigned i=0;i<3;++i)step(kFull,0);rest();lean(0,-kFull,300);assert(word(W::Osc2Level)>osc2);draw();
    click();home();
  }

  // Motion: right on a held value shows what moves it; Add motion picks what the player moves.
  {
    reopen();part(2);down();right();right();assert(page("Control motion"));draw();
    assert(!std::strcmp(scene.lines[0],"Resonance")&&!std::strcmp(scene.lines[6],"+ Add motion")&&!std::strcmp(footerRight(),"Add \x1a"));
    right();assert(page("Add motion"));draw();assert(!std::strcmp(scene.lines[1],"Resonance moved by")&&!std::strcmp(scene.lines[3],"Velocity"));
    // Tilting the board picks X tilt.
    rest(40);for(unsigned i=0;i<30;++i){sound.in.tiltX=i%2?.6f:-.4f;step();}draw();
    assert(!std::strcmp(scene.lines[scene.selected],"X tilt"));
    right();assert(page("Control motion"));draw();
    assert(!std::strcmp(scene.lines[6],"X tilt")&&scene.edited==6&&!std::strcmp(scene.values[6],"+25%"));
    assert(sound.patch.routes[1].source==W::TiltX&&sound.patch.routes[1].destination==W::Resonance&&sound.patch.routes[1].depth==16384);
    up();assert(sound.patch.routes[1].depth==16384+655);
    lean(0,kFull,2500);assert(sound.patch.routes[1].depth==-65536);
    left();draw();assert(scene.edited<0&&!std::strcmp(scene.values[6],"-100%"));
    // The control's row shows it moves, and All motion lists it.
    left();draw();assert(page("Filter")&&!std::strcmp(scene.lines[7],"Resonance"));
    {bool marked=false;for(unsigned i=0;i<art.labels;++i)marked|=!std::strcmp(art.label[i].text,"~");assert(marked);}
    home();part(5);for(unsigned i=0;i<4;++i)down();right();assert(page("All motion"));draw();
    assert(!std::strcmp(scene.lines[1],"Press\x1aPosition")&&!std::strcmp(scene.lines[2],"X tilt\x1aResonance"));
    // Depth zero removes it.
    // A glide pauses on zero, and zero removes the route.
    down();right();lean(0,-kFull,1500);assert(sound.patch.routes[1].depth==0);
    left();assert(sound.patch.routes[1].source==W::SourceCount);draw();assert(!scene.lines[2][0]);
    home();
    // A held route opens its connection's page, and the LFO behind it opens from there.
    sound.patch.routes[4]={W::Lfo2,W::Cutoff,9000};
    part(2);right();right();draw();assert(!std::strcmp(scene.lines[6],"LFO 2"));
    right();right();assert(page("Connection"));draw();assert(!std::strcmp(scene.lines[6],"On")&&!std::strcmp(scene.lines[7],"Curve")&&!std::strcmp(scene.lines[8],"Range")&&!std::strcmp(scene.values[8],"As LFO")&&!std::strcmp(scene.lines[9],"+ Add modifier")&&!std::strcmp(scene.lines[10],"Remove motion"));
    // An LFO's range follows its own switch until one is chosen here.
    down();down();right();up();draw();assert(!std::strcmp(scene.values[8],"Bipolar")&&W::routeRange(sound.patch,4)==Modulation::Bipolar);
    up();up();assert(W::routeRange(sound.patch,4)==Modulation::Unipolar);left();draw();assert(!std::strcmp(scene.values[8],"Unipolar")&&sound.patch.routes[4].depth==9000&&W::valid(sound.patch));
    down();down();down();right();assert(page("LFO 2"));left();assert(page("Connection"));left();assert(page("Control motion"));
    home();
    // All sixteen routes in use: a clear refusal.
    for(unsigned i=0;i<W::kRoutes;++i)sound.patch.routes[i]={W::Velocity,uint8_t(i==0?W::Cutoff:W::Frame+0),1000+int32_t(i)};
    for(unsigned i=0;i<W::kRoutes;++i)sound.patch.routes[i].destination=uint8_t(i%2?W::Detune:W::Width);
    part(2);right();right();right();down();right();draw();assert(page("Add motion")&&!std::strcmp(footerLeft(),"DSP budget full"));
    home();
  }

  // The matrix: a click bypasses a connection and brings it back with its depth
  // and modifiers; right on a held connection opens its page, where modifiers
  // are added from a plain list, shaped and removed.
  {
    reopen();sound.patch.routes[1]={W::Velocity,W::Cutoff,30000};
    part(2);right();right();assert(page("Control motion"));draw();assert(!std::strcmp(scene.lines[6],"Velocity")&&!std::strcmp(footerRight(),"Depth \x1a"));
    click();assert(sound.patch.routes[1].bypassed&&sound.patch.routes[1].depth==30000);draw();assert(!std::strcmp(scene.values[6],"+46% off"));
    click();assert(!sound.patch.routes[1].bypassed);
    right();right();assert(page("Connection"));draw();
    assert(!std::strcmp(scene.lines[6],"On")&&(scene.toggleOn&(1u<<6))&&!std::strcmp(scene.lines[7],"Curve")&&!std::strcmp(scene.values[7],"Linear")&&!std::strcmp(scene.lines[8],"Range")&&!std::strcmp(scene.values[8],"Unipolar")&&!std::strcmp(scene.lines[9],"+ Add modifier"));
    right();assert(sound.patch.routes[1].bypassed);draw();assert(!(scene.toggleOn&(1u<<6)));right();assert(!sound.patch.routes[1].bypassed);
    // A route's curve: right holds it, the stick steps through Linear and Curve 1-4; bypass keeps it.
    down();right();up();assert(W::routeCurve(sound.patch,1)==1&&sound.patch.routes[1].depth==30000);up();assert(W::routeCurve(sound.patch,1)==2);
    left();draw();assert(!std::strcmp(scene.values[7],"Curve 2")&&W::valid(sound.patch));
    up();right();assert(sound.patch.routes[1].bypassed&&W::routeCurve(sound.patch,1)==2);right();assert(!sound.patch.routes[1].bypassed&&W::routeCurve(sound.patch,1)==2);down();
    // Its range: velocity rises from nothing or swings about its middle. The
    // control's reach follows, and bypass, depth and curve keep it.
    down();right();up();assert(W::routeRange(sound.patch,1)==Modulation::Bipolar&&W::routeCurve(sound.patch,1)==2);up();assert(W::routeRange(sound.patch,1)==Modulation::Bipolar);
    left();draw();assert(!std::strcmp(scene.values[8],"Bipolar"));
    up();up();right();assert(sound.patch.routes[1].bypassed&&W::routeRange(sound.patch,1)==Modulation::Bipolar);right();left();
    up();assert(sound.patch.routes[1].depth==30000);right();up();assert(sound.patch.routes[1].depth==30655&&W::routeRange(sound.patch,1)==Modulation::Bipolar&&W::routeCurve(sound.patch,1)==2);down();assert(sound.patch.routes[1].depth==30000);
    right();assert(page("Connection"));down();down();right();down();left();assert(!W::routeRange(sound.patch,1)&&W::valid(sound.patch));
    // Add modifier lists the sources; the new one is half open and held.
    down();right();assert(page("Scaled by"));draw();assert(!std::strcmp(scene.lines[3],"Velocity")&&!std::strcmp(scene.lines[4],"Pressure"));
    down();right();assert(page("Connection"));
    const auto& m=sound.patch.modifiers[0];assert(m.source==W::Pressure&&W::connection(m)==1&&m.depth==W::kModifierUnity/2&&W::valid(sound.patch));
    draw();assert(scene.edited==9&&!std::strcmp(scene.lines[9],"x Pressure")&&!std::strcmp(scene.values[9],"+50%"));
    up();assert(m.depth==W::kModifierUnity/2+328);
    // Right on a held modifier opens it: source, curve (with a picture), depth, remove.
    right();assert(page("Modifier"));draw();assert(!std::strcmp(scene.lines[0],"x Pressure")&&!std::strcmp(scene.lines[6],"Source")&&!std::strcmp(scene.values[6],"Pressure"));
    right();up();assert(m.source==W::ReleaseVelocity);left();
    down();right();up();up();assert(m.curve==2);draw();assert(!std::strcmp(scene.values[7],"Curve 2")&&art.traces>=2);left();
    // Bypass keeps the modifier; the connection's row counts it.
    left();assert(page("Connection"));left();assert(page("Control motion"));draw();
    {bool counted=false;for(unsigned i=0;i<art.labels;++i)counted|=!std::strcmp(art.label[i].text,"x1");assert(counted);}
    click();assert(sound.patch.routes[1].bypassed&&m.source==W::ReleaseVelocity&&m.curve==2);click();assert(!sound.patch.routes[1].bypassed);
    // Remove, from the modifier's page.
    right();right();down();down();down();right();right();assert(page("Modifier"));down();down();down();right();assert(page("Connection")&&m.source==W::SourceCount&&W::valid(sound.patch));
    // A modifier left at zero is removed.
    right();down();right();assert(page("Connection")&&m.source==W::Pressure);for(unsigned i=0;i<50;++i)down();assert(m.depth==0&&m.source==W::Pressure);
    left();assert(m.source==W::SourceCount);
    // Removing the connection removes its modifiers.
    right();down();right();assert(m.source==W::Pressure);left();left();assert(page("Control motion"));
    right();for(unsigned i=0;i<46;++i)down();assert(sound.patch.routes[1].depth==0);left();assert(sound.patch.routes[1].source==W::SourceCount&&m.source==W::SourceCount);
    home();
    // Remove motion, on the connection's own page, takes it away at once with its
    // curve, range and modifiers, and one Undo brings all of it back.
    const auto pick=[](const char* name){for(unsigned i=0;i<12;++i)up();draw();for(unsigned i=0;i<12&&std::strcmp(scene.lines[scene.selected],name);++i){down();draw();}assert(!std::strcmp(scene.lines[scene.selected],name));};
    const auto undo=[]{home();click();down();right();left();assert(page("Hex"));};
    for(const bool off:{false,true}){
      reopen();sound.patch.routes[1]={W::Velocity,W::Cutoff,30000,off};W::setRouteReading(sound.patch,1,2,Modulation::Bipolar);
      sound.patch.modifiers[3]=W::Modifier{};assert(W::setWord(sound.patch,W::kMatrixBase+6,W::modifierKey(1,W::Pressure,1))&&W::setWord(sound.patch,W::kMatrixBase+7,32768+9000));
      const auto before=sound.patch;
      part(2);right();right();draw();right();right();assert(page("Connection"));pick("Remove motion");
      assert(!std::strcmp(footerRight(),"Remove \x1a")&&scene.rowColor[scene.selected]);
      right();assert(page("Control motion")&&sound.patch.routes[1].source==W::SourceCount&&sound.patch.modifiers[3].source==W::SourceCount&&W::valid(sound.patch));
      draw();assert(!std::strcmp(scene.lines[6],"+ Add motion")&&!std::strcmp(footerLeft(),"Motion removed"));
      undo();assert(!std::memcmp(&sound.patch,&before,sizeof(before)));
    }
    // While a depth rests on zero the footer says what letting go does.
    reopen();sound.patch.routes[1]={W::Velocity,W::Cutoff,655};
    part(2);right();right();right();draw();assert(!std::strcmp(footerLeft(),"\x1b Done"));
    down();draw();assert(!sound.patch.routes[1].depth&&!std::strcmp(footerLeft(),"\x1b Remove"));
    up();draw();assert(!std::strcmp(footerLeft(),"\x1b Done"));down();left();assert(sound.patch.routes[1].source==W::SourceCount);
    home();
  }
  // A bypassed FX connection waits in the session: its depth can be changed,
  // and it can be removed, without it playing in between.
  {
    const unsigned t=unsigned(SynthFx::target(25)),c=W::kRackConnection+t*SynthFx::kSources+3;
    const auto word=[&]{return sound.effects.routes[t][3];};
    const auto start=[&]{
      reopen();sound.patch.routes[0]={};sound.patch.routes[0].source=W::SourceCount;sound.effects.order[0]=SynthFx::kEnsemble;sound.effects.routes[t][3]=20000;
      assert(W::setWord(sound.patch,W::kMatrixBase,W::modifierKey(c,W::Pedal,0))&&W::setWord(sound.patch,W::kMatrixBase+1,32768+9000));
      part(5);for(unsigned i=0;i<4;++i)down();right();assert(page("All motion"));click();assert(!word());draw();assert(!std::strcmp(scene.values[1],"+31% off"));
    };
    const auto& m=sound.patch.modifiers[0];
    // Held and let go, it is still there, off, with its modifier.
    start();right();left();draw();assert(!word()&&!std::strcmp(scene.values[1],"+31% off")&&m.source==W::Pedal);
    right();up();up();left();draw();assert(!word()&&!std::strcmp(scene.values[1],"+33% off"));
    click();assert(word()==20000+2*655&&m.source==W::Pedal);
    // Taken to zero, it goes.
    start();right();lean(0,kFull,1200);for(unsigned i=0;i<200&&std::strcmp(footerLeft(),"\x1b Remove");++i){up();draw();}
    left();draw();assert(!word()&&!scene.lines[1][0]&&m.source==W::SourceCount);
    // Remove motion takes it from the list; Undo brings it back, switched on.
    start();right();right();assert(page("Connection"));for(unsigned i=0;i<12;++i)down();draw();
    assert(!std::strcmp(scene.lines[scene.selected],"Remove motion"));right();draw();
    assert(page("All motion")&&!word()&&!scene.lines[1][0]&&m.source==W::SourceCount);
    home();click();down();right();left();assert(word()==20000&&m.source==W::Pedal&&W::valid(sound.patch));
    // The fader's centre key too.
    start();sound.keys=true;assert(SoundEditor::keyPress(sound,SoundEditor::faderKey(4,0),now)==Result::Changed);sound.keys=false;
    draw();assert(!word()&&!scene.lines[1][0]&&m.source==W::SourceCount);
    home();
  }
  // Scroll across the patch/rack boundary, including a sparse high slot.
  {
    reopen();
    for(unsigned i=1;i<=10;++i)sound.patch.routes[i]={W::TiltX,W::Resonance,1000};
    sound.patch.routes[W::kRoutes-1]={W::TiltY,W::Cutoff,2000};
    sound.effects.routes[SynthFx::target(25)][3]=20000;
    part(5);sound.fxReads=0;draw();assert(sound.fxReads==1);
    assert(!std::strcmp(scene.values[10],"13 \x10"));
    for(unsigned i=0;i<4;++i)down();right();
    for(unsigned i=0;i<12;++i)down();
    draw();
    assert(scene.selected==10&&!std::strcmp(scene.lines[10],"Joy\x1a" "Ens width"));
    assert(std::strstr(scene.lines[9],"Cutoff"));
    home();
  }
  // FX connections: bypass holds the depth in the session while the board gets
  // 0; their modifiers read only the global sources.
  {
    reopen();sound.effects.order[0]=SynthFx::kEnsemble;const unsigned t=unsigned(SynthFx::target(25));sound.effects.routes[t][3]=20000;
    part(5);for(unsigned i=0;i<4;++i)down();right();assert(page("All motion"));
    sound.fxReads=0;draw();
    // Count once and walk visible rows once, plus depth and bypass reads.
    assert(sound.fxReads<=6);
    assert(!std::strcmp(scene.lines[2],"Joy\x1a" "Ens width"));
    down();click();assert(sound.effects.routes[t][3]==0);draw();assert(!std::strcmp(scene.lines[2],"Joy\x1a" "Ens width")&&!std::strcmp(scene.values[2],"+31% off"));
    click();assert(sound.effects.routes[t][3]==20000);
    right();right();assert(page("Connection"));down();right();assert(page("Scaled by"));draw();
    assert(!std::strcmp(scene.lines[3],"X tilt")&&!std::strcmp(scene.lines[9],"LFO 2")&&!scene.lines[10][0]);
    for(unsigned i=0;i<4;++i)down();right();
    const unsigned c=W::kRackConnection+t*SynthFx::kSources+3;const auto& m=sound.patch.modifiers[0];
    assert(page("Connection")&&m.source==W::Pedal&&W::connection(m)==c&&W::valid(sound.patch));left();
    up();right();assert(sound.effects.routes[t][3]==0&&m.source==W::Pedal);right();assert(sound.effects.routes[t][3]==20000&&m.source==W::Pedal);
    home();
    // A rack connection takes a range where its source can: the pedal or an
    // LFO, not the stick. Depth, bypass and undo keep it.
    const auto word=[&]{return sound.effects.routes[t][SynthFx::kLfoSource];};
    reopen();sound.effects.routes[t][3]=0;sound.effects.routes[t][SynthFx::kLfoSource]=20000;
    part(5);for(unsigned i=0;i<4;++i)down();right();assert(page("All motion"));down();right();right();assert(page("Connection"));
    down();draw();assert(!std::strcmp(scene.lines[7],"Range")&&!std::strcmp(scene.values[7],"As LFO"));
    right();up();up();left();assert(word()==Modulation::depthWord(20000,Modulation::Unipolar));
    up();right();assert(!word());down();draw();assert(!std::strcmp(scene.values[7],"Unipolar"));up();right();assert(word()==Modulation::depthWord(20000,Modulation::Unipolar));
    left();right();up();assert(word()==Modulation::depthWord(20655,Modulation::Unipolar));
    home();
  }

  // The FX rack: a click switches an effect, right opens it, its values can take the rack's sources.
  {
    const auto clickHint=[](const char* hint){
      assert(!std::strcmp(footerLeft(),"\x1b Back")&&!std::strcmp(footerRight(),"Open \x1a"));
      for(unsigned i=0;i<art.labels;++i)if(art.label[i].y==MenuDisplay::kFooterY&&!std::strcmp(art.label[i].text,hint))return;
      assert(false&&"Missing FX click action");
    };
    reopen();part(4);sound.fxReads=0;draw();assert(sound.fxReads==2);clickHint("Add");assert(!std::strcmp(scene.lines[6],"Distortion")&&!(scene.toggleOn&(1u<<6))&&scene.rowColor[6]);
    click();assert(sound.effects.order[0]==1&&!sound.effects.order[1]);draw();clickHint("Off");assert(scene.toggleOn&(1u<<6));
    down();click();assert(sound.effects.order[1]==2);
    sound.fxReads=0;draw();assert(sound.fxReads==2); // One view for the list, one for the picture.
    // Off keeps its place in the rack: it is bypassed.
    up();click();assert(sound.effects.order[0]==1&&SynthFx::bypassed(sound.effects.values[SynthFx::kEqRow4][SynthFx::kBypass],1));draw();clickHint("On");assert(!(scene.toggleOn&(1u<<6)));
    click();assert(!SynthFx::bypassed(sound.effects.values[SynthFx::kEqRow4][SynthFx::kBypass],1));
    down();right();assert(page("Reverb"));draw();assert(!std::strcmp(scene.lines[6],"On")&&!std::strcmp(scene.lines[7],"Order")&&!std::strcmp(scene.values[7],"2 of 2")&&!std::strcmp(scene.lines[8],"Amount"));
    down();down();right();const uint16_t amount=sound.effects.values[1][0];up();assert(sound.effects.values[1][0]==amount+655);
    right();assert(page("Control motion"));right();assert(page("Add motion"));draw();
    assert(!std::strcmp(scene.lines[3],"X tilt")&&!std::strcmp(scene.lines[8],"Mod Spring")&&!std::strcmp(scene.lines[9],"LFO 2"));
    down();down();right();assert(page("Control motion")&&sound.effects.routes[SynthFx::target(4)][2]==16384);
    lean(0,kFull,800);left();draw();
    home();
    // The rack's own gains are rows of the FX page.
    part(4);for(unsigned i=0;i<SynthFx::kEffects+1;++i)down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Output gain")&&!std::strcmp(scene.values[scene.selected],"0.0dB"));
    home();
  }
  // The Delay, the ninth effect: its rows, and Sync, a switch that turns Time
  // into a choice of note lengths, one a flick.
  {
    reopen();for(auto& id:sound.effects.order)id=0;sound.effects.values[SynthFx::kEqRow4][SynthFx::kBypass]=0;
    part(4);for(unsigned i=0;i<SynthFx::kDelay-1;++i)down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Delay"));
    click();assert(sound.effects.order[0]==SynthFx::kDelay&&!sound.effects.order[1]);
    right();assert(page("Delay"));draw();
    assert(!std::strcmp(scene.lines[6],"On")&&!std::strcmp(scene.lines[7],"Order")&&!std::strcmp(scene.values[7],"1 of 1"));
    assert(!std::strcmp(scene.lines[8],"Time")&&!std::strcmp(scene.values[8],"300ms")&&!std::strcmp(scene.lines[9],"Sync"));
    const auto timeReads=[](const char* text){draw();for(unsigned i=0;i<MenuDisplay::kRows;++i)if(!std::strcmp(scene.lines[i],"Time"))return !std::strcmp(scene.values[i],text);return false;};
    // A flick right on Sync switches it on: the same Time now reads as a note length.
    const uint16_t time=sound.effects.values[SynthFx::kDelayRow][SynthFx::kDelayTime];
    down();down();down();right();assert(sound.effects.values[SynthFx::kDelayRow2][SynthFx::kDelaySync]==1&&sound.effects.values[SynthFx::kDelayRow][SynthFx::kDelayTime]==time);
    assert(timeReads("1/8 dot"));
    // Each flick on Time moves one note length and stops at the last.
    up();right();up();assert(sound.effects.values[SynthFx::kDelayRow][SynthFx::kDelayTime]==SynthFx::delayDivisionWord(9)&&timeReads("1/4"));
    down();down();assert(timeReads("1/4 trip"));
    for(unsigned i=0;i<20;++i)up();assert(sound.effects.values[SynthFx::kDelayRow][SynthFx::kDelayTime]==SynthFx::delayDivisionWord(SynthFx::kDelayDivisions)&&timeReads("1 bar"));
    left();down();right();assert(!sound.effects.values[SynthFx::kDelayRow2][SynthFx::kDelaySync]);
    // Its knobs take motion like any other effect's: Feedback, from LFO 1.
    down();right();right();assert(page("Control motion"));right();assert(page("Add motion"));
    down();down();right();assert(page("Control motion")&&sound.effects.routes[SynthFx::target(SynthFx::kDelayRow*4+SynthFx::kDelayFeedbackValue)][2]==16384);
    home();
  }

  // The Delay's sides, three centred knobs. Ping-pong bounces the repeats, as far as it is turned.
  // Offset makes one side late, Skew makes one side's repeats take longer;
  // both are stored about their middle, so an earlier sound has neither.
  {
    reopen();for(auto& id:sound.effects.order)id=0;sound.effects.values[SynthFx::kEqRow4][SynthFx::kBypass]=0;
    for(auto& v:sound.effects.values[SynthFx::kDelayRow2])v=0;
    sound.effects.values[SynthFx::kDelayRow][SynthFx::kDelayTime]=SynthFx::kDelayDefaults[0];
    part(4);for(unsigned i=0;i<SynthFx::kDelay-1;++i)down();click();right();assert(page("Delay"));
    const auto* side=sound.effects.values[SynthFx::kDelayRow2];
    const auto reads=[](const char* name,const char* text){draw();for(unsigned i=0;i<MenuDisplay::kRows;++i)if(!std::strcmp(scene.lines[i],name))return !std::strcmp(scene.values[i],text);return false;};
    const auto shown=[](const char* name){draw();for(unsigned i=0;i<MenuDisplay::kRows;++i)if(!std::strcmp(scene.lines[i],name))return std::string(scene.values[i]);return std::string();};
    for(unsigned i=0;i<7;++i)down();
    // Off in the middle; up starts the bounce on the right, down on the left, and it stops at the middle on the way across.
    assert(reads("Ping-pong","Off")&&!side[SynthFx::kDelayPingPong]);
    right();for(unsigned i=0;i<25;++i)up();assert(SynthFx::delayPingPongTurn(side[SynthFx::kDelayPingPong])>.49f&&reads("Ping-pong","R 50%"));
    // Its ends are the words that meant Ping-pong L and R up to 1.0.10.
    for(unsigned i=0;i<30;++i)up();assert(side[SynthFx::kDelayPingPong]==SynthFx::kDelayPingPongRight&&reads("Ping-pong","R 100%"));
    for(unsigned i=0;i<51;++i)down();assert(!side[SynthFx::kDelayPingPong]&&reads("Ping-pong","Off"));
    down();assert(SynthFx::delayPingPongTurn(side[SynthFx::kDelayPingPong])<0&&reads("Ping-pong","L 2%"));
    for(unsigned i=0;i<55;++i)down();assert(side[SynthFx::kDelayPingPong]==SynthFx::kDelayPingPongLeft&&reads("Ping-pong","L 100%"));
    // A sound from before the knob reads at the end it was on, and moves from there.
    sound.effects.values[SynthFx::kDelayRow2][SynthFx::kDelayPingPong]=2;assert(reads("Ping-pong","R 100%"));
    down();assert(reads("Ping-pong","R 98%"));
    sound.effects.values[SynthFx::kDelayRow2][SynthFx::kDelayPingPong]=0;
    // Offset: off in the middle; up delays the right side, down the left, and it stops at the middle on the way across.
    left();down();assert(reads("Offset","Off")&&!side[SynthFx::kDelayOffset]);
    right();up();up();assert(SynthFx::delayTurn(side[SynthFx::kDelayOffset])>0&&shown("Offset").rfind("R ",0)==0);
    down();down();assert(!side[SynthFx::kDelayOffset]&&reads("Offset","Off"));
    down();assert(SynthFx::delayTurn(side[SynthFx::kDelayOffset])<0&&shown("Offset").rfind("L ",0)==0);
    up();assert(!side[SynthFx::kDelayOffset]);
    // Skew, free: the same in the middle; up makes the right side's repeats take longer, and reads that side's time.
    left();down();assert(reads("Skew","Same")&&!side[SynthFx::kDelaySkew]);
    right();for(unsigned i=0;i<10;++i)up();assert(SynthFx::delayTurn(side[SynthFx::kDelaySkew])>0&&reads("Skew","R 312ms"));
    for(unsigned i=0;i<20;++i)down();assert(SynthFx::delayTurn(side[SynthFx::kDelaySkew])<0&&reads("Skew","L 312ms"));
    for(unsigned i=0;i<10;++i)up();assert(!side[SynthFx::kDelaySkew]&&reads("Skew","Same"));
    // With Sync on, Time (300 ms) is a dotted eighth and each flick of Skew is the next note length: a quarter, then a half triplet.
    left();for(unsigned i=0;i<6;++i)up();right();assert(side[SynthFx::kDelaySync]==1);
    for(unsigned i=0;i<6;++i)down();assert(reads("Skew","Same"));
    right();up();assert(side[SynthFx::kDelaySkew]==SynthFx::delaySkewStepWord(4)&&reads("Skew","R 1/4"));
    up();assert(reads("Skew","R 1/2 trip"));up();up();assert(side[SynthFx::kDelaySkew]==SynthFx::delaySkewStepWord(6)&&reads("Skew","R 1/4 dot"));
    for(unsigned i=0;i<4;++i)down();assert(side[SynthFx::kDelaySkew]==SynthFx::delaySkewStepWord(2)&&reads("Skew","L 1/4"));
    up();assert(!side[SynthFx::kDelaySkew]&&reads("Skew","Same"));
    assert(MusicalSpi::validFxValues(sound.effects));
    home();
  }

  // Order, on an effect's page: its place in the rack. Up plays it later, down
  // earlier; the others close up, keeping their own order, and one Undo takes it back.
  {
    const auto order=[]{std::string out;for(const uint8_t id:sound.effects.order){if(!id)break;out+=char('0'+id);}return out;};
    const auto rack=[](std::initializer_list<uint8_t> ids){unsigned n=0;for(const uint8_t id:ids)sound.effects.order[n++]=id;};
    reopen();rack({4,1,2,7});sound.effects.values[SynthFx::kEqRow4][SynthFx::kBypass]=1u<<1; // Reverb is off, in its place.
    const auto values=sound.effects;
    part(4);down();right();assert(page("Reverb"));down();draw();assert(!std::strcmp(scene.lines[7],"Order")&&!std::strcmp(scene.values[7],"3 of 4"));
    assert(!std::strcmp(footerRight(),"Edit \x1a"));
    right();up();assert(order()=="4172");up();assert(order()=="4172"); // The end of the rack.
    down();down();down();assert(order()=="2417");down();assert(order()=="2417");
    draw();assert(!std::strcmp(scene.values[7],"1 of 4")&&scene.edited==scene.selected);left();
    assert(!std::memcmp(sound.effects.values,values.values,sizeof(values.values))&&!std::memcmp(sound.effects.routes,values.routes,sizeof(values.routes)));
    // The fader keys: a key for each place.
    sound.keys=true;assert(SoundEditor::keyPress(sound,SoundEditor::faderKey(2,0),now)==Result::Changed&&order()=="4127");
    SoundEditor::keyPress(sound,SoundEditor::faderKey(4,0),now);assert(order()=="4127");sound.keys=false;
    home();click();draw();assert(!std::strcmp(scene.values[5],"FX order"));
    down();right();assert(order()=="2417");right();assert(order()=="4127");left();
    // An effect that is not in the rack has no place: the row says how to give it one.
    part(4);right();assert(page("Distortion"));left();for(unsigned i=0;i<2;++i)down();right();assert(page("Volume Steps"));
    down();draw();assert(!std::strcmp(scene.values[7],"-"));const std::string was=order();
    right();draw();assert(scene.edited<0&&!std::strcmp(footerLeft(),"Turn it on first")&&order()==was);
    up();right();down();rest(200);draw();assert(!std::strcmp(scene.values[7],"5 of 5")&&order()==was+"3");
    // A busy link moves nothing.
    sound.busy=true;right();down();assert(order()==was+"3");sound.busy=false;
    home();
  }

  // Rack-only edits, including changes from Sync, count just like patch words.
  {
    reopen();part(4);click();home();click();rest(150);draw();
    assert(page("Sound")&&!std::strcmp(scene.lines[3],"Edited"));
    down();right();rest(150);draw();assert(!sound.effects.order[0]&&!scene.lines[3][0]);
    ++sound.effects.steps[1];rest(150);draw();assert(!std::strcmp(scene.lines[3],"Edited"));
    --sound.effects.steps[1];rest(150);draw();assert(!scene.lines[3][0]);
  }

  // Undo steps back one gesture; the sound menu opens from the hexagon's centre.
  {
    reopen();const W::Patch opened=sound.patch;
    part(2);right();up();up();up();left();down();right();up();left();
    assert(word(W::Cutoff)==opened.parameters[W::Cutoff]&&word(W::Resonance)==opened.parameters[W::Resonance]+655); // Cutoff was already full.
    sound.patch=opened;sound.patch.parameters[W::Cutoff]=30000;reopen();sound.patch.parameters[W::Cutoff]=30000;SoundEditor::close();assert(SoundEditor::open(sound,now));rest();
    const W::Patch start=sound.patch;
    part(2);right();up();up();up();left();down();right();up();left();home();
    assert(word(W::Cutoff)==30000+3*655&&word(W::Resonance)==start.parameters[W::Resonance]+655);
    click();assert(page("Sound"));draw();assert(!std::strcmp(scene.lines[4],"Compare")&&!std::strcmp(scene.lines[5],"Undo")&&!std::strcmp(scene.values[5],"Resonance")&&!std::strcmp(scene.lines[3],"Edited"));
    down();right();assert(word(W::Resonance)==start.parameters[W::Resonance]&&word(W::Cutoff)==30000+3*655);
    draw();assert(!std::strcmp(scene.values[5],"Cutoff"));
    right();assert(!std::memcmp(&sound.patch,&start,sizeof(start)));
    right();draw();assert(!std::strcmp(footerLeft(),"Nothing to undo"));
    // Surprise me changes the sound and one Undo brings all of it back.
    down();right();rest(200);assert(std::memcmp(&sound.patch,&start,sizeof(start))&&W::valid(sound.patch));
    up();right();rest(200);assert(!std::memcmp(&sound.patch,&start,sizeof(start)));
    // Start fresh keeps the table and attack sample words.
    sound.patch.parameters[W::TableLow]=0x1234;sound.patch.parameters[W::TableHigh]=0x5678;sound.patch.parameters[W::Detune]=60000;
    const W::Patch custom=sound.patch;
    for(unsigned i=0;i<3;++i)down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Start fresh"));
    right();rest(200);assert(word(W::TableLow)==0x1234&&word(W::TableHigh)==0x5678&&word(W::Detune)==W::initial().parameters[W::Detune]);
    for(unsigned i=0;i<3;++i)up();right();rest(200);assert(!std::memcmp(&sound.patch,&custom,sizeof(custom)));
    // Compare plays the sound as it was opened, and leaving the menu brings the edits back.
    left();part(2);right();down();down();left();home();const W::Patch edited=sound.patch;click();
    draw();assert(!scene.crumb[0]&&!std::strcmp(scene.values[MenuDisplay::kFooter],"Original \x1a"));
    right();draw();assert(!std::strcmp(scene.values[MenuDisplay::kFooter],"Edits \x1a"));
    rest(200);assert(sound.patch.parameters[W::Cutoff]==start.parameters[W::Cutoff]);draw();assert(!std::strcmp(scene.values[4],"As opened"));
    left();rest(200);assert(page("Hex")&&!std::memcmp(&sound.patch,&edited,sizeof(edited)));
    // Save and Close hand back to the menu.
    click();for(unsigned i=0;i<3;++i)down();assert(right()==Result::Save);
    for(unsigned i=0;i<3;++i)down();assert(right()==Result::Close);
  }

  // A sound at the DSP limit refuses what would not fit, says so, and keeps its value.
  {
    reopen();
    sound.patch.parameters[W::Unison]=W::optionValue(W::Unison,6);sound.patch.parameters[W::Resonator]=W::optionValue(W::Resonator,W::ResonatorBell);
    sound.patch.parameters[W::BodyMotion]=W::optionValue(W::BodyMotion,W::BodyCrossfade);sound.patch.parameters[W::DriveMode]=W::optionValue(W::DriveMode,W::DriveFold);
    sound.patch.parameters[W::WarpMode]=W::optionValue(W::WarpMode,W::WarpDuty);sound.patch.parameters[W::Osc2Level]=30000;sound.patch.parameters[W::Osc2Shape]=W::kOsc2LinkedTable;
    if(sound.load()<=100){
      // Find a step up that the estimate refuses.
      part(4);unsigned refused=0;
      for(unsigned i=0;i<8&&!refused;++i){const unsigned before=sound.rackEdits;click();draw();if(sound.rackEdits==before&&!std::strcmp(footerLeft(),"DSP budget full"))refused=i+1;down();}
      assert(refused);home();
    }
    // A busy link is not a refusal: the value is simply tried again.
    part(2);right();sound.busy=true;const uint16_t cutoff=word(W::Cutoff);lean(0,kFull,300);assert(word(W::Cutoff)==cutoff);
    sound.busy=false;lean(0,kFull,300);assert(word(W::Cutoff)<cutoff);
    left();home();
  }

  // Key controls: seven lit keys jump between the parts and one row is a fader
  // for the control in focus. Off until the player turns it on.
  {
    using SoundEditor::kFlowerKeys;using SoundEditor::kFlowerCentre;using SoundEditor::kFaderFirst;using SoundEditor::kFaderKeys;
    reopen();
    uint8_t keys[SoundEditor::kControlKeys];uint16_t colors[SoundEditor::kControlKeys];
    const auto press=[&](unsigned key){const Result r=SoundEditor::keyPress(sound,key,now);rest();return r;};
    const auto lights=[&]{return SoundEditor::keyLights(sound,keys,colors);};
    const auto fader=[&](unsigned i){return unsigned(kFaderFirst)+i;};
    // The fader's lit keys as bits: the bar or the chosen option, then every key that shows anything.
    const auto bar=[&](uint16_t accent){lights();unsigned bits=0;for(unsigned i=0;i<kFaderKeys;++i)if(colors[7+i]==accent)bits|=1u<<i;return bits;};
    const auto shown=[&]{lights();unsigned bits=0;for(unsigned i=0;i<kFaderKeys;++i)if(colors[7+i])bits|=1u<<i;return bits;};
    // Off: no key is borrowed and a press does nothing.
    assert(!sound.keys&&lights()==0);
    for(unsigned key=0;key<133;++key)assert(press(key)==Result::None);
    assert(page("Hex")&&sound.edits==0);
    // The switch is a row of the sound menu and is the host's saved preference.
    click();for(unsigned i=0;i<5;++i)down();draw();
    assert(!std::strcmp(scene.lines[scene.selected],"Key controls")&&!std::strcmp(scene.values[scene.selected],"Off")&&!std::strcmp(footerRight(),"Toggle \x1a"));
    assert(right()==Result::Changed&&sound.keys);draw();
    assert(!std::strcmp(scene.values[scene.selected],"On")&&(scene.toggleOn&(1u<<scene.selected))&&page("Sound"));
    left();assert(page("Hex"));
    // Sixteen keys, none twice: the flower's six in the parts' colours, its centre, and the fader row.
    assert(lights()==SoundEditor::kControlKeys&&SoundEditor::kControlKeys==16);
    for(unsigned i=0;i<16;++i){assert(keys[i]<133);for(unsigned k=0;k<i;++k)assert(keys[k]!=keys[i]);}
    uint16_t resting[6];
    for(unsigned i=0;i<6;++i){assert(keys[i]==kFlowerKeys[i]&&colors[i]);resting[i]=colors[i];}
    assert(keys[6]==kFlowerCentre&&colors[6]);const uint16_t centre=colors[6];
    // The ring of playable keys the host dims is no control key.
    for(const uint8_t ring:SoundEditor::kFlowerRing)for(unsigned i=0;i<16;++i)assert(keys[i]!=ring);
    for(unsigned i=0;i<kFaderKeys;++i)assert(keys[7+i]==fader(i));
    assert(!shown()); // Nothing is in focus on the hexagon.
    // A key that is not one of them still does nothing.
    assert(press(60)==Result::None&&page("Hex"));
    // Each outer key goes straight to its part, from the hexagon or from another part, and is the bright one there.
    const char* names[6]={"Wave","Mixer","Filter","Amp","FX","Motion"};
    for(unsigned i=0;i<6;++i){
      const uint8_t view=SoundEditor::view();
      assert(press(kFlowerKeys[i])==Result::Changed&&page(names[i])&&SoundEditor::view()!=view&&SoundEditor::move()==(i?0:1));
      draw();lights();
      for(unsigned k=0;k<6;++k)assert(k==i?colors[k]==MenuDisplay::accent(scene.section)&&colors[k]!=resting[k]:colors[k]==resting[k]);
    }
    // However the board is held, each part's key lies toward its part on the screen's hexagon.
    {const struct{uint8_t key;double x,y;} places[]={{10,-.5,-.866},{11,.5,-.866},{19,-1,0},{21,1,0},{29,-.5,.866},{30,.5,.866}};
     for(unsigned turn=0;turn<4;++turn){
       sound.turn=turn;assert(lights()==16);unsigned used=0;
       for(unsigned i=0;i<6;++i){
         const auto* at=std::find_if(std::begin(places),std::end(places),[&](const auto& p){return p.key==keys[i];});assert(at!=std::end(places));
         used|=1u<<(at-places);double x=at->x,y=at->y;for(unsigned q=0;q<turn;++q){const double t=x;x=-y;y=t;} // As the board turns clockwise.
         const double a=i*3.14159265/3,along=x*std::sin(a)-y*std::cos(a),across=x*std::cos(a)+y*std::sin(a);
         assert(std::abs(along-(turn&1?1:.866))<.001&&std::abs(across-(turn&1?0:.5))<.001);
         assert(press(keys[i])!=Result::None&&page(names[i]));
       }
       assert(used==63);
     }
     sound.turn=0;for(unsigned i=0;i<6;++i)press(kFlowerKeys[i]);draw();lights();}
    // A jump lets go of a held value, and Back still leads to the hexagon.
    press(kFlowerKeys[2]);right();draw();assert(scene.edited==6);
    press(kFlowerKeys[0]);draw();assert(page("Wave")&&scene.edited<0);
    left();assert(page("Hex"));
    // From a page under a part, the part's own key returns to its page with the row kept.
    press(kFlowerKeys[0]);for(unsigned i=0;i<4;++i)down();right();assert(page("Unison"));
    assert(press(kFlowerKeys[0])==Result::Changed&&page("Wave")&&SoundEditor::move()==-1);draw();assert(!std::strcmp(scene.lines[scene.selected],"Unison"));
    // The centre opens the sound menu over the page in view; the key again, or Back, returns there.
    press(kFlowerCentre);assert(page("Sound"));lights();assert(colors[6]!=centre&&colors[6]!=0xffff&&(colors[6]>>11)>(centre>>11)&&colors[0]!=resting[0]);
    press(kFlowerCentre);assert(page("Wave")&&SoundEditor::move()==-1);
    press(kFlowerCentre);left();assert(page("Wave"));
    // The fader. A value: key i of nine sets i eighths of the range and the bar reaches that key.
    press(kFlowerKeys[2]);draw();assert(!std::strcmp(scene.lines[scene.selected],"Cutoff"));
    const uint16_t amber=MenuDisplay::accent(scene.section);
    for(const unsigned i:{0u,3u,8u,5u}){
      assert(press(fader(i))==Result::Changed&&word(W::Cutoff)==(i*65535u+4)/8);
      assert(bar(amber)==(2u<<i)-1&&shown()==0x1ff); // The rest of the row is a faint track.
    }
    // Each press is one undo step.
    press(kFlowerCentre);down();right();assert(word(W::Cutoff)==65535);press(kFlowerCentre);assert(page("Filter"));
    // The stick still edits the same value, and a lean in progress carries on from the key's value.
    right();step(0,-kFull);press(fader(2));assert(word(W::Cutoff)==16384);
    lean(0,-kFull,400);assert(word(W::Cutoff)>16384+6000&&word(W::Cutoff)<60000);left();
    // While a pad is grabbed the fader is its X control, whatever row was selected.
    down();const uint16_t resonance=word(W::Resonance);click();draw();assert(scene.selected<0);
    press(fader(4));assert(word(W::Cutoff)==32768&&word(W::Resonance)==resonance&&bar(amber)==0x1f);
    // However the board is held it runs left to right or bottom to top as the player sees it: the
    // row's keys, turned with the board, set and light the steps in that order.
    for(unsigned turn=0;turn<4;++turn){
      sound.turn=turn;
      for(int i=0;i<int(kFaderKeys);++i){
        int x=i-4,y=-7;for(unsigned q=0;q<turn;++q){const int t=x;x=-y;y=t;}
        const unsigned step=unsigned(4+(turn&1?-y:x));press(fader(unsigned(i)));
        assert(std::abs(int(word(W::Cutoff))-int(step*65535/8))<=1&&bar(amber)==(2u<<step)-1&&keys[7+step]==fader(unsigned(i)));
      }
    }
    sound.turn=0;press(fader(4));
    click();draw();assert(!std::strcmp(scene.lines[scene.selected],"Resonance"));
    press(fader(2));assert(word(W::Resonance)==16384&&word(W::Cutoff)==32768);
    // A value whose middle means "none" grows from the centre key, which sets exactly none.
    down();down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Amount"));
    press(fader(4));assert(word(W::FilterGain)==32768&&bar(amber)==0x010);
    press(fader(6));assert(word(W::FilterGain)==49152&&bar(amber)==0x070);
    press(fader(1));assert(word(W::FilterGain)==8192&&bar(amber)==0x01e&&shown()==0x1ff);
    // A choice lights one key per option, the chosen one brightest; a key past them does nothing.
    up();draw();assert(!std::strcmp(scene.lines[scene.selected],"Mode"));
    assert(shown()==0x0ff&&bar(amber)==1u<<W::option(W::FilterMode,word(W::FilterMode)));
    press(fader(2));assert(W::option(W::FilterMode,word(W::FilterMode))==2&&bar(amber)==0x004);
    {const unsigned edits=sound.edits;press(fader(8));assert(sound.edits==edits&&W::option(W::FilterMode,word(W::FilterMode))==2);}
    press(fader(7));assert(W::option(W::FilterMode,word(W::FilterMode))==7);
    // A switch is Off then On.
    for(unsigned i=0;i<4;++i)down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Filter"));
    assert(shown()==0x003&&bar(amber)==0x002);
    press(fader(0));assert(W::option(W::FilterBypass,word(W::FilterBypass))==1&&bar(amber)==0x001);
    {const unsigned edits=sound.edits;press(fader(0));assert(sound.edits==edits);}
    press(fader(1));assert(W::option(W::FilterBypass,word(W::FilterBypass))==0);
    // A link has no value: the row goes dark.
    down();draw();assert(!std::strcmp(scene.lines[scene.selected],"Drive")&&!shown());
    {const unsigned edits=sound.edits;press(fader(3));assert(sound.edits==edits&&page("Filter"));}
    // A ratio's number: the keys are 1 to 9.
    press(kFlowerKeys[0]);for(unsigned i=0;i<5;++i)down();right();assert(page("Pitch"));
    assert(shown()==0x1ff&&bar(MenuDisplay::accent(MenuDisplay::Section::Scale))==0x001);
    press(fader(2));assert(word(W::CarrierRatioNum)==3&&word(W::CarrierRatioDen)==1);
    right();right();press(fader(1));assert(word(W::CarrierRatioDen)==2&&word(W::CarrierRatioNum)==3);left();
    // An effect in the FX list is a switch too.
    press(kFlowerKeys[4]);assert(page("FX")&&!sound.effects.order[0]);
    press(fader(1));assert(sound.effects.order[0]==1);
    press(fader(0));assert(sound.effects.order[0]==1&&SynthFx::bypassed(sound.effects.values[SynthFx::kEqRow4][SynthFx::kBypass],1));
    // A route's depth: the centre key is zero and each key either side is a quarter.
    press(kFlowerKeys[2]);right();right();assert(page("Control motion"));right();assert(page("Add motion"));right();assert(page("Control motion"));
    int slot=-1;for(unsigned i=0;i<W::kRoutes;++i)if(sound.patch.routes[i].source==W::Velocity&&sound.patch.routes[i].destination==W::Cutoff)slot=int(i);
    assert(slot>=0&&sound.patch.routes[slot].depth==16384);draw();assert(scene.edited==6);
    const uint16_t rose=MenuDisplay::accent(MenuDisplay::Section::Colors);
    assert(bar(rose)==0x030&&shown()==0x1ff);
    press(fader(8));assert(sound.patch.routes[slot].depth==65536&&bar(rose)==0x1f0);
    press(fader(0));assert(sound.patch.routes[slot].depth==-65536&&bar(rose)==0x01f);
    press(fader(3));assert(sound.patch.routes[slot].depth==-16384&&bar(rose)==0x018);
    // Held by the stick, a route at zero stays listed until it is let go.
    press(fader(4));assert(sound.patch.routes[slot].depth==0&&sound.patch.routes[slot].source==W::Velocity);draw();assert(scene.edited==6&&bar(rose)==0x010);
    left();assert(sound.patch.routes[slot].source==W::SourceCount);
    // Not held, the centre key removes it at once.
    right();right();assert(page("Control motion"));left();draw();assert(scene.edited<0&&!std::strcmp(scene.lines[6],"Velocity"));
    press(fader(6));assert(sound.patch.routes[slot].depth==32768);
    // On a connection's page the fader switches it on and off, sets a
    // modifier's depth from the centre, and the centre removes it.
    {right();right();assert(page("Connection"));press(fader(0));assert(sound.patch.routes[slot].bypassed);press(fader(1));assert(!sound.patch.routes[slot].bypassed);
     // On the Curve row the keys pick Linear or Curve 1-4.
     down();press(fader(3));assert(W::routeCurve(sound.patch,slot)==3);press(fader(0));assert(W::routeCurve(sound.patch,slot)==0&&W::valid(sound.patch));
     // On Range, Unipolar or Bipolar.
     down();press(fader(1));assert(W::routeRange(sound.patch,slot)==Modulation::Bipolar);press(fader(0));assert(!W::routeRange(sound.patch,slot)&&W::valid(sound.patch));
     down();right();down();right();const auto& m=sound.patch.modifiers[0];assert(m.source==W::Pressure);left();
     press(fader(8));assert(m.depth==W::kModifierUnity);press(fader(2));assert(m.depth==-W::kModifierUnity/2-1||m.depth==-W::kModifierUnity/2);
     press(fader(4));assert(m.source==W::SourceCount);left();assert(page("Control motion"));}
    press(fader(4));assert(sound.patch.routes[slot].source==W::SourceCount);draw();
    assert(!std::strcmp(footerLeft(),"Motion removed")&&!std::strcmp(scene.lines[6],"+ Add motion")&&!shown());
    // Every page still draws with the keys lit, and the lights never name a key twice or leave the board.
    for(unsigned i=0;i<6;++i){
      press(kFlowerKeys[i]);
      for(unsigned r=0;r<12;++r){draw();assert(lights()==16);press(fader(r%kFaderKeys));draw();down();}
      click();draw();press(fader(7));draw();lights();click();
    }
    assert(W::valid(sound.patch));
    // Switched off again from the sound menu: every key is the layout's.
    press(kFlowerCentre);assert(page("Sound"));for(unsigned i=0;i<5;++i)down();right();assert(!sound.keys&&lights()==0);
    {const unsigned edits=sound.edits;assert(press(fader(4))==Result::None&&press(kFlowerKeys[1])==Result::None&&press(kFlowerCentre)==Result::None&&sound.edits==edits&&page("Sound"));}
    // A closed editor borrows nothing even with the option on.
    sound.keys=true;SoundEditor::close();assert(lights()==0&&SoundEditor::keyPress(sound,kFlowerCentre,now)==Result::None);
    sound.keys=false;
  }

  // Every page draws within the display list, with and without a key held.
  {
    reopen();sound.effects.order[0]=1;sound.effects.order[1]=2;sound.effects.order[2]=3;sound.effects.order[3]=4;sound.effects.order[4]=5;sound.effects.order[5]=6;sound.effects.order[6]=7;sound.effects.order[7]=8;
    for(unsigned i=2;i<8;++i)sound.patch.routes[i]={uint8_t(i%2?W::Lfo1:W::Pressure),uint8_t(i%2?W::Cutoff:W::Frame+i),4000};
    for(unsigned held=0;held<2;++held){
      sound.in.held=held;sound.in.key=30;sound.in.velocity=.9f;sound.in.pressure=.7f;rest(20);
      for(unsigned p=0;p<6;++p){
        part(p);draw();
        const unsigned rows=12;
        for(unsigned r=0;r<rows;++r){
          draw();const std::string before=SoundEditor::pageName();
          const Result opened=right();draw();
          if(before!=SoundEditor::pageName()){
            // A page under this one: walk it, try its pad, then come back.
            for(unsigned k=0;k<12;++k){draw();right();draw();right();draw();while(before!=SoundEditor::pageName()&&std::string(SoundEditor::pageName())!=scene.lines[0]&&false){}left();draw();if(before==SoundEditor::pageName())break;down();}
            while(before!=SoundEditor::pageName())left();
          }else if(opened==Result::Changed)left();
          click();draw();lean(900,-900,60);draw();click();draw();
          down();
        }
        home();
      }
      click();draw();left();
    }
    sound.knowsFrames=false;reopen();draw();part(0);draw();left();
  }
  // Pickers: the table at the end of Wave, the attack's Sound on its own page.
  // Each opens a list under a picture of what plays: resting on a row plays
  // it, Select keeps it and leaves, Back goes back to what was there.
  {
    reopen();
    auto entry=[](const char* name,uint32_t crc,uint16_t descriptor=0){SoundEditor::Asset a;a.crc=crc;a.descriptor=descriptor;std::strncpy(a.name,name,sizeof(a.name)-1);return a;};
    sound.tables={entry("Classic",0x11),entry("Vowels",0x22)};
    sound.attacks={entry("Bell",0x33,0x4000|800),entry("Wood",0x44,0x8000|900)};
    const auto rowNamed=[](const char* name){for(unsigned i=1;i<MenuDisplay::kFooter;++i)if(!std::strcmp(scene.lines[i],name))return int(i);return -1;};
    const auto traced=[](){return art.traces>=2;};
    part(0);for(unsigned i=0;i<12;++i)down();draw();
    assert(!std::strcmp(scene.lines[scene.selected],"Table")&&!std::strcmp(scene.values[scene.selected],"Basic Shapes"));
    // The list opens on the sound's own table, checked, under the wave it plays.
    right();draw();assert(page("Table")&&!std::strcmp(scene.lines[0],"Table")&&!std::strcmp(scene.crumb,"Wave"));
    assert(scene.soundMarkers&&!std::strcmp(scene.lines[scene.selected],"Basic Shapes")&&scene.confirmed==scene.selected&&traced());
    assert(rowNamed("Classic")>0&&rowNamed("Vowels")>0&&!std::strcmp(footerRight(),"Select \x1a")&&!sound.assetLoads);
    // Passing over a row plays nothing; resting on one plays it.
    down();down();assert(!sound.assetLoads);
    for(unsigned i=0;i<30;++i)step();
    assert(sound.assetLoads==1&&W::tableCrc(sound.patch)==0x22);
    draw();assert(!std::strcmp(scene.lines[scene.selected],"Vowels")&&scene.previewed==scene.selected&&scene.confirmed==rowNamed("Basic Shapes"));
    // While the board fades through a change the footer says so.
    sound.changing=true;draw();assert(!std::strcmp(footerLeft(),"Loading preview..."));sound.changing=false;
    // Back: the table the list opened with plays again.
    left();rest();assert(page("Wave")&&sound.assetLoads==2&&W::tableCrc(sound.patch)==0);
    draw();assert(!std::strcmp(scene.lines[scene.selected],"Table")&&!std::strcmp(scene.values[scene.selected],"Basic Shapes"));
    // Select keeps the row in focus, played or not, and leaves the list.
    right();down();right();rest();assert(page("Wave")&&W::tableCrc(sound.patch)==0x11);
    draw();assert(!std::strcmp(scene.values[scene.selected],"Classic"));
    // Opened again, it is on Classic; a click selects too, and backing out with nothing changed loads nothing.
    right();draw();assert(!std::strcmp(scene.lines[scene.selected],"Classic")&&scene.confirmed==scene.selected);
    {const unsigned loads=sound.assetLoads;left();rest();assert(page("Wave")&&sound.assetLoads==loads);}
    right();up();click();assert(page("Wave")&&W::tableCrc(sound.patch)==0);
    // A list still being read opens on the built-ins and finds its place once known.
    sound.assetsKnown=false;right();draw();assert(page("Table")&&!std::strcmp(scene.lines[scene.selected],"Basic Shapes"));
    sound.assetsKnown=true;rest();draw();assert(rowNamed("Vowels")>0);
    // A flower key leaves the list as Back does.
    down();for(unsigned i=0;i<30;++i)step();assert(W::tableCrc(sound.patch)==0x11);
    sound.keys=true;assert(SoundEditor::keyPress(sound,SoundEditor::kFlowerKeys[1],now)==Result::Changed);
    rest();assert(page("Mixer")&&W::tableCrc(sound.patch)==0);sound.keys=false;
    for(unsigned i=0;i<12&&std::strcmp(scene.lines[scene.selected],"Attack & noise");++i){down();draw();}
    right();draw();
    for(unsigned i=0;i<6&&std::strcmp(scene.lines[scene.selected],"Sound");++i){down();draw();}
    assert(!std::strcmp(scene.values[scene.selected],"Click"));
    // The attack list: the built-ins, then the installed recordings, under the attack's peaks.
    right();draw();assert(page("Attack sound")&&!std::strncmp("Attack & noise",scene.crumb,std::strlen(scene.crumb))&&traced()&&sound.attackPictures);
    assert(rowNamed("Click")==scene.selected&&rowNamed("Tonal pop")>0&&rowNamed("Air puff")>0&&rowNamed("Bell")>0&&rowNamed("Wood")>0);
    // The top and bottom halves mirror each other about the centre line.
    {const auto& a=art.trace[art.traces-2];const auto& b=art.trace[art.traces-1];
     assert(a.count==b.count&&a.base==b.base&&a.bottom==a.base&&b.top==b.base);
     for(unsigned i=0;i<a.count;++i)assert(a.base-art.ys[a.first+i]==art.ys[b.first+i]-b.base);}
    // A built-in attack is a setting: it plays without loading anything.
    down();for(unsigned i=0;i<30;++i)step();
    assert(W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==1&&sound.assetLoads==6);
    down();down();down();for(unsigned i=0;i<30;++i)step();
    assert(sound.assetLoads==7&&W::attackCrc(sound.patch)==0x44&&sound.patch.parameters[W::AttackFrames]==(0x8000|900));
    assert(W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==3);
    draw();assert(!std::strcmp(scene.lines[scene.selected],"Wood")&&scene.previewed==scene.selected);
    // Back restores the click and the recording words it had.
    left();rest();
    assert(page("Attack & noise")&&W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==0&&!W::attackCrc(sound.patch)&&!sound.patch.parameters[W::AttackFrames]);
    // Select Wood; it stays.
    right();for(unsigned i=0;i<4;++i)down();right();rest();
    assert(page("Attack & noise")&&W::attackCrc(sound.patch)==0x44);
    draw();assert(!std::strcmp(scene.values[scene.selected],"Wood"));
    // A built-in chosen over the recording keeps the recording's words, unused.
    right();for(unsigned i=0;i<3;++i)up();right();rest();
    assert(W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==1&&W::attackCrc(sound.patch)==0x44);
    // Choosing that recording again plays it, with nothing to load.
    {const unsigned loads=sound.assetLoads;right();for(unsigned i=0;i<3;++i)down();right();rest();
     assert(W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==3&&sound.assetLoads==loads);}
    // A table played over a held, unused recording leaves the built-in attack playing.
    right();for(unsigned i=0;i<3;++i)up();right();rest();
    home();part(0);for(unsigned i=0;i<12;++i)down();right();down();for(unsigned i=0;i<30;++i)step();
    assert(W::tableCrc(sound.patch)==0x11&&W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==1);
    left();rest();assert(W::tableCrc(sound.patch)==0&&W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==1);
    home();part(1);
    for(unsigned i=0;i<12&&std::strcmp(scene.lines[scene.selected],"Attack & noise");++i){down();draw();}
    right();draw();
    for(unsigned i=0;i<6&&std::strcmp(scene.lines[scene.selected],"Sound");++i){down();draw();}
    right();for(unsigned i=0;i<3;++i)down();right();rest();assert(W::option(W::TransientShape,sound.patch.parameters[W::TransientShape])==3);
    draw();assert(!std::strcmp(scene.values[scene.selected],"Wood"));
    // A sound whose recording is not installed says so; its list checks nothing.
    sound.attacks.pop_back();draw();assert(!std::strcmp(scene.values[scene.selected],"Missing"));
    right();rest();draw();assert(page("Attack sound")&&scene.confirmed<0);left();rest();
    home();
  }
  SoundEditor::close();assert(!SoundEditor::isOpen());
  return 0;
}

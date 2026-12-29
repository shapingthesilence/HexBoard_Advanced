#include <cassert>
#include <algorithm>
#include <vector>
#include <Arduino.h>
#include <SPI.h>
#include <hardware/spi.h>
#include "../src/app/menu_display.h"
#include "../src/app/sketchbook_core.h"
using MenuDisplay::Scene;using MenuDisplay::kFull;
namespace {
// Panel model: each DMA strip lands at the logical rows named by its window:
// the column window after the default quarter-turn remap, the row window in
// the horizontal remaps of a turned picture.
uint16_t panel[128][128];unsigned stripsSent=0,horizontalStrips=0;
void land(){
  const auto& c=SPI1.commands;assert(c.size()>=7);
  const uint8_t* w=c.data()+c.size()-7;
  const bool across=w[1]==0&&w[2]==127;
  assert(w[0]==0x15&&w[3]==0x75&&w[6]==0x5c);
  if(across)assert(w[5]-w[4]+1==MenuDisplay::kStripRows);else assert(w[4]==0&&w[5]==127&&w[2]-w[1]+1==MenuDisplay::kStripRows);
  horizontalStrips+=across;const unsigned top=across?w[4]:w[1];
  assert(SPI1.copy.size()==128*MenuDisplay::kStripRows*2);
  for(unsigned i=0;i<SPI1.copy.size()/2;++i)panel[top+i/128][i%128]=uint16_t(SPI1.copy[2*i]<<8|SPI1.copy[2*i+1]);
  ++stripsSent;SPI1.complete();
}
uint16_t at(unsigned x,unsigned y){return panel[y][x];}
// Finish whatever frame the scene starts, one completed strip per visit.
// A frame's first visit only latches the scene; strips start on the next.
unsigned frame(const Scene& s){
  const unsigned before=stripsSent;
  for(unsigned i=0;i<3&&!SPI1.pending;++i)MenuDisplay::service(s);
  for(unsigned guard=0;SPI1.pending&&guard<64;++guard){land();MenuDisplay::service(s);}
  assert(!SPI1.pending);return stripsSent-before;
}
// Advance time in 1 ms visits, landing every strip.
void run(const Scene& s,unsigned ms){for(unsigned i=0;i<ms;++i){if(SPI1.pending)land();MenuDisplay::service(s);++fake_millis;}if(SPI1.pending)land();}
std::vector<uint16_t> snapshot(){return std::vector<uint16_t>(&panel[0][0],&panel[0][0]+128*128);}
// Brightest green level (0-63) in a region, x and y inclusive-exclusive.
unsigned peak(unsigned x0,unsigned y0,unsigned x1,unsigned y1){
  unsigned m=0;for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x)m=std::max(m,unsigned(panel[y][x]>>5&63));
  return m;
}
bool contrastSent(uint8_t a){
  const auto& c=SPI1.commands;
  for(size_t i=0;i+3<c.size();++i)if(c[i]==0xc1&&c[i+1]==a)return true;
  return false;
}
}
int main(){
  Scene scene;scene.input=true;
  scene.lines[0][0]='A';
  MenuDisplay::begin();
  for(unsigned i=0;i<20;++i)MenuDisplay::service(scene);
  assert(SPI1.commands.empty());fake_millis+=500;MenuDisplay::service(scene);
  assert(SPI1.commands.empty());fake_millis+=500;
  // Eighteen stepped commands, then the 63-entry gray-scale table.
  for(unsigned i=0;i<19;++i)MenuDisplay::service(scene);
  assert(!SPI1.pending&&MenuDisplay::status().ready==false);
  {const auto& c=SPI1.commands;assert(c.size()>=64&&c[c.size()-64]==0xb8&&c[c.size()-63]==0x02&&c.back()==0xb4);}
  MenuDisplay::service(scene); // Latch only.
  uint32_t due=0;assert(!MenuDisplay::transferDue(5000,due)); // Idle keeps the periodic visit.
  SPI1.reject=true;MenuDisplay::service(scene);
  assert(MenuDisplay::status().ready&&!SPI1.pending&&!SPI1.transaction&&MenuDisplay::status().retries==1);
  SPI1.reject=false;MenuDisplay::service(scene);
  assert(SPI1.pending&&SPI1.copy.size()==2048);
  // An in-flight strip books the next visit for its wire time: 2,056 bytes at 20 MHz.
  assert(MenuDisplay::transferDue(5000,due)&&due-5000>=822&&due-5000<=828);
  // A logical 128x8 strip uses a physical 8x128 window after the quarter-turn.
  const uint8_t firstWindow[]={0x15,0,7,0x75,0,127,0x5c};
  assert(SPI1.commands.size()>=7&&!memcmp(SPI1.commands.data()+SPI1.commands.size()-7,firstWindow,7));
  const auto first=SPI1.copy;scene.lines[0][0]='B';scene.selected=0;
  for(unsigned i=0;i<5;++i)MenuDisplay::service(scene);
  assert(SPI1.attempts==2&&!memcmp(first.data(),SPI1.active,2048));
  // DMA completion can precede the last clock bit.
  SPI1.complete();fake_spi_wire_busy=true;MenuDisplay::service(scene);assert(SPI1.transaction);
  fake_spi_wire_busy=false;assert(MenuDisplay::transferDue(7000,due)&&due==7000); // Drained: return at once.
  MenuDisplay::service(scene);
  assert(SPI1.copy[0]==0&&SPI1.copy[1]==0); // Old scene retained mid-frame.
  const uint8_t nextWindow[]={0x15,8,15,0x75,0,127,0x5c};
  assert(!memcmp(SPI1.commands.data()+SPI1.commands.size()-7,nextWindow,7));
  for(unsigned i=1;i<MenuDisplay::kStrips;++i){assert(SPI1.pending);land();MenuDisplay::service(scene);}
  assert(MenuDisplay::status().frames==1&&!SPI1.transaction);
  // The panel lights from black only after its first complete frame.
  assert(SPI1.commands.back()==0xaf&&contrastSent(0)&&MenuDisplay::status().contrast==0);
  // Newest scene starts on the next frame: only the header strips differ.
  assert(frame(scene)==2&&at(0,0)==0x07ff);
  const auto attempts=SPI1.attempts;assert(MenuDisplay::status().frames==2);
  for(unsigned i=0;i<100;++i)MenuDisplay::service(scene);
  assert(SPI1.attempts==attempts);
  // The fade-in reaches full contrast in about a quarter second.
  run(scene,300);assert(MenuDisplay::status().contrast==255&&SPI1.attempts==attempts);
  // A resting page (Performance while playing keeps it lit) dims to about a
  // fifth after eight seconds without the stick; a touch restores it at once,
  // and other pages stay at full brightness.
  {MenuDisplay::touched();const uint32_t from=fake_millis;MenuDisplay::rest(true);
   fake_millis=from+7900;MenuDisplay::activity();MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==255);
   fake_millis=from+8600;MenuDisplay::activity();MenuDisplay::service(scene);assert(MenuDisplay::status().contrast<255&&MenuDisplay::status().contrast>56);
   fake_millis=from+10000;MenuDisplay::activity();MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==56&&!MenuDisplay::status().blanked);
   MenuDisplay::touched();MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==255);
   fake_millis+=10000;MenuDisplay::activity();MenuDisplay::rest(false);MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==255);}
  // The sound editor rests dimmed after eight seconds but stays on for a minute.
  {MenuDisplay::touched();const uint32_t from=fake_millis;MenuDisplay::rest(true);MenuDisplay::sleepAfter(MenuDisplay::kEditorSleepMs);
   fake_millis=from+10000;MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==56);
   fake_millis=from+45000;MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==56&&!MenuDisplay::status().blanked);
   fake_millis=from+59800;MenuDisplay::service(scene);assert(MenuDisplay::status().contrast<56&&!MenuDisplay::status().blanked);
   MenuDisplay::touched();MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==255);
   MenuDisplay::rest(false);MenuDisplay::sleepAfter(MenuDisplay::kSleepMs);}
  // Over the dim, a resting page's static content leaves: restHide lines and
  // the status icons fade out with it, restDim lines to half and then out after
  // kTapeOnlyMs. Other lines keep the hardware dim alone; a touch restores all.
  {Scene still=scene;strcpy(still.lines[1],"A");strcpy(still.lines[2],"A");strcpy(still.lines[3],"A");
   still.restHide=uint16_t(1u<<1|MenuDisplay::kRestStatus);still.restDim=uint16_t(1u<<2);
   const auto hint=[]{return peak(0,12,90,22);};const auto name=[]{return peak(0,22,128,32);};
   const auto tape=[]{return peak(0,32,128,42);};const auto icons=[]{return peak(90,0,128,11);};
   MenuDisplay::touched();MenuDisplay::rest(true);const uint32_t from=fake_millis;run(still,200);
   assert(hint()==63&&name()==63&&tape()==63&&icons()>0);
   fake_millis=from+8600;MenuDisplay::activity();run(still,100);assert(hint()>0&&hint()<63&&name()>31&&name()<63); // Fading.
   fake_millis=from+9400;MenuDisplay::activity();run(still,200);
   assert(hint()==0&&icons()==0&&name()==31&&tape()==63&&MenuDisplay::status().contrast==56);
   fake_millis=from+MenuDisplay::kTapeOnlyMs+1400;MenuDisplay::activity();run(still,200);
   assert(hint()==0&&name()==0&&tape()==63&&!MenuDisplay::status().blanked);
   MenuDisplay::touched();run(still,100);assert(hint()==63&&name()==63&&icons()>0&&MenuDisplay::status().contrast==255);
   // Only a resting page fades it.
   fake_millis+=10000;MenuDisplay::activity();MenuDisplay::rest(false);run(still,100);assert(hint()==63&&name()==63);
   MenuDisplay::touched();frame(scene);}
  // A one-line change sends only the strips that line covers (y=32..41).
  strcpy(scene.lines[3],"A");assert(frame(scene)==2&&at(5,33)==0xffff);
  scene.lines[3][0]=0;frame(scene);
  // Rendering, changing snapshots and telemetry do not renew the 30-second timer.
  MenuDisplay::activity();const uint32_t idleFrom=fake_millis;
  fake_millis=idleFrom+20000;strcpy(scene.lines[4],"A");assert(frame(scene)==2);
  fake_millis=idleFrom+28000;MenuDisplay::service(scene);assert(MenuDisplay::status().contrast==255);
  fake_millis=idleFrom+29250;MenuDisplay::service(scene);
  assert(MenuDisplay::status().contrast>0&&MenuDisplay::status().contrast<255&&!MenuDisplay::status().blanked);
  fake_millis=idleFrom+30000;MenuDisplay::service(scene);MenuDisplay::service(scene);assert(MenuDisplay::status().blanked);
  assert(SPI1.commands.back()==0xae&&!SPI1.transaction&&MenuDisplay::status().contrast==0);
  scene.lines[2][0]='D';const auto blankAttempts=SPI1.attempts;MenuDisplay::service(scene);assert(SPI1.attempts==blankAttempts);
  // Waking redraws every strip in the dark, then fades in.
  const auto asleep=MenuDisplay::status().frames;
  MenuDisplay::activity();MenuDisplay::service(scene);assert(!SPI1.pending);MenuDisplay::service(scene);assert(SPI1.pending&&MenuDisplay::status().blanked);
  for(unsigned i=0;i<MenuDisplay::kStrips;++i){land();MenuDisplay::service(scene);}
  assert(!MenuDisplay::status().blanked&&SPI1.commands.back()==0xaf&&MenuDisplay::status().frames==asleep+1);
  run(scene,300);
  // A value, meter or selection change also stays on its lines; any other field redraws all.
  strcpy(scene.values[3],"7");assert(frame(scene)==2);scene.values[3][0]=0;frame(scene);
  scene.selected=3;{const unsigned n=frame(scene);assert(n>=2&&n<MenuDisplay::kStrips);}scene.selected=-1;frame(scene);
  strcpy(scene.crumb,"X");assert(frame(scene)==MenuDisplay::kStrips);scene.crumb[0]=0;frame(scene);
  // The editing value is black on a white padded rectangle, independent of row highlight.
  scene.lines[2][0]=0;scene.selected=1;scene.edited=1;strcpy(scene.values[1],"A");frame(scene);run(scene,200);
  assert(at(120,13)==0xffff&&at(122,13)==0x0000&&at(0,13)==0x07ff);
  scene.batteryPercent=75;scene.chargeKnown=true;scene.charging=true;frame(scene);
  {const auto fillColor=MenuDisplay::accent(MenuDisplay::Section::Layout);
   const auto boltColor=MenuDisplay::accent(MenuDisplay::Section::Tuning);
   // The amber bolt is in the separate status slot; all six segments stay visible.
   assert(at(112,4)==fillColor&&at(106,4)==boltColor&&at(118,4)==fillColor);
   scene.charging=false;frame(scene);assert(at(106,4)==0&&at(118,4)==fillColor);}
  // A seated quick menu: vertex dots in category color over the edge outline.
  scene.pie=true;scene.sector=1;frame(scene);
  {const auto color=MenuDisplay::accent(MenuDisplay::Section::Tuning);assert(at(111,37)==color&&at(111,50)==0x3186);}
  // The centre's notebook opens the Sketchbook: dim while a sector is chosen, lit and filled at rest.
  {const auto paper=MenuDisplay::accent(MenuDisplay::Section::Sketchbook);
   const auto dim=[](uint16_t c,unsigned level){return uint16_t(((c>>11)*level>>8)<<11|(((c>>5)&63)*level>>8)<<5|((c&31)*level>>8));};
   assert(at(59,60)==dim(paper,140)&&at(61,62)==0&&at(57,58)==dim(paper,140));
   scene.sector=-1;frame(scene);
   assert(at(59,60)==paper&&at(69,70)==paper&&at(61,62)==MenuDisplay::shade(paper)&&at(57,61)==paper&&at(64,63)==dim(paper,180));
   scene.sector=1;}
  // Unseated, the hexagon stands where Performance's ring does, without the menu's corners.
  {const auto tuning=MenuDisplay::accent(MenuDisplay::Section::Tuning);
   Scene pie;pie.input=true;pie.pie=true;pie.sector=1;pie.reveal={fake_millis,500,0,MenuDisplay::kPressed,MenuDisplay::kEaseIn};frame(pie);
   const auto lit=[](){unsigned n=0;for(unsigned y=12;y<128;++y)for(unsigned x=0;x<128;++x)n+=at(x,y)!=0;return n;};
   assert(lit()>0&&at(MenuDisplay::kRingX,MenuDisplay::kRingY-MenuDisplay::kRingR)==0x3186&&at(MenuDisplay::kRingX,MenuDisplay::kRingY+MenuDisplay::kRingR)==0x3186);
   for(unsigned y=12;y<128;++y)for(unsigned x=MenuDisplay::kRingX+28;x<128;++x)assert(!at(x,y));
   run(pie,250);assert(at(111,37)!=tuning);
   // Locking in stops it pressed inside its seat while the outline flashes toward white.
   const auto outline=[](){unsigned n=0;for(unsigned y=12;y<128;++y)for(unsigned x=0;x<128;++x)n+=at(x,y)==0x3186;return n;};
   run(pie,290);assert(!outline());
   run(pie,200);assert(outline()>0&&at(108,38)==tuning&&at(111,37)!=tuning);
   // Release pops it out to the seat without another flash.
   Scene seat=pie;seat.reveal={fake_millis,150,MenuDisplay::kPressed,kFull,MenuDisplay::kPop};frame(seat);
   run(seat,20);assert(outline()>0);run(seat,200);assert(at(111,37)==tuning&&at(111,50)==0x3186);
   // Reaching a seated menu without motion does not flash.
   Scene still=pie;still.reveal={0,0,kFull,kFull};still.moveSerial=7;frame(still);run(still,30);assert(outline()>0);}
  scene.pie=false;scene.progress=50;frame(scene);
  assert(at(20,88)==0x07ff&&at(100,88)==0);
  scene.progress=-1;scene.selected=-1;scene.edited=-1;
  strcpy(scene.lines[MenuDisplay::kFooter],"A");strcpy(scene.values[MenuDisplay::kFooter],"A");
  frame(scene);
  for(unsigned y=108;y<120;++y)for(unsigned x=0;x<128;++x)assert(!at(x,y)); // Previous footer position stays blank.
  assert(at(2,120)==0xbdf7&&at(122,120)==0x07ff);
  memset(scene.lines[1],'A',21);scene.lines[1][21]=0;strcpy(scene.values[1],"BBBB");frame(scene);
  assert(at(95,13)==0xffff&&at(100,13)==0&&at(103,13)==0xffff);
  // Orbit zero has a centre dot; capital O stays open. The stub symbol
  // between them survives the overlay and advances by the same six pixels.
  strcpy(scene.lines[2],"0+O");frame(scene);
  assert(at(6,26)==0xffff&&at(18,26)==0&&at(10,23)==0xffff);
  scene.lines[2][0]=0;frame(scene);
  // Capture visible frames, without fixing the overlay's position.
  const auto colored=[](const std::vector<uint16_t>& f,uint16_t color){return std::count(f.begin(),f.end(),color);};
  scene.volumeStep=8;scene.volumeOverlay=false;frame(scene);
  const auto background=snapshot();
  scene.volumeOverlay=true;frame(scene);const auto halfVolume=snapshot();
  // The overlay preserves the entire status header and changes the body.
  assert(std::equal(background.begin(),background.begin()+128*12,halfVolume.begin()));
  assert(background!=halfVolume);
  scene.volumeStep=16;frame(scene);const auto fullVolume=snapshot();
  scene.volumeStep=0;frame(scene);const auto zeroVolume=snapshot();
  const auto volumeColor=MenuDisplay::accent(MenuDisplay::Section::Layout);
  assert(colored(fullVolume,volumeColor)>colored(halfVolume,volumeColor));
  assert(colored(halfVolume,volumeColor)>colored(zeroVolume,volumeColor));
  scene.volumeStep=8;scene.volumeMuted=true;frame(scene);const auto muted=snapshot();
  assert(colored(muted,volumeColor)<colored(halfVolume,volumeColor));
  assert(colored(muted,MenuDisplay::shade(volumeColor))>colored(halfVolume,MenuDisplay::shade(volumeColor)));
  const auto muteColor=MenuDisplay::accent(MenuDisplay::Section::Presets);
  const auto headerMute=[&](const std::vector<uint16_t>& f){return std::count(f.begin(),f.begin()+128*12,muteColor);};
  assert(headerMute(zeroVolume)>headerMute(halfVolume));
  assert(headerMute(muted)>headerMute(halfVolume));
  // Dismissal restores the complete underlying scene, including the header.
  scene.volumeMuted=false;scene.volumeOverlay=false;
  // The error pop-up keeps the header, differs by code, and
  // gives way to the volume.
  frame(scene);
  {const auto page=snapshot();
   scene.alert=11;frame(scene);const auto stopped=snapshot();
   assert(std::equal(page.begin(),page.begin()+128*12,stopped.begin())&&page!=stopped);
   scene.alert=21;frame(scene);const auto restarted=snapshot();assert(restarted!=stopped);
   scene.alert=200;frame(scene);assert(snapshot()!=restarted);
   scene.volumeOverlay=true;frame(scene);assert(snapshot()==halfVolume);
   scene.volumeOverlay=false;scene.alert=0;frame(scene);assert(snapshot()==page);}
  assert(snapshot()==background);
  // Joystick plot: the rim ring lights reached sectors clockwise from up.
  {using namespace MenuDisplay;constexpr uint16_t mint=0x6f34,track=0x3186;
   const int cx=kStickX,cy=kStickY,r=kStickRadius;
   scene={};scene.input=true;scene.stick=true;scene.stickStep=kStickRimStep;scene.stickTargets=1;
   scene.stickX=12;scene.stickY=0;scene.stickFlags=kStickCursor;frame(scene);
   assert(at(cx,cy-r)==mint&&at(cx+r,cy)==track&&at(cx-r,cy)==track&&at(cx+12,cy)==0xffff);
   assert(at(4,14)==mint&&at(50,14)==accent(scene.section)&&at(100,15)==0x2945); // Step bar.
   scene.stickTargets=uint16_t(1u<<4|1u<<12);frame(scene);assert(at(cx,cy-r)==track&&at(cx+r,cy)==mint&&at(cx-r,cy)==mint);
   scene.stickCentered=true;scene.stickX=0;frame(scene);assert(at(cx,cy)==mint);
   // Hold-still progress fills the ring clockwise in the section accent.
   scene.stickStep=kStickCenterStep;scene.stickProgress=50;scene.stickCentered=false;frame(scene);
   assert(at(cx+r,cy)==accent(scene.section)&&at(cx,cy+r)==track&&at(cx-r,cy)==track&&at(cx+12,cy)==0x2104);
   // Boot check: an off-center dot is amber over a dim ring, without the step bar.
   scene.stickStep=kStickCheckStep;scene.stickX=-10;frame(scene);
   assert(at(cx-10,cy)==0xfd68&&at(cx+r,cy)==track&&at(4,14)==0);
   // Saved: a check mark replaces the cursor; the ready glow dims the ring between pulses.
   scene.stickStep=kStickDoneStep;scene.stickFlags=kStickSaved;frame(scene);assert(at(cx-3,cy+7)==mint&&at(cx+10,cy-6)==mint&&at(cx-10,cy)==mint);
   scene.stickStep=kStickTestStep;scene.stickFlags=kStickReady;scene.stickPulse=0;frame(scene);
   const auto dim=at(cx,cy-r);scene.stickPulse=7;frame(scene);assert(dim!=mint&&at(cx,cy-r)==mint);
   // Centered lines start at the middle of the screen.
   scene={};scene.input=true;strcpy(scene.lines[2],"AB");scene.centerMask=1u<<2;frame(scene);
   {bool left=false,middle=false;for(unsigned y=23;y<31;++y){for(unsigned x=0;x<40;++x)left|=at(x,y)!=0;for(unsigned x=58;x<70;++x)middle|=at(x,y)!=0;}
    assert(!left&&middle);}}
  scene={};scene.input=true;scene.section=MenuDisplay::Section::Layout;
  scene.confirmed=1;scene.previewed=2;scene.selected=2;frame(scene);
  {const auto color=MenuDisplay::accent(scene.section),tint=MenuDisplay::shade(color);
   assert(at(123,16)==color&&at(123,26)==tint&&at(126,26)==color);}
  scene.loadProgress=50;scene.patchLoading=true;strcpy(scene.lines[10],"A");frame(scene);
  {const auto color=MenuDisplay::accent(scene.section);
   assert(at(5,103)==0xffff); // Tenth row is preserved.
   assert(at(3,115)==color&&at(100,115)==0x3186);}
  // The loading bar glides between reported values.
  scene.loadProgress=90;frame(scene);assert(at(100,115)==0x3186);
  run(scene,250);assert(at(100,115)==MenuDisplay::accent(scene.section));
  scene={};scene.soundMarkers=true;scene.confirmed=1;scene.previewed=2;
  strcpy(scene.lines[1],"A");strcpy(scene.lines[2],"A");scene.rowColor[1]=0xfd68;scene.rowColor[2]=0xb57f;
  frame(scene);
  {bool amber=false;for(unsigned y=13;y<16;++y)for(unsigned x=4;x<9;++x)amber|=at(x,y)==0xfd68;
   assert(amber&&at(126,14)==0xffff&&at(123,13)==0&&at(123,23)==0xffff);
   // Without headphones the preview marker is a speaker with a sound wave.
   assert(at(122,24)==0xffff&&at(121,24)==0&&at(120,25)==0xffff&&at(126,25)==0xffff&&at(124,25)==0);}
  scene.headphones=true;frame(scene);
  assert(at(121,24)==0xffff&&at(122,24)==0&&at(123,25)==0&&at(126,14)==0xffff);
  // Switch knobs slide, and range meters fill along the row's lower edge.
  scene={};scene.input=true;scene.section=MenuDisplay::Section::Settings;
  strcpy(scene.lines[1],"A");scene.toggleMask=2;strcpy(scene.values[1],"Off");
  strcpy(scene.lines[2],"A");scene.meterMask=4;scene.meter[2]=0;frame(scene);
  const auto accent=MenuDisplay::accent(MenuDisplay::Section::Settings);
  assert(at(114,16)==0x8c71&&at(123,16)!=0xffff&&at(4,31)==0x3186);
  scene.toggleOn=2;scene.meter[2]=255;frame(scene);
  assert(at(123,16)!=0xffff&&at(123,31)!=accent); // Mid-slide on the first frame.
  run(scene,200);assert(at(123,16)==0xffff&&at(114,16)!=0xffff&&at(123,31)==accent);
  // The selection bar glides through intermediate rows.
  scene.selected=1;frame(scene);run(scene,200);
  scene.selected=5;frame(scene);run(scene,30);
  {bool between=false;for(unsigned y=24;y<52;++y)between|=at(64,y)==MenuDisplay::shade(accent);assert(between);}
  run(scene,200);assert(at(64,52)==MenuDisplay::shade(accent)&&at(64,13)==0);
  // A new move serial slides the page: mid-slide holds both pages.
  Scene next;next.input=true;next.section=MenuDisplay::Section::Settings;memset(next.lines[1],'A',21);next.lines[1][21]=0;
  next.moveSerial=1;next.move=1;frame(next);run(next,60);
  {unsigned left=0,right=0;for(unsigned x=0;x<128;++x){left+=at(x,52)==MenuDisplay::shade(accent);right+=at(x,13)==0xffff;}
   assert(left>0&&left<126&&right>0);}
  run(next,200);{unsigned bar=0;for(unsigned x=0;x<128;++x)bar+=at(x,52)!=0;assert(!bar&&at(5,13)==0xffff);}
  // Status icons stay fixed while pages slide underneath.
  next.batteryPercent=100;next.chargeKnown=true;frame(next);const auto battery=at(112,4);
  Scene back=next;back.moveSerial=2;back.move=-1;frame(back);run(back,40);assert(at(112,4)==battery);
  run(back,300);
  {
    // A below-full charge limit adds amber ticks across the battery outline.
    const uint16_t amber=MenuDisplay::accent(MenuDisplay::Section::Tuning);
    Scene limited=back;limited.chargeLimit=80;frame(limited);run(limited,20);
    for(unsigned y:{1u,2u,8u,9u})assert(at(120,y)==amber);
    assert(at(120,0)!=amber&&at(120,10)!=amber&&at(119,2)!=amber&&at(121,2)!=amber);
    limited.chargeLimit=95;frame(limited);run(limited,20);assert(at(122,1)==amber&&at(120,1)!=amber);
    limited.chargeLimit=100;frame(limited);run(limited,20);for(unsigned x=110;x<127;++x)assert(at(x,1)!=amber&&at(x,9)!=amber);
  }
  {
    // Power page gauge: level-colored segments, amber limit and coral saver ticks.
    using namespace MenuDisplay;
    const uint16_t mint=MenuDisplay::accent(Section::Layout),amber=MenuDisplay::accent(Section::Tuning),coral=MenuDisplay::accent(Section::Presets);
    auto scale=[](uint16_t c,unsigned level){return uint16_t(((c>>11)*level>>8)<<11|(((c>>5)&63)*level>>8)<<5|((c&31)*level>>8));};
    Scene gauge=back;gauge.power=kPowerGauge;gauge.batteryPercent=64;gauge.chargeKnown=true;gauge.chargeLimit=80;gauge.saverLevel=5;
    MenuDisplay::activity();gauge.moveSerial=7;gauge.move=0;frame(gauge);run(gauge,40);
    assert(at(7,69)==mint&&at(6+14*5+1,69)==mint&&at(6+15*5+1,69)==0x3186&&at(6+14*5+4,69)==0); // 15 of 23 lit, gaps dark.
    for(unsigned y:{63u,64u,75u,76u})assert(at(97,y)==amber);
    for(unsigned y:{75u,76u,77u})assert(at(10,y)==coral);
    assert(at(97,66)!=amber&&at(10,74)!=coral);
    // At rest the bar holds still; charging sends a highlight through it.
    auto bar=[](){std::vector<uint16_t> b;for(unsigned x=0;x<128;++x)b.push_back(at(x,69));return b;};
    const auto still=bar();run(gauge,300);assert(bar()==still);
    gauge.powerFlags=kPowerCharging;gauge.chargeRate=170;frame(gauge);run(gauge,40);
    bool swept=false;for(unsigned i=0;i<20&&!swept;++i){const auto before=bar();run(gauge,80);swept=bar()!=before;}
    assert(swept);
    gauge.powerFlags|=kPowerHeld;frame(gauge);run(gauge,60);{const auto held=bar();run(gauge,300);assert(bar()==held);}
    // Cards: brackets lock on, then hold; the saver's LED row goes dark on the fade's schedule.
    Scene card=back;card.power=kPowerSaver;card.section=Section::Presets;card.batteryPercent=5;card.chargeKnown=true;
    MenuDisplay::activity();card.moveSerial=8;card.move=0;card.powerSince=uint32_t(fake_millis);frame(card);
    assert(at(4,15)!=scale(coral,200)&&at(12,49)==coral); // Opening; the first LED lit.
    run(card,kPowerLockMs+80);assert(at(4,15)==scale(coral,200)&&at(10,15)==scale(coral,200));
    run(card,kPowerLedFadeMs);assert(at(12,49)==0x2104&&at(12+11*9,49)==0x2104);
    // The outline is at (18,23); top, bottom and left insets are all 3 px.
    for(int pct : {0,5,15,100}){
      card.batteryPercent=pct;frame(card);run(card,40);
      const int width=(38*pct+99)/100;
      for(int x=19;x<61;++x){
        assert(!at(x,25) && !at(x,40));
        assert(bool(at(x,26))==(x>=21 && x<21+width));
        assert(bool(at(x,39))==(x>=21 && x<21+width));
      }
    }
    // Losing charge on USB: the card's cells keep pulsing, and pages after it
    // carry a coral mark where the charging bolt goes.
    card.power=kPowerDrain;card.batteryPercent=60;card.powerSince=uint32_t(fake_millis);frame(card);run(card,kPowerLockMs+80);
    {bool pulsed=false;for(unsigned i=0;i<20&&!pulsed;++i){const auto before=at(24,30);run(card,80);pulsed=at(24,30)!=before;}assert(pulsed);}
    {Scene page=back;page.batteryPercent=60;page.chargeKnown=page.charging=true;MenuDisplay::activity();frame(page);run(page,400);
     const auto mark=[&]{unsigned n=0;for(unsigned y=2;y<9;++y)for(unsigned x=103;x<109;++x)n+=at(x,y)==coral;return n;};
     assert(!mark());page.powerFlags=kPowerDraining;frame(page);run(page,40);assert(mark()>=5);
     // No battery: an empty crossed-out cell, with no question mark, bolt or limit tick.
     page.batteryPercent=-1;page.charging=page.chargeKnown=false;page.chargeLimit=80;page.powerFlags=kPowerAbsent;frame(page);run(page,40);
     assert(at(121,1)==coral&&at(117,5)==coral&&at(113,9)==coral&&!at(118,5)&&!at(116,5)&&at(110,5)==0xbdf7);
     for(unsigned y=1;y<10;++y)for(unsigned x=103;x<109;++x)assert(!at(x,y));}
    // Shutdown: the picture collapses to a line, a dot, then black before power goes.
    Scene down=back;down.power=kPowerShutdown;down.section=Section::Presets;down.batteryPercent=0;down.chargeKnown=true;
    MenuDisplay::activity();down.moveSerial=9;down.move=0;down.powerSince=uint32_t(fake_millis);frame(down);run(down,200);
    assert(colored(snapshot(),coral)>40); // Empty cell outline and brackets.
    run(down,kCollapseLineMs+120-200);assert(at(64,64)==0xffff&&at(64,30)==0&&at(10,64)==0);
    run(down,kCollapseEndMs-kCollapseLineMs);
    {const auto dark=snapshot();assert(colored(dark,0)==128*128);}
    run(down,300);{const auto dark=snapshot();assert(colored(dark,0)==128*128);}
    // Holding the power button: the ring fills clockwise from the gap and the
    // brackets close in; the full ring is reached exactly at the hold time.
    const uint16_t violet=MenuDisplay::accent(Section::Settings),dim=shade(violet);
    Scene hold=back;hold.power=kPowerHold;hold.section=Section::Settings;hold.move=0;
    MenuDisplay::activity();hold.moveSerial=10;hold.powerSince=uint32_t(fake_millis);frame(hold);run(hold,20);
    // Ring points: right of the gap (early), bottom (half way), left of the gap (late).
    assert(at(64+7,43-8)==dim&&at(64,43+11)==dim&&at(64-7,43-8)==dim); // Just started.
    run(hold,kPowerHoldMs/2+40);assert(at(64+7,43-8)!=dim&&at(64,43+11)!=dim&&at(64-7,43-8)==dim);
    run(hold,kPowerHoldMs/2);assert(at(64-7,43-8)!=dim&&at(64-7,43-8)!=0);
    assert(at(4,15)!=0&&at(10,15)!=0); // Brackets seated at lock-in.
    // A locked power-off collapses at once; idle power-off shows its caption first.
    Scene off=back;off.power=kPowerOff;off.section=Section::Settings;off.move=0;off.powerFlags=kPowerLocked;
    MenuDisplay::activity();off.moveSerial=11;off.powerSince=uint32_t(fake_millis);frame(off);
    assert(at(64,10)!=0&&at(64,118)!=0&&at(64,64)!=0); // The full-height band.
    run(off,kCollapseEndMs-kCollapseAtMs+100);{const auto dark=snapshot();assert(colored(dark,0)==128*128);}
    off.powerFlags=0;MenuDisplay::activity();off.moveSerial=12;off.powerSince=uint32_t(fake_millis);frame(off);run(off,100);
    assert(at(64,118)==0&&at(64,35)!=0); // Power symbol stem, no band yet.
  }
  {
    // Performance's tape: a filled dot while keys sound, sounding notes white,
    // the keep's phrase in paper, older notes gray, dots at the phrase start.
    using namespace MenuDisplay;
    const uint16_t paper=MenuDisplay::accent(Section::Sketchbook),coral=MenuDisplay::accent(Section::Presets);
    auto scale=[](uint16_t c,unsigned level){return uint16_t(((c>>11)*level>>8)<<11|(((c>>5)&63)*level>>8)<<5|((c&31)*level>>8));};
    // A note's column and row, as the tape places it right of the ring.
    constexpr int w=kTapeRight-kTapeLeft;
    const auto x=[](unsigned v){return unsigned(kTapeLeft+int(v)*w/255);};const auto y=[](unsigned v){return unsigned(kTapeBase-3-int(v)*(kTapeBase-kTapeTop-4)/255);};
    Scene tape;tape.input=true;tape.sketch=kSketchTape;tape.sketchFlags=kSketchSounding;tape.sketchPlayhead=140;
    strcpy(tape.lines[6],"Recording");strcpy(tape.values[6],"0:07");
    static SketchbookCore::RollNote notes[SketchbookCore::kTapeNotes]={{10,40,0,20},{150,180,255,uint8_t(kTapePhrase|63)},{200,255,128,uint8_t(kTapePhrase|kTapeSounding|40)}};
    MenuDisplay::setTape(notes);tape.sketchRollCount=3;
    MenuDisplay::activity();tape.moveSerial=13;tape.move=0;frame(tape);run(tape,40);
    assert(at(kTapeLeft+3,66)==coral&&at(kTapeLeft,66)==coral);   // Filled dot.
    assert(at(x(220),y(128))==0xffff&&at(x(220),y(128)+1)==0xffff); // Sounding note.
    assert(at(x(160),y(255))==paper);                             // Phrase note.
    assert(at(x(20),y(0))==scale(0x8410,110+20*80/63));           // Older note.
    assert(at(x(140)-2,80)==scale(paper,115)&&at(x(140)-2,81)==0); // Dotted phrase start.
    assert(at(kTapeLeft+10,kTapeBase)==0x3186&&!at(kTapeLeft-1,kTapeBase)); // Baseline, clear of the ring.
    // Released: a hollow gray ring. Scrolling redraws only the tape's rows.
    Scene still=tape;still.sketchFlags=0;notes[0].x0=8;notes[0].x1=38;notes[2].level=uint8_t(kTapePhrase|40);
    const unsigned strips=frame(still);run(still,40);
    assert(strips>0&&strips<=7&&at(kTapeLeft+3,66)==0&&at(kTapeLeft,66)==0x8410&&at(x(220),y(128))!=0xffff&&at(x(220),y(128))!=0);
    // The notes latch on their own: a moved note redraws the tape rows of an unchanged scene.
    notes[1].x0=100;notes[1].x1=120;const unsigned moved=frame(still);run(still,40);
    assert(moved>0&&moved<=7&&at(x(160),y(255))==0&&at(x(108),y(255))==paper);
    // Every note on a full tape is drawn, including the newest of 192.
    for(unsigned i=0;i<SketchbookCore::kTapeNotes;++i)notes[i]={uint8_t(i),uint8_t(i+2),0,20};
    notes[SketchbookCore::kTapeNotes-1]={250,255,255,uint8_t(kTapePhrase|63)};
    still.sketchRollCount=uint8_t(SketchbookCore::kTapeNotes);frame(still);run(still,40);
    assert(at(x(252),y(255))==paper&&at(kTapeLeft,y(0))==scale(0x8410,110+20*80/63));
  }
  {
    // Performance's ring: steps in their colours round a hexagon from the top,
    // held notes white-centred and joined into a filled shape.
    using namespace MenuDisplay;
    static Ring ring;MenuDisplay::setRing(&ring);
    for(unsigned i=0;i<12;++i)ring.step[i]={uint16_t(i*128),0xf800};
    ring.steps=12;ring.key=0;ring.cycle=12;
    Scene play;play.input=true;play.ring=1;play.sketch=kSketchTape;strcpy(play.lines[6],"Recording");strcpy(play.lines[2],"AAAA");
    strcpy(play.lines[kFooter],"A");play.icon[kFooter]=kIconMenu;
    MenuDisplay::activity();play.moveSerial=20;play.move=0;frame(play);run(play,40);
    const unsigned topY=kRingY-kRingR,bottomY=kRingY+kRingR;
    assert(at(kRingX,topY)==0xf800&&at(kRingX+1,topY+1)==0xf800);  // The key's step, a size up.
    assert(at(kRingX,bottomY)==0xf800&&at(kRingX+1,bottomY+1)!=0xf800&&!at(kRingX,kRingY));
    // A chord on the top, the right and the bottom: only the ring's rows are drawn again.
    ring.note[0]={0,0x07e0};ring.note[1]={512,0x07e0};ring.note[2]={768,0x07e0};ring.notes=3;
    const unsigned drawn=frame(play);assert(drawn>0&&drawn<=9);
    assert(at(kRingX,topY)==0xffff&&at(kRingX+2,topY)==0x07e0&&at(kRingX,bottomY)==0xffff);
    assert(at(kRingX+6,kRingY)==0x21c9&&!at(kRingX-6,kRingY));      // Filled between the notes only.
    // A held note's dot stays above the footer's text.
    for(unsigned px=0;px<128;++px)assert(!at(px,bottomY+4)||at(px,bottomY+4)!=0x07e0);
    // Two notes in tune are joined in white over the shape; the others in their colours.
    ring.pure[0]=1u<<2;frame(play);
    assert(at(kRingX,kRingY)==0xffff&&at(kRingX+1,kRingY)==0xffff&&at(kRingX+6,kRingY)==0x21c9);
    const uint16_t side=at(kRingX+12,topY+21);assert(side!=0xffff);
    // An unchanged ring sends nothing.
    assert(!frame(play));
    // The key and scale wait for the notes to go, then stand in the middle in white and the scale's colour.
    ring.split=RingLabel::draw("C","Dorian",ring.label);frame(play);assert(at(kRingX+6,kRingY)==0x21c9);
    // Holding the stick: the page clears, the ring grows, and only then do the
    // menu's names light, so no two texts are ever lit together.
    ring.notes=0;ring.pure[0]=0;for(auto& n:ring.note)n={};
    strcpy(play.lines[2],"AAAAAAAAAAAAAAAAAAAA");frame(play);
    const auto bodyText=[&]{unsigned n=0;for(unsigned py=20;py<28;++py)for(unsigned px=30;px<128;++px)n+=at(px,py)!=0;return n;};
    assert(bodyText()>0);
    const auto middle=[&](uint16_t color){unsigned n=0;for(unsigned py=kRingY-14;py<kRingY+14;++py)for(unsigned px=kRingX-21;px<kRingX+22;++px)n+=color?at(px,py)==color:at(px,py)!=0;return n;};
    assert(middle(0xffff)==11&&middle(MenuDisplay::accent(Section::Scale))>30&&middle(0)==middle(0xffff)+middle(MenuDisplay::accent(Section::Scale)));
    Scene hold=play;hold.pie=true;hold.sector=-1;
    const auto still=[&](int level){hold.reveal={0,0,int16_t(level),int16_t(level)};frame(hold);run(hold,40);};
    still(kClearFrom);assert(bodyText()>0&&at(kRingX,topY)==0xf800);
    // Cleared, the ring still stands where it was, or has only begun to grow.
    still(kClearTo);
    assert(!middle(0)); // The key and scale leave with the page's text.
    {unsigned text=0;for(unsigned py=20;py<28;++py)for(unsigned px=2;px<122;++px)text+=at(px,py)!=0;assert(!text);}
    const auto names=[&]{unsigned n=0;for(unsigned py=79;py<87;++py)for(unsigned px=76;px<88;++px)n+=at(px,py)!=0;return n;};
    still(kNamesFrom);assert(!names());
    still(kFull);assert(names()>0&&at(64,64-kMenuR)!=0&&!at(kRingX,topY+20));
    MenuDisplay::setRing(nullptr);
  }
  {
    // Rested for two minutes, the ring's outline and steps leave with the names.
    // Notes are read against them, so they come back at half while any are held
    // and for eight seconds after, and leave again once nothing is played.
    using namespace MenuDisplay;
    static Ring ring;MenuDisplay::setRing(&ring);
    for(unsigned i=0;i<12;++i)ring.step[i]={uint16_t(i*128),0xf800};
    ring.steps=12;ring.key=0;ring.cycle=12;
    Scene play;play.input=true;play.ring=1;play.restDim=uint16_t(1u<<2);strcpy(play.lines[2],"AAAA");
    const unsigned topY=kRingY-kRingR,sideY=kRingY-7;unsigned sideX=0;
    const auto name=[]{return peak(0,22,128,32);};
    MenuDisplay::touched();MenuDisplay::rest(true);MenuDisplay::activity();const uint32_t from=fake_millis;play.moveSerial=21;play.move=0;frame(play);run(play,200);
    for(unsigned px=kRingX;px<kRingX+kRingR+2;++px)if(at(px,sideY)==0x3186)sideX=px; // The outline, clear of every step.
    assert(sideX&&at(kRingX,topY)==0xf800&&name()==63);
    auto scale=[](uint16_t c,unsigned level){return uint16_t(((c>>11)*level>>8)<<11|(((c>>5)&63)*level>>8)<<5|((c&31)*level>>8));};
    const uint16_t half=scale(0x3186,128);
    const auto rested=[&](uint32_t ms){fake_millis=from+ms;MenuDisplay::activity();run(play,200);};
    rested(9400);assert(at(sideX,sideY)==half&&at(kRingX,topY)&&name()==31);
    rested(kTapeOnlyMs+1400);assert(!at(sideX,sideY)&&!at(kRingX,topY)&&!name());
    // A note alone on the black panel says nothing: the ring returns with it, the names do not.
    ring.note[0]={384,0x07e0};ring.notes=1;run(play,200);
    assert(at(sideX,sideY)==half&&at(kRingX,topY)&&!name()&&at(kRingX+24,kRingY)==0xffff);
    rested(kTapeOnlyMs+60000);assert(at(sideX,sideY)==half&&at(kRingX,topY)); // For as long as it is held.
    ring.note[0]={};ring.notes=0;run(play,200);const uint32_t released=fake_millis-from;
    rested(released+7000);assert(at(sideX,sideY)==half&&at(kRingX,topY)&&!name());
    rested(released+8400);assert(at(sideX,sideY)&&at(sideX,sideY)!=half); // Fading.
    rested(released+9600);assert(!at(sideX,sideY)&&!at(kRingX,topY));
    ring.note[0]={0,0x07e0};ring.notes=1;run(play,200);assert(at(sideX,sideY)==half);
    // A click brings everything back at full.
    MenuDisplay::touched();run(play,200);assert(at(sideX,sideY)==0x3186&&name()==63);
    ring.note[0]={};ring.notes=0;MenuDisplay::rest(false);frame(play);MenuDisplay::setRing(nullptr);
  }
  {
    // Kept card: double-size names keep their descenders (the font's eighth row).
    using namespace MenuDisplay;
    Scene card;card.input=true;card.sketch=kSketchCard;card.section=Section::Sketchbook;
    strcpy(card.lines[2],"Misty");strcpy(card.lines[3],"Heron");
    MenuDisplay::activity();card.moveSerial=14;card.move=0;card.sketchSince=uint32_t(fake_millis);frame(card);run(card,40);
    // "Misty" is 58 px wide from x=35; 'y' (fifth) starts at 83, its tail column at 85-86, rows 34-35.
    const uint16_t paper=MenuDisplay::accent(Section::Sketchbook);
    assert(at(85,34)==paper&&at(86,35)==paper&&at(85,33)==0);
  }
  {
    // Sound editor art: a display list drawn over the page, latched with its
    // scene, redrawing only the rows of the items that changed.
    using MenuDisplay::Art;
    static Art art;MenuDisplay::setArt(&art);
    Scene editor;editor.input=true;editor.art=1;editor.section=MenuDisplay::Section::Tuning;editor.moveSerial=15;editor.move=0;
    const uint16_t amber=MenuDisplay::accent(MenuDisplay::Section::Tuning);
    // A rising trace with a fill, a filled box under it, a frame, a dotted line, a disc, a line, a glyph and two labels.
    art.traces=1;art.trace[0]={10,4,20,29,0,amber,0x2104,29,0};art.ys[0]=26;art.ys[1]=26;art.ys[2]=22;art.ys[3]=20;
    art.boxes=5;art.box[0]={40,20,6,4,0x07e0,Art::Fill,0};art.box[1]={50,20,6,5,0xffff,Art::Frame,0};
    art.box[2]={60,20,8,1,0x8410,Art::Dotted,0};art.box[3]={80,24,2,0,0xf800,Art::Disc,0};art.box[4]={10,20,4,10,0x001f,uint8_t(Art::Fill|Art::Under),0};
    art.lines=1;art.line[0]={100,20,104,28,0xffff};
    art.glyphs=1;art.glyph[0]={110,20,0x07ff,{0x80,0x40,0,0,0,0,0,0x01}};
    art.labels=2;art.label[0]={0,40,0xffff,0,"A"};art.label[1]={20,40,amber,Art::Big,"A"};
    MenuDisplay::activity();frame(editor);run(editor,40);
    // The trace joins its points, fills down to its base, and sits over the box drawn under it.
    assert(at(10,26)==amber&&at(11,26)==amber&&at(12,22)==amber&&at(12,25)==amber&&at(12,26)==0x2104&&at(13,20)==amber&&at(13,21)==amber&&at(13,29)==0x2104);
    assert(at(10,20)==0x001f&&at(10,27)==0x2104&&at(14,25)==0);
    assert(at(40,20)==0x07e0&&at(45,23)==0x07e0&&at(46,20)==0&&at(40,24)==0);
    assert(at(50,20)==0xffff&&at(55,24)==0xffff&&at(52,22)==0&&at(50,22)==0xffff);
    assert(at(60,20)==0x8410&&at(61,20)==0&&at(62,20)==0x8410);
    assert(at(80,24)==0xf800&&at(82,24)==0xf800&&at(80,22)==0xf800&&at(82,22)==0&&at(83,24)==0);
    assert(at(100,20)==0xffff&&at(104,28)==0xffff&&at(102,24)==0xffff&&at(104,20)==0);
    assert(at(110,20)==0x07ff&&at(111,21)==0x07ff&&at(117,27)==0x07ff&&at(111,20)==0);
    // Orbit A leaves its corner open. A big label doubles each pixel.
    assert(at(0,40)==0&&at(1,40)==0xffff&&at(20,40)==0&&at(22,40)==amber&&at(23,41)==amber);
    // An unchanged list sends nothing; one moved box redraws only its old and new rows.
    assert(frame(editor)==0);
    art.box[0].y=60;const unsigned moved=frame(editor);run(editor,40);
    assert(moved==2&&at(40,20)==0&&at(40,60)==0x07e0&&at(50,20)==0xffff);
    art.ys[3]=18;const unsigned traced=frame(editor);run(editor,40);
    assert(traced==2&&at(13,18)==amber&&at(13,29)==0x2104);
    // A page that slides in carries its art; the outgoing editor page is not drawn.
    Scene next=editor;++next.moveSerial;next.move=1;strcpy(next.lines[1],"Row");
    frame(next);run(next,60);const auto midway=snapshot();
    unsigned leftHalf=0;for(unsigned y=16;y<32;++y)for(unsigned x=0;x<40;++x)leftHalf+=midway[y*128+x]!=0;
    assert(leftHalf==0); // The old page's art is gone while the new one is still to the right.
    run(next,260);assert(at(40,60)==0x07e0&&at(50,20)==0xffff);
    // The played notes draw where the status icons sit. The icons normally
    // cover that corner; a page that sets noStatus leaves them out, whole.
    {Scene notes=next;++notes.moveSerial;notes.move=0;notes.batteryPercent=100;notes.chargeKnown=true;
     art.labels=3;art.label[2]={96,0,0xffff,Art::Big,"MM"};
     const auto white=[]{unsigned n=0;for(unsigned y=0;y<11;++y)for(unsigned x=MenuDisplay::kStatusX;x<128;++x)n+=at(x,y)==0xffff;return n;};
     frame(notes);run(notes,40);const auto battery=at(112,4);assert(battery&&battery!=0xffff&&!white());
     notes.noStatus=1;frame(notes);run(notes,40);
     assert(white()>40&&(at(112,4)==0||at(112,4)==0xffff)&&at(110,2)!=0xbdf7&&at(126,5)!=0xbdf7);
     notes.noStatus=0;frame(notes);run(notes,40);assert(at(112,4)==battery&&!white());
     art.labels=2;}
    // Leaving the editor drops the art.
    Scene plain;plain.input=true;plain.moveSerial=uint8_t(next.moveSerial+1);plain.move=0;frame(plain);run(plain,40);
    assert(at(40,60)==0&&at(50,20)==0&&at(13,18)==0);
    MenuDisplay::setArt(nullptr);
  }
  // The bench can blank, change coverage/contrast and refresh a constant load.
  using MenuDisplay::PowerSample;
  MenuDisplay::setPowerSample(PowerSample::Off,0);
  run(back,5);
  assert(MenuDisplay::powerSampleReady()&&MenuDisplay::status().blanked);
  MenuDisplay::setPowerSample(PowerSample::Sparse,64);
  run(back,40);
  assert(MenuDisplay::powerSampleReady()&&!MenuDisplay::status().blanked);
  assert(MenuDisplay::status().contrast==64&&colored(snapshot(),0xffff)==1024);
  MenuDisplay::setPowerSample(PowerSample::Refresh,255);
  run(back,40);
  assert(MenuDisplay::powerSampleReady()&&colored(snapshot(),0xffff)==4096&&at(0,0)==0xffff);
  run(back,65);
  assert(colored(snapshot(),0xffff)==4096&&at(64,0)==0xffff&&at(0,0)==0);
  fake_millis+=15000;
  run(back,300);
  assert(MenuDisplay::powerSample()==PowerSample::Normal&&!MenuDisplay::status().blanked);
  assert(colored(snapshot(),0xffff)!=4096&&MenuDisplay::status().contrast==255);
  // Turning the picture: dark, the new remap, a whole frame (untransposed
  // windows for a quarter turn), then it fades in. A turn mark draws at a
  // row's right. Turning back restores the transposed windows.
  {MenuDisplay::activity();Scene turnedScene=back;turnedScene.turn[3]=MenuDisplay::kTurnClockwise;
   MenuDisplay::orient(1);MenuDisplay::service(turnedScene);
   {const auto& c=SPI1.commands;assert(c.size()>=3&&c[c.size()-3]==0xae&&c[c.size()-2]==0xa0&&c.back()==0x66);}
   assert(MenuDisplay::status().blanked&&MenuDisplay::orientation()==1);
   const unsigned across=horizontalStrips;run(turnedScene,300);
   assert(!MenuDisplay::status().blanked&&horizontalStrips-across==MenuDisplay::kStrips&&MenuDisplay::status().contrast==255);
   assert(!at(120,33)&&at(122,33)&&!at(125,33)&&at(126,33)); // The clockwise mark's top row: ..XXX.X, its arrowhead at the right.
   MenuDisplay::orient(2);MenuDisplay::service(turnedScene);assert(SPI1.commands.back()==0x65);
   const unsigned before=horizontalStrips;run(turnedScene,300);assert(horizontalStrips==before);
   MenuDisplay::orient(0);MenuDisplay::service(back);assert(SPI1.commands.back()==0x77&&MenuDisplay::orientation()==0);
   run(back,300);assert(horizontalStrips==before&&!at(120,33));}
  // The turn card: the board picture upright at first, then turned the way to
  // turn the board under the arrow's arc, then dark.
  {Scene card=back;card.turnCard=MenuDisplay::kTurnClockwise;card.turnSince=fake_millis;MenuDisplay::activity();
   // The first lit pixel in from the left along the centre row, and down from the top along the centre column.
   const auto white=[](unsigned x,unsigned y){const uint16_t c=at(x,y);return (c>>11)>=24&&((c>>5)&63)>=48&&(c&31)>=24;}; // Antialiased edges.
   const auto fromLeft=[]{unsigned x=0;while(x<128&&!at(x,66))++x;return x;};
   const auto fromTop=[]{unsigned y=12;while(y<128&&!at(64,y))++y;return y;};
   run(card,200);{const unsigned x=fromLeft();assert(x>=34&&x<=37&&(white(x,66)||white(x+1,66))&&!at(64,16));} // The board's left edge; no arc yet.
   run(card,900);{const unsigned y=fromTop();assert(y>=14&&y<=16&&at(64,16)==MenuDisplay::accent(MenuDisplay::Section::Layout));
    unsigned edge=19;while(edge<128&&!at(64,edge))++edge;assert(edge>=34&&edge<=39&&(white(64,edge)||white(64,edge+1)));} // Turned: that edge is at the top.
   run(card,500);assert(fromLeft()==128&&fromTop()==128);
   // Held a quarter clockwise and turning back: it starts as the first turn ended, and ends upright.
   const auto pose=[&](uint8_t way,uint8_t held,unsigned ms){Scene s=back;s.turnCard=way;s.turnFrom=held;s.turnSince=fake_millis;MenuDisplay::activity();run(s,ms);
     std::vector<uint16_t> p;for(unsigned y=36;y<97;++y)for(unsigned x=34;x<96;++x)p.push_back(at(x,y));return p;};
   const auto upright=pose(MenuDisplay::kTurnClockwise,0,250),turned=pose(MenuDisplay::kTurnClockwise,0,1100);
   assert(upright!=turned&&pose(MenuDisplay::kTurnAnticlockwise,1,250)==turned&&pose(MenuDisplay::kTurnAnticlockwise,1,1100)==upright);
   // Its keys wear the lights given: the first is top left, the last bottom right, and a dark key stays faint.
   {static uint16_t keys[133]={};keys[0]=0xf800;keys[132]=0x001f;MenuDisplay::setTurnKeys(keys);
    const auto shows=[](unsigned x,unsigned y,unsigned shift){unsigned best=0;for(unsigned dy=0;dy<3;++dy)for(unsigned dx=0;dx<3;++dx){const uint16_t c=at(x-1+dx,y-1+dy);best=std::max(best,unsigned(c>>shift&31));}return best;};
    pose(MenuDisplay::kTurnClockwise,0,250); // Key centres, from the picture's middle at (64,66), 16ths of a pixel.
    const unsigned x0=64+(-260+36)/16,y0=66-405/16,x1=64+(-260+9*72)/16,y1=66+(-405+13*62)/16;
    assert(shows(x0,y0,11)>=20&&shows(x1,y1,0)>=20&&shows(x1,y1,11)<8&&shows(64,66,11)>0&&shows(64,66,11)<8);
    // A quarter turn clockwise takes the top left to the top right.
    pose(MenuDisplay::kTurnClockwise,0,1100);assert(shows(64+405/16,66+(-260+36)/16,11)>=20);
    MenuDisplay::setTurnKeys(nullptr);}
   MenuDisplay::activity();run(back,100);}
  const unsigned afterWake=SPI1.attempts;
  back.lines[1][0]='C';MenuDisplay::service(back);MenuDisplay::service(back);assert(SPI1.pending);
  fake_millis+=51;MenuDisplay::service(back);
  assert(MenuDisplay::status().fault&&!MenuDisplay::status().ready);
  assert(SPI1.aborts==1&&!SPI1.transaction);
  MenuDisplay::service(back);assert(SPI1.attempts==afterWake+1);
  fake_millis+=30000;MenuDisplay::service(back);assert(MenuDisplay::status().blanked&&SPI1.commands.back()==0xae);
}

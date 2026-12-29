#include <cstddef>
#include "menu_display.h"
#include "alerts.h"
#include "menu_navigation.h"
#include "sketchbook_core.h"
#include "joystick_calibration.h"
#include "../config/hardware.h"
#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h> // Dependency discovery for the classic font below.
#include <glcdfont.c>
#include "orbit.h"
#include <hardware/gpio.h>
#include <hardware/spi.h>
#include <string.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/dma.h>
#endif
#if defined(ARDUINO_ARCH_RP2040)
// SRAM rasterizer. No loop may become an XIP memset/memcpy/strlen call.
#define MENU_RENDER_RAM __attribute__((noinline,section(".time_critical.hexboard_menu_render"),optimize("no-tree-loop-distribute-patterns")))
#define MENU_INLINE __attribute__((always_inline)) inline
#else
#define MENU_RENDER_RAM
#define MENU_INLINE inline
#endif
namespace {
using namespace HexBoardHardware;
using MenuDisplay::Scene;using MenuDisplay::Tween;using MenuDisplay::kRows;using MenuDisplay::kFooter;
using MenuDisplay::kStripRows;using MenuDisplay::kStrips;using MenuDisplay::kFull;
// Waveshare SSD1351 initialization, rotated 90 degrees clockwise from 0x74.
// Vertical RAM increment + column remap pairs with transposed address windows.
// Commands are deliberately stepped. The remap (0xa0) comes from kRemap.
struct Command {uint8_t op,count,data[3];};
constexpr Command kInitCommands[]={
 {0xfd,1,{0x12}},{0xfd,1,{0xb1}},{0xae,0,{}},{0xb3,1,{0xf1}},
 {0xca,1,{0x7f}},{0xa0,1,{0x77}},{0xa1,1,{0}},{0xa2,1,{0}},
 {0xab,1,{1}},{0xb4,3,{0xa0,0xb5,0x55}},{0xc1,3,{0xc8,0x80,0xc0}},
 {0xc7,1,{0x0f}},{0xb1,1,{0x32}},{0xb2,3,{0xa4,0,0}},
 {0xbb,1,{0x17}},{0xb6,1,{1}},{0xbe,1,{5}},{0xa6,0,{}}};
constexpr unsigned kInitCount=sizeof(kInitCommands)/sizeof(kInitCommands[0]);
// Remap per orientation, in quarter turns from the default. Reversing
// both column and scan order turns the picture half way (0x77/0x65, 0x74/0x66);
// horizontal increment with untransposed windows turns it a quarter. Checked
// on a board: with these, the screen and stick follow a turned layout. Strips
// keep their buffer order throughout.
constexpr uint8_t kRemap[4]={0x77,0x66,0x65,0x74};
constexpr bool horizontal(uint8_t quarters){return quarters&1;}
// Gray-scale pulse widths GS1..GS63 (DCLKs, rising to 180): a perceptual curve
// replacing the linear table, so dark tints, fades and motion step evenly.
constexpr uint8_t kGamma[63]={
 0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,0x10,0x11,
 0x12,0x13,0x15,0x17,0x19,0x1b,0x1d,0x1f,0x21,0x23,0x25,0x27,0x2a,0x2d,0x30,0x33,
 0x36,0x39,0x3c,0x3f,0x42,0x45,0x48,0x4c,0x50,0x54,0x58,0x5c,0x60,0x64,0x68,0x6c,
 0x70,0x74,0x78,0x7d,0x82,0x87,0x8c,0x91,0x96,0x9b,0xa0,0xa5,0xaa,0xaf,0xb4};
constexpr uint8_t kContrast[3]={0xc8,0x80,0xc0}; // Per-color currents at full brightness.
// Animation timing, milliseconds.
constexpr uint32_t kSlideMs=180,kGlideMs=65,kKnobMs=140,kMeterMs=140,kFlashMs=180,kProgressMs=200,kLockMs=150;
constexpr uint32_t kFadeOutMs=1500,kFadeInMs=260,kShimmerMs=1400,kShimmerFrameMs=33;
// A resting page falls to about a fifth of full current eight seconds after the
// last touch(), which is what protects the panel while playing keeps it on.
constexpr uint32_t kRestMs=8000,kRestFadeMs=1200,kRestLevel=56;
// Over that, the page's static content fades out with the dim (Scene::restHide)
// or to half (restDim), and restDim fades out too after kTapeOnlyMs.
constexpr uint16_t kAll=0xffff;
constexpr uint16_t kGray=0x8410,kTrack=0x3186;
constexpr uint16_t kPaper=MenuDisplay::accent(MenuDisplay::Section::Sketchbook);
constexpr uint16_t kMint=0x6f34,kAmber=0xfd68,kFaint=0x2104,kFuture=0x2945;

Scene current,outgoing;
// Performance tape notes: the caller's live array, and the copy latched with `current`.
const SketchbookCore::RollNote* tapeSource=nullptr;
SketchbookCore::RollNote tapeShown[SketchbookCore::kTapeNotes];
// Sound editor art: the caller's list, and the copy latched with `current`.
const MenuDisplay::Art* artSource=nullptr;
MenuDisplay::Art artShown;
// Performance's ring: the caller's, and the copy latched with `current`.
const MenuDisplay::Ring* ringSource=nullptr;
MenuDisplay::Ring ringShown;
// SRAM copy of the 5x7 font: the SRAM rasterizer otherwise reads every glyph
// column through the shared XIP cache.
uint8_t glyphs[256*5];
#if defined(ARDUINO_ARCH_RP2040)
static_assert(sizeof(font)==sizeof(glyphs),"Classic 5x7 font layout");
#endif
MenuDisplay::Status stats;
uint32_t idleMs=MenuDisplay::kSleepMs; // The page showing sets how long the panel stays on.
uint32_t deadline=0,transferAt=0,lastActivity=0,lastTouch=0,fadeInAt=0,contrastAt=0;
bool resting=false;
uint16_t restHideShown=256,restDimShown=256,restRingShown=256;uint32_t restAt=0; // Resting levels on the panel now.
// The ring is what its notes are read against: once notes have been on it, it
// stays at half for kRingKeepMs after the last one, however long the page has rested.
constexpr uint32_t kRingKeepMs=8000;uint32_t ringNoteAt=0;bool ringNoted=false;
// Strip launch time (micros) and measured wire time per byte (Q16 µs), which in
// SPI mode 0 includes the controller's gap between bytes.
uint32_t launchUs=0,byteQ16=0,nominalByteQ16=0;
unsigned phase=0,commandIndex=0,row=0,strip=0;
bool pending=false,first=true,inFrame=false;
uint8_t orientWanted=0,orientShown=0; // Picture orientation (kRemap index): asked, and on the panel.
uint16_t dirty=0;
using MenuDisplay::PowerSample;
PowerSample sampleRequested=PowerSample::Normal,sampleMode=PowerSample::Normal;
uint8_t sampleContrast=0,samplePhase=0;
uint32_t sampleDeadline=0,sampleNextFrame=0;
bool sampleReady=false;
// Pixel strip, byte-swapped RGB565 so MSB-first DMA sends it unchanged.
alignas(4) uint16_t tile[128*kStripRows];

// sin(0..90 degrees), Q12, for the turn card's angles; read once per frame.
constexpr int16_t kSine[91]={0,71,143,214,286,357,428,499,570,641,711,782,852,921,991,1060,1129,1198,1266,1334,1401,1468,1534,1600,1666,1731,1796,1860,1923,1986,2048,2110,2171,2231,2290,2349,2408,2465,2522,2578,2633,2687,2741,2793,2845,2896,2946,2996,3044,3091,3138,3183,3228,3271,3314,3355,3396,3435,3474,3511,3547,3582,3617,3650,3681,3712,3742,3770,3798,3824,3849,3873,3896,3917,3937,3956,3974,3991,4006,4021,4034,4046,4056,4065,4074,4080,4086,4090,4094,4095,4096};
int sineQ12(int degrees){degrees%=360;if(degrees<0)degrees+=360;
  return degrees<=90?kSine[degrees]:degrees<=180?kSine[180-degrees]:degrees<=270?-kSine[degrees-180]:-kSine[360-degrees];}
int cosineQ12(int degrees){return sineQ12(degrees+90);}
// Per-frame animation values, evaluated once when a frame latches.
struct Frame {
  uint32_t now=0; int16_t dxIn=0,dxOut=0; bool slide=false;
  int16_t barY=-1; uint8_t flash=0; int16_t shimmerX=-100,lockT=-1;
  uint16_t knob[kRows]={}; uint8_t meter[kRows]={}; int8_t progress=-1,load=-1;
  uint16_t hide=256,dim=256,ringDim=256; // Resting levels for restHide and restDim content and the ring, of 256.
  // The hexagon, between Performance's ring and the quick menu: its centre, its
  // scale of the menu's size (Q8), vertices, the ring's dots and what is lit.
  int16_t hexCx=64,hexCy=64,hexK=256,hexX[6]={},hexY[6]={};
  uint8_t stepX[MenuDisplay::Ring::kSteps]={},stepY[MenuDisplay::Ring::kSteps]={},noteX[MenuDisplay::Ring::kNotes]={},noteY[MenuDisplay::Ring::kNotes]={};
  uint16_t page=256,dots=256,corners=0,names=0; // Performance's text and tape; ring dots; menu dots; menu names.
  // Turn card: brightness, the board picture's rotation (Q12 cosine and sine),
  // the arrow's arc as up to two spans of at most 90 degrees (unit vectors,
  // Q12) and its head, a triangle in pixels.
  uint16_t turnLevel=0; int16_t turnCos=4096,turnSin=0; int8_t turnSign=1; uint8_t turnSpans=0;
  int16_t arcFrom[2][2]={},arcTo[2][2]={}; int16_t head[3][2]={},headBox[4]={}; // headBox: x0,y0,x1,y1.
  int32_t headN[3][3]={}; // Head edges: inward unit normal (Q12) and offset; distance = n.p - offset.
} f;
uint32_t slideAt=0,flashAt=0,shimmerAt=0,lockAt=0;int8_t slideDir=0;bool sliding=false,flashing=false,locking=false,revealMoving=false;
Tween bar,knobs[kRows],meters[kRows],progressT,loadT;
uint16_t animRegion=0;bool animFull=false;uint32_t powerAt=0;

MENU_INLINE uint16_t swap16(uint16_t c){return uint16_t(c<<8|c>>8);}
// Channel-wise RGB565 scale by level/256, and blend a->b by t/256.
MENU_INLINE uint16_t scale(uint16_t c,unsigned level){
  if(level>=256)return c;
  return uint16_t(((c>>11)*level>>8)<<11|(((c>>5)&63)*level>>8)<<5|((c&31)*level>>8));
}
MENU_INLINE uint16_t mix(uint16_t a,uint16_t b,unsigned t){
  if(t>=256)return b;
  const int r=int(a>>11)+((int(b>>11)-int(a>>11))*int(t)>>8);
  const int g=int((a>>5)&63)+((int((b>>5)&63)-int((a>>5)&63))*int(t)>>8);
  const int bl=int(a&31)+((int(b&31)-int(a&31))*int(t)>>8);
  return uint16_t(r<<11|g<<5|bl);
}
MENU_INLINE unsigned length(const char* s){unsigned n=0;while(s[n])++n;return n;}
MENU_INLINE void put(int x,int y,uint16_t c){
  if(unsigned(y-int(row))>=kStripRows||unsigned(x)>=128)return;
  tile[unsigned(y-int(row))*128+unsigned(x)]=swap16(c);
}
// Over what the strip already holds, t of 256.
MENU_INLINE void blend(int x,int y,uint16_t c,unsigned t){
  if(unsigned(y-int(row))>=kStripRows||unsigned(x)>=128)return;
  uint16_t& at=tile[unsigned(y-int(row))*128+unsigned(x)];at=swap16(mix(swap16(at),c,t));
}
MENU_INLINE void span(int x0,int x1,int y,uint16_t c){
  if(unsigned(y-int(row))>=kStripRows)return;
  if(x0<0)x0=0;if(x1>128)x1=128;
  uint16_t* line=&tile[unsigned(y-int(row))*128];const uint16_t s=swap16(c);
  for(int x=x0;x<x1;++x)line[x]=s;
}
MENU_INLINE void rect(int x0,int y0,int x1,int y1,uint16_t c){
  if(y0<int(row))y0=int(row);if(y1>int(row+kStripRows))y1=int(row+kStripRows);
  for(int y=y0;y<y1;++y)span(x0,x1,y,c);
}
MENU_INLINE bool rows(int top,int bottom){return top<int(row+kStripRows)&&bottom>int(row);}
// A moving highlight sweeps in-progress notices.
MENU_INLINE uint16_t shimmer(uint16_t base,int x){
  const int d=x-f.shimmerX,a=d<0?-d:d;const uint16_t dim=scale(base,150);
  return a>=16?dim:mix(dim,0xffff,unsigned(16-a)*256/16);
}
// Rasterize only the strip's glyph rows. Bold double-strikes each column.
MENU_INLINE void text(int x,int y,const char* s,uint16_t color,int right=128,bool bold=false,bool shine=false){
  int top=y,bottom=y+8;
  if(top<int(row))top=int(row);if(bottom>int(row+kStripRows))bottom=int(row+kStripRows);
  if(top>=bottom)return;
  if(right>128)right=128;
  const uint16_t swapped=swap16(color);const int advance=bold?7:6;
  for(unsigned c=0;s[c];++c){
    const int cx=x+int(c)*advance;if(cx>=right)break;if(cx+6<0)continue;
    const uint8_t* g=&glyphs[uint8_t(s[c])*5];
    for(int py=top;py<bottom;++py){
      const unsigned bit=unsigned(py-y);unsigned pattern=0;
      for(unsigned col=0;col<5;++col)pattern|=((g[col]>>bit)&1u)<<col;
      if(!pattern)continue;
      if(bold)pattern|=pattern<<1;
      uint16_t* line=&tile[unsigned(py-int(row))*128];
      for(int px=cx;pattern;++px,pattern>>=1)
        if((pattern&1)&&px>=0&&px<right)line[px]=shine?swap16(shimmer(color,px)):swapped;
    }
  }
}
// Compact silhouettes share a one-pixel stroke; no bitmap library or heap.
constexpr uint8_t icons[4][7]={
 {8,12,10,10,56,120,48}, // note / presets
 {28,34,85,42,85,34,28}, // hex lattice / layout
 {34,34,34,62,8,8,8}, // tuning fork
 {64,96,48,24,12,6,2} // ascending steps / scale
};
constexpr uint8_t smallIcons[2][7]={
 {8,54,65,65,65,54,8}, // the quick menu's hexagon
 {63,97,45,97,45,97,63} // the Sketchbook's notebook
};
constexpr uint16_t utilityIcons[2][9]={
 {56,68,130,130,130,68,40,56,56}, // bulb and socket
 {40,254,130,387,130,387,130,254,40} // MCU outline, two pins per side
};
// Turn marks, 7x7: clockwise, half turn, anticlockwise (MenuDisplay::kTurn*).
constexpr uint8_t turnMarks[3][7]={
 {29,35,71,64,65,34,28},   // up the left and over the top to an arrowhead at the upper right
 {56,68,68,68,95,78,68},   // a U-turn
 {92,98,113,1,65,34,28}    // its mirror: the arrowhead at the upper left
};
MENU_INLINE void turnMark(unsigned kind,int x,int y,uint16_t color){
 for(int py=int(row);py<int(row+kStripRows);++py)if(py>=y&&py<y+7)
  for(int dx=0;dx<7;++dx)if(turnMarks[kind-1][py-y]&(1<<(6-dx)))put(x+dx,py,color);
}
MENU_INLINE void icon(unsigned i,int x,int y,uint16_t color){
 if(i>=4){x-=1;y-=2;for(int py=int(row);py<int(row+kStripRows);++py)if(py>=y&&py<y+9)
  for(int dx=0;dx<9;++dx)if(utilityIcons[i-4][py-y]&(1<<(8-dx)))put(x+dx,py,color);
  return;}
 for(int py=int(row);py<int(row+kStripRows);++py)if(py>=y&&py<y+7)
  for(int dx=0;dx<7;++dx)if(icons[i][py-y]&(1<<(6-dx)))put(x+dx,py,color);
}
// A row's icon (MenuDisplay::kIcon*).
MENU_INLINE void rowIcon(unsigned kind,int x,int y,uint16_t color){
 const uint8_t* shape=kind>=MenuDisplay::kIconMenu?smallIcons[kind-MenuDisplay::kIconMenu]:icons[kind-1];
 for(int py=int(row);py<int(row+kStripRows);++py)if(py>=y&&py<y+7)
  for(int dx=0;dx<7;++dx)if(shape[py-y]&(1<<(6-dx)))put(x+dx,py,color);
}
// Rounded 16x7 switch; k slides the knob from off (0) to on (256).
MENU_INLINE void toggle(int x0,int top,unsigned k,uint16_t accent,unsigned level){
  const uint16_t track=scale(mix(0x2945,scale(accent,176),k),level),knob=scale(mix(0x8c71,0xffff,k),level);
  for(int dy=0;dy<7;++dy){const int inset=dy==0||dy==6?2:dy==1||dy==5?1:0;span(x0+inset,x0+16-inset,top+1+dy,track);}
  const int cx=x0+3+int(k*9>>8),cy=top+4;
  for(int dy=-2;dy<=2;++dy){const int w=dy==-2||dy==2?1:2;span(cx-w,cx+w+1,cy+dy,knob);}
}
// Header: optional dim parent, chevron, then the bold title; a fading accent
// rule separates it from the list. x=90 stays blank before the speaker at x=91.
MENU_INLINE void header(const Scene& s,int dx,uint16_t accent,unsigned level){
  const char* title=s.lines[0];if(!title[0])return;
  const int right=MenuDisplay::kStatusX+(dx<0?dx:0);
  const int cl=int(length(s.crumb));
  const auto layout=MenuDisplay::headerLayout(int(length(title)),cl);
  int x=1+dx;
  if(layout.crumb){
    const uint16_t gray=scale(kGray,level);
    text(x,1,s.crumb,gray,right);x+=cl*6;
    for(int i=0;i<5;++i)put(x+2+(i<3?i:4-i),2+i,gray);
    x+=8;
  }
  text(x,1,title,scale(accent,level),right,layout.bold);
  if(rows(11,12))for(int px=0;px<128;++px){const int fade=255-px*2;if(fade<=0)break;put(dx+px,11,scale(accent,unsigned(fade)*level>>8));}
}
// Joystick plot ring: a three-pixel band with half-intensity edges, within (R-2)..(R+2).
constexpr int kPlotR=MenuDisplay::kStickRadius,kPlotCore0=(kPlotR-1)*(kPlotR-1),kPlotCore1=(kPlotR+1)*(kPlotR+1);
constexpr int kPlotSoft0=(kPlotR-2)*(kPlotR-2)+kPlotR,kPlotSoft1=(kPlotR+2)*(kPlotR+2)-kPlotR;
// Ring |x| extent for each row |y|; inner<0 marks a row without ring pixels.
struct RingSpans { int8_t inner[kPlotR+3],outer[kPlotR+3]; };
constexpr RingSpans ringSpans(){
  RingSpans spans{};
  for(int y=0;y<=kPlotR+2;++y){
    int inner=-1,outer=-1;
    for(int x=0;x<=kPlotR+2;++x){const int d=x*x+y*y;if(d>=kPlotSoft0&&d<=kPlotSoft1){if(inner<0)inner=x;outer=x;}}
    spans.inner[y]=int8_t(inner);spans.outer[y]=int8_t(outer);
  }
  return spans;
}
// SRAM copy written by begin(): a never-written table would be placed in flash.
RingSpans ringSpan;
MENU_INLINE void ringPixel(const Scene& s,int dx,int x,int y,int py,uint16_t accent,unsigned glow,unsigned filled){
  using namespace MenuDisplay;
  const int d=x*x+y*y;bool lit=true;uint16_t on=kMint;
  if(s.stickStep==kStickCheckStep)lit=false;
  else if(s.stickStep==kStickCenterStep){lit=JoystickCalibration::sector(x,y)<filled;on=accent;}
  else if(s.stickStep==kStickRimStep)lit=(s.stickTargets>>JoystickCalibration::sector(x,y))&1;
  uint16_t c=lit?scale(on,glow):kTrack;
  if(d<kPlotCore0||d>kPlotCore1)c=scale(c,128);
  put(dx+kStickX+x,py,c);
}
// Joystick plot: step bar, rim ring, crosshair, centered target and cursor.
// The ring fills clockwise with hold-still progress, lights reached rim
// sectors, then glows while a centered stick is ready to save. Rows visit only
// ring, crosshair, target, cursor and check-mark pixels.
MENU_INLINE void stickPlot(const Scene& s,int dx,uint16_t accent){
  using namespace MenuDisplay;
  if(s.stickStep!=kStickCheckStep&&rows(14,16))
    for(int i=0;i<3;++i)rect(dx+4+i*41,14,dx+42+i*41,16,i<s.stickStep?kMint:i==s.stickStep?accent:kFuture);
  constexpr int cx=kStickX,cy=kStickY,R=kPlotR;
  if(!rows(cy-R-3,cy+R+4))return;
  const unsigned tri=s.stickPulse<8?s.stickPulse:15u-(s.stickPulse&15);
  const unsigned glow=(s.stickFlags&kStickReady)?176+tri*80/7:256;
  const int b=s.stickBand<3?3:s.stickBand;
  const bool saved=s.stickFlags&kStickSaved; // The check mark stands alone in the ring.
  const uint16_t target=s.stickCentered?kMint:kGray;
  const bool cursor=(s.stickFlags&kStickCursor)&&s.input;
  const uint16_t dot=s.stickCentered?kMint:s.stickStep==kStickCheckStep?kAmber:0xffff;
  const unsigned filled=unsigned(s.stickProgress)*JoystickCalibration::kSectors/100;
  for(int py=int(row);py<int(row+kStripRows);++py){
    if(py<cy-R-2||py>cy+R+2)continue;
    const int y=py-cy,ay=y<0?-y:y;
    if(ringSpan.inner[ay]>=0)
      for(int x=ringSpan.inner[ay];x<=ringSpan.outer[ay];++x){
        ringPixel(s,dx,x,y,py,accent,glow,filled);if(x)ringPixel(s,dx,-x,y,py,accent,glow,filled);
      }
    if(!saved){
      if(!y)span(dx+cx-(R-5),dx+cx+R-4,py,kFaint);
      else if(ay<=R-5)put(dx+cx,py,kFaint);
      if(ay<=b+1)for(int x=-b-1;x<=b+1;++x){const int d=x*x+y*y;if(d>=b*b-b&&d<=b*b+b)put(dx+cx+x,py,target);}
    }
    if(cursor){
      const int cyy=py-cy-s.stickY;
      if(cyy>=-3&&cyy<=3)for(int x=-3;x<=3;++x){const int d=x*x+cyy*cyy;if(d<=12)put(dx+cx+s.stickX+x,py,d<=6?dot:scale(dot,140));}
    }
    if(saved){
      // Check mark: a short down-right stroke into a long up-right stroke.
      for(int x=-10;x<=11;++x){
        const int a=y-(x+10),bb=y-(4-x);
        if((x<=-3&&a>=-1&&a<=1)||(x>=-3&&bb>=-1&&bb<=1))put(dx+cx+x,py,kMint);
      }
    }
  }
}
// Power artwork: HUD corner brackets, battery glyphs, the Power page gauge,
// notice cards and the shutdown collapse. Arithmetic only: no tables or calls.
MENU_INLINE int32_t easeOut(int32_t p){if(p<=0)return 0;if(p>=kFull)return kFull;const int32_t q=kFull-p;return kFull-q*q/kFull;}
MENU_INLINE uint16_t levelColor(int percent){
  using MenuDisplay::Section;
  return MenuDisplay::accent(percent<=15?Section::Presets:percent<=50?Section::Tuning:Section::Layout);
}
MENU_INLINE void percentText(char* out,int percent){
  unsigned n=0;
  if(percent<0){out[n++]='-';out[n++]='-';}
  else{if(percent>=100)out[n++]='1';if(percent>=10)out[n++]=char('0'+percent/10%10);out[n++]=char('0'+percent%10);out[n++]='%';}
  out[n]=0;
}
// Double-size 5x7 text, 12 pixels per character.
// Double-size text: all eight font rows, so descenders (g j p q y) keep their tails.
MENU_INLINE void bigText(int x,int y,const char* s,uint16_t color){
  int top=y,bottom=y+16;
  if(top<int(row))top=int(row);if(bottom>int(row+kStripRows))bottom=int(row+kStripRows);
  if(top>=bottom)return;
  for(unsigned c=0;s[c];++c){
    const int cx=x+int(c)*12;const uint8_t* g=&glyphs[uint8_t(s[c])*5];
    for(int py=top;py<bottom;++py){
      const unsigned bit=unsigned(py-y)/2;
      for(unsigned col=0;col<5;++col)if((g[col]>>bit)&1)span(cx+int(col)*2,cx+int(col)*2+2,py,color);
    }
  }
}
// L-shaped corners of the rectangle (x0,y0)-(x1,y1), inclusive.
MENU_INLINE void brackets(int x0,int y0,int x1,int y1,int arm,uint16_t c){
  for(int py=int(row);py<int(row+kStripRows);++py){
    if(py==y0||py==y1){span(x0,x0+arm,py,c);span(x1-arm+1,x1+1,py,c);}
    if((py>=y0&&py<y0+arm)||(py>y1-arm&&py<=y1)){put(x0,py,c);put(x1,py,c);}
  }
}
// Leave the same inset on all four sides. Even the last few percent
// have distinct widths on the large battery, while zero stays empty.
MENU_INLINE void batteryGlyph(int x,int y,int w,int h,int percent,uint16_t edge,uint16_t fill){
  if(!rows(y,y+h))return;
  constexpr int inset=3;
  const int width=percent>0?((w-2*inset)*percent+99)/100:0;
  const int nubTop=y+h/3,nubBottom=y+h-1-h/3;
  for(int py=int(row);py<int(row+kStripRows);++py){
    if(py<y||py>=y+h)continue;
    if(py==y||py==y+h-1)span(x,x+w,py,edge);else{put(x,py,edge);put(x+w-1,py,edge);}
    if(py>=nubTop&&py<=nubBottom)span(x+w,x+w+3,py,edge);
    if(width && py>=y+inset && py<y+h-inset)span(x+inset,x+inset+width,py,fill);
  }
}
// Power page readout: big percentage, status chip and a 23-segment bar with
// charge-limit (amber) and saver (coral) ticks. Charging sends a highlight
// through the lit segments, faster at higher gauge rates.
constexpr int kGaugeSegments=23,kGaugeX=6,kGaugeY=66,kGaugeH=8,kGaugeW=kGaugeSegments*5;
MENU_INLINE int gaugeX(int percent){return kGaugeX+percent*kGaugeW/100-1;}
MENU_INLINE void powerGauge(const Scene& s,int dx,uint16_t accent){
  using MenuDisplay::Section;using namespace MenuDisplay;
  const int pct=s.batteryPercent;const uint16_t level=pct<0?kGray:levelColor(pct);
  brackets(dx+1,45,dx+126,111,5,shade(accent));
  if(rows(48,62)){char number[6];percentText(number,pct);bigText(dx+8,48,number,level);}
  if(rows(49,60)){
    const char* chip="No gauge";uint16_t color=kGray;
    if(s.powerFlags&kPowerDraining){chip="Fault";color=MenuDisplay::accent(Section::Presets);}
    else if(s.powerFlags&kPowerAbsent){chip="No battery";color=kGray;}
    else if(s.powerFlags&kPowerSaving){chip="Saver on";color=MenuDisplay::accent(Section::Presets);}
    else if(s.powerFlags&kPowerHeld){chip="At limit";color=MenuDisplay::accent(Section::Layout);}
    else if(s.powerFlags&kPowerCharging){chip="Charging";color=MenuDisplay::accent(Section::Tuning);}
    else if(s.powerFlags&kPowerBattery){chip="On battery";color=MenuDisplay::accent(Section::Scale);}
    else if(pct>=99){chip="Full";color=MenuDisplay::accent(Section::Layout);}
    else if(pct>=0)chip="USB power";
    const int x1=dx+125,x0=x1-int(length(chip))*6-5;
    rect(x0,49,x1,60,shade(color));text(x0+3,51,chip,color);
  }
  if(!rows(kGaugeY-3,kGaugeY+kGaugeH+4))return;
  const int lit=pct<=0?0:(pct*kGaugeSegments+99)/100;
  int head=-100;
  if((s.powerFlags&kPowerCharging)&&!(s.powerFlags&kPowerHeld)&&lit){
    const int rate=s.chargeRate>0?s.chargeRate:0,period=rate>=225?600:2400-rate*8;
    head=int(f.now%uint32_t(period))*(lit+6)/period-3;
  }
  const uint16_t amber=MenuDisplay::accent(Section::Tuning),coral=MenuDisplay::accent(Section::Presets);
  const int limitX=s.chargeLimit&&s.chargeLimit<100?dx+gaugeX(s.chargeLimit):-1;
  const int saverX=s.saverLevel?dx+gaugeX(s.saverLevel):-1;
  for(int py=int(row);py<int(row+kStripRows);++py){
    if(py>=kGaugeY&&py<kGaugeY+kGaugeH)for(int i=0;i<kGaugeSegments;++i){
      uint16_t c=kTrack;
      if(i<lit){
        c=py==kGaugeY?mix(level,0xffff,90):level;
        const int d=head-i;if(d>=0&&d<3)c=mix(c,0xffff,unsigned(210-d*70));
      }
      span(dx+kGaugeX+i*5,dx+kGaugeX+i*5+4,py,c);
    }
    const bool above=py==kGaugeY-3||py==kGaugeY-2,below=py==kGaugeY+kGaugeH+1||py==kGaugeY+kGaugeH+2;
    if(limitX>=0&&(above||below))put(limitX,py,amber);
    if(saverX>=0&&(below||py==kGaugeY+kGaugeH+3))put(saverX,py,coral);
  }
}
// Warning, saver and shutdown cards: brackets lock on as the card opens, then a
// battery glyph and big percentage. Warning pulses its cells; saver dims a row
// of key-colored LEDs on the same 1.5 s as the real fade; shutdown blinks an
// empty cell.
// Clockwise angle from straight up, 0..4096 per turn, without trigonometry:
// a monotonic "diamond" angle is enough to fill a ring in order.
MENU_INLINE int clockwise(int x,int y){
  const int ux=x,uy=-y;
  if(ux>=0&&uy>0)return 1024*ux/(ux+uy);
  if(ux>0&&uy<=0)return 1024+1024*(-uy)/(ux-uy);
  if(ux<=0&&uy<0)return 2048+1024*(-ux)/(-ux-uy);
  return 3072+1024*uy/(uy-ux);
}
// Power symbol at (64,43): a ring open at the top and a stem. `lit` of 4096
// fills the ring clockwise from the gap; unlit parts stay dim.
MENU_INLINE void powerSymbol(int dx,unsigned lit,uint16_t on,uint16_t off){
  for(int py=int(row);py<int(row+kStripRows);++py){
    const int y=py-43;
    if(y < -12 || y > 12)continue;
    for(int x=-12;x<=12;++x){
      const int r=x*x+y*y;
      if(r>=90 && r<=144 && (y>=0 || x < -4 || x > 4))put(dx+64+x,py,unsigned(clockwise(x,y))<=lit?on:off);
    }
  }
  rect(dx+63,29,dx+66,43,lit>=4096?on:mix(off,on,lit*256/4096));
}
MENU_INLINE void powerCard(const Scene& s,int dx,uint16_t accent){
  using MenuDisplay::Section;using namespace MenuDisplay;
  const uint32_t t=f.now-s.powerSince;
  if(s.power==kPowerHold){
    // Holding the power button: brackets close in and the ring fills until the
    // hold locks in, where the collapse takes over.
    const int32_t p=t>=kPowerHoldMs?kFull:int32_t(t)*kFull/int32_t(kPowerHoldMs);
    // They slide in from the sides only, staying clear of the footer.
    const int open=int(kFull-p)*16/kFull;
    brackets(dx+4-open,15,dx+123+open,113,7,mix(scale(accent,120),0xffff,unsigned(p)*160/kFull));
    powerSymbol(dx,unsigned(p)*4096/kFull,mix(accent,0xffff,unsigned(p)*96/kFull),shade(accent));
    return;
  }
  const int open=t>=kPowerLockMs?0:int(kFull-easeOut(int32_t(t)*kFull/int32_t(kPowerLockMs)))*12/kFull;
  const uint16_t frame=t>=kPowerLockMs?scale(accent,200):mix(0xffff,accent,unsigned(t)*256/kPowerLockMs);
  brackets(dx+4-open,15-open,dx+123+open,115+open,7,frame);
  if(s.power==kPowerOff){powerSymbol(dx,4096,accent,accent);return;} // Above the idle caption.
  if(s.power==kPowerShutdown){
    batteryGlyph(dx+35,22,54,26,0,(t/500)%2?scale(accent,70):accent,0);
    return;
  }
  const int pct=s.batteryPercent;
  const uint16_t level=s.power==kPowerDrain?accent:pct<0?kGray:levelColor(pct); // A fault is never green.
  uint16_t fill=level;
  if(s.power==kPowerWarning||s.power==kPowerDrain){const unsigned phase=unsigned(f.now%1200),tri=phase<600?phase:1200-phase;fill=scale(level,140+tri*116/600);}
  batteryGlyph(dx+18,23,44,20,pct,0xbdf7,fill);
  if(rows(26,40)){char number[6];percentText(number,pct);bigText(dx+72,26,number,level);}
  if(s.power==kPowerSaver&&rows(48,52))for(int i=0;i<12;++i){
    // Each LED fades through its own twelfth of the fade, left to right.
    constexpr int slice=int(kPowerLedFadeMs)/12;
    const int left=slice*(i+1)-int(t);
    const unsigned b=left<=0?0:left>=slice?256:unsigned(left)*256/slice;
    rect(dx+12+i*9,48,dx+16+i*9,52,b?scale(MenuDisplay::accent(Section(1+i%6)),b):kFaint);
  }
}
// Shutdown, after the message: the picture collapses to a bright line, the line
// to a dot, and the dot fades out before power is removed.
MENU_INLINE void collapse(uint32_t t,uint16_t accent){
  using namespace MenuDisplay;
  if(t>=kCollapseEndMs)return;
  if(t<kCollapseLineMs){
    const int32_t e=easeOut(int32_t(t-kCollapseAtMs)*kFull/int32_t(kCollapseLineMs-kCollapseAtMs));
    const int half=1+int(58*(kFull-e)/kFull);
    rect(0,64-half,128,64+half,mix(scale(accent,170),0xffff,unsigned(e)*256/kFull));
    span(0,128,64-half,0xffff);span(0,128,63+half,0xffff);
  }else if(t<kCollapseDotMs){
    const int32_t e=easeOut(int32_t(t-kCollapseLineMs)*kFull/int32_t(kCollapseDotMs-kCollapseLineMs));
    const int half=2+int(62*(kFull-e)/kFull);
    rect(64-half,63,64+half,65,0xffff);span(64-half,64+half,62,scale(accent,120));span(64-half,64+half,65,scale(accent,120));
  }else{
    const unsigned b=unsigned(kCollapseEndMs-t)*256/(kCollapseEndMs-kCollapseDotMs);
    rect(62,63,66,65,scale(0xffff,b));put(61,64,scale(accent,b/2));put(66,64,scale(accent,b/2));
  }
}
// Sketchbook roll thumbnail: two-pixel note bars over a baseline, revealed
// left to right; notes under the playhead light white.
MENU_INLINE void sketchRoll(const Scene& s,int dx,int x0,int y0,int x1,int y1,unsigned reveal){
  if(!rows(y0,y1+1))return;
  const uint16_t paper=MenuDisplay::accent(MenuDisplay::Section::Sketchbook);
  span(dx+x0,dx+x1+1,y1,kTrack);
  const int w=x1-x0,h=y1-y0-4,limit=x0+int(unsigned(w)*reveal/256),head=s.sketchPlayhead;
  for(unsigned i=0;i<s.sketchRollCount&&i<32;++i){
    const uint8_t* n=s.sketchRoll[i];
    const int a=x0+int(n[0])*w/255;int b=x0+int(n[1])*w/255-1;if(b<a+1)b=a+1;
    const int y=y1-3-int(n[2])*h/255;
    if(a>=limit||!rows(y,y+2))continue;
    const bool lit=head>=0&&head>=n[0]&&head<=n[1];
    rect(dx+a,y,dx+(b<limit?b:limit)+1,y+2,lit?0xffff:scale(paper,115+unsigned(n[3])*141/255));
  }
  if(head>=0){const int x=x0+head*w/255;for(int py=int(row);py<int(row+kStripRows);++py)if(py>=y0&&py<y1)put(dx+x,py,scale(0xffff,150));}
}
// Kept card: closing HUD brackets in paper, the name in two double-size words,
// the re-roll hint under it, the roll, sound and duration and the countdown bar.
MENU_INLINE void sketchArt(const Scene& s,int dx){
  using namespace MenuDisplay;
  if(s.sketch==kSketchList){sketchRoll(s,dx,4,14,123,40,256);return;}
  if(s.sketch==kSketchIdea){sketchRoll(s,dx,4,14,123,48,256);return;}
  const uint16_t paper=accent(Section::Sketchbook);
  const uint32_t t=f.now-s.sketchSince;
  const int open=t>=kSketchOpenMs?0:int(kFull-easeOut(int32_t(t)*kFull/int32_t(kSketchOpenMs)))*12/kFull;
  const uint16_t frame=t>=kSketchOpenMs?scale(paper,200):mix(0xffff,paper,unsigned(t)*256/kSketchOpenMs);
  brackets(dx+4-open,15-open,dx+123+open,115+open,7,frame);
  if(s.sketch!=kSketchCard)return;
  if(rows(20,36)){const int w=int(length(s.lines[2]))*12-2;bigText(dx+(128-w)/2,20,s.lines[2],paper);}
  if(rows(37,53)){const int w=int(length(s.lines[3]))*12-2;bigText(dx+(128-w)/2,37,s.lines[3],0xffff);}
  // The re-roll hint sits just under the name it changes.
  if(rows(56,64))text(dx+(128-int(length(s.lines[10]))*6)/2,56,s.lines[10],kGray);
  sketchRoll(s,dx,14,67,113,92,t>=kSketchRevealMs?256u:unsigned(t)*256/kSketchRevealMs);
  if(rows(97,105)){
    const int a=int(length(s.lines[9])),b=int(length(s.values[9])),x=(128-(a+2+b)*6)/2;
    text(dx+x,97,s.lines[9],s.sketchSoundColor?s.sketchSoundColor:0xffff);text(dx+x+(a+2)*6,97,s.values[9],0xbdf7);
  }
  if(rows(110,112)){rect(dx+14,110,dx+113,112,kFaint);rect(dx+14,110,dx+14+99*s.sketchCountdown/255,112,scale(paper,140));}
}
// Performance's recorder, right of the ring: a dot that lights while keys sound,
// the last 20 s scrolling right to left, and the phrase's length under it. The
// phrase a keep would take is paper (dots mark its start), older notes gray,
// sounding notes white.
MENU_INLINE void sketchTape(const Scene& s,int dx,unsigned level){
  using namespace MenuDisplay;
  const uint16_t paper=accent(Section::Sketchbook);
  const bool sounding=s.sketchFlags&kSketchSounding;
  constexpr int x0=kTapeLeft,w=kTapeRight-kTapeLeft;
  const int top=int(lineY(6)),cy=top+4;
  if(rows(top,top+10)){
    const uint16_t c=scale(sounding?accent(Section::Presets):kGray,level);
    for(int py=int(row);py<int(row+kStripRows);++py)if(py>=cy-3&&py<=cy+3)
      for(int px=-3;px<=3;++px){const int d=px*px+(py-cy)*(py-cy);if(d<=12&&(sounding||d>=5))put(dx+x0+3+px,py,c);}
    text(dx+x0+10,top+1,s.lines[6],scale(sounding?0xffff:kGray,level));
  }
  if(rows(kTapeBase+3,kTapeBase+11))text(dx+kTapeRight-int(length(s.values[6]))*6,kTapeBase+3,s.values[6],scale(paper,level));
  if(!rows(kTapeTop,kTapeBase+1))return;
  span(dx+x0,dx+x0+w,kTapeBase,scale(kTrack,level));
  constexpr int h=kTapeBase-kTapeTop-4;
  if(s.sketchPlayhead>=0){
    const int gx=x0+s.sketchPlayhead*w/255-2;const uint16_t dot=scale(paper,115*level/256);
    if(gx>=x0)for(int py=int(row);py<int(row+kStripRows);++py)if(py>=kTapeTop+2&&py<kTapeBase&&!(py&1))put(dx+gx,py,dot);
  }
  for(unsigned i=0;i<s.sketchRollCount&&i<SketchbookCore::kTapeNotes;++i){
    const auto& n=tapeShown[i];
    const int a=x0+int(n.x0)*w/255;int b=x0+int(n.x1)*w/255-1;if(b<a+1)b=a+1;
    if(b>=x0+w)b=x0+w-1;
    const int y=kTapeBase-3-int(n.y)*h/255;
    if(!rows(y,y+2))continue;
    const unsigned v=n.level&0x3f;
    const uint16_t c=(n.level&kTapeSounding)?0xffff:(n.level&kTapePhrase)?scale(paper,115+v*141/63):scale(kGray,110+v*80/63);
    rect(dx+a,y,dx+b+1,y+2,scale(c,level));
  }
}
// The hexagon's outline.
MENU_INLINE void hexOutline(int dx,uint16_t edge){
  for(unsigned i=0;i<6;++i){
    const unsigned j=(i+1)%6;const int xi=f.hexX[i]+dx,yi=f.hexY[i],xj=f.hexX[j]+dx,yj=f.hexY[j];
    // Rasterize only the strip's scanlines; no full-edge walk per strip.
    const int y0=yi<yj?yi:yj,y1=yi>yj?yi:yj;
    for(int py=int(row);py<int(row+kStripRows);++py){
      if(py<y0||py>y1)continue;
      const int px=xi+(xj-xi)*(py-yi)/(yj-yi);
      put(px,py,edge);
      // Shallow edges need a second pixel to remain connected.
      if(xi!=xj)put(px+(xj>xi?1:-1),py,edge);
    }
  }
}
// A dot `size` pixels out from its centre and within `limit` squared, over the outline.
MENU_INLINE void ringDot(int x,int y,int size,int limit,uint16_t color,unsigned level){
  if(!rows(y-size,y+size+1))return;
  for(int py=int(row);py<int(row+kStripRows);++py){
    const int d=py-y;if(d<-size||d>size)continue;
    for(int px=-size;px<=size;++px)if(px*px+d*d<=limit)blend(x+px,py,color,level);
  }
}
// A line between two of the ring's notes, from one's colour to the other's; `wide` adds a pixel.
MENU_INLINE void ringLine(int dx,unsigned i,unsigned j,uint16_t c0,uint16_t c1,int wide){
  int x0=f.noteX[i],y0=f.noteY[i],x1=f.noteX[j],y1=f.noteY[j];
  if(y0>y1){int t=x0;x0=x1;x1=t;t=y0;y0=y1;y1=t;const uint16_t c=c0;c0=c1;c1=c;}
  if(!rows(y0,y1+1))return;
  for(int py=y0<int(row)?int(row):y0;py<=y1&&py<int(row+kStripRows);++py){
    const int h=y1-y0,xa=h?x0+(x1-x0)*(py-y0)/h:x0<x1?x0:x1,xb=h?(py==y1?xa:x0+(x1-x0)*(py+1-y0)/h):x0<x1?x1:x0;
    const int a=xa<xb?xa:xb,b=xa<xb?xb:xa;
    if(h)span(dx+a,dx+(b>a?b:a+1)+wide,py,mix(c0,c1,unsigned((py-y0)*256/h)));
    else for(int px=a;px<=b;++px)put(dx+px,py,mix(x0<x1?c0:c1,x0<x1?c1:c0,unsigned(b>a?(px-a)*256/(b-a):0)));
  }
}
// The key over the scale's name, in the middle of the ring.
MENU_INLINE void ringLabel(int dx,unsigned level){
  constexpr int top=MenuDisplay::kRingY-RingLabel::kRows/2,left=MenuDisplay::kRingX-RingLabel::kMiddle;
  if(!level||ringShown.notes||!rows(top,top+RingLabel::kRows))return;
  const uint16_t key=scale(0xffff,level),name=scale(MenuDisplay::accent(MenuDisplay::Section::Scale),level);
  for(int py=int(row);py<int(row+kStripRows);++py){
    const int y=py-top;if(y<0||y>=RingLabel::kRows)continue;
    for(int b=0;b<RingLabel::kBytes;++b)for(unsigned bits=ringShown.label.bits[y][b],x=0;bits;bits=bits<<1&0xff,++x)
      if(bits&0x80)put(dx+left+b*8+int(x),py,y<int(ringShown.split)?key:name);
  }
}
// Performance's ring inside the outline: the chord's shape, then the steps, then its notes.
MENU_INLINE void ring(int dx,unsigned level,unsigned rest){
  if(!level)return;
  const auto& r=ringShown;const unsigned n=r.notes;
  if(n>1){
    // The notes lie in order round a convex outline, so each row of the shape is one span.
    for(int py=int(row);py<int(row+kStripRows);++py){
      int lo=1000,hi=-1000;
      for(unsigned i=0;i<n;++i){
        const unsigned j=i+1<n?i+1:0;int x0=f.noteX[i],y0=f.noteY[i],x1=f.noteX[j],y1=f.noteY[j];
        if(y0>y1){int t=x0;x0=x1;x1=t;t=y0;y0=y1;y1=t;}
        if(py<y0||py>y1)continue;
        const int xa=y0==y1?x0:x0+(x1-x0)*(py-y0)/(y1-y0),xb=y0==y1?x1:xa;
        if(xa<lo)lo=xa;if(xb<lo)lo=xb;if(xa>hi)hi=xa;if(xb>hi)hi=xb;
      }
      if(hi>=lo)span(dx+lo,dx+hi+1,py,scale(0x21c9,level));
    }
    const unsigned edge=level*150>>8;
    for(unsigned i=0;i<n&&(n>2||!i);++i){const unsigned j=i+1<n?i+1:0;ringLine(dx,i,j,scale(r.note[i].color,edge),scale(r.note[j].color,edge),0);}
    // Notes in tune with each other, across the shape or along it; finer in a large chord.
    const uint16_t white=scale(0xffff,level);
    for(unsigned i=0;i<n;++i)for(unsigned j=i+1;j<n;++j)if(r.pure[i]>>j&1)ringLine(dx,i,j,white,white,n<5);
  }
  const unsigned lit=level*rest>>8;
  // Steps are pluses, or single pixels in a large tuning; the scale's first is a size up.
  const int size=r.steps<=24?1:0;
  if(lit)for(unsigned i=0;i<r.steps;++i)ringDot(dx+f.stepX[i],f.stepY[i],i%r.cycle==r.key?1:size,size+(i%r.cycle==r.key),r.step[i].color,lit);
  for(unsigned i=0;i<n;++i){
    ringDot(dx+f.noteX[i],f.noteY[i],3,10,r.note[i].color,level);
    ringDot(dx+f.noteX[i],f.noteY[i],1,1,0xffff,level);
  }
}
// Sound editor art, strip by strip: boxes marked Under, traces, lines, the
// other boxes, glyphs and labels. Each item is skipped unless it reaches the strip.
MENU_INLINE void artBox(const MenuDisplay::Art::Box& b,int dx,unsigned level){
  using A=MenuDisplay::Art;
  const unsigned style=b.style&0x7fu;const int x=dx+b.x,y=b.y,w=b.w,h=b.h;const uint16_t color=scale(b.color,level);
  if(style==A::Disc){
    if(!rows(y-w,y+w+1))return;
    for(int py=int(row);py<int(row+kStripRows);++py){
      const int d=py-y;if(d<-w||d>w)continue;
      for(int px=-w;px<=w;++px)if(px*px+d*d<=w*w)put(x+px,py,color);
    }
    return;
  }
  if(!rows(y,y+h))return;
  if(style==A::Fill)rect(x,y,x+w,y+h,color);
  else if(style==A::Frame){
    span(x,x+w,y,color);span(x,x+w,y+h-1,color);
    for(int py=int(row);py<int(row+kStripRows);++py)if(py>y&&py<y+h-1){put(x,py,color);put(x+w-1,py,color);}
  }else if(w>=h){for(int px=0;px<w;px+=2)put(x+px,y,color);}
  else for(int py=int(row);py<int(row+kStripRows);++py)if(py>=y&&py<y+h&&!((py-y)&1))put(x,py,color);
}
MENU_INLINE void art(const MenuDisplay::Art& a,int dx,unsigned level){
  using A=MenuDisplay::Art;
  const int first=int(row),last=int(row+kStripRows)-1;
  for(unsigned i=0;i<a.boxes;++i)if(a.box[i].style&A::Under)artBox(a.box[i],dx,level);
  for(unsigned i=0;i<a.traces;++i){
    const auto& t=a.trace[i];
    if(!rows(t.top,int(t.bottom)+1))continue;
    const uint8_t* y=&a.ys[t.first];
    for(unsigned k=0;k<t.count;++k){
      const int x=dx+t.x0+int(k),v=y[k],p=k?y[k-1]:v;
      if(t.fill){
        int f0=v+1,f1=t.base;if(v>t.base){f0=t.base;f1=v-1;}
        if(f0<first)f0=first;if(f1>last)f1=last;
        for(int py=f0;py<=f1;++py)put(x,py,scale(t.fill,level));
      }
      int lo=v>p?p+1:v,hi=v<p?p-1:v;if(lo<first)lo=first;if(hi>last)hi=last;
      for(int py=lo;py<=hi;++py)put(x,py,scale(t.color,level));
    }
  }
  for(unsigned i=0;i<a.lines;++i){
    const auto& l=a.line[i];
    int x0=l.x0,y0=l.y0,x1=l.x1,y1=l.y1;
    if(y0>y1){int t=x0;x0=x1;x1=t;t=y0;y0=y1;y1=t;}
    if(!rows(y0,y1+1))continue;
    if(y0==y1){span(dx+(x0<x1?x0:x1),dx+(x0<x1?x1:x0)+1,y0,scale(l.color,level));continue;}
    // Each row spans from where the line enters it to where it leaves.
    for(int py=y0<first?first:y0;py<=y1&&py<=last;++py){
      const int xa=x0+(x1-x0)*(py-y0)/(y1-y0),xb=py==y1?xa:x0+(x1-x0)*(py+1-y0)/(y1-y0);
      const int lo=xa<xb?xa:xb,hi=xa<xb?xb:xa;
      span(dx+lo,dx+(hi>lo?hi:lo+1),py,scale(l.color,level));
    }
  }
  for(unsigned i=0;i<a.boxes;++i)if(!(a.box[i].style&A::Under))artBox(a.box[i],dx,level);
  for(unsigned i=0;i<a.glyphs;++i){
    const auto& g=a.glyph[i];
    if(!rows(g.y,g.y+8))continue;
    for(int py=first;py<=last;++py)if(py>=g.y&&py<g.y+8)
      for(int px=0;px<8;++px)if(g.rows[py-g.y]&(0x80u>>px))put(dx+g.x+px,py,scale(g.color,level));
  }
  for(unsigned i=0;i<a.labels;++i){
    const auto& l=a.label[i];
    if(l.flags&A::Big)bigText(dx+l.x,l.y,l.text,scale(l.color,level));
    else text(dx+l.x,l.y,l.text,scale(l.color,level),128,l.flags&A::Bold);
  }
}
// A line's level: the page's own fade, then a resting page's for its static content.
MENU_INLINE unsigned lineLevel(const Scene& s,unsigned line,unsigned level,bool live){
  if(!live)return level;
  const unsigned bit=1u<<line;
  return (s.restHide&bit)?level*f.hide>>8:(s.restDim&bit)?level*f.dim>>8:level;
}
// The quick menu on the grown hexagon: a dot in each section's colour at its
// vertex, its icon and name inside, and the Sketchbook's notebook in the middle.
MENU_INLINE void menuHexagon(const Scene& s,int dx,unsigned pulse,unsigned corners,unsigned lit){
  constexpr int cx[]={64,90,90,64,38,38},ly[]={24,42,79,101,79,42};
  const char* const labels[]={"Synth","Layout","Tuning","Scale","Colors","Setup"};
  const int mx=f.hexCx+dx,my=f.hexCy,k=f.hexK;
  if(corners)for(unsigned i=0;i<6;++i){
    const unsigned category=MenuNavigation::kQuickCategories[i];
    const bool selected=int(i)==s.sector;
    const uint16_t full=MenuDisplay::accent(static_cast<MenuDisplay::Section>(category+1));
    const char* label=labels[category];const int width=int(length(label))*6;
    // Each vertex owns a dot; selection changes the dot rather than the edges.
    const int radius=selected?3:2,vx=f.hexX[i]+dx,vy=f.hexY[i];const uint16_t dot=mix(full,0xffff,pulse/2);
    for(int py=int(row);py<int(row+kStripRows);++py)if(py>=vy-radius&&py<=vy+radius)
      for(int px=vx-radius;px<=vx+radius;++px)
        if((px-vx)*(px-vx)+(py-vy)*(py-vy)<=radius*radius)blend(px,py,dot,corners);
    if(!lit)continue;
    const uint16_t color=scale(full,lit);
    const int lx=mx+((cx[i]-64)*k>>8),lyy=my+((ly[i]-64)*k>>8),left=lx-width/2;
    if(selected&&rows(lyy-2,lyy+9))rect(left-2,lyy-2,left+width+1,lyy+9,MenuDisplay::shade(color));
    if(rows(lyy,lyy+8))text(left,lyy,label,selected?color:scale(0xffff,lit));
    icon(category,lx-3,lyy-9,color);
  }
  // The centre opens the Sketchbook: a notebook, lit while no sector is chosen.
  if(lit&&rows(my-8,my+7)){
    const bool focus=s.sector<0;const uint16_t ink=scale(focus?kPaper:scale(kPaper,140),lit);
    rect(mx-4,my-7,mx+5,my+6,focus?scale(MenuDisplay::shade(kPaper),lit):0);
    span(mx-5,mx+6,my-8,ink);span(mx-5,mx+6,my+6,ink);rect(mx-5,my-8,mx-4,my+7,ink);rect(mx+5,my-8,mx+6,my+7,ink);
    for(int y=my-6;y<my+6;y+=3){put(mx-7,y,ink);put(mx-6,y,ink);}
    for(int y=my-4;y<my+5;y+=3)span(mx-2,mx+3,y,scale(ink,180));
  }
}
void MENU_RENDER_RAM content(const Scene& s,int dx,bool live){
  const uint16_t accent=MenuDisplay::accent(s.section),tint=MenuDisplay::shade(accent);
  // Performance clears before the hexagon carries any names. A page sliding out is seated.
  const unsigned level=s.pie?(live?f.page:0u):256;
  if(s.selected>=0&&level){
    const unsigned sel=unsigned(s.selected);
    const int h=sel==0?12:sel==kFooter?8:10;
    const int top=live&&f.barY>=0?f.barY:int(sel==kFooter?MenuDisplay::kFooterY:MenuDisplay::lineY(sel));
    if(rows(top,top+h)){
      const uint16_t fill=live&&f.flash?mix(tint,accent,f.flash):tint;
      rect(dx,top,dx+2,top+h,scale(accent,level));rect(dx+2,top,dx+128,top+h,scale(fill,level));
    }
  }
  if(level)for(unsigned line=0;line<=kFooter;++line){
    const bool footer=line==kFooter;
    const unsigned lv=lineLevel(s,line,level,live);if(!lv)continue;
    if(s.sketch==MenuDisplay::kSketchCard&&line&&!footer)continue; // The card draws its own text.
    if(s.sketch==MenuDisplay::kSketchTape&&line==6)continue;       // So does the Recording row.
    const int top=footer?MenuDisplay::kFooterY:MenuDisplay::lineY(line);
    const int bottom=footer?128:line==0?12:top+MenuDisplay::kRowHeight;
    if(!rows(top,bottom))continue;
    if(line==0){header(s,dx,accent,lv);continue;}
    const int textY=top+(footer?0:1);
    const bool marker=int(line)==s.confirmed||int(line)==s.previewed;
    const bool sw=(s.toggleMask>>line)&1;
    const unsigned valueWidth=sw?16:marker?8:length(s.values[line])*6;
    const int valueX=127-int(valueWidth);
    const bool editing=int(line)==s.edited&&valueWidth&&!sw;
    // The turn mark sits before any value or marker.
    const unsigned turn=s.turn[line]&3;const int turnX=valueWidth?valueX-10:120;
    // Reserve the right-aligned value, including its editing box, before
    // drawing the label. Long names must not run through that value.
    const int labelRight=turn?turnX-3:valueWidth?valueX-3:128;
    const uint16_t labelColor=scale(s.rowColor[line]?s.rowColor[line]:footer?0xbdf7:0xffff,lv);
    const bool shine=live&&((s.shimmerMask>>line)&1);
    int labelX=(s.centerMask>>line)&1?(128-int(length(s.lines[line]))*6+1)/2:footer?1:4;
    if(s.icon[line]){
      // A long name moves both left, so it still ends on the screen.
      const int most=128-int(length(s.lines[line]))*6+1;
      labelX=footer?11:most<9?9:most<13?most:13;
      rowIcon(s.icon[line],dx+labelX-(labelX<11?9:10),textY,labelColor);
    }
    text(dx+labelX,textY,s.lines[line],labelColor,dx+labelRight,false,shine);
    if(editing)rect(dx+valueX-2,top,dx+128,top+10,scale(0xffff,lv));
    if(turn)turnMark(turn,dx+turnX,top+1,scale(footer?accent:0xffff,lv));
    if(sw)toggle(dx+111,top,live?f.knob[line]:(((s.toggleOn>>line)&1)?256u:0u),accent,lv);
    else if(marker&&s.soundMarkers){
      // The preview marker names the output that is sounding.
      constexpr uint8_t headphones[]={28,34,65,65,99,99,34};
      constexpr uint8_t speaker[]={8,26,121,121,121,26,8};
      constexpr uint8_t check[]={0,1,2,68,40,16,0};
      const auto* shape=int(line)==s.confirmed?check:s.headphones?headphones:speaker;
      for(int py=int(row);py<int(row+kStripRows);++py)if(py>top&&py<top+8)
        for(unsigned px=0;px<7;++px)if(shape[py-top-1]&(1u<<(6-px)))put(dx+120+int(px),py,scale(0xffff,lv));
    }else if(marker){
      const int cy=top+4;
      for(int py=int(row);py<int(row+kStripRows);++py)for(int px=120;px<=126;++px){
        const int d=(px-123)*(px-123)+(py-cy)*(py-cy);
        if(d<=9&&(int(line)==s.confirmed||d>=4))put(dx+px,py,scale(accent,lv));
      }
    }else if(valueWidth){
      // The Sketchbook sound line carries the tuning in amber.
      const bool tuning=(s.sketch==MenuDisplay::kSketchList&&line==4)||(s.sketch==MenuDisplay::kSketchIdea&&line==5);
      const bool keep=footer&&s.keepHint;
      if(keep)rowIcon(MenuDisplay::kIconSketchbook,dx+valueX-10,textY,scale(kPaper,lv));
      text(dx+valueX,textY,s.values[line],editing?0x0000:scale(keep?kPaper:footer?accent:tuning?kAmber:0xffff,lv));
    }
    if((s.meterMask>>line)&1){
      // Range position on the row's lower edge.
      const int fill=(live?f.meter[line]:s.meter[line])*120/255;
      span(dx+4,dx+124,top+9,scale(kTrack,lv));span(dx+4,dx+4+fill,top+9,scale(accent,lv));
    }
  }
  const int8_t progress=live?f.progress:s.progress;
  if(s.progress>=0&&rows(84,96)){
    for(int py=int(row);py<int(row+kStripRows);++py)if(py>=84&&py<=95)
      for(int px=8;px<=119;++px){
        const bool edge=py==84||py==95||px==8||px==119;
        if(edge||(py>=87&&py<=92&&px>=11&&px<11+106*progress/100))put(dx+px,py,edge?0xffff:0x07ff);
      }
  }
  if(s.pie||s.ring){
    // One hexagon: Performance's ring at rest, the quick menu once grown. A held
    // lock (kPressed) sits about 6% inside the seat.
    const unsigned rest=s.ring&&live?f.ringDim:256;
    // Locking in flashes the outline and dots toward white.
    unsigned pulse=0;
    if(live&&f.lockT>=0&&f.lockT<int(kLockMs)){const unsigned left=kLockMs-unsigned(f.lockT);pulse=255*left*left/(kLockMs*kLockMs);}
    hexOutline(dx,mix(scale(0x3186,s.pie?256-(256-rest)*level/256:rest),0xffff,pulse*7/10));
    if(s.ring){ringLabel(dx,level*rest>>8);ring(dx,s.pie?(live?f.dots:0u):256u,rest);}
    if(s.pie)menuHexagon(s,dx,pulse,live?f.corners:256u,live?f.names:256u);
  }
  if(s.stick)stickPlot(s,dx,accent);
  if(s.power==MenuDisplay::kPowerGauge)powerGauge(s,dx,accent);
  else if(s.power)powerCard(s,dx,accent);
  if(s.sketch==MenuDisplay::kSketchTape){if(level)sketchTape(s,dx,level);}
  else if(s.sketch)sketchArt(s,dx);
  if(s.art&&live&&level)art(artShown,dx,level);
  const int8_t load=live?f.load:s.loadProgress;
  if(s.loadProgress>=0&&rows(114,128)){
    // Compact loading footer leaves all ten menu rows readable.
    rect(dx,114,dx+128,128,0);
    rect(dx+2,115,dx+126,118,kTrack);rect(dx+2,115,dx+2+124*load/100,118,accent);
    text(dx+1,120,s.patchLoading?"Loading patch":"Loading",0xffff);
    char number[5];unsigned n=0;
    if(load>=10)number[n++]=char('0'+load/10);
    number[n++]=char('0'+load%10);number[n++]='%';number[n]=0;
    text(dx+127-int(n)*6,120,number,accent);
  }
}
void MENU_RENDER_RAM popup(uint16_t frame){
  for(int py=int(row);py<int(row+kStripRows);++py)if(py>=42&&py<=87){
    span(8,120,py,py==42||py==87?frame:0x0000);put(8,py,frame);put(119,py,frame);
  }
}
void MENU_RENDER_RAM overlay(const Scene& s){
  const bool volume=s.volumeOverlay&&s.volumeStep>=0;
  if(s.alert&&!volume&&rows(42,88)){
    const uint16_t color=MenuDisplay::accent(MenuDisplay::Section::Presets);
    popup(MenuDisplay::shade(color));
    const auto& e=Alerts::entry(s.alert);
    text(16,48,e.title,color);text(16,60,e.detail,0xffff);
    char number[]="Code    ";unsigned n=5;
    if(s.alert>=100)number[n++]=char('0'+s.alert/100);
    if(s.alert>=10)number[n++]=char('0'+s.alert/10%10);
    number[n++]=char('0'+s.alert%10);number[n]=0;
    text(16,73,number,0x8410);
  }
  if(volume&&rows(42,88)){
    const uint16_t volumeColor=MenuDisplay::accent(MenuDisplay::Section::Layout);
    const uint16_t valueColor=s.volumeMuted||!s.volumeStep?MenuDisplay::accent(MenuDisplay::Section::Presets):0xbdf7;
    const uint16_t frame=MenuDisplay::shade(volumeColor);
    popup(frame);
    text(16,51,"Volume",volumeColor);
    char amount[5];unsigned n=0;
    const unsigned percent=(unsigned(s.volumeStep)*100+8)/16;
    if(percent>=100)amount[n++]='1';
    if(percent>=10)amount[n++]=char('0'+percent/10%10);
    amount[n++]=char('0'+percent%10);amount[n++]='%';amount[n]=0;
    const char* value=s.volumeStep&&!s.volumeMuted?amount:"Muted";
    text(112-int(length(value))*6,51,value,valueColor);
    for(int py=int(row);py<int(row+kStripRows);++py)if(py>=69&&py<=77)
      for(unsigned i=0;i<16;++i)span(16+6*int(i),20+6*int(i),py,
        i<unsigned(s.volumeStep)?(s.volumeMuted?MenuDisplay::shade(volumeColor):volumeColor):0x3186);
  }
  // A resting page can take the status icons out with its static content.
  // Behind played notes they come back as the menu's names light.
  const unsigned lit=s.noStatus?(s.pie?f.names:0u):(s.restHide&MenuDisplay::kRestStatus)?f.hide:256;
  if(row<12&&(lit||!s.noStatus))rect(MenuDisplay::kStatusX,0,128,11,0);
  if(row<12&&lit){
    // Status stays fixed while pages slide underneath it.
    const uint16_t color=scale(s.volumeStep<0?0x8410:0xbdf7,lit),muted=scale(MenuDisplay::accent(MenuDisplay::Section::Presets),lit);
    // Speaker, then a reserved five-pixel battery-status slot, then the cell.
    for(int py=int(row);py<int(row+kStripRows);++py){
      for(int px=91;px<=95;++px)
        if((px<=93&&py>=4&&py<=6)||(px==94&&py>=3&&py<=7)||(px==95&&py>=2&&py<=8))put(px,py,color);
      if(s.volumeStep==0||s.volumeMuted){if(py>=3&&py<=7){put(97+py-3,py,muted);put(101-(py-3),py,muted);}}
      else if(s.volumeStep>0){
        const unsigned waves=(unsigned(s.volumeStep)+5)/6;
        for(unsigned i=0;i<waves;++i)if(py>=4-int(i)&&py<=6+int(i))put(97+2*int(i),py,color);
      }
    }
    const uint16_t fill=scale(MenuDisplay::accent(s.batteryPercent<=15?MenuDisplay::Section::Presets:
      s.batteryPercent<=50?MenuDisplay::Section::Tuning:MenuDisplay::Section::Layout),lit);
    const uint16_t edge=scale(0xbdf7,lit); // Keep the outline the same light gray as the speaker.
    const uint16_t statusColor=scale(MenuDisplay::accent(MenuDisplay::Section::Tuning),lit);
    // Six one-pixel cells with one-pixel gutters.
    // Round up so nonzero charge always lights at least one cell.
    const unsigned segments=s.batteryPercent<=0?0:s.batteryPercent>=100?6:
      (unsigned(s.batteryPercent)*6+99)/100;
    for(int py=int(row);py<int(row+kStripRows);++py)for(int px=110;px<127;++px){
      if((px<=124&&(py==2||py==8))||((px==110||px==124)&&py>=2&&py<=8)||(px>=125&&py>=4&&py<=6))put(px,py,edge);
      else if(py>=4&&py<=6&&px>=112&&px<=122&&(px-112)%2==0&&unsigned(px-112)/2<segments)put(px,py,fill);
    }
    const bool absent=s.powerFlags&MenuDisplay::kPowerAbsent;
    if(absent)for(int py=int(row);py<int(row+kStripRows);++py)if(py>=1&&py<=9){
      // No battery: a slash through the outline, with a dark gap on each side.
      const int x=122-py;
      span(x-1,x+2,py,0);put(x,py,scale(MenuDisplay::accent(MenuDisplay::Section::Presets),lit));
    }
    if(!absent&&s.chargeLimit&&s.chargeLimit<100){
      // A below-full charge limit: amber ticks across the outline where the
      // cell stops charging, matching the charging bolt's color.
      const int x=112+(int(s.chargeLimit)*10+50)/100;
      for(int py=int(row);py<int(row+kStripRows);++py)
        if(py==1||py==2||py==8||py==9)put(x,py,statusColor);
    }
    // Unknown status and charging share the slot to the left of the battery,
    // leaving all six segments visible. Amber contrasts with the neutral speaker.
    const bool unknown=!absent&&(s.batteryPercent<0||!s.chargeKnown);
    if(s.powerFlags&MenuDisplay::kPowerDraining)text(103,2,"!",scale(MenuDisplay::accent(MenuDisplay::Section::Presets),lit));
    else if(unknown)text(103,2,"?",statusColor);
    else if(s.charging&&!absent){
      // Exact 5x7 pixel mask and position from hb2_menu_adjustmentN.webp.
      constexpr uint8_t bolt[]={8,4,6,31,12,4,2};
      for(int py=int(row);py<int(row+kStripRows);++py)if(py>=2&&py<=8)
        for(unsigned bit=0;bit<5;++bit)if(bolt[py-2]&(1u<<bit))put(104+int(bit),py,statusColor);
    }
  }
  if(!s.input)rect(0,9,4,12,0xfd20);
}
// Both shutdowns use the same collapse. Manual/idle power-off has a shorter caption.
MENU_INLINE uint32_t collapseTime(const Scene& s,uint32_t elapsed){
  using namespace MenuDisplay;
  if(s.power!=kPowerOff)return elapsed;
  return elapsed+kCollapseAtMs-((s.powerFlags&kPowerLocked)?0:kOffCaptionMs);
}
// The turn card. A picture of the board (outline, screen, stick and keys)
// turns about the centre the way the player should turn the real one, under
// an arrow that grows with it. Pixels map back into the unturned picture.
// The board as it is held for Wicki-Hayden, after the Top Frame model:
// its outline with angled corners and
// the stepped notch at the top left; the screen, stick, speaker and battery
// cover down the left; 133 hexagonal keys in 14 rows of 9 and 10. Sixteenths
// of a pixel about the centre, y down; the outline's spans are quarter pixels.
//
// Every shape is drawn from its distance. A stroke is centred on its edge and
// carries the same light at any angle; at rest the straight edges sit on whole
// pixels, so every side is one crisp pixel with the same faint shoulder.
constexpr int kTurnCX=64,kTurnCY=66,kTurnR=50;
constexpr int kBoardTop=-116,kBoardRows=116,kBoardEdges=16,kBoardReach=41;
constexpr int16_t boardSpans[kBoardRows][2]={{-83,107},{-85,111},{-87,112},{-88,112},{-88,112},{-88,112},{-88,112},{-88,112},{-88,112},{-89,112},{-91,112},{-93,112},{-95,112},{-97,112},{-107,112},{-109,112},{-111,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-110,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-108,112},{-110,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-112,112},{-111,111},{-107,107}};
constexpr int16_t kBoardEdge[kBoardEdges][5]={{-448,449,3550,2044,30},{-422,464,4096,0,843},{422,464,3550,-2044,30},{448,449,0,-4096,898},{448,-449,-3550,-2044,30},{422,-464,-4096,0,750},{-328,-464,-2896,2896,34},{-352,-440,0,4096,46},{-352,-394,-2896,2896,59},{-394,-352,-4096,0,30},{-424,-352,-2896,2896,34},{-448,-328,0,4096,408},{-448,80,3512,2107,19},{-432,90,0,4096,150},{-432,240,-3512,2107,19},{-448,250,0,4096,199}};
constexpr int16_t kScreen[4]={-368,-240,48,48},kSpeaker[4]={-368,32,48,48},kBattery[4]={-368,272,32,144};
constexpr int kStickX=-368,kStickY=-112,kStickR=40;
constexpr int kKeyX0=-260,kKeyY0=-405,kKeyPitchX=72,kKeyPitchY=62,kKeyApothem=30;
// Each key's light, by key: rows of nine and ten in turn, from the top left.
const uint16_t* turnKeys=nullptr;
constexpr uint16_t kDarkKey=0x2104; // A dark key still shows where it is.
MENU_INLINE int clampAlpha(int a){return a<0?0:a>256?256:a;}
MENU_INLINE int strokeAlpha(int d){if(d<0)d=-d;return clampAlpha(288-d*16);}  // d: sixteenths from the line.
MENU_INLINE int fillAlpha(int sd){return clampAlpha(128-sd*16);}               // sd: sixteenths, inside negative.
MENU_INLINE int octagon(int a,int b){if(a<b){const int t=a;a=b;b=t;}return a+(b*13>>5);} // About sqrt(a^2+b^2).
MENU_INLINE bool onBoard(int x,int y){ // Quarter pixels.
  const unsigned r=unsigned(y-kBoardTop)>>1;
  return r<unsigned(kBoardRows)&&x>=boardSpans[r][0]&&x<=boardSpans[r][1];
}
// Distance to the outline.
MENU_INLINE int edgeDistance(int x,int y){
  int best=1<<20;
  for(int i=0;i<kBoardEdges;++i){
    const int16_t* e=kBoardEdge[i];const int ex=x-e[0],ey=y-e[1];
    const int t=(ex*e[2]+ey*e[3]+2048)>>12;int d;
    if(t<0)d=octagon(ex<0?-ex:ex,ey<0?-ey:ey);
    else if(t>e[4])continue; // The next edge starts there.
    else{d=ex*e[3]-ey*e[2];if(d<0)d=-d;d=(d+2048)>>12;}
    if(d<best)best=d;
  }
  return best;
}
MENU_INLINE uint16_t over(uint16_t under,uint16_t color,int alpha){return alpha<=0?under:mix(under,color,unsigned(alpha));}
// A box drawn the menu's way: a dim fill of its colour under a stroke.
MENU_INLINE uint16_t framed(uint16_t c,const int16_t* b,uint16_t color,uint16_t fill,int x,int y){
  int dx=x-b[0],dy=y-b[1];if(dx<0)dx=-dx;if(dy<0)dy=-dy;
  dx-=b[2];dy-=b[3];const int sd=dx>0&&dy>0?octagon(dx,dy):dx>dy?dx:dy;
  return sd>=18?c:over(over(c,fill,fillAlpha(sd)),color,strokeAlpha(sd));
}
MENU_INLINE uint16_t keyColor(uint16_t c,int x,int y){
  // The nearest centre in the nearest rows, then the hexagon's distance.
  const int near=(y-kKeyY0+kKeyPitchY*8)/kKeyPitchY-8;int best=1<<20,key=0;
  for(int r=near;r<=near+1;++r){
    if(r<0||r>13)continue;
    const int odd=r&1,x0=kKeyX0+(odd?0:kKeyPitchX/2),last=odd?9:8,from=x-x0+kKeyPitchX/2;
    int col=from<0?0:from/kKeyPitchX;if(col>last)col=last;
    int ax=x-x0-col*kKeyPitchX,ay=y-kKeyY0-r*kKeyPitchY;if(ax<0)ax=-ax;if(ay<0)ay=-ay;
    const int slant=(ax*2048+ay*3547)>>12,d=(ax>slant?ax:slant)-kKeyApothem;
    if(d<best){best=d;key=r*9+r/2+col;}
  }
  if(best>=8)return c;
  const uint16_t color=turnKeys?turnKeys[key]:0;
  return over(c,color?scale(color,210):kDarkKey,fillAlpha(best));
}
MENU_INLINE uint16_t boardColor(int x,int y){
  const int qx=x>>2,qy=y>>2;const bool inside=onBoard(qx,qy);
  if(!inside&&!onBoard(qx-6,qy)&&!onBoard(qx+6,qy)&&!onBoard(qx,qy-6)&&!onBoard(qx,qy+6))return 0;
  uint16_t c=0;
  if(inside){
    if(x>=kKeyX0-kKeyPitchX/2)c=keyColor(c,x,y);
    else{
      c=framed(c,kScreen,0x07ff,MenuDisplay::shade(0x07ff),x,y);
      c=framed(c,kSpeaker,kGray,0,x,y);
      c=framed(c,kBattery,kGray,kFaint,x,y);
      const int sx=x-kStickX,sy=y-kStickY,sd=(sx*sx+sy*sy-kStickR*kStickR)/(2*kStickR);
      if(sd<8)c=over(c,0xbdf7,fillAlpha(sd));
      // The grille: a hole in the middle and six around it.
      int gx=x-kSpeaker[0],gy=y-kSpeaker[1];if(gx<0)gx=-gx;if(gy<0)gy=-gy;
      if(gx<48&&gy<48){
        int hole=octagon(gx,gy);const int above=octagon(gx,gy<32?32-gy:gy-32),side=octagon(gx<32?32-gx:gx-32,gy<16?16-gy:gy-16);
        if(above<hole)hole=above;if(side<hole)hole=side;
        c=over(c,0xbdf7,fillAlpha(hole-8));
      }
    }
  }
  if(!inside||!onBoard(qx-7,qy)||!onBoard(qx+7,qy)||!onBoard(qx,qy-7)||!onBoard(qx,qy+7))c=over(c,0xffff,strokeAlpha(edgeDistance(x,y)));
  return c;
}
// Runs from flash: the card plays only when the screen turns, never while
// playing, so it does not earn SRAM.
__attribute__((noinline)) void turnCard(const Scene& s){
  const unsigned level=f.turnLevel;if(!level)return;
  const uint16_t accent=MenuDisplay::accent(MenuDisplay::Section::Layout);
  const char* title="Turn the board";
  text((128-int(length(title))*6)/2,2,title,scale(0xffff,level));
  const char* how=s.turnCard==MenuDisplay::kTurnAround?"Half a turn":"A quarter turn";
  text((128-int(length(how))*6)/2,118,how,scale(0x8410,level));
  const int top=kTurnCY-kTurnR-8,bottom=kTurnCY+kBoardReach+1;
  if(!rows(top,bottom))return;
  const int c=f.turnCos,sn=f.turnSin;
  const int ring0=(kTurnR-3)*(kTurnR-3),ring1=(kTurnR+3)*(kTurnR+3);
  for(int py=int(row);py<int(row+kStripRows);++py){
    if(py<top||py>=bottom)continue;
    const int dy=py-kTurnCY;
    // Only the circle that holds the arrow and the turning board.
    int reach=kTurnR+8;while(reach>0&&reach*reach+dy*dy>(kTurnR+8)*(kTurnR+8))--reach;
    for(int px=kTurnCX-reach;px<=kTurnCX+reach;++px){
      const int dx=px-kTurnCX,d=dx*dx+dy*dy;uint16_t color=0;
      // The board, turned: rotate the pixel back by the picture's angle. Its
      // corners stay inside kBoardReach of the centre.
      if(d<=kBoardReach*kBoardReach){
        color=boardColor((dx*c+dy*sn+128)>>8,(dy*c-dx*sn+128)>>8); // Sixteenths.
        if(color)put(px,py,scale(color,level));
        continue;
      }
      // The arrow: a two-pixel arc from its start to the head.
      int alpha=0;
      if(d>=ring0&&d<=ring1){
        const int radial=(d-kTurnR*kTurnR)*2/kTurnR; // Quarter pixels from the arc's line.
        for(unsigned i=0;i<f.turnSpans;++i){
          const int a=f.turnSign*(f.arcFrom[i][0]*dy-f.arcFrom[i][1]*dx),b=f.turnSign*(dx*f.arcTo[i][1]-dy*f.arcTo[i][0]);
          if(b<0||(i&&a<0))continue;
          int span=clampAlpha((8-(radial<0?-radial:radial))*64);
          if(!i){const int start=clampAlpha((a>>10)*64+128);if(start<span)span=start;} // The arc's start fades in a pixel.
          if(span>alpha)alpha=span;
        }
      }
      if(f.turnSpans&&px>=f.headBox[0]&&px<=f.headBox[2]&&py>=f.headBox[1]&&py<=f.headBox[3]){
        int inside=1<<20;
        for(unsigned i=0;i<3;++i){const int e=(f.headN[i][0]*px+f.headN[i][1]*py-f.headN[i][2])>>10;if(e<inside)inside=e;}
        const int head=clampAlpha(inside*64+128);if(head>alpha)alpha=head;
      }
      if(alpha)put(px,py,scale(accent,unsigned(alpha)*level>>8));
    }
  }
}
void MENU_RENDER_RAM render(){
  uint32_t* words=reinterpret_cast<uint32_t*>(tile);
  for(unsigned i=0;i<sizeof(tile)/4;++i)words[i]=0;
  if(sampleMode!=PowerSample::Normal){
    if(sampleMode==PowerSample::Full)rect(0,0,128,128,0xffff);
    if(sampleMode==PowerSample::Sparse)rect(0,0,32,32,0xffff);
    if(sampleMode==PowerSample::Quarter||sampleMode==PowerSample::Refresh){
      const unsigned x=samplePhase*64;
      rect(x,0,x+64,64,0xffff);
    }
    return;
  }
  if(current.power==MenuDisplay::kPowerShutdown || current.power==MenuDisplay::kPowerOff){
    const uint32_t t=collapseTime(current,f.now-current.powerSince);
    if(t>=MenuDisplay::kCollapseAtMs){collapse(t,MenuDisplay::accent(current.section));return;}
  }
  if(current.turnCard){turnCard(current);return;}
  // An outgoing editor page's art is gone; the new page slides in over black.
  if(f.slide){if(!outgoing.art)content(outgoing,f.dxOut,false);content(current,f.dxIn,true);}
  else content(current,0,true);
  overlay(current);
}
#if defined(ARDUINO_ARCH_RP2040)
// Direct SPI1 and one TX DMA channel, configured once: the Arduino async path
// claims and configures two channels per strip from flash. The write-only panel
// ignores RX, so its FIFO is drained and the overrun cleared after each burst.
int channel=-1;
void drain(){
  while(spi_is_busy(spi1))tight_loop_contents();
  while(spi_is_readable(spi1))(void)spi_get_hw(spi1)->dr;
  spi_get_hw(spi1)->icr=SPI_SSPICR_RORIC_BITS;
}
void send(uint8_t value){while(!spi_is_writable(spi1))tight_loop_contents();spi_get_hw(spi1)->dr=value;}
bool busReady(){
  if(channel>=0)return true;
  channel=dma_claim_unused_channel(false);if(channel<0)return false;
  auto c=dma_channel_get_default_config(unsigned(channel));
  channel_config_set_transfer_data_size(&c,DMA_SIZE_8);channel_config_set_read_increment(&c,true);
  channel_config_set_write_increment(&c,false);channel_config_set_dreq(&c,spi_get_dreq(spi1,true));
  dma_channel_configure(unsigned(channel),&c,&spi_get_hw(spi1)->dr,tile,sizeof(tile),false);
  spi_get_hw(spi1)->dmacr=SPI_SSPDMACR_TXDMAE_BITS;return true;
}
void command(uint8_t op,const uint8_t* data=nullptr,unsigned n=0) {
  drain();gpio_put(kPinOledDc,0);send(op);drain();gpio_put(kPinOledDc,1);
  for(unsigned i=0;i<n;++i)send(data[i]);
  drain();
}
void start(){gpio_put(kPinOledCs,0);}
void end(){drain();gpio_put(kPinOledCs,1);}
bool launch(){if(!busReady())return false;dma_channel_transfer_from_buffer_now(unsigned(channel),tile,sizeof(tile));return true;}
bool finished(){return !dma_channel_is_busy(unsigned(channel))&&!spi_is_busy(spi1);}
unsigned remaining(){return dma_channel_hw_addr(unsigned(channel))->transfer_count&DMA_CH0_TRANS_COUNT_COUNT_BITS;}
uint32_t clockUs(){return micros();} // time_us_32(), the scheduler's clock.
void abandon(){if(channel>=0)dma_channel_abort(unsigned(channel));}
#else
void command(uint8_t op,const uint8_t* data=nullptr,unsigned n=0) {
  gpio_put(kPinOledDc,0);SPI1.transfer(op);
  gpio_put(kPinOledDc,1);
  for(unsigned i=0;i<n;++i)SPI1.transfer(data[i]);
}
void start(){SPI1.beginTransaction(SPISettings(MenuDisplay::kSpiHz,MSBFIRST,SPI_MODE0));gpio_put(kPinOledCs,0);}
void end(){gpio_put(kPinOledCs,1);SPI1.endTransaction();}
bool launch(){return SPI1.transferAsync(tile,nullptr,sizeof(tile));}
bool finished(){return SPI1.finishedAsync()&&!spi_is_busy(spi1);}
unsigned remaining(){return finished()?0:sizeof(tile);} // No progress count off-target.
uint32_t clockUs(){return millis()*1000;}
void abandon(){SPI1.abortAsync();}
#endif
void contrast(uint8_t level){
  const uint8_t values[3]={uint8_t(kContrast[0]*level/255),uint8_t(kContrast[1]*level/255),uint8_t(kContrast[2]*level/255)};
  start();command(0xc1,values,3);end();stats.contrast=level;
}
// Ease-out cubic on 0..kFull.
int16_t eased(int32_t p){if(p<=0)return 0;if(p>=kFull)return kFull;const int32_t q=kFull-p;return int16_t(kFull-q*q/kFull*q/kFull);}
// Ease-out quartic: the selection bar lands almost at once, then settles.
int16_t snappy(int32_t p){if(p<=0)return 0;if(p>=kFull)return kFull;const int32_t q=kFull-p,q2=q*q/kFull;return int16_t(kFull-q2*q2/kFull);}
int16_t progressOf(const Tween& t,uint32_t now){
  if(!t.duration||int32_t(now-t.start)>=int32_t(t.duration))return kFull;
  if(int32_t(now-t.start)<=0)return 0;
  return int16_t(int32_t(now-t.start)*kFull/t.duration);
}
int16_t easedValue(const Tween& t,uint32_t now){return int16_t(t.from+int32_t(t.to-t.from)*eased(progressOf(t,now))/kFull);}
int16_t barValue(const Tween& t,uint32_t now){return int16_t(t.from+int32_t(t.to-t.from)*snappy(progressOf(t,now))/kFull);}
uint16_t strips(int top,int bottom){
  uint16_t mask=0;if(top<0)top=0;if(bottom>128)bottom=128;
  for(int y=top;y<bottom;y+=int(kStripRows)-(y%int(kStripRows)))mask|=uint16_t(1u<<(unsigned(y)/kStripRows));
  return mask;
}
uint16_t lineStrips(unsigned line){
  if(line==0)return strips(0,12);
  if(line==kFooter)return strips(int(MenuDisplay::kFooterY),128);
  const int top=int(MenuDisplay::lineY(line));return strips(top,top+int(MenuDisplay::kRowHeight));
}
int lineTop(int line){return line==int(kFooter)?int(MenuDisplay::kFooterY):int(MenuDisplay::lineY(unsigned(line)));}
// Bytes of a Scene that the per-line comparison below accounts for.
struct Skip { uint16_t at,size; };
#define SCENE_SKIP(field) Skip{uint16_t(offsetof(Scene,field)),uint16_t(sizeof(Scene::field))}
// The layout is padding-free, so equal bytes outside `skip` mean the same frame.
// No Scene copy: this also runs inside long audio waits on core 0's small stack.
bool sameOutside(const Scene& a,const Scene& b,Skip* skip,unsigned count){
  for(unsigned i=1;i<count;++i)for(unsigned j=i;j&&skip[j-1].at>skip[j].at;--j){const Skip t=skip[j];skip[j]=skip[j-1];skip[j-1]=t;}
  const auto* x=reinterpret_cast<const uint8_t*>(&a);const auto* y=reinterpret_cast<const uint8_t*>(&b);
  unsigned at=0;
  for(unsigned i=0;i<count;++i){
    if(skip[i].at>at&&memcmp(x+at,y+at,skip[i].at-at))return false;
    if(skip[i].at+skip[i].size>at)at=skip[i].at+skip[i].size;
  }
  return at>=sizeof(Scene)||!memcmp(x+at,y+at,sizeof(Scene)-at);
}
// Strips whose pixels can differ between two scenes of the same page.
uint16_t changedStrips(const Scene& a,const Scene& b){
  constexpr Skip own[]={SCENE_SKIP(lines),SCENE_SKIP(values),SCENE_SKIP(rowColor),SCENE_SKIP(meter),SCENE_SKIP(meterMask),
    SCENE_SKIP(toggleMask),SCENE_SKIP(toggleOn),SCENE_SKIP(shimmerMask),SCENE_SKIP(selected),SCENE_SKIP(confirmed),
    SCENE_SKIP(previewed),SCENE_SKIP(edited),SCENE_SKIP(flashSerial),SCENE_SKIP(progress),SCENE_SKIP(loadProgress),
    SCENE_SKIP(patchLoading),SCENE_SKIP(turn),SCENE_SKIP(icon),SCENE_SKIP(keepHint)};
  // The page's own fields, two for a page without the hexagon and four for the tape.
  Skip skip[sizeof(own)/sizeof(own[0])+2+4];unsigned n=0;
  for(const Skip& each:own)skip[n++]=each;
  if(!a.pie&&!b.pie){skip[n++]=SCENE_SKIP(sector);skip[n++]=SCENE_SKIP(reveal);}
  // The tape scrolls in its own rows.
  const bool tape=a.sketch==MenuDisplay::kSketchTape&&b.sketch==MenuDisplay::kSketchTape;
  if(tape){skip[n++]=SCENE_SKIP(sketchRoll);skip[n++]=SCENE_SKIP(sketchRollCount);skip[n++]=SCENE_SKIP(sketchPlayhead);skip[n++]=SCENE_SKIP(sketchFlags);}
  if(!sameOutside(a,b,skip,n))return kAll;
  uint16_t lines=0;
  for(unsigned i=0;i<kRows;++i){
    const uint16_t bit=uint16_t(1u<<i);
    if(strcmp(a.lines[i],b.lines[i])||strcmp(a.values[i],b.values[i])||a.rowColor[i]!=b.rowColor[i]||
       ((a.meterMask^b.meterMask)&bit)||((b.meterMask&bit)&&a.meter[i]!=b.meter[i])||
       a.icon[i]!=b.icon[i]||((a.toggleMask^b.toggleMask)&bit)||((a.toggleOn^b.toggleOn)&bit)||((a.shimmerMask^b.shimmerMask)&bit)||a.turn[i]!=b.turn[i])lines|=bit;
  }
  const auto pair=[&](int8_t x,int8_t y){if(x!=y){if(x>=0)lines|=uint16_t(1u<<x);if(y>=0)lines|=uint16_t(1u<<y);}};
  pair(a.selected,b.selected);pair(a.confirmed,b.confirmed);pair(a.previewed,b.previewed);pair(a.edited,b.edited);
  uint16_t mask=0;
  for(unsigned i=0;i<kRows;++i)if(lines&(1u<<i))mask|=lineStrips(i);
  if(tape&&strcmp(a.values[6],b.values[6]))mask|=strips(MenuDisplay::kTapeBase+3,MenuDisplay::kTapeBase+11);
  if(a.keepHint!=b.keepHint)mask|=lineStrips(kFooter);
  if(a.progress!=b.progress)mask|=strips(84,96);
  if(a.loadProgress!=b.loadProgress||a.patchLoading!=b.patchLoading)mask|=strips(112,128);
  if(tape&&(a.sketchRollCount!=b.sketchRollCount||a.sketchPlayhead!=b.sketchPlayhead||a.sketchFlags!=b.sketchFlags||
     memcmp(a.sketchRoll,b.sketchRoll,sizeof(a.sketchRoll))))mask|=strips(int(MenuDisplay::lineY(6)),MenuDisplay::kTapeBase+1);
  return mask;
}
// Strips whose editor art differs: the rows of every item that changed.
uint16_t artStrips(const MenuDisplay::Art& a,const MenuDisplay::Art& b){
  using A=MenuDisplay::Art;uint16_t mask=0;
  const auto boxRows=[](const A::Box& x){return (x.style&0x7f)==A::Disc?strips(int(x.y)-x.w,int(x.y)+x.w+1):strips(x.y,int(x.y)+x.h);};
  const auto labelRows=[](const A::Label& x){return strips(x.y,int(x.y)+((x.flags&A::Big)?16:8));};
  for(unsigned i=0;i<A::kTraces;++i){
    const bool ina=i<a.traces,inb=i<b.traces;const auto& x=a.trace[i];const auto& y=b.trace[i];
    if(ina&&inb&&!memcmp(&x,&y,sizeof(x))&&!memcmp(a.ys+x.first,b.ys+y.first,x.count))continue;
    if(ina)mask|=strips(x.top,int(x.bottom)+1);if(inb)mask|=strips(y.top,int(y.bottom)+1);
  }
  for(unsigned i=0;i<A::kBoxes;++i){
    const bool ina=i<a.boxes,inb=i<b.boxes;
    if(ina&&inb&&!memcmp(&a.box[i],&b.box[i],sizeof(A::Box)))continue;
    if(ina)mask|=boxRows(a.box[i]);if(inb)mask|=boxRows(b.box[i]);
  }
  for(unsigned i=0;i<A::kLabels;++i){
    const bool ina=i<a.labels,inb=i<b.labels;
    if(ina&&inb&&!memcmp(&a.label[i],&b.label[i],sizeof(A::Label)))continue;
    if(ina)mask|=labelRows(a.label[i]);if(inb)mask|=labelRows(b.label[i]);
  }
  for(unsigned i=0;i<A::kGlyphs;++i){
    const bool ina=i<a.glyphs,inb=i<b.glyphs;
    if(ina&&inb&&!memcmp(&a.glyph[i],&b.glyph[i],sizeof(A::Glyph)))continue;
    if(ina)mask|=strips(a.glyph[i].y,int(a.glyph[i].y)+8);if(inb)mask|=strips(b.glyph[i].y,int(b.glyph[i].y)+8);
  }
  for(unsigned i=0;i<A::kLines;++i){
    const bool ina=i<a.lines,inb=i<b.lines;const auto& x=a.line[i];const auto& y=b.line[i];
    if(ina&&inb&&!memcmp(&x,&y,sizeof(x)))continue;
    if(ina)mask|=strips(x.y0<x.y1?x.y0:x.y1,int(x.y0<x.y1?x.y1:x.y0)+1);
    if(inb)mask|=strips(y.y0<y.y1?y.y0:y.y1,int(y.y0<y.y1?y.y1:y.y0)+1);
  }
  return mask;
}
// Same-page changes ease from what is on screen now.
void startLocal(const Scene& a,const Scene& b,uint32_t now){
  if(a.selected!=b.selected&&a.selected>0&&a.selected<int(kFooter)&&b.selected>0&&b.selected<int(kFooter)){
    const int from=progressOf(bar,now)<kFull?barValue(bar,now):lineTop(a.selected);
    bar={now,uint16_t(kGlideMs),int16_t(from),int16_t(lineTop(b.selected))};
  }else if(a.selected!=b.selected)bar={};
  for(unsigned i=0;i<kRows;++i){
    const uint16_t bit=uint16_t(1u<<i);const bool same=!strcmp(a.lines[i],b.lines[i]);
    const bool on=b.toggleOn&bit;
    if(same&&(a.toggleMask&b.toggleMask&bit)&&((a.toggleOn^b.toggleOn)&bit)){
      const int16_t from=progressOf(knobs[i],now)<kFull?easedValue(knobs[i],now):int16_t(on?0:256);
      knobs[i]={now,uint16_t(kKnobMs),from,int16_t(on?256:0)};
    }else if(!same||!((a.toggleMask&b.toggleMask)&bit))knobs[i]={};
    if(same&&(a.meterMask&b.meterMask&bit)&&a.meter[i]!=b.meter[i]){
      const int16_t from=progressOf(meters[i],now)<kFull?easedValue(meters[i],now):int16_t(a.meter[i]);
      meters[i]={now,uint16_t(kMeterMs),from,int16_t(b.meter[i])};
    }else if(!same)meters[i]={};
  }
  if(a.progress>=0&&b.progress>=0&&a.progress!=b.progress){
    const int16_t from=progressOf(progressT,now)<kFull?easedValue(progressT,now):int16_t(a.progress);
    progressT={now,uint16_t(kProgressMs),from,int16_t(b.progress)};
  }else if(b.progress<0)progressT={};
  if(a.loadProgress>=0&&b.loadProgress>=0&&a.loadProgress!=b.loadProgress){
    const int16_t from=progressOf(loadT,now)<kFull?easedValue(loadT,now):int16_t(a.loadProgress);
    loadT={now,uint16_t(kProgressMs),from,int16_t(b.loadProgress)};
  }else if(b.loadProgress<0)loadT={};
}
void cutLocal(){bar={};progressT={};loadT={};flashing=false;for(auto& t:knobs)t={};for(auto& t:meters)t={};}
bool moving(const Tween& t,uint32_t now){return progressOf(t,now)<kFull;}
// Strips that animate on their own for the latched power artwork.
uint16_t powerRegion(const Scene& s,uint32_t now){
  using namespace MenuDisplay;
  const uint32_t t=now-s.powerSince;
  if(s.power==kPowerGauge)return (s.powerFlags&kPowerCharging)&&!(s.powerFlags&kPowerHeld)?strips(kGaugeY,kGaugeY+kGaugeH):0;
  if(s.power==kPowerHold)return t<kPowerHoldMs+kShimmerFrameMs?kAll:0;
  if(t<kPowerLockMs+kShimmerFrameMs)return kAll; // Brackets lock on.
  if(s.power==kPowerWarning||s.power==kPowerDrain)return strips(23,43);
  if(s.power==kPowerSaver)return t<kPowerLedFadeMs+kShimmerFrameMs?strips(48,53):0;
  if(s.power==kPowerShutdown || s.power==kPowerOff){
    const uint32_t phase=collapseTime(s,t);
    if(phase>=kCollapseAtMs){
      // Finish one black frame, even if a slow visit skipped the last fade step.
      const bool wasBlack=int32_t(f.now-s.powerSince)>=0 &&
                          collapseTime(s,f.now-s.powerSince)>=kCollapseEndMs;
      return phase<kCollapseEndMs || !wasBlack ? kAll : 0;
    }
    return s.power==kPowerShutdown?strips(22,48):0;
  }
  return 0;
}
// Resting levels, of 256: static content fades out as the panel dims (hide),
// names to half and then out once only the tape is worth lighting (dim). The
// ring's outline and steps go with the names, but not while notes are on it.
void restLevels(uint32_t now,unsigned& hide,unsigned& dim,unsigned& ring){
  hide=dim=ring=256;if(!resting)return;
  const auto fade=[](uint32_t idle,uint32_t from){return idle<from?0u:idle-from>=kRestFadeMs?256u:unsigned((idle-from)*256/kRestFadeMs);};
  const uint32_t idle=now-lastTouch;
  const unsigned rest=fade(idle,kRestMs),alone=fade(idle,MenuDisplay::kTapeOnlyMs),unread=ringNoted?fade(now-ringNoteAt,kRingKeepMs):256u;
  hide=256-rest;dim=(256-rest/2)*(256-alone)>>8;ring=(256-rest/2)*(256-(alone<unread?alone:unread))>>8;
}
uint16_t restStrips(uint16_t lines){
  uint16_t mask=(lines&MenuDisplay::kRestStatus)?strips(0,12):0;
  for(unsigned i=0;i<kRows;++i)if(lines&(1u<<i))mask|=lineStrips(i);
  return mask;
}
// Rows the ring's dots reach at rest, and those of the steps and outline alone.
uint16_t ringStrips(){return strips(MenuDisplay::kRingY-MenuDisplay::kRingR-3,MenuDisplay::kRingY+MenuDisplay::kRingR+4);}
// Smooth start and stop, 0..kFull.
int32_t smooth(int32_t p){if(p<=0)return 0;if(p>=kFull)return kFull;return p*p/kFull*(3*kFull-2*p)/kFull;}
// How far `r` is from `a` to `b`, of 256.
unsigned stage(int r,int a,int b){return r<=a?0u:r>=b?256u:unsigned((r-a)*256/(b-a));}
// Where the hexagon is this frame and what on it is lit. The reveal runs in
// turn: the page clears, the ring grows from its corner to the menu's place
// while its dots give way to the sections', and the names light last.
void hexFrame(const Scene& s,int reveal){
  using namespace MenuDisplay;
  constexpr int ox[]={0,47,47,0,-47,-47},oy[]={-54,-27,27,54,27,-27};
  const int r=s.pie?reveal:0;
  // Past the seat the outline presses in, and a release springs just outside it.
  const bool seated=s.pie&&(s.reveal.curve==kPop||r>kFull);
  const int32_t grown=seated?kFull:smooth((r-kGrowFrom)*kFull/(kFull-kGrowFrom));
  const int radius16=kRingR*16+int((kMenuR-kRingR)*16*grown/kFull); // Sixteenths of a pixel.
  f.hexK=int16_t(radius16*256/(kMenuR*16)+(seated?(kFull-r)*192/kFull:0));
  f.hexCx=int16_t(kRingX+(64-kRingX)*grown/kFull);f.hexCy=int16_t(kRingY+(64-kRingY)*grown/kFull);
  for(unsigned i=0;i<6;++i){f.hexX[i]=int16_t(f.hexCx+((ox[i]*f.hexK+128)>>8));f.hexY[i]=int16_t(f.hexCy+((oy[i]*f.hexK+128)>>8));}
  f.page=uint16_t(256-stage(r,kClearFrom,kClearTo));f.dots=uint16_t(256-stage(r,kClearTo,kNamesFrom));
  f.corners=uint16_t(seated?256:stage(r,kClearTo,850));f.names=uint16_t(seated?256:stage(r,kNamesFrom,980));
  if(!s.ring)return;
  const auto at=[&](uint16_t place,uint8_t& x,uint8_t& y){
    const unsigned i=place/256u%6,j=(i+1)%6;const int t=place&255;
    x=uint8_t(f.hexCx+(((ox[i]*(256-t)+ox[j]*t)*f.hexK+32768)>>16));y=uint8_t(f.hexCy+(((oy[i]*(256-t)+oy[j]*t)*f.hexK+32768)>>16));
  };
  for(unsigned i=0;i<ringShown.steps;++i)at(ringShown.step[i].place,f.stepX[i],f.stepY[i]);
  for(unsigned i=0;i<ringShown.notes;++i)at(ringShown.note[i].place,f.noteX[i],f.noteY[i]);
}
uint32_t isqrt(uint32_t v){uint32_t r=0;for(uint32_t bit=1u<<30;bit;bit>>=2){if(v>=r+bit){v-=r+bit;r=(r>>1)+bit;}else r>>=1;}return r;}
// The turn card's values for this frame: brightness, the picture's angle and the arrow.
void turnFrame(const Scene& s,uint32_t now){
  using namespace MenuDisplay;
  const uint32_t t=now-s.turnSince;
  f.turnLevel=uint16_t(t<kTurnFadeInMs?t*256/kTurnFadeInMs:t<kTurnHoldUntilMs?256:t<kTurnCardMs?(kTurnCardMs-t)*256/(kTurnCardMs-kTurnHoldUntilMs):0);
  const int total=s.turnCard==kTurnAround?180:90;f.turnSign=int8_t(s.turnCard==kTurnAnticlockwise?-1:1);
  const int32_t spin=t<=kTurnStartMs?0:t>=kTurnStartMs+kTurnSpinMs?kFull:int32_t(t-kTurnStartMs)*kFull/int32_t(kTurnSpinMs);
  // Ease in and out: slow off the mark, slow into place.
  const int32_t e=spin<kFull/2?2*spin*spin/kFull:kFull-2*(kFull-spin)*(kFull-spin)/kFull;
  const int angle=int(total*e/kFull);
  // The picture starts as the board is held now.
  const int held=90*(s.turnFrom&3)+f.turnSign*angle;
  f.turnCos=int16_t(cosineQ12(held));f.turnSin=int16_t(sineQ12(held));
  // The arc is centred on up and grows from its trailing end; angles clockwise from up.
  const int from=-f.turnSign*total/2;f.turnSpans=0;
  if(angle>=4){
    for(int done=0;done<angle&&f.turnSpans<2;){
      const int span=angle-done>90?90:angle-done,a=from+f.turnSign*done,b=a+f.turnSign*span;
      f.arcFrom[f.turnSpans][0]=int16_t(sineQ12(a));f.arcFrom[f.turnSpans][1]=int16_t(-cosineQ12(a));
      f.arcTo[f.turnSpans][0]=int16_t(sineQ12(b));f.arcTo[f.turnSpans][1]=int16_t(-cosineQ12(b));
      ++f.turnSpans;done+=span;
    }
    // The head: a triangle across the arc's end, its tip ahead along the arc.
    const int end=from+f.turnSign*angle,tip=end+f.turnSign*12;
    const auto point=[](int16_t* out,int radius,int degrees){out[0]=int16_t(kTurnCX+(radius*sineQ12(degrees)+2048)/4096);out[1]=int16_t(kTurnCY-(radius*cosineQ12(degrees)+2048)/4096);};
    point(f.head[0],kTurnR-6,end);point(f.head[1],kTurnR+6,end);point(f.head[2],kTurnR,tip);
    for(unsigned k=0;k<2;++k){f.headBox[k]=f.headBox[k+2]=f.head[0][k];for(unsigned i=1;i<3;++i){if(f.head[i][k]<f.headBox[k])f.headBox[k]=f.head[i][k];if(f.head[i][k]>f.headBox[k+2])f.headBox[k+2]=f.head[i][k];}}
    f.headBox[0]-=1;f.headBox[1]-=1;f.headBox[2]+=1;f.headBox[3]+=1; // Room for the fading edge.
    for(unsigned i=0;i<3;++i){
      const int16_t* a=f.head[i];const int16_t* b=f.head[(i+1)%3];const int16_t* o=f.head[(i+2)%3];
      int nx=-(b[1]-a[1]),ny=b[0]-a[0];const int length=int(isqrt(uint32_t(nx*nx+ny*ny)));if(!length)continue;
      if(nx*(o[0]-a[0])+ny*(o[1]-a[1])<0){nx=-nx;ny=-ny;}
      f.headN[i][0]=nx*4096/length;f.headN[i][1]=ny*4096/length;f.headN[i][2]=f.headN[i][0]*a[0]+f.headN[i][1]*a[1];
    }
  }
}
// Latch the newest scene and the animation values for one complete frame.
bool latch(const Scene& scene,uint32_t now){
  uint16_t mask=0;
  if(first||memcmp(&current,&scene,sizeof(scene))){
    const bool moved=scene.moveSerial!=current.moveSerial;
    if(first||moved){
      mask=kAll;cutLocal();
      sliding=moved&&scene.move&&!first;
      if(sliding){outgoing=current;slideAt=now;slideDir=scene.move;}
    }else{
      mask=changedStrips(current,scene);startLocal(current,scene,now);
      if(scene.flashSerial!=current.flashSerial&&scene.selected>=0){flashAt=now;flashing=true;}
    }
    memcpy(&current,&scene,sizeof(scene));
  }
  // The tape's notes latch with their scene and redraw only the tape's rows.
  if(current.sketch==MenuDisplay::kSketchTape&&tapeSource){
    const unsigned count=current.sketchRollCount<SketchbookCore::kTapeNotes?current.sketchRollCount:SketchbookCore::kTapeNotes;
    const size_t bytes=size_t(count)*sizeof(SketchbookCore::RollNote);
    if(memcmp(tapeShown,tapeSource,bytes)){memcpy(tapeShown,tapeSource,bytes);mask|=strips(int(MenuDisplay::lineY(6)),MenuDisplay::kTapeBase+1);}
  }
  // So does the ring, whose dots can reach past its outline.
  if(current.ring&&ringSource&&memcmp(&ringShown,ringSource,sizeof(ringShown))){memcpy(&ringShown,ringSource,sizeof(ringShown));mask|=ringStrips();}
  if(current.ring&&ringSource&&ringShown.notes){ringNoteAt=now;ringNoted=true;}
  // Editor art latches with its scene and redraws only the rows that changed.
  if(current.art&&artSource){
    const uint16_t changed=artStrips(artShown,*artSource);
    if(changed){memcpy(&artShown,artSource,sizeof(artShown));mask|=changed;}
  }
  // Running animations, plus one frame at rest when each settles.
  bool full=false;uint16_t region=0;
  if(sliding){full=true;if(now-slideAt>=kSlideMs)sliding=false;}
  const bool revealNow=current.pie&&!MenuDisplay::settled(current.reveal,now);
  if(revealNow){full=true;locking=false;}
  else if(revealMoving&&current.pie&&current.reveal.to==MenuDisplay::kPressed){lockAt=now;locking=true;}
  revealMoving=revealNow;
  if(locking){full=true;if(now-lockAt>=kLockMs)locking=false;}
  if(moving(bar,now))region|=strips(bar.from<bar.to?bar.from:bar.to,(bar.from>bar.to?bar.from:bar.to)+10);
  for(unsigned i=0;i<kRows;++i)if(moving(knobs[i],now)||moving(meters[i],now))region|=lineStrips(i);
  if(flashing){if(now-flashAt>=kFlashMs)flashing=false;if(current.selected>=0)region|=lineStrips(unsigned(current.selected));}
  if(moving(progressT,now))region|=strips(84,96);
  if(moving(loadT,now))region|=strips(112,128);
  const bool wasFull=animFull;const uint16_t was=animRegion;
  animFull=full;animRegion=region;
  mask=full||wasFull?kAll:uint16_t(mask|region|was);
  if(current.shimmerMask&&now-shimmerAt>=kShimmerFrameMs){
    shimmerAt=now;for(unsigned i=0;i<kRows;++i)if(current.shimmerMask&(1u<<i))mask|=lineStrips(i);
  }
  if(current.power&&now-powerAt>=kShimmerFrameMs){powerAt=now;mask|=powerRegion(current,now);}
  if(current.turnCard&&now-powerAt>=kShimmerFrameMs&&now-current.turnSince<MenuDisplay::kTurnCardMs+kShimmerFrameMs){powerAt=now;mask=kAll;}
  // Kept card: brackets close and the roll is revealed on their own.
  if((current.sketch==MenuDisplay::kSketchCard||current.sketch==MenuDisplay::kSketchNotice)&&now-powerAt>=kShimmerFrameMs&&
     now-current.sketchSince<MenuDisplay::kSketchRevealMs+kShimmerFrameMs){powerAt=now;mask=kAll;}
  {
    // Resting fades step at the animation rate; a touch restores them at once.
    unsigned hide,dim,ring;restLevels(now,hide,dim,ring);
    if((hide!=restHideShown||dim!=restDimShown||ring!=restRingShown)&&(first||mask==kAll||(hide==256&&dim==256&&ring==256)||now-restAt>=kShimmerFrameMs)){
      if(hide!=restHideShown)mask|=restStrips(current.restHide);
      if(dim!=restDimShown)mask|=restStrips(current.restDim);
      if(ring!=restRingShown&&current.ring)mask|=ringStrips();
      restHideShown=uint16_t(hide);restDimShown=uint16_t(dim);restRingShown=uint16_t(ring);restAt=now;
    }
  }
  if(!mask)return false;
  f.now=now;f.slide=sliding;f.hide=restHideShown;f.dim=restDimShown;f.ringDim=restRingShown;
  if(current.turnCard)turnFrame(current,now);
  if(sliding){
    const int16_t e=eased(int32_t(now-slideAt)*kFull/int32_t(kSlideMs));
    const int travel=128-128*e/kFull;
    f.dxIn=int16_t(slideDir>0?travel:-travel);f.dxOut=int16_t(slideDir>0?f.dxIn-128:f.dxIn+128);
  }else f.dxIn=f.dxOut=0;
  // The hexagon on screen: this page's, else the one sliding out.
  if(current.pie||current.ring)hexFrame(current,MenuDisplay::value(current.reveal,now));
  else if(sliding&&(outgoing.pie||outgoing.ring))hexFrame(outgoing,kFull);
  f.barY=moving(bar,now)?barValue(bar,now):-1;
  f.lockT=locking?int16_t(now-lockAt):-1;
  f.flash=flashing?uint8_t(200*(kFlashMs-(now-flashAt))/kFlashMs):0;
  f.shimmerX=int16_t(int32_t(now%kShimmerMs)*168/int32_t(kShimmerMs)-20);
  for(unsigned i=0;i<kRows;++i){
    f.knob[i]=moving(knobs[i],now)?uint16_t(easedValue(knobs[i],now)):((current.toggleOn>>i)&1)?256:0;
    f.meter[i]=moving(meters[i],now)?uint8_t(easedValue(meters[i],now)):current.meter[i];
  }
  f.progress=moving(progressT,now)?int8_t(easedValue(progressT,now)):current.progress;
  f.load=moving(loadT,now)?int8_t(easedValue(loadT,now)):current.loadProgress;
  dirty=mask;strip=0;inFrame=true;return true;
}
// Fade toward black before blanking and up from black after waking.
void serviceContrast(uint32_t now){
  if(stats.blanked||first)return;
  const uint32_t idle=now-lastActivity;
  uint32_t level=idle>=idleMs?0:idle+kFadeOutMs>idleMs?(idleMs-idle)*255/kFadeOutMs:255;
  if(resting&&now-lastTouch>=kRestMs){
    const uint32_t fade=now-lastTouch-kRestMs,rest=fade>=kRestFadeMs?kRestLevel:255-(255-kRestLevel)*fade/kRestFadeMs;
    if(rest<level)level=rest;
  }
  if(now-fadeInAt<kFadeInMs){const uint32_t rise=(now-fadeInAt)*255/kFadeInMs;if(rise<level)level=rise;}
  const int delta=int(level)-int(stats.contrast);
  if(!delta||(level!=0&&level!=255&&(delta<8&&delta>-8)&&now-contrastAt<12))return;
  contrast(uint8_t(level));contrastAt=now;
}
}
namespace MenuDisplay {
Status status(){return stats;}
void setPowerSample(PowerSample mode,uint8_t level){
  if(sampleRequested!=mode||sampleContrast!=level)sampleReady=false;
  sampleRequested=mode;sampleContrast=level;sampleDeadline=millis()+15000;
}
PowerSample powerSample(){return sampleRequested;}
bool powerSampleReady(){return stats.ready&&sampleReady;}
void activity(){lastActivity=millis();}
void touched(){lastTouch=lastActivity=millis();}
void rest(bool dimmable){if(dimmable&&!resting)lastTouch=millis();resting=dimmable;}
void sleepAfter(uint32_t ms){idleMs=ms;}
void setTape(const SketchbookCore::RollNote* notes){tapeSource=notes;}
void setArt(const Art* list){artSource=list;}
void setRing(const Ring* ring){ringSource=ring;}
void setTurnKeys(const uint16_t* colors){turnKeys=colors;}
uint32_t spiHz(){
#if defined(ARDUINO_ARCH_RP2040)
  return spi_get_baudrate(spi1);
#else
  return kSpiHz;
#endif
}
void orient(uint8_t quarters){orientWanted=quarters&3;}
uint8_t orientation(){return orientShown;}
void begin(){
  pinMode(kPinOledCs,OUTPUT);digitalWrite(kPinOledCs,HIGH);
  pinMode(kPinOledDc,OUTPUT);pinMode(kPinOledReset,OUTPUT);
  digitalWrite(kPinOledReset,LOW);
  SPI1.setRX(NOPIN); // Write-only OLED: keep GPIO12 available for link termination.
  SPI1.setSCK(kPinOledSck);SPI1.setTX(kPinOledMosi);SPI1.begin();
#if defined(ARDUINO_ARCH_RP2040)
  // Configure clock and mode once; strips then use the registers directly.
  SPI1.beginTransaction(SPISettings(kSpiHz,MSBFIRST,SPI_MODE0));SPI1.endTransaction();
#endif
  // Keep the original symbols, punctuation and extended characters.
  for(unsigned i=0;i<sizeof(glyphs);++i)glyphs[i]=font[i];
  memcpy(glyphs+'0'*5,Orbit::digits,sizeof Orbit::digits);
  memcpy(glyphs+'A'*5,Orbit::upper,sizeof Orbit::upper);
  memcpy(glyphs+'a'*5,Orbit::lower,sizeof Orbit::lower);
  ringSpan=ringSpans();
  nominalByteQ16=byteQ16=uint32_t((uint64_t(8000000)<<16)/spiHz());
  lastTouch=lastActivity=millis();deadline=lastActivity+500;phase=1;
}
bool transferDue(uint32_t now,uint32_t& at){
  if(phase!=4||!pending)return false;
  if(finished()){at=now;return true;}
  // DMA leads the wire by the 8-byte TX FIFO; a quarter-strip sample sets the rate.
  const unsigned left=remaining(),sent=sizeof(tile)-left;const uint32_t elapsed=now-launchUs;
  if(left&&sent>=512&&elapsed<65536){
    const uint32_t q=(elapsed<<16)/(sent-8);
    if(q>=nominalByteQ16&&q<=4*nominalByteQ16)byteQ16=q;
  }
  at=now+((left+8)*byteQ16>>16)+2;return true;
}
void service(const Scene& scene){
  const uint32_t now=millis();
  if(phase==1){if(int32_t(now-deadline)<0)return;digitalWrite(kPinOledReset,HIGH);deadline=now+500;phase=2;return;}
  if(phase==2){if(int32_t(now-deadline)<0)return;phase=3;}
  if(phase==3){
    if(commandIndex<kInitCount){
      start();const auto& c=kInitCommands[commandIndex++];
      if(c.op==0xa0){orientShown=orientWanted;command(c.op,&kRemap[orientShown],1);}else command(c.op,c.data,c.count);
      end();return;
    }
    if(commandIndex==kInitCount){start();command(0xb8,kGamma,sizeof(kGamma));end();++commandIndex;return;}
    phase=4;stats.ready=true;
  }
  if(phase==5&&now-lastActivity>=idleMs&&!stats.blanked&&!spi_is_busy(spi1)){
    start();command(0xae);end();stats.blanked=true;return;
  }
  if(phase!=4)return;
  if(sampleRequested!=PowerSample::Normal&&int32_t(now-sampleDeadline)>=0)
    setPowerSample(PowerSample::Normal,0);
  if(pending){
    if(!finished()) {
      if(now-transferAt>50){abandon();end();phase=5;stats.fault=true;stats.ready=false;} // Fail closed; never spin on a missing completion.
      return;
    }
    end();pending=false;++stats.strips;++strip;
    while(strip<kStrips&&!((dirty>>strip)&1))++strip;
    if(strip==kStrips){
      inFrame=false;++stats.frames;
      if(sampleMode!=PowerSample::Normal){
        if(sampleRequested==sampleMode&&!sampleReady){
          contrast(sampleContrast);
          start();command(0xaf);end();stats.blanked=false;sampleReady=true;
        }
      }else if(first&&sampleRequested==PowerSample::Normal&&now-lastActivity<idleMs){
        // Redrawn in the dark; light it from black.
        contrast(0);start();command(0xaf);end();first=false;stats.blanked=false;fadeInAt=now;contrastAt=now;
      }
      return;
    }
  }
  if(sampleMode!=sampleRequested){
    if(!stats.blanked){start();command(0xae);end();stats.blanked=true;}
    inFrame=false;sampleMode=sampleRequested;samplePhase=0;sampleReady=sampleMode==PowerSample::Off;
    if(sampleMode==PowerSample::Normal){first=true;lastActivity=now;}
  }
  if(sampleMode==PowerSample::Off)return;
  if(sampleMode!=PowerSample::Normal){
    if(!inFrame){
      if(sampleReady){
        if(sampleMode!=PowerSample::Refresh||int32_t(now-sampleNextFrame)<0)return;
        samplePhase^=1;
      }
      sampleNextFrame=now+67;dirty=kAll;strip=0;inFrame=true;
      return;
    }
  }else{
    serviceContrast(now);
    if(now-lastActivity>=idleMs){
      if(!stats.blanked){start();command(0xae);end();stats.blanked=true;}
      inFrame=false;return;
    }
    if(stats.blanked&&!first){first=true;inFrame=false;} // Redraw in the dark before waking.
    if(!inFrame&&orientShown!=orientWanted){
      // Turn between frames: dark, the new remap, a whole frame, then the fade in.
      start();if(!stats.blanked)command(0xae);command(0xa0,&kRemap[orientWanted],1);end();
      stats.blanked=true;orientShown=orientWanted;first=true;return;
    }
    if(!inFrame){
      // Latching compares scenes and evaluates animations; it gets its own visit
      // so no visit pays for a latch and a strip together.
      if(latch(scene,now))while(strip<kStrips&&!((dirty>>strip)&1))++strip;
      return;
    }
  }
  row=strip*kStripRows;
  render();start();
  const uint8_t all[]={0,127},band[]={uint8_t(row),uint8_t(row+kStripRows-1)};
  // Vertical remaps: logical row strips become physical columns. Horizontal
  // remaps keep them rows. Pixel order and buffer stay unchanged.
  const bool across=horizontal(orientShown);
  command(0x15,across?all:band,2);command(0x75,across?band:all,2);command(0x5c);
  if(launch()){pending=true;transferAt=now;launchUs=clockUs();}
  else {end();++stats.retries;} // Resource contention retries the same strip next time.
}
}

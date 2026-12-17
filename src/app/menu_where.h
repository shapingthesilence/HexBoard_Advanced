#pragma once
#include <stdint.h>
#include <string.h>

// Where the player is in the on-device menu, as Sync's manual coaches it: the
// board answers a Sync poll with it, and the manual's simulator reports it in
// the same bytes, so a lesson checks both the same way. Built on core 0 from
// the navigation state and the last formatted Scene; nothing here is sent
// unless Sync asks.
namespace MenuWhere {
// flags
constexpr uint8_t kEditing=1;     // A value is being changed (settings value, or the editor's held value).
constexpr uint8_t kEditorOpen=2;  // A sound editor session is open, on screen or left to resume.
constexpr uint8_t kPad=4;         // The sound editor's pad is grabbed.
constexpr uint8_t kComparing=8;   // The sound editor plays the sound as opened.
constexpr uint8_t kHolding=16;    // The stick button is down.
constexpr uint8_t kCard=32;       // A Sketchbook card is over Performance.
constexpr uint8_t kChosen=64;     // The highlighted row is the one in use (its check mark).
constexpr unsigned kText=21;      // Longest text field, without its terminator.
struct Report {
  uint8_t page=0,flags=0;
  int8_t sector=-1,selected=-1;   // Quick-menu sector (clockwise from up) and the highlighted screen line.
  uint16_t row=0;
  char title[kText+1]={},label[kText+1]={},value[13]={},editor[16]={};
};
// Seven-bit payload: page, flags, sector+1, selected+1, row (2 x 7 bits), then
// title, label, value and editor, each NUL-terminated. Text is the screen
// font's code page (CP437); a byte from 128 up travels as 127 and its low
// seven bits.
constexpr unsigned kBytes=6+2*(kText+kText+12+15)+4;
inline unsigned encode(const Report& r,uint8_t* out){
  unsigned n=0;
  out[n++]=r.page&127;out[n++]=r.flags&127;out[n++]=uint8_t(r.sector+1)&127;out[n++]=uint8_t(r.selected+1)&127;
  out[n++]=r.row&127;out[n++]=(r.row>>7)&127;
  auto text=[&](const char* s,unsigned limit){for(unsigned i=0;i<limit&&s[i];++i){const uint8_t c=uint8_t(s[i]);if(c>=128){out[n++]=127;out[n++]=c&127;}else out[n++]=c==127?'?':c;}out[n++]=0;};
  text(r.title,kText);text(r.label,kText);text(r.value,12);text(r.editor,15);
  return n;
}
inline void copy(char* to,const char* from,unsigned size){if(!from)from="";strncpy(to,from,size-1);to[size-1]=0;}
}

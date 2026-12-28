#include <string>
#include "../src/app/midi_in.h"
#include "../src/app/web_control.cpp"
#include "sketchbook_stubs.h"
#include "profiles_stubs.h"
#include "../src/app/startup_patch.h"

#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <vector>
namespace DeviceMenu {
SoundLoad soundLoad(){return {};}
std::string syncLabel;uint32_t syncDone=0,syncTotal=~0u;
void syncProgress(const char* label,uint32_t done,uint32_t total){syncLabel=label;syncDone=done;syncTotal=total;}
bool play=false;bool playMode(){return play;}
// The manual's menu report: a fixed position, with a CP437 symbol to escape.
void where(MenuWhere::Report& out){out=MenuWhere::Report{};out.page=30;out.flags=MenuWhere::kEditorOpen|MenuWhere::kEditing;out.sector=-1;out.selected=6;out.row=200;
 MenuWhere::copy(out.title,"Filter",sizeof(out.title));MenuWhere::copy(out.label,"Cutoff",sizeof(out.label));MenuWhere::copy(out.value,"\xf1""2c",sizeof(out.value));MenuWhere::copy(out.editor,"Filter",sizeof(out.editor));}}

namespace DeviceCalibration {bool active(){return false;}}
namespace ThresholdStrike {
Config current;
Config config() { return current; }
void configure(const Config& value) { current = value; }
}
namespace CalibrationLab {
bool active() { return false; }
void stop() {}
void service() {}
void request(uint16_t, const uint8_t*, unsigned, bool) {}
}
namespace Calibration {
unsigned validKeys = 133;
CalibrationSummary summary() {
  CalibrationSummary s;
  s.calibrated = true;
  s.valid_keys = validKeys;
  return s;
}
bool start(const HallScanFrame&, const HallKeySet*) {
  return true;
}
bool finish() {
  return true;
}
const char* statusText() {
  return "ready";
}
}  // namespace Calibration
namespace HallScannerRuntime {
bool copyLatestFrame(HallScanFrame&) {
  return true;
}
}  // namespace HallScannerRuntime
namespace BoardBringup {
void requestScannerStart() {}
}  // namespace BoardBringup
namespace MidiIn {std::vector<std::array<uint8_t,3>> heard;std::vector<uint8_t> clocks;const HexBoardContent::Preview* tuned=nullptr;
void usbPacket(const uint8_t m[3]){heard.push_back({m[0],m[1],m[2]});}void usbRealtime(uint8_t b){clocks.push_back(b);}void tuning(const HexBoardContent::Preview* p){tuned=p;}}
namespace LedDiagnostics {
uint8_t userBrightness=32;
HexBoardContent::Color displayedColors[133];
Config config() {
  Config c;c.brightness=userBrightness;return c;
}
bool webColorsActive() {
  return false;
}
void setBrightness(uint8_t v) {userBrightness=v;}
void setPowerEnabled(bool) {}
void setLightsOn(bool) {}
void setPattern(Pattern) {}
void setWebColors(const HexBoardContent::Color* colors, bool) {
  std::copy(colors, colors + 133, displayedColors);
}
void clearWebColors() {}
void clearSamplerColors() {}
}  // namespace LedDiagnostics
void inject(const std::vector<uint8_t>& bytes) {
  for (size_t offset = 0; offset < bytes.size(); offset += 3) {
    size_t n = std::min(size_t(3), bytes.size() - offset);
    MidiUSB.incoming.push_back({uint8_t(offset + n == bytes.size() ? 4 + n : 4), bytes[offset],
                                n > 1 ? bytes[offset + 1] : uint8_t(0),
                                n > 2 ? bytes[offset + 2] : uint8_t(0)});
  }
  for (unsigned i = 0; i < 1000 && !MidiUSB.incoming.empty(); ++i)
    { WebControl::service(); MidiTransport::service(); }
  MidiTransport::service();
}
// As inject, but the byte at `alone` travels in a single-byte packet (code
// index 15), as macOS sends the 751st byte of a long SysEx, and a realtime
// clock byte follows it the same way.
void injectWithSingleByte(const std::vector<uint8_t>& bytes, size_t alone) {
  for (size_t offset = 0; offset < bytes.size();) {
    if (offset == alone) { MidiUSB.incoming.push_back({0x0f, bytes[offset++], 0, 0}); MidiUSB.incoming.push_back({0x0f, 0xf8, 0, 0}); continue; }
    size_t n = std::min(size_t(3), bytes.size() - offset);
    MidiUSB.incoming.push_back({uint8_t(offset + n == bytes.size() ? 4 + n : 4), bytes[offset],
                                n > 1 ? bytes[offset + 1] : uint8_t(0),
                                n > 2 ? bytes[offset + 2] : uint8_t(0)});
    offset += n;
  }
  for (unsigned i = 0; i < 1000 && !MidiUSB.incoming.empty(); ++i)
    { WebControl::service(); MidiTransport::service(); }
  MidiTransport::service();
}
std::vector<uint8_t> syncFrame(uint8_t type, std::vector<uint8_t> payload = {}) {
  std::vector<uint8_t> b = {0xf0, 0x7d, 0x10, 1, 0, type, 0, 1};
  b.insert(b.end(), payload.begin(), payload.end());
  b.push_back(0xf7);
  return b;
}
void writeObject(const char* filename, uint8_t type, bool badCrc = false) {
  std::ifstream file(std::string("tests/fixtures/preview/") + filename + ".hbs", std::ios::binary);
  std::vector<uint8_t> b{std::istreambuf_iterator<char>(file), {}};
  uint32_t crc = 0xffffffff;
  for (auto byte : b)
    crc = crcByte(crc, byte);
  crc ^= 0xffffffff;
  std::vector<uint8_t> p(19);
  p[0] = type;
  encode(p.data() + 1, 0x3fff, 2);
  encode(p.data() + 3, 1, 2);
  p[5] = 2;
  encode(p.data() + 7, b.size(), 4);
  encode(p.data() + 11, crc + (badCrc ? 1 : 0), 5);
  encode(p.data() + 16, 64, 2);
  p[18] = 1;
  inject(syncFrame(0x24, p));
  unsigned chunkIndex = 0;
  for (unsigned offset = 0; offset < b.size(); offset += 64) {
    unsigned n = std::min(unsigned(b.size() - offset), 64u);
    p.assign(12, 0);
    encode(p.data(), 1, 2);
    encode(p.data() + 2, chunkIndex++, 3);
    encode(p.data() + 5, offset, 4);
    encode(p.data() + 9, n, 2);
    unsigned sum = 0;
    for (unsigned i = 0; i < n; ++i)
      sum += b[offset + i];
    p[11] = sum & 127;
    for (unsigned i = 0; i < n; i += 7) {
      unsigned group = std::min(7u, n - i);
      uint8_t prefix = 0;
      for (unsigned j = 0; j < group; ++j)
        prefix |= (b[offset + i + j] >> 7) << j;
      p.push_back(prefix);
      for (unsigned j = 0; j < group; ++j)
        p.push_back(b[offset + i + j] & 127);
    }
    inject(syncFrame(0x25, p));
  }
  p.assign(5, 0);
  encode(p.data(), 1, 2);
  encode(p.data() + 2, chunkIndex, 3);
  inject(syncFrame(0x26, p));
  if (badCrc)
    return;
  p.assign(12, 0);
  encode(p.data(), 1, 2);
  encode(p.data() + 2, b.size(), 4);
  encode(p.data() + 6, crc, 5);
  p[11] = 1;
  inject(syncFrame(0x27, p));
}
void writeBody(const std::vector<uint8_t>& b,uint8_t type,bool badCrc=false){
  uint32_t crc = 0xffffffff;
  for (auto byte : b)
    crc = crcByte(crc, byte);
  crc ^= 0xffffffff;
  std::vector<uint8_t> p(19);
  p[0] = type;
  encode(p.data() + 1, 0x3fff, 2);
  encode(p.data() + 3, 1, 2);
  p[5] = type>=12?1:2;
  encode(p.data() + 7, b.size(), 4);
  encode(p.data() + 11, crc + (badCrc ? 1 : 0), 5);
  encode(p.data() + 16, 64, 2);
  p[18] = type>=12?2:1;
  inject(syncFrame(0x24, p));
  unsigned chunkIndex = 0;
  for (unsigned offset = 0; offset < b.size(); offset += 64) {
    unsigned n = std::min(unsigned(b.size() - offset), 64u);
    p.assign(12, 0);
    encode(p.data(), 1, 2);
    encode(p.data() + 2, chunkIndex++, 3);
    encode(p.data() + 5, offset, 4);
    encode(p.data() + 9, n, 2);
    unsigned sum = 0;
    for (unsigned i = 0; i < n; ++i)
      sum += b[offset + i];
    p[11] = sum & 127;
    for (unsigned i = 0; i < n; i += 7) {
      unsigned group = std::min(7u, n - i);
      uint8_t prefix = 0;
      for (unsigned j = 0; j < group; ++j)
        prefix |= (b[offset + i + j] >> 7) << j;
      p.push_back(prefix);
      for (unsigned j = 0; j < group; ++j)
        p.push_back(b[offset + i + j] & 127);
    }
    inject(syncFrame(0x25, p));
  }
  p.assign(5, 0);
  encode(p.data(), 1, 2);
  encode(p.data() + 2, chunkIndex, 3);
  inject(syncFrame(0x26, p));
  if (badCrc)
    return;
  p.assign(12, 0);
  encode(p.data(), 1, 2);
  encode(p.data() + 2, b.size(), 4);
  encode(p.data() + 6, crc, 5);
  p[11] = type>=12?2:1;
  inject(syncFrame(0x27, p));
}

std::vector<uint8_t> lastSysex(){
  std::vector<uint8_t> out,current;
  for(const auto& p:MidiUSB.packets){
    const uint8_t cin=p.header&15,b[3]={p.byte1,p.byte2,p.byte3};
    const unsigned n=cin==4||cin==7?3:cin==6?2:cin==5?1:0;
    for(unsigned i=0;i<n;++i){if(b[i]==0xf0)current.clear();current.push_back(b[i]);}
    if(cin>=5&&cin<=7)out=current;
  }
  return out;
}
// Sketchbook requests: payload of the 0x59 answer, or empty after a NACK.
std::vector<uint8_t> sketch(std::vector<uint8_t> request,uint8_t* nackCode=nullptr){
  MidiUSB.packets.clear();inject(syncFrame(0x58,request));for(unsigned i=0;i<16;++i)MidiTransport::service();const auto r=lastSysex();
  assert(r.size()>=9);
  if(r[5]==7){assert(r[8]==0x58);if(nackCode)*nackCode=r[9];return {};}
  assert(r[5]==0x59&&r[8]==request[0]);return std::vector<uint8_t>(r.begin()+8,r.end()-1);
}
std::vector<uint8_t> id3(uint16_t id){std::vector<uint8_t> v(3);encode(v.data(),id,3);return v;}
// Manual coaching: 0x5a answers 0x5b with the menu position, whatever else runs.
void testMenuWhere(){
  MidiUSB.packets.clear();inject(syncFrame(0x5a));for(unsigned i=0;i<16;++i)MidiTransport::service();auto r=lastSysex();
  assert(r.size()>=9&&r[5]==0x5b);
  const std::vector<uint8_t> p(r.begin()+8,r.end()-1);
  for(auto b:p)assert(b<128);
  assert(p[0]==30&&p[1]==(MenuWhere::kEditorOpen|MenuWhere::kEditing)&&p[2]==0&&p[3]==7&&(p[4]|p[5]<<7)==200);
  const std::vector<uint8_t> text(p.begin()+6,p.end());
  const uint8_t expected[]={'F','i','l','t','e','r',0,'C','u','t','o','f','f',0,127,0x71,'2','c',0,'F','i','l','t','e','r',0};
  assert(text.size()==sizeof(expected)&&std::equal(text.begin(),text.end(),expected));
  MidiUSB.packets.clear();inject(syncFrame(0x5a,{1}));for(unsigned i=0;i<16;++i)MidiTransport::service();r=lastSysex();
  assert(r[5]==7&&r[8]==0x5a&&r[9]==3);
}
// Sync's update prompt: 0x60 answers 0x61 with the version, whatever else runs.
void testFirmwareVersion(){
  MidiUSB.packets.clear();inject(syncFrame(0x60));for(unsigned i=0;i<16;++i)MidiTransport::service();auto r=lastSysex();
  assert(r.size()>=9&&r[5]==0x61);
  assert(std::string(r.begin()+8,r.end()-1)==kFirmwareVersion);
  for(const char* c=kFirmwareVersion;*c;++c)assert(uint8_t(*c)<128);
  // A computer may send any byte of a frame alone, in a single-byte packet, and
  // realtime bytes between: the frame still arrives whole. (macOS does this
  // with the 751st byte of a long SysEx; taken for realtime, it was lost.)
  const auto whole=r;const auto request=syncFrame(0x60);
  for(size_t alone=0;alone<request.size();++alone){
    MidiUSB.packets.clear();injectWithSingleByte(request,alone);for(unsigned i=0;i<16;++i)MidiTransport::service();
    assert(lastSysex()==whole);
  }
  MidiUSB.packets.clear();inject(syncFrame(0x60,{1}));for(unsigned i=0;i<16;++i)MidiTransport::service();r=lastSysex();
  assert(r[5]==7&&r[8]==0x60&&r[9]==3);
}
// The factory sound set Sync last offered: kept with the preferences.
void testFactorySounds(){
  const auto ask=[](std::vector<uint8_t> request){MidiUSB.packets.clear();inject(syncFrame(0x62,request));for(unsigned i=0;i<16;++i)MidiTransport::service();return lastSysex();};
  auto r=ask({});assert(r.size()==10&&r[5]==0x63&&r[8]==0);
  r=ask({2});assert(r[5]==0x63&&r[8]==2&&UserSettings::get().factorySounds==2&&UserSettings::pending());
  r=ask({1,1});assert(r[5]==7&&r[8]==0x62&&r[9]==3);
  ask({0});assert(UserSettings::get().factorySounds==0);
}
// Profile requests: what every place has in common, one place, and a new name.
void testProfiles(){
  ProfilesFake::reset();ProfilesFake::put(2,"Warm Pad 12 EDO");ProfilesFake::current=3;
  uint8_t refused=0;
  const auto ask=[&](std::vector<uint8_t> request){
    refused=0;MidiUSB.packets.clear();inject(syncFrame(0x5c,request));for(unsigned n=0;n<16;++n)MidiTransport::service();const auto r=lastSysex();
    if(r[5]==7){assert(r[8]==0x5c);refused=r[9];return std::vector<uint8_t>{};}
    assert(r[5]==0x5d);return std::vector<uint8_t>(r.begin()+8,r.end()-1);};
  auto r=ask({0});assert(r.size()==7&&r[1]==8&&r[2]==3&&number(&r[3],4)==ProfilesFake::revision);
  r=ask({1,0});assert(r==std::vector<uint8_t>({1,0,0,0,0,0,0,0}));
  r=ask({1,2});assert(r[2]==1&&r[3]==15&&!memcmp(&r[4],"Warm Pad 12 EDO",15)&&r[19]==8&&!memcmp(&r[20],"Warm Pad",8));
  r=ask({2,2,4,'S','o','l','o'});assert(r[2]==1&&r[3]==4&&!strcmp(ProfilesFake::places[2].name,"Solo"));
  for(const auto& bad:std::vector<std::vector<uint8_t>>{{},{0,1},{1,8},{3},{2,2,0},{2,0,1,'A'},{2,2,2,' ','A'},{2,2,3,'A'}})assert(ask(bad).empty()&&refused);
  ProfilesFake::refusal="Busy. Try again";assert(ask({2,2,1,'A'}).empty()&&refused==8);ProfilesFake::reset();
}
void testSketchbook(){
  using SketchbookCore::Event;
  SketchbookFake::reset();
  SketchbookFake::events[0]=Event::make(0,SketchbookCore::On,0,40,100,SketchbookCore::pitchQ9(60));
  SketchbookFake::events[1]=Event::make(250,SketchbookCore::Pressure,0,40,0,40000);
  SketchbookFake::events[2]=Event::make(500,SketchbookCore::Off,0,40,30,0);
  SketchbookFake::eventCount=3;
  SketchbookFake::add("Calm Fox");SketchbookFake::add("Misty Heron",true,7);
  const uint16_t stored=SketchbookFake::ideas[1].id,pending=SketchbookFake::ideas[0].id;
  // Status: counts, flags, word list sizes.
  auto r=sketch({0});
  assert(r.size()==18&&r[1]==2&&r[2]==SketchbookCore::kMaxIdeas&&r[3]==(1|8)&&number(&r[7],2)==64&&number(&r[9],2)==64&&number(&r[11],3)==1200);
  r=sketch({0,1});assert(r.size()==22&&number(&r[18],4)==3);
  // List: newest first, names, sound and tuning as length-prefixed text.
  r=sketch({1,0});
  assert(r[1]==2&&r[2]==0&&r[3]==2&&number(&r[4],3)==pending&&r[17]==7&&r[18]==1);
  assert(r[19]==11&&!memcmp(&r[20],"Misty Heron",11));
  r=sketch({11,0,0,0,0,3});
  assert(r[3]==1&&number(&r[4],3)==pending&&r[r.size()-6]==1&&r[r.size()-5]==14);
  uint8_t stale=0;assert(sketch({11,0,0,0,0,2},&stale).empty()&&stale==8);
  // Events: raw little-endian records, eight-to-seven packed.
  {std::vector<uint8_t> q={2};auto id=id3(stored);q.insert(q.end(),id.begin(),id.end());q.insert(q.end(),{0,0,32});
   r=sketch(q);assert(number(&r[1],3)==stored&&number(&r[4],2)==0&&number(&r[6],2)==3&&r[8]==3);
   uint8_t raw[24];unsigned at=9,k=0;
   while(k<24){const uint8_t mask=r[at++];for(unsigned i=0;i<7&&k<24;++i)raw[k++]=uint8_t(r[at++]|((mask>>i)&1)<<7);}
   assert(at==r.size()&&!memcmp(raw,SketchbookFake::events,24));}
  // Rename refuses a duplicate or invalid name. Rename and delete of a stored idea
  // answer busy only while other flash work runs (writable() ignores held keys).
  {auto q=std::vector<uint8_t>{3};auto id=id3(stored);q.insert(q.end(),id.begin(),id.end());const char* name="Misty Heron";q.push_back(11);q.insert(q.end(),name,name+11);
   uint8_t code=0;assert(sketch(q,&code).empty()&&code==13);
   q.resize(4);name="Amber Wren";q.push_back(10);q.insert(q.end(),name,name+10);
   SketchbookFake::canWrite=false;code=0;assert(sketch(q,&code).empty()&&code==8);
   SketchbookFake::canWrite=true;r=sketch(q);assert(!strcmp(SketchbookFake::ideas[1].name,"Amber Wren"));}
  {auto q=std::vector<uint8_t>{4};auto id=id3(stored);q.insert(q.end(),id.begin(),id.end());
   SketchbookFake::canWrite=false;uint8_t code=0;assert(sketch(q,&code).empty()&&code==8&&Sketchbook::count()==2);
   SketchbookFake::canWrite=true;r=sketch(q);assert(number(&r[1],3)==stored&&Sketchbook::count()==1&&Sketchbook::indexOf(stored)<0);}
  // Play and stop.
  {auto q=std::vector<uint8_t>{5};auto id=id3(pending);q.insert(q.end(),id.begin(),id.end());q.push_back(1);
   sketch(q);assert(Sketchbook::playingId()==pending&&Sketchbook::looping());
   SketchbookFake::loading=true;assert(sketch({0})[3]==(1|2|4|8|16));SketchbookFake::loading=false; // Its setup still loads.
   sketch({6});assert(!Sketchbook::playingId());}
  // Word lists: read a page, then replace both lists at once.
  r=sketch({7,0,0,0});
  assert(r[1]==0&&number(&r[2],2)==64&&number(&r[4],2)==0&&r[6]==40&&!memcmp(&r[9],"Amber ",6)&&r.size()==9+number(&r[7],2));
  r=sketch({7,1,0,62});assert(r[6]==2&&number(&r[7],2)==r.size()-9);
  sketch({8});
  {std::vector<uint8_t> q={9,0};const char* w="Calm Wild";q.insert(q.end(),w,w+9);sketch(q);
   q={9,1};w="Fox Heron Owl";q.insert(q.end(),w,w+13);sketch(q);
   q={9,1};w="Fox";q.insert(q.end(),w,w+3);uint8_t code=0;assert(sketch(q,&code).empty()&&code==13);} // Duplicate.
  r=sketch({10});assert(number(&r[1],2)==2&&number(&r[3],2)==3&&!strcmp(Sketchbook::words(1)[2],"Owl"));
  {uint8_t code=0;assert(sketch({12},&code).empty()&&code==2);assert(sketch({11},&code).empty()&&code==3);assert(sketch({0,0},&code).empty()&&code==3);}
}
int main() {
  UserSettings::begin();
  MidiOutput::begin();
  WebControl::begin();
  assert(ThresholdStrike::engineChoice().player==ThresholdStrike::kEachSound); // Each sound's engine plays.
  for(unsigned i=0;i<500;++i)WebControl::service();
  applied=0;
  // Atomic arpeggiator settings validate every word before publication.
  {Arpeggio::Config config;config.values[Arpeggio::Bpm10]=1350;
   std::vector<uint8_t> payload(2+3*Arpeggio::kWords);payload[0]=17;payload[1]=42;
   for(unsigned i=0;i<Arpeggio::kWords;++i)encode(payload.data()+2+3*i,Arpeggio::word(config,i),3);
   inject(syncFrame(0x34,payload));assert(Performance::config().values[Arpeggio::Bpm10]==1350);
   encode(payload.data()+2+3*Arpeggio::Length,33,3);inject(syncFrame(0x34,payload));assert(Performance::config().values[Arpeggio::Length]==16);
   encode(payload.data()+2+3*Arpeggio::Length,16,3);encode(payload.data()+2+3*Arpeggio::kSettings,1u<<20,3);inject(syncFrame(0x34,payload));assert(Performance::config().steps[0].on);
   payload.pop_back();inject(syncFrame(0x34,payload));assert(Performance::config().values[Arpeggio::Bpm10]==1350);
   inject(syncFrame(0x34,{17,41}));inject(syncFrame(0x34,{17,43}));assert(!Performance::status().notes);
   config={};assert(Performance::configure(config));}
  inject(syncFrame(1, {1, 0, 0, 0, 0, 0}));
  assert(!MidiUSB.packets.empty());
  inject(syncFrame(0x2c));
  writeObject("tuning", 3);
  writeObject("wicki", 4);
  writeObject("palette", 5);
  writeObject("scale", 10);
  assert(applied == 0);
  inject(syncFrame(0x2d));
  for (unsigned i = 0; i < 140; ++i)
    WebControl::service();
  assert(applied == 1 && !resolving && !batch);
  assert(WebControl::currentContentIndex(2)==WebControl::contentCount(2)); // Unsaved preview has no false catalog checkmark.
  HallVelocityEvent e;
  e.key_id = 61;
  e.type = HallVelocityEventType::NoteOn;
  e.velocity = 80;
  MidiOutput::handleVelocityEvent(e);
  assert(MidiOutput::status().active_notes == 1);
  // Publishing a map while held does not change captured note-off ownership.
  inject(syncFrame(0x2c));
  writeObject("tuning", 3);
  writeObject("wicki", 4);
  writeObject("palette", 5);
  writeObject("scale", 10);
  writeObject("map", 6);
  inject(syncFrame(0x2d));
  for (unsigned i = 0; i < 140; ++i)
    WebControl::service();
  e.type = HallVelocityEventType::NoteOff;
  MidiOutput::handleVelocityEvent(e);
  assert(MidiOutput::status().active_notes == 0);
  inject(syncFrame(0x2c));
  writeObject("tuning", 3, true);
  assert(!batch && !transfer && applied == 2);
  inject({0xf0, 0x7d, 7, 2, 0, 0, 0, 1, 0xf7});
  assert(sessionToken == 1);
  LedDiagnostics::userBrightness=137;
  inject({0xf0, 0x7d, 7, 2, 0, 0, 0, 1, 0xf7});
  assert(sessionToken == 1);
  assert(LedDiagnostics::config().brightness==137);  // A lesson keeps the player's brightness.
  e.type = HallVelocityEventType::NoteOn;
  e.key_id = 132;
  MidiOutput::handleVelocityEvent(e);
  inject({0xf0, 0x7d, 10, 0, 0, 0, 2, 0xf7});
  assert(sessionToken == 1);
  inject({0xf0, 0x7d, 10, 0, 0, 0, 1, 0xf7});
  assert(!sessionToken);
  assert(MidiOutput::status().active_notes == 0);
  e.type = HallVelocityEventType::NoteOff;
  MidiOutput::handleVelocityEvent(e);
  Calibration::validKeys = 132;
  inject({0xf0, 0x7d, 7, 2, 0, 0, 0, 3, 0xf7});
  assert(sessionToken == 3);  // Only calibrated keys generate raw lesson events.
  inject({0xf0, 0x7d, 10, 0, 0, 0, 3, 0xf7});
  Calibration::validKeys = 0;
  inject({0xf0, 0x7d, 7, 2, 0, 0, 0, 4, 0xf7});
  assert(!sessionToken);
  Calibration::validKeys = 133;
  // Physical model preview validates a complete preset before mutating RAM.
  uint16_t model[MusicalSpi::kPhysicalParameters]; int32_t routes[MusicalSpi::kPhysicalParameters * 3];
  SynthOutput::modelState(model, routes);
  const uint16_t originalDecay = model[0];
  inject(syncFrame(0x34, {17, 3, 0, 0, 1, 0}));
  SynthOutput::modelState(model, routes); assert(model[0] == 128);
  inject(syncFrame(0x34, {17, 3, 0, 127, 127, 127}));
  SynthOutput::modelState(model, routes); assert(model[0] == 128);
  std::vector<uint8_t> preset(2 + MusicalSpi::kPhysicalParameters * 12, 0); preset[0] = 17; preset[1] = 7; preset.push_back(0);
  // Restore decay without switching on every processor before the rack tests.
  model[0] = originalDecay;
  for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters; ++i) encode(preset.data() + 2 + 3 * i, model[i], 3);
  for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters * 3; ++i) encode(preset.data() + 2 + MusicalSpi::kPhysicalParameters * 3 + 3 * i, 65536, 3);
  inject(syncFrame(0x34, preset));
  SynthOutput::modelState(model, routes); assert(model[0] == originalDecay && routes[1] == 0);
  encode(preset.data() + 2 + MusicalSpi::kPhysicalParameters * 3, 131073, 3); encode(preset.data() + 2, 1, 3);
  inject(syncFrame(0x34, preset));
  SynthOutput::modelState(model, routes); assert(model[0] == originalDecay);
  // FX preview is atomic and singleton order is validated before RAM changes.
  const auto synthReply=[](std::vector<uint8_t> p){MidiUSB.packets.clear();inject(syncFrame(0x34,p));for(unsigned i=0;i<16;++i)MidiTransport::service();return lastSysex();};
  auto originalFx=SynthOutput::fxState();
  // Eight order bytes; 64 values and 16 steps, sixteen bits each, packed into
  // seven-bit bytes (the first word's high bits first); 168 routes as 3-byte words.
  constexpr unsigned kRouteCount=SynthFx::kTargets*SynthFx::kSources;static_assert(kRouteCount==168);
  constexpr unsigned kValueCount=MusicalSpi::kFxRows*MusicalSpi::kFxParameters;static_assert(kValueCount==64);
  constexpr unsigned kWordCount=kValueCount+16,kWordsAt=10,kRoutesAt=kWordsAt+(16*kWordCount+6)/7,kRackBytes=kRoutesAt+kRouteCount*3;
  static_assert(kRoutesAt-kWordsAt==183);
  // With its nine-byte frame and the schema tag, a write is 707 bytes: inside the 750 that firmware 1.0.8 receives whole.
  static_assert(kRackBytes+1+9==707);
  std::vector<uint8_t> rack(kRackBytes,0);rack[0]=17;rack[1]=11;rack[2]=4;rack[3]=2;rack[4]=1;
  uint16_t rackWords[kWordCount];
  const auto packRack=[&]{uint32_t held=0;unsigned bits=0;uint8_t* out=rack.data()+kWordsAt;
    for(const uint16_t word:rackWords){held=(held<<16)|word;bits+=16;while(bits>=7){bits-=7;*out++=uint8_t((held>>bits)&127);}held&=(1u<<bits)-1;}
    if(bits)*out++=uint8_t((held<<(7-bits))&127);assert(out==rack.data()+kRoutesAt);};
  // Sets one rack value (row * 4 + column) or, past the values, one volume step.
  const auto value=[&](unsigned index,unsigned v){rackWords[index]=uint16_t(v);packRack();};
  for(unsigned i=0;i<kValueCount;++i)rackWords[i]=originalFx.values[i/4][i%4];
  for(unsigned i=0;i<16;++i)rackWords[kValueCount+i]=originalFx.steps[i];
  packRack();
  for(unsigned i=0;i<kRouteCount;++i)encode(rack.data()+kRoutesAt+i*3,65536,3);
  inject(syncFrame(0x34,rack));assert(MusicalSpi::fxOrder(SynthOutput::fxState())==MusicalSpi::fxOrder(originalFx));
  rack.push_back(SynthFx::kRoomSchema);
  value(7,32768); // Reverb width.
  inject(syncFrame(0x34,rack));assert(MusicalSpi::fxOrder(SynthOutput::fxState())==MusicalSpi::fxOrderBits(4,2,1));
  assert(SynthOutput::fxState().values[1][3]==32768);
  rack[3]=4;inject(syncFrame(0x34,rack));assert(MusicalSpi::fxOrder(SynthOutput::fxState())==MusicalSpi::fxOrderBits(4,2,1));
  // A packed run whose spare last bit is set is refused whole.
  rack[3]=2;value(0,originalFx.values[0][0]^1u);rack[kRoutesAt-1]|=1;inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[0][0]==originalFx.values[0][0]);
  // EQ and the bitcrusher are the seventh and eighth effects and the delay the
  // ninth; a tenth id, a Sync that is neither off nor on and a tilt polarity
  // outside its four choices are refused.
  value(0,originalFx.values[0][0]);rack[5]=SynthFx::kEq;rack[6]=SynthFx::kCrusher;inject(syncFrame(0x34,rack));
  assert(MusicalSpi::fxOrder(SynthOutput::fxState())==MusicalSpi::fxOrderBits(4,2,1,SynthFx::kEq,SynthFx::kCrusher));
  rack[6]=SynthFx::kEffects+1;inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().order[4]==SynthFx::kCrusher);
  rack[6]=SynthFx::kDelay;inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().order[4]==SynthFx::kDelay);
  {const unsigned sync=SynthFx::kDelayRow2*4+SynthFx::kDelaySync;
   value(sync,1);inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[SynthFx::kDelayRow2][SynthFx::kDelaySync]==1);
   value(sync,2);inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[SynthFx::kDelayRow2][SynthFx::kDelaySync]==1);
   value(sync,0);inject(syncFrame(0x34,rack));assert(!SynthOutput::fxState().values[SynthFx::kDelayRow2][SynthFx::kDelaySync]);}
  rack[6]=0;value(SynthFx::kShared*4+SynthFx::kTiltX,4);rack[5]=0;inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().order[3]==SynthFx::kEq);
  value(SynthFx::kShared*4+SynthFx::kTiltX,SynthFx::kTiltEitherWay);inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[SynthFx::kShared][SynthFx::kTiltX]==SynthFx::kTiltEitherWay&&SynthOutput::fxState().order[3]==0);
  // Input gain takes a route (the seventeenth target), and the output gain is a plain value.
  encode(rack.data()+kRoutesAt+(16*SynthFx::kSources+3)*3,65536+20000,3);value(SynthFx::kOutputRow*4+SynthFx::kOutputGain,30000);inject(syncFrame(0x34,rack));
  assert(SynthOutput::fxState().routes[SynthFx::target(SynthFx::kShared*4+SynthFx::kInputGain)][3]==20000&&SynthOutput::fxState().values[SynthFx::kOutputRow][SynthFx::kOutputGain]==30000);
  // Mod Spring is the sixth source; bypass is one bit per effect, and a ninth
  // bit, a fourth spring input and a fourth direction are refused.
  const unsigned kBypassAt=SynthFx::kEqRow4*4+SynthFx::kBypass,kInputAt=SynthFx::kSpringRow*4+SynthFx::kSpringInput,kDirectionAt=SynthFx::kEqRow4*4+SynthFx::kSpringDirection;
  encode(rack.data()+kRoutesAt+(11*SynthFx::kSources+SynthFx::kSpringSource)*3,65536-12345,3);value(kBypassAt,0x8a);value(kInputAt,ModSpring::Shake);value(kDirectionAt,ModSpring::Negative);inject(syncFrame(0x34,rack));
  assert(SynthOutput::fxState().routes[11][SynthFx::kSpringSource]==-12345&&SynthOutput::fxState().values[SynthFx::kEqRow4][SynthFx::kBypass]==0x8a&&SynthOutput::springInput()==ModSpring::Shake);
  // LFO 2 is the seventh source.
  encode(rack.data()+kRoutesAt+(11*SynthFx::kSources+SynthFx::kLfo2Source)*3,65536+2222,3);
  // The candidate and response share scratch storage. Both replies carry
  // the complete accepted rack, including its last modulation source.
  const auto written=synthReply(rack);
  const auto readBack=synthReply({17,10});
  assert(written==readBack&&written.size()==8+1+(rack.size()-3)+1);
  assert(written[5]==0x37&&written[8]==SynthFx::kRoomSchema);
  assert(std::equal(rack.begin()+2,rack.end()-1,written.begin()+9));
  assert(SynthOutput::fxState().routes[11][SynthFx::kLfo2Source]==2222);
  value(kBypassAt,1u<<SynthFx::kEffects);inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[SynthFx::kEqRow4][SynthFx::kBypass]==0x8a);
  value(kBypassAt,0);value(kInputAt,3);inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[SynthFx::kEqRow4][SynthFx::kBypass]==0x8a);
  value(kInputAt,0);value(kDirectionAt,3);inject(syncFrame(0x34,rack));assert(SynthOutput::fxState().values[SynthFx::kEqRow4][SynthFx::kBypass]==0x8a);
  assert(SynthOutput::applyFx(originalFx));
  // Exercise complete USB framing, including the FX room revision.
  for(unsigned operation : {0u,8u,10u,12u,16u,20u,52u,56u}) {
    while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();MidiUSB.packets.clear();
    inject(syncFrame(0x34,{17,uint8_t(operation)}));
    while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();
    std::vector<uint8_t> reply;
    for(auto packet:MidiUSB.packets){unsigned n=(packet.header&15)==4?3:(packet.header&15)-4;uint8_t bytes[]={packet.byte1,packet.byte2,packet.byte3};reply.insert(reply.end(),bytes,bytes+n);}
    const unsigned payloadBytes=operation==52?25:operation==56?5:operation==0?403:operation==8?18:operation==10?696:operation==16?1+3*(MusicalSpi::kModSettings+MusicalSpi::kModRoutes):operation==20?27:210;
    assert(reply.size()==payloadBytes+9 && reply[8]==(operation==10?SynthFx::kRoomSchema:17) && reply.back()==0xf7);
  }
  // Envelope/LFO settings use their own bounded reply and preserve signed depths.
  inject(syncFrame(0x34,{17,18,9,4,0,0})); // 65536 is rejected, not truncated.
  uint16_t modSettings[MusicalSpi::kModSettings];int32_t modDepths[MusicalSpi::kModRoutes];SynthOutput::modulationState(modSettings,modDepths);
  assert(modSettings[9]==0);
  std::vector<uint8_t> setting={17,18,9};std::vector<uint8_t> encoded(3);encode(encoded.data(),65535,3);setting.insert(setting.end(),encoded.begin(),encoded.end());inject(syncFrame(0x34,setting));
  // A connection's range: Physical's words take one above the depth, and the
  // settings past 127 (LFO 2's depths and the ranges) need a two-byte id.
  {const auto send=[&](std::vector<uint8_t> head,uint32_t value){const unsigned at=head.size();head.resize(at+3);encode(head.data()+at,value,3);inject(syncFrame(0x34,head));};
   const int32_t both=Modulation::depthWord(12000,Modulation::Bipolar);int32_t rows[99];uint16_t knobs[33];
   send({17,4,5,0},uint32_t(both+65536));SynthOutput::modelState(knobs,rows);assert(rows[15]==both);
   send({17,4,5,0},3u*(1u<<18)+65536);SynthOutput::modelState(knobs,rows);assert(rows[15]==both);
   int32_t tilts[66];SynthOutput::tiltState(tilts);const int32_t tilt=tilts[10];
   send({17,14,5,0},uint32_t(both+65536));SynthOutput::tiltState(tilts);assert(tilts[10]==tilt);
   send({17,19,5,1},uint32_t(Modulation::depthWord(-9000,Modulation::Unipolar)+65536));
   uint16_t words[MusicalSpi::kModSettings];int32_t moves[MusicalSpi::kModRoutes];
   const unsigned depth=PhysicalPitch::secondRouteWord(30,1),range=PhysicalPitch::kRanges+PhysicalPitch::secondRangeIndex(30,1)/8;
   send({17,18,uint8_t(depth>>7),uint8_t(depth&127)},40000);send({17,18,uint8_t(range>>7),uint8_t(range&127)},2u<<10);
   SynthOutput::modulationState(words,moves);assert(moves[11]==Modulation::depthWord(-9000,Modulation::Unipolar)&&depth==141&&words[depth]==40000&&words[range]==2u<<10);
   send({17,18,uint8_t(range>>7),uint8_t(range&127)},3u);SynthOutput::modulationState(words,moves);assert(words[range]==2u<<10);
   send({17,18,uint8_t(depth>>7),uint8_t(depth&127)},32768);send({17,18,uint8_t(range>>7),uint8_t(range&127)},0);
   send({17,4,5,0},65536);send({17,19,5,1},65536);}
  SynthOutput::modulationState(modSettings,modDepths);assert(modSettings[9]==65535);
  inject(syncFrame(0x34,{17,19,5,1,0,0,0}));SynthOutput::modulationState(modSettings,modDepths);assert(modDepths[11]==-65536);
  inject(syncFrame(0x34,{17,19,8,0,0,0,0}));SynthOutput::modulationState(modSettings,modDepths);assert(modDepths[16]==0);
  modSettings[9]=0;modDepths[11]=0;assert(SynthOutput::applyModulation(modSettings,modDepths));
  for(unsigned id : {0u,1u,5u,7u})assert(SynthOutput::setModRoute(id,0,1000));
  assert(SynthOutput::modulationRouteCount(0)==4&&SynthOutput::setModRoute(14,0,1000));
  assert(SynthOutput::setModRoute(7,0,2000));assert(SynthOutput::setModRoute(5,0,0));assert(SynthOutput::setModRoute(14,0,-1000));
  SynthOutput::modulationState(modSettings,modDepths);modDepths[10]=1000;assert(SynthOutput::applyModulation(modSettings,modDepths));
  modDepths[28]=0;assert(SynthOutput::applyModulation(modSettings,modDepths));
  SynthOutput::modulationState(modSettings,modDepths);assert(modDepths[10]==1000&&modDepths[28]==0&&SynthOutput::modulationRouteCount(0)==4);
  for(auto& depth:modDepths)depth=0;assert(SynthOutput::applyModulation(modSettings,modDepths));
  // Bounded sample staging validates offsets, signed PCM and CRC before commit.
  int16_t pcm[3]={12000,-15000,0};uint32_t crc=SampleProtocol::checksum(pcm,3);
  std::vector<uint8_t> sampleStart(10);sampleStart[0]=17;sampleStart[1]=21;encode(sampleStart.data()+2,3,3);encode(sampleStart.data()+5,crc,5);inject(syncFrame(0x34,sampleStart));assert(SynthOutput::sampleState().uploading);
  std::vector<uint8_t> chunk(15);chunk[0]=17;chunk[1]=22;chunk[5]=3;for(unsigned i=0;i<3;++i)encode(chunk.data()+6+3*i,uint16_t(int32_t(pcm[i])+32768),3);inject(syncFrame(0x34,chunk));inject(syncFrame(0x34,{17,23}));assert(!SynthOutput::sampleState().uploading&&SynthOutput::sampleState().length==3&&SynthOutput::sampleState().crc==crc);
  assert(SynthOutput::sampleState().ready); // Reconnection can read committed PCM while stopped.
  int16_t readback[3];assert(SynthOutput::sampleRead(0,readback,3));for(unsigned i=0;i<3;++i)assert(readback[i]==pcm[i]);assert(!SynthOutput::sampleRead(2,readback,3));
  { // Packed binary PCM retains signs; malformed masks and cancelled imports
    // cannot publish or replace the previous committed recording.
    int16_t values[128];for(unsigned i=0;i<128;++i)values[i]=int16_t(i*997-32000);
    assert(SynthOutput::sampleBegin(128,SampleProtocol::checksum(values,128)));
    uint8_t raw[256],packed[293];memcpy(raw,values,sizeof(raw));const auto size=pack(raw,sizeof(raw),packed);
    std::vector<uint8_t> message(10+size);message[0]=17;message[1]=22;message[2]=16;encode(message.data()+8,sizeof(raw),2);memcpy(message.data()+10,packed,size);
    auto bad=message;bad.back()=0;bad[10+8*(256/7)]=127;const auto before=errors;inject(syncFrame(0x34,bad));assert(errors==before+1&&SynthOutput::sampleState().uploading);
    inject(syncFrame(0x34,message));assert(SynthOutput::sampleState().uploading);inject(syncFrame(0x34,{17,23}));assert(!SynthOutput::sampleState().uploading);
    int16_t first[64];assert(SynthOutput::sampleRead(0,first,64)&&!memcmp(first,values,sizeof(first)));
    const auto committed=SynthOutput::sampleState();assert(SynthOutput::sampleBegin(3,0));assert(SynthOutput::sampleWrite(0,pcm,3));assert(!SynthOutput::sampleCommit());
    inject(syncFrame(0x34,{17,81}));assert(!SynthOutput::sampleState().uploading&&SynthOutput::sampleState().crc==committed.crc);
    assert(SynthOutput::sampleRead(0,first,64)&&!memcmp(first,values,sizeof(first)));
    assert(SynthOutput::sampleBegin(3,crc)&&SynthOutput::sampleWrite(0,pcm,3)&&SynthOutput::sampleCommit());
  }
  inject(syncFrame(0x34,{17,24,1,2,0,0,3,127,127}));assert(SynthOutput::sampleState().enabled&&SynthOutput::sampleState().gain==32768);
  inject(syncFrame(0x34,{17,24,0,2,0,0,3,127,127}));assert(!SynthOutput::sampleState().enabled);
  {const auto before=errors;inject(syncFrame(0x34,{17,24,0,2,0,0,3,127,127,1}));assert(errors==before+1);} // Obsolete payload rejected.
  int16_t loopPcm[200]={};assert(SynthOutput::sampleBegin(200,SampleProtocol::checksum(loopPcm,200)));assert(SynthOutput::loadProgress()==0);
  for(unsigned at=0;at<200;at+=64)assert(SynthOutput::sampleWrite(at,loopPcm+at,std::min(64u,200-at)));assert(SynthOutput::sampleCommit());
  std::vector<uint8_t> loopRequest(12);loopRequest[0]=17;loopRequest[1]=27;loopRequest[2]=1;encode(loopRequest.data()+6,200,3);encode(loopRequest.data()+9,40,3);inject(syncFrame(0x34,loopRequest));assert(SynthOutput::sampleState().loop.mode==1&&SynthOutput::sampleState().loop.crossfade==40);
  encode(loopRequest.data()+9,101,3);inject(syncFrame(0x34,loopRequest));assert(SynthOutput::sampleState().loop.crossfade==40);
  inject(syncFrame(0x34,{17,27,0,0,0,0,0,0,0,0,0,0}));assert(!SynthOutput::sampleState().loop.mode);
  // Controller routes validate atomically and survive explicit startup recall.
  inject(syncFrame(0x34,{17,52,0,2,0,0,0,0,0,31,127}));assert(PerformanceControls::state().config.pedal==PerformanceControls::Off&&!DeviceMenu::playMode()); // Device settings are read-only through the web protocol.
  assert(PerformanceControls::configure({PerformanceControls::Expression,false,0,4095}));
  assert(SynthOutput::setControllerRoute(22,1,24000));assert(!SynthOutput::setControllerRoute(21,1,24000));
  int32_t savedControllers[66];SynthOutput::controllerState(savedControllers);assert(savedControllers[45]==24000);
  // Explicit startup commit recalls active PCM; dormant samples are discarded.
  assert(SynthOutput::sampleConfigure(true,32768,65535));assert(SynthOutput::setParameter(21,0));
  const auto savedVelocity=ThresholdStrike::config();
  uint16_t savedValues[33];int32_t savedRoutes[99];SynthOutput::modelState(savedValues,savedRoutes);
  inject(syncFrame(0x34,{17,28}));assert(LittleFS.exists("/synth-startup.bin"));
  assert(SynthOutput::setControllerRoute(22,1,0));assert(SynthOutput::setParameter(0,123));assert(SynthOutput::sampleBegin(0,0));assert(SynthOutput::sampleCommit());
  // The player tunes after saving the sound: the sound brings its engine, not its old calibration.
  ThresholdStrike::current.high_travel16=40001;ThresholdStrike::current.pressure_start_travel16=56789;
  ThresholdStrike::Config recalledVelocity{};assert(SynthOutput::loadStartup(recalledVelocity));
  assert(recalledVelocity.high_travel16==40001&&recalledVelocity.pressure_start_travel16==56789);
  int32_t restoredControllers[66];SynthOutput::controllerState(restoredControllers);assert(!memcmp(restoredControllers,savedControllers,sizeof(savedControllers)));
  uint16_t recalledValues[33];int32_t recalledRoutes[99];SynthOutput::modelState(recalledValues,recalledRoutes);
  assert(!memcmp(savedValues,recalledValues,sizeof(savedValues))&&!memcmp(savedRoutes,recalledRoutes,sizeof(savedRoutes)));
  assert(recalledVelocity.engine.kind==savedVelocity.engine.kind && SynthOutput::sampleState().length==200);
  int16_t recalledPcm[64];assert(SynthOutput::sampleRead(0,recalledPcm,64));for(auto v:recalledPcm)assert(v==0);
  LittleFS.files["/synth-startup.bin"].back()^=1;assert(!SynthOutput::loadStartup(recalledVelocity));SynthOutput::controllerState(restoredControllers);assert(!memcmp(restoredControllers,savedControllers,sizeof(savedControllers)));
  // Current presets own velocity kind; obsolete wire versions are rejected.

  ThresholdStrike::current.engine.window = 4;
  ThresholdStrike::current.engine.fixed_velocity = 91;
  const auto thresholdConfig = ThresholdStrike::config();
  inject(syncFrame(0x34, {17,9,4}));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed);
  assert(ThresholdStrike::config().pressure_mode == HallPressureMode::FullRange);
  assert(ThresholdStrike::config().engine.window == 4 && ThresholdStrike::config().engine.fixed_velocity == 91);
  assert(ThresholdStrike::config().low_travel16 == 1250);
  assert(ThresholdStrike::config().high_travel16 == 1758);
  assert(ThresholdStrike::config().release_travel16 == 744);
  ThresholdStrike::current.high_travel16 = 2000;
  inject(syncFrame(0x34, {17,9,5}));
  inject(syncFrame(0x34, {8,9,0}));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed);
  assert(ThresholdStrike::config().pressure_mode == HallPressureMode::FullRange);
  encode(preset.data() + 2 + MusicalSpi::kPhysicalParameters * 3, 65536, 3);
  encode(preset.data() + 2, originalDecay, 3);
  preset.back()=4; inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed);
  assert(ThresholdStrike::config().pressure_mode == HallPressureMode::FullRange);
  // A sound naming a detector that is no longer offered (Expressive) gets Threshold Strike and its thresholds.
  preset[0] = 17; preset.back()=1;
  inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  assert(ThresholdStrike::config().low_travel16 == thresholdConfig.low_travel16);
  assert(ThresholdStrike::config().high_travel16 == thresholdConfig.high_travel16);
  assert(ThresholdStrike::config().release_travel16 == thresholdConfig.release_travel16);
  // The separate preset-velocity command names the sound's engine too.
  inject(syncFrame(0x34,{17,45,4}));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed);
  // With one engine chosen for every sound, a sound still names its own, which
  // the status reports and a save keeps; it plays once each sound chooses again.
  ThresholdStrike::choosePlayerEngine(uint8_t(VelocityEngine::Fixed));
  inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed);
  assert(ThresholdStrike::engineChoice().sound == VelocityEngine::Threshold && ThresholdStrike::soundConfig().engine.kind == VelocityEngine::Threshold);
  // The synth status's last byte is the sound's engine; a refusal is a NACK (type 7).
  {const auto r=synthReply({17,9,0});assert(r[5]==0x35&&r[r.size()-2]==uint8_t(VelocityEngine::Threshold));}
  // Changing its engine with keys held changes nothing that plays, so it is not refused.
  e.type = HallVelocityEventType::NoteOn; MidiOutput::handleVelocityEvent(e);
  {const auto r=synthReply({17,9,4});assert(r[5]==0x35&&r[r.size()-2]==uint8_t(VelocityEngine::Fixed));}
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && ThresholdStrike::engineChoice().sound == VelocityEngine::Fixed);
  e.type = HallVelocityEventType::NoteOff; MidiOutput::handleVelocityEvent(e);
  inject(syncFrame(0x34,{17,9,0}));
  ThresholdStrike::choosePlayerEngine(ThresholdStrike::kEachSound);
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  // A malformed synth or detector must not partly restore a preset.
  preset.back() = 5; encode(preset.data()+2,7,3);
  inject(syncFrame(0x34,preset));
  SynthOutput::modelState(model,routes); assert(model[0] == originalDecay);
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  preset.back() = 2; encode(preset.data()+2+MusicalSpi::kPhysicalParameters*3,131073,3);
  inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  encode(preset.data()+2+MusicalSpi::kPhysicalParameters*3,65536,3);
  // With keys held, a sound whose engine would change what plays is refused whole.
  e.type = HallVelocityEventType::NoteOn; MidiOutput::handleVelocityEvent(e);
  preset.back() = 4; inject(syncFrame(0x34,{17,9,2})); inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  SynthOutput::modelState(model,routes); assert(model[0] == originalDecay);
  e.type = HallVelocityEventType::NoteOff; MidiOutput::handleVelocityEvent(e);
  preset.back() = 2; inject(syncFrame(0x34,preset));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold);
  assert(ThresholdStrike::config().pressure_mode == HallPressureMode::Damper);
  // Peak Gesture (3) is not offered either.
  inject(syncFrame(0x34,{17,9,3}));
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold && ThresholdStrike::config().pressure_mode == HallPressureMode::Damper);
  inject(syncFrame(0x34,{17,9,0}));
  assert(ThresholdStrike::config().pressure_mode == HallPressureMode::Damper);
  assert(ThresholdStrike::config().low_travel16 == thresholdConfig.low_travel16);
  assert(ThresholdStrike::config().high_travel16 == thresholdConfig.high_travel16);
  assert(ThresholdStrike::config().release_travel16 == thresholdConfig.release_travel16);
  inject(syncFrame(0x34,{17,9,4}));
  assert(ThresholdStrike::config().high_travel16 == 2000);
  inject(syncFrame(0x34,{17,9,0}));
  assert(ThresholdStrike::config().engine.window == 4 && ThresholdStrike::config().engine.fixed_velocity == 91);
  inject(syncFrame(0x30, {0}));
  assert(!sessionToken);
  // Engine staging is the wavetable's: Physical (2) and the retired Juno (4)
  // and DX7 (5) refuse it, and an incomplete load leaves RAM unchanged.
  for(uint8_t engine:{2,4,5}){inject(syncFrame(0x34,{17,30,engine}));assert(!SynthOutput::advancedBusy());assert(!SynthOutput::advancedBegin(engine));}
  inject(syncFrame(0x34,{17,30,uint8_t(WavetableSynth::kEngine)}));assert(SynthOutput::advancedBusy());
  inject(syncFrame(0x34,{17,32}));assert(SynthOutput::engineState()==2&&!SynthOutput::advancedBusy());
  assert(!SynthOutput::advancedEdit(0,0)&&!SynthOutput::advancedRoute(0,0,0));
  { // The wavetable shares this transport with its own layout; edits name their engine.
    using namespace WavetableSynth;auto table=initial();table.parameters[Cutoff]=777;
    inject(syncFrame(0x34,{17,30,uint8_t(kEngine)}));
    for(unsigned at=0;at<kLegacyWords;at+=64){const unsigned count=std::min(64u,kLegacyWords-at);std::vector<uint8_t> data(6+count*3);data[0]=17;data[1]=31;encode(data.data()+2,at,3);data[5]=count;for(unsigned i=0;i<count;++i)encode(data.data()+6+3*i,word(table,at+i),3);inject(syncFrame(0x34,data));}
    inject(syncFrame(0x34,{17,32}));assert(SynthOutput::engineState()==kEngine&&SynthOutput::engineWord(Cutoff)==777);
    std::vector<uint8_t> edit(9);edit[0]=17;edit[1]=34;encode(edit.data()+2,Brightness,3);encode(edit.data()+5,1234,3);edit[8]=kEngine;inject(syncFrame(0x34,edit));assert(SynthOutput::engineWord(Brightness)==1234);
    encode(edit.data()+5,4321,3);edit[8]=5;inject(syncFrame(0x34,edit));assert(SynthOutput::engineWord(Brightness)==1234); // Wrong engine is refused.
    std::vector<uint8_t> route(12);route[0]=17;route[1]=35;encode(route.data()+2,4,3);encode(route.data()+5,routeKey(Pressure,Cutoff),3);encode(route.data()+8,65536+20000,3);route[11]=kEngine;inject(syncFrame(0x34,route));
    assert(SynthOutput::engineWord(kEdits+8)==routeKey(Pressure,Cutoff)&&SynthOutput::engineWord(kEdits+9)==65536+20000);
    { // Wavetable rack and patch changes must fit the DSP estimate.
      const auto originalRack=SynthOutput::fxState();SynthOutput::takeBudgetRejection();
      edit[8]=kEngine;encode(edit.data()+2,Unison,3);encode(edit.data()+5,optionValue(Unison,6),3);inject(syncFrame(0x34,edit));
      encode(edit.data()+2,WarpMode,3);encode(edit.data()+5,optionValue(WarpMode,WarpBendUp),3);inject(syncFrame(0x34,edit));
      assert(SynthOutput::engineWord(WarpMode)==optionValue(WarpMode,WarpBendUp));
      // Six effects exceed the budget; one fits until a four-mode stereo body.
      auto full=originalRack;for(auto& row:full.routes)for(auto& v:row)v=0;for(unsigned i=0;i<6;++i)full.order[i]=uint8_t(i+1);
      assert(!SynthOutput::applyFx(full)&&SynthOutput::takeBudgetRejection()&&!SynthOutput::takeBudgetRejection());
      auto light=full;const uint8_t one[6]={1,0,0,0,0,0};std::copy(one,one+6,light.order);assert(SynthOutput::applyFx(light));
      // With the rack in place, a patch edit that pushes it over is refused.
      assert(!SynthOutput::advancedEdit(Resonator,optionValue(Resonator,ResonatorCustom))&&SynthOutput::takeBudgetRejection());
      const auto before=errors;encode(edit.data()+2,Resonator,3);encode(edit.data()+5,optionValue(Resonator,ResonatorCustom),3);inject(syncFrame(0x34,edit));
      assert(errors==before+1&&SynthOutput::engineWord(Resonator)==0&&!SynthOutput::takeBudgetRejection()); // Answered with the budget code.
      assert(SynthOutput::applyFx(originalRack));
    }
    inject(syncFrame(0x34,{17,1,8}));assert(!SynthOutput::pending());
    inject(syncFrame(0x34,{17,1,uint8_t(kEngine)}));assert(SynthOutput::pending()&&SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Wavetable);SynthOutput::stop();assert(!SynthOutput::pending());
  }
  // USB backpressure retains messages, rather than losing notes or acknowledgements.
  MidiTransport::service();
  while (MidiTransport::available() < MidiTransport::kCapacity)
    MidiTransport::service();
  MidiUSB.writable = false;
  auto count = MidiUSB.packets.size();
  MidiTransport::note(0x90, 60, 90);
  MidiTransport::service();
  assert(MidiUSB.packets.size() == count);
  MidiUSB.writable = true;
  MidiTransport::service();
  assert(MidiUSB.packets.size() == count + 1);
  // A large reply occupies the bulk queue even with ample total MIDI space.
  // Keep the next request unread until its reply can be retained as well.
  while (MidiTransport::available() < MidiTransport::kCapacity)
    MidiTransport::service();
  MidiUSB.writable = false;
  uint8_t largeReply[416] = {0xf0};
  largeReply[415] = 0xf7;
  assert(MidiTransport::sysex(largeReply, sizeof(largeReply)));
  const auto rejectedBefore = MidiTransport::rejected();
  inject(syncFrame(0x34, {17, 0}));
  assert(!MidiUSB.incoming.empty());
  assert(MidiTransport::rejected() == rejectedBefore);
  MidiUSB.writable = true;
  for (unsigned i = 0; i < 100; ++i) {
    MidiTransport::service();
    WebControl::service();
  }
  assert(MidiUSB.incoming.empty());
  assert(MidiTransport::rejected() == rejectedBefore);
  assert(MidiTransport::available() == MidiTransport::kCapacity);
  inject(syncFrame(0x2c));
  fake_millis += 15001;
  WebControl::service();
  assert(!batch);
  // Durable HGB uses the same web transfer framing; export is byte-for-byte.
  MidiOutput::panic();SynthOutput::stop();
  std::ifstream bundleFile("tests/fixtures/rescue.hgb",std::ios::binary);
  std::vector<uint8_t> bundleBytes{std::istreambuf_iterator<char>(bundleFile),{}};
  writeBody(bundleBytes,12);assert(!transfer&&ContentLibrary::count(3)==1&&!ContentLibrary::readOnly(0));
  auto savedFiles=LittleFS.files;writeBody(bundleBytes,12,true);assert(!transfer&&LittleFS.files["/geometry-00.hgb"]==savedFiles["/geometry-00.hgb"]);
  inject(syncFrame(0x22,{12,0,0,0}));
  for(unsigned i=0;i<100&&reading.phase==1;++i)WebControl::service();assert(reading.phase==2);
  inject(syncFrame(6,{0x23,0,0,0,0,0}));assert(reading.phase==3);
  while(reading.phase==3){std::vector<uint8_t> ackData(6);ackData[0]=0x25;encode(ackData.data()+2,reading.chunk,3);inject(syncFrame(6,ackData));}
  assert(reading.phase==4);std::vector<uint8_t> endAck(6);endAck[0]=0x26;encode(endAck.data()+2,reading.chunk,3);inject(syncFrame(6,endAck));assert(!reading.phase);
  WebControl::begin();for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::contentCount(1)==11&&WebControl::contentCount(3)==18);
  assert(WebControl::selectContent(1,3));for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::adjustContentScale(1,false));assert(!WebControl::adjustContentScale(1,false));for(unsigned i=0;i<150;++i)WebControl::service();assert(WebControl::contentKeyDegree()==1);
  assert(!WebControl::contentScaleLock());assert(WebControl::toggleContentScaleLock());assert(WebControl::contentScaleLock());
  for(unsigned i=0;i<20;++i)WebControl::service();assert(WebControl::toggleContentScaleLock());assert(!WebControl::contentScaleLock());
  for(unsigned i=0;i<150;++i)WebControl::service();assert(!active.scaleLock());
  assert(WebControl::adjustContentScale(1,true));for(unsigned i=0;i<150;++i)WebControl::service();assert(WebControl::contentScaleLock());
  { // Transpose: a step at a time, both ways, held at its ends.
    const auto step=[](int by){assert(WebControl::adjustContentTranspose(by));for(unsigned i=0;i<150;++i)WebControl::service();};
    unsigned key=0;while(key<133&&!resolved[key].count)++key;assert(key<133);
    step(1);assert(WebControl::contentTranspose()==1);step(-1);step(-1);assert(WebControl::contentTranspose()==-1);
    const int most=WebControl::contentMaxTranspose();assert(most==std::max(127,5*int(active.divisions())));
    for(unsigned i=0;i<140;++i)step(-(most/127));step(-most);assert(WebControl::contentTranspose()==-most&&UserSettings::get().transpose==-most);
    step(most);step(3);assert(WebControl::contentTranspose()==3&&UserSettings::get().transpose==3);
    // An octave at once, from the stick: what is playing, an idea included, goes on.
    SketchbookFake::playing=5;step(-12);assert(WebControl::contentTranspose()==-9&&SketchbookFake::playing==5);step(12);SketchbookFake::playing=0;assert(WebControl::contentDivisions()==active.divisions());
    assert(WebControl::adjustContentTranspose(1)&&!WebControl::adjustContentTranspose(1));for(unsigned i=0;i<150;++i)WebControl::service();step(-1);
  }
  assert(WebControl::saveSettings());for(unsigned i=0;i<10;++i)WebControl::service();
  LedDiagnostics::userBrightness=137;
  const auto oldMode=WebControl::contentColorMode();
  assert(WebControl::adjustContentColorMode(1));assert(!WebControl::adjustContentColorMode(1));for(unsigned i=0;i<150;++i)WebControl::service();assert(WebControl::contentColorMode()==(oldMode+1)%8&&LedDiagnostics::config().brightness==137);
  assert(WebControl::selectContent(1,3));for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::contentColorMode()==(oldMode+1)%8&&LedDiagnostics::config().brightness==137);
  assert(WebControl::saveSettings());for(unsigned i=0;i<10;++i)WebControl::service();
  auto selectedLayout=std::vector<uint8_t>(active.layoutId(),active.layoutId()+16);
  UserSettings::begin();WebControl::begin();for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::contentTranspose()==3);assert(!memcmp(active.layoutId(),selectedLayout.data(),16));assert(WebControl::contentKeyDegree()==1&&WebControl::contentScaleLock()&&WebControl::contentColorMode()==(oldMode+1)%8);
  { // Restore defaults: content, colours and preferences as on a new board, live and stored; the sound and volume stay.
    const auto settle=[]{for(unsigned i=0;i<900;++i)WebControl::service();};
    const auto files=LittleFS.files;const auto beforeSound=UserSettings::get().sound;
    UserSettings::set(&UserSettings::Values::noteDisplay,3);UserSettings::rememberLevels(ListeningLevels::pack(3,9));
    assert(active.transpose()==3&&active.scaleLock()&&active.keyDegree()==1&&active.colorMode()==(oldMode+1)%8);
    assert(WebControl::restoreDefaults()&&!WebControl::restoreDefaults());settle();
    assert(!strcmp(WebControl::contentOperationStatus(),"Defaults restored")&&!restoringDefaults&&!UserSettings::pending());
    const auto check=[&]{const auto& v=UserSettings::get();
      assert(!active.transpose()&&!active.scaleLock()&&v.noteDisplay==1&&!v.transpose&&!v.geometry.lock);
      assert(v.levels==ListeningLevels::pack(3,9)&&!memcmp(&v.sound,&beforeSound,sizeof(v.sound)));};
    check();const unsigned freshColor=active.colorMode(),freshKey=active.keyDegree();std::vector<uint8_t> freshLayout(active.layoutId(),active.layoutId()+16);
    UserSettings::begin();WebControl::begin();settle();check();assert(active.colorMode()==freshColor&&active.keyDegree()==freshKey);
    // The same as a board with no settings stored.
    LittleFS.files.erase("/user-settings.bin");LittleFS.files.erase("/geometry-selection.bin");UserSettings::begin();WebControl::begin();settle();
    assert(active.colorMode()==freshColor&&active.keyDegree()==freshKey&&!memcmp(active.layoutId(),freshLayout.data(),16));
    LittleFS.files=files;UserSettings::begin();WebControl::begin();settle();assert(WebControl::contentTranspose()==3);
  }
  { // Ratios are the tuning's. The player's choice for it lasts through other
    // layouts and a restart, until Sync saves the tuning again.
    const auto settle=[]{for(unsigned i=0;i<500;++i)WebControl::service();};
    const uint8_t field[]={0x2d,10,0,JiRatios::kTable,2,'B','P',3,1,5,0,3,0};
    auto with=bundleBytes;unsigned at=12+20;at+=1+with[at];at+=1+with[at];
    const unsigned length=with[at]|with[at+1]<<8;with[at]=uint8_t(length+sizeof(field));with[at+1]=uint8_t((length+sizeof(field))>>8);
    with.insert(with.begin()+at+4+length,field,field+sizeof(field));
    const uint32_t sum=AudioUpdateProtocol::crc32(with.data()+12,with.size()-12);for(unsigned i=0;i<4;++i)with[8+i]=uint8_t(sum>>(8*i));
    writeBody(with,12);assert(!transfer&&WebControl::selectContent(2,0));settle();
    assert(DynamicTuning::ratios()==JiRatios::kTable&&!strcmp(DynamicTuning::ratioName(DynamicTuning::ratios()),"BP"));
    assert(!WebControl::chooseRatios(JiRatios::kTable+1)&&WebControl::chooseRatios(7)&&DynamicTuning::ratios()==7);
    assert(WebControl::selectContent(1,2));settle();assert(DynamicTuning::ratios()==7);
    DynamicTuning::tuning(nullptr,0);WebControl::begin();settle();assert(DynamicTuning::ratios()==7);
    writeBody(with,12);assert(!UserSettings::ratioChoice(active.tuningId()));
    WebControl::begin();settle();assert(DynamicTuning::ratios()==JiRatios::kTable);
    writeBody(bundleBytes,12);WebControl::begin();settle();assert(DynamicTuning::ratios()==5);
    assert(WebControl::selectContent(1,3));settle();
    // The tunings chosen for longest ago give way; taking one out closes the list.
    uint8_t id[16]={};for(unsigned i=1;i<=15;++i){id[0]=uint8_t(i);UserSettings::rememberRatios(id,7);}
    id[0]=1;assert(!UserSettings::ratioChoice(id));id[0]=2;assert(UserSettings::ratioChoice(id)==7);
    id[0]=9;UserSettings::rememberRatios(id,0);assert(!UserSettings::ratioChoice(id));
    for(unsigned i=2;i<=15;++i){id[0]=uint8_t(i);assert(UserSettings::ratioChoice(id)==(i==9?0:7));UserSettings::rememberRatios(id,0);}
  }
  // Browse jobs perform no reads/resolution while paused and publish only a
  // complete map. Cancelling partial resolution restores shared scratch data.
  const auto previewFiles=LittleFS.files;const auto previewApplied=applied;
  assert(WebControl::previewContent(1,WebControl::currentContentIndex(1))&&!browsingPreview&&applied==previewApplied);
  WebControl::pauseContentPreview(true);assert(WebControl::previewContent(1,4));assert(!strstr(WebControl::contentOperationStatus(),"Loading preview")&&WebControl::contentLoadProgress()==-1);
  for(unsigned i=0;i<100;++i)WebControl::service();assert(contentRequest&&!contentLoading&&!resolving&&applied==previewApplied);
  WebControl::pauseContentPreview(false);assert(WebControl::contentLoadProgress()==0);
  for(unsigned i=0;i<500&&!resolving;++i)WebControl::service();assert(resolving&&nextKey==0);
  for(unsigned i=0;i<12;++i)WebControl::service();assert(resolving&&nextKey==12&&applied==previewApplied);
  WebControl::pauseContentPreview(true);for(unsigned i=0;i<100;++i)WebControl::service();assert(nextKey==12);
  WebControl::cancelContentPreview();assert(!resolving&&!contentLoading&&!contentRequest&&!browsingPreview);
  for(unsigned i=0;i<133;++i){const auto& expected=MidiOutput::currentMap()[i];assert(resolved[i].count==expected.count&&resolved[i].tones[0].pitch==expected.tones[0].pitch&&colors[i].hue==expected.color.hue);}
  assert(!memcmp(active.layoutId(),selectedLayout.data(),16)&&WebControl::restoreContent());
  WebControl::pauseContentPreview(false);assert(WebControl::previewContent(1,4));
  for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(1)==3&&memcmp(active.layoutId(),selectedLayout.data(),16)&&applied==previewApplied+1&&!browsingPreview&&LedDiagnostics::config().brightness==137);
  assert(WebControl::previewContentIndex(1)==4);
  assert(LittleFS.files==previewFiles); // Live previews never save a selection.
  assert(previewActive);assert(WebControl::saveSettings());
  for(unsigned i=0;i<10;++i)WebControl::service();assert(LittleFS.files==previewFiles);
  WebControl::endContentPreview();
  for(unsigned i=0;i<500;++i)WebControl::service();
  assert(WebControl::previewContentIndex(1)==WebControl::contentCount(1));
  assert(!previewActive&&WebControl::currentContentIndex(1)==3&&!memcmp(active.layoutId(),selectedLayout.data(),16));
  assert(WebControl::contentKeyDegree()==1&&WebControl::contentScaleLock()&&WebControl::contentColorMode()==(oldMode+1)%8);
  assert(WebControl::previewContent(1,4));for(unsigned i=0;i<500;++i)WebControl::service();
  assert(WebControl::currentContentIndex(1)==3);assert(WebControl::selectContent(1,4));
  for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(1)==4&&!previewActive);
  { // A Sketchbook idea's whole setup previews over the selection, which stays and returns.
   WebControl::Setup mine,other,seen;assert(WebControl::activeSetup(mine));
   assert(WebControl::previewContent(1,3));for(unsigned i=0;i<500;++i)WebControl::service();
   assert(WebControl::activeSetup(other)&&memcmp(other.layout,mine.layout,16));
   WebControl::endContentPreview();for(unsigned i=0;i<500;++i)WebControl::service();
   other.key=uint16_t((mine.key+2)%12);other.lock=!mine.lock;other.color=uint8_t((mine.color+1)%8);other.transpose=-7;assert(mine.transpose==3);
   const auto files=LittleFS.files;
   assert(WebControl::previewSetup(other)==1&&WebControl::contentApplying());
   for(unsigned i=0;i<500&&WebControl::contentApplying();++i)WebControl::service();
   assert(WebControl::activeSetup(seen)&&!memcmp(seen.layout,other.layout,16)&&seen.key==other.key&&seen.lock==other.lock&&seen.transpose==-7&&seen.color==other.color);
   assert(previewActive&&WebControl::currentContentIndex(1)==4&&LittleFS.files==files);
   assert(WebControl::previewSetup(other)==1&&!WebControl::contentApplying()); // Already previewed.
   WebControl::endContentPreview();for(unsigned i=0;i<500;++i)WebControl::service();
   assert(WebControl::activeSetup(seen)&&!memcmp(seen.layout,mine.layout,16)&&seen.key==mine.key&&seen.lock==mine.lock&&seen.transpose==3&&seen.color==mine.color);
   assert(!previewActive&&LittleFS.files==files);
   assert(WebControl::previewSetup(mine)==1&&!WebControl::contentApplying()); // The player's own.
   other.tuning[0]^=0xff;assert(WebControl::previewSetup(other)==-1);}

  assert(WebControl::previewContent(3,1));WebControl::pauseContentPreview(true);
  assert(WebControl::selectContent(1,3)); // Right applies immediately, superseding a paused preview.
  for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(1)==3);
  WebControl::pauseContentPreview(false);assert(LittleFS.files==previewFiles);
  const auto selectedScaleIndex=WebControl::currentContentIndex(3);assert(WebControl::previewContent(3,1));for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(3)==selectedScaleIndex&&LittleFS.files==previewFiles);
  { // A connected computer with no MIDI app open reads nothing. Played notes hold
    // names, selections and saves up for a second at most, however many there are.
   const auto drain=[&]{MidiUSB.writable=true;do MidiTransport::service();while(MidiTransport::available()<MidiTransport::kCapacity);};
   const auto fill=[&]{MidiUSB.writable=false;MidiTransport::service();while(MidiTransport::canSendSysex(frameCapacity))assert(MidiTransport::note(0xa0,60,90));MidiTransport::service();};
   const auto browse=[&](unsigned category){WebControl::browseContent(category==1?3:1);for(unsigned i=0;i<500;++i){WebControl::browseContent(category);WebControl::service();MidiTransport::service();}return WebControl::contentBrowseReady()&&WebControl::contentBrowseCount();};
   // An answer to Sync waits for room, and is sent whole once there is some.
   drain();inject(syncFrame(0x22,{12,0,0,0}));assert(reading.phase==1);fill();
   const auto rejected=MidiTransport::rejected(),offset=reading.offset;
   for(unsigned i=0;i<500;++i)WebControl::service();assert(reading.phase==1&&reading.offset==offset);
   drain();for(unsigned i=0;i<1000&&reading.phase==1;++i){WebControl::service();MidiTransport::service();}
   assert(reading.phase==2&&MidiTransport::rejected()==rejected);
   fake_millis+=15001;WebControl::service();assert(!reading.phase);
   fill();assert(!browse(1));fake_millis+=1000;
   for(unsigned category=1;category<=3;++category){for(unsigned i=0;i<3000;++i)MidiTransport::note(0xa0,60,90);assert(browse(category));}
   const unsigned mine=WebControl::currentContentIndex(1);
   for(const unsigned layout:{mine==3?4u:3u,mine}){assert(WebControl::selectContent(1,layout));for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(1)==layout&&!WebControl::contentApplying());}
   assert(WebControl::saveSettings());WebControl::service();assert(strcmp(WebControl::contentOperationStatus(),"Saving settings..."));
   drain();
  }
  // Deleting an inactive tuning preserves the current selection. Deleting the
  // active one acknowledges only after its fallback map is ready for refresh.
  std::ifstream unequalFile("tests/fixtures/unequal-map.hgb",std::ios::binary);
  std::vector<uint8_t> unequalBytes{std::istreambuf_iterator<char>(unequalFile),{}};
  writeBody(unequalBytes,12);assert(ContentLibrary::count(3)==2);
  const auto tuningPreviewFiles=LittleFS.files;
  assert(WebControl::previewContent(2,1));for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(2)==0&&previewActive&&LittleFS.files==tuningPreviewFiles);
  WebControl::begin();for(unsigned i=0;i<500;++i)WebControl::service();assert(WebControl::currentContentIndex(2)==0&&!memcmp(active.layoutId(),selectedLayout.data(),16));
  inject(syncFrame(0x29,{3,2,0,0}));assert(!contentRequest&&!resolving&&!memcmp(active.layoutId(),selectedLayout.data(),16));
  // The preset job state answers with its 30-byte reply, missing assets last.
  {
    MidiUSB.packets.clear();inject(syncFrame(0x34,{17,57}));
    std::vector<uint8_t> out;for(const auto& p:MidiUSB.packets){out.push_back(p.byte1);out.push_back(p.byte2);out.push_back(p.byte3);}
    bool found=false;
    for(size_t i=0;i+6<out.size();++i)if(out[i]==0xf0&&out[i+1]==0x7d&&out[i+2]==0x10&&out[i+5]==0x43){
      size_t end=i;while(end<out.size()&&out[end]!=0xf7)++end;assert(end-(i+8)==30&&out[i+8]==17&&out[i+9]==2);found=true;break;}
    assert(found);
  }
  // Sync's transfer progress reaches the board's display and is answered.
  {
    std::vector<uint8_t> req={17,97};const auto done=id3(5),total=id3(12);req.insert(req.end(),done.begin(),done.end());req.insert(req.end(),total.begin(),total.end());
    for(char c:std::string("Copying sounds"))req.push_back(uint8_t(c));
    MidiUSB.packets.clear();inject(syncFrame(0x34,req));for(unsigned i=0;i<16;++i)MidiTransport::service();const auto r=lastSysex();
    assert(r.size()>=9&&r[5]==0x5e&&DeviceMenu::syncLabel=="Copying sounds"&&DeviceMenu::syncDone==5&&DeviceMenu::syncTotal==12);
    req.resize(2);for(int i=0;i<6;++i)req.push_back(0);inject(syncFrame(0x34,req));for(unsigned i=0;i<16;++i)MidiTransport::service();assert(DeviceMenu::syncTotal==0);
  }
  inject(syncFrame(0x29,{3,0,0,0}));assert(contentAckType==0x29);
  for(unsigned i=0;i<500;++i)WebControl::service();assert(!contentAckType&&!resolving&&!contentLoading);
  const auto beforeRefreshErrors=errors;inject(syncFrame(0x20,{3,0,0,4,0}));assert(errors==beforeRefreshErrors);
  // Held arpeggiator notes are performance activity even after physical release.
  // Explicit writes (Sync's library save/delete, the setup save) still run.
  // USB notes and clock go to MIDI In, between SysEx messages too; the tuning has gone there.
  MidiIn::heard.clear();MidiIn::clocks.clear();MidiUSB.incoming.push_back({9,0x90,60,100});MidiUSB.incoming.push_back({15,0xf8,0,0});MidiUSB.incoming.push_back({14,0xe3,1,2});
  for(unsigned i=0;i<10;++i)WebControl::service();assert(MidiIn::heard.size()==2&&MidiIn::heard[1][0]==0xe3&&MidiIn::heard[1][2]==2&&MidiIn::clocks.size()==1&&MidiIn::tuned);
  auto arpSave=Performance::config();arpSave.values[Arpeggio::Enabled]=1;arpSave.values[Arpeggio::Latch]=1;assert(Performance::configure(arpSave));
  Performance::audition(1);assert(Performance::status().notes&&storageFree());
  assert(WebControl::saveSettings());
  for(unsigned i=0;i<10&&settingsSaveRequested;++i)WebControl::service();assert(!settingsSaveRequested&&!strcmp(contentNotice,"Settings saved"));
  { // Re-saving the kept bundle is acknowledged; a delete reaches its lookup, not the busy gate.
   const auto reply=[](){for(unsigned i=0;i<16;++i)MidiTransport::service();return lastSysex();};
   MidiUSB.packets.clear();writeBody(unequalBytes,12);auto r=reply();assert(!transfer&&r.size()>9&&r[5]==6&&r[8]==0x27);
   MidiUSB.packets.clear();inject(syncFrame(0x29,{3,1,0,0}));r=reply();assert(r.size()>9&&r[5]==7&&r[8]==0x29&&r[9]==11);}
  Performance::clear();arpSave.values[Arpeggio::Enabled]=0;assert(Performance::configure(arpSave));
  // USB loss during sliced map resolution must not leave a partially changed
  // layout for the power button's later restoreContent() call to publish.
  const auto preparePreview = [](const char* layout) {
    inject(syncFrame(0x2c));
    writeObject("tuning",3);writeObject(layout,4);
    writeObject("palette",5);writeObject("scale",10);
    const auto commit=syncFrame(0x2d);
    message(commit.data(),commit.size());
    assert(resolving&&nextKey==0);
  };
  preparePreview("wicki");
  for(unsigned i=0;i<133;++i)WebControl::service();
  HexBoardContent::Key published[133];
  std::copy(MidiOutput::currentMap(),MidiOutput::currentMap()+133,published);
  for(bool disconnect : {true,false})for(unsigned prefix : {66u,1u,12u,132u}) {
    preparePreview("rotated");
    for(unsigned i=0;i<prefix;++i)WebControl::service();
    assert(resolving&&nextKey==prefix);
    if(disconnect)MidiUSB.online=false;
    else fake_millis+=15001; // A timed-out commit uses the same abort path.
    WebControl::service();
    assert(!resolving&&!batch&&!transfer);
    assert(WebControl::restoreContent());
    unsigned pitchMismatches=0,colorMismatches=0;
    for(unsigned key=0;key<133;++key) {
      const auto& expected=published[key];
      const auto& actual=MidiOutput::currentMap()[key];
      pitchMismatches+=actual.count!=expected.count;
      for(unsigned tone=0;tone<4;++tone) {
        pitchMismatches+=actual.tones[tone].pitch!=expected.tones[tone].pitch;
        pitchMismatches+=actual.tones[tone].channel!=expected.tones[tone].channel;
      }
      const auto color=LedDiagnostics::displayedColors[key];
      colorMismatches+=color.hue!=expected.color.hue||color.saturation!=expected.color.saturation||color.value!=expected.color.value;
    }
    if(pitchMismatches||colorMismatches)std::cerr<<"Aborted preview prefix="<<prefix<<", pitch mismatches="<<pitchMismatches<<", color mismatches="<<colorMismatches<<'\n';
    assert(!pitchMismatches&&!colorMismatches);
    MidiUSB.online=true;WebControl::service();
  }
  // Starting a synth while keys are held preserves captured MIDI ownership
  // and the map; later release still belongs to the original MIDI voice.
  e.key_id=61;e.type=HallVelocityEventType::NoteOn;e.velocity=80;
  MidiOutput::handleVelocityEvent(e);assert(MidiOutput::anyHeld());
  {const auto before=errors;inject(syncFrame(0x34,{17,63}));assert(errors==before&&MidiOutput::anyHeld());} // Loading telemetry is read-only while keys are held.
  inject(syncFrame(1,{1,0,0,0,0,0}));assert(MidiOutput::anyHeld());
  const auto startErrors=errors;
  inject(syncFrame(0x34,{17,1,2}));
  assert(errors==startErrors&&SynthOutput::pending()&&MidiOutput::anyHeld());
  SynthOutput::servicePending();assert(MidiOutput::anyHeld());
  e.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(e);
  assert(!MidiOutput::anyHeld());SynthOutput::stop(); // End this explicit start before unrelated storage checks.
  for(unsigned key=0;key<133;++key)assert(MidiOutput::currentMap()[key].tones[0].pitch==published[key].tones[0].pitch);
  // Advanced listings use batches and wide handles, without changing HGB bytes.
  LittleFS.files["/geometry-255.hgb"]=bundleBytes;LittleFS.remove("/geometry-catalog.hgc");ContentLibrary::begin(object);
  auto collectReply=[&](){while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();std::vector<uint8_t> bytes;for(auto packet:MidiUSB.packets){const unsigned n=(packet.header&15)==4?3:(packet.header&15)-4;const uint8_t b[]={packet.byte1,packet.byte2,packet.byte3};bytes.insert(bytes.end(),b,b+n);}return bytes;};
  collectReply();MidiUSB.packets.clear();inject(syncFrame(0x50,{3,0,0,4,0}));auto listing=collectReply();if(listing.size()<=14||listing[5]!=0x51||listing[13]<1){std::cerr<<"Wide listing count="<<ContentLibrary::count(3)<<", bytes="<<listing.size()<<", loading="<<contentLoading<<", resolving="<<resolving<<", request="<<contentRequest<<"\n";for(auto b:listing)std::cerr<<unsigned(b)<<",";std::cerr<<"\n";}assert(listing.size()>14&&listing[5]==0x51&&listing[13]>=1);
  bool high=false;for(unsigned row=0,at=14;row<listing[13];++row){assert(listing[at++]==3);high|=number(listing.data()+at,3)==65280;at+=6;const unsigned packed=listing[at++];at+=packed;const unsigned folder=listing[at++];at+=folder;const unsigned name=listing[at++];at+=name;}assert(high);
  std::vector<uint8_t> wideRead={12,0,0,0,0};encode(wideRead.data()+1,65280,3);inject(syncFrame(0x52,wideRead));assert(reading.wide&&reading.record.handle==65280);
  for(unsigned i=0;i<200&&reading.phase==1;++i)WebControl::service();assert(reading.phase==2);inject(syncFrame(6,{0x53,0,0,0,0,0}));assert(reading.phase==3);
  while(reading.phase==3){std::vector<uint8_t> ackData(6);ackData[0]=0x25;encode(ackData.data()+2,reading.chunk,3);inject(syncFrame(6,ackData));}
  assert(reading.phase==4);std::vector<uint8_t> wideEnd(6);wideEnd[0]=0x26;encode(wideEnd.data()+2,reading.chunk,3);inject(syncFrame(6,wideEnd));assert(!reading.phase);
  std::vector<uint8_t> wideDelete={3,0,0,0,0};encode(wideDelete.data()+1,65280,3);inject(syncFrame(0x54,wideDelete));ContentLibrary::Record removed;assert(!ContentLibrary::lookup(3,65280,removed));
  // Attack uploads use separate wavetable identity and preserve Physical's
  // sample settings. Compact MIDI chunks and CRC failure are transactional.
  {
    using namespace WavetableSynth;SynthOutput::stop();for(unsigned i=0;i<1000&&(contentRequest||contentLoading||resolving);++i)WebControl::service();const auto physical=SynthOutput::sampleState();
    int16_t pcm[128];for(unsigned i=0;i<128;++i)pcm[i]=int16_t(i*173-10000);
    const auto checksum=SampleProtocol::checksum(pcm,128);assert(!SynthOutput::attackBegin(kAttackWords+1,checksum,0));
    assert(SynthOutput::attackBegin(128,checksum^1,0));assert(SynthOutput::attackWrite(0,pcm,128));assert(!SynthOutput::attackCommit());SynthOutput::attackCancel();
    std::vector<uint8_t> begin(10);begin[0]=17;begin[1]=87;encode(begin.data()+2,128,2);encode(begin.data()+4,checksum,5);const auto before=errors;inject(syncFrame(0x34,begin));
    std::vector<uint8_t> chunk(10);chunk[0]=17;chunk[1]=88;chunk[2]=16;encode(chunk.data()+3,0,5);encode(chunk.data()+8,256,2);
    const auto* bytes=reinterpret_cast<const uint8_t*>(pcm);
    for(unsigned at=0;at<256;at+=7){const unsigned n=std::min(7u,256-at);unsigned mask=0;for(unsigned j=0;j<n;++j)mask|=(bytes[at+j]>>7)<<j;chunk.push_back(mask);for(unsigned j=0;j<n;++j)chunk.push_back(bytes[at+j]&127);}
    inject(syncFrame(0x34,chunk));inject(syncFrame(0x34,{17,89}));assert(errors==before);
    auto sound=initial();sound.parameters[AttackFrames]=(AttackStereo32<<14)|128;sound.parameters[AttackCrcLow]=uint16_t(checksum);sound.parameters[AttackCrcHigh]=uint16_t(checksum>>16);sound.parameters[TransientShape]=optionValue(TransientShape,3);
    assert(SynthOutput::advancedBegin(kEngine));for(unsigned i=0;i<kWords;++i){const auto w=word(sound,i);assert(SynthOutput::advancedWrite(i,&w,1));}assert(SynthOutput::advancedCommit());
    int16_t read[64];assert(SynthOutput::attackRead(0,read,64)&&!memcmp(read,pcm,sizeof(read)));assert(!SynthOutput::attackRead(100,read,64));
    const auto retained=SynthOutput::sampleState();assert(retained.length==physical.length&&retained.crc==physical.crc&&retained.gain==physical.gain&&retained.enabled==physical.enabled);
  }
  testSketchbook();testProfiles();
  testMenuWhere();
  testFirmwareVersion();
  testFactorySounds();
  { // Dynamic JI (request 98): read, each edit, and what it refuses.
    using DynamicTuning::SoundSettings;
    const auto pairs=[](const SoundSettings& s){std::vector<uint8_t> out;uint8_t bytes[sizeof(s)];memcpy(bytes,&s,sizeof(s));for(uint8_t b:bytes){out.push_back(b>>7);out.push_back(b&127);}return out;};
    const auto ask=[&](std::vector<uint8_t> edit){
      std::vector<uint8_t> request={17,98};request.insert(request.end(),edit.begin(),edit.end());
      MidiUSB.packets.clear();inject(syncFrame(0x34,request));for(unsigned i=0;i<32;++i)MidiTransport::service();
      const auto r=lastSysex();assert(r.size()>9);if(r[5]==7)return std::vector<uint8_t>{};assert(r[5]==0x5f&&r[8]==17&&r[9]==2);return std::vector<uint8_t>(r.begin()+8,r.end()-1);
    };
    const auto with=[&](uint8_t what,const SoundSettings& s){auto p=pairs(s);p.insert(p.begin(),what);return p;};
    const auto same=[&](const std::vector<uint8_t>& r,unsigned at,const SoundSettings& s){const auto p=pairs(s);return r.size()>at+p.size()&&std::equal(p.begin(),p.end(),r.begin()+at);};
    constexpr unsigned kSettings=2*sizeof(SoundSettings),kSound=6,kMine=kSound+kSettings,kRatios=kMine+kSettings;
    DynamicTuning::recall({});auto state=ask({});assert(state[2]==0&&same(state,kSound,{})&&state[kRatios]==0&&state[kRatios+1]==5&&state[kRatios+2]==0);
    assert(ask({0,1})[2]==1&&UserSettings::get().dynamicJi&&ask({1,1})[2]==3&&UserSettings::get().jiOwn);
    SoundSettings sound,mine;sound.purity=70;sound.glideMs=300;mine.leader=2;mine.routes[6]=-1000;mine.shareComma=1;
    state=ask(with(2,sound));assert(same(state,kSound,sound)&&state[5]==2&&DynamicTuning::sound()==sound);
    state=ask(with(3,mine));assert(same(state,kMine,mine)&&UserSettings::get().jiMine==mine&&DynamicTuning::settings()==mine);
    state=ask({1,0});assert(state[2]==1&&DynamicTuning::settings()==sound&&state[3]*128+state[4]==300);
    state=ask({5});assert(same(state,kSound,{})&&!state[5]);
    state=ask(with(6,sound));assert(same(state,kSound,sound)&&!state[5]); // A library sound arrives as saved.
    const uint8_t tables[]={5,4,'R','a','s','t',2,1,27,0,22,0,2,'B','P',3,1,5,0,3,0};DynamicTuning::tuning(tables,sizeof(tables));
    state=ask({4,1,1});assert(state[kRatios]==1&&state[kRatios+1]==1&&state[kRatios+2]==2);
    const unsigned names=kRatios+4+state[kRatios+3];assert(state.size()==names+8&&state[names]==4&&state[names+1]=='R'&&state[names+5]==2&&state[names+6]=='B');
    SoundSettings bad,worse;bad.purity=101;worse.shareComma=2;
    assert(ask(with(2,bad)).empty()&&ask(with(3,worse)).empty()&&ask({4,1,2}).empty()&&ask({4,7}).empty()&&ask({0,2}).empty()&&ask({1}).empty()&&ask({7}).empty()&&ask({2,0}).empty()&&ask({5,0}).empty()&&DynamicTuning::sound()==sound);
    UserSettings::rememberRatios(active.tuningId(),0);DynamicTuning::tuning(nullptr,0);ask({0,0});DynamicTuning::recall({});
  }
  { // Preset jobs that carry no label: browse, load, delete, browse again and update in place.
    using namespace SynthOutput;stop();const auto before=errors;
    for(uint8_t action:{0,2,3,5,9}){
      inject(syncFrame(0x34,{17,58,action,24,36,2}));assert(errors==before&&presetJobState().action==action&&presetJobState().slot==24*128+36&&presetJobState().medium==2);
      for(unsigned i=0;i<4000&&presetJobState().phase==1;++i)servicePresetJob();assert(presetJobState().phase!=1);
    }
    inject(syncFrame(0x34,{17,58,10,24,36,2}));assert(errors==before+1); // No such job.
    inject(syncFrame(0x34,{17,58,1,24,36,2}));assert(errors==before+2&&presetJobState().phase!=1); // A save needs its label.
  }
  std::cout
      << "USB preview transactions, corrupt transfer rollback, token ownership and backpressure; Sketchbook requests\n";
}

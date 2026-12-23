#pragma once
#include <pico.h>
#include <algorithm>
#include <array>
#include <string.h>
#include "../scanner/hall_scanner.h"
#include "../scanner/key_map.h"

// Core 0 only. Event delivery changes fixed state; rendering never consumes the
// scanner queue. Eight bounded waves, independent of held-note/audio capacity.
namespace LedAnimation {
enum class Mode : uint8_t { Off, Glow, Splash };
static constexpr unsigned kRestLevel=160;
static constexpr unsigned kMinRestLevel=80;
static constexpr uint8_t kMaxContrast=100;
static constexpr unsigned kDefaultHeadroom=255-kRestLevel;
static constexpr unsigned kPeakEnvelope=159;
constexpr unsigned contrastHeadroom(uint8_t contrast){
  return kDefaultHeadroom+(kRestLevel-kMinRestLevel)*contrast/kMaxContrast;
}
// The Q16 level every untouched key rests at: the floor Glow and Splash rise from.
constexpr unsigned restLevel16(unsigned headroom){
  return 65535-(kPeakEnvelope*257*headroom+kPeakEnvelope/2)/kPeakEnvelope;
}
static_assert(restLevel16(kDefaultHeadroom)==kRestLevel*257,"Default resting level");
// Original HexBoard radial motion advances roughly once per 32.8 ms.
static constexpr unsigned kSplashStepMs=33;
// A narrow front stays distinct from the long, soft wake behind it.
static constexpr unsigned kSplashRiseMs=8;
static constexpr unsigned kSplashTailMs=240;
// Monotone Q16 smoothstep in apparent-brightness space. The small table lives
// in SRAM; 64-bit arithmetic is constexpr-only, never in the renderer.
constexpr std::array<uint16_t,257> makeSmoothKnots(){
  std::array<uint16_t,257> result={};
  for(unsigned i=0;i<=256;++i)result[i]=(uint64_t(i)*i*(768-2*i)*65535+8388608)/16777216;
  return result;
}
inline auto kSmoothKnots=makeSmoothKnots();
inline unsigned __not_in_flash_func(smoothGain16)(unsigned x){
  const unsigned position=x*256,index=position/65535,fraction=position%65535;
  if(index==256)return 65535;
  return kSmoothKnots[index]+((kSmoothKnots[index+1]-kSmoothKnots[index])*fraction+32767)/65535;
}
class Engine {
  struct Key {
    uint32_t on=0,off=0;
    uint16_t pressure=0;
    uint8_t velocity=0,release=0;
    bool held=false;
    bool incoming=false;  // MIDI In lit it, not a finger.
    uint8_t notes=0;      // MIDI In's notes that light it.
  };
  struct Wave {uint32_t start=0;uint16_t key=0;uint8_t velocity=0,radius=0;uint16_t fadeStep=0;};
  Key keys_[HexBoardHardware::kMainKeyCount]={};
  Wave waves_[8]={};
  uint8_t levels_[HexBoardHardware::kMainKeyCount]={};
  uint8_t smooth_[HexBoardHardware::kMainKeyCount]={};
  int8_t q_[HexBoardHardware::kMainKeyCount]={},r_[HexBoardHardware::kMainKeyCount]={};
  Wave frameWaves_[8]={};
  uint8_t reach_[HexBoardHardware::kMainKeyCount]={};
  static constexpr unsigned kRingCount=HexBoardHardware::kRowCount+(HexBoardHardware::kHallColumnSteps+1)/2;
  static_assert(kRingCount<=32,"Ring cache needs a wider readiness mask");
  // Frozen-wave memoization: all LEDs on one ring share its Q16 envelope.
  mutable uint16_t frameGain_[8][kRingCount]={};
  mutable uint32_t frameGainReady_[8]={};
  unsigned __not_in_flash_func(distance)(unsigned a,unsigned b)const {
    const int dq=q_[a]-q_[b],dr=r_[a]-r_[b];
    return std::max({dq<0?-dq:dq,dr<0?-dr:dr,dq+dr<0?-(dq+dr):dq+dr});
  }
  uint32_t frameTime_=0;
  unsigned next_=0;
  bool initialized_=false;
  Mode mode_=Mode::Off;
  uint8_t local(unsigned i,uint32_t now)const {
    const auto& k=keys_[i];
    if(!k.held){const uint32_t age=now-k.off;return age<180?unsigned(k.release)*(180-age)/180:0;}
    const unsigned sustain=32+unsigned(smooth_[i])*95/255;
    const uint32_t age=now-k.on;
    const unsigned attack=64+unsigned(k.velocity)*(kPeakEnvelope-64)/127;
    return std::max(sustain,age<100?unsigned(attack*(100-age)/100):0u);
  }
  unsigned __not_in_flash_func(gainForDistance)(const Wave& w,unsigned distance,uint32_t age)const {
    const unsigned arrival=distance*kSplashStepMs;
    unsigned temporal;
    if(age<arrival){
      const unsigned ahead=arrival-age;if(ahead>=kSplashRiseMs)return 0;
      temporal=smoothGain16((kSplashRiseMs-ahead)*65535/kSplashRiseMs);
    }else{
      const unsigned tail=age-arrival;if(tail>=kSplashTailMs)return 0;
      temporal=smoothGain16((kSplashTailMs-tail)*65535/kSplashTailMs);
    }
    const unsigned spatial=smoothGain16(std::min(65535u,(w.radius-distance)*w.fadeStep));
    const unsigned peak=(48+unsigned(w.velocity)*79/127)*257;
    const unsigned pulse=(uint32_t(peak)*temporal+32767)/65535;
    return (uint32_t(pulse)*spatial+32767)/65535;
  }
 public:
  Mode mode()const{return mode_;}
  void reset(){memset(keys_,0,sizeof(keys_));memset(waves_,0,sizeof(waves_));memset(smooth_,0,sizeof(smooth_));memset(levels_,0,sizeof(levels_));memset(frameWaves_,0,sizeof(frameWaves_));next_=0;}
  void mode(Mode m){initialize();mode_=m;reset();}
  void event(const HallVelocityEvent& e,uint32_t now){
    if(e.type==HallVelocityEventType::Reset){reset();return;}
    if(mode_==Mode::Off||e.key_id>=HexBoardHardware::kMainKeyCount)return;
    auto& k=keys_[e.key_id];
    if(e.type==HallVelocityEventType::NoteOn)strike(e.key_id,e.velocity,now,false,true);
    else if(e.type==HallVelocityEventType::Pressure&&k.held)k.pressure=e.travel16;
    // Let go under an incoming note, the key stays lit for it.
    else if(e.type==HallVelocityEventType::NoteOff&&k.held){if(k.notes){k.incoming=true;k.pressure=0;}else fade(e.key_id,now);}
  }
  // MIDI In's notes. A key under a finger keeps the finger's light.
  void incomingOn(unsigned key,uint8_t velocity,uint32_t now,bool wave){
    if(mode_==Mode::Off||key>=HexBoardHardware::kMainKeyCount)return;
    ++keys_[key].notes;
    if(!keys_[key].held||keys_[key].incoming)strike(key,velocity,now,true,wave);
  }
  void incomingPressure(unsigned key,uint16_t pressure){if(key<HexBoardHardware::kMainKeyCount&&keys_[key].incoming)keys_[key].pressure=pressure;}
  void incomingOff(unsigned key,uint32_t now){
    if(key>=HexBoardHardware::kMainKeyCount||!keys_[key].notes)return;
    if(!--keys_[key].notes&&keys_[key].incoming&&keys_[key].held)fade(key,now);
  }
  void fade(unsigned key,uint32_t now){auto& k=keys_[key];k.release=local(key,now);k.off=now;k.held=k.incoming=false;k.pressure=0;}
  void strike(unsigned key,uint8_t velocity,uint32_t now,bool incoming,bool wave){
      auto& k=keys_[key];k={now,0,0,velocity,0,true,incoming,k.notes};smooth_[key]=0;
      if(wave&&mode_==Mode::Splash){
        // Full-strength strikes end beyond the farthest physical key. Smaller
        // strikes scale that reach; the final two thirds fade to zero in apparent brightness.
        const unsigned radius=2+unsigned(reach_[key]+1)*velocity/127;
        const unsigned fadeSpan=std::max(3u,(radius*2+2)/3);
        waves_[next_++%8]={now,uint16_t(key),velocity,uint8_t(radius),uint16_t((65535+fadeSpan-1)/fadeSpan)};
      }
  }
  void initialize(){
    if(initialized_)return;
    for(unsigned i=0;i<HexBoardHardware::kMainKeyCount;++i){
      uint8_t row=0,col=0;HexBoardKeyMap::keyIdToRowCol(i,row,col);
      r_[i]=row;q_[i]=int(col)-(int(row)+1)/2;
    }
    for(unsigned a=0;a<HexBoardHardware::kMainKeyCount;++a)
      for(unsigned b=0;b<HexBoardHardware::kMainKeyCount;++b)
        reach_[a]=std::max(unsigned(reach_[a]),distance(a,b));
    initialized_=true;
  }
  // Freeze levels and waves once per visual frame, separately from composition.
  void beginFrame(uint32_t now){
    initialize();
    frameTime_=now;memcpy(frameWaves_,waves_,sizeof(waves_));
    memset(frameGainReady_,0,sizeof(frameGainReady_));
    for(unsigned i=0;i<HexBoardHardware::kMainKeyCount;++i){const unsigned target=keys_[i].pressure>>8;smooth_[i]=(unsigned(smooth_[i])+target+1)/2;levels_[i]=local(i,now);}
  }
  unsigned __not_in_flash_func(level16)(unsigned i,unsigned headroom=kDefaultHeadroom)const {
    unsigned value=unsigned(levels_[i])*257;
    if(mode_==Mode::Splash)for(unsigned source=0;source<8;++source){
      const auto& w=frameWaves_[source];
      const uint32_t age=frameTime_-w.start;
      if(!w.velocity||age>=unsigned(w.radius)*kSplashStepMs+kSplashTailMs)continue;
      const unsigned distance=this->distance(i,w.key);
      if(distance==0||distance>=w.radius||distance>=kRingCount)continue;
      const uint32_t bit=1u<<distance;
      if(!(frameGainReady_[source]&bit)){
        frameGain_[source][distance]=gainForDistance(w,distance,age);
        frameGainReady_[source]|=bit;
      }
      value=std::max(value,unsigned(frameGain_[source][distance]));
    }
    // Scale the distance from the peak so the resting level needs no second coefficient.
    const unsigned remaining=kPeakEnvelope*257-value;
    return 65535-(remaining*headroom+kPeakEnvelope/2)/kPeakEnvelope;
  }
  unsigned level(unsigned i,unsigned headroom=kDefaultHeadroom)const{return (level16(i,headroom)+128)/257;}
};
inline Engine engine;
inline const char* name(Mode m){return m==Mode::Glow?"Glow":m==Mode::Splash?"Glow+Splash":"Off";}
}

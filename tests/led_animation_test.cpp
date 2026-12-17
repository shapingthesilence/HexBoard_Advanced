#include <cassert>
#include <cstdint>
#include <cstdlib>
#include "../src/app/led_animation.h"
int main(){
  using namespace LedAnimation;
  unsigned prior=0;
  for(unsigned x=0;x<=65535;++x){const auto gain=smoothGain16(x);assert(gain>=prior&&gain<=65535);prior=gain;}
  assert(smoothGain16(0)==0&&smoothGain16(65535)==65535);
  Engine engine;
  HallVelocityEvent e;e.key_id=40;e.type=HallVelocityEventType::NoteOn;e.velocity=127;
  engine.mode(Mode::Glow);engine.event(e,1000);engine.beginFrame(1000);
  assert(engine.level(40)==255);assert(engine.level(41)==160);
  const unsigned halfContrast=contrastHeadroom(50), maxContrast=contrastHeadroom(kMaxContrast);
  assert(engine.level(40,halfContrast)==255&&engine.level(41,halfContrast)==120);
  assert(engine.level(40,maxContrast)==255&&engine.level(41,maxContrast)==80);
  engine.beginFrame(1150);const auto held=engine.level(40);assert(held==179);
  e.type=HallVelocityEventType::Pressure;e.travel16=65535;engine.event(e,1150);
  assert(engine.level(40)==held); // Events cannot tear a partially composed frame.
  engine.beginFrame(1183);assert(engine.level(40)>held);
  for(unsigned n=0;n<8;++n)engine.beginFrame(1216+n*33);
  const auto pressure=engine.level(40);assert(pressure>=234&&pressure<=236);
  e.type=HallVelocityEventType::NoteOff;engine.event(e,1500);engine.beginFrame(1500);
  assert(engine.level(40)==pressure);
  engine.beginFrame(1590);assert(engine.level(40)>160&&engine.level(40)<pressure);
  engine.beginFrame(1680);assert(engine.level(40)==160);
  engine.mode(Mode::Splash);e.type=HallVelocityEventType::NoteOn;e.velocity=127;e.key_id=0;
  engine.event(e,2000);
  // The next ring stays at rest until the narrow front arrives.
  engine.beginFrame(2024);assert(engine.level16(1)==160*257);
  for(unsigned contrast=0;contrast<=kMaxContrast;++contrast){const auto h=contrastHeadroom(contrast);assert(engine.level16(1,h)==restLevel16(h));}
  engine.beginFrame(2025);assert(engine.level16(1)==160*257);
  engine.beginFrame(2029);const auto frontHalf=engine.level16(1);
  engine.beginFrame(2033);
  assert(engine.level(1)==236);assert(engine.level(9)==236);assert(engine.level(10)==236);
  const auto peak16=engine.level16(1);
  const auto highContrastPeak=engine.level16(1,maxContrast);
  assert(highContrastPeak>80*257&&highContrastPeak<peak16);
  assert(highContrastPeak-80*257>peak16-160*257);
  const unsigned midpoint=(160*257+peak16)/2;
  assert(abs(int(frontHalf)-int(midpoint))<4);
  engine.beginFrame(2050);assert(engine.level16(1)>160*257+(peak16-160*257)*98/100);
  // The sharpened front retains enough peak time to survive 17 ms sampling.
  engine.beginFrame(2033+120);const auto half16=engine.level16(1);
  assert(half16>160*257&&half16<peak16);
  assert(abs(int(half16)-int(midpoint))<4);
  engine.beginFrame(2033+200);assert(engine.level16(1)>160*257); // A gentle, visible tail.
  assert(engine.level16(1)%257!=0); // Preserve fractional apparent levels.
  engine.beginFrame(2033+240);assert(engine.level16(1)==160*257);
  // Maximum strikes reach every key from every origin, including opposite corners.
  auto distance=[](unsigned a,unsigned b){
    uint8_t ar,ac,br,bc;HexBoardKeyMap::keyIdToRowCol(a,ar,ac);HexBoardKeyMap::keyIdToRowCol(b,br,bc);
    const int dq=int(ac)-(int(ar)+1)/2-int(bc)+(int(br)+1)/2,dr=int(ar)-int(br);
    return unsigned(std::max({abs(dq),abs(dr),abs(dq+dr)}));
  };
  for(unsigned origin=0;origin<133;++origin){
    engine.mode(Mode::Splash);e.key_id=origin;e.velocity=127;engine.event(e,3000);
    for(unsigned target=0;target<133;++target){
      engine.beginFrame(3000+distance(origin,target)*33);
      assert(engine.level(target)>160);
    }
    engine.beginFrame(10000);
    for(unsigned target=0;target<133;++target)if(target!=origin)assert(engine.level(target)==160);
  }
  // Softer strikes terminate on the board with a spatial taper, rather than
  // dropping a full-strength ring at their radius. Compare ring peak times.
  engine.mode(Mode::Splash);e.key_id=0;e.velocity=64;engine.event(e,1000);
  unsigned last=255,seen=0;
  for(unsigned d=1;d<25;++d){
    for(unsigned key=1;key<133;++key)if(distance(0,key)==d){
      engine.beginFrame(1000+d*33);const unsigned peak=engine.level(key);
      assert(peak<=last);if(peak>160){last=peak;++seen;}else assert(last<195);
      break;
    }
  }
  assert(seen>3&&last>160&&last<190);
  // More strikes than wave slots, all keys, and uint32 clock rollover stay bounded.
  for(unsigned i=0;i<133;++i){e.key_id=i;engine.event(e,0xfffffff0u);}
  engine.beginFrame(50);for(unsigned i=0;i<133;++i)assert(engine.level(i)<=255);
  e.type=HallVelocityEventType::Reset;engine.event(e,51);engine.beginFrame(52);
  for(unsigned i=0;i<133;++i)assert(engine.level(i)==160);
  e.key_id=65535;e.type=HallVelocityEventType::NoteOn;engine.event(e,53);
}

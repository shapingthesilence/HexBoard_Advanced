#include "../src/synth/protocol.h"
#include <cassert>
#include <cmath>
#include <cstdio>
int main(){
 using namespace ModSpring;
 // Rack words: input, direction, return, weight, bounce.
 unsigned input=Pressure,direction=Both;uint16_t ret=kDefaultReturn,weight=kDefaultWeight,bounce=kDefaultBounce;
 Config c;State state;float pressure=0,motion=0;
 auto resolve=[&]{c.resolve(input,direction,ret,weight,bounce);};
 auto step=[&](bool released=false){return state.advance(c,c.input==Pressure?pressure:motion,released);};
 auto run=[&](unsigned steps,bool released=false){float peak=0;for(unsigned i=0;i<steps;++i){const float o=step(released);if(std::abs(o)>std::abs(peak))peak=o;assert(std::isfinite(o)&&std::abs(o)<=1.75f);}return peak;};
 auto fresh=[&]{resolve();state={};pressure=motion=0;step();};
 resolve();assert(step()==0);
 // The strike's own pressure becomes the reference; a later press is a gesture.
 fresh();pressure=.2f;assert(run(4)==0);run(4);
 // Weight gives the spring a smooth entry: every early step grows, the first
 // is a small fraction of the peak, and there is no overshoot or reversal.
 pressure=1;float last=0,first=0,peak=0;bool rising=true;
 for(unsigned i=0;i<40;++i){const float o=step();assert(o>=0);if(i==0)first=o;if(o>peak)peak=o;else rising=false;if(rising&&i<4)assert(o>last);last=o;}
 assert(peak>.9f&&peak<1.f&&first<.35f*peak);
 run(400);assert(state.value==0);
 // Easing off swings the other way; Positive ignores it and Negative keeps it.
 pressure=.6f;assert(run(40)<-.18f);run(400);assert(state.value==0);
 direction=Positive;fresh();run(8);pressure=1;assert(run(40)>.18f);run(400);pressure=0;assert(run(60)==0);
 direction=Negative;fresh();run(8);pressure=1;assert(run(40)==0);run(400);pressure=0;assert(run(60)<-.18f);direction=Both;
 // Letting go is not a gesture.
 fresh();run(8);pressure=1;run(600);pressure=0;assert(run(200,true)==0);
 // A swing still in flight relaxes home through a release.
 fresh();run(8);pressure=1;const float held=run(6);pressure=0;assert(held>0&&step(true)>0);run(600,true);assert(state.value==0);
 // Bounce overshoots and rings through centre; critical damping never does.
 bounce=65535;fresh();run(8);pressure=1;assert(run(40)>1.3f*peak);run(400);
 ret=0;fresh();run(8);pressure=1;float high=0,low=0;for(unsigned i=0;i<300;++i){const float o=step();high=std::max(high,o);low=std::min(low,o);}
 assert(high>.12f&&low<-.06f&&std::abs(state.value)<1e-3f);bounce=kDefaultBounce;ret=kDefaultReturn;
 // Return at maximum holds an absolute value, with no strike reference.
 ret=65535;fresh();pressure=.5f;run(200);assert(std::abs(state.value-1.f/(1.f+kKnee))<5e-3f);
 pressure=0;run(200,true);assert(state.value>.4f);ret=kDefaultReturn;
 // Rock and Shake kick out at once and ease back over Return once the board slows.
 for(unsigned choice:{unsigned(Rock),unsigned(Shake)}){
  input=choice;fresh();motion=.6f;const float kick=run(12);motion=0;
  assert(kick>.24f&&run(4)>.12f);float hang=0;for(unsigned i=0;i<8;++i)hang=step();assert(hang>.06f&&hang<kick);run(400);assert(state.value==0);
  // Moving back reverses promptly rather than waiting for the kick to ease.
  motion=.6f;run(12);motion=-.4f;run(4);assert(state.value<-.06f);motion=0;run(400);assert(state.value==0);
  // A note started mid-movement swings into it; nothing is learned as a reference.
  state={};motion=.5f;const float entry=step();assert(entry>=0&&entry<.3f*run(20)&&state.value>.18f);motion=0;run(400);
  // Hold keeps a kick until the board moves the other way.
  ret=65535;fresh();motion=.6f;run(12);motion=0;run(200);assert(state.value>.24f);motion=-.6f;run(12);motion=0;run(200);assert(state.value<-.24f);ret=kDefaultReturn;
  // Negative keeps a move back and drops a move forward.
  direction=Negative;fresh();motion=.6f;assert(run(12)==0);motion=-.6f;assert(run(12)<-.12f);motion=0;run(400);direction=Both;
 }
 // Changing the input reseeds; Pressure ignores motion and motion ignores Pressure.
 input=Pressure;fresh();motion=1;assert(run(40)==0);input=Rock;resolve();pressure=1;motion=0;assert(run(40)==0);input=Pressure;
 // Out-of-range choices fall back rather than index past the enums.
 c.resolve(9,9,ret,weight,bounce);assert(c.input==Pressure&&c.direction==Both);
 // Stable poles across the whole Weight and Bounce range.
 for(unsigned w=0;w<=65535;w+=4369)for(unsigned b=0;b<=65535;b+=4369){c.resolve(Pressure,Both,ret,w,b);assert(c.a2<1&&std::abs(c.a1)<1+c.a2&&c.b0>0);}

 // Physical Strings' settings block: Pitch, its routes, then Mod Spring's.
 using namespace PhysicalPitch;
 static_assert(MusicalSpi::kSingleModSettings==62&&kPitch==18&&kRoutes==19&&kSpringRoutes==29);
 for(unsigned i=0;i<MusicalSpi::kModSettings;++i)assert(MusicalSpi::validModSetting(i,MusicalSpi::defaultModSetting(i)));
 assert(MusicalSpi::validModSetting(kPitch,0)&&MusicalSpi::validModSetting(kRoutes+kSpringSource,65535)&&!MusicalSpi::validModSetting(MusicalSpi::kModSettings,32768)&&!MusicalSpi::validModSetting(kPitch,65536));
 // Mod Spring cannot move a discrete selector, and Level keeps its two sources.
 assert(MusicalSpi::validModSetting(kSpringRoutes+MusicalSpi::Decay,0)&&!MusicalSpi::validModSetting(kSpringRoutes+MusicalSpi::ContactMode,0)&&!MusicalSpi::validModSetting(kSpringRoutes+MusicalSpi::OutputLevel,0)&&MusicalSpi::validModSetting(kSpringRoutes+MusicalSpi::OutputLevel,kNeutral));
 assert(signedWord(0)==-1&&signedWord(kNeutral)==0&&signedWord(65535)==1);
 puts("Mod Spring: weighted entry, centering, direction, release, bounce, hold, Rock and Shake kicks, and Pitch words passed");
}

// What the main board does after the synth stops without being asked to.
#include "../src/app/synth_recovery.h"
#include <cassert>
#include <initializer_list>
using namespace SynthRecovery;
int main(){
  for(auto c:{Cause::None,Cause::Link,Cause::Short,Cause::Heat,Cause::Power,Cause::Codec,Cause::Other,Cause::Load})assert(strlen(text(c))<=21);
  // A lost link: ask, wait, start again; playing clears the stop and keeps the reason.
  State s;assert(s.stage==Stage::Idle&&!s.stopped);
  s.fault(1000);assert(s.stopped&&s.stage==Stage::Ask&&s.stops==1);
  s.answer("running",1010);assert(s.cause==Cause::Link&&!strcmp(s.reason,"link")&&!s.due(1309)&&s.due(1310));
  s.starting();s.started(true,1500);assert(!s.stopped&&s.stage==Stage::Idle&&!strcmp(s.reason,"link"));
  // Failing again soon backs off, then stays off.
  s.fault(2000);s.answer(nullptr,2000);assert(!s.due(3999)&&s.due(4000));s.starting();s.started(false,4100);
  assert(s.stopped&&!s.due(9099)&&s.due(9100));s.starting();s.started(false,9200);assert(s.stage==Stage::Idle&&s.stopped);
  // The player's own start begins afresh.
  s.started(true,10000);assert(!s.stopped&&!s.attempts);
  // A minute of playing forgets earlier attempts.
  s.fault(11000);s.answer(nullptr,11000);s.starting();s.started(true,11400);assert(s.attempts==1);
  s.fault(11400+kStableMs);s.answer(nullptr,80000);assert(s.due(80300)&&!s.attempts);
  // Output protection is never restarted automatically, and says so.
  for(const char* r:{"output_short","output_overtemperature","output_power_or_protection","route_power_timeout"}){
    State p;p.fault(5);p.answer(r,6);assert(p.stopped&&p.stage==Stage::Idle&&protective(p.cause)&&!strcmp(p.reason,r)&&!p.due(100000));}
  // An audio chip that stopped answering is tried again.
  {State p;p.fault(5);p.answer("dac_lost",6);assert(p.cause==Cause::Codec&&p.due(306));}
  // Other work on the link postpones the restart; a wanted stop ends it.
  {State p;p.fault(0);p.answer(nullptr,0);p.defer(200);assert(!p.due(499)&&p.due(500));p.cancel();assert(!p.stopped&&!p.due(9999));}
  {State p;p.fault(0);p.answer(nullptr,0);p.starting();p.defer(400);assert(!p.restarting&&p.due(2400));}
  {State p;p.fault(100);p.answer(nullptr,0xffffffffu-100);assert(!p.due(0xffffffffu)&&p.due(200));} // millis() wraps.
  // A failed sound load starts again too, unless the output says it protected itself.
  {State p;p.loadFailed(0);p.answer("running",0);assert(p.stopped&&p.cause==Cause::Load&&!strcmp(p.reason,"sound_load")&&p.due(300));
   p.starting();p.started(true,400);assert(!p.stopped&&p.stops==1);}
  {State p;p.loadFailed(0);p.answer("output_short",0);assert(p.cause==Cause::Short&&p.stage==Stage::Idle);}
  // It does not relabel a stop already being handled, nor count it twice.
  {State p;p.fault(0);p.loadFailed(5);assert(p.cause==Cause::Link&&p.stops==1);}
  // Off is only wrong when the player had the synth on.
  {State p;assert(!p.expected(false,false,true)&&p.expected(true,false,false));
   assert(p.expected(false,true,true)&&!p.expected(true,true,false));
   p.fault(0);assert(p.expected(false,false,false));p.cancel();assert(!p.expected(false,false,false));}
  // The pop-up: once when it plays again, once when it will not; never for the player's own start or stop.
  {auto& a=Alerts::latest;a={};
   State p;p.fault(0);p.answer(nullptr,0);assert(!a.serial);p.starting();p.started(true,400);assert(a.serial==1&&a.code==21);
   p.fault(500);p.answer("output_short",500);assert(a.serial==2&&a.code==12);p.started(true,900);assert(a.serial==2);p.cancel();assert(a.serial==2);}
  {auto& a=Alerts::latest;a={};
   State p;p.fault(0);p.answer(nullptr,0);for(unsigned i=0;i<kAttempts;++i){assert(!a.serial);p.starting();p.started(false,i);}assert(a.serial==1&&a.code==11);}
  // Every code is listed once, in order, and fits the box; each cause has both of its own.
  {unsigned last=0;for(const auto& e:Alerts::kEntries){assert(e.code>last&&strlen(e.title)<=17&&strlen(e.detail)<=17);last=e.code;}}
  for(unsigned c=1;c<=unsigned(Cause::Load);++c)assert(Alerts::entry(uint8_t(Alerts::SynthStopped+c)).code&&Alerts::entry(uint8_t(Alerts::SynthRestarted+c)).code);
  assert(!Alerts::entry(255).code);
}

#include <cassert>
#include "../src/update/automatic_charge.h"
#include "../src/update/battery_status.h"
#include "../src/synth/protocol.h"
int main(){
 AutomaticCharge::Policy policy;
 policy.accept(1,0xfffffff0);
 assert(policy.target(10,true,2800)==1);
 assert(policy.target(10,true,4200)==1); // Let the hardware complete its taper.
 assert(policy.target(10,true,4250)==1);
 assert(!policy.target(10,true,4251)&&!policy.target(10,true,2799));
 assert(!policy.target(10,false,4200)&&!policy.target(1000,true,4200));
 policy.accept(4,1000);assert(!policy.target(1000,true,3970));
 policy.accept(0,1000);assert(!policy.target(1000,true,3970));

 using namespace BatteryStatus;
 Cache c;assert(c.sample(0).percent==-1);
 c.accept(encode(72,true,true),0xfffffff0u);auto s=c.sample(5);assert(s.percent==72&&s.chargeKnown&&s.charging);
 assert(c.sample(uint32_t(0xfffffff0u+5000)).percent==-1);
 assert(!valid(101)&&!valid(kCharging|50)&&!valid(1024));
 c.accept(encode(0,true,false),10);assert(c.sample(10).percent==0&&!c.sample(10).charging);
 c.accept(101,11);assert(c.sample(11).percent==0);
 c.accept(encode(kUnknown,false,false),12);assert(c.sample(12).percent==-1&&!c.sample(12).chargeKnown);
 for(unsigned step=0;step<=16;++step)for(unsigned serial:{0u,255u}){
  const auto packed=withVolume(encode(72,true,true),step,serial);assert(valid(packed));
  c.accept(packed,20);const auto sample=c.sample(21);assert(sample.percent==72&&sample.charging&&unsigned(sample.volumeStep)==step&&sample.volumeSerial==serial);
 }
 assert(!valid(withVolume(50,17,0))&&!valid(withVolume(50,6,0)|(1u<<28)));
 // The headphone route travels with the rocker level it applies to.
 assert(!valid(50|kHeadphones)&&valid(withVolume(50,6,0,false,true)));
 c.accept(withVolume(encode(72,true,false),6,7,true,true),24);
 {const auto sample=c.sample(24);assert(sample.headphones&&sample.muted&&sample.volumeStep==6&&sample.volumeSerial==7&&sample.percent==72);}
 c.accept(withVolume(encode(72,true,false),6,8),25);assert(!c.sample(25).headphones);
 // A depleted-cell flag needs a known percentage and survives the volume fields.
 assert(!(encode(kUnknown,true,false,true)&kEmpty)&&!valid(kUnknown|kEmpty));
 {const auto empty=withVolume(encode(2,true,false,true),6,9);assert(valid(empty));
  c.accept(empty,21);const auto sample=c.sample(21);assert(!sample.depleted&&sample.percent==2&&sample.volumeStep==6);
  c.accept(withVolume(encode(2,true,false),6,9),21);assert(!c.sample(21).depleted);}
 assert(!valid(kUnknown|kDepleted));
 c.accept(withVolume(encode(2,true,false)|kDepleted,6,9),22);assert(c.sample(22).depleted);
 // No battery: percentage unknown, carried beside the volume.
 assert(!valid(50|kAbsent)&&valid(kUnknown|kChargeKnown|kAbsent));
 c.accept(withVolume(kUnknown|kChargeKnown|kAbsent,6,9),22);assert(c.sample(22).absent&&c.sample(22).percent==-1&&c.sample(22).volumeStep==6&&!c.sample(6000).absent);
 c.accept(withVolume(50,6,3,true),21);assert(!c.sample(21).absent);assert(c.sample(21).muted&&c.sample(21).volumeStep==6);
 assert(!valid(50|kMuted));
 c.accept(encode(50,true,false),22);assert(c.sample(22).volumeStep==-1); // Existing audio image has no volume field.
 c.accept(withVolume(50,6,255),23);assert(c.sample(5023).volumeStep==-1);
 // The gauge rate rides beside the word and needs a known percentage.
 c.accept(encode(60,true,true),30,82);assert(c.sample(30).rate==82&&rateTenthsPerHour(82)==170&&rateTenthsPerHour(-49)==-101);
 c.accept(encode(kUnknown,false,false),31,82);assert(c.sample(31).rate==kRateUnknown);
 c.accept(encode(60,true,true),32);assert(c.sample(32).rate==kRateUnknown);
 c.accept(encode(60,true,true),33,-12);assert(c.sample(5032).rate==-12&&c.sample(5033).rate==kRateUnknown);
 MusicalSpi::Frame frame;frame.count=1;frame.events[0].kind=MusicalSpi::BatteryInput;frame.events[0].value=encode(100,true,true);MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].kind=MusicalSpi::ChargeBudget;frame.events[0].value=3;MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].value=4;MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));
 const auto grant=AutomaticCharge::encode(330);
 policy.accept(grant,1000);assert(AutomaticCharge::inputMa(policy.target(1010,true,3970))==330);
 frame.events[0].value=grant;MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].value=AutomaticCharge::encode(3001);MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));
 frame.events[0].kind=MusicalSpi::BatteryInput;
 frame.events[0].value=withVolume(encode(80,true,false),16,255);MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].value=withVolume(encode(80,true,false),16,255,true,true);MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].value=101;MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));
 frame.events[0].value=encode(60,true,true);frame.events[0].pressure=uint16_t(int16_t(-49));MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].pressure=uint16_t(kRateUnknown);MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));
 frame.events[0].velocity=1;MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));
}

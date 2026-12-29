#include "../src/sampler/rack_record.h"
#include <cassert>
#include <cstdio>
#include <vector>

// A sampler sound's effects rack as its file stores it.
int main(){
  using namespace Sampler;
  MusicalSpi::FxRack rack;                       // The default rack: nothing in the order.
  uint8_t record[kRackBytes];
  encodeRack(rack,record);
  MusicalSpi::FxRack back;back.order[0]=4;
  assert(decodeRack(record,back)&&back.order[0]==0&&!memcmp(back.values,rack.values,sizeof(rack.values))&&!memcmp(back.steps,rack.steps,sizeof(rack.steps)));

  // An order, changed values and two connections come back as they went in.
  rack.order[0]=7;rack.order[1]=2;rack.values[1][0]=41000;rack.steps[3]=1234;
  rack.routes[0][0]=6000;rack.routes[SynthFx::kTargets-1][SynthFx::kSources-1]=-4000;
  assert(rackConnections(rack)==2);
  encodeRack(rack,record);
  assert(record[0]=='R'&&record[1]==1&&record[2]==2&&record[4]==7&&record[5]==2&&record[6]==0);
  assert(record[172]==SynthFx::kTargetIds[0]&&record[173]==uint8_t(SynthFx::sourceOf(0)));
  back={};
  assert(decodeRack(record,back));
  assert(!memcmp(back.order,rack.order,sizeof(rack.order))&&back.values[1][0]==41000&&back.steps[3]==1234);
  assert(back.routes[0][0]==6000&&back.routes[SynthFx::kTargets-1][SynthFx::kSources-1]==-4000&&rackConnections(back)==2);

  const auto sealed=[&](std::vector<uint8_t> bytes){const uint32_t crc=crc32(bytes.data(),kRackBytes-4);for(unsigned n=0;n<4;++n)bytes[kRackBytes-4+n]=uint8_t(crc>>(8*n));return bytes;};
  std::vector<uint8_t> good(record,record+kRackBytes);
  // Damage, a later version and an order no rack can have are refused, and what was there stays.
  MusicalSpi::FxRack kept;kept.order[0]=5;
  {auto bad=good;bad[20]^=1;assert(!decodeRack(bad.data(),kept)&&kept.order[0]==5);}
  {auto later=good;later[1]=2;later=sealed(later);assert(!decodeRack(later.data(),kept)&&kept.order[0]==5);}
  {auto twice=good;twice[5]=7;twice=sealed(twice);assert(!decodeRack(twice.data(),kept));}      // The same effect in two slots.
  {auto gap=good;gap[4]=0;gap=sealed(gap);assert(!decodeRack(gap.data(),kept));}                // An effect after an empty slot.
  // A connection to a control this firmware does not have is left out; the rest still load.
  {auto unknown=good;unknown[172]=250;unknown=sealed(unknown);MusicalSpi::FxRack partial;assert(decodeRack(unknown.data(),partial)&&rackConnections(partial)==1&&partial.order[0]==7);}
  // More connections than the record holds: the first nine are stored.
  MusicalSpi::FxRack busy;for(unsigned t=0;t<12;++t)busy.routes[t][0]=1000;
  encodeRack(busy,record);assert(record[2]==kRackConnections);assert(decodeRack(record,back)&&rackConnections(back)==kRackConnections);
  std::puts("Sampler rack record: round trip, damage, later versions, unknown connections and the nine-connection limit passed.");
}

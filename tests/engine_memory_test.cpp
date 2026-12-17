#include "../firmware/audio/HexBoard_Audio/src/synth/engine_memory.h"
#include "../src/sampler/sram_placement.h"
#include <vector>
#include <map>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>
#include <iostream>
int main() {
  using namespace EngineMemory;
  using Region=std::pair<uintptr_t,uintptr_t>;
  const std::vector<std::vector<Region>> layouts={
    {{0x20050000u,0x2007f000u}},
    {{0x2002c000u,0x2007f000u}},
    {{0x2003e000u,0x20066000u},{0x20067800u,0x2007f000u}}, // Physical's freed delay pool, pinned card/I2S buffers.
    {{0x2002c000u,0x2002d000u},{0x2003e000u,0x20066000u},{0x20067800u,0x2007f000u}}, // An earlier small hole cannot absorb the prefix.
    {{0x20030000u,0x20039000u}},
    {{0x20030000u,0x20060000u}},
    {{0x20081000u,0x200b0000u}},
    {{0x20008000u,0x20038000u}}, // Exhaustion releases held lower blocks.
    {{0x2002c000u,0x2003c000u},{0x20040000u,0x2007f000u}}, // Smaller kernel fits a pinned lower hole first.
  };
  for(unsigned i=0;i<layouts.size();++i){
    auto free=layouts[i];std::map<void*,Region> held;unsigned calls=0;
    auto allocate=[&](size_t bytes)->void* {
      ++calls;const size_t size=(bytes+16+15)&~size_t(15);
      for(auto& block:free)if(block.second-block.first>=size){const auto at=block.first;block.first+=size;auto* result=reinterpret_cast<void*>(at+16);held[result]={at,at+size};return result;}
      return nullptr;
    };
    auto coalesce=[&](){std::sort(free.begin(),free.end());
      for(unsigned n=0;n+1<free.size();)if(free[n].second==free[n+1].first){free[n].second=free[n+1].second;free.erase(free.begin()+n+1);}else ++n;
    };
    auto resize=[&](void* p,size_t bytes)->void* {
      ++calls;const auto it=held.find(p);assert(it!=held.end());const size_t size=(bytes+16+15)&~size_t(15);
      if(size>it->second.second-it->second.first)return nullptr;
      free.push_back({it->second.first+size,it->second.second});it->second.second=it->second.first+size;coalesce();return p;
    };
    auto release=[&](void* p){const auto it=held.find(p);assert(it!=held.end());free.push_back(it->second);held.erase(it);coalesce();};
    const size_t bytes=i==8?55000:0x23800;
    auto* result=Sampler::upperSramArena(bytes,allocate,resize,release);
    assert(bool(result)==(i<4||i==8));assert(calls<=3&&held.size()==unsigned(result!=nullptr));
    if(result){assert(Sampler::upperSram(result,bytes));release(result);}
    if(i==2){
      // The two upper spans fit both blocks, but placing the smaller block
      // first consumes the only span that fits the large voice workspace.
      auto* small=Sampler::upperSramArena(55000,allocate,resize,release);
      auto* large=Sampler::upperSramArena(0x23800,allocate,resize,release);
      assert(small&&!large);release(small);
      large=Sampler::upperSramArena(0x23800,allocate,resize,release);
      small=Sampler::upperSramArena(55000,allocate,resize,release);
      assert(large&&small);release(small);release(large);
    }
    free.erase(std::remove_if(free.begin(),free.end(),[](auto p){return p.first==p.second;}),free.end());
    assert(held.empty()&&free==layouts[i]);
  }
  assert(!Sampler::upperSram(reinterpret_cast<void*>(0x2007fff0u),32));
  assert(!Sampler::upperSram(reinterpret_cast<void*>(0x20050000u),std::numeric_limits<size_t>::max()));
  assert(!allocate(16));
  for (unsigned repeat=0; repeat<20; ++repeat) {
    begin(Code::Physical);
    assert(physicalOwned() && usedBytes()==kBytes);
    void* spare=allocate(1024);assert(spare && owns(spare));
    assert(!owns(storage) && !allocate(capacity()));release(spare);
    memset(storage, 0xAA, kBytes); // Simulate an engine filling its entire state.
    end();
    // Wavetable and Sampler own only their code images
    // (none on host); the rest of the region is their pool.
    for(const auto code:{Code::Wavetable,Code::Sampler}){
      begin(code);
      assert(!physicalOwned()&&!codeBytes());void* block=allocate(1024);assert(block&&owns(block));release(block);
      end();
    }
    begin(Code::None);
    assert(!physicalOwned() && !usedBytes() && !allocate(0));
    assert(!allocate(std::numeric_limits<size_t>::max()));
    void* a=allocate(1024);void* b=allocate(2048);void* c=allocate(1024);
    assert(a && b && c && owns(a) && allocationSize(b)>=2048);
    assert(reinterpret_cast<uintptr_t>(a)%alignof(std::max_align_t)==0);
    memset(a, 0x35, 1024);memset(c, 0x51, 1024);
    release(b);void* replacement=allocate(2048);assert(replacement==b);
    assert(static_cast<unsigned char*>(a)[1023]==0x35 && static_cast<unsigned char*>(c)[1023]==0x51);
    release(a);release(c);release(replacement);
    assert(!allocationCount() && !usedBytes());
    void* whole=allocate(capacity()-2*sizeof(std::max_align_t));
    assert(whole);assert(!allocate(capacity()));release(whole);
    end();assert(!owns(a));
  }
  std::cout<<"Engine workspace ownership, alignment, exhaustion, reuse and coalescing passed; capacity="<<kBytes<<'\n';
}

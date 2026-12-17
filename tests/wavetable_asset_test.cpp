#include "audio_worker.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/wavetable_store.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/wavetable_engine.h"
#include <vector>
#include <fstream>
#include <cassert>
#include <cstdlib>
#include <cmath>
#include <iostream>
namespace {unsigned outstanding=0,allocations=0;bool fail=false;}
#include "../firmware/audio/HexBoard_Audio/src/synth/synth_memory.h"
void* SynthMemory::allocate(size_t n){++::allocations;auto* p=fail?nullptr:malloc(n);::outstanding+=p!=nullptr;return p;}
void* SynthMemory::allocateWith(size_t n,uint32_t flags){assert(flags==1);return SynthMemory::allocate(n);}
void SynthMemory::release(void* p){if(p){assert(::outstanding);--::outstanding;free(p);}}
using namespace AudioUpdateProtocol;
int main(int argc,char** argv){
 assert(argc==2);std::ifstream input(argv[1],std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});assert(WavetableAsset::valid(bytes.data(),bytes.size()));const uint32_t id=WavetableAsset::u32(bytes.data()+12);
 std::vector<uint8_t> bank(WavetableAsset::kPayload);
 auto readBank=[&](size_t limit,uint32_t crc){
   size_t position=0;
   return WavetableAsset::readBank([&](uint8_t* out,size_t count){
     assert(count<=512);
     if(position+count>limit)return false;
     memcpy(out,bytes.data()+position,count);position+=count;return true;
   },crc,bank.data());
 };
 assert(readBank(bytes.size(),id)&&!memcmp(bank.data(),bytes.data()+32,bank.size()));
 assert(!readBank(bytes.size()-1,id)&&!readBank(bytes.size(),id^1u));
 assert(WavetableStore::validateSelected(0)&&WavetableStore::loadSelected(bank.data())&&!outstanding);
 auto command=[](Frame in,Frame& out){out={};return WavetableStore::command(in,out);};Frame in,out;
 in.op=TableBegin;in.arg0=bytes.size()-1;assert(command(in,out)==BadSize&&!outstanding);
 auto begin=[&](){Frame f;f.op=TableBegin;f.arg0=bytes.size();f.arg1=WavetableAsset::checksum(bytes.data(),bytes.size());return command(f,out);};
 auto write=[&](unsigned start){for(unsigned at=start;at<bytes.size();){Frame f;f.op=TableData;f.arg0=at;f.length=std::min<size_t>(256,bytes.size()-at);memcpy(f.data,bytes.data()+at,f.length);assert(command(f,out)==Ok&&out.arg0==at+f.length);if(at==0){assert(command(f,out)==Ok&&out.arg0==f.length);f.data[0]^=1;assert(command(f,out)==BadOffset);}at+=f.length;}};
 assert(begin()==Ok);in={};in.op=TableCommit;assert(command(in,out)==NotReady);write(0);assert(command(in,out)==Ok&&out.arg0==id&&outstanding==1);assert(WavetableStore::selectedCrc()==id);
 assert(WavetableStore::checkDurable(0,false)&&!WavetableStore::checkDurable(id,true)&&WavetableStore::selectedCrc()==id);
 assert(begin()==Ok);write(0);in={};in.op=TableCommit;in.arg0=1;
 assert(command(in,out)==NotReady&&WavetableStore::selectedCrc()==id&&outstanding==1);
 assert(begin()==Ok);in={};in.op=TableSelect;in.arg0=id;assert(command(in,out)==NotReady);WavetableStore::abort();assert(outstanding==1&&WavetableStore::selectedCrc()==id);
 fail=true;assert(begin()==NoMemory&&outstanding==1);fail=false;
 // Corrupt data never replaces the published table, even with a valid transfer CRC.
 bytes[32]^=1;assert(begin()==Ok);write(0);in={};in.op=TableCommit;assert(command(in,out)==BadCrc&&WavetableStore::selectedCrc()==id&&outstanding==1);bytes[32]^=1;
 // Guard corruption is rejected even when both CRC layers are recomputed.
 bytes[32+2048]^=1;const uint32_t badCrc=WavetableAsset::checksum(bytes.data()+32,bytes.size()-32);
 for(unsigned i=0;i<4;++i)bytes[12+i]=uint8_t(badCrc>>(8*i));
 assert(!WavetableAsset::valid(bytes.data(),bytes.size()));assert(begin()==Ok);write(0);in={};in.op=TableCommit;assert(command(in,out)==BadCrc&&WavetableStore::selectedCrc()==id&&outstanding==1);
 bytes[32+2048]^=1;for(unsigned i=0;i<4;++i)bytes[12+i]=uint8_t(id>>(8*i));
 in={};in.op=TableSelect;in.arg0=id+1;assert(command(in,out)==NotReady&&WavetableStore::selectedCrc()==id);
 {AudioWorker worker(WavetableEngine::worker);using namespace WavetableSynth;auto& p=WavetableEngine::patch();p=initial();p.parameters[TableLow]=id&65535;p.parameters[TableHigh]=id>>16;p.parameters[WavetableSynth::Frame]=0;p.parameters[Unison]=0;p.parameters[FrameSpread]=0;p.parameters[AmpAttack]=0;p.parameters[AmpSustain]=65535;p.parameters[PhaseMode]=optionValue(PhaseMode,1);p.routes[0]={};
  assert(WavetableEngine::begin());MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.value=MusicalSpi::logHzForHz(440);e.velocity=127;WavetableEngine::event(e);double energy=0;unsigned crossings=0;float previous=0;const unsigned before=allocations;
  for(unsigned block=0;block<100;++block){const auto* audio=WavetableEngine::render();for(unsigned f=0;f<128;++f){const float x=audio[f*2]/2147483648.f;if(block>10){energy+=x*x;if(previous<=0&&x>0)++crossings;}previous=x;}}
  assert(energy>1&&crossings>100&&crossings<125&&allocations==before);
  // The second reader follows the selected imported bank without allocating a bank.
  p.parameters[Osc2Shape]=optionValue(Osc2Shape,Osc2Table);
  p.parameters[Osc2Level]=30000;
  p.parameters[PhaseMod]=8000;
  for(unsigned block=0;block<32;++block){
    p.parameters[WavetableSynth::Frame]=uint16_t(block*2114);
    assert(WavetableEngine::render());
  }
  assert(allocations==before && WavetableStore::selectedCrc()==id);
  const unsigned resident=outstanding;
  assert(WavetableEngine::stageTable(0,nullptr)&&outstanding==resident+1&&WavetableStore::selectedCrc()==id);
  assert(!WavetableEngine::resumeTable(id^1u,nullptr)&&WavetableStore::selectedCrc()==id);
  assert(WavetableEngine::resumeTable(id,nullptr)&&outstanding==resident&&WavetableStore::selectedCrc()==id);
  fail=true;assert(!WavetableEngine::stageTable(0,nullptr)&&WavetableEngine::resumeTable(id,nullptr));fail=false;
  assert(WavetableEngine::stageTable(0,nullptr)&&WavetableEngine::resumeTable(0,nullptr));
  assert(outstanding==resident&&WavetableStore::selectedCrc()==0);
  const unsigned swapAllocations=allocations;
  assert(WavetableEngine::stageTable(0,nullptr)&&WavetableEngine::resumeTable(0,nullptr)&&allocations==swapAllocations);
  assert(!WavetableEngine::stageTable(id,nullptr)&&WavetableEngine::resumeTable(0,nullptr)&&outstanding==resident);
  WavetableEngine::stop();
 }
 WavetableStore::clear();assert(!outstanding);std::cout<<"Wavetable asset: Sync spectral output, checked upload/rollback, ownership, custom renderer pitch and allocation-free playback passed.\n";
}

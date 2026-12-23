#pragma once
#include "../src/app/sound_editor.h"
#include "../src/synth/dsp_budget.h"
#include <cmath>
#include <vector>

// A sound the editor can work on without a board: the Wavetable patch and rack
// with the same validation and DSP admission main applies.
struct FakeSound : SoundEditor::Host {
  WavetableSynth::Patch patch=WavetableSynth::initial();
  MusicalSpi::FxRack effects;
  SoundEditor::Sources in;
  bool rejected=false,busy=false,knowsFrames=true,keys=false;
  uint32_t seed=7;
  unsigned edits=0,rackEdits=0;
  bool fits(const WavetableSynth::Patch& p,const MusicalSpi::FxRack& r){
    const bool ok=DspBudget::accepts(DspBudget::cost(patch,effects),DspBudget::cost(p,r));
    rejected|=!ok;return ok;
  }
  uint32_t word(unsigned id)override{return WavetableSynth::word(patch,id);}
  unsigned routes()override{return WavetableSynth::routeExtent(patch);}
  bool edit(unsigned id,uint32_t value)override{
    auto next=patch;
    if(busy||id>=WavetableSynth::kEdits||!WavetableSynth::setWord(next,id,value)||!WavetableSynth::valid(next)||
       WavetableSynth::tableCrc(next)!=WavetableSynth::tableCrc(patch)||!fits(next,effects))return false;
    patch=next;++edits;return true;
  }
  bool route(unsigned slot,unsigned key,int32_t depth)override{
    auto next=patch;if(busy||!WavetableSynth::setRoute(next,slot,key,depth)||!fits(next,effects))return false;
    patch=next;++edits;return true;
  }
  bool apply(const MusicalSpi::FxRack& next){
    if(busy||!MusicalSpi::validFxValues(next)||!MusicalSpi::validFxOrder(MusicalSpi::fxOrder(next))||
       !SynthFx::validRoutes([&](unsigned t,unsigned s){return next.routes[t][s];})||!fits(patch,next))return false;
    effects=next;++rackEdits;return true;
  }
  bool setFx(unsigned row,unsigned column,uint16_t value)override{auto next=effects;next.values[row][column]=value;return apply(next);}
  unsigned fxReads=0;
  bool setFxRoute(unsigned target,unsigned source,int32_t depth)override{auto next=effects;next.routes[target][source]=depth;return apply(next);}
  bool setFxOrder(const uint8_t* order)override{auto next=effects;for(unsigned i=0;i<SynthFx::kSlots;++i)next.order[i]=order[i];return apply(next);}
  const MusicalSpi::FxRack& rack() override{++fxReads;return effects;}
  bool setRack(const MusicalSpi::FxRack& next)override{return apply(next);}
  bool budgetRejected()override{const bool was=rejected;rejected=false;return was;}
  unsigned load()override{return DspBudget::cost(patch,effects)*100/DspBudget::kLimitUs;}
  SoundEditor::Sources sources()override{return in;}
  const char* name()override{return "Glass Harp";}
  // Basic Shapes: sine, triangle, saw and square across the sixteen frames.
  bool frame(unsigned index,int8_t* samples)override{
    if(!knowsFrames)return false;
    const float x=3.f*float(index)/15.f;const unsigned a=x>=3?2:unsigned(x);const float t=x-float(a);
    for(unsigned i=0;i<32;++i){
      const float p=float(i)/32.f;
      const float shapes[4]={std::sin(6.2831853f*p),p<.25f?4*p:p<.75f?2-4*p:4*p-4,2*p-1,p<.5f?1.f:-1.f};
      samples[i]=int8_t(std::lround(127*(shapes[a]+(shapes[a+1]-shapes[a])*t)));
    }
    return true;
  }
  // The attack that plays: a decay whose length tells the shapes and recordings apart.
  unsigned attackPictures=0;
  bool attackShape(uint8_t* peaks)override{
    if(!knowsFrames)return false;
    using namespace WavetableSynth;const unsigned shape=option(TransientShape,patch.parameters[TransientShape]);
    const float span=4.f+float(shape==3?attackCrc(patch)%64:shape*8);
    for(unsigned i=0;i<MusicalSpi::kAttackShapeColumns;++i)peaks[i]=uint8_t(std::lround(255*std::exp(-float(i)/span)));
    ++attackPictures;return true;
  }
  uint32_t random()override{seed=seed*1664525u+1013904223u;return seed>>8;}
  // Installed assets: tables then attacks, as the board's indexes list them.
  std::vector<SoundEditor::Asset> tables,attacks;bool assetsKnown=true,changing=false;unsigned assetLoads=0;
  int assets(unsigned kind)override{return !assetsKnown?-1:int(kind==1?tables.size():attacks.size());}
  bool asset(unsigned kind,unsigned index,SoundEditor::Asset& out)override{const auto& list=kind==1?tables:attacks;if(!assetsKnown||index>=list.size())return false;out=list[index];return true;}
  int findAsset(unsigned kind,uint32_t crc,unsigned descriptor)override{
    if(!assetsKnown)return -1;const auto& list=kind==1?tables:attacks;
    for(unsigned i=0;i<list.size();++i)if(list[i].crc==crc&&(kind==1||list[i].descriptor==descriptor))return int(i);return -2;
  }
  // Applies at once here; the board fades through it.
  bool useAssets(uint32_t table,unsigned descriptor,uint32_t crc)override{
    using namespace WavetableSynth;auto next=patch;
    next.parameters[TableLow]=uint16_t(table);next.parameters[TableHigh]=uint16_t(table>>16);
    next.parameters[AttackFrames]=uint16_t(descriptor);next.parameters[AttackCrcLow]=uint16_t(crc);next.parameters[AttackCrcHigh]=uint16_t(crc>>16);
    // As the board: a new recording plays as the custom attack; without one, a custom attack falls back to the click.
    if(descriptor&&(descriptor!=patch.parameters[AttackFrames]||crc!=attackCrc(patch)))next.parameters[TransientShape]=optionValue(TransientShape,3);
    else if(option(TransientShape,next.parameters[TransientShape])==3)next.parameters[TransientShape]=optionValue(TransientShape,0);
    if(busy||!valid(next))return false;patch=next;++assetLoads;return true;
  }
  bool assetBusy()override{return changing;}
  unsigned turn=0;unsigned boardTurn()override{return turn;}
  bool keyControls()override{return keys;}
  void setKeyControls(bool on)override{keys=on;}
};

// A SkyBow sound the editor can work on without a board: Physical Strings'
// words, matrix and rack with the validation and DSP admission main applies.
#include "../src/synth/physical_words.h"
struct FakeBow : FakeSound {
  PhysicalWords::Sound strings;
  PhysicalMatrix::Patch matrix;
  unsigned recording=0;  // The Sample exciter: 0 none on the board, 1 there, 2 playing.
  unsigned bowEdits=0,matrixEdits=0;
  DspBudget::Strings view(const PhysicalWords::Sound& s,const MusicalSpi::FxRack& r,const PhysicalMatrix::Patch& m,bool sampled){
    return {s.parameters,s.settings,s.routes,s.tilt,s.modulation,s.controllers,&r,false,sampled,&m};
  }
  unsigned cost(){return DspBudget::cost(view(strings,effects,matrix,recording==2));}
  bool admit(unsigned after){const bool ok=DspBudget::accepts(cost(),after);rejected|=!ok;return ok;}
  SoundEditor::Engine engine()override{return SoundEditor::Engine::SkyBow;}
  uint32_t bow(unsigned id)override{return PhysicalWords::word(strings,id);}
  bool setBow(unsigned id,uint32_t value)override{
    if(busy||!PhysicalWords::valid(id,value))return false;
    auto next=strings;PhysicalWords::put(next,id,value);
    if(!admit(DspBudget::cost(view(next,effects,matrix,recording==2))))return false;
    strings=next;++bowEdits;return true;
  }
  const PhysicalMatrix::Patch& bowMatrix()override{return matrix;}
  bool setBowMatrix(const PhysicalMatrix::Patch& next)override{
    if(busy||!next.valid()||!admit(DspBudget::cost(view(strings,effects,next,recording==2))))return false;
    matrix=next;++matrixEdits;return true;
  }
  unsigned bowSample()override{return recording;}
  bool setBowSample(bool on)override{
    if(busy||!recording||!admit(DspBudget::cost(view(strings,effects,matrix,on))))return false;
    recording=on?2:1;return true;
  }
  bool applyRack(const MusicalSpi::FxRack& next){
    if(busy||!MusicalSpi::validFxValues(next)||!MusicalSpi::validFxOrder(MusicalSpi::fxOrder(next))||
       !SynthFx::validRoutes([&](unsigned t,unsigned s){return next.routes[t][s];})||!admit(DspBudget::cost(view(strings,next,matrix,recording==2))))return false;
    effects=next;++rackEdits;return true;
  }
  bool setFx(unsigned row,unsigned column,uint16_t value)override{auto next=effects;next.values[row][column]=value;return applyRack(next);}
  bool setFxRoute(unsigned target,unsigned source,int32_t depth)override{auto next=effects;next.routes[target][source]=depth;return applyRack(next);}
  bool setFxOrder(const uint8_t* order)override{auto next=effects;for(unsigned i=0;i<SynthFx::kSlots;++i)next.order[i]=order[i];return applyRack(next);}
  bool setRack(const MusicalSpi::FxRack& next)override{return applyRack(next);}
  unsigned load()override{return cost()*100/DspBudget::kLimitUs;}
  const char* name()override{return "Wire Harp";}
};

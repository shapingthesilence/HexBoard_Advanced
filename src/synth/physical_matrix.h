#pragma once
#include "wavetable_patch.h"
#include "mod_spring.h"

// Stable addresses are physical control * 12 + physical source. Pitch is
// row 33. Rack cells follow the voices in the rack's own source order.
namespace PhysicalMatrix {
constexpr unsigned kColumns=Modulation::kPhysicalSources,kRack=34*kColumns;
// Coarse follows all released rack cells on disk. Compile it beside Pitch.
constexpr unsigned kCoarse=kRack+SynthFx::kTargets*SynthFx::kSources,kDetail=kCoarse+kColumns,kBody=kDetail+4*kColumns,kContour=kBody+4*kColumns,kKey=kContour+kColumns,kExtension=kKey+PhysicalPitch::kKeyRows,
    kCells=kExtension+PhysicalPitch::ExtensionCount*PhysicalPitch::kExtSources;
constexpr unsigned kRenderColumns=kColumns+1;
constexpr bool validCell(unsigned cell){
  return cell<kKey||(cell<kCells&&(cell>=kExtension||PhysicalPitch::keyTarget(cell-kKey)));
}
constexpr bool globalSource(unsigned s){
  for(unsigned source:SynthFx::kSourceIds)if(source==s)return true;
  return false;
}
constexpr bool rackCell(unsigned cell){return cell>=kRack&&cell<kCoarse;}
constexpr unsigned voiceCell(unsigned cell){
  if(cell>=kExtension)return PhysicalPitch::kKeyRows*kRenderColumns+cell-kExtension;
  if(cell>=kKey)return (cell-kKey)*kRenderColumns+Modulation::kPhysicalKey;
  const unsigned index=cell>=kCoarse?cell-kCoarse+kRack:cell;
  return index+index/kColumns;
}
constexpr unsigned kAssignments=48,kModifiers=WavetableSynth::kModifiers;
constexpr unsigned kCurveBase=kAssignments+3*kModifiers;
constexpr unsigned kWords=kCurveBase+WavetableSynth::kMatrixCurves*WavetableSynth::kCurveWords;
static_assert(kCells<1024&&kWords%4==0);
struct Patch {
  uint16_t words[kWords]={};
  // Each assignment encodes a 1-based curve above the ten cell bits.
  const uint16_t* modifier(unsigned i)const{return words+kAssignments+3*i;}
  const uint16_t* curve(unsigned i)const{return words+kCurveBase+i*WavetableSynth::kCurveWords;}
  bool empty()const{for(auto v:words)if(v)return false;return true;}
  bool valid()const{
    for(unsigned i=0;i<kAssignments;++i)if(words[i]){
      if(!validCell(words[i]&1023)||rackCell(words[i]&1023)||!(words[i]>>10)||(words[i]>>10)>4)return false;
      for(unsigned j=0;j<i;++j)if(words[j]&&(words[j]&1023)==(words[i]&1023))return false;
    }
    for(unsigned i=0;i<kModifiers;++i){
      const auto* m=modifier(i);
      if(!m[0]){if(m[1]||m[2])return false;continue;}
      // Cell plus one, physical source and curve, signed Q15 depth.
      if(!validCell(m[0]-1u)||(m[1]&15)>=kRenderColumns||(m[1]>>4)>4||m[2]==32768)return false;
      if(m[0]-1u>=kBody&&m[0]-1u<kContour&&!globalSource(m[1]&15))return false;
      if(rackCell(m[0]-1)&&(m[0]-1-kRack)/SynthFx::kSources!=WavetableSynth::kRackInputTarget&&
         WavetableSynth::rackSource(Modulation::fromPhysical(m[1]&15))<0)return false;
    }
    for(unsigned i=0;i<4;++i)if(!WavetableSynth::validCurve(curve(i)))return empty();
    return true;
  }
};
}

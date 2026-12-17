#include "../src/content/preview.h"

#include <cassert>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

#include "fixtures/preview/expected.h"
using namespace HexBoardContent;
static Preview preview;
std::vector<uint8_t> fixture(const char* name) {
  std::ifstream f(std::string("tests/fixtures/preview/") + name + ".hbs", std::ios::binary);
  assert(f.good());
  return {std::istreambuf_iterator<char>(f), {}};
}
void apply(unsigned type, const char* name) {
  auto b = fixture(name);
  assert(preview.apply(type, b.data(), b.size()));
}
int main() {
  bool seen[133] = {};
  for (unsigned index = 0; index < 140; ++index) {
    int key = hallKeyFromContent(index);
    if (index % 20 == 0) {
      assert(key == -1);
      continue;
    }
    assert(key >= 0 && key < 133 && !seen[key]);
    seen[key] = true;
    assert(contentKeyFromHall(key) == index);
  }
  assert(hallKeyFromContent(65) == 61 && hallKeyFromContent(140) == -1);
  preview.defaults();
  assert(preview.resolve(61).tones[0].pitch == 60);
  apply(3, "tuning");
  for (auto item :
       {std::make_pair("wicki", wickiPitches), std::make_pair("rotated", rotatedPitches),
        std::make_pair("mirrored", mirroredPitches)}) {
    apply(4, item.first);
    for (unsigned key = 0; key < 133; ++key) {
      auto resolved = preview.resolve(key);
      if (item.second[key] < 0 || item.second[key] > 127) {
        assert(!resolved.count);
        continue;
      }
      assert(resolved.count == 1);
      assert(std::abs(resolved.tones[0].pitch - item.second[key]) < 1e-5);
    }
  }
  apply(4, "wicki");
  const unsigned* colorExpectations[] = {mode0Colors, mode1Colors, mode2Colors, mode3Colors,
                                         mode4Colors, mode5Colors, mode6Colors, mode7Colors};
  for (unsigned mode = 0; mode < 8; ++mode) {
    std::string name = "mode" + std::to_string(mode);
    apply(5, name.c_str());
    for (unsigned key = 0; key < 133; ++key) {
      auto color = preview.resolve(key).color;
      assert(unsigned(color.hue) * 65536u + color.saturation * 256u + color.value ==
             colorExpectations[mode][key]);
    }
  }
  apply(5, "palette");
  apply(10, "scale");
  // Root changes scale membership/colors, never pitch. Lock only suppresses
  // out-of-scale notes; All Notes remains playable with lock enabled.
  char keyName[13];preview.keyLabel(keyName,sizeof(keyName));assert(!strcmp(keyName,"3"));preview.scaleOptions(0,false);
  unsigned muted=0;
  for(unsigned key=0;key<133;++key){const auto before=preview.resolve(key);preview.scaleOptions(0,true);const auto locked=preview.resolve(key);preview.scaleOptions(0,false);if(before.count&&!locked.count)++muted;}
  assert(muted>0);
  auto original=preview.resolve(61);preview.scaleOptions(1,false);auto shifted=preview.resolve(61);assert(shifted.tones[0].pitch==original.tones[0].pitch);preview.keyLabel(keyName,sizeof(keyName));assert(!strcmp(keyName,"1"));
  { // A tuning's Dynamic JI ratios: kept as stored, gone with the next tuning, and refused when malformed.
    const auto plain=fixture("tuning");auto with=plain;const uint8_t field[]={0x2d,12,0,JiRatios::kTable,2,'B','P',3,1,5,0,3,0,0,0};
    with.insert(with.end(),field,field+sizeof(field)-2);with[plain.size()+1]=10;
    assert(preview.apply(3,with.data(),with.size())&&preview.ratiosSize()==10&&!memcmp(preview.ratios(),field+3,10));
    auto bad=with;bad[plain.size()+3]=9;assert(!preview.apply(3,bad.data(),bad.size())&&preview.ratiosSize()==10);
    bad=plain;bad.insert(bad.end(),{0x2d,0,0});assert(!preview.apply(3,bad.data(),bad.size()));
    assert(preview.apply(3,plain.data(),plain.size())&&!preview.ratiosSize());
  }
  apply(3,"tuning");assert(preview.keyDegree()==1); // Same-tuning selections preserve the root.
  preview.scaleOptions(0,true);for(unsigned key=0;key<133;++key){auto v=preview.resolve(key);if(v.tones[0].pitch>=0&&v.tones[0].pitch<=127)assert(v.count);}
  preview.scaleOptions(3,false);apply(4,"wicki");apply(5,"palette");apply(10,"scale");
  apply(6, "map");
  assert(!preview.resolve(hallKeyFromContent(65)).count);
  auto direct = preview.resolve(hallKeyFromContent(66));
  assert(direct.count == 1 && direct.tones[0].pitch == 40 && direct.tones[0].channel == 9);
  auto chord = preview.resolve(hallKeyFromContent(67));
  assert(chord.count == 4 && chord.tones[0].pitch == 69 && chord.tones[3].pitch == 81);
  assert(preview.resolve(hallKeyFromContent(68)).color.hue == 2222);
  // Every truncation is rejected. Callers decode into staging, never live state.
  auto b = fixture("map");
  for (unsigned n = 0; n < b.size(); ++n) {
    static Preview staging;
    staging = preview;
    assert(!staging.apply(6, b.data(), n));
  }
  // Mutations exercise accepted as well as rejected paths under ASan/UBSan.
  for (auto item :
       {std::make_pair("tuning", 3), std::make_pair("wicki", 4), std::make_pair("palette", 5),
        std::make_pair("scale", 10), std::make_pair("map", 6)}) {
    auto original = fixture(item.first);
    for (unsigned offset = 0; offset < original.size(); ++offset) {
      auto mutated = original;
      mutated[offset] ^= 255;
      static Preview staging;
      staging = preview;
      if (staging.apply(item.second, mutated.data(), mutated.size()))
        for (unsigned key = 0; key < 133; ++key)
          staging.resolve(key);
    }
  }
  std::cout << "Current-app fixtures: 133 IDs, 19-EDO, transforms, palette, scale, Off, MIDI and "
               "chords\n";
}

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
  // Each tone carries its tuning degree and period for the note display:
  // middle C is degree 0 of period 4, and degrees have names.
  {
    const auto c = preview.resolve(61).tones[0];
    assert(c.degree == 0 && c.octave == 4 && preview.twelveEqual());
    char name[13];
    preview.degreeLabel(0, name, sizeof(name)); assert(!strcmp(name, "C"));
    preview.degreeLabel(10, name, sizeof(name)); assert(!strcmp(name, "Bb"));
    for (unsigned key = 0; key < 133; ++key) {
      const auto k = preview.resolve(key);
      if (!k.count) continue;
      const int note = int(std::lround(double(k.tones[0].pitch)));
      assert(k.tones[0].degree == unsigned(note % 12) && k.tones[0].octave == note / 12 - 1);
    }
  }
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
  { // Transposing moves the notes, and colors and scale membership go with them:
    // a key looks and plays as whichever key already had that note.
    preview.scaleOptions(1,true);assert(!preview.transpose());
    Key plain[133];for(unsigned key=0;key<133;++key)plain[key]=preview.resolve(key);
    for(const int by:{1,-1,5,-19}){
      unsigned matched=0;
      preview.transpose(by);
      for(unsigned a=0;a<133;++a){
        const auto moved=preview.resolve(a);
        preview.transpose(0);preview.scaleOptions(1,false);const auto before=preview.resolve(a);preview.transpose(by);const auto after=preview.resolve(a);preview.scaleOptions(1,true);
        if(before.count&&after.count)assert(std::abs(double(after.tones[0].pitch)-double(before.tones[0].pitch)-by*12.0/19)<1e-4);
        if(!moved.count)continue;
        for(unsigned b=0;b<133;++b)if(plain[b].count&&plain[b].tones[0].pitch==moved.tones[0].pitch){
          ++matched;assert(plain[b].color.hue==moved.color.hue&&plain[b].color.saturation==moved.color.saturation&&plain[b].color.value==moved.color.value&&plain[b].tones[0].degree==moved.tones[0].degree);}
      }
      assert(matched);
    }
    // Nineteen steps to the octave: the least range is more than five octaves.
    assert(preview.maxTranspose()==kLeastTranspose);
    preview.transpose(1000);assert(preview.transpose()==kLeastTranspose);preview.transpose(-1000);assert(preview.transpose()==-kLeastTranspose);
    // Keys moved past the ends of MIDI are silent and dark, locked or not; the rest are lit.
    for(const int by:{-127,-60,0,60,127})for(const bool lock:{false,true}){
      preview.transpose(by);preview.scaleOptions(1,lock);unsigned dark=0,lit=0;
      for(unsigned key=0;key<133;++key){
        const auto k=preview.resolve(key);preview.transpose(0);preview.scaleOptions(1,false);const auto home=preview.resolve(key);preview.transpose(by);preview.scaleOptions(1,lock);
        if(home.count){const double note=double(home.tones[0].pitch)+by*12.0/19;const bool plays=note>=0&&note<=127;
          assert(plays?k.color.value>0:!k.count&&!k.color.value);++(plays?lit:dark);}
      }
      assert(lit&&(std::abs(by)<127||dark));
    }
    preview.scaleOptions(1,true);
    preview.transpose(4);apply(3,"tuning");assert(preview.transpose()==4); // The same tuning keeps it.
    auto other=fixture("tuning");for(unsigned at=8;at+3<=other.size();at+=3+(other[at+1]|other[at+2]<<8))if(other[at]==2)other[at+3]^=0xff;
    assert(preview.apply(3,other.data(),other.size())&&!preview.transpose()); // Another starts untransposed.
    apply(3,"tuning");preview.scaleOptions(1,false);
  }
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
  // In 19 steps: no chord names, every degree within the tuning, and pitch
  // rising with period and degree. Two keys on one pitch share both.
  {
    assert(!preview.twelveEqual());
    unsigned tuned = 0;
    for (unsigned a = 0; a < 133; ++a) {
      const auto x = preview.resolve(a);
      if (!x.count) continue;
      ++tuned; assert(x.tones[0].degree < 19);
      for (unsigned b = 0; b < 133; ++b) {
        const auto y = preview.resolve(b);
        if (!y.count) continue;
        const int ax = x.tones[0].octave * 19 + x.tones[0].degree, by = y.tones[0].octave * 19 + y.tones[0].degree;
        assert((ax < by) == (double(x.tones[0].pitch) < double(y.tones[0].pitch)) && (ax == by) == (x.tones[0].pitch.q24 == y.tones[0].pitch.q24));
      }
    }
    assert(tuned > 60);
    char name[13]; preview.degreeLabel(18, name, sizeof(name)); assert(name[0]);
  }
  apply(6, "map");
  assert(!preview.resolve(hallKeyFromContent(65)).count);
  auto direct = preview.resolve(hallKeyFromContent(66));
  assert(direct.count == 1 && direct.tones[0].pitch == 40 && direct.tones[0].channel == 9);
  // A key that plays a fixed MIDI note has no tuning degree.
  assert(direct.tones[0].degree == kNoDegree);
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

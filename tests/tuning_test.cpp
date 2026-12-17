#include <cassert>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <vector>
#include "../src/content/tuning.h"
using namespace HexBoardContent;
std::vector<uint8_t> fixture(const char* name) {
  std::ifstream file(std::string("tests/fixtures/tuning/") + name + ".hbs", std::ios::binary);
  assert(file.good());
  return {std::istreambuf_iterator<char>(file), {}};
}
size_t field(const std::vector<uint8_t>& b, uint8_t tag) {
  for (size_t i=8; i+3<=b.size();) {
    const size_t size = b[i+1] | (b[i+2]<<8);
    if (b[i]==tag) return i+3;
    i += 3+size;
  }
  assert(false); return 0;
}
void near(double a, double b) { assert(std::abs(a-b) < .001); }
int main() {
  Tuning tuning;
  assert(!tuning.valid() && std::isnan(tuning.midiPitch(0)));
  for (const auto* name : {"12edo", "31edo", "bohlen-pierce", "unequal", "non-octave", "1024edo"}) {
    auto bytes = fixture(name);
    assert(tuning.decode(bytes.data(), bytes.size()) == TuningResult::Ok);
    near(tuning.midiPitch(0), 69);
    // Full positive/negative periods, including negative steps near boundaries.
    for (int step=-3000; step<=3000; ++step)
      near(tuning.centsFromReference(step + tuning.divisions()) - tuning.centsFromReference(step), tuning.periodCents());
    const auto divisions = tuning.divisions();
    const auto pitch = tuning.midiPitch(-13);
    for (size_t n=0; n<bytes.size(); ++n) {
      const auto result = tuning.decode(bytes.data(), n);
      // Optional trailing fields may end at valid boundaries; malformed partial
      // fields must not alter the previously accepted tuning.
      if (result != TuningResult::Ok) {
        assert(tuning.divisions()==divisions); near(tuning.midiPitch(-13), pitch);
      } else {
        assert(tuning.decode(bytes.data(),bytes.size())==TuningResult::Ok);
      }
    }
    // Every byte can be mutated without overreads (also run under ASan/UBSan).
    for (size_t n=0; n<bytes.size(); ++n) {
      auto bad = bytes; bad[n] ^= 0xff;
      tuning.decode(bad.data(),bad.size());
      assert(tuning.decode(bytes.data(),bytes.size())==TuningResult::Ok);
    }
  }
  auto edo=fixture("12edo");
  assert(tuning.decode(edo.data(),edo.size())==TuningResult::Ok);
  near(tuning.midiPitch(-9),60); near(tuning.midiPitch(3),72);
  auto bad=edo; bad[field(bad,0x20)]=3; // Ratio-list kind is not implemented upstream.
  assert(tuning.decode(bad.data(),bad.size())==TuningResult::UnsupportedKind);
  near(tuning.midiPitch(-9),60);
  bad=edo; bad.insert(bad.end(),{0x20,1,0,1});
  assert(tuning.decode(bad.data(),bad.size())==TuningResult::DuplicateField);
  bad=edo; const auto hz=field(bad,0x2b);
  bad[hz]=0;bad[hz+1]=0;bad[hz+2]=0x80;bad[hz+3]=0x7f;
  assert(tuning.decode(bad.data(),bad.size())==TuningResult::InvalidValue);
  auto unequal=fixture("unequal");
  assert(tuning.decode(unequal.data(),unequal.size())==TuningResult::Ok);
  assert(tuning.referenceDegree()==2 && tuning.defaultKeyDegree()==4);
  near(tuning.centsFromReference(1),90); near(tuning.centsFromReference(-1),701.9550009-1200);
  bad=unequal;const auto table=field(bad,0x2c);
  for(int n=0;n<4;++n)bad[table+4+n]=bad[table+n];
  assert(tuning.decode(bad.data(),bad.size())==TuningResult::InvalidValue);
  near(tuning.centsFromReference(1),90);
}

#pragma once
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
// Files as release 1.0 wrote them. Boards in players' hands hold these, so every
// later build must load them with the same meaning: never regenerate one to make
// a test pass.
inline std::vector<uint8_t> releaseFile(const char* name){
  char path[96];snprintf(path,sizeof(path),"tests/fixtures/release-1.0/%s",name);
  std::ifstream in(path,std::ios::binary);
  assert(in&&"A release file is missing");
  return {std::istreambuf_iterator<char>(in),{}};
}

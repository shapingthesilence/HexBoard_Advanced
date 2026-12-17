#pragma once
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
// Files as release 1.0 wrote them. Boards in players' hands hold these, so every
// later build must load them with the same meaning: never regenerate one to make
// a test pass. HEXBOARD_ARCHIVE=1 only adds a file that is missing.
inline std::vector<uint8_t> releaseFile(const char* name,const std::vector<uint8_t>& today){
  char path[96];snprintf(path,sizeof(path),"tests/fixtures/release-1.0/%s",name);
  std::ifstream in(path,std::ios::binary);
  if(!in&&getenv("HEXBOARD_ARCHIVE")){std::ofstream(path,std::ios::binary).write(reinterpret_cast<const char*>(today.data()),std::streamsize(today.size()));return today;}
  assert(in&&"A release file is missing");
  return {std::istreambuf_iterator<char>(in),{}};
}

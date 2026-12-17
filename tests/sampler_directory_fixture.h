#pragma once
#include "../src/sampler/format.h"
#include <cassert>
#include <vector>

struct DirectoryFixture : Sampler::Directory {
  explicit DirectoryFixture(const Sampler::Header& header)
    : storage((entryBytes(header)+sizeof(uint32_t)-1)/sizeof(uint32_t)){
    bind(header,storage.data());
  }
  DirectoryFixture(const std::vector<uint8_t>& bytes)
    : DirectoryFixture(readHeader(bytes)){
    assert(decode(bytes.data(),bytes.size()));
  }
 private:
  static Sampler::Header readHeader(const std::vector<uint8_t>& bytes){
    Sampler::Header h;
    assert(bytes.size()>=Sampler::kHeaderBytes&&Sampler::decodeHeader(bytes.data(),h));
    return h;
  }
  std::vector<uint32_t> storage;
};

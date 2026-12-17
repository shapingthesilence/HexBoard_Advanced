#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <cstring>
inline uint64_t fake_fs_opens=0,fake_fs_reads=0,fake_fs_read_bytes=0,fake_fs_writes=0,fake_fs_seeks=0;
struct File {
  std::vector<uint8_t>* bytes = nullptr;
  size_t position = 0;
  operator bool() const { return bytes != nullptr; }
  size_t size() const { return bytes ? bytes->size() : 0; }
  size_t read(uint8_t* out, size_t n) {++fake_fs_reads; if(!bytes)return 0; n=std::min(n,bytes->size()-position); fake_fs_read_bytes+=n;memcpy(out,bytes->data()+position,n); position+=n; return n; }
  size_t write(const uint8_t* data, size_t n) {++fake_fs_writes; if(!bytes)return 0; bytes->resize(std::max(bytes->size(),position+n)); memcpy(bytes->data()+position,data,n); position+=n; return n; }
  bool seek(size_t at){++fake_fs_seeks;if(!bytes||at>bytes->size())return false;position=at;return true;}
  void close() {}
};
struct LittleFSConfig {
  bool autoFormat=true;
  LittleFSConfig& setAutoFormat(bool enabled){autoFormat=enabled;return *this;}
};
struct TestFS {
  void setConfig(const LittleFSConfig& config){autoFormat=config.autoFormat;}
  std::map<std::string,std::vector<uint8_t>> files;
  bool renameAllowed=true,beginAllowed=true;std::string failRenameDestination;
  bool autoFormat=true,formatAllowed=true,mountAfterFormat=true;
  unsigned formatCalls=0;
  bool begin(){return beginAllowed;}
  bool format(){++formatCalls;if(!formatAllowed)return false;files.clear();beginAllowed=mountAfterFormat;return true;}
  File open(const char* path,const char* mode){++fake_fs_opens;if(*mode=='w'){files[path].clear();return {&files[path]};}auto i=files.find(path);return i==files.end()?File{}:File{&i->second};}
  bool exists(const char* path){return files.count(path);}
  bool remove(const char* path){return files.erase(path)>0;}
  bool rename(const char* from,const char* to){if(!renameAllowed || failRenameDestination==to || !files.count(from))return false;files[to]=files[from];files.erase(from);return true;}
};
inline TestFS LittleFS;

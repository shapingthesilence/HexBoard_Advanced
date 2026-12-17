#pragma once
#include <SdFat.h>
#include "sampler_sdio.h"
#include <utility>
namespace SamplerSD {
class File {
 FsFile file;char label[65]={};
 public:
 File()=default;explicit File(FsFile&& f):file(std::move(f)){if(file)file.getName(label,sizeof(label));}
 File(File&& other)=default;File& operator=(File&& other)=default;
 explicit operator bool()const{return file.isOpen();}
 bool isDirectory(){return file.isDir();}const char* name(){return label;}
 File openNextFile(){FsFile next;if(next.openNext(&file,O_RDONLY))return File(std::move(next));return {};}
 int read(uint8_t* bytes,unsigned n){return file.read(bytes,n);}size_t write(const uint8_t* bytes,unsigned n){return file.write(bytes,n);}
 bool seek(uint32_t offset){return file.seekSet(offset);}uint32_t size(){return file.fileSize();}
 void close(){file.close();}void flush(){file.sync();}
};
class Disk {
 bool mounted=false;
 public:
 FsVolume volume;SamplerSdioCard card;
 bool begin();void end();
 File open(const char* path,int mode=O_RDONLY){return File(volume.open(path,mode));}
 bool exists(const char* path){return volume.exists(path);}bool mkdir(const char* path){return volume.mkdir(path);}
 bool remove(const char* path){return volume.remove(path);}bool rmdir(const char* path){return volume.rmdir(path);}
 bool rename(const char* from,const char* to){return volume.rename(from,to);}
};
extern Disk disk;
}

// No Arduino SD/SDFS instance: card ownership must remain native, including
// preset files and diagnostics, throughout the audio processor's lifetime.
inline auto& SD=SamplerSD::disk;

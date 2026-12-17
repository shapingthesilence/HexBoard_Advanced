#include "audio_assets.h"
#include <cstring>
namespace {
bool configured=false;
AudioAssets::Disk card(AudioAssets::Medium::Card),flash(AudioAssets::Medium::Flash);
AudioAssets::Owner current=AudioAssets::Owner::None;
uint32_t activity=0;
}
namespace AudioAssets {
BufferedAssetWriter<File>& upload(){static BufferedAssetWriter<File> writer;return writer;}
Owner owner(){return current;}
bool claim(Owner next){if(current!=Owner::None&&current!=next)return false;current=next;renew();return true;}
void release(Owner prior){if(current==prior)current=Owner::None;}
void renew(){activity=millis();}
bool expired(){return current!=Owner::None&&uint32_t(millis()-activity)>15000;}
Disk& disk(Medium m){return m==Medium::Flash?flash:card;}
bool Disk::begin(){
 if(selected==Medium::Card)return SD.begin();
 if(!configured){LittleFS.setConfig(LittleFSConfig(false));configured=true;}
 return LittleFS.begin();
}
File Disk::open(const char* p,int mode){
 if(selected==Medium::Card)return File(SD.open(p,mode));
 if((mode&O_EXCL)&&LittleFS.exists(p))return {};
 const char* flags=(mode&O_RDWR)==O_RDWR?((mode&O_CREAT)?"w+":"r+"):(mode&O_WRONLY)?"w":"r";
 return File(LittleFS.open(p,flags));
}
uint64_t Disk::freeBytes(){
 if(selected==Medium::Card)return uint64_t(SD.volume.freeClusterCount())*SD.volume.bytesPerCluster();
 FSInfo info;if(!LittleFS.info(info))return 0;return info.totalBytes-info.usedBytes;
}
uint64_t Disk::totalBytes(){
 if(selected==Medium::Card)return uint64_t(SD.volume.clusterCount())*SD.volume.bytesPerCluster();
 FSInfo info;if(!LittleFS.info(info))return 0;return info.totalBytes;
}
bool formatFlash(){
 LittleFS.end();if(!configured){LittleFS.setConfig(LittleFSConfig(false));configured=true;}
 return LittleFS.format()&&LittleFS.begin();
}
}

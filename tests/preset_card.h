#pragma once
// The audio processor's side of a sound library on an SD card, over an in-memory
// file system: what AudioUpdate::presetFile asks of it. Included after audio_update.h.
#include <vector>
#include "../src/update/preset_catalog.h"
namespace AudioUpdate {
TestFS card;bool available=false;File input;unsigned writer=PresetCatalog::kCapacity;uint32_t received=0,expected=0;
uint32_t tableOnCard=0,selectedTable=0;unsigned lostChecks=0; // Replies to drop.
bool checkWavetable(uint32_t crc,AudioUpdateProtocol::TableCheck mode){
 if(lostChecks){--lostChecks;return false;}
 if(crc&&crc!=tableOnCard)return false;
 if(mode==AudioUpdateProtocol::TableCheck::SelectDurable)selectedTable=crc;
 return true;
}
struct Disk {
 static constexpr unsigned kSoundPath=40;
 File open(const char* p,const char* m){return card.open(p,m);}bool exists(const char* p){return card.exists(p);}bool remove(const char* p){return card.remove(p);}bool rename(const char* a,const char* b){return card.rename(a,b);}
 bool ensure(unsigned){return true;}
 const char* identityRoot()const{return "";}
 void sound(unsigned id,char* path,char* tmp,char* bak){snprintf(path,40,"/%u.hbp",id);snprintf(tmp,40,"/%u.tmp",id);snprintf(bak,40,"/%u.bak",id);}
 void index(unsigned g,char* path,char* tmp,char* bak){snprintf(path,40,"/c%u.idx",g);snprintf(tmp,40,"/c%u.tmp",g);snprintf(bak,40,"/c%u.bak",g);}void journal(char* p,char* t){strcpy(p,"/journal");strcpy(t,"/intent");}
} disk;PresetCatalog::Directory directory;
bool presetFile(unsigned op,unsigned slot,uint32_t offset,uint8_t* bytes,unsigned& n,uint32_t& result){
 if(!available)return false;char path[40],tmp[40],bak[40];disk.sound(slot,path,tmp,bak);result=0;
 if(op==18){n=0;return PresetCatalog::recover(disk,directory)&&PresetCatalog::load(disk,slot/PresetCatalog::kPerEngine,directory);}
 if(op==31){memcpy(bytes,reinterpret_cast<uint8_t*>(&directory)+offset,n);return true;}
 if(op==AudioUpdateProtocol::kPresetFindIdentity){
  PresetCatalog::Identity id;assert(n==sizeof(id));memcpy(&id,bytes,sizeof(id));n=0;
  result=PresetCatalog::findIdentity(disk,slot,directory.folders[PresetCatalog::folder(slot)].mask,id);return true;
 }
 if(op==32){for(unsigned row=0;row<n/78;++row){PresetCatalog::Name name;const unsigned id=PresetCatalog::base(slot)+offset+row;char path[40],tmp[40],bak[40];disk.sound(id,path,tmp,bak);if(card.exists(path)){PresetCatalog::Label label;auto f=card.open(path,"r");if(f.read(reinterpret_cast<uint8_t*>(&label),128)!=128||!PresetCatalog::valid(label))return false;memcpy(name.name,label.name,76);name.engine=label.engine;name.favorite=label.favorite;}memcpy(bytes+row*78,&name,78);}return true;}
 if(op==19){input=card.open(path,"r");result=input.size();writer=PresetCatalog::kCapacity;n=0;return bool(input);}
 if(op==20)return input.seek(offset)&&input.read(bytes,n)==n;
 if(op==21){if(n!=1||(!bytes[0]&&card.exists(path)))return false;input=card.open(tmp,"w");writer=slot;expected=offset;received=0;n=0;return input&&PresetCatalog::begin(disk,slot);}
 if(op==22){if(writer!=slot||offset!=received||received+n>expected)return false;received+=input.write(bytes,n);result=received;n=0;return true;}
 if(op==23){input.close();n=0;writer=PresetCatalog::kCapacity;return received==expected&&card.rename(tmp,path)&&PresetCatalog::publish(disk,slot,directory);}
 if(op==24){input.close();n=0;return true;}
 if(op==25){n=0;return PresetCatalog::begin(disk,slot)&&(!card.exists(path)||card.remove(path))&&PresetCatalog::publish(disk,slot,directory);}
 if(op==38){ // Audio copies locally behind the new label, keeping the stored engine.
  PresetCatalog::Label old;const auto& source=card.files[path];memcpy(&old,source.data(),sizeof(old));
  std::vector<uint8_t> copy(bytes,bytes+n);
  copy.insert(copy.end(),source.begin()+PresetCatalog::prefixSize(old),source.end());
  char to[40],toTmp[40],toBak[40];disk.sound(offset,to,toTmp,toBak);
  if(!PresetCatalog::begin(disk,offset))return false;card.files[toTmp]=copy;n=0;
  return card.rename(toTmp,to)&&PresetCatalog::publish(disk,offset,directory);
 }
 if(op==39){result=2;n=1;bytes[0]=100;return true;}
 return false;
}
}

#include <LittleFS.h>
#include "../src/update/library_query.h"
#include "../src/update/preset_sd_paths.h"
#include <cassert>
#include <set>
#include <string>

struct Card : TestFS {
 struct Entry : File {
  Card* card;
  std::string path;
  std::vector<std::string> children;
  unsigned next=0;
  Entry(File file={},Card* owner=nullptr,std::string p={}):File(file),card(owner),path(p){}
  explicit operator bool()const{return File::operator bool()||isDirectory();}
  bool isDirectory()const{return card&&card->dirs.count(path);}
  const char* name()const{return strrchr(path.c_str(),'/')+1;}
  Entry openNextFile(){return next<children.size()?card->open(children[next++].c_str()):Entry{};}
 };
 std::set<std::string> dirs={"/"};
 static std::string parent(const std::string& path){
  const auto pos=path.rfind('/');return pos?path.substr(0,pos):"/";
 }
 bool mkdir(const char* path){return dirs.count(parent(path))&&dirs.insert(path).second;}
 bool rmdir(const char* path){
  for(const auto& [file,bytes]:files)if(parent(file)==path)return false;
  for(const auto& dir:dirs)if(dir!="/"&&parent(dir)==path)return false;
  return dirs.erase(path)>0;
 }
 bool exists(const char* path){return dirs.count(path)||TestFS::exists(path);}
 bool writable=true;
 bool rename(const char* from,const char* to){
  if(!writable||!dirs.count(parent(to))||exists(to))return false;
  if(!dirs.count(from))return TestFS::rename(from,to);
  const std::string old=from,next=to;const auto inside=[&](const std::string& p){return p==old||p.rfind(old+"/",0)==0;};
  std::set<std::string> movedDirs;for(const auto& d:dirs)movedDirs.insert(inside(d)?next+d.substr(old.size()):d);dirs=movedDirs;
  decltype(files) movedFiles;for(auto& [p,bytes]:files)movedFiles[inside(p)?next+p.substr(old.size()):p]=bytes;files=movedFiles;
  return true;
 }
 Entry open(const char* path,int mode=0){
  if(dirs.count(path)){
   Entry result({},this,path);
   for(const auto& dir:dirs)if(dir!="/"&&parent(dir)==path)result.children.push_back(dir);
   for(const auto& [file,bytes]:files)if(parent(file)==path)result.children.push_back(file);
   return result;
  }
  if(mode&&!dirs.count(parent(path)))return {};
  return {TestFS::open(path,mode?"w":"r"),this,path};
 }
};
int main(){
 Card sd;PresetSdPaths::CatalogDisk<Card> disk(sd,0,1);
 PresetCatalog::Directory dir;
 constexpr unsigned first=3072,named=3073;
 PresetCatalog::Label label;label.engine=7;
 strcpy(label.folder,"Keys / Pads");strcpy(label.name,"First patch");
 const PresetCatalog::Identity id{{1,2,3,4}};
 auto write=[&](const char* path){
  auto file=sd.open(path,1);assert(file&&file.write(reinterpret_cast<const uint8_t*>(&label),sizeof(label))==sizeof(label));
  if(label.reserved){const auto record=PresetCatalog::record(id);assert(file.write(reinterpret_cast<const uint8_t*>(&record),sizeof(record))==sizeof(record));}
 };
 const auto save=[&](unsigned id){
  char tmp[disk.kSoundPath];disk.temp(id,tmp);
  PresetCatalog::seal(label);assert(PresetCatalog::begin(disk,id));write(tmp);
  return disk.promote(id,dir);
 };
 assert(save(first)&&sd.exists("/presets/LunaWave/00 - Keys _ Pads/00 - First patch.hbp"));
 const char* namedPath="/presets/LunaWave/00 - Keys _ Pads/01 - Glass_ Piano.hbp";
 strcpy(label.name,"Glass: Piano.");assert(save(named)&&sd.exists(namedPath)&&dir.folders[0].mask==3);
 uint8_t bytes[LibraryQuery::kBytes];
 assert(LibraryQuery::native(disk,LibraryQuery::kNames+first,bytes)&&!strcmp(reinterpret_cast<char*>(bytes),"First patch"));
 assert(LibraryQuery::native(disk,LibraryQuery::kNames+named,bytes)&&!strcmp(reinterpret_cast<char*>(bytes),"Glass: Piano."));
 {LibraryQuery::Name page;memcpy(&page,bytes,sizeof(page));assert(page.engine==7&&!page.id);} // Saved before identities.
 // A name page carries the identity saved after the label, read in the same pass.
 label.reserved=PresetCatalog::kIdentityVersion;assert(save(named));
 {LibraryQuery::Name page;assert(LibraryQuery::native(disk,LibraryQuery::kNames+named,bytes));memcpy(&page,bytes,sizeof(page));assert(page.id==id&&!strcmp(page.text,"Glass: Piano."));}
 label.reserved=0;assert(save(named));
 strcpy(label.name,"Bright pad");
 const char* renamed="/presets/LunaWave/00 - Keys _ Pads/01 - Bright pad.hbp";
 sd.failRenameDestination=renamed;
 assert(!save(named)&&sd.exists(namedPath)&&!sd.exists(renamed));
 sd.failRenameDestination.clear();
 assert(PresetCatalog::recover(disk,dir)&&save(named)&&sd.exists(renamed)&&!sd.exists(namedPath));
 // Power lost between moving aside the previous sound and promoting the replacement.
 char path[disk.kSoundPath],tmp[disk.kSoundPath],bak[disk.kSoundPath];disk.sound(named,path,tmp,bak);
 assert(PresetCatalog::begin(disk,named)&&sd.rename(path,bak));
 assert(PresetCatalog::recover(disk,dir)&&sd.exists(renamed)&&!sd.exists(bak));
 // The same slot intent repairs an interrupted identity page publication.
 label.reserved=PresetCatalog::kIdentityVersion;
 sd.failRenameDestination="/presets/preset-id-96.idx";
 assert(!save(named)&&sd.exists(renamed)&&sd.exists("/presets/catalog.journal"));
 sd.failRenameDestination.clear();
 assert(PresetCatalog::recover(disk,dir));
 assert(PresetCatalog::findIdentity(disk,first,dir.folders[0].mask,id)==named);
 sd.files["/presets/preset-id-96.idx"].back()^=1;
 assert(save(first+2));
 assert(PresetCatalog::findIdentity(disk,first,dir.folders[0].mask,id)==named);
 assert(disk.discard(first+2,dir));
 assert(disk.discard(named,dir)&&disk.discard(first,dir)&&!dir.folders[0].mask&&!sd.exists("/presets/LunaWave/00 - Keys _ Pads"));
 strcpy(label.folder,"/");strcpy(label.name,"Root Keys");assert(save(first)&&sd.exists("/presets/LunaWave/00 - Root/00 - Root Keys.hbp"));
 // Cards from before the engines were named keep every sound under the new folders.
 const char* now="/presets/LunaWave/00 - Root/00 - Root Keys.hbp";const char* before="/presets/Wavetable/00 - Root/00 - Root Keys.hbp";
 const auto found=[&](const char* expected){char p[disk.kSoundPath],t[disk.kSoundPath],b[disk.kSoundPath];disk.sound(first,p,t,b);return !strcmp(p,expected)&&sd.exists(p);};
 const auto age=[&]{disk.invalidate();assert(sd.rename("/presets/LunaWave","/presets/Wavetable"));};
 const auto index=sd.files["/presets/catalog-3.idx"];
 age();sd.mkdir("/presets/Physical Strings");sd.mkdir("/presets/Physical Strings/00 - Root");
 sd.writable=false;disk.nameFolders();assert(found(before)); // A card that cannot be written still opens.
 sd.writable=true;disk.nameFolders();                         // The next probe retries.
 assert(found(now)&&!sd.exists("/presets/Wavetable")&&!sd.exists("/presets/Physical Strings")&&sd.exists("/presets/SkyBow/00 - Root"));
 assert(sd.files["/presets/catalog-3.idx"]==index);
 disk.nameFolders();assert(found(now));
 // Power lost inside the rename: an empty folder (FAT) or an empty file (exFAT).
 age();sd.mkdir("/presets/LunaWave");disk.nameFolders();assert(found(now)&&!sd.exists("/presets/Wavetable"));
 age();sd.files["/presets/LunaWave"]={};disk.nameFolders();assert(found(now)&&!sd.exists("/presets/Wavetable"));
 // Both hold something: neither is touched.
 sd.mkdir("/presets/Wavetable");sd.mkdir("/presets/Wavetable/05 - Mine");disk.invalidate();disk.nameFolders();
 assert(found(now)&&sd.exists("/presets/Wavetable/05 - Mine"));
 // A new card starts with the current names.
 Card blank;PresetSdPaths::CatalogDisk<Card> fresh(blank,0,1);fresh.nameFolders();assert(blank.dirs.size()==1&&blank.files.empty());
}

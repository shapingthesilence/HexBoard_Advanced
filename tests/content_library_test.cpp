#include "../src/content/library.h"
#include <LittleFS.h>
#include <cassert>
#include <fstream>
#include <vector>
#include <cstring>
#include <cmath>
using namespace ContentLibrary;
static uint8_t scratch[kObjectBytes];
std::vector<uint8_t> fixture(const char* path="tests/fixtures/rescue.hgb"){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
void install(const std::vector<uint8_t>& bytes){assert(beginWrite(bytes.size()));for(unsigned at=0;at<bytes.size();at+=64)assert(append(bytes.data()+at,std::min(64u,unsigned(bytes.size())-at)));assert(commit());}
int main(){
 LittleFS.files.clear();begin(scratch);assert(count(3)==1);
 Record root;assert(item(3,0,root)&&!strcmp(root.name,"12 EDO (Normal)")&&readOnly(root.handle));
 Plan p;assert(startup(p)&&p.count==4);selected(p);assert(selectedCount(4)==11&&selectedCount(10)==18);
 assert(!strcmp(selectedItem(4,0)->name,"Wicki-Hayden"));
 HexBoardContent::Preview active;active.defaults();for(unsigned i=0;i<p.count;++i){assert(read(p.records[i],0,scratch,p.records[i].length)==p.records[i].length);assert(active.apply(p.records[i].type,scratch,p.records[i].length));}assert(active.compatible());
 auto bytes=fixture();Record rescue;assert(lookup(12,0,rescue));std::vector<uint8_t> rescueCopy(rescue.length);assert(read(rescue,0,rescueCopy.data(),rescueCopy.size())==rescueCopy.size()&&rescueCopy==bytes);install(bytes);assert(count(3)==1&&!readOnly(0));
 Record full;assert(lookup(12,0,full)&&full.length==bytes.size());std::vector<uint8_t> copy(bytes.size());assert(read(full,0,copy.data(),copy.size())==copy.size()&&copy==bytes);
 assert(plan(1,3,active.tuningId(),active.layoutId(),active.scaleId(),p));assert(!strcmp(p.records[1].name,"Janko"));selected(p);
 for(unsigned i=0;i<p.count;++i){assert(read(p.records[i],0,scratch,p.records[i].length)==p.records[i].length);assert(active.apply(p.records[i].type,scratch,p.records[i].length));}
 assert(saveSelection(active.tuningId(),active.layoutId(),active.scaleId(),4,true,7));
 const auto files=LittleFS.files;begin(scratch);assert(LittleFS.files==files);assert(startup(p)&&!strcmp(p.records[1].name,"Janko")&&p.key==4&&p.lock&&p.colorMode==7);selected(p);
 // Unsupported selections use safe defaults without rewriting files.
 auto obsolete=LittleFS.files["/geometry-selection.bin"];obsolete[0]=0x32;
 uint32_t crc=~0u;for(unsigned i=0;i<obsolete.size()-4;++i){crc^=obsolete[i];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320u:0);}crc=~crc;
 for(unsigned i=0;i<4;++i)obsolete[obsolete.size()-4+i]=crc>>(i*8);
 LittleFS.files["/geometry-selection.bin"]=obsolete;begin(scratch);
 assert(startup(p)&&p.key==0xffff&&!p.lock&&p.colorMode==0xff);
 assert(LittleFS.files["/geometry-selection.bin"]==obsolete);selected(p);
 auto bad=bytes;bad.back()^=1;assert(beginWrite(bad.size()));assert(append(bad.data(),bad.size()));assert(!commit());assert(lookup(12,0,full));copy.resize(full.length);read(full,0,copy.data(),copy.size());assert(copy==bytes);
 LittleFS.renameAllowed=false;assert(beginWrite(bytes.size()));assert(append(bytes.data(),bytes.size()));assert(!commit());LittleFS.renameAllowed=true;
 begin(scratch);assert(count(3)==1&&startup(p));selected(p);
 assert(erase(0)&&count(3)==1&&readOnly(0)); // Rescue survives removal of the last user bundle.
 // Invalid persisted content is ignored at boot without repair or formatting.
 LittleFS.files["/geometry-00.hgb"]=bad;auto corruptFiles=LittleFS.files;begin(scratch);assert(count(3)==1&&readOnly(0)&&LittleFS.files==corruptFiles);
 auto unequal=fixture("tests/fixtures/unequal-map.hgb");install(unequal);
 assert(startup(p));selected(p);HexBoardContent::Preview mapped;mapped.defaults();
 for(unsigned i=0;i<p.count;++i){assert(read(p.records[i],0,scratch,p.records[i].length)==p.records[i].length);assert(mapped.apply(p.records[i].type,scratch,p.records[i].length));}
 const auto chord=mapped.resolve(HexBoardContent::hallKeyFromContent(65));assert(chord.count==3&&std::abs(chord.tones[1].pitch-72.01)<.0001);
 assert(!mapped.resolve(HexBoardContent::hallKeyFromContent(66)).count);
 const auto direct=mapped.resolve(HexBoardContent::hallKeyFromContent(67));assert(direct.count==1&&direct.tones[0].pitch==60&&direct.tones[0].channel==10);
 LittleFS.beginAllowed=false;begin(scratch);assert(!writable()&&count(3)==1&&readOnly(0));
}

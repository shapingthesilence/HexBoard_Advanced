#include "../src/content/library.h"
#include <LittleFS.h>
#include <cassert>
#include <fstream>
#include <vector>
#include <cstring>
#include <cstdio>
using namespace ContentLibrary;
static uint8_t scratch[kObjectBytes];
static uint32_t checksum(const uint8_t* data,unsigned n){uint32_t c=~0u;while(n--){c^=*data++;for(unsigned b=0;b<8;++b)c=(c>>1)^((c&1)?0xedb88320u:0);}return ~c;}
static void put32(std::vector<uint8_t>& bytes,unsigned at,uint32_t n){for(unsigned i=0;i<4;++i)bytes[at+i]=n>>(8*i);}
static std::vector<uint8_t> fixture(){std::ifstream f("tests/fixtures/rescue.hgb",std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
static std::vector<uint8_t> clone(unsigned number,const char* folder="One bank"){
 auto bytes=fixture();uint8_t old[16],id[16];memcpy(old,bytes.data()+16,16);memcpy(id,old,16);id[0]=0xf0;id[1]=number;id[2]=number>>8;
 for(unsigned at=0;at+16<=bytes.size();++at)if(!memcmp(bytes.data()+at,old,16))memcpy(bytes.data()+at,id,16);
 const unsigned nameAt=32,nameLen=bytes[nameAt],folderAt=nameAt+1+nameLen,folderLen=bytes[folderAt];
 char title[20];snprintf(title,sizeof(title),"Tuning %03u",number);
 std::vector<uint8_t> result(bytes.begin(),bytes.begin()+nameAt);result.push_back(strlen(title));result.insert(result.end(),title,title+strlen(title));result.push_back(strlen(folder));result.insert(result.end(),folder,folder+strlen(folder));result.insert(result.end(),bytes.begin()+folderAt+1+folderLen,bytes.end());
 result[6]=number;result[7]=number>>8;put32(result,8,checksum(result.data()+12,result.size()-12));return result;
}
static bool install(const std::vector<uint8_t>& bytes){if(!beginWrite(bytes.size()))return false;for(unsigned at=0;at<bytes.size();at+=256)if(!append(bytes.data()+at,std::min(256u,unsigned(bytes.size())-at)))return false;return commit();}
static void finish(){unsigned tries=0;while(!browseReady()&&!browseFailed()&&++tries<2000)serviceBrowse();assert(browseReady()&&!browseFailed());}
// Each visible tuning reports the turn of the layout that choosing it opens, as plan() picks it,
// in bounded visits; asking never touches storage.
static unsigned turns(const uint8_t* layout,unsigned first){
 browseLayout(layout);browse(2,0,first?first+9:0);finish();unsigned turned=0;
 assert(browseTurn(first)==-1||first);
 for(unsigned i=0;i<400;++i){const auto reads=fake_fs_read_bytes;serviceBrowse();assert(fake_fs_read_bytes-reads<2048);}
 const auto reads=fake_fs_reads;
 static HexBoardContent::Preview p;
 for(unsigned row=first;row<std::min(first+10,browseCount());++row){
  const int turn=browseTurn(row);assert(fake_fs_reads==reads||row>first);
  Plan plan_;uint8_t none[16]={};assert(plan(2,browseOrdinal(row),none,layout,none,plan_));p.defaults();
  for(unsigned i=0;i<plan_.count;++i)if(plan_.records[i].type==3||plan_.records[i].type==4){assert(read(plan_.records[i],0,scratch,plan_.records[i].length)==plan_.records[i].length&&p.apply(plan_.records[i].type,scratch,plan_.records[i].length));}
  assert(turn==int(p.turn()));turned+=turn!=0;
 }
 return turned;
}
int main(){
 LittleFS.files.clear();begin(scratch);
 for(unsigned i=0;i<256;++i)assert(install(clone(i)));
 assert(count(3)==256&&count(3,-1,-1,"",64)==64);Record root;
 assert(item(3,255,root)&&root.handle==65280&&!strcmp(root.name,"Tuning 255"));
 assert(!install(clone(256))); // Capacity is bounded; existing sounds survive.
 browse(2,-1);assert(!browseReady()&&browseCount()==0);serviceBrowse();
 assert(!browseReady()&&browseCount()==1&&!strcmp(browseName(0),"One bank"));finish();
 browse(2,0,0);assert(browseCount()==256&&!browseReady()&&!strcmp(browseName(0),"Loading..."));serviceBrowse();
 assert(!browseReady()&&!strcmp(browseName(0),"Tuning 000")&&!strcmp(browseName(3),"Loading..."));finish();
 const auto reads=fake_fs_reads,opens=fake_fs_opens;for(unsigned i=0;i<1000;++i){assert(browseCount()==256&&browseReady());assert(!strcmp(browseName(i%32),i%32?browseName(i%32):"Tuning 000"));}
 assert(fake_fs_reads==reads&&fake_fs_opens==opens); // Display/navigation never touch storage.
 browse(2,0,32);assert(!browseReady()&&!strcmp(browseName(31),"Tuning 031"));serviceBrowse();assert(!strcmp(browseName(32),"Tuning 032"));finish();
 browse(2,0,255);assert(!browseReady()&&!strcmp(browseName(255),"Loading..."));finish();
 assert(!strcmp(browseName(255),"Tuning 255")&&browseOrdinal(255)==255&&browseRowForOrdinal(255)==255);
 {uint8_t none[16]={},janko[16];Plan p;assert(plan(2,0,none,none,none,p));selected(p);
  unsigned i=0;while(strcmp(selectedItem(4,i)->name,"Janko"))++i;memcpy(janko,selectedItem(4,i)->id,16);
  assert(turns(none,0)==0&&turns(janko,0)==10&&turns(janko,100)==10&&turns(none,100)==0);} // Kept where the tuning has it.
 const auto files=LittleFS.files;fake_fs_read_bytes=0;begin(scratch);
 assert(LittleFS.files==files&&count(3)==256&&fake_fs_read_bytes<40000); // Fast catalog boot, no payload scan/write.
 assert(prepare(2,255)==0);cancelPrepare();
 const auto lookupReads=fake_fs_reads;assert(item(3,255,root));assert(fake_fs_reads-lookupReads==1); // One metadata read, independent of ordinal.
 int ready=0;unsigned slices=0;while(!ready&&++slices<100)ready=prepare(2,255);assert(ready==1&&slices>1);
 Plan p;uint8_t none[16]={};assert(plan(2,255,none,none,none,p));selected(p);assert(p.tuning==65280&&selectedCount(4)==11&&selectedCount(10)==18);
 browse(1,-1);finish();assert(browseCount()>0);browse(1,0);finish();assert(browseCount()<=32);
 // An index publication failure after the HGB rename is recovered in RAM at boot.
 assert(erase(65280));LittleFS.failRenameDestination="/geometry-catalog.hgc";assert(!install(clone(255)));LittleFS.failRenameDestination.clear();
 const auto interrupted=LittleFS.files;begin(scratch);assert(LittleFS.files==interrupted&&count(3)==256&&item(3,255,root));
 // Corrupt sidecar: fall back to validated files without repairing during boot.
 LittleFS.files["/geometry-catalog.hgc"][12]^=1;const auto damaged=LittleFS.files;begin(scratch);assert(LittleFS.files==damaged&&count(3)==256);
 // 256-entry ordering uses the Advanced order header; portable HGB is unchanged.
 std::vector<uint8_t> order(12+256*16);memcpy(order.data(),"HGO\2",4);order[5]=1;
 for(unsigned i=0;i<256;++i){assert(item(3,255-i,root));memcpy(order.data()+12+16*i,root.id,16);}put32(order,8,checksum(order.data()+12,order.size()-12));assert(saveOrder(order.data(),order.size()));
 begin(scratch);assert(item(3,0,root)&&!strcmp(root.name,"Tuning 255"));
 // Empty and slash paths are root items, interleaved with genuine folders.
 LittleFS.files.clear();begin(scratch);
 assert(install(clone(0,""))&&install(clone(1,"Bank"))&&install(clone(2,"/"))&&install(clone(3,"Bank")));
 browse(2,-1);finish();assert(browseCount()==3);
 assert(!strcmp(browseName(0),"Tuning 000")&&!browseIsFolder(0)&&browseOrdinal(0)==0&&folderForOrdinal(2,0)==-1);
 assert(!strcmp(browseName(1),"Bank")&&browseIsFolder(1));
 assert(!strcmp(browseName(2),"Tuning 002")&&!browseIsFolder(2)&&browseOrdinal(2)==2);
 const int bank=folderForOrdinal(2,1);browse(2,bank);finish();assert(browseCount()==2&&browseOrdinal(1)==3&&!browseIsFolder(0));
 browse(2,-1);finish();assert(browseRowForOrdinal(2)==2&&browseRowForOrdinal(3)==1); // Back keeps the root row, without filesystem work in UI.
 puts("Content browser: 256 tunings, compact index boot, progressive pages, zero-I/O formatting, high IDs and interrupted publication passed");
}

#include <fcntl.h>
#include "../src/update/asset_index.h"
#include <cassert>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>
// Files in memory, with the AudioAssets::Disk surface the index uses.
struct Store {std::map<std::string,std::shared_ptr<std::vector<uint8_t>>> files;bool failRename=false;unsigned renames=0;};
struct File {
 std::shared_ptr<std::vector<uint8_t>> bytes;unsigned at=0;
 explicit operator bool()const{return bool(bytes);}
 size_t write(const uint8_t* p,unsigned n){if(at+n>bytes->size())bytes->resize(at+n);memcpy(bytes->data()+at,p,n);at+=n;return n;}
 int read(uint8_t* p,unsigned n){if(at+n>bytes->size())return 0;memcpy(p,bytes->data()+at,n);at+=n;return int(n);}
 bool seek(uint32_t n){if(n>bytes->size())return false;at=n;return true;}
 uint32_t size(){return uint32_t(bytes->size());}void flush(){}void close(){bytes.reset();}
};
struct Disk {
 Store& s;
 File open(const char* p,int mode=O_RDONLY){auto it=s.files.find(p);if(mode&O_CREAT){if(it==s.files.end()||(mode&O_TRUNC))s.files[p]=std::make_shared<std::vector<uint8_t>>();return File{s.files[p]};}return it==s.files.end()?File{}:File{it->second};}
 bool exists(const char* p){return s.files.count(p)>0;}
 bool mkdir(const char*){return true;}
 bool remove(const char* p){return s.files.erase(p)>0;}
 bool rename(const char* a,const char* b){++s.renames;if(s.failRename||!s.files.count(a)||s.files.count(b))return false;s.files[b]=s.files[a];s.files.erase(a);return true;}
};
using namespace AssetIndex;
static std::string hex(const uint8_t* p,unsigned n){std::string out;char b[3];for(unsigned i=0;i<n;++i){snprintf(b,3,"%02x",p[i]);out+=b;}return out;}
static Record record(Kind kind,const char* name,uint32_t crc,uint8_t seed,uint16_t descriptor=0){
 Record r;r.kind=kind;r.descriptor=kind==Attack&&!descriptor?uint16_t(0x4000|800):descriptor;r.crc=crc;for(unsigned i=0;i<16;++i)r.id[i]=uint8_t(seed*31+i);
 snprintf(r.name,sizeof(r.name),"%s",name);seal(r);return r;
}
static std::vector<std::string> names(Disk& d,Kind kind){std::vector<std::string> out;Record page[8];unsigned got=0;Header h;for(unsigned at=0;;at+=got){assert(AssetIndex::page(d,kind,at,page,8,got,h));for(unsigned i=0;i<got;++i)out.push_back(page[i].name);if(got<8)break;}return out;}
int main(){
 // The same digests Sync's identity.mjs is tested against.
 const std::pair<unsigned,const char*> vectors[]={{0,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},{55,"576a1bf8d4478657e6dc4af9398544765c2a92cde28478b019235cfed315fc09"},{56,"9b20501dfd1d99161c257950f3444f3e49230c351c5c8e0943ef369f85f5205d"},{64,"d8bc63b4fc1156e5e7d95a418b9bf54cd3174bedbc2db40f74895349b229b3c0"},{65,"1ee23b0fbcaecc1aff4a9e8f1645f35ab2c8e13609cd73b68df8b5e3f63ce073"},{1000,"89f4ff56a25dd1db06a4ce6033603775d705fb96f30f8693733fef602a1ca532"},{20000,"ebddb17d90ee6f7f5e8e60a9569be22b2baeafd8304bd6164aeff12a6a4e2bb4"}};
 for(const auto& [n,expected]:vectors){
  std::vector<uint8_t> d(n);for(unsigned i=0;i<n;++i)d[i]=uint8_t(i*7);
  uint8_t out[32];Sha256 h;h.update(d.data(),n);h.finish(out);assert(hex(out,32)==expected);
  Sha256 split;split.update(d.data(),n/2);for(unsigned i=n/2;i<n;++i)split.update(&d[i],1);split.finish(out);assert(hex(out,32)==expected);
 }
 {const uint8_t pcm[8]={1,0,2,0,3,0,4,0};auto h=identity(Attack,0x4004);h.update(pcm,8);uint8_t id[16];finishIdentity(h,id);assert(hex(id,16)=="74f0db0f0fba6e97ba2ed0987f22985a");}
 // HWT2 tables carry their format; HWT1 records (0) stay readable for Sync's one-time update.
 assert(validDescriptor(Table,kTableFormat)&&validDescriptor(Table,kLegacyTable)&&!validDescriptor(Table,1)&&!validDescriptor(Table,3));
 {Record t;t.kind=Table;t.descriptor=kTableFormat;assert(bytes(t)==174688);t.descriptor=kLegacyTable;assert(bytes(t)==134720);}
 // 512 ms mono or 256 ms stereo at 32 kHz; 16 kHz Mono16 keeps 4,096 words.
 assert(validDescriptor(Attack,0x4000|16382)&&!validDescriptor(Attack,0x4000|16383)&&validDescriptor(Attack,0x8000|16382)&&!validDescriptor(Attack,4097)&&
        validDescriptor(Attack,0x4000|8192)&&!validDescriptor(Attack,4097)&&validDescriptor(Attack,4096)&&!validDescriptor(Attack,0x8000|801)&&!validDescriptor(Attack,0xc000|10));
 Record damaged=record(Table,"X",1,1);damaged.name[0]='Y';assert(!valid(damaged));

 Store s;Disk d{s};Header h;
 assert(header(d,h)&&!h.counts[0]&&!h.counts[1]);
 assert(rewrite(d,nullptr,nullptr)==Change::Done&&header(d,h)&&!h.counts[0]);
 const Record vowels=record(Table,"Vowels",11,1),classic=record(Table,"classic",12,2),bell=record(Attack,"Bell",21,3),air=record(Attack,"Air",22,4);
 for(const auto& r:{vowels,bell,classic,air})assert(rewrite(d,&r,nullptr)==Change::Done);
 assert((names(d,Table)==std::vector<std::string>{"classic","Vowels"}));
 assert((names(d,Attack)==std::vector<std::string>{"Air","Bell"}));
 // The same identity replaces its record (a rename); a different asset with the same file name conflicts.
 Record renamed=bell;snprintf(renamed.name,sizeof(renamed.name),"Zing");seal(renamed);
 assert(rewrite(d,&renamed,nullptr)==Change::Done&&(names(d,Attack)==std::vector<std::string>{"Air","Zing"}));
 Record clash=record(Attack,"Other",21,9);assert(rewrite(d,&clash,nullptr)==Change::Conflict);
 Record otherLength=record(Attack,"Shorter",21,9,0x4000|400);assert(rewrite(d,&otherLength,nullptr)==Change::Done);
 Record found;assert(find(d,renamed.id,found)&&!strcmp(found.name,"Zing"));
 assert(rewrite(d,nullptr,otherLength.id)==Change::Done&&!find(d,otherLength.id,found));
 assert(rewrite(d,nullptr,otherLength.id)==Change::Missing);
 // A damaged index is refused rather than read past.
 {auto bytes=*s.files[kPath];(*s.files[kPath])[sizeof(Header)+5]^=1;assert(!AssetIndex::each(d,[](const Record&){return true;}));*s.files[kPath]=bytes;}
 // An interrupted publication leaves the backup, which the next read restores.
 s.files[kBackup]=s.files[kPath];s.files.erase(kPath);
 assert(header(d,h)&&h.counts[0]==2&&h.counts[1]==2&&d.exists(kPath));
 // A failed rename keeps the previous index.
 s.failRename=true;Record failed=record(Table,"Lost",99,7);assert(rewrite(d,&failed,nullptr)==Change::Failed);s.failRename=false;
 assert(header(d,h)&&h.counts[0]==2&&!find(d,failed.id,found));
 // Capacity.
 for(unsigned i=h.counts[0]+h.counts[1];i<kCapacity;++i){Record r=record(Table,("T"+std::to_string(i)).c_str(),1000+i,uint8_t(i));r.id[15]=uint8_t(i>>8);r.id[14]=uint8_t(i);seal(r);assert(rewrite(d,&r,nullptr)==Change::Done);}
 Record over=record(Table,"Over",5000,200);over.id[0]=0xff;seal(over);assert(rewrite(d,&over,nullptr)==Change::Full);
 assert(header(d,h)&&unsigned(h.counts[0])+h.counts[1]==kCapacity);
 std::cout<<"Asset identity SHA-256, index order, rename, conflicts, removal, damage, recovery and capacity passed\n";
}

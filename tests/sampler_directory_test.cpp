#include "../src/sampler/library.h"
#include <cassert>
#include <map>
#include <string>
#include <vector>
#include <iostream>
static unsigned opens=0;
struct File {bool exists=false,dir=false;std::string label;std::vector<File> children;unsigned next=0;explicit operator bool()const{return exists;}bool isDirectory()const{return dir;}const char* name()const{return label.c_str();}File openNextFile(){return next<children.size()?children[next++]:File{};}};
struct Disk {std::map<std::string,File> files;File open(const char* name){++opens;return files[name];}};
int main(){using namespace SamplerLibrary;Disk disk;File root{true,true,"instruments"};root.children.push_back({true,false,"SOURCES-LICENSE.txt"});root.children.push_back({true,true,".hidden"});
 for(unsigned folder=0;folder<32;++folder){const auto name="Collection "+std::to_string(folder);root.children.push_back({true,true,name});File dir{true,true,name};dir.children.push_back({true,false,"SOURCES-LICENSE.txt"});dir.children.push_back({true,false,".hidden.hbs"});for(unsigned row=0;row<33;++row)dir.children.push_back({true,false,"Instrument "+std::to_string(row)+".hbs"});disk.files["/sampler/instruments/"+name]=dir;}
 disk.files["/sampler/instruments"]=root;char path[kPathBytes];assert(sourcePath(disk,1025,path,sizeof(path))&&!strcmp(path,"/sampler/instruments/Collection 31/Instrument 31.hbs"));assert(!sourcePath(disk,1026,path,sizeof(path)));assert(folderPath(disk,0,path,sizeof(path))&&!strcmp(path,"/sampler/instruments/Collection 0"));assert(!folderPath(disk,32,path,sizeof(path)));assert(sourcePath(disk,2,path,sizeof(path))&&!strcmp(path,"/sampler/instruments/Collection 0/Instrument 0.hbs"));assert(!sourcePath(disk,2,path,4));assert(sourcePath(disk,0,path,sizeof(path))&&!strcmp(path,"/sampler/active.hbs"));assert(!sourcePath(disk,1,path,sizeof(path)));
 // Bulk pages preserve every stable slot while opening each directory only once.
 for(unsigned first=0;first<32;first+=4){std::map<unsigned,std::string> found;opens=0;folderPage(disk,first,4,[&](unsigned slot,const char* p){found[slot]=p;});assert(opens==2&&found.size()==4);for(unsigned i=first;i<first+4;++i){assert(folderPath(disk,i,path,sizeof(path)));assert(found[i]==path);}}
 for(unsigned first=0;first<1024;first+=4){std::map<unsigned,std::string> found;opens=0;sourcePage(disk,first,4,[&](unsigned slot,File& file,const char* p){assert(sampleFile(file.name()));found[slot]=p;});assert(opens==3&&found.size()==4);for(unsigned i=first;i<first+4;++i){assert(sourcePath(disk,i+2,path,sizeof(path)));assert(found[i]==path);}}
 unsigned invalid=0;sourcePage(disk,31,4,[&](unsigned,File&,const char*){++invalid;});folderPage(disk,32,4,[&](unsigned,const char*){++invalid;});assert(!invalid);
 root.children.push_back({true,false,"Loose marimba.hbs"});disk.files["/sampler/instruments"]=root;
 assert(folderPath(disk,0,path,sizeof(path))&&!strcmp(path,"/sampler/instruments"));assert(sourcePath(disk,2,path,sizeof(path))&&!strcmp(path,"/sampler/instruments/Loose marimba.hbs"));assert(sourcePath(disk,34,path,sizeof(path))&&!strcmp(path,"/sampler/instruments/Collection 0/Instrument 0.hbs"));assert(folderPath(disk,31,path,sizeof(path))&&!strcmp(path,"/sampler/instruments/Collection 30"));
 std::map<unsigned,std::string> loose;folderPage(disk,0,4,[&](unsigned slot,const char* p){loose[slot]=p;});assert(loose.size()==4&&loose[0]=="/sampler/instruments"&&loose[1]=="/sampler/instruments/Collection 0");
 std::map<unsigned,std::string> sounds;sourcePage(disk,0,4,[&](unsigned slot,File&,const char* p){sounds[slot]=p;});assert(sounds.size()==1&&sounds[0]=="/sampler/instruments/Loose marimba.hbs");
 std::cout<<"Named sampler directories: 1024 sounds, real names/spaces, first 32 per folder, legal/hidden-file filtering and bounds passed\n";
}

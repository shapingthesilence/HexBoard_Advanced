#include "../src/sampler/library.h"
#include <cassert>
#include <cstring>
#include <iostream>
int main(){
 using namespace SamplerLibrary;
 assert(validSource(kFlashSource)&&validSource(kFlashSource+1025)&&!validSource(kFlashSource+1)&&!validSource(kFlashSource+1026)&&!validSource(2*kFlashSource));
 char pathBuffer[160];assert(validSource(1025)&&!validSource(1026));assert(namedPath("Factory CC0","Concert harp.hbs",pathBuffer,sizeof(pathBuffer))&&!strcmp(pathBuffer,"/sampler/instruments/Factory CC0/Concert harp.hbs"));assert(!namedPath("../escape","Piano.hbs",pathBuffer,sizeof(pathBuffer))&&!component("a/b")&&!component(".hidden")&&!component("trailing ")&&!component("a:b"));assert(sampleFile("Concert harp.hbs")&&!sampleFile("Concert harp.hbs.previous"));
 Catalog c;c.base=31*32;uint8_t page[4*kWireBytes]={};strcpy(reinterpret_cast<char*>(page+3*kWireBytes),"Harp");page[3*kWireBytes+33]=2;
 assert(!c.append(4,page,4));assert(c.append(0,page,4)&&c.count()==1&&c.source(0)==997&&!strcmp(c.name(0),"Harp"));
 auto wrong=page[3*kWireBytes+32];page[3*kWireBytes+32]=1;Entry e;assert(!decodeEntry(page+3*kWireBytes,e));page[3*kWireBytes+32]=wrong;
 memset(page,0,sizeof(page));page[0]='A';assert(!c.append(4,page,4)&&c.loaded==4); // A missing file cannot publish a phantom name.
 memset(page,0,sizeof(page));for(unsigned at=4;at<32;at+=4)assert(c.append(at,page,4));assert(c.ready&&c.source(100)==0);
 page[0]='X';page[1]=0;page[2]='Y';page[33]=2;assert(!decodeEntry(page,e));
 Catalog root;root.directories=true;assert(root.count()==1&&root.source(0)==0&&!strcmp(root.name(0),"Saved sampler patch")); // Source 1 needs an SD card and is never listed.
 static_assert(kCapacity==1024);
 std::cout<<"Sampler library: sparse stable IDs, bounded pages, malformed entries and source paths passed\n";
}

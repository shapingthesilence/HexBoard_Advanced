#pragma once
// In-memory profiles for host tests of their callers (menu, web protocol).
#include <cstring>
#include "../src/app/profiles.h"

namespace ProfilesFake {
inline Profiles::Info places[Profiles::kCount];
inline unsigned current=0,saves=0,loads=0,clears=0;inline uint32_t revision=1;
inline bool loading=false;inline const char* notice="",*refusal="";
inline void put(unsigned i,const char* name){auto& p=places[i];p=Profiles::Info{};p.used=true;strncpy(p.name,name,sizeof(p.name)-1);strcpy(p.sound,"Warm Pad");strcpy(p.tuning,"12 EDO");strcpy(p.layout,"Wicki-Hayden");strcpy(p.scale,"Major");++revision;}
inline void reset(){for(auto& p:places)p=Profiles::Info{};current=saves=loads=clears=0;loading=false;notice=refusal="";}
}
namespace Profiles {
void begin(){}void service(uint32_t){}
const Info& info(unsigned i){return ProfilesFake::places[i<kCount?i:0];}
unsigned current(){return ProfilesFake::current;}uint32_t revision(){return ProfilesFake::revision;}
bool loading(){return ProfilesFake::loading;}
const char* takeNotice(){const char* n=ProfilesFake::notice;ProfilesFake::notice="";return n;}
const char* save(unsigned i){if(*ProfilesFake::refusal)return ProfilesFake::refusal;++ProfilesFake::saves;ProfilesFake::put(i,"Warm Pad 12 EDO");ProfilesFake::current=i+1;return "";}
const char* load(unsigned i){if(*ProfilesFake::refusal)return ProfilesFake::refusal;if(!info(i).used)return "Nothing saved here";++ProfilesFake::loads;ProfilesFake::current=i+1;return "";}
const char* clear(unsigned i){if(*ProfilesFake::refusal)return ProfilesFake::refusal;++ProfilesFake::clears;ProfilesFake::places[i]=Info{};++ProfilesFake::revision;if(ProfilesFake::current==i+1)ProfilesFake::current=0;return "";}
bool validName(const char* n){const size_t l=strlen(n);return l&&l<kNameBytes&&n[0]!=' '&&n[l-1]!=' ';}
const char* rename(unsigned i,const char* n){if(*ProfilesFake::refusal)return ProfilesFake::refusal;strcpy(ProfilesFake::places[i].name,n);++ProfilesFake::revision;return "";}
}

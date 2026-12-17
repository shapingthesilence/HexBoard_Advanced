#pragma once
#include <stdint.h>
#include <algorithm>
// Core-0 library view state. Payloads and storage jobs belong to their backends.
// Navigation/formatting only reads readiness; it never initiates file I/O.
namespace LibraryBrowser {
constexpr unsigned kPageRows=32;
struct Page {
 uint16_t first=0,total=0;uint32_t ready=0,failed=0;
 bool reset(unsigned items,unsigned row=0){const unsigned base=row/kPageRows*kPageRows;const bool changed=first!=base||total!=items;first=base;total=items;if(changed)ready=failed=0;return changed;}
 void slide(unsigned items,unsigned base){const int shift=int(base)-int(first);if(shift>=32||shift<=-32)ready=failed=0;else if(shift>0){ready>>=shift;failed>>=shift;}else if(shift<0){ready<<=-shift;failed<<=-shift;}first=base;total=items;const unsigned n=count();const uint32_t mask=n==32?~0u:n?(uint32_t(1)<<n)-1:0;ready&=mask;failed&=mask;}
 int nextVisible(unsigned firstVisible,unsigned visible=10)const{for(unsigned row=std::max(unsigned(first),firstVisible);row<std::min(unsigned(first)+count(),firstVisible+visible);++row)if(!available(row))return row;return next();}
 unsigned count()const{return first<total?std::min(kPageRows,unsigned(total-first)):0;}
 bool contains(unsigned row)const{return row>=first&&row<first+count();}
 bool available(unsigned row)const{return contains(row)&&((ready>>(row-first))&1);}
 bool error(unsigned row)const{return contains(row)&&((failed>>(row-first))&1);}
 void publish(unsigned row,bool ok=true){if(contains(row)){ready|=uint32_t(1)<<(row-first);if(!ok)failed|=uint32_t(1)<<(row-first);}}
 int next()const{for(unsigned row=first;row<first+count();++row)if(!available(row))return row;return -1;}
 bool complete()const{return next()<0;}
};
inline unsigned progressRows(unsigned progress){return progress>=95?32:(progress*32+89)/90;}
}

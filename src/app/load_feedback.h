#pragma once
#include <stdint.h>
// Core-0 presentation only: suppress short jobs without delaying their work.
struct LoadFeedback {
  uint32_t started=0;bool active=false,patch=false;
  int update(int progress,bool isPatch,uint32_t now){
    if(progress<0){active=false;return -1;}
    if(!active||patch!=isPatch){active=true;patch=isPatch;started=now;}
    return uint32_t(now-started)>=200?(progress>99?99:progress):-1;
  }
};

#include <cassert>
#include "../firmware/audio/HexBoard_Audio/src/synth/render_quality.h"
int main(){
 RenderQuality::State q;q.update(4,true,2800);assert(q.tier==0&&q.interval(true)==1);
 q.update(7,true,2000);assert(q.tier==1&&q.interval(false)==2&&q.interval(true)==4);
 for(unsigned i=0;i<172;++i){q.update(3,true,1000);assert(q.tier==1);}q.update(3,true,1000);assert(q.tier==0);
 for(unsigned i=0;i<7;++i){q.update(8,true,2800);assert(!q.shedTail());}q.update(8,true,2800);assert(q.shedTail());
 q.update(8,true,2500);assert(!q.shedTail());q.update(5,true,2600);assert(q.tier==1);
}

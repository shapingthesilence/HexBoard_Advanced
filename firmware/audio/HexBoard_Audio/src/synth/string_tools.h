#pragma once
#include "natural_bow.h"
#include "protocol.h"

// Alternate contacts at the same two lattice points as Natural bow.
// The three persistent scalars and seed occupy the inactive bow state.
namespace StringTools {
enum Kind : uint8_t { Friction, Plectrum, Brush, Tremolo, Reed, Jet, Ebow };
inline Kind kind(unsigned word){
  if(word>=MusicalSpi::kTremolo&&word<=MusicalSpi::kEbow)return Kind(Tremolo+word-MusicalSpi::kTremolo);
  return word==MusicalSpi::kPlectrum?Plectrum:word==MusicalSpi::kBrush?Brush:Friction;
}
inline bool spent(Kind type,const StringBow::State& b){
  return type==Plectrum && b.noiseLow<0;
}
struct Contact {
  float position, displacement, travel;
  float level, threshold;
  uint32_t random;

  __attribute__((always_inline)) inline void prepare(Kind type,const StringBow::State& b,float force,float target,float speed){
    position=b.phase;displacement=b.grain;travel=b.noiseLow;random=b.random;
    if(type==Plectrum){
      const float pressure=std::sqrt(std::max(0.f,force));
      const float depth=NaturalBow::lift(pressure)*pressure;
      if(travel==0)travel=(.2f+1.3f*speed)*.001f;
      level=depth>1e-6f?.4f*(.4f+.6f*depth):0;
      threshold=.3f*(.3f+depth);
    }else{
      level=std::sqrt(std::max(0.f,target));
      // Logarithmic density, 15 to 600 bristles/s. log2(40) is constant.
      threshold=15.f*exp2f(5.321928095f*speed)/44100.f;
    }
  }
  __attribute__((always_inline)) inline float uniform(){
    random^=random<<13;random^=random>>17;random^=random<<5;
    return float(random>>8)*(1/16777216.f);
  }
  __attribute__((always_inline)) inline float step(Kind type,float history,float room){
    float force=0;
    if(type==Plectrum){
      // A negative step marks a spent pick. Changing pressure cannot re-arm it.
      if(travel<=0)return 0;
      displacement=.9995f*displacement+history;
      if(level>0){
        position+=travel;
        const float gap=position-displacement;
        if(gap>threshold)travel=-1;
        else force=level*gap;
      }
    }else{
      // Brush reuses the scalars for remaining frames, duration and stiffness.
      if(position==0 && level>.001f && uniform()<threshold){
        position=displacement=12+int(24*uniform());
        travel=.05f*level*(.3f+.7f*uniform());
      }
      if(position>0 && --position>0)
        force=(travel*(1-position/displacement)-.25f*history)/1.25f;
    }
    return std::clamp(force,-room,room);
  }
  __attribute__((always_inline)) inline void store(StringBow::State& b,float force)const{
    b.phase=position;b.grain=displacement;b.noiseLow=travel;b.random=random;b.force=force;
  }
};
}

#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Shared control-rate envelopes and LFOs for every engine: Physical Strings'
// Envelope/LFO sources, the wavetable amp and Mod 1/Mod 2, the rack LFO and the
// sampler amp envelope. Advanced once per voice per block; engines ramp gain
// across the block. No sample loop, allocation or transport.
namespace Modulators {
// Settings words (Sync, main, audio): 0 attack, 1 decay, 2 sustain, 3 release,
// 4 delay, 5 hold, 6 attack curve, 7 loop, 8 LFO rate, 9 shape, 10 retrigger,
// 11 phase, 12 LFO delay, 13 fade, 14 unipolar, 15 smoothing, 16 decay curve,
// 17 release curve. Curve words are 32768 for a straight line.
constexpr unsigned kSettings = 18, kAttackCurve = 6, kDecayCurve = 16, kReleaseCurve = 17;
constexpr uint16_t kLinear = 32768;
inline float seconds(uint16_t v) { return v==0?0.f:.001f*std::exp(9.903488f*v/65535.f); }
inline float bend(uint16_t v) { return std::max(-1.f,(int(v)-int(kLinear))/32767.f); }  // kLinear is exactly straight.
// Segment shape for x in 0..1 and bend in -1..1: 0 is a straight line, -1
// rises fast then settles, +1 starts slowly. One divide; the same formula
// draws the curve in Sync (envelopeCurve).
inline float curve(float x,float bend){
  if(bend==0)return x;
  const float k=std::exp(4.f*bend);
  return x/(x+k*(1.f-x));
}
// Times in seconds, sustain 0..1, curve bends -1..1.
struct EnvelopeShape {
  float attack=.01f, decay=.1f, sustain=.64f, release=.2f, delay=0, hold=0;
  float attackCurve=0, decayCurve=0, releaseCurve=0; bool loop=false;
};
// Delay, attack, hold, decay, sustain, release. A retrigger starts from the
// current level; release always falls from wherever the envelope is.
struct Envelope {
  enum Stage { Delay,Attack,Hold,Decay,Sustain,Release,Done } stage=Delay;
  float time=0,from=0,env=0;
  void startEnvelope(){stage=Delay;time=from=env=0;}
  // A silent envelope (still in delay, or released from zero) ends at once.
  void off(){if(stage!=Release&&stage!=Done){if(env<=0){stage=Done;env=0;return;}stage=Release;time=0;from=env;}}
  bool done()const{return stage==Done;}
  inline __attribute__((always_inline)) void advanceEnvelope(const EnvelopeShape& c,float dt,bool held){
    // Carry overshoot through zero/short stages, bounded to the six stages.
    float remaining=dt;
    for(unsigned n=0;n<6;++n){
      if(stage==Done){env=0;break;}if(stage==Sustain){env=c.sustain;break;}
      const float duration=stage==Delay?c.delay:stage==Attack?c.attack:stage==Hold?c.hold:stage==Decay?c.decay:c.release;
      const float step=std::min(remaining,std::max(0.f,duration-time));time+=step;remaining-=step;
      const float x=duration>0?std::min(1.f,time/duration):1;
      if(stage==Delay)env=0;else if(stage==Attack)env=from+(1-from)*curve(x,c.attackCurve);
      else if(stage==Hold)env=1;else if(stage==Decay)env=1+(c.sustain-1)*curve(x,c.decayCurve);else env=from*(1-curve(x,c.releaseCurve));
      if(time<duration)break;
      time=0;
      if(stage==Release){stage=Done;env=0;break;}
      if(stage==Decay && c.loop && held){stage=Attack;from=c.sustain;}
      else stage=Stage(unsigned(stage)+1);
      if(remaining<=0 && duration>0)break;
    }
  }
};
// Where each LFO shape starts when Phase is zero, so a note begins at the
// knob's own setting: bipolar shapes start at their centre (rising, where they
// can), unipolar ones at their lowest point. Square has no centre and starts
// high when bipolar; a falling ramp can only start at its top when unipolar.
// Rows: sine, triangle, rise, fall, square, random.
constexpr float kLfoStart[6][2]={{0,.75f},{.25f,0},{.5f,0},{.5f,0},{0,.5f},{0,0}};
inline float lfoStart(unsigned shape,bool unipolar){return kLfoStart[shape<6?shape:5][unipolar?1:0];}
// Audio core 0 publishes the clock between render jobs. A zero override
// keeps the patch's own rate; envelopes and retrigger modes stay local.
inline float tempoRate=0,tempoLogRate=0;
inline float syncedRate(float freeRate){return tempoRate>0?tempoRate:freeRate;}
inline void setTempoRate(float rate){tempoRate=rate;tempoLogRate=rate>0?std::log2(rate/440.f):0;}

struct Config : EnvelopeShape {
  // smoothing is a one-pole time constant in seconds. Random uses the same
  // setting as glide instead: it eases each step in from the one before and
  // blends toward a spline through the values, so full smoothing is a
  // continuous random curve that does not pause on the clock.
  float rate=1,phase=0,lfoDelay=0,fade=0,smoothing=0,glide=0;
  unsigned shape=0; bool retrigger=true,unipolar=false;
  void resolve(const uint16_t* v) {
    attack=seconds(v[0]);decay=seconds(v[1]);sustain=v[2]/65535.f;release=seconds(v[3]);
    delay=seconds(v[4]);hold=seconds(v[5]);loop=v[7]!=0&&(attack>0||hold>0||decay>0);
    attackCurve=bend(v[kAttackCurve]);decayCurve=bend(v[kDecayCurve]);releaseCurve=bend(v[kReleaseCurve]);
    rate=.05f*std::exp(5.991465f*v[8]/65535.f);shape=v[9]/13107;retrigger=v[10]!=0;
    lfoDelay=seconds(v[12]);fade=seconds(v[13]);unipolar=v[14]!=0;
    phase=v[11]/65535.f+lfoStart(shape,unipolar);phase-=std::floor(phase);
    glide=shape==5?v[15]/65535.f:0;smoothing=shape==5?0:.5f*v[15]/65535.f;
  }
};
inline bool validSetting(unsigned id,unsigned value){return id<kSettings&&value<=65535&&((id!=7&&id!=10&&id!=14)||value==0||value==65535)&&(id!=9||value%13107==0);}
// Random's values around the current step and the generator that draws them:
// it moves from previous() to value(); before() and next() shape the spline.
// next() reads the generator's coming value without storing it. Values are
// kept in 16 bits so every LFO keeps its size in the fixed engine slices.
struct RandomSteps {
  int16_t storedBefore=0,storedPrevious=0,storedValue=0;
  uint32_t random=1;
  inline __attribute__((always_inline)) static uint32_t draw(uint32_t r){r^=r<<13;r^=r>>17;r^=r<<5;return r;}
  inline __attribute__((always_inline)) static int16_t unit(uint32_t r){return int16_t(int32_t(r>>16)-32768+((r>>16)==0));}
  inline __attribute__((always_inline)) static float real(int16_t v){return v*(1.f/32767);}
  inline __attribute__((always_inline)) static int16_t stored(float v){return int16_t(std::lround(std::min(1.f,std::max(-1.f,v))*32767));}
  inline __attribute__((always_inline)) float before()const{return real(storedBefore);}
  inline __attribute__((always_inline)) float previous()const{return real(storedPrevious);}
  inline __attribute__((always_inline)) float value()const{return real(storedValue);}
  inline __attribute__((always_inline)) float next()const{return real(unit(draw(random)));}
  inline __attribute__((always_inline)) void rest(float v){storedBefore=storedPrevious=stored(v);}
  inline __attribute__((always_inline)) void seed(uint32_t s){random=s|1u;storedValue=unit(random=draw(random));storedBefore=storedPrevious=storedValue;}
  inline __attribute__((always_inline)) void push(){storedBefore=storedPrevious;storedPrevious=storedValue;random=draw(random);storedValue=unit(random);}
  // The value at x in 0..1 of this step. Without glide it steps. Glide eases
  // the step in over its first part (a smoothstep, which rests on each tick)
  // and blends toward a Catmull-Rom spline through the values, whose slope
  // carries through the ticks: at full glide no step is a separate S-curve,
  // so the motion does not pulse at the rate like a wobbly sine.
  inline __attribute__((always_inline)) float at(float x,float glide)const{return curve(before(),previous(),value(),next(),x,glide);}
  // The same curve through any four values; the sound editor draws it.
  inline __attribute__((always_inline)) static float curve(float a,float b,float c,float d,float x,float glide){
    if(glide<=0)return c;
    float stepped=c;
    if(x<glide){const float t=x/glide;stepped=b+(c-b)*t*t*(3-2*t);}
    float spline=b+.5f*x*((c-a)+x*((2*a-5*b+4*c-d)+x*(3*(b-c)+d-a)));
    spline=std::min(1.f,std::max(-1.f,spline));
    return stepped+(spline-stepped)*glide;
  }
};
// One envelope plus one LFO per voice.
struct State : Envelope {
  float age=0,phase=0,lfo=0;
  float level=0;  // Delay and fade, smoothed as the LFO is (Modulation::Sources).
  RandomSteps steps;
  // A gliding Random starts from rest (its lowest point when unipolar), as the
  // other shapes start at the knob's own setting.
  void start(const Config& c,uint32_t seed) {
    *this={};phase=c.phase;
    steps.seed(seed);steps.rest(c.unipolar?-1.f:0.f);
  }
  inline __attribute__((always_inline)) void advance(const Config& c,float dt,float globalPhase,bool held,const RandomSteps* global=nullptr) {
    age+=dt;
    advanceEnvelope(c,dt,held);
    float previous=phase;
    phase=c.retrigger?phase+syncedRate(c.rate)*dt:globalPhase+c.phase;phase-=std::floor(phase);
    if(c.retrigger&&phase<previous)steps.push();
    float x=phase;
    float wave=0;
    switch(c.shape){
      case 0:{ // Fast sine approximation, <=0.0011 absolute error.
        float y=4*x-2;float a=y*(2-std::fabs(y));wave=-(.225f*(a*std::fabs(a)-a)+a);break;}
      case 1:wave=1-4*std::fabs(x-.5f);break;
      case 2:wave=2*x-1;break;
      case 3:wave=1-2*x;break;
      case 4:wave=x<.5f?1:-1;break;
      default:wave=(c.retrigger||!global?steps:*global).at(x,c.glide);break;
    }
    if(c.unipolar)wave=.5f+.5f*wave;
    float strength=age<c.lfoDelay?0:c.fade>0?std::min(1.f,(age-c.lfoDelay)/c.fade):1;
    float target=wave*strength;
    float alpha=c.smoothing>0?dt/(dt+c.smoothing):1;
    lfo+=(target-lfo)*alpha;level+=(strength-level)*alpha;
  }
};

inline __attribute__((always_inline)) void advanceClock(const Config& c,float dt,float& phase,RandomSteps& steps){
  const float before=phase+c.phase-std::floor(phase+c.phase);
  phase+=syncedRate(c.rate)*dt;phase-=std::floor(phase);
  const float after=phase+c.phase-std::floor(phase+c.phase);
  if(after<before)steps.push();
}
// Shared clock for voices whose LFO does not retrigger. Advance once on core 0
// before publishing a render job, including the phase offset's random wrap.
struct Clock {
  float phase=0;
  RandomSteps steps;
  void reset(uint32_t seed){phase=0;steps.seed(seed);}
  void advance(const Config& c,float dt){
    advanceClock(c,dt,phase,steps);
  }
};
}

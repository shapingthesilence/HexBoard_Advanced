#pragma once
#include "format.h"
#include "../synth/voice_selection.h"
#include "../synth/voice_steal.h"
#include "../synth/modulators.h"
#include "../synth/mono.h"
#include "../synth/pressure_step.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>

namespace Sampler {
constexpr unsigned kBlock=128,kTaps=24,kPhases=64,kBands=8,kWindow=320,kOldWindow=128,kTransition=32;
const float kPressureStep=PressureStep::coefficient(kBlock,kRate);
constexpr float kDamperLogDrop30dB=3.45387764f;
constexpr float kDamperLoadingSeconds=.024f;
struct KernelBand {
  float ratio;
  uint8_t first,last;
  alignas(4) int16_t coefficients[(kPhases+1)*kTaps];
};
// The shared bank belongs to the exclusive engine arena, not permanent BSS.
// Conservative ratio bins ensure the actual ratio never exceeds its filter.
struct Kernels {
  // Q15 coefficients have a checked L1 bound: full-scale PCM dot products
  // fit signed 32 bits, including every fractional phase. Two packed MACs
  // interpolate adjacent phases without wide central taps or 64-bit sums.
  int16_t* data[kBands+1]={};int16_t* derivative[kBands+1]={};uint8_t first[kBands+1]={},last[kBands+1]={};float ratios[kBands+1]={};
  void load(const KernelBand (&bank)[kBands+1],int16_t* const* high,int16_t* const* delta,void(*refill)()=nullptr){
    for(unsigned b=0;b<=kBands;++b){
      const auto& band=bank[b];
      ratios[b]=band.ratio;first[b]=band.first;last[b]=band.last;
      data[b]=high[b];derivative[b]=delta[b];
      memcpy(high[b],band.coefficients,sizeof(band.coefficients));
      for(unsigned i=0;i<kPhases*kTaps;++i)delta[b][i]=int16_t(high[b][i+kTaps]-high[b][i]);
      if(refill)refill();
    }
  }
  unsigned band(double increment)const{unsigned b=0;while(b<kBands&&increment>ratios[b])++b;return b;}
};
// Each audio worker stages its own bounded SRAM windows before rendering.
// The per-sample inner loop cannot dereference PSRAM or call storage.
using Fetch=bool(*)(void*,unsigned level,uint32_t first,unsigned frames,int16_t* destination);
struct Source {const Directory* directory=nullptr;void* context=nullptr;Fetch fetch=nullptr;};
template<unsigned Capacity> struct Window {
  int16_t pcm[Capacity*2]={};int64_t first=0;unsigned count=0,channels=1;
#if defined(ARDUINO_ARCH_RP2040)
  __attribute__((noinline,optimize("O3"),section(".hb_sampler_code.stage")))
#endif
  bool prepare(const Source& source,unsigned level,int64_t begin,unsigned frames,bool loop,uint32_t loopStart=0,uint32_t loopEnd=0,bool looped=false){
    if(!source.directory||!source.fetch||frames>Capacity)return false;
    const auto& l=source.directory->levels[level];first=begin;count=frames;
    // The owning voice sets channels from its asset before this call.
    if(!loopEnd)loopEnd=l.frames;
    if(loop&&(loopStart>=loopEnd||loopEnd>l.frames))return false;
    alignas(4) int16_t interleaved[Capacity*2];
    auto* staged=channels==2?interleaved:pcm;
    unsigned written=0;
    while(written<frames){int64_t at=begin+written;
      if((loop&&at>=loopEnd)||(looped&&at<int64_t(loopStart))||(loop&&!loopStart&&at<0)){at=loopStart+(at-int64_t(loopStart))%int64_t(loopEnd-loopStart);if(at<int64_t(loopStart))at+=loopEnd-loopStart;}
      else if(at<0||at>=l.frames){const unsigned n=at<0?unsigned(std::min<int64_t>(frames-written,-at)):frames-written;memset(staged+written*channels,0,n*channels*sizeof(int16_t));written+=n;continue;}
      const unsigned n=std::min<unsigned>(frames-written,(loop?loopEnd:l.frames)-unsigned(at));
      if(!source.fetch(source.context,level,unsigned(at),n,staged+written*channels))return false;
      written+=n;
    }
    if(channels==2){
      // Window transfer is interleaved. Unpack it once per block so each
      // stereo convolution can load a packed tap pair for either channel.
      for(unsigned i=0;i<frames;++i){pcm[i]=interleaved[i*2];pcm[Capacity+i]=interleaved[i*2+1];}
    }
    return true;
  }
  template<unsigned Worker>
#if defined(__ARM_FEATURE_DSP) && defined(ARDUINO_ARCH_RP2040)
  __attribute__((always_inline))
#endif
  inline float sample(const Kernels& kernels,unsigned band,uint64_t position)const{
#if defined(__ARM_FEATURE_DSP) && defined(ARDUINO_ARCH_RP2040)
    // Separate worker instruction streams across the striped SRAM banks.
    asm volatile(".rept %c0\n nop\n .endr"::"i"(Worker?4:0));
#endif
    const int64_t index=position>>32,at=index-int(kTaps/2)+1-first;
    if(at<0||uint64_t(at)+kTaps>count)return 0;
    static_assert(kPhases==64,"Q32 phase split");const unsigned p=uint32_t(position)>>26;const float f=float(uint32_t(position)&0x03ffffffu)*(1.f/67108864.f);
    const auto* a=kernels.data[band]+p*kTaps;const auto* b=kernels.derivative[band]+p*kTaps;const auto* input=pcm+at; // Mono specialization; stereo has its own packed reader.
    int32_t s0=0,s1=0;
#if defined(__ARM_FEATURE_DSP) && defined(ARDUINO_ARCH_RP2040)
    const auto* cursor=input+kernels.first[band];
    for(unsigned t=kernels.first[band];t<kernels.last[band];t+=2){uint32_t x,c0,c1;memcpy(&x,cursor,4);cursor+=2;memcpy(&c0,a+t,4);memcpy(&c1,b+t,4);
      asm("smlad %0, %1, %2, %0" : "+r"(s0) : "r"(x), "r"(c0));
      asm("smlad %0, %1, %2, %0" : "+r"(s1) : "r"(x), "r"(c1));
    }
#else
    for(unsigned t=kernels.first[band];t<kernels.last[band];++t){const int32_t x=input[t];s0+=x*a[t];s1+=x*b[t];}
#endif
    return (float(s0)+float(s1)*f)*(1.f/(32768.f*32768.f));
  }
  template<unsigned Worker>
#if defined(__ARM_FEATURE_DSP) && defined(ARDUINO_ARCH_RP2040)
  __attribute__((always_inline))
#endif
  inline void sampleStereo(const Kernels& kernels,unsigned band,uint64_t position,float* out)const{
#if defined(__ARM_FEATURE_DSP) && defined(ARDUINO_ARCH_RP2040)
    asm volatile(".rept %c0\n nop\n .endr"::"i"(Worker?4:0));
#endif
    const int64_t at=int64_t(position>>32)-int(kTaps/2)+1-first;
    if(at<0||uint64_t(at)+kTaps>count){out[0]=out[1]=0;return;}
    static_assert(kPhases==64,"Q32 phase split");const unsigned p=uint32_t(position)>>26;const float fraction=float(uint32_t(position)&0x03ffffffu)*(1.f/67108864.f);
    const auto* base=kernels.data[band]+p*kTaps;const auto* delta=kernels.derivative[band]+p*kTaps;
    const auto* inputLeft=pcm+at;const auto* inputRight=pcm+Capacity+at;
    int32_t left=0,right=0,leftDelta=0,rightDelta=0;
    // Interpolate the two dot products per channel, as for mono. The planar
    // windows allow both channels to share each pair of packed coefficients.
    for(unsigned t=kernels.first[band];t<kernels.last[band];t+=2){
#if defined(__ARM_FEATURE_DSP) && defined(ARDUINO_ARCH_RP2040)
      uint32_t l,r,c,d;memcpy(&l,inputLeft+t,4);memcpy(&r,inputRight+t,4);memcpy(&c,base+t,4);memcpy(&d,delta+t,4);
      asm("smlad %0, %1, %2, %0" : "+r"(left) : "r"(l), "r"(c));
      asm("smlad %0, %1, %2, %0" : "+r"(right) : "r"(r), "r"(c));
      asm("smlad %0, %1, %2, %0" : "+r"(leftDelta) : "r"(l), "r"(d));
      asm("smlad %0, %1, %2, %0" : "+r"(rightDelta) : "r"(r), "r"(d));
#else
      left+=int32_t(inputLeft[t])*base[t]+int32_t(inputLeft[t+1])*base[t+1];
      right+=int32_t(inputRight[t])*base[t]+int32_t(inputRight[t+1])*base[t+1];
      leftDelta+=int32_t(inputLeft[t])*delta[t]+int32_t(inputLeft[t+1])*delta[t+1];
      rightDelta+=int32_t(inputRight[t])*delta[t]+int32_t(inputRight[t+1])*delta[t+1];
#endif
    }
    out[0]=(float(left)+float(leftDelta)*fraction)*(1.f/(32768.f*32768.f));
    out[1]=(float(right)+float(rightDelta)*fraction)*(1.f/(32768.f*32768.f));
  }

};
struct Filter {
  float x1=0,x2=0,y1=0,y2=0;
  float next(float x,const float* c){const float y=c[0]*x+c[1]*x1+c[2]*x2-c[3]*y1-c[4]*y2;x2=x1;x1=x;y2=y1;y1=std::isfinite(y)?y:0;return y1;}
};
// A fall that is straight in decibels, as a SoundFont plays its decay and
// release: `seconds` is how long 100 dB takes. The level is multiplied by one
// step a block. The step is exp(-a) as a Pade quotient and the depth a
// mantissa polynomial, so a chord's start or end calls no library. A fall
// shorter than about ten blocks keeps the stage's own line.
constexpr float kFallBlock=float(kBlock)/kRate*11.512925f; // ln(10)*100/20, for one block.
inline float fallStep(float seconds){
  if(seconds<=0)return 0;
  const float a=kFallBlock/seconds;if(a>1)return 0;
  const float even=1+a*a*(1.f/12),odd=a*.5f;return (even-odd)/(even+odd);
}
// How far below full a level lies, as a share of 100 dB: 0 at full, 1 at or under -100 dB.
inline float fallDepth(float level){
  if(level>=1)return 0;if(level<=1e-5f)return 1;
  uint32_t bits;memcpy(&bits,&level,4);const int exponent=int(bits>>23&255)-127;bits=(bits&0x7fffffu)|0x3f800000u;
  float mantissa;memcpy(&mantissa,&bits,4);
  // log2 of a mantissa in [1,2), within 0.009: 0.05 dB.
  return std::min(1.f,-(exponent+((-.33582878f*mantissa+2.f)*mantissa-1.65871759f))*.0602060f);
}
struct Voice {
  MonoSynth::Glide glide; // Retune glide (Dynamic JI), log2 Hz.
  uint32_t generation=0,age=0;uint16_t id=0,zone=0;bool held=false,sustained=false,stagingOk=true,looped=false,oldLooped=false,exactPitch=false;
  double pitch=0,position=0,increment=1,oldPosition=0,oldIncrement=1;
  unsigned level=0,oldLevel=0,band=0,oldBand=0,transition=0;
  float velocity=0,pressure=0,filter[5]={},gain=0,gainTarget=0;
  float preparedCutoff=-1,preparedResonance=-1,pressureTarget=0;bool pressureFresh=false;
  // The filter's coefficients are computed once a block and reached in a
  // straight line across it, so a pressure or motion step never lands at once.
  float filterTarget[5]={};bool filterRamp=false;
  uint16_t damperKey=65535;
  float damperGain=1, damperRate=0, damperForce=0;
  bool releaseAccentPlayed=false;
  float recentLevel=0;
  Motion modulation;uint32_t motionFrames=0;float motionReleased=-1,motionReleaseValue=0,strikeVelocity=0,noteMidi=60,volumeDecay=-1;
  // Shared block-rate amp envelope; render ramps linearly across each block.
  float lastOutput[2]={},envelopeFrom=0,envelopeTo=0,releaseSeconds=0,holdSeconds=0;Modulators::Envelope envelope;
  // Straight falls: the level now, each stage's step a block (zero keeps the stage's line) and the stage last seen.
  float fallLevel=0,fallDecay=0,fallRelease=0;uint8_t fallStage=0;bool straightRelease=false;
 Filter filters[2];Window<kWindow> window;Window<kOldWindow> oldWindow;
  VoiceSteal::Fade steal;  // Fading out for the note waiting in this slot.
};
// A note waiting for a stolen slot (VoiceSteal), with what on() needs to start it.
struct StealPending {VoiceSteal::Pending note;uint16_t key=65535;int zone=-1;unsigned damperKey=65535;bool exactPitch=false;};
struct Statistics {uint32_t noteOns=0,noteOffs=0,rejected=0,steals=0,starved=0,heldPeak=0,activePeak=0,levelChanges=0,firstStarvedZone=65535,firstStarvedFrame=0,keyDamperUpdates=0;};
struct Renderer {
  Source source;Kernels kernels;Voice voices[kVoices];Statistics stats;
  struct Staged {uint32_t changes=0,starved=0,rejected=0,firstStarvedZone=65535,firstStarvedFrame=0;} staged[2];
  float output[2][kBlock*2]={};float bend=0;bool sustain=false;uint32_t age=0;uint8_t roundRobin[kRoundRobinNotes]={};unsigned heldLimit=kDefaultHeld,activeLimit=kDefaultHeld+kTails;
  uint16_t pedalPosition=0;
  StealPending pending[kVoices];
  struct KeyDamper {uint32_t time=0;uint16_t lift=0;};
  KeyDamper keyDampers[133]={};
  MonoSynth::PolyGlide<kVoices> polyGlide;uint32_t blocks=0;
  float velocityTable[128]={};uint8_t cachedVelocityCurve=255;
  void reset(const Source& s){source=s;stats={};bend=0;sustain=false;pedalPosition=0;for(auto& p:pending)p=StealPending{};age=0;for(auto& n:roundRobin)n=0;for(auto& v:voices)v=Voice{};
    for(auto& key:keyDampers)key={};polyGlide.clear();
    heldLimit=s.directory?s.directory->header.heldVoices:kDefaultHeld;
    activeLimit=heldLimit+(s.directory?s.directory->header.tailVoices:kTails);
    cachedVelocityCurve=s.directory&&s.directory->header.zones?s.directory->zones[0].velocityCurve:255;
    if(cachedVelocityCurve>=3&&cachedVelocityCurve<=103)for(unsigned i=1;i<128;++i)velocityTable[i]=powf(i/127.f,(cachedVelocityCurve-3)*.02f);
  }
  bool looping(const Voice& v,const Asset& a)const{return a.mode==1||(a.mode==3&&(v.held||v.sustained));}
  float release(const Voice& v)const{const auto& z=source.directory->zones[v.zone];return z.release>=0?z.release:source.directory->header.release;}
  float keyRelease(const Voice& v,unsigned velocity)const{
    const auto& p=source.directory->header;const float slow=release(v);
    if(slow<=0||p.releaseResponse<=0||!velocity)return slow;
    const float fast=std::min(slow,std::max(1.f/kRate,p.fastRelease));
    const float amount=std::clamp(p.releaseResponse,0.f,1.f)*powf(std::min(velocity,127u)/127.f,p.releaseCurve);
    return slow*powf(fast/slow,amount);
  }
  void panic(){for(auto& v:voices){v.id=0;v.envelope={};v.held=v.sustained=false;v.steal.clear();}for(auto& p:pending)p=StealPending{};for(auto& key:keyDampers)key={};sustain=false;pedalPosition=0;polyGlide.clear();}
  // Applies a release, pressure or retune to a note waiting for a stolen slot.
  bool waitingEvent(uint8_t kind,uint16_t id,uint32_t generation,int32_t value=0,uint16_t pressure=0,uint8_t velocity=0){
    MusicalSpi::Event e;e.kind=kind;e.id=id;e.generation=generation;e.value=value;e.pressure=pressure;e.velocity=velocity;
    for(auto& p:pending)if(p.note.absorb(e)){if(kind==MusicalSpi::Retune)p.exactPitch=true;return true;}
    return false;
  }
  // Core 0 before the render jobs: a waiting note starts once the stolen voice
  // has faded. Note intake, like event dispatch: kept out of line.
#if defined(ARDUINO_ARCH_RP2040)
  __attribute__((noinline))
#endif
  void serviceSteals(){
    for(unsigned i=0;i<kVoices;++i){auto& p=pending[i];if(!p.note.waiting)continue;auto& v=voices[i];
      if(v.id&&!v.steal.finished())continue;
      if(v.id){v.id=0;v.envelope={};}v.steal.clear();
      const StealPending start=p;p=StealPending{};const auto& e=start.note.on;
      if(on(e.id,e.generation,e.value,e.velocity,e.pressure,start.key,start.zone,start.damperKey,start.exactPitch)&&start.note.released)off(e.id,e.generation,start.note.releaseVelocity);
    }
  }
  static void releaseEnvelope(Voice& v,float seconds){
    // A choke can interrupt a partially damped piano voice. Carry its current
    // level into the release instead of bringing back the lost energy.
    v.envelope.env*=v.damperGain;
    v.damperGain=1;v.damperKey=65535;v.damperRate=0;
    // A straight release takes `seconds` for 100 dB, so what is left of them from the level it starts at.
    v.fallRelease=v.straightRelease?fallStep(seconds):0;
    v.releaseSeconds=v.fallRelease?std::max(seconds*(1-fallDepth(v.envelope.env)),1.f/kRate):seconds;v.envelope.off();
  }
  void keyDamper(unsigned key,uint16_t lift,uint32_t time){
    if(key>=133||!source.directory||!source.directory->header.pianoDamper)return;
    auto& current=keyDampers[key];
    // Priority dispatch may deliver a strike or release before an older frame.
    const uint32_t lag=current.time-time;
    if(current.time&&lag&&lag<=250000)return;
    current={time,lift};
    ++stats.keyDamperUpdates;
  }
  Modulators::EnvelopeShape envelopeShape(const Voice& v)const{
    const auto& h=source.directory->header;const auto& z=source.directory->zones[v.zone];Modulators::EnvelopeShape e;
    e.attack=z.attack>=0?z.attack:h.attack;const float decay=v.volumeDecay<0?z.decay:v.volumeDecay;e.decay=decay>=0?decay:h.decay;e.sustain=z.sustain>=0?z.sustain:h.sustain;
    e.release=v.releaseSeconds;e.delay=z.delay;e.hold=v.holdSeconds;e.attackCurve=h.attackShape;e.decayCurve=v.fallDecay?0:h.decayShape;e.releaseCurve=v.fallRelease?0:h.releaseShape;return e;
  }
  // After the shared envelope has kept time: a straight stage's level is the last one times its step.
  // The block a stage begins in takes the share of a step that has passed.
  static void straighten(Voice& v,float sustain){
    constexpr float blocks=float(kRate)/kBlock; // A second, in blocks.
    auto& e=v.envelope;const uint8_t stage=uint8_t(e.stage);
    if(stage==Modulators::Envelope::Decay&&v.fallDecay){
      v.fallLevel=v.fallStage==stage?v.fallLevel*v.fallDecay:1-(1-v.fallDecay)*(e.time*blocks);
      e.env=std::max(v.fallLevel,sustain);
    }else if(stage==Modulators::Envelope::Release&&v.fallRelease){
      v.fallLevel=v.fallStage==stage?v.fallLevel*v.fallRelease:e.from*(1-(1-v.fallRelease)*(e.time*blocks));
      e.env=v.fallLevel;
    }
    v.fallStage=stage;
  }
  unsigned held()const{unsigned n=0;for(const auto& v:voices)n+=v.id&&v.held;for(const auto& p:pending)n+=p.note.held();return n;}
  unsigned active()const{unsigned n=0;for(const auto& v:voices)n+=v.id!=0;return n;}
  int find(uint16_t id,uint32_t generation){for(unsigned i=0;i<kVoices;++i)if(voices[i].id==id&&voices[i].generation==generation)return int(i);return -1;}
  const Motion& motion(const Voice& v)const{return v.modulation;}
  void motionOff(Voice& v){if(v.motionReleased<0){v.motionReleased=v.motionFrames/float(kRate);v.motionReleaseValue=motionEnvelope(motion(v),v.motionReleased,v.noteMidi);}}
  void off(uint16_t id,uint32_t generation,unsigned velocity=0){if(waitingEvent(MusicalSpi::Off,id,generation,0,0,uint8_t(std::min(velocity,127u))))return;const int i=find(id,generation);if(i<0)return;auto& v=voices[i];v.held=false;++stats.noteOffs;
    const auto& zone=source.directory->zones[v.zone];const auto& asset=source.directory->assets[zone.asset];
    if(asset.mode==2)return; // One-shot ignores key release but not choke/panic.
    if(source.directory->header.pianoDamper&&asset.mode==0){
      if(v.damperRate){motionOff(v);v.sustained=pedalPosition==65535;}
      return;
    }
    if(sustain)v.sustained=true;else{motionOff(v);releaseEnvelope(v,keyRelease(v,velocity));}
  }
  void pedal(bool down,uint32_t encoded=0){
    const uint16_t position=encoded?uint16_t(encoded-1):down?65535:0;
    if(sustain==down&&pedalPosition==position)return;
    sustain=down;pedalPosition=position;
    for(auto& v:voices)if(v.id&&!v.held){
      if(v.damperRate)v.sustained=position==65535;
      else if(!down&&v.sustained){v.sustained=false;motionOff(v);releaseEnvelope(v,std::min(release(v),source.directory->header.pedalRelease));}
    }
  }
  // Zones that overlap are alternates, played in turn. Each has a place in the
  // order (0 to 15) and they play in the order of their places; each semitone
  // keeps its own count, so one key played again steps through its alternates
  // whatever was played between. Alternates that share a place, as older files
  // have them, take turns in file order.
  int chooseZone(int32_t pitch,uint8_t velocity,uint16_t key=65535){
    if(!source.directory)return -1;
    const auto& d=*source.directory;
    const auto matches=[&](const Zone& z){return pitch>=z.low&&pitch<=z.high&&velocity>=z.velocityLow&&velocity<=z.velocityHigh&&(z.key==65535||z.key==key);};
    unsigned first=0,count=0;uint32_t places=0;
    d.visitZones(pitch,velocity,key,[&](unsigned i){if(matches(d.zones[i])){if(!count)first=i;++count;places|=1u<<(d.zones[i].roundRobin&15);}return true;});
    if(!count)return -1;
    if(count==1)return first;
    auto& turn=roundRobin[std::min<unsigned>(kRoundRobinNotes-1,unsigned((int64_t(std::max<int32_t>(pitch,0))*12+(1<<23))>>24))];
    const bool placed=(places&(places-1))!=0;
    const unsigned turns=placed?unsigned(__builtin_popcount(places)):count,step=turn%turns;turn=uint8_t((step+1)%turns);
    // The place whose turn it is: the step-th of those present, lowest first.
    unsigned place=0;if(placed){uint32_t left=places;for(unsigned n=0;n<step;++n)left&=left-1;place=unsigned(__builtin_ctz(left));}
    int selected=-1;unsigned seen=0;
    d.visitZones(pitch,velocity,key,[&](unsigned i){
      if(!matches(d.zones[i]))return true;
      if(placed?d.zones[i].roundRobin==place:seen==step){selected=i;return false;}
      ++seen;return true;
    });
    return selected>=0?selected:int(first);
  }
  // A played note arrived: call before on(), which also starts notes that waited.
  void arrive(){
    if(!source.directory)return;const auto& d=*source.directory;
    polyGlide.arrive(blocks,float(kBlock)/kRate,d.header.glide.config(),[&](unsigned i){const auto& v=voices[i];
      return MonoSynth::PolyGlide<kVoices>::Note{v.generation!=0&&!d.zones[v.zone].fixed,v.id&&v.held,v.age,float(v.pitch)+v.glide.offset};});
  }
  // The slide into a note, no higher than its recording can play: twice its rate at the smallest level.
  void slideIn(unsigned slot,Voice& v,const Zone& z,const Asset& a){
    const auto config=source.directory->header.glide.config();const float pitch=float(v.pitch);float from;
    if(z.fixed||!polyGlide.start(slot,pitch,config,from))return;
    v.glide.start(from,pitch,config,float(kBlock)/kRate);
    if(!v.glide.left||v.glide.offset<=0||z.keyTrack<=0)return;
    const float room=log2f(float(2/scale(a,a.levels-1)))-z.tuning()-std::max(bend,0.f)/12-v.modulation.pitchBound()/1200-.01f;
    const float highest=std::max(0.f,room/z.keyTrack-float(v.pitch-double(a.root)/(1<<24)));
    if(v.glide.offset>highest){v.glide.offset=highest;v.glide.step=highest/v.glide.left;}
  }
  bool on(uint16_t id,uint32_t generation,int32_t pitch,uint8_t velocity,uint16_t pressure=0,uint16_t key=65535,int capturedZone=-1,unsigned damperKey=65535,bool exactPitch=false){
    bool duplicate=false;for(const auto& p:pending)duplicate|=p.note.matches(id,generation);
    if(!source.directory||!id||!generation||!velocity||velocity>127||find(id,generation)>=0||duplicate){++stats.rejected;return false;}
    const auto& d=*source.directory;const int selected=capturedZone>=0?capturedZone:chooseZone(pitch,velocity,key);
    if(selected<0||unsigned(selected)>=d.header.zones){++stats.rejected;return false;}
    // Overlapping zones select one recording in round-robin order.
    const unsigned zone=unsigned(selected);const auto& z=d.zones[zone];
    if(z.choke)for(auto& v:voices)if(v.id&&d.zones[v.zone].cutBy==z.choke){v.held=v.sustained=false;motionOff(v);releaseEnvelope(v,.003f);}
    // A slot whose note waits for a fade counts as that note.
    const auto candidate=[&](unsigned i){const auto& v=voices[i];const auto& p=pending[i].note;
      if(p.waiting)return SynthVoices::Candidate{p.released?SynthVoices::Releasing:SynthVoices::Held,p.age,0.f};
      return SynthVoices::Candidate{!v.id?SynthVoices::Free:v.held?SynthVoices::Held:v.sustained?SynthVoices::Sustained:SynthVoices::Releasing,v.age,v.envelope.env*v.damperGain};
    };
    int slot=SynthVoices::choose(activeLimit,candidate,SynthVoices::Free,SynthVoices::Sustained);
    if(held()>=heldLimit||slot<0){++stats.rejected;return false;}
    if(d.header.pianoDamper&&voices[slot].sustained){
      // The same recent output used for release accents also gives the steal
      // policy a level estimate. A queued attack has not rendered audio yet.
      const auto level=[](const Voice& v){return v.motionFrames?v.recentLevel:v.gainTarget;};
      constexpr float audibleBass=.001f;
      const double incoming=double(z.fixed?d.assets[z.asset].root:pitch)/(1<<24);
      int bass=-1;
      for(unsigned i=0;i<activeLimit;++i){
        const auto& v=voices[i];
        if(!v.id||pending[i].note.waiting||level(v)<audibleBass)continue;
        if(bass<0||v.pitch<voices[bass].pitch)bass=i;
      }
      if(bass>=0&&(!voices[bass].sustained||voices[bass].noteMidi>=48||incoming<=voices[bass].pitch))bass=-1;
      int quietest=-1;
      for(unsigned i=0;i<activeLimit;++i){
        const auto& v=voices[i];
        if(int(i)==bass||!v.id||v.held||!v.sustained||pending[i].note.waiting)continue;
        if(quietest<0||level(v)<level(voices[quietest])||
           (level(v)==level(voices[quietest])&&int32_t(v.age-voices[quietest].age)<0))quietest=i;
      }
      if(quietest>=0)slot=quietest;
    }
    auto& v=voices[slot];auto& waiting=pending[slot];
    // A sounding voice fades out first; the new note starts once it has
    // (VoiceSteal), with the fade set by the incoming zone's attack.
    constexpr float kInaudible=1e-4f;
    if(waiting.note.waiting||(v.id&&v.envelope.env*v.damperGain*v.gain>=kInaudible)){
      ++stats.steals;
      if(waiting.note.waiting)++stats.rejected;  // The note that was waiting gives way.
      else{v.held=v.sustained=false;v.steal.begin(VoiceSteal::fadeFrames(z.attack>=0?z.attack:d.header.attack));}
      MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=id;e.generation=generation;e.value=pitch;e.velocity=velocity;e.pressure=pressure;
      waiting.note.begin(e,++age);waiting.key=key;waiting.zone=int(zone);waiting.damperKey=damperKey;waiting.exactPitch=exactPitch;
      return true;
    }
    if(v.id)++stats.steals;
    v.steal.clear();
    // Keep the caches allocated; resetting voice controls is bounded metadata.
    v.id=id;v.generation=generation;v.zone=zone;v.glide={};v.age=++age;v.held=true;v.sustained=false;v.looped=v.oldLooped=false;v.position=0;v.pitch=double(z.fixed?d.assets[z.asset].root:pitch)/(1<<24);v.increment=1;v.transition=0;v.strikeVelocity=(z.fixedVelocity?z.fixedVelocity:velocity)/127.f;v.velocity=z.velocityCurve==2?1:v.strikeVelocity;if(z.velocityCurve==1)v.velocity*=v.velocity;else if(z.velocityCurve>=3)v.velocity=z.velocityCurve==cachedVelocityCurve?velocityTable[z.fixedVelocity?z.fixedVelocity:velocity]:powf(v.velocity,(z.velocityCurve-3)*.02f);v.pressure=v.pressureTarget=pressure/65535.f;v.pressureFresh=true;v.filterRamp=false;v.envelope={};v.noteMidi=z.fixedNote>=0?z.fixedNote:69+(v.pitch-std::log2(440.0))*12;v.modulation=d.motionFor(zone);v.motionFrames=0;v.motionReleased=-1;v.motionReleaseValue=0;const auto& m=motion(v);v.envelope.startEnvelope();v.envelopeFrom=v.envelopeTo=0;v.releaseSeconds=release(v);v.holdSeconds=keyTime(z.hold,m.volHoldKey,v.noteMidi);v.volumeDecay=m.volDecayKey?keyTime(z.decay<0?d.header.decay:z.decay,m.volDecayKey,v.noteMidi):-1;v.fallLevel=v.fallDecay=v.fallRelease=0;v.fallStage=0;v.straightRelease=(z.straight&Zone::StraightRelease)!=0;if(z.straight&Zone::StraightDecay){const float fall=v.volumeDecay<0?z.decay:v.volumeDecay;v.fallDecay=fallStep(fall);v.volumeDecay=v.fallDecay?fall*fallDepth(z.sustain>=0?z.sustain:d.header.sustain):fall;}v.filters[0]={};v.filters[1]={};v.lastOutput[0]=v.lastOutput[1]=0;v.preparedCutoff=v.preparedResonance=-1;v.gain=0;updateGain(v);v.level=~0u;
    v.damperKey=65535;v.damperGain=1;v.damperRate=v.damperForce=0;
    v.exactPitch=exactPitch&&!z.fixed;
    v.releaseAccentPlayed=false;v.recentLevel=0;
    if(d.header.pianoDamper&&d.assets[z.asset].mode==0&&z.damper!=Zone::None){
      v.damperKey=damperKey;
      // The normal damper reaches -30 dB in Pedal release seconds. Respect
      // shorter authored endings and let light dampers take the zone's time.
      const float timeTo30dB=z.damper==Zone::Light?v.releaseSeconds*.5f:std::min(v.releaseSeconds*.5f,d.header.pedalRelease);
      constexpr float blockSeconds=float(kBlock)/kRate;
      v.damperRate=kDamperLogDrop30dB*blockSeconds/std::max(timeTo30dB,blockSeconds);
    }
    slideIn(unsigned(slot),v,z,d.assets[z.asset]);
    ++stats.noteOns;stats.heldPeak=std::max<uint32_t>(stats.heldPeak,held());stats.activePeak=std::max<uint32_t>(stats.activePeak,active());return true;
  }
  void retune(uint16_t id,uint32_t generation,int32_t pitch,unsigned glideMs=0){if(waitingEvent(MusicalSpi::Retune,id,generation,pitch))return;const int i=find(id,generation);if(i>=0&&!source.directory->zones[voices[i].zone].fixed){auto& v=voices[i];const double to=double(pitch)/(1<<24);MonoSynth::retune(v.glide,float(v.pitch),float(to),glideMs,float(kBlock)/kRate);v.pitch=to;v.exactPitch=true;}}
  void updateGain(Voice& v){const auto& p=source.directory->header;v.gainTarget=v.velocity*source.directory->zones[v.zone].gain*.5f*(1-p.pressureGain+p.pressureGain*v.pressure);}
  // The first value after note-on applies at once; later ones ramp per block.
  void pressure(uint16_t id,uint32_t generation,uint16_t value,bool landing=false){if(waitingEvent(MusicalSpi::Pressure,id,generation,0,value))return;const int i=find(id,generation);if(i<0)return;auto& v=voices[i];v.pressureTarget=value/65535.f;if(v.pressureFresh||landing){v.pressureFresh=v.pressureFresh&&!value;v.pressure=v.pressureTarget;updateGain(v);}}  // A landing skips the step ramp; the zero sent with a note-on is not one.
  double scale(const Asset& a,unsigned level)const{return level==0?1:a.mode==1?double(source.directory->levels[a.firstLevel+level].frames)/a.frames:1.0/(1u<<level);}
  template<unsigned Capacity> bool stage(Voice& v,Window<Capacity>& w,unsigned level,double position,double increment,unsigned outputFrames=kBlock,bool looped=false){
    const auto& d=*source.directory;const auto& a=d.assets[d.zones[v.zone].asset];const double factor=scale(a,level);w.channels=a.channels;
    const double first=position*factor,last=(position+(outputFrames-1)*increment)*factor;
    const int64_t begin=int64_t(std::floor(std::min(first,last)))-int(kTaps/2)+1;
    const int64_t end=int64_t(std::floor(std::max(first,last)))+int(kTaps/2)+2;
    return end-begin<=Capacity&&w.prepare(source,a.firstLevel+level,begin,unsigned(end-begin),looping(v,a),level?uint32_t(std::round(a.loopStart*factor)):a.loopStart,level?uint32_t(std::round(a.loopEnd*factor)):a.loopEnd,looped);
  }
#if defined(ARDUINO_ARCH_RP2040)
  __attribute__((noinline,optimize("O3"),section(".hb_sampler_code.control")))
#endif
  void prepareBlock(unsigned worker){
    staged[worker]={};auto& counts=staged[worker];
    if(!source.directory)return;const auto& d=*source.directory;
    constexpr float dt=float(kBlock)/kRate;
    const float pedalContact=1-pedalPosition*(1.f/65535);
    const float pedalForce=pedalContact*pedalContact;
    for(unsigned index=worker;index<kVoices;index+=2){auto& v=voices[index];if(v.id){const auto& z=d.zones[v.zone];const auto& a=d.assets[z.asset];
      // Ramp main's 8 ms pressure steps before gain, filter and motion read them.
      if(v.pressure!=v.pressureTarget){PressureStep::follow(v.pressure,v.pressureTarget,kPressureStep);updateGain(v);}
      v.envelopeFrom=v.envelope.env;v.envelope.advanceEnvelope(envelopeShape(v),dt,v.held||v.sustained);if(v.fallDecay||v.fallRelease)straighten(v,z.sustain>=0?z.sustain:d.header.sustain);v.envelopeTo=v.envelope.env;if(looping(v,a)&&v.position>=a.loopEnd){v.position=a.loopStart+std::fmod(v.position-a.loopStart,a.loopEnd-a.loopStart);v.looped=true;}
      if(v.damperRate){
        const uint16_t keyLift=v.damperKey<133?keyDampers[v.damperKey].lift:(v.held?65535:0);
        const float keyContact=1-keyLift*(1.f/65535);
        const float target=std::min(keyContact*keyContact*keyContact,pedalForce);
        // The felt loads gradually even when the key snaps back. Lifting
        // either actuator reduces pressure immediately, so re-pedaling catches.
        const float start=std::min(v.damperForce,target);
        v.damperForce=std::min(target,start+dt/kDamperLoadingSeconds);
        v.envelopeFrom*=v.damperGain;
        if(v.damperForce>0){
          const float drop=(start+v.damperForce)*(.5f*v.damperRate);
          // Approximate exp(-drop) at block rate. At the default 150 ms
          // setting the approximation differs by less than 0.002 dB/block.
          v.damperGain/=1+drop*(1+.5f*drop);
          if(v.damperGain<.001f)v.damperGain=0;
        }
        v.envelopeTo*=v.damperGain;
      }
      const auto& m=motion(v);const bool moving=m.active();const auto movement=moving?evaluateMotion(m,v.motionFrames/float(kRate),v.noteMidi,v.pressure,v.strikeVelocity,v.motionReleased,v.motionReleaseValue):MotionValue{};if(moving){updateGain(v);v.gainTarget*=movement.gain;}
      const float glide=v.glide.advance();
      const float rate=exp2f(float((v.pitch+glide-double(a.root)/(1<<24))*z.keyTrack+(z.fixed?0:bend/12)+z.tuning()+movement.pitch/1200));
      // A bend during a slide can ask for more than the recording has: hold its fastest rate.
      const double increment=glide>0?std::min(rate,2/float(scale(a,a.levels-1))):rate;unsigned level=0;
      const double maximum=moving?increment*exp2f((m.pitchBound()-movement.pitch)/1200):increment;
      while(level+1<a.levels&&maximum*scale(a,level)>=2)++level;
      const double residual=increment*scale(a,level);
      if(!std::isfinite(increment)||increment<=0||residual>2.000001){v.held=v.sustained=false;releaseEnvelope(v,.003f);v.stagingOk=false;if(v.level==~0u)v.id=0;++counts.rejected;continue;}
      const unsigned band=kernels.band(std::min(2.0,maximum*scale(a,level)));
      if(v.level!=~0u&&(v.level!=level||v.band!=band)){
        v.oldLevel=v.level;v.oldBand=v.band;v.oldPosition=v.position;v.oldIncrement=v.increment;v.oldLooped=v.looped;v.transition=kTransition;++counts.changes;
      }
      v.level=level;v.band=band;v.increment=increment;
      // Old reader retains its previous safe rate while fading. It never
      // samples an insufficiently filtered level at the new, higher rate.
      v.stagingOk=stage(v,v.window,v.level,v.position,v.increment,kBlock,v.looped);
      if(v.transition)v.stagingOk=stage(v,v.oldWindow,v.oldLevel,v.oldPosition,v.oldIncrement,v.transition,v.oldLooped)&&v.stagingOk;
      if(!v.stagingOk){++counts.starved;if(counts.firstStarvedZone==65535){counts.firstStarvedZone=v.zone;counts.firstStarvedFrame=uint32_t(v.position);}v.held=v.sustained=false;}
      const auto& header=d.header;
      const float cents=movement.filter+header.velocityCutoff*(v.strikeVelocity-1);
      const float cutoff=std::clamp(std::min(header.cutoff,d.zones[v.zone].cutoff)*
        (.25f+.75f*(1-header.pressure+v.pressure*header.pressure))*(cents?exp2f(cents/1200):1),40.f,19000.f);
      const float resonance=d.zones[v.zone].resonance<0?d.header.resonance:d.zones[v.zone].resonance;
      if(cutoff==v.preparedCutoff&&resonance==v.preparedResonance)continue;
      const bool first=v.preparedCutoff<0;v.preparedCutoff=cutoff;v.preparedResonance=resonance;
      const float omega=6.283185307179586f*cutoff/kRate;
      const float c=cosf(omega),alpha=sinf(omega)/(2*resonance),inverse=1/(1+alpha);
      float* f=v.filterTarget;f[0]=(1-c)*.5f*inverse;f[1]=(1-c)*inverse;f[2]=f[0];f[3]=-2*c*inverse;f[4]=(1-alpha)*inverse;
      // A note's first block starts on its coefficients; later ones ramp to them in render().
      if(first)memcpy(v.filter,f,sizeof(v.filter));else v.filterRamp=true;
    }}
  }
  void finishBlock(){++blocks;for(const auto& counts:staged){stats.rejected+=counts.rejected;stats.starved+=counts.starved;stats.levelChanges+=counts.changes;if(stats.firstStarvedZone==65535&&counts.firstStarvedZone!=65535){stats.firstStarvedZone=counts.firstStarvedZone;stats.firstStarvedFrame=counts.firstStarvedFrame;}}}
  // Exactly one worker owns each half. Control and staging occur before jobs.
  template<unsigned Worker>
#if defined(ARDUINO_ARCH_RP2040)
  __attribute__((noinline,optimize("O3"),aligned(32),section(".hb_sampler_code.render")))
#endif
  void render(){constexpr unsigned worker=Worker;
    auto* out=output[worker];memset(out,0,sizeof(output[worker]));if(!source.directory)return;const auto& d=*source.directory;
    const unsigned begin=worker,end=kVoices;
    for(unsigned index=begin;index<end;index+=2){auto& v=voices[index];if(!v.id)continue;const auto& z=d.zones[v.zone];const auto& a=d.assets[z.asset];const double factor=scale(a,v.level),oldFactor=v.transition?scale(a,v.oldLevel):1;
      uint64_t phase=uint64_t(v.position*factor*4294967296.0),oldPhase=uint64_t(v.oldPosition*oldFactor*4294967296.0);
      const uint64_t step=uint64_t(std::llround(v.increment*factor*4294967296.0)),oldStep=uint64_t(std::llround(v.oldIncrement*oldFactor*4294967296.0));
      const unsigned available=looping(v,a)?kBlock:std::min(kBlock,unsigned(std::max(0.0,std::ceil((a.frames-v.position)/v.increment))));unsigned rendered=0;
      const float envelopeStep=(v.envelopeTo-v.envelopeFrom)*(1.f/kBlock);float envelope=v.envelopeFrom;
      const float panLeft=std::min(1.f,1-z.pan),panRight=std::min(1.f,1+z.pan);
      // Straight lines between two stable coefficient sets stay stable.
      float filterStep[5]={};if(v.filterRamp)for(unsigned i=0;i<5;++i)filterStep[i]=(v.filterTarget[i]-v.filter[i])*(1.f/kBlock);
      for(unsigned n=0;n<available;++n){++rendered;envelope+=envelopeStep;v.gain+=(v.gainTarget-v.gain)*.02f;
        if(v.filterRamp)for(unsigned i=0;i<5;++i)v.filter[i]+=filterStep[i];
        float stereo[2]={};
        if(v.stagingOk){
          if(a.channels==2){v.window.template sampleStereo<Worker>(kernels,v.band,phase,stereo);if(v.transition){float old[2];v.oldWindow.template sampleStereo<Worker>(kernels,v.oldBand,oldPhase,old);for(unsigned c=0;c<2;++c)stereo[c]=old[c]+(stereo[c]-old[c])*(1-float(v.transition)/kTransition);}for(unsigned c=0;c<2;++c)stereo[c]=v.filters[c].next(stereo[c],v.filter)*envelope*v.gain;}
          else{float x=v.window.template sample<Worker>(kernels,v.band,phase);if(v.transition){const float old=v.oldWindow.template sample<Worker>(kernels,v.oldBand,oldPhase);x=old+(x-old)*(1-float(v.transition)/kTransition);}stereo[0]=stereo[1]=v.filters[0].next(x,v.filter)*envelope*v.gain;}
        }
        if(!v.stagingOk){for(unsigned c=0;c<2;++c)stereo[c]=v.lastOutput[c]*(1-float(n+1)/kBlock);}else{v.lastOutput[0]=stereo[0];v.lastOutput[1]=stereo[1];}
        if(v.steal.active()){const float g=v.steal.gain(n);stereo[0]*=g;stereo[1]*=g;}
        out[n*2]+=stereo[0]*panLeft;out[n*2+1]+=stereo[1]*panRight;
        phase+=step;if(v.transition){oldPhase+=oldStep;--v.transition;}
      }
      if(v.filterRamp){memcpy(v.filter,v.filterTarget,sizeof(v.filter));v.filterRamp=false;}
      if(d.header.pianoDamper)v.recentLevel=std::max(.8f*v.recentLevel,std::max(std::abs(v.lastOutput[0]),std::abs(v.lastOutput[1])));
      v.steal.advance(kBlock);
      if(v.envelope.done()||!v.damperGain||v.steal.finished())v.id=0;
      v.motionFrames+=rendered;v.position+=v.increment*rendered;v.oldPosition+=v.oldIncrement*rendered;
      if(!v.stagingOk||(!looping(v,a)&&rendered==available&&available<kBlock)){v.id=0;v.envelope={};}
    }
  }
};
}

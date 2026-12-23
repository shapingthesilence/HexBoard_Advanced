#include "../firmware/audio/HexBoard_Audio/src/synth/body.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/volume_steps.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sample_exciter.h"
#include <cassert>
#include <iostream>
#include <vector>
#include "../firmware/audio/HexBoard_Audio/src/synth/impact.h"
static double response(float frequency,unsigned material,unsigned focus=0){
 StringBody::State b;uint16_t v[4]={65535,32768,uint16_t(material),uint16_t(focus)};b.resolve(v);double input=0,output=0;
 for(unsigned n=0;n<44100;++n){if(n%128==0)b.begin();const float x=.05f*std::sin(6.28318530718f*frequency*n/44100),y=x+b.step(x);assert(std::isfinite(y)&&std::abs(y)<4);if(n>22050){input+=x*x;output+=y*y;}}
 return 10*std::log10(output/input);
}
int main(){
 StringBody::State b;uint16_t v[4]={0,32768,32768,18000};b.resolve(v);assert(!b.begin()&&b.blocks==0);
 {
   StringBody::State custom;
   uint16_t words[32]={}, controls[]={65535,32768,0,50000};
   words[0]=220*8;words[1]=0x8080;words[16]=660*8;words[17]=0xff00;
   for(unsigned morph:{0u,32768u,65535u}){
     controls[2]=morph;custom.resolve(controls,words);
     auto m=custom.modes[0];
     assert(std::abs(std::atan2(m.s,m.c)*44100/6.2831853-(220+440*morph/65535.f))<.01);
     assert((m.g==0)==(morph==65535));
   }
   words[17]=65535;custom.resolve(controls,words);assert(custom.modes[0].g>0);
   std::fill_n(words,32,65535);controls[1]=0;custom.resolve(controls,words);
   for(auto m:custom.modes)assert(m.c*m.c+m.s*m.s<1);
   custom.resolve(controls);assert(!custom.custom);
 }
 // Each bank favors its lowest mode over a neighboring off-resonant tone.
 const float roots[]={105,176,294,146.83f,146.83f,294};
 for(unsigned i=0;i<6;++i){
   const unsigned bank=(2*i+1)*65536/12;
   assert(response(roots[i],bank,55000)>response(roots[i]*1.12f,bank,55000)+4);
 }
 for(unsigned n=0;n<441000;++n){if(n%128==0){v[0]=65535;v[1]=(n/128)%2?65535:0;v[2]=(n/256)%2?65535:0;v[3]=65535;b.resolve(v);b.begin();}const float y=b.step(.1f*std::sin(n*.017f));assert(std::isfinite(y)&&std::abs(y)<8);}
 v[0]=0;b.resolve(v);for(unsigned i=0;i<100;++i)if(b.begin())for(unsigned n=0;n<128;++n)b.step(0);assert(!b.begin());for(auto& m:b.modes)assert(m.x==0&&m.y==0);
 VolumeSteps::State sequence;uint16_t levels[16]={65535,0};float min=1,max=0;for(unsigned n=0;n<44100;++n){const float gain=sequence.next(levels,2,8,1,0);assert(gain>=0&&gain<=1);min=std::min(min,gain);max=std::max(max,gain);}assert(min<.01f&&max>.99f);assert(sequence.next(levels,2,8,0,1)==1);
 // Every legal timing division remains bounded and silence is truly silent.
 for(float rate:{1.f,16.f,512.f})for(float smooth:{0.f,1.f})for(unsigned length:{1u,16u}){sequence.clear();for(unsigned n=0;n<44100;++n){const float gain=sequence.next(levels,length,rate,1,smooth);assert(std::isfinite(gain)&&gain>=0&&gain<=1);}}
 SampleExciter::Buffer sample;int16_t backing[3];sample.frames=backing;int16_t frames[3]={12000,-8000,0};const uint32_t crc=SampleProtocol::checksum(frames,3);sample.begin(3,crc);assert(!sample.write(2,0));assert(sample.write(0,int32_t(uint32_t(uint16_t(frames[0]))|(uint32_t(uint16_t(frames[1]))<<16))));assert(!sample.commit());assert(sample.write(2,0)&&sample.commit());assert(sample.length==3);assert(std::abs(sample.sample(.5f)-2000.f/32768)<1e-6);assert(sample.sample(3)==0);sample.begin(3,crc+1);sample.write(0,0);sample.write(2,0);assert(!sample.commit()&&sample.length==0);
 // Four-second PSRAM-style backing, SRAM staging and exact rational clock.
 std::vector<int16_t> pcm(64000);for(unsigned i=0;i<pcm.size();++i)pcm[i]=int16_t(20000*std::sin(i*.07));
 SampleExciter::Buffer longSample;longSample.frames=pcm.data();assert(longSample.begin(pcm.size(),SampleProtocol::checksum(pcm.data(),pcm.size())));
 for(unsigned i=0;i<pcm.size();i+=2)assert(longSample.write(i,int32_t(uint32_t(uint16_t(pcm[i]))|(uint32_t(uint16_t(pcm[i+1]))<<16))));assert(longSample.commit());
 SampleExciter::Reader reader;StringImpact::Pulse pulse;pulse.shape=4;pulse.length=176400;pulse.amplitude=1;pulse.pole=0;
 for(unsigned n=0;n<176400;++n){if(n%128==0)reader.prepare(longSample,pulse.sampleIndex);const float expected=longSample.sample(float(pulse.sampleIndex)+pulse.sampleRemainder/44100.f);const float cached=reader.sample(pulse.sampleIndex,pulse.sampleRemainder);assert(std::abs(expected-cached)<.0004f);const float rendered=StringImpact::pulse(pulse,&reader);assert(std::isfinite(rendered)&&std::abs(rendered-cached)<1e-6f);}
 assert(pulse.sampleIndex==64000&&pulse.sampleRemainder==0);reader.prepare(longSample,64000);assert(reader.sample(64000,0)==0);
 reader.prepare(longSample,100);const float staged=reader.sample(100,0);pcm[100]=0;assert(reader.sample(100,0)==staged);
 // A steady rectified envelope must not accumulate DC in the loop. The PCM
 // path remains full bandwidth; its direct waveform is unchanged.
 std::fill(pcm.begin(),pcm.end(),16384);
 StringImpact::Pulse bodyPulse;longSample.gain=1;
 StringImpact::beginSample(bodyPulse,longSample,1,.5f,44100.f/110);
 float bodyPeak=0,bodyLate=0;
 for(unsigned n=0;n<44100;++n){if(n%128==0)reader.prepare(longSample,bodyPulse.sampleIndex);const float force=StringImpact::pulse(bodyPulse,&reader);assert(std::isfinite(force));bodyPeak=std::max(bodyPeak,std::abs(force));if(n>40000)bodyLate=std::max(bodyLate,std::abs(force-bodyPulse.direct));}
 assert(bodyPeak>.05f&&bodyLate<.015f);
 // Sustain loops use a prepared shared seam, retain the rational playback
 // clock across wrap, and exit cleanly even if release falls inside the seam.
 std::vector<int16_t> seam(SampleProtocol::kCrossfadeFrames);longSample.seam=seam.data();
 for(unsigned i=0;i<pcm.size();++i)pcm[i]=int16_t((i*137)%50000-25000);
 for(unsigned fade:{0u,400u,650u})for(unsigned mode:{1u,2u})for(unsigned releaseAt:{1200u,1350u,1550u}){
  assert(longSample.configureLoop({300,1600,uint16_t(fade),uint8_t(mode)}));
  StringImpact::Pulse loopPulse;StringImpact::beginSample(loopPulse,longSample,1,.5f,44100.f/110);
  bool released=false;unsigned wraps=0,previous=0;
  for(unsigned n=0;n<300000&&loopPulse.length;++n){
   if(n%128==0&&!released&&loopPulse.sampleIndex>=releaseAt){StringImpact::releaseSample(loopPulse,longSample);released=true;}
   if(n%128==0)reader.prepare(longSample,loopPulse.sampleIndex,loopPulse.looping,loopPulse.exitAfterWrap);
   const unsigned at=loopPulse.sampleIndex;auto source=[&](unsigned pos){if(loopPulse.looping&&pos==1600)pos=300+fade;if(pos>=pcm.size())return 0.f;return float(loopPulse.looping&&fade&&pos>=1600-fade?seam[pos-(1600-fade)]:pcm[pos])/32768.f;};
   const float expected=source(at)+(source(at+1)-source(at))*loopPulse.sampleRemainder/44100.f;
   StringImpact::pulse(loopPulse,&reader);if(std::abs(loopPulse.direct-.32f*expected)>=2e-6f)std::cerr<<"loop mismatch fade="<<fade<<" mode="<<mode<<" release="<<releaseAt<<" n="<<n<<" at="<<at<<" looping="<<loopPulse.looping<<" actual="<<loopPulse.direct<<" expected="<<.32f*expected<<std::endl;assert(std::isfinite(loopPulse.direct)&&std::abs(loopPulse.direct-.32f*expected)<2e-6f);
   wraps+=loopPulse.sampleIndex<previous;previous=loopPulse.sampleIndex;
  }
  if(mode==1)assert(released&&!loopPulse.length);else assert(loopPulse.length&&wraps>30);
 }
 assert(!longSample.configureLoop({100,200,0,1}));assert(!longSample.configureLoop({0,200,101,1}));
 std::cout<<"Body resonances, coefficient edits, step edges, sample integrity and bypass passed\n";
}

#include "sampler_directory_fixture.h"
#include "audio_worker.h"
#include "../src/sampler/renderer.h"
#include "../src/sampler/key_damper.h"
#include "sampler_kernels.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/output_limiter.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/reverb.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sampler_effects.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/piano_resonance.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/piano_accent_player.h"
#include "../src/sampler/settings.h"
#include "../src/sampler/rack_record.h"
#include <map>
#include "../src/sampler/wav.h"
#include "../src/sampler/kw_cache.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sampler_engine.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sampler_reader.h"
#include <cassert>
#include <cstdlib>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>
#include <string>
#include <complex>
#include <fstream>
#include <iterator>
namespace {unsigned allocations=0,outstanding=0;size_t largestAllocation=~size_t(0),rejectedSize=0;}
#include "../firmware/audio/HexBoard_Audio/src/synth/synth_memory.h"
void* SynthMemory::allocate(size_t size){++::allocations;void* p=size<=largestAllocation&&size!=rejectedSize?malloc(size):nullptr;::outstanding+=p!=nullptr;return p;}
void* SynthMemory::allocateWith(size_t size,uint32_t flags){if(!(flags&1))return SynthMemory::allocate(size);++::allocations;void* p=malloc(size);::outstanding+=p!=nullptr;return p;}
void SynthMemory::release(void* p){if(p){--::outstanding;free(p);}}
double magnitude(const std::vector<double>& values,double frequency){double re=0,im=0,weights=0;for(unsigned n=0;n<values.size();++n){const double w=.5-.5*cos(2*M_PI*n/(values.size()-1)),phase=2*M_PI*frequency*n/Sampler::kRate;re+=w*values[n]*cos(phase);im+=w*values[n]*sin(phase);weights+=w;}return 2*hypot(re,im)/weights;}
double largestArtifact(const std::vector<double>& input,double wanted=0){
  const unsigned count=32768;assert(input.size()>=count);std::vector<std::complex<double>> bins(count);double cosine=0,sine=0,cc=0,ss=0,cs=0;
  if(wanted)for(unsigned n=0;n<count;++n){const double angle=2*M_PI*wanted*n/Sampler::kRate,c=cos(angle),s=sin(angle);cosine+=input[n]*c;sine+=input[n]*s;cc+=c*c;ss+=s*s;cs+=c*s;}
  const double determinant=cc*ss-cs*cs,a=wanted?(cosine*ss-sine*cs)/determinant:0,b=wanted?(sine*cc-cosine*cs)/determinant:0;
  for(unsigned n=0;n<count;++n){const double angle=2*M_PI*wanted*n/Sampler::kRate;bins[n]=(input[n]-a*cos(angle)-b*sin(angle))*(.5-.5*cos(2*M_PI*n/(count-1)));}
  for(unsigned i=1,j=0;i<count;++i){unsigned bit=count>>1;for(;j&bit;bit>>=1)j^=bit;j^=bit;if(i<j)std::swap(bins[i],bins[j]);}
  for(unsigned size=2;size<=count;size*=2){const std::complex<double> step=std::polar(1.,-2*M_PI/size);for(unsigned at=0;at<count;at+=size){std::complex<double> w=1;for(unsigned n=0;n<size/2;++n){const auto first=bins[at+n],second=bins[at+n+size/2]*w;bins[at+n]=first+second;bins[at+n+size/2]=first-second;w*=step;}}}
  double worst=0;for(unsigned n=10;n<count/2;++n)worst=std::max(worst,std::abs(bins[n])*4/count);return worst;
}
MusicalSpi::Event on(unsigned id,unsigned generation,double midi){MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=id;e.generation=generation;e.velocity=127;e.value=MusicalSpi::logHzForMidi(midi);return e;}
int main(int argc,char** argv){
  AudioWorker secondCore(SamplerEngine::worker);
  { // Boosted peaks must be limited before output; drive ramps stay bounded.
    SynthLimiter::InputGain drive;assert(drive.current==1&&drive.ceiling()==1&&!drive.set(13));assert(drive.set(12));
    float previous=1;for(unsigned n=0;n<16000;++n){const float g=drive.next();assert(g>=previous&&g<=drive.ceiling());previous=g;}
    assert(fabsf(previous-3.9810717f)<.0001f);
    SynthLimiter::State safety;float safe=safety.begin(.7f*drive.ceiling());for(unsigned n=0;n<128;++n)assert(.7f*drive.next()*safety.next(safe)<=.84001f);
    // A loud delayed block followed by silence remains protected when drive rises.
    safety={};safe=safety.predict(std::max(0.f,.7f)*drive.ceiling());assert(.7f*drive.next()*safety.next(safe)<=.84001f);
    assert(drive.set(0));for(unsigned n=0;n<16000;++n)drive.next();assert(drive.current==1);
  }
  assert(argc==2);const std::string dir=argv[1];
  { // Mechanical mix changes affect gain independently of the piano envelope.
    const auto mix=Sampler::kDefaultPianoMix;
    assert(std::abs(Sampler::pianoMixGain(mix[Sampler::KeyReturnLevel])-.1f)<.00001f);
    assert(Sampler::pianoMixGain(mix[Sampler::PedalLevel])<.08f);
    assert(Sampler::pianoMixGain(0)==0&&Sampler::pianoMixGain(97)==1);
    assert(Sampler::keyReturnImpact(100,0)>Sampler::keyReturnImpact(40,0));
    assert(std::abs(Sampler::keyReturnImpact(100,65535)/Sampler::keyReturnImpact(100,0)-.65f)<.00001f);
    auto muted=mix;muted[Sampler::SympatheticLevel]=0;
    Sampler::PianoMix restored;
    const auto descriptor=Sampler::encodePianoMix(true,muted);
    assert((descriptor&1)&&Sampler::decodePianoMix(descriptor,restored)&&muted==restored);
    assert(!Sampler::decodePianoMix(descriptor|0x20000000u,restored));
  }
  { // Accessory integrity, debounced pedal edges, and bounded release slots.
    using namespace Sampler::PianoAccents;
    uint8_t pianoHeader[Sampler::kHeaderBytes];
    {std::ifstream file(dir+"/companion.hbs",std::ios::binary);assert(file.read(reinterpret_cast<char*>(pianoHeader),sizeof(pianoHeader)));}
    const uint32_t pianoCrc=Sampler::u32(pianoHeader+32);
    std::vector<uint8_t> bytes(512);
    const auto put=[&](unsigned at,uint32_t word,unsigned width){for(unsigned i=0;i<width;++i)bytes[at+i]=uint8_t(word>>(i*8));};
    put(0,kMagic,4);put(4,bytes.size(),4);put(8,pianoCrc,4);put(16,4,2);put(18,kRate,2);
    for(unsigned i=0;i<4;++i){
      const unsigned p=kHeaderBytes+i*kClipBytes,at=kHeaderBytes+4*kClipBytes+i*64;
      put(p,at,4);put(p+4,32,2);put(p+6,i,1);put(p+7,60,1);
      for(unsigned j=1;j<31;++j)put(at+j*2,6000,2);
    }
    put(12,Sampler::crc32(bytes.data()+kHeaderBytes,bytes.size()-kHeaderBytes),4);
    const auto path=dir+"/companion.hba";
    const auto write=[&](){std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());};
    write();assert(SamplerEngine::validateAccents(path.c_str(),pianoCrc));
    assert(!SamplerEngine::validateAccents(path.c_str(),pianoCrc^1));
    bytes.back()=1;write();assert(!SamplerEngine::validateAccents(path.c_str(),pianoCrc));bytes.back()=0;write();
    SamplerEffects::PianoAccentPlayer player;
    assert(player.bank.decode(bytes.data(),bytes.size(),bytes.size()));player.data=bytes.data();
    player.pedal(0);player.pedal(55000);player.pedal(52000);player.pedal(55000);
    player.request(KeyReturn,60,.2f);player.request(KeyReturn,60,.3f);player.request(KeyReturn,60,.8f);
    player.request(StringRelease,72,.1f);player.request(StringRelease,48,.1f);player.request(StringRelease,54,.1f);
    float block[256]={};player.process(block);
    assert(player.starts[PedalDown]==1&&player.starts[PedalUp]==0);
    assert(player.starts[KeyReturn]==2&&player.starts[StringRelease]==2&&block[8]>.2f&&block[255]==0);
    player.pedal(10000);player.pedal(13000);player.pedal(10000);player.process(block);
    assert(player.starts[PedalUp]==1);

    assert(SamplerEngine::prepare((dir+"/companion.hbs").c_str()));
    const auto allocated=allocations;
    assert(SamplerEngine::telemetry().accentClips==4);
    MusicalSpi::Event pedal;pedal.kind=MusicalSpi::PerformanceInput;SamplerEngine::event(pedal);
    SamplerEngine::event(on(1,1,69));for(unsigned n=0;n<14;++n)SamplerEngine::render();
    pedal.id=1;SamplerEngine::event(pedal);
    auto release=on(1,1,69);release.kind=MusicalSpi::Off;SamplerEngine::event(release);
    SamplerEngine::event(on(2,1,70));for(unsigned n=0;n<14;++n)SamplerEngine::render();
    assert(SamplerEngine::held()==1&&SamplerEngine::telemetry().accentStarts[PedalDown]==1);

    // A mid-chord tuning update keeps note ownership and the sounding tail.
    const auto originalGrid=AudioTuning::grid;const auto originalRevision=AudioTuning::revision;
    SynthTuning::Grid grid;grid.count=31;for(unsigned i=0;i<31;++i)grid.pitch[i]=i/31.f;
    MusicalSpi::Event tuning;tuning.kind=MusicalSpi::TuningBegin;tuning.generation=77;tuning.id=31;
    tuning.value=int32_t(SynthTuning::bits(grid.root));tuning.timestamp_us=SynthTuning::bits(grid.period);
    SamplerEngine::event(tuning);
    release.id=2;SamplerEngine::event(release);SamplerEngine::render();
    assert(!SamplerEngine::held()&&SamplerEngine::telemetry().tuningSteps==originalGrid.count);
    SamplerEngine::event(on(3,1,69));
    auto data=tuning;data.kind=MusicalSpi::TuningData;data.timestamp_us=0;
    auto commit=data;commit.kind=MusicalSpi::TuningCommit;commit.id=0;commit.value=int32_t(grid.checksum());
    SamplerEngine::event(commit); // An interrupted map never replaces the live tuning.
    assert(SamplerEngine::held()==1&&SamplerEngine::telemetry().tuningRevision==originalRevision);
    SamplerEngine::event(tuning);
    for(unsigned i=0;i<31;++i){data.id=i;data.value=int32_t(SynthTuning::bits(grid.pitch[i]));SamplerEngine::event(data);}
    SamplerEngine::event(commit);
    assert(SamplerEngine::held()==1&&SamplerEngine::telemetry().tuningSteps==31);
    pedal.id=0;SamplerEngine::event(pedal);for(unsigned n=0;n<15;++n)SamplerEngine::render();
    const auto stats=SamplerEngine::telemetry();
    assert(stats.accentStarts[PedalUp]==1&&stats.accentStarts[KeyReturn]>=2&&stats.accentStarts[StringRelease]==2);
    assert(stats.resonancePeak>0&&allocations==allocated);
    SamplerEngine::stop();assert(!outstanding);
    AudioTuning::grid=originalGrid;AudioTuning::revision=originalRevision;
  }
  { // The shared piano is excited by dry audio and tunes to the published grid.
    using SamplerEffects::PianoResonance;
    for(unsigned count:{12u,19u,31u,13u,7u,5u}){
      SynthTuning::Grid grid;
      grid.count=count;grid.period=count==13||count==7?log2f(3):1;
      for(unsigned i=0;i<count;++i)grid.pitch[i]=i*grid.period/count;
      if(count==5)grid.pitch[2]+=.023f;
      assert(grid.valid());
      const float pitch=grid.root+grid.pitch[2],hz=exp2f(pitch);
      PianoResonance resonance;resonance.strike(grid,pitch,1);
      assert(resonance.count()>=1&&resonance.modes[0].pitch==pitch);
      if(count==7)assert(resonance.count()==1); // A missing octave stays absent.
      const auto test=[&](uint16_t pedal){
        float block[256]={};double energy=0;
        for(unsigned b=0;b<150;++b){
          for(unsigned n=0;n<128;++n)block[2*n]=block[2*n+1]=.2f*sinf(6.283185307f*hz*(b*128+n)/44100);
          resonance.process(block,pedal);
          for(unsigned n=0;n<128;++n)energy+=fabs(block[2*n]-block[2*n+1]);
        }
        return energy;
      };
      assert(test(0)==0&&test(65535)>.1&&resonance.peak>0);
      { // Solo removes exactly the dry block and keeps the identical modes. A
        // muted solo is silent once the trim ramp settles.
        PianoResonance mixed,solo,muted;mixed.strike(grid,pitch,1);solo.strike(grid,pitch,1);muted.strike(grid,pitch,1);
        double wet=0;
        for(unsigned b=0;b<150;++b){
          float dry[256],a[256],s[256],m[256];
          for(unsigned n=0;n<128;++n)dry[2*n]=dry[2*n+1]=.2f*sinf(6.283185307f*hz*(b*128+n)/44100);
          std::copy_n(dry,256,a);std::copy_n(dry,256,s);std::copy_n(dry,256,m);
          mixed.process(a,65535);solo.process(s,65535,1,true);muted.process(m,65535,0,true);
          for(unsigned n=0;n<256;++n){assert(std::abs(a[n]-dry[n]-s[n])<.00001f&&(b<40||m[n]==0));wet+=std::abs(s[n]);}
        }
        assert(wet>.1);
      }
      const float exact=grid.root+log2f(5.f/4);
      const float state=resonance.modes[0].real;
      resonance.strike(grid,exact,1,true);
      assert(resonance.modes[0].pitch==exact&&resonance.modes[0].real==state);
      float last[256];
      for(unsigned b=0;b<80;++b){std::fill_n(last,256,0);resonance.process(last,0);}
      assert(std::abs(last[0])+std::abs(last[1])<.000001f);
    }
  }
  { // Optional room: dry bypass, decorrelated tail, decay and stable feedback.
    auto verb=std::make_unique<SynthReverb::State>();assert(verb->begin());float bypass[256];for(auto& x:bypass)x=.1f;verb->process(bypass,128,0);for(auto x:bypass)assert(x==.1f);
    double early=0,late=0,stereo=0;
    for(unsigned block=0;block<1400;++block){float audio[256]={};if(!block)audio[0]=audio[1]=1;verb->process(audio,128,1);
      for(unsigned i=0;i<128;++i){float l=audio[i*2],r=audio[i*2+1];assert(std::isfinite(l)&&std::isfinite(r)&&fabs(l)<2&&fabs(r)<2);
        if(block*128+i<Sampler::kRate)early+=l*l+r*r;if(block*128+i>Sampler::kRate*3)late+=l*l+r*r;stereo+=fabs(l-r);}}
    assert(early>.01&&late<early*.01&&stereo>.1);verb->clear();float silence[256]={};verb->process(silence,128,1);for(float x:silence)assert(x==0);
    verb->end();
  }
  { // A full room never clears inside one block: at most 16 KiB per block, the
    // wet path stays silent meanwhile, and the whole network ends at zero.
    auto verb=std::make_unique<SynthReverb::State>();assert(verb->begin());
    for(unsigned block=0;block<200;++block){float audio[256]={};if(!block)audio[0]=audio[1]=1;verb->process(audio,128,1);}
    verb->clear();float first[256];for(auto& x:first)x=.25f;verb->process(first,128,1);
    for(float x:first)assert(x==.25f);  // Wet silent while stale history clears.
    auto zeros=[&]{size_t n=0;for(unsigned i=0;i<SynthReverb::kLines;++i){auto* l=SynthReverb::line(verb->buffer,i);for(int k=0;k<l->len;++k)n+=!l->samples[k];}return n;};
    unsigned blocks=1;
    for(size_t before=zeros();!verb->flush.service(verb->buffer);before=zeros()){const size_t after=zeros();assert(after>=before&&after-before<=SynthReverb::kFlushBytes/sizeof(Fixed::Sample));++blocks;}
    {const unsigned whole=unsigned((SynthReverb::kNetworkSamples*sizeof(Fixed::Sample)+SynthReverb::kFlushBytes-1)/SynthReverb::kFlushBytes);assert(blocks>=whole-1&&blocks<=whole+1);}
    for(unsigned i=0;i<SynthReverb::kLines;++i){auto* l=SynthReverb::line(verb->buffer,i);assert(!l->write);for(int k=0;k<l->len;++k)assert(!l->samples[k]);}
    float silence[256]={};verb->process(silence,128,1);for(float x:silence)assert(x==0);
    verb->end();

  }
  { // Exact-length lines, wrapped between runs of samples, render the plain
    // network (power-of-two lines, every index masked) bit for bit, through
    // room-size changes both ways, odd block lengths and a mono input.
    using Fixed::Sample;
    static_assert(SynthReverb::kNetworkSamples==21288);
    constexpr int kPow2[SynthReverb::kLines]={4096,4096,4096,4096,4096,2048,2048,1024,1024,1024};
    struct Masked{std::vector<Sample> samples;int mask=0,delay=0,write=0;
      void put(Sample value){samples[write]=value;write=(write+1)&mask;}
      Sample tap()const{return samples[(write-delay)&mask];}};
    Masked plain[SynthReverb::kLines];Sample state[4]={},coef=0,gain=0,live=0;
    for(unsigned i=0;i<SynthReverb::kLines;++i){plain[i].samples.assign(kPow2[i],0);plain[i].mask=kPow2[i]-1;plain[i].delay=int(SynthReverb::kFullDelay[i]);}
    auto lowpass=[&](Sample in,Sample& z){z+=Fixed::multiply(coef,in-z);return Fixed::multiply(live>>1,z+Fixed::multiply(gain,in-z));};
    auto reference=[&](const Sample* rIn,const Sample* lIn,Sample* rOut,Sample* lOut,int frames){
      for(int n=0;n<frames;++n){
        const Sample inR=rIn[n],inL=lIn?lIn[n]:inR;
        Sample racc=Fixed::multiply(Fixed::from(.0625f),inR),lacc=Fixed::multiply(Fixed::from(.0625f),inL);
        for(unsigned e=4;e<SynthReverb::kLines;++e){plain[e].put(lacc);const Sample out=plain[e].tap();if(e+1<SynthReverb::kLines){lacc=racc-out;racc+=out;}else lacc=out;}
        const Sample d1=lowpass(plain[0].tap(),state[0])+racc;rOut[n]=inR+d1;
        const Sample d2=lowpass(plain[1].tap(),state[1])+lacc;lOut[n]=inL+d2;
        const Sample d3=lowpass(plain[2].tap(),state[2]),d4=lowpass(plain[3].tap(),state[3]);
        plain[0].put(d1+d2+d3+d4);plain[1].put(d1-d2+d3-d4);plain[2].put(d1+d2-d3-d4);plain[3].put(d1-d2-d3+d4);
      }};
    auto* ours=SynthReverb::create();assert(ours);
    for(unsigned i=0;i<SynthReverb::kLines;++i)assert(SynthReverb::line(ours,i)->len==int(SynthReverb::kFullDelay[i]));
    uint32_t seed=7;auto noise=[&]{seed=seed*1664525u+1013904223u;return Sample(int32_t(seed)>>10);};
    const float sizes[]={1,.55f,.1f,.8f,1,.3f};
    for(unsigned block=0;block<4000;++block){
      if(block%250==0){const float size=sizes[(block/250)%6];
        for(unsigned i=0;i<SynthReverb::kLines;++i)plain[i].delay=SynthReverb::line(ours,i)->delay=std::max(8,int(SynthReverb::kFullDelay[i]*size+.5f));}
      if(block%100==0){const float liveness=.9f+.0009f*float(block%111),damp=.1f+.2f*float(block%4);SynthReverb::configure(ours,liveness,3000,damp);coef=ours->lpfcoef;gain=ours->lpfgain;live=ours->liveness;}
      const int frames=block%7?128:int(1+block%127);const bool mono=block%13==0;
      Sample a[128],b[128],ra[128],rb[128],oa[128],ob[128];
      for(int n=0;n<frames;++n){a[n]=block<3000?noise():0;b[n]=block<3000?noise():0;}
      reference(a,mono?nullptr:b,ra,rb,frames);
      SynthReverb::run(ours,a,mono?nullptr:b,oa,ob,frames,Fixed::from(1));
      assert(!std::memcmp(ra,oa,frames*sizeof(Sample))&&!std::memcmp(rb,ob,frames*sizeof(Sample)));
    }
    assert(state[0]==ours->f1state&&state[3]==ours->f4state);
    SynthReverb::destroy(ours);
  }
  { // Bounded DAHDSR motion, signed routes, pressure depth and release ownership.
    Sampler::Motion silentLfo;silentLfo.lfoVolume=6;silentLfo.lfoDelay=1;assert(Sampler::evaluateMotion(silentLfo,.5f,60,1,1).gain==1);
    Sampler::Motion m;m.delay=.1f;m.attack=.2f;m.hold=.1f;m.decay=.2f;m.sustain=.5f;m.release=.4f;m.vibratoRate=5;m.vibratoDepth=100;m.source=2;
    assert(Sampler::motionEnvelope(m,.05f,60)==0&&fabsf(Sampler::motionEnvelope(m,.2f,60)-.5f)<.0001f);
    assert(fabsf(Sampler::evaluateMotion(m,.05f,60,.5f,1).pitch-50)<.0001f);
    m.vibratoDepth=0;m.pitch=1200;assert(fabsf(Sampler::evaluateMotion(m,1,60,1,1,.8f,.5f).pitch-300)<.001f);
    assert(fabsf(Sampler::keyTime(1,100,72)-.5f)<.0001f);assert(Sampler::keyTime(0,1200,-1000)==0&&Sampler::keyTime(.001f,1200,-1000)==20&&std::isfinite(Sampler::keyTime(20,1200,1000)));
    // Sync's rack record, read by this firmware: the file validates, the record decodes to the rack Sync wrote,
    // and a damaged record fails the whole file.
    {std::ifstream racked(dir+"/rack.hbs",std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(racked)),{});auto d=std::make_unique<DirectoryFixture>(bytes);
     assert(d->header.hasRack&&d->header.hasMotion&&d->header.hasJi&&d->rackBytes);
     MusicalSpi::FxRack rack;assert(Sampler::decodeRack(d->rackBytes,rack));
     assert(rack.order[0]==7&&rack.order[1]==2&&rack.order[2]==0&&rack.values[1][0]==41000&&rack.values[11][2]==41285&&rack.steps[3]==1234);
     assert(rack.routes[0][0]==6000&&rack.routes[SynthFx::kTargets-1][SynthFx::kSources-1]==-4000&&Sampler::rackConnections(rack)==2);
     uint8_t damaged[Sampler::kRackBytes];memcpy(damaged,d->rackBytes,sizeof(damaged));damaged[20]^=1;MusicalSpi::FxRack kept;assert(!Sampler::decodeRack(damaged,kept)&&kept.order[0]==0);}
    std::ifstream input(dir+"/motion.hbs",std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});auto d=std::make_unique<DirectoryFixture>(bytes);{const uint8_t ji[Sampler::kJiSettingsBytes]={1,4,2,65,0xc2,1,0,0,0xd4,0xfe,0,0,0,0,0,0,0,0,0,0,0xe8,3,1,0};assert(d->header.hasJi&&d->performance.hasJi&&!memcmp(d->performance.ji,ji,sizeof(ji)));}assert(d->header.hasMotion);auto decoded=d->motionFor(0);assert(decoded.pitch==200&&decoded.vibratoDepth==35&&decoded.source==1&&decoded.attack==.5f&&d->zones[0].fixedVelocity==90&&fabsf(d->zones[0].resonance-2)<.001f&&d->header.roomWidth==0);
    assert(SamplerEngine::begin((dir+"/motion.hbs").c_str()));for(unsigned i=0;i<10000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();const unsigned before=allocations;SamplerEngine::event(on(1,1,69));for(unsigned b=0;b<300;++b)SamplerEngine::render();auto release=on(1,1,69);release.kind=MusicalSpi::Off;SamplerEngine::event(release);for(unsigned b=0;b<200;++b)SamplerEngine::render();assert(allocations==before&&!SamplerEngine::held()&&!SamplerEngine::telemetry().starved&&SamplerEngine::telemetry().levelChanges<5);SamplerEngine::stop();assert(!outstanding);
  }
  { // Further records, read by label: groups say who silences whom, a record this firmware does not know is passed
    // over, and one marked as needing to be understood refuses the sound and says why.
    const auto read=[&](const char* name){std::ifstream file(dir+name,std::ios::binary);return std::vector<uint8_t>((std::istreambuf_iterator<char>(file)),{});};
    for(const char* name:{"/groups.hbs","/groups-paged.hbs"}){
      const auto bytes=read(name);auto d=std::make_unique<DirectoryFixture>(bytes);
      assert(d->header.hasMore&&d->header.zones==4&&!d->newer);
      const uint8_t expected[4][2]={{1,0},{2,1},{200,200},{0,0}};
      for(unsigned z=0;z<4;++z)assert(d->zones[z].choke==expected[z][0]&&d->zones[z].cutBy==expected[z][1]);
      // Damage inside the section fails the file's checksum; a section that lies about its length fails by itself.
      Sampler::Header h;assert(Sampler::decodeHeader(bytes.data(),h));DirectoryFixture again(h);
      const size_t section=Sampler::kHeaderBytes+h.assets*Sampler::kAssetBytes+h.levels*Sampler::kLevelBytes+h.zones*Sampler::kZoneBytes+h.pages*4+Sampler::kPerformanceBytes;
      assert(bytes[section]==Sampler::kMoreMark&&bytes[section+8]==Sampler::kGroupsRecord&&bytes[section+8+8+8]=='z');
      auto wrong=bytes;wrong[section+4]+=4;const uint32_t crc=Sampler::crc32(wrong.data()+Sampler::kHeaderBytes,h.metadata-Sampler::kHeaderBytes);
      for(unsigned i=0;i<4;++i)wrong[28+i]=uint8_t(crc>>(8*i));memset(wrong.data()+36,0,4);const uint32_t head=Sampler::crc32(wrong.data(),Sampler::kHeaderBytes);for(unsigned i=0;i<4;++i)wrong[36+i]=uint8_t(head>>(8*i));
      assert(Sampler::decodeHeader(wrong.data(),h)&&!again.decode(wrong.data(),wrong.size())&&!again.newer);
      assert(again.decode(bytes.data(),bytes.size()));
    }
    {const auto bytes=read("/newer.hbs");Sampler::Header h;assert(Sampler::decodeHeader(bytes.data(),h)&&h.hasMore);DirectoryFixture later(h);
     assert(!later.decode(bytes.data(),bytes.size())&&later.newer);
     const auto good=read("/groups.hbs");assert(later.decode(good.data(),good.size())&&!later.newer);}
    // A file without the section keeps its one number for both: a group silences itself.
    {const auto bytes=read("/kit.hbs");auto d=std::make_unique<DirectoryFixture>(bytes);assert(!d->header.hasMore&&d->zones[0].cutBy==d->zones[0].choke);}
    // Notes silence the regions cut by their group, and only those.
    {Sampler::Header h;h.assets=h.levels=1;h.zones=3;auto d=std::make_unique<DirectoryFixture>(h);const auto pitch=[](double midi){return MusicalSpi::logHzForMidi(midi);};
     d->assets[0].root=pitch(60);d->assets[0].frames=d->levels[0].frames=1<<20;d->assets[0].levels=1;
     const auto zone=[&](unsigned i,double midi,uint8_t group,uint8_t cut){auto& z=d->zones[i];z.low=pitch(midi-.5)+1;z.high=pitch(midi+.5);z.choke=group;z.cutBy=cut;};
     zone(0,42,1,0);zone(1,46,2,1);zone(2,49,0,0); // Closed hi-hat, open hi-hat, a cymbal in no group.
     Sampler::Source source{d.get(),nullptr,[](void*,unsigned,uint32_t,unsigned n,int16_t* out){std::fill_n(out,n,0);return true;}};
     auto r=std::make_unique<Sampler::Renderer>();r->reset(source);
     const auto block=[&]{r->prepareBlock(0);r->prepareBlock(1);r->finishBlock();};
     const auto ringing=[&](uint16_t id){const int v=r->find(id,1);return v>=0&&r->voices[v].held;};
     assert(r->on(1,1,pitch(46),100)&&r->on(2,1,pitch(49),100));block();assert(ringing(1)&&ringing(2));
     assert(r->on(3,1,pitch(42),100));block();assert(!ringing(1)&&ringing(2)&&ringing(3)); // Closed cuts open, not the cymbal.
     assert(r->on(4,1,pitch(46),100));block();assert(ringing(3)&&ringing(4));              // Open does not cut closed.
     assert(r->on(5,1,pitch(42),100));block();assert(ringing(3)&&!ringing(4)&&ringing(5)); // Closed does not cut itself here.
     r->panic();}
    // Regions that overlap take turns in the order of their places, each semitone keeping its own count.
    {Sampler::Header h;h.assets=h.levels=1;h.zones=7;auto d=std::make_unique<DirectoryFixture>(h);const auto pitch=[](double midi){return MusicalSpi::logHzForMidi(midi);};
     d->assets[0].root=pitch(60);d->assets[0].frames=d->levels[0].frames=1<<20;d->assets[0].levels=1;
     const auto zone=[&](unsigned i,double low,double high,uint8_t place){auto& z=d->zones[i];z.low=pitch(low-.5)+1;z.high=pitch(high+.5);z.roundRobin=place;};
     zone(0,60,61,3);zone(1,60,61,0);zone(2,60,61,1); // Three alternates on two keys, stored out of order, with a place left empty.
     zone(3,64,64,0);zone(4,64,64,0);                 // Two that share a place, as older files have them.
     zone(5,67,67,5);zone(6,70,70,0);                 // One alone, whatever its place.
     auto r=std::make_unique<Sampler::Renderer>();r->reset({d.get(),nullptr,nullptr});
     const auto next=[&](double midi){return r->chooseZone(pitch(midi),100);};
     assert(next(60)==1&&next(60)==2);
     assert(next(61)==1);                 // Another key starts its own order,
     assert(next(64)==3&&next(67)==5);    // and other keys between do not disturb this one's:
     assert(next(60)==0&&next(60)==1&&next(61)==2&&next(61)==0);
     assert(next(64)==4&&next(64)==3&&next(67)==5&&next(70)==6&&next(72)==-1);
     r->reset({d.get(),nullptr,nullptr});assert(next(60)==1&&next(64)==3);} // A sound starts from the first.
  }
  { // A kit's key may hold several sounds: the strike's velocity picks among bands, and sounds that
    // answer the same strike play in turn. Other keys are untouched, whatever pitch the layout gives them.
    std::ifstream file(dir+"/layered-kit.hbs",std::ios::binary);const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
    auto d=std::make_unique<DirectoryFixture>(bytes);assert(d->header.zones==6);
    auto r=std::make_unique<Sampler::Renderer>();r->reset({d.get(),nullptr,nullptr});
    const auto pitch=[](double midi){return MusicalSpi::logHzForMidi(midi);};
    const auto plays=[&](unsigned key,unsigned velocity,double midi=60){const int z=r->chooseZone(pitch(midi),uint8_t(velocity),uint16_t(key));return z<0?-1:int(d->zones[z].asset);};
    assert(plays(5,1)==0&&plays(5,63)==0&&plays(5,64)==1&&plays(5,127)==1);
    assert(plays(9,100)==2&&plays(9,20)==3&&plays(9,100)==4&&plays(9,100)==2);   // In turn, whatever the velocity.
    assert(plays(11,90)==5&&plays(11,90)==5&&plays(5,90,72)==1);
    assert(plays(7,100)==-1&&plays(65535,100)==-1);                              // A key with no sound, and a note from no key.
  }
  { // Straight falls. A SoundFont's decay and release fall in a straight line in decibels, and their times are
    // those of a 100 dB fall: a falls record carries them, and the renderer multiplies the level once a block.
    const auto read=[&](const char* name){std::ifstream file(dir+name,std::ios::binary);return std::vector<uint8_t>((std::istreambuf_iterator<char>(file)),{});};
    for(const char* name:{"/falls.hbs","/falls-paged.hbs"}){
      const auto bytes=read(name);auto d=std::make_unique<DirectoryFixture>(bytes);
      assert(d->header.hasMore&&d->header.zones>=3&&!d->newer);
      // Pitch protection may split a region; each piece keeps its region's falls. Find them by their release.
      unsigned seen=0;
      for(unsigned z=0;z<d->header.zones;++z){const auto& zone=d->zones[z];
        if(zone.straight==(Sampler::Zone::StraightDecay|Sampler::Zone::StraightRelease)){assert(fabsf(zone.decay-4)<1e-4f&&fabsf(zone.release-2)<1e-4f&&fabsf(zone.sustain-.1f)<1e-4f);seen|=1;}
        else if(zone.straight==Sampler::Zone::StraightRelease){assert(fabsf(zone.release-45)<1e-4f&&zone.decay==0);seen|=2;}   // Longer than a region's own record can say.
        else{assert(!zone.straight&&fabsf(zone.decay-.3f)<1e-4f&&fabsf(zone.release-.2f)<1e-4f);seen|=4;}}
      assert(seen==7);
      // Without the record's times the same regions hold curved stages: shorter, and never past 20 seconds.
      Sampler::Zone own;const size_t first=Sampler::kHeaderBytes+d->header.assets*Sampler::kAssetBytes+d->header.levels*Sampler::kLevelBytes;
      assert(Sampler::decodeZone(bytes.data()+first,own)&&!own.straight&&own.decay>1&&own.decay<3.5f&&own.release>.5f&&own.release<1.5f);
      // A record of the wrong length for the regions is refused.
      Sampler::Header h;assert(Sampler::decodeHeader(bytes.data(),h));DirectoryFixture again(h);
      const size_t section=Sampler::kHeaderBytes+h.assets*Sampler::kAssetBytes+h.levels*Sampler::kLevelBytes+h.zones*Sampler::kZoneBytes+h.pages*4+Sampler::kPerformanceBytes;
      assert(bytes[section]==Sampler::kMoreMark&&bytes[section+8]==Sampler::kFallsRecord);
      auto wrong=bytes;wrong[section+8]='G';const uint32_t crc=Sampler::crc32(wrong.data()+Sampler::kHeaderBytes,h.metadata-Sampler::kHeaderBytes);
      for(unsigned i=0;i<4;++i)wrong[28+i]=uint8_t(crc>>(8*i));memset(wrong.data()+36,0,4);const uint32_t head=Sampler::crc32(wrong.data(),Sampler::kHeaderBytes);for(unsigned i=0;i<4;++i)wrong[36+i]=uint8_t(head>>(8*i));
      assert(Sampler::decodeHeader(wrong.data(),h)&&!again.decode(wrong.data(),wrong.size())&&!again.newer);
    }
    // The step and the depth are worked out without the maths library: against it.
    for(float seconds:{.04f,.1f,.5f,2.f,18.f,60.f}){const float a=Sampler::kFallBlock/seconds,exact=expf(-a);assert(fabsf(Sampler::fallStep(seconds)-exact)<a*a*a*a*a/500+3e-7f);}
    assert(Sampler::fallStep(.02f)==0&&Sampler::fallStep(0)==0);
    for(float level:{1.f,.9f,.5f,.1f,.01f,1e-3f,3e-5f})assert(fabsf(Sampler::fallDepth(level)+log10f(level)/5)<6e-4f);
    assert(Sampler::fallDepth(2)==0&&Sampler::fallDepth(0)==1&&Sampler::fallDepth(1e-6f)==1);
    // Played: 100 dB in four seconds down to a sustain 20 dB under, then 100 dB in two seconds from there.
    {Sampler::Header h;h.assets=h.levels=1;h.zones=2;h.decayShape=-.74f;h.releaseShape=-.74f;auto d=std::make_unique<DirectoryFixture>(h);const auto pitch=[](double midi){return MusicalSpi::logHzForMidi(midi);};
     d->assets[0].root=pitch(60);d->assets[0].frames=d->levels[0].frames=1<<22;d->assets[0].levels=1;
     const auto zone=[&](unsigned i,double low,double high,uint8_t straight){auto& z=d->zones[i];z.low=pitch(low-.5)+1;z.high=pitch(high+.5);z.attack=0;z.decay=4;z.sustain=.1f;z.release=2;z.straight=straight;};
     zone(0,48,59,Sampler::Zone::StraightDecay|Sampler::Zone::StraightRelease);zone(1,60,72,0);
     Sampler::Source source{d.get(),nullptr,[](void*,unsigned,uint32_t,unsigned n,int16_t* out){std::fill_n(out,n,0);return true;}};
     auto r=std::make_unique<Sampler::Renderer>();r->reset(source);
     constexpr double dt=double(Sampler::kBlock)/Sampler::kRate;
     const auto block=[&]{r->prepareBlock(0);r->prepareBlock(1);r->finishBlock();};
     const auto level=[&](uint16_t id){const int v=r->find(id,1);return v<0?-200.:20*log10(std::max(1e-10,double(r->voices[v].envelope.env)));};
     assert(r->on(1,1,pitch(50),100)&&r->on(2,1,pitch(64),100));
     // The decay: 25 dB a second, in a straight line, and it stops at the sustain after 0.8 s.
     double worst=0,curved=0;unsigned blocks=0;
     for(;blocks*dt<1.2;++blocks){block();const double t=(blocks+1)*dt,want=std::max(-20.,-25*t);
       worst=std::max(worst,fabs(level(1)-want));curved=std::max(curved,fabs(level(2)-want));
       if(blocks)assert(r->voices[r->find(1,1)].envelopeFrom>=r->voices[r->find(1,1)].envelopeTo);}
     assert(worst<.15&&fabs(level(1)+20)<.01);
     // The other region still runs its four seconds along the sound's curve, nowhere near that line.
     assert(curved>5&&level(2)>-20);
     // Released from 20 dB down: 50 dB a second from there, silent after the 1.6 s that 80 dB takes.
     r->off(1,1);r->off(2,1);worst=0;unsigned heard=0;const int one=r->find(1,1);assert(one>=0);
     for(unsigned b=0;b<unsigned(1.7/dt);++b){block();const double t=(b+1)*dt;if(r->voices[one].envelope.done())break;++heard;if(t<1.55)worst=std::max(worst,fabs(level(1)-(-20-50*t)));}
     assert(worst<.01&&fabs(heard*dt-1.6)<.01&&r->voices[one].envelope.done()&&r->voices[one].envelope.env==0);
     // A choke's three milliseconds stay a short line, straight region or not.
     assert(r->on(3,1,pitch(50),100));block();const int three=r->find(3,1);assert(three>=0);
     r->releaseEnvelope(r->voices[three],.003f);assert(!r->voices[three].fallRelease);block();block();assert(r->voices[three].envelope.done());
     r->panic();}
  }
  { // Width zero is mono; long decay stays finite and retains more late energy.
    auto energy=[](float decay,float width){auto r=std::make_unique<SynthReverb::State>();assert(r->begin());double energy=0;for(unsigned b=0;b<1400;++b){float audio[Sampler::kBlock*2]={};if(!b)audio[0]=audio[1]=1;r->process(audio,Sampler::kBlock,1,decay,.5f,width);for(unsigned n=0;n<Sampler::kBlock;++n){assert(std::isfinite(audio[n*2])&&std::isfinite(audio[n*2+1]));if(!width&&b>100)assert(fabsf(audio[n*2]-audio[n*2+1])<.00001f);if(b>350)energy+=audio[n*2]*audio[n*2]+audio[n*2+1]*audio[n*2+1];}}r->end();return energy;};assert(energy(4,1)>energy(.4f,0)*100);
  }
  { // Header-only settings edits preserve PCM and recover complete old/new headers.
    std::ifstream input(dir+"/sine.hbs",std::ios::binary);const std::vector<uint8_t> original((std::istreambuf_iterator<char>(input)),{});uint8_t changed[128];memcpy(changed,original.data(),128);assert(Sampler::editHeaderSetting(changed,7,110)&&Sampler::editHeaderSetting(changed,8,58982)&&Sampler::editHeaderSetting(changed,12,12000)&&Sampler::editHeaderSetting(changed,13,3200)&&Sampler::editHeaderSetting(changed,14,0)&&Sampler::editHeaderSetting(changed,15,0));changed[106]=8;changed[107]=2;assert(Sampler::editHeaderSetting(changed,12,12000));Sampler::Header profile;assert(Sampler::decodeHeader(changed,profile)&&profile.heldVoices==8&&profile.tailVoices==2);
    struct PowerLoss{};
    struct Disk {
      std::map<std::string,std::vector<uint8_t>> files;std::string failing;int failure=-1;
      struct File {Disk* disk=nullptr;std::string path;unsigned at=0;bool valid=false;
        explicit operator bool()const{return valid;}unsigned size(){return disk->files[path].size();}void close(){}void flush(){}bool seek(unsigned n){at=n;return valid;}
        int read(uint8_t* p,unsigned n){auto& b=disk->files[path];if(at+n>b.size())return 0;memcpy(p,b.data()+at,n);at+=n;return n;}
        unsigned write(const uint8_t* p,unsigned n){const bool fail=disk->failure>=0&&path==disk->failing;const unsigned count=fail?std::min<unsigned>(n,disk->failure):n;auto& b=disk->files[path];if(at+count>b.size())b.resize(at+count);memcpy(b.data()+at,p,count);at+=count;if(fail){disk->failure=-1;throw PowerLoss{};}return count;}
      };
      bool exists(const char* p){return files.count(p);}bool remove(const char* p){return files.erase(p);}
      File open(const char* p,int mode){if(mode==2)files[p].clear();return {this,p,0,exists(p)};}
    } disk;
    const char* path="/sampler/instruments/Pianos/Test piano.hbs";
    disk.files[path]=original;assert(Sampler::writeSettings(disk,path,changed,0,1,2));assert(!memcmp(disk.files[path].data(),changed,128)&&!disk.exists(Sampler::kSettingsJournal));assert(std::equal(original.begin()+128,original.end(),disk.files[path].begin()+128));
    for(const auto* target:{path,Sampler::kSettingsJournal})for(unsigned count:{0u,37u,98u,127u,128u,300u,511u,512u}){
      disk.files.clear();disk.files[path]=original;disk.failing=target;disk.failure=count;
      try{Sampler::writeSettings(disk,path,changed,0,1,2);}catch(const PowerLoss&){}
      assert(Sampler::recoverSettings(disk,0,1));const auto& bytes=disk.files[path];assert(!memcmp(bytes.data(),original.data(),128)||!memcmp(bytes.data(),changed,128));assert(std::equal(original.begin()+128,original.end(),bytes.begin()+128));assert(!disk.exists(Sampler::kSettingsJournal));
    }
    assert(Sampler::editHeaderSetting(changed,Sampler::kEnsembleParameter,16384));
    assert(Sampler::editHeaderSetting(changed,Sampler::kDriveParameter,32768));
    assert(Sampler::editHeaderSetting(changed,Sampler::kVelocityCutoffParameter,6000));
    assert(Sampler::decodeHeader(changed,profile)&&std::abs(profile.ensemble-.25f)<.0001f&&std::abs(profile.drive-.5f)<.0001f&&profile.velocityCutoff==1200);
    assert(!Sampler::editHeaderSetting(changed,Sampler::kVelocityCutoffParameter,9601));
    assert(!Sampler::editHeaderSetting(changed,Sampler::kFirstPianoMixParameter,122));
    assert(Sampler::editHeaderSetting(changed,Sampler::kFirstPianoMixParameter+Sampler::SympatheticLevel,0));
    assert(Sampler::editHeaderSetting(changed,Sampler::kFirstPianoMixParameter+Sampler::SympatheticLevel,127));
    assert(Sampler::decodeHeader(changed,profile)&&profile.pianoMix[Sampler::SympatheticLevel]==127);
    assert(std::abs(Sampler::pianoMixGain(127)-std::pow(10.f,36.f/20))<.001f);
    assert(Sampler::editHeaderSetting(changed,Sampler::kFirstPianoMixParameter+Sampler::SympatheticLevel,0));
    assert(Sampler::sameInstrumentHeader(original.data(),changed));
    assert(Sampler::decodeHeader(changed,profile)&&profile.pianoMix[Sampler::SympatheticLevel]==0);
    uint8_t invalid[128];memcpy(invalid,changed,128);invalid[64]='X';memset(invalid+36,0,4);const auto crc=Sampler::crc32(invalid,128);for(unsigned n=0;n<4;++n)invalid[36+n]=crc>>(n*8);disk.files[path]=original;assert(!Sampler::writeSettings(disk,path,invalid,0,1,2));assert(disk.files[path]==original);assert(!Sampler::settingsPath("/sampler/instruments/../other.hbs"));assert(!Sampler::editHeaderSetting(changed,7,1));
  }
  { // Derived piano caches bind to the pinned source profile and reject corrupt
    // headers, overlapping data, changed loops, and excessive residency.
    uint8_t header[512];Sampler::PianoCacheEntry entries[Sampler::kPianoCount],decoded[Sampler::kPianoCount];uint32_t total=512;
    for(unsigned i=0;i<Sampler::kPianoCount;++i){const auto frames=Sampler::kPianoSamples[i].loopEnd?Sampler::kPianoSamples[i].loopEnd:128u;entries[i]={frames,total,1234};total=Sampler::aligned(total+frames*2);}
    Sampler::encodePianoCache(header,entries,total);assert(Sampler::decodePianoCache(header,total,decoded));
    const auto corrupt=[&](unsigned at,uint32_t value){Sampler::encodePianoCache(header,entries,total);Sampler::put32(header+at,value);Sampler::put32(header+16,0);Sampler::put32(header+16,Sampler::crc32(header,512));assert(!Sampler::decodePianoCache(header,total,decoded));};
    corrupt(4,2);corrupt(12,total+512);corrupt(32+8,0);corrupt(32+16,1);corrupt(32+24,4);corrupt(480,1);corrupt(32+4,0xffffffffu);
    Sampler::encodePianoCache(header,entries,total);header[100]^=1;assert(!Sampler::decodePianoCache(header,total,decoded));
  }
  { // The production progressive path: demand priority, ownership, partial
    // polyphony, immutable publication, completion and injected card faults.
    SamplerReader::testDelay(2);SamplerReader::testFailAfter(-1);
    assert(SamplerEngine::begin((dir+"/progressive.hbs").c_str()));const unsigned before=allocations;
    auto status=SamplerEngine::loading();assert(status.phase==1&&status.readyAssets==0&&status.voiceLimit==4);
    SamplerEngine::service(); // Let background work start before the key demands a different root.
    SamplerEngine::event(on(1,1,72));assert(SamplerEngine::loading().pending==1);
    SamplerEngine::event(on(1,1,72));assert(SamplerEngine::loading().pending==1&&SamplerEngine::telemetry().rejected==1); // Duplicate capture cannot reselect a root or add another pending note.
    auto release=on(1,9,72);release.kind=MusicalSpi::Off;SamplerEngine::event(release);assert(SamplerEngine::loading().pending==1);
    release.generation=1;SamplerEngine::event(release);assert(!SamplerEngine::loading().pending);
    SamplerEngine::event(on(2,1,72));
    auto retune=on(2,1,74);retune.kind=MusicalSpi::Retune;SamplerEngine::event(retune);
    const auto sectors=SamplerReader::sectors();for(unsigned b=0;b<20;++b)SamplerEngine::render();assert(sectors==SamplerReader::sectors()&&!SamplerEngine::held());
    for(unsigned n=0;n<10000&&!SamplerEngine::loading().readyAssets;++n){SamplerEngine::service();SamplerEngine::render();}
    status=SamplerEngine::loading();assert(status.phase==1&&status.readyAssets==1&&SamplerEngine::held()==1); // Requested second root won.
    std::vector<double> delayedPitch;const auto heldSectors=SamplerReader::sectors();
    for(unsigned b=0;b<100;++b){const auto* out=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock;++n)delayedPitch.push_back(out[n*2]/2147483648.);}
    assert(SamplerReader::sectors()==heldSectors&&magnitude(delayedPitch,440*std::pow(2.,(74-69)/12.))>.04); // Retune was captured while loading; no card access is needed to sustain this root.
    SamplerEngine::event(on(3,1,60));assert(SamplerEngine::loading().pending==1); // First root is still unavailable.
    for(unsigned i=4;i<=10;++i)SamplerEngine::event(on(i,1,72));
    assert(SamplerEngine::held()==4&&SamplerEngine::loading().pending==5);
    for(unsigned n=0;n<20000&&SamplerEngine::loading().phase==1;++n){SamplerEngine::service();SamplerEngine::render();}
    status=SamplerEngine::loading();assert(status.phase==2&&status.readyAssets==2&&status.voiceLimit==16&&!status.pending&&SamplerEngine::held()==9);
    assert(SamplerEngine::telemetry().notes==9&&SamplerEngine::telemetry().starved==0&&allocations==before);
    SamplerEngine::panic();assert(!SamplerEngine::held()&&!SamplerEngine::loading().pending);SamplerEngine::stop();assert(!outstanding);
    assert(SamplerEngine::begin((dir+"/progressive.hbs").c_str()));for(unsigned i=1;i<=20;++i)SamplerEngine::event(on(i,1,72));
    for(unsigned n=0;n<20000&&SamplerEngine::loading().phase==1;++n)SamplerEngine::service();
    assert(SamplerEngine::held()==16&&SamplerEngine::loading().pending==4);release.id=1;release.generation=1;SamplerEngine::event(release);SamplerEngine::service();
    assert(SamplerEngine::held()==16&&SamplerEngine::loading().pending==3); // Completion must not strand pending notes when a slot opens.
    SamplerEngine::panic();assert(!SamplerEngine::loading().pending);SamplerEngine::stop();assert(!outstanding);
    assert(SamplerEngine::begin((dir+"/progressive.hbs").c_str()));SamplerEngine::event(on(1,1,72));
    for(unsigned n=0;n<10000&&!SamplerEngine::loading().readyAssets;++n)SamplerEngine::service();
    SamplerEngine::service();assert(SamplerEngine::held()==1);
    SamplerEngine::event(on(2,1,60));assert(SamplerEngine::loading().pending==1);
    SamplerEngine::event(on(2,2,72));assert(!SamplerEngine::loading().pending&&SamplerEngine::held()==2);
    for(unsigned n=0;n<20000&&SamplerEngine::loading().phase==1;++n)SamplerEngine::service();
    assert(SamplerEngine::held()==2&&SamplerEngine::telemetry().notes==2); // A newer ready-root press cancels an older pending generation of this key.
    SamplerEngine::panic();SamplerEngine::stop();assert(!outstanding);
    assert(SamplerEngine::begin((dir+"/bad-pcm.hbs").c_str()));SamplerEngine::event(on(1,1,69));
    for(unsigned n=0;n<10000&&SamplerEngine::loading().phase==1;++n)SamplerEngine::service();
    assert(SamplerEngine::loading().phase==3&&!SamplerEngine::held()&&!SamplerEngine::loading().readyAssets&&!SamplerEngine::loading().pending);SamplerEngine::stop();assert(!outstanding);
    SamplerReader::testFailAfter(0);assert(SamplerEngine::begin((dir+"/sine.hbs").c_str()));SamplerEngine::service();SamplerEngine::stop();assert(!outstanding); // Cancel an outstanding read.
    assert(SamplerEngine::begin((dir+"/sine.hbs").c_str()));SamplerEngine::event(on(1,1,69));for(unsigned n=0;n<10;++n)SamplerEngine::service();
    assert(SamplerEngine::loading().phase==3&&!SamplerEngine::loading().pending&&!SamplerEngine::held());SamplerEngine::stop();SamplerReader::testDelay(0);SamplerReader::testFailAfter(-1);assert(!outstanding);
    std::cout<<"Progressive sampler: priority, canceled/stale notes, 4-to-16 voices, CRC/read failure, no render I/O or playback allocations passed.\n";
  }
  { // Engine/card teardown can fragment SRAM. Kernels, voices and the room
    // must fit separate holes; partial allocations must unwind.
    largestAllocation=96*1024;
    assert(SamplerEngine::prepare((dir+"/sine.hbs").c_str()));
    SamplerEngine::event(on(1,1,69));const auto before=allocations;bool signal=false;
    for(unsigned b=0;b<12;++b){const auto* block=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock*2;++n)signal|=block[n]!=0;}
    assert(signal&&allocations==before);SamplerEngine::stop();assert(!outstanding);
    rejectedSize=sizeof(SynthReverb::State);
    assert(!SamplerEngine::begin((dir+"/sine.hbs").c_str()));
    assert(!strcmp(SamplerEngine::error(),"reverb_memory")&&!outstanding);
    rejectedSize=sizeof(SynthDelay::Line)+SynthReverb::kFullDelay[6]*sizeof(Fixed::Sample);  // A line after earlier ones succeeded.
    assert(!SamplerEngine::begin((dir+"/sine.hbs").c_str()));
    assert(!strcmp(SamplerEngine::error(),"reverb_memory")&&!outstanding);
    rejectedSize=0;largestAllocation=~size_t(0);
  }
  { // Instrument replacement owns sample data, not the sampler arena. Cancel
    // in-flight work, refresh metadata, and survive faults without rebuilding DSP.
    SamplerReader::testDelay(2);assert(SamplerEngine::begin((dir+"/progressive.hbs").c_str()));
    const auto started=SamplerEngine::lifetimeStatus();
    SamplerEngine::event(on(1,5,60));SamplerEngine::service();
    SamplerEngine::pause();const auto sectors=SamplerReader::sectors();
    for(unsigned b=0;b<10;++b){SamplerEngine::service();const auto* silence=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock*2;++n)assert(!silence[n]);}
    assert(SamplerReader::sectors()==sectors);
    assert(SamplerEngine::replaceInstrument(2,(dir+"/kit.hbs").c_str()));
    assert(SamplerEngine::ready()&&SamplerEngine::selectedInstrument()==2&&!SamplerEngine::held()&&!SamplerEngine::loading().pending);
    SamplerEngine::resume();for(unsigned n=0;n<10000&&SamplerEngine::loading().phase==1;++n)SamplerEngine::service();
    assert(SamplerEngine::loading().phase==2);
    auto press=on(4,2,69);press.reserved=133;SamplerEngine::event(press);assert(SamplerEngine::held()==1);SamplerEngine::render();
    // Read-only metadata pauses SD ownership while keeping held voices and
    // release processing alive. Explicit replacement maintenance still silences.
    SamplerEngine::pause(false);const auto reads=SamplerReader::sectors();bool heard=false;
    for(unsigned b=0;b<8;++b){SamplerEngine::service();const auto* audio=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock*2;++n)heard|=audio[n]!=0;}
    assert(heard&&SamplerReader::sectors()==reads&&SamplerEngine::held()==1);
    auto release=press;release.kind=MusicalSpi::Off;SamplerEngine::event(release);assert(!SamplerEngine::held());SamplerEngine::resume(false);
    auto after=SamplerEngine::lifetimeStatus();assert(after.arenas==started.arenas&&after.kernelBuilds==started.kernelBuilds&&after.stops==started.stops&&after.instruments==started.instruments+1);
    SamplerEngine::pause();assert(!SamplerEngine::replaceInstrument(3,(dir+"/missing.hbs").c_str()));SamplerEngine::resume();
    assert(SamplerEngine::ready()&&!SamplerEngine::held());const auto* silent=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock*2;++n)assert(!silent[n]);
    assert(SamplerEngine::replaceInstrument(4,(dir+"/sine.hbs").c_str()));
    for(unsigned n=0;n<10000&&SamplerEngine::loading().phase==1;++n)SamplerEngine::service();assert(SamplerEngine::loading().phase==2);
    after=SamplerEngine::lifetimeStatus();assert(after.arenas==started.arenas&&after.kernelBuilds==started.kernelBuilds&&after.stops==started.stops);
    SamplerEngine::stop();assert(!SamplerEngine::ready()&&!outstanding&&SamplerEngine::lifetimeStatus().stops==started.stops+1);
    SamplerEngine::selectInstrument(0);SamplerReader::testDelay(0);
    std::cout<<"Sampler lifecycle: arena and kernels retained across selection, metadata pause, canceled I/O, load failure and recovery; explicit synth stop releases all memory.\n";
  }
  { // Voice reservations survive HBS decoding and progressive load completion.
    assert(SamplerEngine::begin((dir+"/voices.hbs").c_str()));assert(SamplerEngine::loading().voiceLimit==2);
    for(unsigned n=0;n<10000&&SamplerEngine::loading().phase==1;++n)SamplerEngine::service();
    assert(SamplerEngine::loading().phase==2&&SamplerEngine::loading().voiceLimit==2);assert(SamplerEngine::telemetry().heldLimit==2&&SamplerEngine::telemetry().voiceSlots==3);
    SamplerEngine::event(on(1,1,69));SamplerEngine::event(on(2,1,69));SamplerEngine::event(on(3,1,69));assert(SamplerEngine::held()==2);
    uint8_t changed[128];{std::ifstream f(dir+"/voices.hbs",std::ios::binary);f.read(reinterpret_cast<char*>(changed),128);}changed[106]=15;changed[107]=4;assert(Sampler::editHeaderSetting(changed,12,0)&&SamplerEngine::updateSettings(changed)&&!SamplerEngine::held()&&SamplerEngine::loading().voiceLimit==1);SamplerEngine::event(on(4,1,69));SamplerEngine::event(on(5,1,69));assert(SamplerEngine::held()==1);
    SamplerEngine::stop();assert(!outstanding);
    std::ifstream input(dir+"/voices.hbs",std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});Sampler::Header header;assert(Sampler::decodeHeader(bytes.data(),header)&&header.heldVoices==2&&header.tailVoices==1);
    auto invalid=[&](unsigned at,unsigned value){auto b=bytes;b[at]=value;memset(b.data()+36,0,4);const auto crc=Sampler::crc32(b.data(),128);for(unsigned i=0;i<4;++i)b[36+i]=crc>>(8*i);assert(!Sampler::decodeHeader(b.data(),header));};
    invalid(107,5);invalid(115,0x80);invalid(127,0x1e); // 5,000 ms is the longest glide; 114-119 hold envelope bends; -32768 is out of range.
  }
  { // Delayed/held envelopes and key release during delay remain bounded.
    // The sampler shares the block-rate Modulators envelope.
    const float block=float(Sampler::kBlock)/Sampler::kRate;Modulators::EnvelopeShape h;h.attack=0;h.decay=.01f;h.sustain=.5f;h.delay=1.5f*block;h.hold=1.5f*block;
    Modulators::Envelope e;e.startEnvelope();e.advanceEnvelope(h,block,true);assert(e.env==0);e.advanceEnvelope(h,block,true);assert(e.env==1);e.advanceEnvelope(h,block,true);assert(e.env==1);
    e.advanceEnvelope(h,block,true);assert(e.env<1&&e.env>.5f);for(unsigned i=0;i<8;++i)e.advanceEnvelope(h,block,true);assert(e.env==.5f);
    e.startEnvelope();h.delay=.1f;e.off();e.advanceEnvelope(h,block,false);assert(e.env==0&&e.done());
  }
  { // Glide: kept in the header's spare bits beside the voices and the piano
    // flag, sliding chords, and never past what a recording can play.
    uint8_t header[128];{std::ifstream f(dir+"/voices.hbs",std::ios::binary);f.read(reinterpret_cast<char*>(header),128);}
    Sampler::Header before,after;assert(Sampler::decodeHeader(header,before)&&!before.glide.word&&!before.glide.config().polyGlide());
    for(unsigned ms:{1u,321u,4096u,5000u})for(unsigned choices=0;choices<8;++choices){
      const unsigned word=ms|choices<<13;assert(Sampler::editHeaderSetting(header,Sampler::kGlideParameter,word)&&Sampler::decodeHeader(header,after));
      assert(after.glide.word==word&&after.heldVoices==before.heldVoices&&after.tailVoices==before.tailVoices&&after.pianoDamper==before.pianoDamper);
      const auto c=after.glide.config();assert(c.polyGlide()&&c.glideMs==ms&&(c.poly==MonoSynth::PolyNearest)==bool(choices&1)&&c.always()==!(choices&2)&&c.rate()==bool(choices&4));
    }
    // Switched off, it keeps its word, beside any number of streamed voices.
    assert(Sampler::editHeaderSetting(header,Sampler::kGlideOffParameter,1)&&Sampler::decodeHeader(header,after)&&after.glide.off&&!after.glide.config().polyGlide()&&after.glide.config().glideMs==5000&&after.heldVoices==before.heldVoices);
    assert(Sampler::Glide::of(after.glide.config()).word==after.glide.word&&Sampler::Glide::of(after.glide.config()).off&&Sampler::editHeaderSetting(header,Sampler::kGlideOffParameter,0)&&Sampler::decodeHeader(header,after)&&after.glide.config().polyGlide());
    assert(!Sampler::editHeaderSetting(header,Sampler::kGlideOffParameter,2));
    assert(!Sampler::editHeaderSetting(header,Sampler::kGlideParameter,5001)&&!Sampler::editHeaderSetting(header,Sampler::kResonanceSoloParameter,0));
    Sampler::Header h;h.assets=h.levels=h.zones=1;h.glide.word=1000|Sampler::Glide::kNearest;
    auto d=std::make_unique<DirectoryFixture>(h);const auto pitch=[](double midi){return MusicalSpi::logHzForMidi(midi);};
    d->assets[0].root=pitch(60);d->assets[0].frames=d->levels[0].frames=1<<20;d->assets[0].levels=1;auto& zone=d->zones[0];zone.low=pitch(0);zone.high=pitch(127);
    Sampler::Source source{d.get(),nullptr,[](void*,unsigned,uint32_t,unsigned n,int16_t* out){std::fill_n(out,n,0);return true;}};
    auto r=std::make_unique<Sampler::Renderer>();r->reset(source);uint32_t generation=0;
    const auto block=[&]{r->prepareBlock(0);r->prepareBlock(1);r->finishBlock();};
    const auto play=[&](double midi)->Sampler::Voice&{r->arrive();assert(r->on(++generation,1,pitch(midi),100));return r->voices[r->find(generation,1)];};
    auto& low=play(48);auto& high=play(60);assert(!low.glide.left&&!high.glide.left);for(unsigned b=0;b<20;++b)block();
    auto& a=play(50);auto& b=play(57);assert(std::abs(a.glide.offset+2/12.f)<1e-4f&&std::abs(b.glide.offset-3/12.f)<1e-4f);
    block();assert(std::abs(b.increment-1)<.01);for(unsigned n=0;n<360;++n)block();assert(!a.glide.left&&std::abs(a.increment-std::exp2(-10/12.))<1e-4);
    // From three octaves up it starts an octave above the root, the fastest a single level plays.
    r->panic();h.glide.word=1000;d->header.glide=h.glide;play(72);for(unsigned n=0;n<20;++n)block();r->voices[0].id=0;r->voices[0].pitch+=2;auto& c=play(60);
    assert(c.glide.left&&c.glide.offset>.98f&&c.glide.offset<1);r->bend=2;for(unsigned n=0;n<360;++n){block();assert(c.id&&c.increment<=2.000001);}assert(!r->stats.rejected&&!c.glide.left);
    // A drum's fixed pitch neither slides nor is slid from.
    r->bend=0;r->panic();zone.fixed=true;play(60);for(unsigned n=0;n<20;++n)block();assert(!play(70).glide.left);
  }
  { // Both pedal types share a piano; lifting and re-pedaling preserve release progress.
    Sampler::Header h;h.assets=h.levels=h.zones=1;h.pianoDamper=true;h.pedalRelease=.14f;
    auto d=std::make_unique<DirectoryFixture>(h);
    const auto pitch=MusicalSpi::logHzForMidi(60);
    d->assets[0].root=pitch;d->assets[0].frames=d->levels[0].frames=4096;
    auto& zone=d->zones[0];zone.low=zone.high=pitch;zone.tuneCents=4;zone.release=.5f;
    Sampler::Source source{d.get(),nullptr,[](void*,unsigned,uint32_t,unsigned n,int16_t* out){std::fill_n(out,n,0);return true;}};
    auto r=std::make_unique<Sampler::Renderer>();r->reset(source);
    assert(r->on(1,1,pitch,100));r->prepareBlock(0);r->prepareBlock(0);
    auto& v=r->voices[0];
    assert(std::abs(v.increment-std::exp2(4./1200))<1e-6);
    const float level=v.damperGain;
    r->pedal(true);r->off(1,1,100);r->prepareBlock(0);
    assert(v.sustained&&v.damperGain==level);
    r->pedal(false,32769);for(unsigned i=0;i<3;++i)r->prepareBlock(0);
    const float beforeHalf=v.damperGain;r->prepareBlock(0);
    const float halfStep=-logf(v.damperGain/beforeHalf);
    assert(halfStep>0&&!v.sustained);
    r->pedal(false);for(unsigned i=0;i<7;++i)r->prepareBlock(0);
    const float beforeFull=v.damperGain;r->prepareBlock(0);
    const float caught=v.damperGain;
    assert(-logf(caught/beforeFull)>3.9f*halfStep);
    r->pedal(true,65536);r->prepareBlock(0);
    assert(v.sustained&&v.damperGain==caught);
    float releasedGain=0;
    for(unsigned velocity:{0u,64u,127u}){
      r->panic();assert(r->on(1,2,pitch,100));r->prepareBlock(0);
      r->off(1,2,velocity);
      r->prepareBlock(0);
      assert(v.damperGain>.995f&&v.damperGain<1&&v.damperForce<.13f);
      for(unsigned block=1;block<52;++block)r->prepareBlock(0);
      // 52 blocks are 151 ms including the force ramp, about 30 dB down.
      assert(v.damperGain>.031f&&v.damperGain<.033f);
      if(!velocity)releasedGain=v.damperGain;
      else assert(v.damperGain==releasedGain);
    }
    zone.damper=Sampler::Zone::Light;
    r->panic();assert(r->on(1,2,pitch,100));r->off(1,2,127);
    for(unsigned block=0;block<56;++block)r->prepareBlock(0);
    assert(v.damperGain>.12f&&v.damperGain<.13f);
    r->panic();zone.damper=Sampler::Zone::None;
    assert(r->on(1,2,pitch,100));r->prepareBlock(0);r->off(1,2,127);
    assert(!v.held&&!v.damperRate&&v.envelope.stage!=Modulators::Envelope::Release);
    assert(Sampler::keyDamperLift(340)==65535&&Sampler::keyDamperLift(240)==65535);
    assert(Sampler::keyDamperLift(160)==32767&&Sampler::keyDamperLift(81)>0&&Sampler::keyDamperLift(80)==0);
    r->panic();zone.damper=Sampler::Zone::Normal;
    r->keyDamper(3,65535,1000);assert(r->on(1,3,pitch,100,0,65535,-1,3));
    r->prepareBlock(0);assert(v.damperGain==1);
    r->keyDamper(3,32767,2000);r->prepareBlock(0);r->prepareBlock(0);
    const float partial=v.damperGain;assert(partial<1&&v.held);
    assert(v.damperForce>.124f&&v.damperForce<.126f);
    r->keyDamper(3,65535,3000);r->keyDamper(3,0,2500);r->prepareBlock(0);
    assert(v.damperGain==partial); // Lifting the damper arrests decay and stale frames cannot close it.
    r->pedal(true);r->keyDamper(3,0,4000);r->off(1,3,127);r->prepareBlock(0);
    assert(v.damperGain==partial&&v.sustained);
    r->pedal(false,32769);r->prepareBlock(0);const float halfPedal=v.damperGain;
    assert(halfPedal<partial&&v.damperForce<.13f);
    r->pedal(false);r->prepareBlock(0);
    assert(v.damperGain<halfPedal&&v.damperForce>.24f&&v.damperForce<.25f);
    const float dampedLevel=v.envelopeTo;
    zone.choke=zone.cutBy=1;r->keyDamper(3,65535,5000);
    assert(r->on(2,4,pitch,100,0,65535,-1,3));r->prepareBlock(0);
    assert(v.envelope.stage==Modulators::Envelope::Release&&fabsf(v.envelopeFrom-dampedLevel)<.0001f);
  }
  { // Prefer a quiet sustained piano note while keeping the audible bass.
    Sampler::Header h;h.assets=h.levels=h.zones=1;h.heldVoices=3;h.tailVoices=0;h.pianoDamper=true;
    auto d=std::make_unique<DirectoryFixture>(h);
    auto r=std::make_unique<Sampler::Renderer>();r->reset({d.get(),nullptr,nullptr});
    r->pedal(true);
    const auto strike=[&](unsigned id,unsigned midi){
      assert(r->on(id,1,MusicalSpi::logHzForMidi(midi),100,0,65535,0));
    };
    const auto ring=[&](unsigned id,unsigned midi,float level){
      strike(id,midi);r->off(id,1);
      auto& v=r->voices[r->find(id,1)];v.motionFrames=Sampler::kBlock;v.recentLevel=level;
    };
    ring(1,33,.02f);ring(2,60,.2f);ring(3,72,.05f);
    strike(4,76);
    assert(r->find(1,1)>=0&&r->find(2,1)>=0&&r->find(3,1)<0);
    strike(5,33);
    assert(r->find(1,1)<0&&r->find(4,1)>=0);
    r->off(5,1);
    auto& bass=r->voices[r->find(5,1)];bass.motionFrames=Sampler::kBlock;bass.recentLevel=.0001f;
    strike(6,78);
    assert(r->find(5,1)<0&&r->stats.steals==3);
  }
  { // A pedal-held stereo steal fades the old voice to silence on both channels
    // (VoiceSteal), then the new voice takes the slot at the next block.
    Sampler::Header h;h.assets=h.levels=h.zones=2;h.heldVoices=1;h.tailVoices=0;h.pianoDamper=true;
    auto d=std::make_unique<DirectoryFixture>(h);
    const auto pitch=MusicalSpi::logHzForMidi(60);
    for(unsigned i=0;i<2;++i){
      d->assets[i].root=pitch;d->assets[i].frames=d->levels[i].frames=4096;
      d->assets[i].channels=2;d->assets[i].levels=1;d->assets[i].firstLevel=i;
      d->zones[i].asset=i;d->zones[i].low=d->zones[i].high=pitch;
    }
    d->zones[0].pan=.5f;d->zones[1].pan=-.25f;
    Sampler::Source source{d.get(),nullptr,[](void*,unsigned asset,uint32_t,unsigned n,int16_t* out){
      for(unsigned i=0;i<n;++i){out[i*2]=asset?6000:12000;out[i*2+1]=asset?3000:-8000;}return true;
    }};
    auto r=std::make_unique<Sampler::Renderer>();r->reset(source);
    int16_t taps[(Sampler::kPhases+1)*Sampler::kTaps]={},delta[Sampler::kPhases*Sampler::kTaps]={};
    for(unsigned i=0;i<=Sampler::kPhases;++i)taps[i*Sampler::kTaps+Sampler::kTaps/2-1]=32767;
    r->kernels.data[0]=taps;r->kernels.derivative[0]=delta;r->kernels.ratios[0]=2;r->kernels.last[0]=Sampler::kTaps;
    const auto render=[&](){r->serviceSteals();r->prepareBlock(0);r->render<0>();};
    assert(r->on(1,1,pitch,127,0,65535,0));r->pedal(true);r->off(1,1);render();
    const float previous[]={r->output[0][Sampler::kBlock*2-2],r->output[0][Sampler::kBlock*2-1]};
    assert(previous[0]>.02f&&previous[1]<-.02f);
    assert(r->on(2,1,pitch,127,0,65535,1)&&r->stats.steals==1&&r->active()==1&&r->held()==1);render();
    float faded[Sampler::kBlock*2];memcpy(faded,r->output[0],sizeof(faded));
    const unsigned frames=VoiceSteal::fadeFrames(0);
    for(unsigned channel=0;channel<2;++channel){
      assert(fabsf(faded[channel]-previous[channel])<.01f*fabsf(previous[channel]));
      for(unsigned frame=1;frame<Sampler::kBlock;++frame)assert(fabsf(faded[2*frame+channel]-faded[2*frame-2+channel])<fabsf(previous[channel])/20);
      for(unsigned frame=frames-1;frame<Sampler::kBlock;++frame)assert(faded[2*frame+channel]==0);
    }
    assert(r->find(2,1)<0);render();assert(r->find(2,1)>=0&&r->voices[r->find(2,1)].motionFrames==Sampler::kBlock);
    // A release that arrives while the note waits is applied once it starts.
    r->off(2,1);assert(r->on(3,1,pitch,127,0,65535,0)&&r->stats.steals==2);r->off(3,1);assert(r->held()==0);
    render();render();const int late=r->find(3,1);assert(late>=0&&!r->voices[late].held);
  }
  { // Attack history is zero-filled; later interior-loop history wraps to the
    // loop's end instead of accidentally reading attack frames again.
    Sampler::Header h;h.assets=h.levels=1;h.zones=2;auto d=std::make_unique<DirectoryFixture>(h);d->levels[0].frames=16;
    std::vector<int16_t> pcm(16);for(unsigned i=0;i<16;++i)pcm[i]=int16_t(i);
    struct Context {std::vector<int16_t>* pcm;} context{&pcm};
    Sampler::Source source{d.get(),&context,[](void* p,unsigned,uint32_t at,unsigned frames,int16_t* out){const auto& pcm=*static_cast<Context*>(p)->pcm;if(at+frames>pcm.size())return false;memcpy(out,pcm.data()+at,frames*2);return true;}};
    Sampler::Window<32> window;assert(window.prepare(source,0,-2,8,true,4,12,false));assert(window.pcm[0]==0&&window.pcm[1]==0&&window.pcm[2]==0&&window.pcm[7]==5);
    assert(window.prepare(source,0,10,8,true,4,12,false));const int16_t wrap[]={10,11,4,5,6,7,8,9};assert(!memcmp(window.pcm,wrap,sizeof(wrap)));
    assert(window.prepare(source,0,2,8,true,4,12,true));assert(window.pcm[0]==10&&window.pcm[1]==11&&window.pcm[2]==4);
    assert(!window.prepare(source,0,0,8,true,12,4));
    d->header.assets=d->header.levels=d->header.zones=1;d->assets[0].root=MusicalSpi::logHzForMidi(60);d->zones[0].low=0;d->zones[0].high=16*(1<<24);d->zones[0].velocityCurve=76;
    auto renderer=std::make_unique<Sampler::Renderer>();renderer->reset(source);
    assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),64));
    assert(std::abs(renderer->voices[0].velocity-std::pow(64.f/127,1.46f))<1e-6f);
    renderer->panic();d->header.heldVoices=2;d->header.tailVoices=1;renderer->reset(source);
    assert(renderer->heldLimit==2&&renderer->activeLimit==3);
    assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),64)&&renderer->on(2,1,MusicalSpi::logHzForMidi(60),64));
    assert(!renderer->on(3,1,MusicalSpi::logHzForMidi(60),64));renderer->off(1,1);assert(renderer->on(3,1,MusicalSpi::logHzForMidi(60),64));
    renderer->off(2,1);assert(renderer->on(4,1,MusicalSpi::logHzForMidi(60),64)&&renderer->active()==3);
    d->header.heldVoices=1;d->header.tailVoices=0;renderer->reset(source);assert(renderer->activeLimit==1);
    assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),64));renderer->off(1,1);assert(renderer->on(2,1,MusicalSpi::logHzForMidi(60),64)&&renderer->active()==1);
    d->header.heldVoices=16;d->header.tailVoices=4;renderer->reset(source);assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),64));
    // The first real pressure after note-on applies at once; later steps only set
    // the target that each block ramps toward (PressureStep, 8 ms).
    d->header.pressureGain=.75f;renderer->pressure(1,1,0);assert(std::abs(renderer->voices[0].gainTarget-renderer->voices[0].velocity*.125f)<1e-6f);
    // The zero sent with a note-on is not the landing: the first real value is.
    renderer->pressure(1,1,32768);assert(std::abs(renderer->voices[0].pressure-.5f)<1e-4f);
    // A later part of the landing also applies at once; anything else ramps.
    renderer->pressure(1,1,49152,true);assert(std::abs(renderer->voices[0].pressure-.75f)<1e-4f);
    renderer->pressure(1,1,32768);assert(std::abs(renderer->voices[0].pressure-.75f)<1e-4f);renderer->voices[0].pressure=.5f;
    renderer->pressure(1,1,65535);assert(std::abs(renderer->voices[0].pressure-.5f)<1e-4f&&renderer->voices[0].pressureTarget==1);
    {auto& v=renderer->voices[0];unsigned blocks=0;while(v.pressure!=v.pressureTarget&&blocks<100){PressureStep::follow(v.pressure,v.pressureTarget,Sampler::kPressureStep);++blocks;}
     assert(blocks>=8&&blocks<=40);renderer->updateGain(v);assert(std::abs(v.gainTarget-v.velocity*.5f)<1e-6f);
     assert(std::abs(Sampler::kPressureStep-(1-std::exp(-128.f/(44100*.008f))))<1e-6f);}
    d->header.pressureGain=0;
    d->header.releaseResponse=1;d->header.release=1;d->header.fastRelease=.08f;d->header.pedalRelease=.15f;
    // Release times feed the shared envelope's release stage (seconds).
    auto arm=[&](){renderer->panic();assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),110));renderer->voices[0].envelope.env=1;renderer->voices[0].envelope.stage=Modulators::Envelope::Sustain;};
    auto released=[&](){return renderer->voices[0].envelope.stage==Modulators::Envelope::Release;};
    arm();renderer->off(1,1,0);const auto slow=renderer->voices[0].releaseSeconds;assert(released()&&std::abs(slow-1.f)<1e-6f);
    arm();renderer->off(1,1,127);const auto fast=renderer->voices[0].releaseSeconds;assert(std::abs(fast-.08f)<1e-6f&&fast<slow);
    arm();renderer->off(1,1,64);assert(renderer->voices[0].releaseSeconds<slow&&renderer->voices[0].releaseSeconds>fast);
    arm();renderer->pedal(true);renderer->off(1,1,127);assert(renderer->voices[0].sustained&&!released());renderer->pedal(false);assert(released()&&std::abs(renderer->voices[0].releaseSeconds-.15f)<1e-6f);
    d->assets[0].mode=2;arm();renderer->off(1,1,127);assert(!released());
    d->header.attackShape=-.5f;d->header.decayShape=.25f;d->header.releaseShape=1;arm();{const auto e=renderer->envelopeShape(renderer->voices[0]);assert(e.attackCurve==-.5f&&e.decayCurve==.25f&&e.releaseCurve==1);}d->header.attackShape=d->header.decayShape=d->header.releaseShape=0;d->assets[0].mode=0;renderer->panic();
    d->header.zones=2;d->zones[1]=d->zones[0];d->zones[1].velocityCurve=83;
    assert(renderer->on(2,1,MusicalSpi::logHzForMidi(60),64,0,65535,1));
    assert(std::abs(renderer->voices[renderer->find(2,1)].velocity-std::pow(64.f/127,1.6f))<1e-6f);
    renderer->panic();
    d->assets[0].frames=16;d->assets[0].levels=d->assets[0].channels=1;
    d->header.cutoff=16000;d->header.velocityCutoff=2400;d->header.pressure=1;
    assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),64,0,65535,0));
    renderer->prepareBlock(0);
    const float soft=renderer->voices[0].preparedCutoff;
    // The first pressure applies at once, and the filter reaches its new
    // coefficients in a straight line across the block rather than in a step.
    float before[5];memcpy(before,renderer->voices[0].filter,sizeof(before));assert(!renderer->voices[0].filterRamp);
    renderer->pressure(1,1,65535);renderer->prepareBlock(0);
    {auto& v=renderer->voices[0];assert(soft>1000&&soft<3000&&v.preparedCutoff>soft&&v.pressure==1);
     assert(v.filterRamp&&!memcmp(before,v.filter,sizeof(before))&&v.filterTarget[0]>before[0]*4);
     renderer->render<0>();assert(!v.filterRamp&&!memcmp(v.filter,v.filterTarget,sizeof(v.filter)));}
    renderer->panic();
    assert(renderer->on(1,1,MusicalSpi::logHzForMidi(60),127,65535,65535,0));
    renderer->prepareBlock(0);
    assert(renderer->voices[0].preparedCutoff==16000);
  }
  { // Shared sampler output processing starts transparent at bypass.
    SamplerEffects::Output effects;
    float block[256]={};block[0]=block[1]=1;
    effects.widen(block,128,44100,0);effects.saturate(block,128,0);
    assert(block[0]==1&&block[1]==1);
    effects.widen(block,128,44100,.4f);
    double left=0,right=0;
    for(unsigned b=0;b<7;++b){std::fill_n(block,256,0.f);effects.widen(block,128,44100,.4f);
      for(unsigned n=0;n<128;++n){left+=std::abs(block[n*2]);right+=std::abs(block[n*2+1]);}}
    assert(left>0&&right>0);
    effects.clear();
    block[0]=2;block[1]=-2;
    effects.saturate(block,128,1);
    assert(block[0]<2&&block[0]>1&&block[1]==-block[0]);
  }
  { // RIFF bounds, PCM24 sign extension/downmix and extensible layout checks.
    std::vector<uint8_t> bytes(80);auto put16=[&](unsigned at,unsigned x){bytes[at]=x;bytes[at+1]=x>>8;};auto put32=[&](unsigned at,unsigned x){put16(at,x);put16(at+2,x>>16);};
    memcpy(bytes.data(),"RIFF",4);put32(4,72);memcpy(bytes.data()+8,"WAVEfmt ",8);put32(16,40);put16(20,65534);put16(22,1);put32(24,44100);put32(28,132300);put16(32,3);put16(34,24);put16(36,22);put16(38,24);put32(40,4);
    const uint8_t guid[]={1,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};memcpy(bytes.data()+44,guid,16);memcpy(bytes.data()+60,"data",4);put32(64,12);bytes[70]=64;bytes[73]=192;
    auto read=[](void* p,uint32_t at,void* out,unsigned n){auto& b=*static_cast<std::vector<uint8_t>*>(p);if(uint64_t(at)+n>b.size())return false;memcpy(out,b.data()+at,n);return true;};Sampler::Wave wave;
    assert(Sampler::decodeWave(&bytes,read,bytes.size(),wave));assert(wave.frames==4&&Sampler::monoFrame(bytes.data()+68,wave)==16384&&Sampler::monoFrame(bytes.data()+71,wave)==-16384);
    bytes[59]^=1;assert(!Sampler::decodeWave(&bytes,read,bytes.size(),wave));bytes[59]^=1;put32(64,24);assert(!Sampler::decodeWave(&bytes,read,bytes.size(),wave));
  }
  {auto kernels=std::make_unique<Sampler::Kernels>();std::vector<int16_t> high((Sampler::kBands+1)*(Sampler::kPhases+1)*Sampler::kTaps);std::vector<int16_t> delta((Sampler::kBands+1)*Sampler::kPhases*Sampler::kTaps);int16_t* derivatives[Sampler::kBands+1];int16_t* coefficients[Sampler::kBands+1];for(unsigned b=0;b<=Sampler::kBands;++b){coefficients[b]=high.data()+b*(Sampler::kPhases+1)*Sampler::kTaps;derivatives[b]=delta.data()+b*Sampler::kPhases*Sampler::kTaps;}kernels->load(kSamplerKernels,coefficients,derivatives);double worst=0;
    for(unsigned grid=0;grid<=100;++grid){const double increment=1+grid*.01;const unsigned band=kernels->band(increment);for(unsigned fractional=0;fractional<=Sampler::kPhases;++fractional)for(double hz=22050/increment;hz<22050;hz+=113){double re=0,im=0;for(unsigned t=0;t<Sampler::kTaps;++t){const double phase=2*M_PI*hz*t/Sampler::kRate,x=kernels->data[band][fractional*Sampler::kTaps+t]/32768.;re+=x*cos(phase);im+=x*sin(phase);}worst=std::max(worst,hypot(re,im));}}
    std::cout<<"Sampler worst sampled stationary stopband="<<20*log10(worst)<<" dB, runtime SRAM="<<sizeof(Sampler::Renderer)+sizeof(Sampler::Directory)<<" bytes\n";
    assert(worst<.01); // Practical 40 dB stationary rejection floor; user accepts subtle artifacts.
  }
  assert(!SamplerEngine::prepare((dir+"/bad.hbs").c_str()));assert(!SamplerEngine::ready());assert(outstanding==0);
  for(unsigned pass=0;pass<3;++pass){
    assert(SamplerEngine::prepare((dir+"/sine.hbs").c_str()));const unsigned before=allocations;
    auto e=on(1,1,69);SamplerEngine::event(e);std::vector<double> audio;
    for(unsigned block=0;block<500;++block){const auto* out=SamplerEngine::render();assert(out);if(block>=100&&block<450)for(unsigned n=0;n<Sampler::kBlock;++n)audio.push_back(out[n*2]/2147483648.);}
    assert(magnitude(audio,440)>.1);assert(magnitude(audio,440)>100*magnitude(audio,450));
    // Sixteen held notes are independent, including repeated pitches.
    for(unsigned i=2;i<=16;++i)SamplerEngine::event(on(i,1,48+i*2));assert(SamplerEngine::held()==16);
    SamplerEngine::event(on(17,1,60));assert(SamplerEngine::held()==16);
    for(unsigned i=1;i<=4;++i){e={};e.kind=MusicalSpi::Off;e.id=i;e.generation=1;SamplerEngine::event(e);SamplerEngine::event(on(i,2,60+i));}
    assert(SamplerEngine::held()==16);assert(SamplerEngine::telemetry().activePeak==20);
    e={};e.kind=MusicalSpi::Off;e.id=1;e.generation=1;SamplerEngine::event(e);assert(SamplerEngine::held()==16); // Stale release.
    for(unsigned block=0;block<200;++block){if(block%10==0){e={};e.kind=MusicalSpi::Retune;e.id=1;e.generation=2;e.value=MusicalSpi::logHzForMidi(40+(block%90));SamplerEngine::event(e);}SamplerEngine::render();}
    assert(allocations==before);assert(SamplerEngine::telemetry().starved==0);assert(SamplerEngine::telemetry().levelChanges>0);
    // Dynamic JI: a retune with a glide time reaches a released tail too.
    e={};e.kind=MusicalSpi::Off;e.id=2;e.generation=1;SamplerEngine::event(e);
    e={};e.kind=MusicalSpi::Retune;e.id=2;e.generation=1;e.value=MusicalSpi::logHzForMidi(55);e.pressure=150;SamplerEngine::event(e);
    for(unsigned block=0;block<60;++block)SamplerEngine::render();assert(SamplerEngine::telemetry().starved==0);
    SamplerEngine::panic();
    e={};e.kind=MusicalSpi::PerformanceInput;e.id=1;SamplerEngine::event(e);
    for(unsigned i=1;i<=16;++i)SamplerEngine::event(on(i,5,60+i));
    for(unsigned i=1;i<=16;++i){e={};e.kind=MusicalSpi::Off;e.id=i;e.generation=5;SamplerEngine::event(e);}assert(SamplerEngine::held()==0);
    const unsigned notesBeforePedal=SamplerEngine::telemetry().notes;
    for(unsigned i=1;i<=16;++i)SamplerEngine::event(on(i,6,60+i));
    assert(SamplerEngine::held()==16&&SamplerEngine::telemetry().notes==notesBeforePedal+16);e={};e.kind=MusicalSpi::PerformanceInput;SamplerEngine::event(e);assert(SamplerEngine::held()==16&&allocations==before);
    SamplerEngine::panic();for(unsigned block=0;block<3;++block){const auto* out=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock*2;++n)assert(!out[n]);}
    SamplerEngine::stop();assert(outstanding==0);
  }
  for(const auto& probe:std::vector<std::pair<std::string,double>>{{"bright",1.37},{"slow",.1},{"stereo-bright",1.37},{"stereo-slow",.1}}){
    assert(SamplerEngine::prepare((dir+"/"+probe.first+".hbs").c_str()));SamplerEngine::event(on(1,1,69+12*log2(probe.second)));std::vector<double> audio;
    for(unsigned block=0;block<550;++block){const auto* out=SamplerEngine::render();if(block>=100)for(unsigned n=0;n<Sampler::kBlock;++n)audio.push_back(out[n*2]/2147483648.);}
    const double unwanted=probe.first.find("bright")!=std::string::npos?44100-19000*probe.second:(44100-16000)*probe.second;
    double worst=0;for(double offset=-2;offset<=2;offset+=.2)worst=std::max(worst,magnitude(audio,unwanted+offset));
    std::cout<<"Sampler rendered "<<probe.first<<" artifact="<<20*log10(std::max(1e-15,worst))<<" dBFS\n";assert(worst<.001);
    if(probe.first.find("slow")!=std::string::npos)assert(magnitude(audio,1600)>.02);
    const auto note=on(1,1,69+12*log2(probe.second));const double actual=exp2(double(note.value-MusicalSpi::logHzForMidi(69))/(1<<24));
    const double broadband=largestArtifact(audio,probe.first.find("slow")!=std::string::npos?16000*actual:0);std::cout<<"Sampler "<<probe.first<<" largest residual="<<20*log10(broadband)<<" dBFS\n";assert(broadband<.001);
    SamplerEngine::stop();assert(!outstanding);
  }
  {std::ifstream input(dir+"/kit.hbs",std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});auto directory=std::make_unique<DirectoryFixture>(bytes);const auto& zone=directory->zones[0];assert(zone.key==132&&zone.fixed&&zone.colorAssigned&&zone.color[0]==221&&zone.color[1]==102&&zone.color[2]==51);}
  assert(SamplerEngine::prepare((dir+"/kit.hbs").c_str()));auto key=on(1,1,88);key.reserved=1;SamplerEngine::event(key);assert(!SamplerEngine::held());key.reserved=133;SamplerEngine::event(key);assert(SamplerEngine::held()==1);std::vector<double> kit;
  for(unsigned block=0;block<200;++block){const auto* out=SamplerEngine::render();if(block>100)for(unsigned n=0;n<Sampler::kBlock;++n)kit.push_back(out[n*2]/2147483648.);}
  assert(magnitude(kit,440)>.1);SamplerEngine::stop();assert(!outstanding);
  assert(SamplerEngine::prepare((dir+"/odd.hbs").c_str()));SamplerEngine::event(on(1,1,93));std::vector<double> audio;
  for(unsigned block=0;block<500;++block){const auto* out=SamplerEngine::render();if(block>100)for(unsigned n=0;n<Sampler::kBlock;++n){assert(std::abs(int64_t(out[n*2])+out[n*2+1])<100000);audio.push_back(out[n*2]/2147483648.);}}
  assert(magnitude(audio,1760)>.09);assert(SamplerEngine::telemetry().starved==0);SamplerEngine::stop();assert(outstanding==0);
  std::cout<<"Sampler: package validation, pitch, odd stereo loops, 16 held + 4 tails, stale releases, retunes, panic and allocation-free playback passed.\n";
}

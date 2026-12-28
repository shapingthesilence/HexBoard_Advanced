#include <cassert>
#include <algorithm>
#include "../firmware/audio/HexBoard_Audio/src/app/metronome_click.h"
#include <initializer_list>
#include "../src/synth/protocol.h"
#include "../src/synth/catalog_transfer.h"
int main() {
  for (unsigned retired : {0u, 1u, 3u, 4u, 5u}) assert(!MusicalSpi::knownInstrument(retired));  // 4 and 5: Juno, DX7.
  for (unsigned supported : {2u, 6u, 7u}) assert(MusicalSpi::knownInstrument(supported));
  {
    using namespace MusicalSpi;
    Frame frame;frame.count=1;
    auto& event=frame.events[0];event.kind=On;event.id=kTimingNoteId;
    event.generation=17;event.velocity=100;event.value=logHzForMidi(60);
    seal(frame);assert(valid(frame));event.kind=Pressure;seal(frame);assert(!valid(frame));
    event={};event.kind=PlaybackReady;event.velocity=1;event.timestamp_us=200;
    event.generation=17;event.value=300;frame.controlPeriodUs=5000;
    seal(frame);assert(valid(frame));
    event.velocity=0;seal(frame);assert(!valid(frame));
    event.velocity=1;event.generation=0;seal(frame);assert(!valid(frame));
  }
  { // A landing mark is valid on a pressure event and nowhere else.
    MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::Pressure;e.id=3;e.generation=9;e.pressure=40000;
    e.reserved=MusicalSpi::kLandingPressure;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    e.reserved=2;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    e.reserved=MusicalSpi::kLandingPressure;e.kind=MusicalSpi::Retune;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
  }
  {
    MusicalSpi::Frame f;f.count=1;f.events[0].kind=MusicalSpi::Quiesce;
    f.events[0].id=unsigned(MusicalSpi::Instrument::Wavetable);
    f.events[0].value=123;
    MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    auto& quiesce=f.events[0];
    quiesce.pressure=WavetableSynth::kAttackWords;quiesce.generation=0xfedcba98;
    MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    ++quiesce.pressure;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    quiesce.pressure=1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    quiesce.pressure=0;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    quiesce.id=unsigned(MusicalSpi::Instrument::Physical);quiesce.value=0;
    quiesce.pressure=SampleProtocol::kFrames;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    quiesce.velocity=MusicalSpi::kPresetRecall;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    quiesce.velocity=0;quiesce.id=4;  // Retired Juno.
    MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    quiesce.id=unsigned(MusicalSpi::Instrument::Wavetable);quiesce.value=123;
    quiesce.pressure=0;quiesce.generation=0;
    f.events[0].velocity=MusicalSpi::kPresetRecall;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    f.events[0].value=0;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    f.events[0].id=unsigned(MusicalSpi::Instrument::Physical);MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    assert(MusicalSpi::warmPair(MusicalSpi::Instrument::Physical,MusicalSpi::Instrument::Wavetable));
    for(const unsigned retired:{4u,5u}){  // Juno and DX7.
      f.events[0].id=retired;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));assert(!MusicalSpi::knownInstrument(retired));
    }
    f.events[0].id=unsigned(MusicalSpi::Instrument::Sampler);
    f.events[0].value=68;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    f.events[0].value=MusicalSpi::kSelectedSampler+1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    f.events[0].velocity=0;
    f.events[0].value=MusicalSpi::kSelectedSampler;
    MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    ++f.events[0].value;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    f.events[0].value=-1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    f.events[0].value=1;
    f.controlPeriodUs=5000;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    f.events[0]={};f.events[0].kind=MusicalSpi::Quiesced;f.events[0].velocity=1;
    MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    f.controlPeriodUs=0;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    f.events[0]={};f.events[0].kind=MusicalSpi::Activate;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
    f.events[0].value=1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
  }
  {
    MusicalSpi::Frame attack;attack.count=1;auto& a=attack.events[0];a.kind=MusicalSpi::AttackRequest;a.generation=7;a.pressure=4096;a.id=4032;a.velocity=64;MusicalSpi::seal(attack);assert(MusicalSpi::valid(attack));a.id=4033;MusicalSpi::seal(attack);assert(!MusicalSpi::valid(attack));a.id=0;a.velocity=65;MusicalSpi::seal(attack);assert(!MusicalSpi::valid(attack));
    // The sound editor's table picture: four frames from a multiple of four, ticketed, nothing else set.
    {MusicalSpi::Frame shape;shape.count=1;auto& q=shape.events[0];q.kind=MusicalSpi::ShapeRequest;q.generation=9;q.value=int32_t(0x89abcdef);
     for(unsigned first:{0u,4u,8u,12u}){q.id=first;MusicalSpi::seal(shape);assert(MusicalSpi::valid(shape));}
     for(unsigned first:{1u,6u,13u,16u}){q.id=first;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));}
     q.id=4;q.generation=0;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     q.generation=9;q.velocity=1;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     q.velocity=0;q.pressure=1;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     static_assert(MusicalSpi::kShapeFrames*MusicalSpi::kShapeSamples<=CatalogTransfer::kBytes,"A shape reply fits one catalog page");}
    // The pickers' attack picture: a built-in by shape alone, or the resident recording by CRC and descriptor.
    {MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::MatrixWords;
     e.id=MusicalSpi::kMatrixStart;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));
     ++e.id;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
     e.id=MusicalSpi::kMatrixStart+PhysicalMatrix::kWords;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}
    {MusicalSpi::Frame shape;shape.count=1;auto& q=shape.events[0];q.kind=MusicalSpi::AttackShapeRequest;q.generation=9;
     for(unsigned id:{0u,1u,2u}){q.id=id;MusicalSpi::seal(shape);assert(MusicalSpi::valid(shape));}
     q.id=4;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     q.id=1;q.value=5;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     q.id=3;q.value=int32_t(0x89abcdef);q.pressure=uint16_t(WavetableSynth::AttackStereo32<<14|WavetableSynth::kAttackWords);MusicalSpi::seal(shape);assert(MusicalSpi::valid(shape));
     q.pressure=1;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     q.pressure=900;q.generation=0;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     q.generation=9;q.velocity=1;MusicalSpi::seal(shape);assert(!MusicalSpi::valid(shape));
     static_assert(MusicalSpi::kAttackShapeColumns<=CatalogTransfer::kBytes,"An attack picture fits one catalog page");}
    MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::CatalogRequest;e.generation=7;
    for(unsigned first:{0u,28u,1024u,1052u,LibraryQuery::kMasks,LibraryQuery::kNames+1,LibraryQuery::kEnd-1}){e.id=first;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));}
    for(unsigned first:{1u,1055u,LibraryQuery::kEnd}){e.id=first;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}
    e.id=0;e.generation=0;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
    uint8_t bytes[CatalogTransfer::kBytes];for(unsigned i=0;i<sizeof(bytes);++i)bytes[i]=i*197;
    CatalogTransfer::Receiver transfer;transfer.begin(7);
    for(int part=11;part>=0;--part){
      e=CatalogTransfer::chunk(6,part,bytes+part*12);transfer.accept(e);assert(!transfer.complete());
      e.generation=7;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));transfer.accept(e);transfer.accept(e);
      assert(transfer.complete()==(part==0));
    }
    assert(!transfer.failed&&!memcmp(transfer.bytes,bytes,sizeof(bytes)));
    transfer.begin(8);transfer.accept(e);assert(!transfer.complete());
    e={};e.kind=MusicalSpi::CatalogData;e.generation=8;e.velocity=12;e.value=AudioUpdateProtocol::NotReady;
    MusicalSpi::seal(f);assert(MusicalSpi::valid(f));transfer.accept(e);assert(transfer.complete()&&transfer.failed);
    e.velocity=13;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
  }
  {MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::OutputGain;
   for(int db:{0,6,12}){e.value=db;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));}
   for(int db:{-1,13,65535}){e.value=db;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}
   e.value=6;e.id=1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
   MusicalSpi::Queue q;e.id=0;assert(q.push(e));e.value=12;assert(q.push(e)&&q.count==1);}
  {MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::OutputFade;
   for(int ms:{0,1500,int(MusicalSpi::kOutputFadeMaxMs)}){e.value=ms;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));}
   for(int ms:{-1,int(MusicalSpi::kOutputFadeMaxMs)+1}){e.value=ms;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}
   e.value=1500;e.velocity=1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
   e.velocity=0;e.timestamp_us=1;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
   e.kind=MusicalSpi::Kind(MusicalSpi::ModRoutePair+1);e.timestamp_us=0;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
   e.kind=MusicalSpi::OutputFade;MusicalSpi::Queue q;assert(q.push(e));e.value=0;assert(q.push(e)&&q.count==1&&q.events[0].value==0);}

  {MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::LfoTempo;
   for(int milliHz:{0,2000,50000}){e.value=milliHz;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));}
   e.value=50001;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
   // The tempo for the delay's divisions rides along: 40 to 240 BPM in tenths, or none.
   e.value=0;for(int bpm10:{0,400,1200,2400}){e.pressure=uint16_t(bpm10);MusicalSpi::seal(f);assert(MusicalSpi::valid(f));}
   for(int bpm10:{1,399,2401}){e.pressure=uint16_t(bpm10);MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}}

  {
    using namespace MusicalSpi;
    Frame frame;frame.count=1;auto& event=frame.events[0];
    event.kind=FxRoutePair;event.id=SynthFx::kTargets-1;event.velocity=kFxRoutePairs-2;  // The last full pair.
    event.value=-65536;event.generation=131072;
    seal(frame);assert(valid(frame));
    Queue queue;assert(queue.pushOrdered(event));
    ++event.generation;seal(frame);assert(!valid(frame));
    event.generation=0;++event.velocity;seal(frame);assert(!valid(frame));
  }

  // Low-level clicks keep the downbeat pitch, including the reported 70/75 boundary.
  for(unsigned percent:{1u,5u,60u,70u,75u,100u}) {
    int64_t energies[2]={};
    for(unsigned accent=0;accent<2;++accent){
      MetronomeClick click;assert(!click.next());
      const unsigned velocity=std::max(1u,percent*(accent?127u:80u)/100);
      click.start(velocity,accent);unsigned samples=0,crossings=0;int32_t previous=0;int64_t peak=0;
      while(click.left){
        const int32_t x=click.next();const int64_t magnitude=x<0?-int64_t(x):x;
        assert(magnitude<=int64_t(MetronomeClick::kPeak*2147483647.0)+1);if(magnitude>peak)peak=magnitude;
        energies[accent]+=magnitude;
        if(previous<0&&x>=0)++crossings;
        previous=x;++samples;
      }
      assert(samples==MetronomeClick::kLength&&!click.next());
      assert(crossings==(accent?54u:36u)); // 1.8 / 1.2 kHz over thirty milliseconds.
      // Loud enough to cut through a patch at the limiter ceiling.
      if(percent==100&&accent)assert(peak>int64_t(.79*2147483647.0));
    }
    assert(energies[0]>0&&energies[1]>0);
    if(percent>=5)assert(energies[1]>energies[0]);
  }
  // Music at the limiter ceiling under the loudest click: lowered just enough
  // never to reach the clamp, untouched without a click, restored afterwards.
  for(int sign:{1,-1}){
    const int32_t music=int32_t(sign*MetronomeClick::kMusicCeiling*2147483647.0);
    MetronomeClick click;int32_t l=music,r=-music;click.mix(l,r);assert(l==music&&r==-music);
    click.start(127,true);int32_t lowest=music<0?-music:music;
    while(click.left){
      l=music;r=-music;const MetronomeClick before=click;click.mix(l,r);
      float gain;MetronomeClick probe=before;const float x=probe.next(gain);
      assert(gain>0&&gain<=1&&std::abs(double(music)*gain+x*2147483647.0)<2147483600.0);
      const int32_t ducked=std::abs(int32_t(float(music)*gain));if(ducked<lowest)lowest=ducked;
    }
    assert(lowest<std::abs(music)/3); // The loudest click really makes room.
    l=music;r=-music;click.mix(l,r);assert(l==music&&r==-music);
  }
  assert(MetronomeClick::add(2147483640,100)==2147483647);
  assert(MetronomeClick::add(-2147483640,-100)==-2147483647);
  {MusicalSpi::Frame f;f.count=1;f.events[0].kind=MusicalSpi::Metronome;f.events[0].velocity=90;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));f.events[0].id=1;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));f.events[0].id=2;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}

  {
    { // A note's landing pressure travels as a note does: it passes queued
      // controls, keeps its place behind its note-on, survives a merge and
      // does not wait for the control budget.
      MusicalSpi::Queue q;MusicalSpi::Event e,out;
      e.kind=MusicalSpi::Pressure;e.id=9;e.generation=4;e.pressure=100;assert(q.push(e)&&!q.transitions);
      e={};e.kind=MusicalSpi::On;e.id=3;e.generation=5;assert(q.push(e));
      e={};e.kind=MusicalSpi::Pressure;e.id=3;e.generation=5;assert(q.push(e)&&q.transitions==1);  // The zero behind a note-on.
      e.pressure=40000;e.reserved=MusicalSpi::kLandingPressure;assert(q.push(e)&&q.count==3&&q.transitions==2);  // Merged into it.
      e.pressure=42000;e.reserved=0;assert(q.push(e)&&q.count==3&&q.transitions==2);  // A later value keeps it a landing.
      assert(q.popPriority(out)&&out.kind==MusicalSpi::On&&q.nextKind()==MusicalSpi::Pressure);
      assert(q.popPriority(out)&&out.kind==MusicalSpi::Pressure&&out.id==3&&out.pressure==42000&&out.reserved==MusicalSpi::kLandingPressure&&!q.transitions);
      assert(q.popPriority(out)&&out.id==9&&!q.count);
      e={};e.kind=MusicalSpi::Pressure;e.generation=1;
      for(unsigned i=0;i<MusicalSpi::kControlBudget;++i){e.id=uint16_t(20+i);e.pressure=1;assert(q.push(e));}
      e.id=400;assert(!q.push(e));e.reserved=MusicalSpi::kLandingPressure;assert(q.push(e)&&q.transitions==1);
      e={};e.kind=MusicalSpi::Off;e.id=400;e.generation=1;assert(q.push(e)&&q.transitions==1);  // Its note-off removes it.
    }
    MusicalSpi::Queue q;MusicalSpi::Event e;e.kind=MusicalSpi::MonoConfig;e.id=2;assert(q.push(e));
    e.kind=MusicalSpi::On;e.id=1;e.generation=1;e.velocity=90;assert(q.push(e));
    e.kind=MusicalSpi::Legato;e.value=123;assert(q.push(e));e.value=456;assert(q.push(e));
    assert(q.transitions==3);assert(q.popPriority(e)&&e.kind==MusicalSpi::MonoConfig);
    assert(q.popPriority(e)&&e.kind==MusicalSpi::On);assert(q.popPriority(e)&&e.kind==MusicalSpi::Legato&&e.value==123);assert(q.popPriority(e)&&e.kind==MusicalSpi::Legato&&e.value==456);
  }

  {MusicalSpi::Frame f;f.count=1;auto& e=f.events[0];e.kind=MusicalSpi::SampleLoop;e.id=100;e.value=1000+(200<<16);e.velocity=1;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));e.value=200+(200<<16);MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));e.value=1000+(200<<16);e.velocity=0;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));}
  {MusicalSpi::Frame frame;frame.count=1;auto& e=frame.events[0];e.kind=MusicalSpi::SampleConfig;e.id=1;e.value=32768;e.pressure=65535;e.velocity=0;MusicalSpi::seal(frame);assert(MusicalSpi::valid(frame));e.velocity=1;MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));e.kind=MusicalSpi::SampleBegin;e.id=1;e.velocity=1;MusicalSpi::seal(frame);assert(!MusicalSpi::valid(frame));}

  {MusicalSpi::Queue events;MusicalSpi::Event e;e.kind=MusicalSpi::PerformanceInput;e.pressure=65535;
   MusicalSpi::Frame wire;wire.count=1;wire.events[0]=e;
   for(unsigned position:{0u,1u,32769u,65536u}){wire.events[0].timestamp_us=position;wire.events[0].velocity=1;seal(wire);assert(valid(wire));}
   wire.events[0].velocity=2;seal(wire);assert(!valid(wire));
   wire.events[0].velocity=1;wire.events[0].timestamp_us=65537;seal(wire);assert(!valid(wire));
   assert(events.push(e));e.id=1;assert(events.push(e));e.id=0;assert(events.push(e));assert(events.count==3);
   for(unsigned id:{0u,1u,0u}){MusicalSpi::Event next;assert(events.popPriority(next)&&next.kind==MusicalSpi::PerformanceInput&&next.id==id);}
   MusicalSpi::Frame f;f.count=1;f.events[0]=e;f.events[0].velocity=2;MusicalSpi::seal(f);assert(MusicalSpi::valid(f));f.events[0].value=32768;MusicalSpi::seal(f);assert(!MusicalSpi::valid(f));
  }
  using namespace MusicalSpi;
  {
    Frame f;f.count=1;auto& e=f.events[0];e.kind=KeyDamper;e.id=133;e.pressure=12000;e.timestamp_us=1000;
    seal(f);assert(valid(f));e.id=134;seal(f);assert(!valid(f));e.id=1;
    Queue q;assert(q.push(e));e.pressure=0;assert(q.push(e)&&q.count==1);
    Event off;off.kind=Off;off.id=1;off.generation=1;off.reserved=kPianoKeyTracking+133;
    f.events[0]=off;seal(f);assert(valid(f)&&samplerKey(off)==132&&q.push(off));
    assert(q.popPriority(e)&&e.kind==Off);
    assert(q.popPriority(e)&&e.kind==KeyDamper&&!e.pressure);
  }
  Frame frame; frame.session = 123; frame.sequence = 1; frame.count = 1;
  auto& event = frame.events[0]; event.kind = On; event.id = 1;
  event.generation = 1;
  event.velocity = 127; event.value = logHzForMidi(60 + 54321.0 / 65536);
  seal(frame); assert(valid(frame));
  for (unsigned i = 0; i < sizeof(frame); ++i) {
    Frame corrupt = frame;
    reinterpret_cast<uint8_t*>(&corrupt)[i] ^= 1;
    assert(!valid(corrupt));
  }
  frame.count = 3; seal(frame); assert(!valid(frame));
  // Arbitrary frequencies keep constant relative resolution over the register.
  for (double hz : {12.249, 261.123456, 440.0, 3770.111})
    assert(std::abs(1200 * std::log2(hzForLogPitch(logHzForHz(hz)) / hz)) <= 1200.0 / kPitchScale / 2 + 1e-7);
  Queue q;
  event.kind = Pressure;
  for (unsigned i = 0; i < 200; ++i) { event.pressure = i; assert(q.push(event)); }
  assert(q.count == 1);
  Event popped; assert(q.pop(popped) && popped.pressure == 199);
  event.kind = On;
  for (unsigned i = 0; i < kQueueCapacity; ++i) assert(q.push(event));
  event.kind = Off; assert(!q.push(event));
  assert(q.count == 1 && q.overflows == 1);
  assert(q.pop(popped) && popped.kind == Panic && !q.count);
  frame.count = 1;
  event = {}; event.kind = Bend; event.value = -kBendLimitQ16;
  seal(frame); assert(valid(frame));
  event.value--; seal(frame); assert(!valid(frame));
  event = {}; event.kind = Retune; event.id = 1; event.generation = 1;
  event.value = logHzForMidi(60 + 1234.0 / 65536); seal(frame); assert(valid(frame));
  assert(q.push(event)); event.value++; assert(q.push(event)); assert(q.count == 1);
  Event release = event; release.kind = Off; assert(q.push(release));
  assert(q.count == 2); // A release keeps the retune: it reaches the note's tail.
  q.clear(); event.pressure = 400; assert(q.push(event)); event.value += 100; event.pressure = 0; assert(q.push(event));
  assert(q.count == 1 && q.pop(popped) && popped.value == event.value && popped.pressure == 400); // Merged, the glide stays.
  q.clear();
  for (unsigned i = 0; i < kControlBudget; ++i) { event.id = i + 1; assert(q.push(event)); }
  event.id = kControlBudget+1; assert(!q.push(event)); assert(q.push(release)); // Reserved releases.
  event = {}; event.kind = Route; event.id = 3; event.velocity = 2; event.value = -65536;
  frame.events[0] = event; seal(frame); assert(valid(frame));
  frame.events[0].velocity = 3; seal(frame); assert(!valid(frame));
  q.clear();event={};event.kind=FxBegin;assert(q.push(event));
  event.kind=FxParameter;event.id=3;event.value=100;assert(q.push(event));
  event.value=200;assert(q.push(event));assert(q.count==2);
  event={};event.kind=FxCommit;assert(q.push(event));
  event.kind=FxBegin;assert(q.push(event));event.kind=FxParameter;event.id=3;event.value=300;assert(q.push(event));assert(q.count==5);
  frame.events[0]=event;seal(frame);assert(valid(frame));
  frame.events[0].value=65536;seal(frame);assert(!valid(frame));
  {Queue tilts;Event x;x.kind=TiltRoute;x.id=5;x.velocity=0;x.value=100;Event y=x;y.velocity=1;y.value=-100;assert(tilts.push(x)&&tilts.push(y));assert(tilts.count==2);}
  event={};event.kind=Tilt;event.value=-32767;event.pressure=65534;frame.events[0]=event;seal(frame);assert(valid(frame));event.pressure=65535;frame.events[0]=event;seal(frame);assert(!valid(frame));
  // Rock carries the signed rocking rate; it coalesces and lets notes pass.
  event={};event.kind=Rock;event.value=-32767;frame.events[0]=event;seal(frame);assert(valid(frame));
  for(unsigned bad=0;bad<4;++bad){Event e=event;if(bad==0)e.pressure=1;else if(bad==1)e.id=1;else if(bad==2)e.velocity=1;else e.value=32768;frame.events[0]=e;seal(frame);assert(!valid(frame));}
  {Event beyond{};beyond.kind=uint8_t(Rock)+1;frame.events[0]=beyond;seal(frame);assert(!valid(frame));}
  {Queue gestures;Event a{};a.kind=Rock;a.value=100;Event b=a;b.value=-200;Event note{};note.kind=On;note.id=3;note.velocity=90;
   assert(gestures.push(a)&&gestures.push(b)&&gestures.count==1&&gestures.coalesced==1);assert(gestures.push(note));Event first;assert(gestures.popPriority(first)&&first.kind==On);assert(gestures.pop(first)&&first.kind==Rock&&first.value==-200);}
  event={};event.kind=FxOrder;event.value=1+(2<<4);frame.events[0]=event;seal(frame);assert(valid(frame));
  frame.events[0].value=SynthFx::kDelay;seal(frame);assert(valid(frame));  // The ninth effect, alone in the rack.
  frame.events[0].value=SynthFx::kEffects+1;seal(frame);assert(!valid(frame));
  {
    TimedQueue pending;Event pressure;pressure.kind=Pressure;pressure.id=1;pressure.generation=1;
    Event note=pressure;note.kind=On;
    assert(pending.push(pressure,10)&&pending.push(note,20));uint32_t arrival=0;
    assert(pending.transitions==1&&pending.popPriority(popped,&arrival)&&popped.kind==On&&arrival==20&&pending.transitions==0);
    assert(pending.popPriority(popped,&arrival)&&popped.kind==Pressure&&arrival==10);
    Event begin;begin.kind=PresetBegin;assert(pending.push(begin,1)&&pending.push(note,2));
    assert(pending.popPriority(popped)&&popped.kind==PresetBegin);assert(pending.popPriority(popped)&&popped.kind==On);
    assert(pending.push(note));note.kind=Off;assert(pending.push(pressure)&&pending.push(note));
    assert(pending.count==2&&pending.transitions==2);assert(pending.popPriority(popped)&&popped.kind==On);assert(pending.popPriority(popped)&&popped.kind==Off);
    for(unsigned i=0;i<kFrameEvents;++i){frame.events[i]={};frame.events[i].kind=On;frame.events[i].id=i+1;frame.events[i].generation=1;frame.events[i].velocity=110;}
    frame.count=kFrameEvents;seal(frame);assert(valid(frame));
    frame.controlPeriodUs=20000;seal(frame);assert(valid(frame));frame.controlPeriodUs=123;seal(frame);assert(!valid(frame));frame.controlPeriodUs=0;
    frame.count++;seal(frame);assert(!valid(frame));
  }

  { MusicalSpi::TimedQueue queue; MusicalSpi::Event event;
    event.kind=MusicalSpi::Retune;event.id=4;event.generation=1;queue.push(event,100);
    event.kind=MusicalSpi::Panic;queue.push(event,200);
    assert(queue.count==1&&queue.transitions==1);uint32_t stamp=0;
    queue.popPriority(event,&stamp);assert(event.kind==MusicalSpi::Panic&&stamp==200&&queue.count==0);
  }
  assert(!MusicalSpi::leaseExpired(1000,1001)); // IRQ refreshed after now was read.
  assert(MusicalSpi::leaseExpired(1251,1000));
  assert(!MusicalSpi::leaseExpired(5,UINT32_MAX-5));
  // Main warns audio of a flash write: a whole settings save fits the held lease.
  assert(!MusicalSpi::leaseExpired(1000+kLeaseHoldMs,1000,kLeaseHoldMs)&&MusicalSpi::leaseExpired(1001+kLeaseHoldMs,1000,kLeaseHoldMs));
  { Frame f;f.count=2;f.events[0].kind=LeaseHold;f.events[1].kind=On;f.events[1].id=1;f.events[1].generation=1;f.events[1].velocity=100;seal(f);assert(valid(f));
    f.events[0].value=1;seal(f);assert(!valid(f));f.events[0].value=0;std::swap(f.events[0],f.events[1]);seal(f);assert(!valid(f)); }
  { // Configured sampler capacities must survive the actual musical reply frame.
    Frame f;f.count=1;auto& e=f.events[0];e.kind=SamplerProgress;e.pressure=6;e.id=6;e.value=40960;e.generation=40960;
    for(unsigned voices:{1u,2u,8u,12u,16u}){e.timestamp_us=2;e.velocity=voices;seal(f);assert(valid(f));}
    e.velocity=0;seal(f);assert(!valid(f));
    e.reserved=1;e.velocity=Sampler::kHeld;seal(f);assert(valid(f));
    e.velocity=Sampler::kHeld+1;seal(f);assert(!valid(f));
    for(unsigned phase:{1u,3u})for(unsigned voices:{1u,2u,3u,4u}){e.timestamp_us=phase;e.velocity=voices;seal(f);assert(valid(f));}
    e.velocity=5;seal(f);assert(!valid(f));
  }
  {Frame f;f.count=1;auto& e=f.events[0];e.kind=SamplerProgress;e.timestamp_us=1;e.id=3;e.pressure=14;e.velocity=4;e.value=100;e.generation=200;seal(f);assert(valid(f));e.reserved=1;seal(f);assert(valid(f));e.reserved=2;seal(f);assert(!valid(f));e.reserved=0;
   e.velocity=16;seal(f);assert(!valid(f));e.velocity=4;e.id=15;seal(f);assert(!valid(f));e.id=3;e.value=201;seal(f);assert(!valid(f));
   e.value=200;e.timestamp_us=2;seal(f);assert(!valid(f));e.id=14;e.velocity=16;seal(f);assert(valid(f));e.generation=0x40000001u;seal(f);assert(!valid(f));}
  {Frame f;f.count=1;auto& e=f.events[0];e.kind=SamplerProgress;e.timestamp_us=2;e.id=e.pressure=1800;
   e.velocity=16;e.value=e.generation=1800*4096;seal(f);assert(!valid(f));
   e.reserved=1;seal(f);assert(valid(f));e.id=e.pressure=Sampler::kAssets+1;seal(f);assert(!valid(f));}
  {
    Queue batch;Event setting;setting.kind=PresetBegin;assert(batch.pushOrdered(setting));
    setting.kind=Parameter;setting.id=0;assert(batch.pushOrdered(setting));
    setting.kind=PresetCommit;assert(batch.pushOrdered(setting));
    setting.kind=On;assert(!batch.pushOrdered(setting));assert(batch.push(setting));
    assert(batch.transitions==1);
    for(unsigned kind:{PresetBegin,Parameter,PresetCommit,On}) {
      assert(batch.popPriority(setting) && setting.kind==kind);
    }
    assert(batch.transitions==0);
  }
}

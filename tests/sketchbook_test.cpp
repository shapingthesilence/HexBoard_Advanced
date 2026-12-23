#include <cassert>
#include <cstring>
#include <iostream>
#include <memory>
#include "../src/app/sketchbook_core.h"
using namespace SketchbookCore;

namespace {
uint16_t q(double midi){return pitchQ9(midi);}
void play(Capture& c,uint32_t at,unsigned key,double midi,uint32_t length,unsigned velocity=100){
  const uint16_t p=q(midi);c.on(at,key,velocity,&p,1);c.off(at+length,key,40);
}
unsigned extract(const Capture& c,Range r,uint32_t closeAt,Event* out,uint32_t& duration){
  Extract x;x.begin(c,r,closeAt);unsigned n=0;Event e;while(x.next(e))out[n++]=e;duration=x.duration();assert(n==x.count());return n;
}
void testEvents(){
  const auto e=Event::make(0x0abcdef1,Pressure,3,132,99,0xbeef);
  assert(e.time()==0x0abcdef1&&e.kind()==Pressure&&e.tone()==3&&e.key==132&&e.velocity==99&&e.value==0xbeef);
  assert(q(60)==30720&&q(60.5)==30976&&q(-1)==0&&q(200)==65535);
  assert(elapsed(5,kTimeMask-4)==10);
}
void testPhrases(){
  auto c=std::make_unique<Capture>();c->reset();
  assert(c->phrase(0).empty());
  play(*c,1000,10,60,200);play(*c,1300,11,62,200);
  // A gap shorter than 2.5 s keeps one phrase.
  play(*c,3000,12,64,200);
  auto r=c->phrase(0);assert(r.begin==0&&r.end==6);
  // 2.5 s of silence after the last release starts a new phrase.
  play(*c,3200+2500,20,67,100);
  r=c->phrase(0);assert(r.begin==6&&r.end==8);
  r=c->phrase(1);assert(r.begin==0&&r.end==8);
  assert(c->earlierStart(6)==0&&c->earlierStart(0)==0);
  // A held key across a long pause does not start a phrase.
  const uint16_t p=q(48);c->on(20000,30,90,&p,1);play(*c,30000,31,50,100);c->off(30200,30,0);
  r=c->phrase(0);assert(c->at(r.begin).key==30);
  assert(c->held()==0);
}
// The player sets how long a silence splits ideas.
void testPhraseGap(){
  for(const uint32_t gap:{500u,5000u}){
    auto c=std::make_unique<Capture>();c->reset();const uint16_t p=q(60);
    const auto strike=[&](uint32_t at){c->on(at,10,90,&p,1,gap);c->off(at+100,10,0);};
    strike(1000);strike(1100+gap-1);assert(c->phrase(0).begin==0);
    strike(1200+gap-1+gap);assert(c->phrase(0).begin==4);
  }
}
// Earlier reaches back four phrases, then returns to the latest one alone.
void testEarlierSteps(){
  auto c=std::make_unique<Capture>();c->reset();
  for(unsigned i=0;i<6;++i)play(*c,1000+i*5000,10+i,60+i,200); // Six phrases of two events each.
  const uint32_t latest=c->phrase(0).begin;assert(latest==10);
  EarlierSteps s;s.begin(latest);uint32_t at=latest;
  assert(!s.returns(*c,at));
  for(unsigned i=1;i<=kEarlierSteps;++i){at=s.next(*c,at);s.moved(at);assert(at==latest-2*i&&s.steps==i);}
  assert(s.returns(*c,at));
  at=s.next(*c,at);s.moved(at);assert(at==latest&&s.steps==0&&!s.returns(*c,at));
  at=s.next(*c,at);s.moved(at);assert(at==latest-2&&s.steps==1); // And round again.
  // With fewer phrases than steps, reaching the first one returns next.
  auto short_=std::make_unique<Capture>();short_->reset();
  play(*short_,1000,10,60,200);play(*short_,6000,11,61,200);
  EarlierSteps t;t.begin(short_->phrase(0).begin);at=t.first;
  at=t.next(*short_,at);t.moved(at);assert(at==0&&t.returns(*short_,at));
  at=t.next(*short_,at);t.moved(at);assert(at==t.first&&!t.steps);
  // A single phrase has nowhere to go.
  auto one=std::make_unique<Capture>();one->reset();play(*one,1000,10,60,200);
  EarlierSteps u;u.begin(one->phrase(0).begin);assert(u.next(*one,u.first)==u.first&&!u.returns(*one,u.first));
}
void testExtract(){
  auto c=std::make_unique<Capture>();c->reset();
  // A chord key with three tones, pressure, and a note still held when kept.
  const uint16_t chord[3]={q(60),q(64),q(67)};
  c->on(5000,40,110,chord,3);
  c->pressure(5010,40,10000);
  c->pressure(5020,40,30000);  // Too soon: thinned.
  c->pressure(5060,40,30000);
  c->pressure(5110,40,30400);  // Too small: thinned.
  c->off(5400,40,20);
  const uint16_t held=q(72);c->on(5500,41,64,&held,1);
  Event out[kIdeaEvents];uint32_t duration=0;
  const unsigned n=extract(*c,c->phrase(0),6000,out,duration);
  assert(n==8);
  assert(out[0].time()==0&&out[0].kind()==On&&out[0].tone()==0&&out[2].tone()==2&&out[2].value==q(67));
  assert(out[3].kind()==Pressure&&out[3].time()==10&&out[4].kind()==Pressure&&out[4].time()==60);
  assert(out[5].kind()==Off&&out[5].time()==400&&out[5].velocity==20);
  assert(out[6].kind()==On&&out[6].key==41&&out[6].time()==500);
  assert(out[7].kind()==Off&&out[7].key==41&&out[7].time()==1000); // Closed at keep time.
  assert(duration==1000);
  // Determinism: a second pass yields identical events.
  Event again[kIdeaEvents];uint32_t d2=0;assert(extract(*c,c->phrase(0),6000,again,d2)==n&&!memcmp(out,again,n*sizeof(Event))&&d2==duration);
}
void testLongPhraseAndPinning(){
  auto c=std::make_unique<Capture>();c->reset();
  // 2,000 short notes inside one phrase: keep the latest notes only, starting on an on.
  for(unsigned i=0;i<2000;++i)play(*c,1000+i*20,i%100,48+i%24,10);
  const auto r=c->phrase(0);assert(r.end==4000&&r.begin==4000-kCaptureEvents);
  std::unique_ptr<Event[]> out(new Event[kIdeaEvents]);uint32_t duration=0;
  const unsigned n=extract(*c,r,50000,out.get(),duration);
  assert(n<=kIdeaEvents-kClosingRoom&&n>kIdeaEvents-kClosingRoom-2&&out[0].kind()==On&&out[0].time()==0);
  for(unsigned i=1;i<n;++i)assert(out[i].time()>=out[i-1].time());
  // A pinned idea pauses capture before it can be overwritten.
  c->reset();c->pin(true,0);
  for(unsigned i=0;i<kCaptureEvents/2+10;++i)play(*c,i*30,1,60,10);
  assert(c->head()==kCaptureEvents&&c->dropped()==20);
  assert(c->held()==0); // Held state still follows the keys.
  c->pin(false);play(*c,500000,2,60,10);assert(c->head()==kCaptureEvents+2);
}
void testOrphans(){
  auto c=std::make_unique<Capture>();c->reset();
  const uint16_t p=q(60);
  c->on(0,5,100,&p,1);
  // Fill the ring so the on is overwritten but its off is still inside.
  for(unsigned i=0;i<kCaptureEvents/2;++i)play(*c,10+i,6,62,0);
  c->off(5000,5,0);
  Range all{c->tail(),c->head()};
  Event out[kIdeaEvents];uint32_t duration=0;const unsigned n=extract(*c,all,5000,out,duration);
  for(unsigned i=0;i<n;++i)assert(out[i].key!=5);
  c->releaseAll(6000);assert(c->held()==0);
}
void testHeldAtLimitAndSetupChange(){
  auto c=std::make_unique<Capture>();c->reset();
  const uint16_t pitch=q(60);
  for(unsigned key=0;key<kKeys;++key)assert(c->on(100,key,100,&pitch,1));
  for(unsigned i=0;i<1270;++i)
    assert(c->pressure(200+i*40,i%kKeys,i/kKeys%2?20000:30000));
  const Range kept=c->phrase(0);
  c->pin(true,kept.begin);
  c->clearTape();
  assert(c->phrase(0).empty()&&c->tapeCount()==0&&c->held()==0);
  play(*c,52000,0,64,10);
  assert(c->phrase(0).begin==kept.end);
  Event out[kIdeaEvents];uint32_t duration=0;
  const unsigned n=extract(*c,kept,51500,out,duration);
  assert(n==kIdeaEvents);
  unsigned ons=0,offs=0;
  for(unsigned i=0;i<n;++i){ons+=out[i].kind()==On;offs+=out[i].kind()==Off;}
  assert(ons==kKeys&&offs==ons);
}
void testWords(){
  auto adjectives=std::make_unique<WordList>(),nouns=std::make_unique<WordList>();
  defaultWords(*adjectives,*nouns);
  assert(adjectives->count==64&&nouns->count==64);
  assert(!strcmp((*adjectives)[0],"Amber")&&!strcmp((*nouns)[63],"Wren"));
  for(unsigned i=0;i<64;++i)assert(strlen((*adjectives)[i])<=7&&strlen((*nouns)[i])<=7);
  WordList list;
  assert(addWord(list,"mOSSY",5)==WordError::None&&!strcmp(list[0],"Mossy"));
  assert(addWord(list,"Mossy",5)==WordError::Duplicate);
  assert(addWord(list,"Crimsons",8)==WordError::Long);
  assert(addWord(list,"Ice-cold",8)==WordError::Letters);
  assert(addWord(list,"",0)==WordError::Empty);
  assert(parseWords("  red, Blue;green\nred",21,list)==false); // Duplicate fails the list.
  assert(parseWords("  red, Blue;green\n",18,list)&&list.count==3&&!strcmp(list[1],"Blue"));
  for(unsigned i=list.count;i<kMaxWords;++i){char w[8]={'A',char('a'+i%26),char('a'+i/26%26),char('a'+i/676),0};assert(addWord(list,w,4)==WordError::None);}
  assert(addWord(list,"Extra",5)==WordError::Full);
  char text[kWordsFileBytes];
  const unsigned n=formatWordsFile(*adjectives,*nouns,text,sizeof(text));
  auto a2=std::make_unique<WordList>(),n2=std::make_unique<WordList>();
  assert(n&&parseWordsFile(text,n,*a2,*n2)&&a2->count==64&&!strcmp((*n2)[0],"Acorn"));
  assert(!parseWordsFile("HSW1\n\nFox\n",10,*a2,*n2)); // Empty list rejected.
  char page[64];formatWords(*adjectives,page,sizeof(page),62,10);assert(!strcmp(page,"Wild Woolly"));
}
void testNames(){
  auto adjectives=std::make_unique<WordList>(),nouns=std::make_unique<WordList>();
  defaultWords(*adjectives,*nouns);
  assert(validName("Crimson Balloon")&&validName("Calm Fox 2")&&!validName(" Calm")&&!validName("Calm  Fox")&&!validName("Calm Fox ")&&!validName("")&&!validName("9 Lives"));
  assert(sameName("calm fox","Calm Fox")&&!sameName("Calm Fox","Calm Foxes"));
  char word[8];nameWord("Misty Heron",1,word,sizeof(word));assert(!strcmp(word,"Heron"));
  // Neither word of a new name repeats the eight most recent ideas; names never repeat.
  static char names[200][kNameBytes];unsigned count=0;Random rng;
  for(unsigned i=0;i<60;++i){
    NameSet used{names,count};char name[kNameBytes];assert(pickName(*adjectives,*nouns,used,nullptr,rng,name));
    for(unsigned r=0;r<kRecent&&r<count;++r){char a[8],b[8];nameWord(name,0,a,8);nameWord(name,1,b,8);assert(!wordInName(names[r],a)&&!wordInName(names[r],b));}
    assert(!nameUsed(used,name));
    memmove(names[1],names[0],count*kNameBytes);memcpy(names[0],name,kNameBytes);++count;
  }
  // A re-roll shares no word with the current name.
  {NameSet used{names,count};char name[kNameBytes];assert(pickName(*adjectives,*nouns,used,names[0],rng,name));
   char a[8],b[8];nameWord(names[0],0,a,8);nameWord(names[0],1,b,8);assert(!wordInName(name,a)&&!wordInName(name,b));}
  // Tiny lists relax the recent rule, then number the name.
  WordList one,two;addWord(one,"Calm",4);addWord(two,"Fox",3);
  char tiny[3][kNameBytes]={};NameSet none{tiny,0};char name[kNameBytes];
  assert(pickName(one,two,none,nullptr,rng,name)&&!strcmp(name,"Calm Fox"));
  memcpy(tiny[0],name,kNameBytes);NameSet first{tiny,1};
  assert(pickName(one,two,first,nullptr,rng,name)&&!strcmp(name,"Calm Fox 2"));
  memcpy(tiny[1],name,kNameBytes);NameSet second{tiny,2};
  assert(pickName(one,two,second,nullptr,rng,name)&&!strcmp(name,"Calm Fox 3"));
  // A lookup over the caller's own records works like a copied list.
  {static char held[2][kNameBytes];memcpy(held[0],tiny[1],kNameBytes);memcpy(held[1],tiny[0],kNameBytes);
   NameSet looked;looked.count=2;looked.lookup=[](unsigned i)->const char*{return held[i];};
   assert(pickName(one,two,looked,nullptr,rng,name)&&!strcmp(name,"Calm Fox 3"));}
  WordList empty;assert(!pickName(empty,two,none,nullptr,rng,name));
}
void testRollAndFile(){
  Event events[6]={Event::make(0,On,0,1,127,q(60)),Event::make(500,Off,0,1,0,0),
    Event::make(500,On,0,2,64,q(72)),Event::make(500,On,1,2,64,q(76)),Event::make(1000,Off,0,2,0,0),Event::make(1000,Pressure,0,9,0,1)};
  unsigned cursor=0;
  auto next=[&](bool reset,Event& e){if(reset){cursor=0;return false;}if(cursor>=6)return false;e=events[cursor++];return true;};
  Roll roll;auto work=std::make_unique<RollWork>();buildRoll(next,1000,roll,*work);
  assert(roll.count==3);
  assert(roll.notes[0].x0==0&&roll.notes[0].x1==127&&roll.notes[0].y==0&&roll.notes[0].level==255);
  assert(roll.notes[1].x0==127&&roll.notes[1].x1==255&&roll.notes[2].y==255);
  // Re-rolled names stay within reach: stepping the other way returns through
  // them, and a full trail forgets the far end.
  {NameTrail trail;char shown[kNameBytes]="Misty Heron",other[kNameBytes];trail.begin(shown);
   assert(!trail.step(true,shown)&&!trail.step(false,shown));
   strcpy(shown,"Quiet Otter");trail.extend(true,shown);strcpy(shown,"Amber Finch");trail.extend(true,shown);
   assert(trail.step(false,other)&&!strcmp(other,"Quiet Otter")&&trail.step(false,other)&&!strcmp(other,"Misty Heron")&&!trail.step(false,other));
   strcpy(shown,"Lunar Moth");trail.extend(false,shown);assert(trail.count==4&&trail.at==0);
   assert(trail.step(true,other)&&!strcmp(other,"Misty Heron")&&trail.step(true,other)&&trail.step(true,other)&&!strcmp(other,"Amber Finch")&&!trail.step(true,other));
   for(unsigned i=0;i<NameTrail::kNames;++i){snprintf(shown,sizeof(shown),"Name %u",i);trail.extend(true,shown);}
   assert(trail.count==NameTrail::kNames&&trail.at==NameTrail::kNames-1);
   for(unsigned i=0;i<NameTrail::kNames-1;++i)assert(trail.step(false,other));
   assert(!strcmp(other,"Name 0")&&!trail.step(false,other));}
  Header h;h.headerBytes=sizeof(Header);h.id=7;h.events=6;strcpy(h.name,"Misty Heron");
  assert(validHeader(h,sizeof(Header)+6*sizeof(Event))&&!validHeader(h,sizeof(Header)+5*sizeof(Event)));
  for(const int v:{0,1,-1,63,-64,127,-128,265,-1555,4095,-4095})assert(keepsTranspose(v));
  assert(setupTranspose(kSetupContent,0)==0);
  Header bad=h;strcpy(bad.name,"Misty  Heron");assert(!validHeader(bad,sizeof(Header)+6*sizeof(Event)));
  bad=h;bad.id=0;assert(!validHeader(bad,sizeof(Header)+6*sizeof(Event)));
  const uint32_t crc=~crc32(events,sizeof(events),headerCrc(h));h.crc=crc;
  assert(~crc32(events,sizeof(events),headerCrc(h))==crc); // The stored CRC field is excluded.
  assert(~crc32("123456789",9)==0xcbf43926u);
  char path[20];fileName(7,path);assert(!strcmp(path,"/sketch/00007.hsk"));fileName(65535,path);assert(!strcmp(path,"/sketch/65535.hsk"));
}
}
// Performance listening tape: the newest 192 keys over the last 20 s.
void testTape(){
  auto c=std::make_unique<Capture>();c->reset();Tape t;
  buildTape(*c,1000,t);assert(!t.count&&t.phraseX<0&&!t.phraseMs&&!t.sounding&&!c->heard());
  play(*c,10000,5,60,400);play(*c,10500,6,64,400);   // Phrase one.
  play(*c,14000,7,67,500);                            // A 3 s gap starts phrase two.
  const uint16_t p=q(72);c->on(15000,8,120,&p,1);     // Still held.
  buildTape(*c,16000,t);
  assert(c->heard()==4&&t.count==4&&t.sounding);
  // Oldest first: phrase one plain, phrase two flagged, the held note open to now.
  assert(!(t.notes[0].level&kTapePhrase)&&!(t.notes[1].level&kTapePhrase));
  assert((t.notes[2].level&kTapePhrase)&&!(t.notes[2].level&kTapeSounding));
  assert((t.notes[3].level&(kTapePhrase|kTapeSounding))==(kTapePhrase|kTapeSounding)&&t.notes[3].x1==255&&(t.notes[3].level&0x3f)==60);
  // Positions come from now snapped to a column step (166 ms): 16000 -> 15936.
  assert(tapeSnap(16000)==15936&&t.notes[0].x0==180&&t.notes[0].x0==tapeX(15936,10000)&&t.notes[2].x0==tapeX(15936,14000));
  assert(t.notes[0].y==0&&t.notes[3].y==255&&t.notes[1].y>0&&t.notes[1].y<t.notes[2].y); // 60..72 fills the height.
  assert(t.phraseX==tapeX(15936,14000)&&t.phraseMs==2000);
  // Within one step nothing moves, so the screen has nothing to redraw.
  {Tape u;buildTape(*c,16050,u);assert(!memcmp(u.notes,t.notes,sizeof(t.notes))&&u.phraseX==t.phraseX);}
  c->off(16500,8,30);buildTape(*c,17000,t);
  assert(!t.sounding&&t.phraseMs==2500&&t.notes[3].x1==tapeX(tapeSnap(17000),16500)&&!(t.notes[3].level&kTapeSounding));
  // Notes released over 20 s ago leave the tape, and so does the phrase start.
  buildTape(*c,34600,t);
  assert(t.count==1&&t.phraseX==-1&&t.phraseMs==2500);
  // Two hundred quick notes in 10 s keep the newest 192, oldest first.
  for(unsigned i=0;i<200;++i)play(*c,40000+i*50,5+i%120,60+i%12,40);
  buildTape(*c,50050,t);
  assert(t.count==kTapeNotes&&t.notes[0].x0==tapeX(tapeSnap(50050),40000+8*50)&&t.notes[kTapeNotes-1].x0==tapeX(tapeSnap(50050),49950));
  // A repeated on closes the key's earlier tape note.
  c->on(50000,3,90,&p,1);c->on(50200,3,90,&p,1);buildTape(*c,50300,t);
  assert(!(t.notes[t.count-2].level&kTapeSounding)&&t.notes[t.count-2].x1==tapeX(tapeSnap(50300),50200)&&(t.notes[t.count-1].level&kTapeSounding));
  // A key pressed since the snapped time starts at the right edge, not off the tape.
  c->on(50310,4,90,&p,1);buildTape(*c,50310,t);assert(tapeSnap(50310)<50310&&t.notes[t.count-1].x0==255);
  // A narrow range near the top of MIDI stays an octave without wrapping.
  c->reset();const uint16_t top=q(127.5);c->on(1000,1,64,&top,1);buildTape(*c,1100,t);
  assert(t.count==1&&t.notes[0].y==244); // The octave ends at the top of MIDI: (65280-59391)*255/6144.
}
int main(){
  testTape();
  testEvents();testPhrases();testPhraseGap();testEarlierSteps();testExtract();testLongPhraseAndPinning();testOrphans();testHeldAtLimitAndSetupChange();testWords();testNames();testRollAndFile();
  std::cout<<"Sketchbook: capture, phrases, extraction, pinning, words, names, roll and file format passed\n";
}

#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Pure Sketchbook logic: capture ring, phrases, extraction, names, word lists,
// file format and roll thumbnails. No Arduino, storage, transport or heap.
namespace SketchbookCore {
constexpr unsigned kKeys=133,kTones=4;
constexpr unsigned kCaptureEvents=3072,kIdeaEvents=1536,kMaxIdeas=64,kPhraseStarts=16,kRecent=8;
constexpr unsigned kEarlierSteps=4; // Phrases the Kept card's Earlier reaches back before it returns to the latest.
constexpr unsigned kMaxWords=256,kWordLetters=7,kNameBytes=20,kTextBytes=20,kRollNotes=32;
constexpr uint32_t kGapMs=2500,kPressureMs=40,kTimeMask=0x0fffffff;
// Listening tape: the Performance screen's last kTapeMs, from the newest kTapeNotes
// keys, across kTapeColumns OLED columns.
constexpr uint32_t kTapeMs=20000;constexpr unsigned kTapeNotes=192,kTapeColumns=120;
constexpr uint16_t kPressureStep=1024;
// Closing notes still held when an idea is kept needs room at the end.
constexpr unsigned kClosingRoom=kKeys;

enum Kind : uint8_t { None=0,On=1,Off=2,Pressure=3 };
// time: bits 0-27 ms, kind: 28-29, tone: 30-31. On: value is pitch Q7.9.
struct Event {
  uint32_t word=0;uint8_t key=0,velocity=0;uint16_t value=0;
  uint32_t time()const{return word&kTimeMask;}
  Kind kind()const{return Kind((word>>28)&3);}
  unsigned tone()const{return word>>30;}
  static Event make(uint32_t time,Kind kind,unsigned tone,unsigned key,unsigned velocity,uint16_t value){
    Event e;e.word=(time&kTimeMask)|(uint32_t(kind)<<28)|(uint32_t(tone&3)<<30);e.key=uint8_t(key);e.velocity=uint8_t(velocity);e.value=value;return e;
  }
};
static_assert(sizeof(Event)==8,"Sketchbook events stay eight bytes");
inline uint32_t elapsed(uint32_t later,uint32_t earlier){return (later-earlier)&kTimeMask;}
// MIDI note number (0..127.998) as Q7.9.
inline uint16_t pitchQ9(double midi){if(!(midi>0))return 0;if(midi>127.998)midi=127.998;return uint16_t(midi*512+.5);}

// Sequence numbers never wrap in practice (eight-byte events, 32-bit count).
struct Range { uint32_t begin=0,end=0; bool empty()const{return begin>=end;} uint32_t size()const{return empty()?0:end-begin;} };
// One played key for the listening tape: its first tone's pitch, open until released.
struct TapeNote { uint32_t on,off;uint16_t pitch;uint8_t key;uint8_t velocity:7,open:1; };
static_assert(sizeof(TapeNote)==12,"Tape notes stay twelve bytes");

class Capture {
 public:
  void reset(){memset(this,0,sizeof(*this));}
  uint32_t head()const{return head_;}
  uint32_t tail()const{return head_>kCaptureEvents?head_-kCaptureEvents:0;}
  const Event& at(uint32_t seq)const{return ring_[seq%kCaptureEvents];}
  unsigned held()const{return held_;}
  uint32_t dropped()const{return dropped_;}
  uint32_t lastEventMs()const{return lastEvent_;}
  bool any()const{return head_!=0;}
  // The oldest sequence a pending idea still needs; capture pauses rather than overwrite it.
  void pin(bool on,uint32_t seq=0){pinned_=on;pin_=seq;}
  // Kept ranges can still read the ring after a change of musical setup.
  void clearTape(){
    starts_=tapeHead_=held_=0;
    memset(heldTones_,0,sizeof(heldTones_));
  }
  bool on(uint32_t now,unsigned key,unsigned velocity,const uint16_t* pitches,unsigned tones,uint32_t gapMs=kGapMs){
    if(key>=kKeys||!tones)return false;
    if(tones>kTones)tones=kTones;
    ++heard_;
    if(heldTones_[key])off(now,key,0); // A repeated on closes the earlier note.
    if(!held_&&(!starts_||elapsed(now,quietSince_)>=gapMs))startPhrase(head_,now);
    heldTones_[key]=uint8_t(tones);++held_;lastPressureAt_[key]=now;lastPressure_[key]=0;pressureSeen_[key]=false;
    auto& n=tape_[tapeHead_++%kTapeNotes];n=TapeNote{};n.on=now&kTimeMask;n.pitch=pitches[0];n.key=uint8_t(key);n.velocity=uint8_t(velocity&0x7f);n.open=1;
    lastEvent_=now;
    if(pinned_&&head_-pin_+tones>kCaptureEvents){dropped_+=tones;return false;}
    for(unsigned t=0;t<tones;++t)push(Event::make(now,On,t,key,velocity,pitches[t]));
    return true;
  }
  bool off(uint32_t now,unsigned key,unsigned velocity){
    if(key>=kKeys||!heldTones_[key])return false;
    heldTones_[key]=0;if(held_&&!--held_)quietSince_=now;
    for(unsigned i=0;i<kTapeNotes&&i<tapeHead_;++i){auto& n=tape_[(tapeHead_-1-i)%kTapeNotes];if(n.open&&n.key==key){n.open=0;n.off=now&kTimeMask;break;}}
    lastEvent_=now;return push(Event::make(now,Off,0,key,velocity,0));
  }
  bool pressure(uint32_t now,unsigned key,uint16_t value){
    if(key>=kKeys||!heldTones_[key])return false;
    const int delta=int(value)-int(lastPressure_[key]);
    if(pressureSeen_[key]&&(elapsed(now,lastPressureAt_[key])<kPressureMs||(delta<kPressureStep&&delta>-int(kPressureStep))))return false;
    pressureSeen_[key]=true;lastPressureAt_[key]=now;lastPressure_[key]=value;lastEvent_=now;
    return push(Event::make(now,Pressure,0,key,0,value));
  }
  void releaseAll(uint32_t now){for(unsigned k=0;k<kKeys;++k)if(heldTones_[k])off(now,k,0);}
  bool keyHeld(unsigned key)const{return key<kKeys&&heldTones_[key];}
  // Listening tape: newest first; `back` < tapeCount().
  unsigned tapeCount()const{return tapeHead_<kTapeNotes?tapeHead_:kTapeNotes;}
  const TapeNote& tapeNote(unsigned back)const{return tape_[(tapeHead_-1-back)%kTapeNotes];}
  bool anyPhrase()const{return starts_!=0;}
  uint32_t phraseAt()const{return phraseAt_;}  // When the latest phrase began (masked ms).
  uint32_t heard()const{return heard_;}         // Keys pressed, including any capture paused for a pending idea.
  // Latest phrase extended `back` phrases earlier, clipped to what the ring holds.
  Range phrase(unsigned back)const{
    Range r;if(!starts_)return r;
    const unsigned available=starts_<kPhraseStarts?starts_:kPhraseStarts;
    if(back>=available)back=available-1;
    r.begin=start_[(starts_-1-back)%kPhraseStarts];r.end=head_;
    if(r.begin<tail())r.begin=tail();
    return r;
  }
  // Phrase starts before `seq` (the beginning of the earlier phrase), or `seq` itself.
  uint32_t earlierStart(uint32_t seq)const{
    const unsigned available=starts_<kPhraseStarts?starts_:kPhraseStarts;
    uint32_t best=seq;bool found=false;
    for(unsigned i=0;i<available;++i){const uint32_t s=start_[(starts_-1-i)%kPhraseStarts];if(s<seq&&(!found||s>best)){best=s;found=true;}}
    if(!found)return seq;
    return best<tail()?tail():best;
  }
 private:
  void startPhrase(uint32_t seq,uint32_t now){start_[starts_%kPhraseStarts]=seq;++starts_;phraseAt_=now&kTimeMask;}
  bool push(const Event& e){
    if(pinned_&&head_-pin_>=kCaptureEvents){++dropped_;return false;}
    ring_[head_%kCaptureEvents]=e;++head_;return true;
  }
  Event ring_[kCaptureEvents];
  uint32_t head_,dropped_,pin_,quietSince_,lastEvent_;
  uint32_t start_[kPhraseStarts];uint32_t starts_,phraseAt_;
  TapeNote tape_[kTapeNotes];uint32_t tapeHead_,heard_;
  uint32_t lastPressureAt_[kKeys];uint16_t lastPressure_[kKeys];
  uint8_t heldTones_[kKeys];bool pressureSeen_[kKeys];
  unsigned held_;bool pinned_;
};
// The Kept card's Earlier: each flick reaches one phrase further back, up to
// kEarlierSteps; the next flick, or one with nothing further back, returns to
// the latest phrase alone, so a long take is never kept by accident.
struct EarlierSteps {
  uint32_t first=0;uint8_t steps=0;
  void begin(uint32_t latest){first=latest;steps=0;}
  // Where the next flick starts the idea now starting at `current`.
  uint32_t next(const Capture& c,uint32_t current)const{
    if(steps>=kEarlierSteps)return first;
    const uint32_t back=c.earlierStart(current);
    return back<current?back:first;
  }
  bool returns(const Capture& c,uint32_t current)const{return steps&&next(c,current)==first;}
  void moved(uint32_t begin){steps=begin==first?0:uint8_t(steps+1);}
};

// Turns a ring range into idea events: times from the first kept event, orphan
// off/pressure events dropped, still-held notes closed at `closeAt`, and at most
// kIdeaEvents events (the latest ones). Deterministic, so it can run twice.
class Extract {
 public:
  void begin(const Capture& c,Range r,uint32_t closeAt){
    capture_=&c;end_=r.end;
    const uint32_t room=kIdeaEvents-kClosingRoom;
    seq_=r.size()>room?r.end-room:r.begin;
    // Start on a key's first tone, never on an orphan off or pressure.
    while(seq_<end_){const auto& e=capture_->at(seq_);if(e.kind()==On&&!e.tone())break;++seq_;}
    origin_=seq_<end_?capture_->at(seq_).time():0;
    closeAt_=elapsed(closeAt,origin_);last_=0;closing_=0;count_=0;
    memset(open_,0,sizeof(open_));
  }
  uint32_t duration()const{return last_;}
  unsigned count()const{return count_;}
  bool next(Event& out){
    while(seq_<end_){
      Event e=capture_->at(seq_++);
      const unsigned key=e.key;if(key>=kKeys)continue;
      if(e.kind()==On){open_[key]|=uint8_t(1u<<e.tone());}
      else if(!open_[key])continue;
      else if(e.kind()==Off)open_[key]=0;
      uint32_t t=elapsed(e.time(),origin_);if(t<last_)t=last_;last_=t;
      e.word=(e.word&~kTimeMask)|t;out=e;++count_;return true;
    }
    while(closing_<kKeys){
      const unsigned key=closing_++;
      if(!open_[key]||count_>=kIdeaEvents)continue;
      open_[key]=0;const uint32_t t=closeAt_>last_?closeAt_:last_;last_=t;
      out=Event::make(t,Off,0,key,0,0);++count_;return true;
    }
    return false;
  }
 private:
  const Capture* capture_=nullptr;
  uint32_t seq_=0,end_=0,origin_=0,closeAt_=0,last_=0;unsigned closing_=0,count_=0;
  uint8_t open_[kKeys]={};
};

// ---- Word lists and names ----
struct WordList {
  char words[kMaxWords][kWordLetters+1]={};uint16_t count=0;
  const char* operator[](unsigned i)const{return words[i];}
  bool contains(const char* w)const{for(unsigned i=0;i<count;++i)if(!strcmp(words[i],w))return true;return false;}
};
enum class WordError : uint8_t { None, Empty, Letters, Long, Duplicate, Full };
inline char upper(char c){return c>='a'&&c<='z'?char(c-32):c;}
inline char lower(char c){return c>='A'&&c<='Z'?char(c+32):c;}
inline bool letter(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z');}
// One word, any case; out receives Capitalized form.
inline WordError normalizeWord(const char* in,unsigned n,char* out){
  if(!n)return WordError::Empty;
  for(unsigned i=0;i<n;++i)if(!letter(in[i]))return WordError::Letters;
  if(n>kWordLetters)return WordError::Long;
  for(unsigned i=0;i<n;++i)out[i]=i?lower(in[i]):upper(in[i]);
  out[n]=0;return WordError::None;
}
inline WordError addWord(WordList& list,const char* in,unsigned n){
  char w[kWordLetters+1];const auto e=normalizeWord(in,n,w);if(e!=WordError::None)return e;
  if(list.contains(w))return WordError::Duplicate;
  if(list.count>=kMaxWords)return WordError::Full;
  memcpy(list.words[list.count++],w,sizeof(w));return WordError::None;
}
// Space-separated words (also commas/semicolons/newlines). Strict: any bad word fails the list.
inline bool parseWords(const char* text,unsigned n,WordList& out){
  out.count=0;unsigned i=0;
  while(i<n){
    while(i<n&&(text[i]==' '||text[i]==','||text[i]==';'||text[i]=='\n'||text[i]=='\r'||text[i]=='\t'))++i;
    const unsigned start=i;while(i<n&&!(text[i]==' '||text[i]==','||text[i]==';'||text[i]=='\n'||text[i]=='\r'||text[i]=='\t'))++i;
    if(i>start&&addWord(out,text+start,i-start)!=WordError::None)return false;
  }
  return true;
}
inline unsigned formatWords(const WordList& list,char* out,unsigned capacity,unsigned first=0,unsigned limit=kMaxWords){
  unsigned n=0;
  for(unsigned i=first;i<list.count&&i<first+limit;++i){
    const unsigned len=unsigned(strlen(list.words[i]));if(n+len+(n?1:0)+1>capacity)break;
    if(n)out[n++]=' ';memcpy(out+n,list.words[i],len);n+=len;
  }
  if(capacity)out[n<capacity?n:capacity-1]=0;return n;
}
constexpr const char* kDefaultAdjectives="Amber Azure Bold Brassy Breezy Bright Calm Clever Cobalt Copper Coral Cosmic Crimson Crisp Curious Dreamy Dusky Early Fuzzy Gentle Giant Glassy Golden Hazel Hidden Hollow Humming Hushed Indigo Ivory Jade Jolly Lazy Lofty Lucky Lunar Mellow Merry Misty Mossy Neon Nimble Pastel Polar Quiet Rainy Rusty Sandy Secret Silky Silver Sleepy Snowy Solar Starry Stormy Sunny Swift Tidal Tiny Velvet Violet Wild Woolly";
constexpr const char* kDefaultNouns="Acorn Badger Balloon Beetle Bison Bubble Button Cactus Candle Canyon Castle Clover Comet Compass Crane Dolphin Ember Feather Fern Finch Firefly Fox Galaxy Garden Gecko Glacier Hare Heron Island Kettle Kite Koala Lagoon Lantern Lark Lynx Maple Marble Meadow Moth Nebula Newt Orbit Orchid Otter Owl Panda Pebble Pelican Planet Prism Quartz Raven Ribbon River Robin Rocket Swan Teacup Thistle Tulip Walrus Willow Wren";
inline void defaultWords(WordList& adjectives,WordList& nouns){
  parseWords(kDefaultAdjectives,unsigned(strlen(kDefaultAdjectives)),adjectives);
  parseWords(kDefaultNouns,unsigned(strlen(kDefaultNouns)),nouns);
}
// Names: letters and single spaces, 1..19 characters, starting and ending with a letter or digit suffix.
inline bool validName(const char* name){
  const unsigned n=unsigned(strnlen(name,kNameBytes));if(!n||n>=kNameBytes||!letter(name[0]))return false;
  for(unsigned i=0;i<n;++i){const char c=name[i];if(c==' '){if(i+1==n||name[i+1]==' ')return false;}else if(!letter(c)&&!(c>='0'&&c<='9'))return false;}
  return true;
}
inline bool sameName(const char* a,const char* b){
  for(unsigned i=0;i<kNameBytes;++i){if(lower(a[i])!=lower(b[i]))return false;if(!a[i])return true;}
  return true;
}
// Word `index` (0 or 1) of a name, into out.
inline void nameWord(const char* name,unsigned index,char* out,unsigned capacity){
  unsigned i=0,w=0,n=0;
  while(name[i]&&w<index){if(name[i]==' ')++w;++i;}
  while(name[i]&&name[i]!=' '&&n+1<capacity)out[n++]=name[i++];
  out[n]=0;
}
struct Random {
  uint32_t state=0x9e3779b9;
  uint32_t next(){uint32_t x=state;x^=x<<13;x^=x>>17;x^=x<<5;return state=x?x:0x9e3779b9;}
  unsigned below(unsigned n){return n?unsigned(next()%n):0;}
};
// The names offered for one kept card, laid out along the stick's axis.
// step() moves to a name already offered; past either end there is none and
// the caller adds a new one with extend().
struct NameTrail {
  static constexpr unsigned kNames=8;
  char names[kNames][kNameBytes]={};uint8_t count=0,at=0;
  void begin(const char* name){count=1;at=0;memcpy(names[0],name,kNameBytes);}
  bool step(bool forward,char* name){
    if(forward?at+1>=count:at==0)return false;
    at=uint8_t(forward?at+1:at-1);memcpy(name,names[at],kNameBytes);return true;
  }
  // A full trail drops the name furthest from the end being extended.
  void extend(bool forward,const char* name){
    if(count==kNames){if(forward)memmove(names[0],names[1],(kNames-1)*kNameBytes);--count;}
    if(forward)at=count;else{memmove(names[1],names[0],count*kNameBytes);at=0;}
    memcpy(names[at],name,kNameBytes);++count;
  }
};
// Names in use: all stored and pending ideas, newest first (the first kRecent are "recent").
// Either a contiguous array, or a lookup into the caller's own records (no copies).
struct NameSet {
  const char (*names)[kNameBytes]=nullptr; unsigned count=0;
  const char* (*lookup)(unsigned)=nullptr;
  const char* operator[](unsigned i)const{return lookup?lookup(i):names[i];}
};
inline bool nameUsed(const NameSet& used,const char* name){for(unsigned i=0;i<used.count;++i)if(sameName(used[i],name))return true;return false;}
inline bool wordInName(const char* name,const char* word){
  char a[kNameBytes],b[kNameBytes];nameWord(name,0,a,sizeof(a));nameWord(name,1,b,sizeof(b));
  return sameName(a,word)||sameName(b,word);
}
inline void joinName(const char* a,const char* b,char* out){
  const unsigned la=unsigned(strlen(a)),lb=unsigned(strlen(b));memcpy(out,a,la);out[la]=' ';memcpy(out+la+1,b,lb);out[la+1+lb]=0;
}
// Adjective + noun: unused, no word from the recent ideas, and (for a re-roll)
// sharing no word with `avoid`. Relaxes the recent rule, then adds a number.
inline bool pickName(const WordList& adjectives,const WordList& nouns,const NameSet& used,const char* avoid,Random& rng,char* out){
  if(!adjectives.count||!nouns.count)return false;
  const unsigned recent=used.count<kRecent?used.count:kRecent;
  for(unsigned pass=0;pass<2;++pass)
    for(unsigned tries=0;tries<512;++tries){
      const char* a=adjectives[rng.below(adjectives.count)];const char* b=nouns[rng.below(nouns.count)];
      if(avoid&&avoid[0]&&(wordInName(avoid,a)||wordInName(avoid,b)))continue;
      bool clash=false;
      if(!pass)for(unsigned i=0;i<recent&&!clash;++i)clash=wordInName(used[i],a)||wordInName(used[i],b);
      if(clash)continue;
      char name[kNameBytes];joinName(a,b,name);
      if(nameUsed(used,name))continue;
      memcpy(out,name,kNameBytes);return true;
    }
  char base[kNameBytes];joinName(adjectives[rng.below(adjectives.count)],nouns[rng.below(nouns.count)],base);
  const unsigned length=unsigned(strlen(base));
  for(unsigned n=2;n<1000;++n){
    char name[kNameBytes];char digits[4];unsigned d=0;for(unsigned v=n;v;v/=10)digits[d++]=char('0'+v%10);
    if(length+1+d>=kNameBytes)return false;
    memcpy(name,base,length);name[length]=' ';for(unsigned i=0;i<d;++i)name[length+1+i]=digits[d-1-i];name[length+1+d]=0;
    if(!nameUsed(used,name)){memcpy(out,name,kNameBytes);return true;}
  }
  return false;
}

// ---- Roll thumbnail ----
struct RollNote { uint8_t x0=0,x1=0,y=0,level=0; };
struct Roll { RollNote notes[kRollNotes]; uint8_t count=0; };
// Sampled notes still sounding while a roll is built. At most kRollNotes are
// sampled, so at most that many are open; the caller owns it (static on the board).
struct RollWork {
  struct Open { uint32_t at=0;uint16_t pitch=0;uint8_t key=0,tone=0,velocity=0;bool on=false;uint8_t spare[2]={}; };
  Open open[kRollNotes];
};
static_assert(sizeof(RollWork)==12*kRollNotes,"Roll work stays small");
// Up to 32 notes, evenly sampled; pitch range at least an octave.
template<class Next> void buildRoll(Next next,uint32_t duration,Roll& roll,RollWork& work){
  using Open=RollWork::Open;auto& open=work.open;memset(open,0,sizeof(open));
  roll=Roll{};if(!duration)duration=1;
  // First pass: pitch range and note count.
  uint16_t lo=0xffff,hi=0;unsigned notes=0;Event e;
  next(true,e);
  while(next(false,e))if(e.kind()==On){++notes;if(e.value<lo)lo=e.value;if(e.value>hi)hi=e.value;}
  if(!notes)return;
  if(hi-lo<12*512){const unsigned mid=(unsigned(hi)+lo)/2;lo=uint16_t(mid>6*512?mid-6*512:0);hi=uint16_t(lo+12*512);}
  const unsigned stride=(notes+kRollNotes-1)/kRollNotes;unsigned index=0;
  next(true,e);
  auto close=[&](Open& o,uint32_t at){
    if(o.on&&roll.count<kRollNotes){
      auto& n=roll.notes[roll.count++];
      n.x0=uint8_t(uint64_t(o.at)*255/duration);n.x1=uint8_t(uint64_t(at>duration?duration:at)*255/duration);if(n.x1<n.x0)n.x1=n.x0;
      n.y=uint8_t((uint32_t(o.pitch>hi?hi:o.pitch<lo?lo:o.pitch)-lo)*255/(hi-lo));n.level=uint8_t(64+o.velocity*191/127);
    }
    o.on=false;
  };
  while(next(false,e)){
    if(e.key>=kKeys)continue;
    if(e.kind()==On){
      // A repeated tone closes its sampled note; every stride-th tone is sampled.
      for(auto& o:open)if(o.on&&o.key==e.key&&o.tone==e.tone())close(o,e.time());
      if(index++%stride==0)for(auto& o:open)if(!o.on){o=Open{};o.at=e.time();o.pitch=e.value;o.key=e.key;o.tone=uint8_t(e.tone());o.velocity=e.velocity;o.on=true;break;}
    }else if(e.kind()==Off)for(auto& o:open)if(o.on&&o.key==e.key)close(o,e.time());
  }
  for(auto& o:open)close(o,duration);
}

// ---- Listening tape ----
// Level byte: low six bits velocity/2, plus these flags.
constexpr uint8_t kTapePhrase=0x80,kTapeSounding=0x40;
// The Performance screen's tape: x across the kTapeMs ending now (255 = now),
// y over the visible notes' pitch range (at least an octave). phraseX marks
// where a keep would start, -1 when that is off the tape or nothing was played.
struct Tape { RollNote notes[kTapeNotes]; uint8_t count=0;bool sounding=false;int16_t phraseX=-1;uint32_t phraseMs=0; };
static_assert(kTapeNotes<=255,"Tape counts fit a byte");
// Age at `now`; an event after `now` (a snapped time) is age 0.
inline uint32_t tapeAge(uint32_t now,uint32_t at){const uint32_t a=elapsed(now,at);return a>kTimeMask/2?0:a;}
inline uint8_t tapeX(uint32_t now,uint32_t at){const uint32_t age=tapeAge(now,at);return age>=kTapeMs?0:uint8_t(255-age*255/kTapeMs);}
// Positions are taken at `now` snapped down to a column step, so every note moves
// one column at a time and together, and the screen redraws about six times a second.
inline uint32_t tapeSnap(uint32_t now){now&=kTimeMask;return now-now%(kTapeMs/kTapeColumns);}
inline void buildTape(const Capture& c,uint32_t now,Tape& t){
  t=Tape{};now&=kTimeMask;const uint32_t at=tapeSnap(now);
  const uint32_t phraseAge=c.anyPhrase()?tapeAge(now,c.phraseAt()):~0u;
  if(c.anyPhrase()){
    t.sounding=c.held()!=0;
    const uint32_t end=t.sounding?now:c.lastEventMs()&kTimeMask;
    // A pressure-free phrase ends at its last release; never report a negative span.
    const uint32_t age=tapeAge(now,end);t.phraseMs=age<phraseAge?phraseAge-age:0;
    if(tapeAge(at,c.phraseAt())<kTapeMs)t.phraseX=tapeX(at,c.phraseAt());
  }
  uint16_t lo=0xffff,hi=0;unsigned visible=0;
  for(unsigned i=0;i<c.tapeCount();++i){
    const auto& n=c.tapeNote(i);
    if(!n.open&&tapeAge(at,n.off)>=kTapeMs)continue;
    ++visible;if(n.pitch<lo)lo=n.pitch;if(n.pitch>hi)hi=n.pitch;
  }
  if(!visible)return;
  if(hi-lo<12*512){
    const unsigned mid=(unsigned(hi)+lo)/2;unsigned a=mid>6*512?mid-6*512:0;if(a>0xffffu-12*512)a=0xffffu-12*512;
    lo=uint16_t(a);hi=uint16_t(a+12*512);
  }
  // Oldest first, so the newest notes draw on top.
  for(unsigned i=c.tapeCount();i-->0;){
    const auto& n=c.tapeNote(i);
    if(!n.open&&tapeAge(at,n.off)>=kTapeMs)continue;
    auto& r=t.notes[t.count++];
    r.x0=tapeX(at,n.on);r.x1=n.open?255:tapeX(at,n.off);if(r.x1<r.x0)r.x1=r.x0;
    r.y=uint8_t((uint32_t(n.pitch)-lo)*255/(hi-lo));
    r.level=uint8_t((n.velocity>>1)&0x3f);
    if(tapeAge(now,n.on)<=phraseAge)r.level|=kTapePhrase;
    if(n.open)r.level|=kTapeSounding;
  }
}

// ---- File format ----
inline uint32_t crc32(const void* data,size_t n,uint32_t crc=~0u){
  const auto* p=static_cast<const uint8_t*>(data);
  while(n--){crc^=*p++;for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320u:0);}
  return crc;
}
constexpr uint32_t kMagic=0x314b5348; // "HSK1"
constexpr uint16_t kVersion=1;
constexpr uint8_t kSoundChoice=1; // flags: stored sound choice is valid
// flags: no preset held the sound, so the idea carries its own copy after the
// events. soundChoice then starts with the sound's patch signature.
constexpr uint8_t kSoundPatch=2;
constexpr unsigned kSoundBytes=6560; // Most that copy may take.
constexpr uint8_t kSetupContent=1; // setupFlags: content IDs are valid
// ji: Dynamic JI as the idea was played (formerly reserved; zero in older ideas).
constexpr uint8_t kJiRecorded=1,kJiOn=2;
// The signed transposition: its low seven bits in setupFlags above kSetupContent,
// its high six in ji above kJiOn. Zero in older ideas.
constexpr uint8_t transposeLow(int steps){return uint8_t((steps&0x7f)<<1);}
constexpr uint8_t transposeHigh(int steps){return uint8_t(((steps>>7)&0x3f)<<2);}
constexpr int setupTranspose(uint8_t setupFlags,uint8_t ji){const int v=(setupFlags>>1)|((ji>>2)<<7);return v>=4096?v-8192:v;}
constexpr bool keepsTranspose(int v){return setupTranspose(uint8_t(transposeLow(v)|kSetupContent),uint8_t(transposeHigh(v)|kJiRecorded|kJiOn))==v;}
static_assert(keepsTranspose(4095)&&keepsTranspose(-4095)&&keepsTranspose(-1)&&keepsTranspose(200)&&setupTranspose(kSetupContent,kJiRecorded|kJiOn)==0);
struct Header {
  uint32_t magic=kMagic;uint16_t version=kVersion,headerBytes=0;
  uint16_t id=0,events=0;uint32_t durationMs=0,serial=0;
  char name[kNameBytes]={};
  char sound[kTextBytes]={};uint8_t instrument=0,flags=0;uint16_t soundColor=0;
  uint8_t soundChoice[20]={};
  char tuning[kTextBytes]={};
  uint8_t tuningId[16]={},layoutId[16]={},scaleId[16]={};
  uint16_t keyDegree=0;uint8_t colorMode=0,scaleLock=0;
  uint8_t rollCount=0,setupFlags=0,ji=0,jiRatios=0;
  RollNote roll[kRollNotes];
  uint32_t crc=0;
};
static_assert(sizeof(Header)==292,"Sketchbook header layout is padding-free");
inline bool terminated(const char* s,unsigned n){for(unsigned i=0;i<n;++i)if(!s[i])return true;return false;}
inline size_t eventsEnd(const Header& h){return sizeof(Header)+size_t(h.events)*sizeof(Event);}
inline bool validSize(const Header& h,size_t fileBytes){
  return (h.flags&kSoundPatch)?fileBytes>eventsEnd(h)&&fileBytes-eventsEnd(h)<=kSoundBytes:fileBytes==eventsEnd(h);
}
inline bool validHeader(const Header& h,size_t fileBytes){
  return h.magic==kMagic&&h.version==kVersion&&h.headerBytes==sizeof(Header)&&h.id&&h.events<=kIdeaEvents&&
    validSize(h,fileBytes)&&terminated(h.name,kNameBytes)&&validName(h.name)&&
    terminated(h.sound,kTextBytes)&&terminated(h.tuning,kTextBytes)&&h.rollCount<=kRollNotes;
}
inline uint32_t headerCrc(Header h){h.crc=0;return crc32(&h,sizeof(h));}
inline void fileName(uint16_t id,char* out){
  memcpy(out,"/sketch/",8);unsigned v=id;for(int i=12;i>=8;--i){out[i]=char('0'+v%10);v/=10;}memcpy(out+13,".hsk",5);
}
// Words file: "HSW1\n<adjectives>\n<nouns>\n".
inline unsigned formatWordsFile(const WordList& adjectives,const WordList& nouns,char* out,unsigned capacity){
  if(capacity<8)return 0;
  memcpy(out,"HSW1\n",5);unsigned n=5;
  n+=formatWords(adjectives,out+n,capacity-n);if(n+1>=capacity)return 0;out[n++]='\n';
  n+=formatWords(nouns,out+n,capacity-n);if(n+1>=capacity)return 0;out[n++]='\n';out[n]=0;return n;
}
// Parses straight into the outputs (each list is 2 KiB, too much for the
// firmware's core-0 stack); on failure their contents are unspecified, so pass
// staging lists and copy them only after success.
inline bool parseWordsFile(const char* text,unsigned n,WordList& adjectives,WordList& nouns){
  if(n<5||memcmp(text,"HSW1\n",5))return false;
  unsigned i=5;const unsigned a=i;while(i<n&&text[i]!='\n')++i;if(i>=n)return false;
  const unsigned aEnd=i++;const unsigned b=i;while(i<n&&text[i]!='\n')++i;
  return parseWords(text+a,aEnd-a,adjectives)&&parseWords(text+b,i-b,nouns)&&adjectives.count&&nouns.count;
}
constexpr unsigned kWordsFileBytes=2*kMaxWords*(kWordLetters+1)+16;
}

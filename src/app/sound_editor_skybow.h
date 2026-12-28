// What the on-board editor knows of SkyBow (Physical Strings). Included by
// sound_editor.cpp alone, inside its namespace: SkyBow's sound a control at a
// time, the parts that switch on and off, the exciter's pad, and its
// connections. Sync's SkyBow editor is the reference for every rule here
// (PhysicalSynthEditor.tsx, physicalRoutes.ts): the two must agree on what a
// control is called, when it is in use and where its value is kept.

// ---- The sound now ----------------------------------------------------------
uint32_t bowSetting(Host& h,unsigned id){return h.bow(BW::kSettings+id);}
bool setBowSetting(Host& h,unsigned id,uint32_t value,bool quiet=false){return setWord(h,BW::kSettings+id,value,quiet);}
struct BowNow { bool bowed,sample,paired; uint8_t contact; };
BowNow bowNow(Host& h){
  const bool bowed=h.bow(MusicalSpi::ExcitationMode)>32767;
  return {bowed,!bowed&&h.bowSample()==2,bowSetting(h,PP::kPartner)!=0,uint8_t(MusicalSpi::contactMode(uint16_t(h.bow(MusicalSpi::ContactMode))))};
}
// The controls out of use for this exciter, Contact mode or without a Partner,
// a bit for each target. Their connections wait: they neither play nor show.
uint64_t bowIdle(Host& h){
  const BowNow n=bowNow(h);
  uint64_t idle=MusicalSpi::idleControls(n.bowed,n.sample,n.contact,n.paired);
  if(!n.paired)for(const unsigned t:{unsigned(BW::PartnerTune),unsigned(BW::PartnerMix),unsigned(BW::PartnerTone),unsigned(BW::PairAM),unsigned(BW::PairRing),unsigned(BW::PairFeed),unsigned(BW::PairPoint),unsigned(BW::PairPitch),unsigned(BW::PairPan),unsigned(BW::PairWidth)})idle|=uint64_t{1}<<t;
  return idle;
}
const uint16_t kExciterWords[kExciters]={0,MusicalSpi::kPluck,MusicalSpi::kFelt,MusicalSpi::kDoubleStrike,MusicalSpi::kScrape,MusicalSpi::kPlectrum,MusicalSpi::kBrush,
  MusicalSpi::kTremolo,MusicalSpi::kReed,MusicalSpi::kJet,MusicalSpi::kEbow,32768,65535};
enum : uint8_t { exStrike, exPluck, exFelt, exDouble, exScrape, exPlectrum, exBrush, exTremolo, exReed, exJet, exEbow, exNatural, exClean };
unsigned bowExciter(Host& h){
  const uint32_t word=h.bow(MusicalSpi::ExcitationMode);
  if(word<=32767&&h.bowSample()==2)return kSampleExciter;
  for(unsigned i=0;i<kExciters;++i)if(kExciterWords[i]==word)return i;
  return word>49151?exClean:word>32767?exNatural:exStrike;
}
// A bow's three controls take each exciter's own names: force, speed, texture.
// Sync's Bristle stiffness is Bristles here: a row's name has to leave room for its value.
const char* bowGesture(unsigned exciter,unsigned which,bool brief){
  static const char* const names[8][3]={{"Pick stiffness","Travel speed","Travel drift"},{"Bristles","Density","Density drift"},{"Depth","Rate","Rate drift"},
    {"Breath","Embouchure","Color drift"},{"Breath","Overblow","Color drift"},{"Level","Upper partials","Color drift"},{"Bow force","Bow speed","Bow texture"},{"Bow force","Bow speed","Bow texture"}};
  static const char* const briefs[8][3]={{"Pick stiff","Travel","Trav drift"},{"Bristles","Density","Dens drift"},{"Depth","Rate","Rate drift"},
    {"Breath","Embouchure","Color drift"},{"Breath","Overblow","Color drift"},{"Level","Partials","Color drift"},{"Bow force","Bow speed","Texture"},{"Bow force","Bow speed","Texture"}};
  if(exciter<exPlectrum||exciter>exClean)return which==2?(brief?"Irregular":"Irregularity"):nullptr;
  return (brief?briefs:names)[exciter-exPlectrum][which];
}
// A row's label and its name in a connection list.
const char* controlName(Host& h,unsigned control){
  const Control& c=controls[control];
  if(s&&s->bow&&c.space==B&&(c.id==MusicalSpi::BowForce||c.id==MusicalSpi::BowSpeed||c.id==MusicalSpi::Irregularity))
    if(const char* name=bowGesture(bowExciter(h),c.id==MusicalSpi::BowForce?0:c.id==MusicalSpi::BowSpeed?1:2,false))return name;
  return c.name;
}
const char* controlBrief(Host& h,unsigned control){
  const Control& c=controls[control];
  if(s&&s->bow&&c.space==B&&(c.id==MusicalSpi::BowForce||c.id==MusicalSpi::BowSpeed||c.id==MusicalSpi::Irregularity))
    if(const char* name=bowGesture(bowExciter(h),c.id==MusicalSpi::BowForce?0:c.id==MusicalSpi::BowSpeed?1:2,true))return name;
  return c.brief[0]?c.brief:c.name;
}

// ---- Values -------------------------------------------------------------------
// Every continuous control reads 0..65535 here, as Sync's knobs do. Some are
// kept in other units: cents, percent, semitones, or a place on the rack.
constexpr unsigned kBodyRow=4;
uint32_t bowBase(Host& h,unsigned target){
  using namespace PP;
  const auto scaled=[&](unsigned id,unsigned top){return (bowSetting(h,id)*65535u+top/2)/top;};
  if(target<BW::kParameters)return h.bow(target);
  switch(target){
    case BW::Pitch:return bowSetting(h,kPitch);
    case BW::Coarse:return scaled(kCoarse,2*kSemitones);
    case BW::PartnerTune:return scaled(kPartnerTune,4800);
    case BW::PartnerMix:return scaled(kPartnerMix,100);
    case BW::PartnerTone:return scaled(kPartnerTone,100);
    // Felt is kept past 100: one side of the knob each.
    case BW::Surface:{const int v=int(bowSetting(h,kSurface)),side=v>100?100-v:v;return uint32_t((side+100)*65535+100)/200;}
    case BW::BodyMix:case BW::BodyMorph:case BW::BodyDecay:return h.fx(kBodyRow,target-BW::BodyMix);
    // The rack keeps Tune upside down about its middle; the knob keeps that middle exact.
    case BW::BodyTune:return std::min<uint32_t>(65535,65536u-h.fx(kBodyRow,1));
    case BW::Contour:return bowSetting(h,kContour);
    case BW::PairPan:return scaled(kPartnerPan,2*kPanCentre);
    // A sound saved before Position keeps one of seven fixed fractions.
    case BW::Sweep:if(const uint32_t node=bowSetting(h,kTouchNode);node<7)return (node*65535u+3)/6;
      return bowSetting(h,extension(Sweep));
    default:return bowSetting(h,extension(target-BW::PairAM));
  }
}
bool setBowBase(Host& h,unsigned target,uint32_t word,bool quiet){
  using namespace PP;
  const auto scaled=[&](unsigned id,unsigned top){return setBowSetting(h,id,(word*top+32767)/65535,quiet);};
  if(target<BW::kParameters)return setWord(h,target,word,quiet);
  switch(target){
    case BW::Pitch:return setBowSetting(h,kPitch,word,quiet);
    case BW::Coarse:return scaled(kCoarse,2*kSemitones);
    case BW::PartnerTune:return scaled(kPartnerTune,4800);
    case BW::PartnerMix:return scaled(kPartnerMix,100);
    case BW::PartnerTone:return scaled(kPartnerTone,100);
    case BW::Surface:{const int side=int((word*200+32767)/65535)-100;return setBowSetting(h,kSurface,uint32_t(side<0?100-side:side),quiet);}
    case BW::BodyMix:case BW::BodyMorph:case BW::BodyDecay:return setFx(h,kBodyRow*4+target-BW::BodyMix,word,quiet);
    case BW::BodyTune:return setFx(h,kBodyRow*4+1,std::min<uint32_t>(65535,65536u-word),quiet);
    case BW::Contour:return setBowSetting(h,kContour,word,quiet);
    case BW::PairPan:return scaled(kPartnerPan,2*kPanCentre);
    case BW::Sweep:if(bowSetting(h,kTouchNode)<7&&!setBowSetting(h,kTouchNode,7,quiet))return false;
      return setBowSetting(h,extension(Sweep),word,quiet);
    default:return setBowSetting(h,extension(target-BW::PairAM),word,quiet);
  }
}
// One tap of the stick: a percent, or one step of a control kept in fewer.
int32_t bowTap(unsigned target){return target==BW::Coarse?1366:655;}

// ---- Selectors ------------------------------------------------------------------
// Controls with a few named settings, each kept its own way.
enum : uint8_t { bxContactMode, bxStarts, bxPickup, bxDriveWhere, bxDriveShape, bxBodyBank, bxFollow, bxSolo, bxRatio };
// The parts of the string that switch on and off.
enum : uint8_t { ptPartner, ptTouch, ptContact, ptDrive, ptBody, ptCount };
static_assert(ptCount==sizeof(BowSession::remembered)/sizeof(uint16_t),"A remembered amount for each part");
// Named settings of two controls at once: a striker, a string material, a marble.
struct Named { const char* name; uint16_t x,y; };
const Named kStrikers[]={{"Rubber",3300,0},{"Wood",23000,9800},{"Plastic",36000,6500},{"Glass",52000,49000},{"Steel",65535,46000}};
const Named kMaterials[]={{"Nylon",1300,19000},{"Wood",6500,42000},{"Wire",16000,5000},{"Glass",46000,3000},{"Metal",61000,8000},{"Light wire",57700,4000},{"Chime",61500,4000},{"Bell lattice",65100,4000}};
struct PresetTable { const Named* names; uint8_t count,x,y; };
const PresetTable kPresetTables[]={{kStrikers,5,MusicalSpi::Hardness,MusicalSpi::StrikerResonance},{kMaterials,8,MusicalSpi::Stiffness,MusicalSpi::Loss},
  {kStrikers,5,MusicalSpi::MarbleHardness,MusicalSpi::MarbleResonance}};
// Drive: the bridge has three shapes, the pickups six. Older sounds hold one of
// three bridge shapes anywhere in the word.
unsigned driveModel(Host& h){const uint32_t w=h.bow(MusicalSpi::DriveCharacter);return w>=MusicalSpi::kBridgeWarm&&w<=MusicalSpi::kPickupFuzz?w-MusicalSpi::kBridgeWarm:(w*2+32767)/65535;}
// Where the body's bank sits between the six built in.
float bodyPosition(uint32_t word){return std::clamp(float(word)*(6.f/65536.f)-.5f,0.f,5.f);}
unsigned bowChoiceCount(Host& h,const Control& c){
  if(c.kind==Preset)return kPresetTables[c.id].count;
  return c.id==bxDriveShape?(driveModel(h)<3?3:6):c.count;
}
// The option that is set; one past the last for a setting no option names.
unsigned bowChoice(Host& h,const Control& c){
  if(c.kind==Preset){
    const PresetTable& t=kPresetTables[c.id];const uint32_t x=h.bow(t.x),y=h.bow(t.y);
    for(unsigned i=0;i<t.count;++i)if(t.names[i].x==x&&t.names[i].y==y)return i;
    return t.count;
  }
  switch(c.id){
    case bxContactMode:{const unsigned mode=bowNow(h).contact;return mode>=2?mode-2:c.count;}
    case bxStarts:return h.bow(MusicalSpi::ContactStart)>32767;
    case bxPickup:return std::min<unsigned>(bowSetting(h,PP::kPickup),3);
    case bxDriveWhere:return driveModel(h)<3?0:1;
    case bxDriveShape:{const unsigned model=driveModel(h);return model<3?model:model-3;}
    case bxBodyBank:return bowSetting(h,PP::kCustomBody)?6:unsigned(nearest(bodyPosition(h.fx(kBodyRow,2))));
    default:return 0;
  }
}
const char* bowChoiceName(Host& h,const Control& c,unsigned n){
  if(c.kind==Preset)return n<kPresetTables[c.id].count?kPresetTables[c.id].names[n].name:"Custom";
  if(c.id==bxContactMode&&n>=c.count)return bowNow(h).contact==1?"Bounce":"Off";
  if(c.id==bxBodyBank)return kBodyBanks[std::min<unsigned>(n,6)];
  return n<c.count?c.names[n]:"";
}
bool setBowChoice(Host& h,const Control& c,unsigned n){
  if(n>=bowChoiceCount(h,c))return false;
  if(c.kind==Preset){const PresetTable& t=kPresetTables[c.id];return setWord(h,t.x,t.names[n].x)&&setWord(h,t.y,t.names[n].y);}
  switch(c.id){
    case bxContactMode:return setWord(h,MusicalSpi::ContactMode,((n+2)*65535u+2)/4);
    case bxStarts:return setWord(h,MusicalSpi::ContactStart,n?65535:0);
    case bxPickup:return setBowSetting(h,PP::kPickup,n);
    // A shape the bridge does not have becomes Warm there.
    case bxDriveWhere:{const unsigned model=driveModel(h),shape=model<3?model:model-3;return setWord(h,MusicalSpi::DriveCharacter,MusicalSpi::kBridgeWarm+n*3+(!n&&shape>2?0:shape));}
    case bxDriveShape:return setWord(h,MusicalSpi::DriveCharacter,MusicalSpi::kBridgeWarm+(driveModel(h)<3?0:3)+n);
    // A built-in bank replaces a custom body drawn in Sync.
    case bxBodyBank:if(bowSetting(h,PP::kCustomBody)&&!setBowSetting(h,PP::kCustomBody,0))return false;
      return setFx(h,kBodyRow*4+2,uint32_t((2*n+1)*65536u/12));
    default:return false;
  }
}
// Partner's ratio: two numbers from 1 to 16 in one word. Older sounds hold one of four intervals.
constexpr unsigned kRatioLimit=16;
unsigned bowRatio(Host& h,unsigned field){
  const uint32_t mode=bowSetting(h,PP::kPartner);
  if(PP::ratio(mode))return (field?mode&15:mode>>4&15)+1;
  return field?(mode==2?2:1):(mode==2?3:mode==3?2:1);
}
bool setBowRatio(Host& h,unsigned field,unsigned value){
  if(value<1||value>kRatioLimit)return false;
  const unsigned n=field?bowRatio(h,0):value,d=field?value:bowRatio(h,1);
  return setBowSetting(h,PP::kPartner,PP::kRatioBase+16*(n-1)+d-1);
}

// ---- Connections ---------------------------------------------------------------
// A connection is named by its matrix cell. Its depth and range come from
// wherever the sound keeps them (PhysicalWords::place).
struct BowDepth { int32_t depth; unsigned range; };
BowDepth bowDepth(Host& h,unsigned cell){
  const unsigned source=BW::cellSource(cell);const BW::Place p=BW::place(BW::cellTarget(cell),source);
  // Most cells hold nothing: say so before working anything out.
  const uint32_t stored=h.bow(p.word);
  if(stored==(p.setting?uint32_t(PP::kNeutral):BW::kBias))return {0,0};
  if(!p.setting){const int32_t word=int32_t(stored)-int32_t(BW::kBias);return {Modulation::wordDepth(word),Modulation::wordRange(word)};}
  const int32_t depth=BW::settingDepth(stored);
  return {depth,depth&&p.ranged&&Modulation::ranged(Modulation::fromPhysical(source))?unsigned(h.bow(p.rangeWord)>>p.rangeShift&3):0u};
}
bool setBowDepth(Host& h,unsigned cell,int32_t depth,unsigned range,bool quiet=false){
  const unsigned source=BW::cellSource(cell);const BW::Place p=BW::place(BW::cellTarget(cell),source);
  if(!depth||!Modulation::ranged(Modulation::fromPhysical(source)))range=0;
  if(!p.setting)return setWord(h,p.word,uint32_t(Modulation::depthWord(depth,range)+int32_t(BW::kBias)),quiet);
  if(!setWord(h,p.word,BW::depthSetting(depth),quiet))return false;
  if(!p.ranged)return true;
  const uint32_t ranges=h.bow(p.rangeWord);
  return setWord(h,p.rangeWord,(ranges&~(3u<<p.rangeShift))|range<<p.rangeShift,quiet);
}
// Leaves Undo the depth and range a connection had while the sound held none for it.
void recordBowDepth(Host& h,unsigned cell,int32_t depth,unsigned range){
  const BW::Place p=BW::place(BW::cellTarget(cell),BW::cellSource(cell));
  record(kWord,p.word,p.setting?uint32_t(BW::depthSetting(depth)):uint32_t(Modulation::depthWord(depth,range)+int32_t(BW::kBias)));
  if(p.setting&&p.ranged)record(kWord,p.rangeWord,(h.bow(p.rangeWord)&~(3u<<p.rangeShift))|range<<p.rangeShift);
}
// What moves a control, added up for its picture and meter.
void bowReachOf(Host& h,unsigned target,Reach& reach){
  if(s->b->idle>>target&1)return;
  const float scale=target==BW::Pitch||target==BW::Coarse||target==BW::PartnerTune||target==BW::PairPitch||target==BW::Surface?.5f:1.f;
  for(unsigned k=0;k<BW::kSources;++k)if(BW::connectable(target,k)){
    const BowDepth d=bowDepth(h,BW::cell(target,k));
    if(d.depth)reach.add(h,Modulation::fromPhysical(k),d.range,int32_t(float(d.depth)*scale));
  }
}
int physicalSource(unsigned source){for(unsigned i=0;i<BW::kSources;++i)if(Modulation::fromPhysical(i)==source)return int(i);return -1;}
int controlForBow(unsigned target){return target<BW::TargetCount&&s->b->control[target]!=cNone?int(s->b->control[target]):-1;}
// A held connection: its depth waits in the session while the sound holds none.
bool bowHold(Host& h,unsigned cell){
  const BowDepth d=bowDepth(h,cell);if(!d.depth)return true;
  if(s->parkedCount>=kHeld){say("Too many bypassed");return false;}
  if(!setBowDepth(h,cell,0,0))return false;
  s->parked[s->parkedCount++]={uint16_t(cell),Modulation::depthWord(d.depth,d.range)};return true;
}
bool bowRelease(Host& h,unsigned cell){
  const int at=heldAt(cell);if(at<0)return true;
  const int32_t word=s->parked[at].word;
  if(!setBowDepth(h,cell,Modulation::wordDepth(word),Modulation::wordRange(word)))return false;
  // Setting it may have dropped the entry already.
  if(const int still=heldAt(cell);still>=0)s->parked[still]=s->parked[--s->parkedCount];
  return true;
}
bool bowRouted(Host& h,unsigned target){
  for(unsigned k=0;k<BW::kSources;++k)if(BW::connectable(target,k)&&bowDepth(h,BW::cell(target,k)).depth)return true;
  return false;
}
// The connections that show: those in use, bypassed, or being given a depth,
// in the sound's own order. A pass over every control and source is worked
// through a few controls a visit and shown when it is whole, so the list keeps
// up with Sync (within two passes, under a second) without holding the menu's
// visit. The editor's own changes ask for a whole pass at once (lookBow).
void lookBowSome(Host& h,unsigned targets){
  auto& b=*s->b;b.idle=bowIdle(h);
  if(!b.scanAt)b.nextCount=0;
  unsigned n=b.nextCount;
  for(;targets&&b.scanAt<BW::TargetCount;--targets,++b.scanAt){
    const unsigned t=b.scanAt;
    if(b.idle>>t&1||b.control[t]==cNone)continue;
    for(unsigned k=0;k<BW::kSources&&n<kBowLinks;++k){
      if(!BW::connectable(t,k))continue;
      const unsigned c=BW::cell(t,k);const BowDepth d=bowDepth(h,c);
      if(d.depth){b.next[n++]={uint16_t(c),uint8_t(d.range),false,d.depth};continue;}
      if(s->liveRoute==int(c)&&!s->liveRack&&heldAt(c)<0){b.next[n++]={uint16_t(c),0,false,0};continue;}
      if(!s->parkedCount)continue;
      const int at=heldAt(c);
      if(at>=0)b.next[n++]={uint16_t(c),uint8_t(Modulation::wordRange(s->parked[at].word)),true,Modulation::wordDepth(s->parked[at].word)};
    }
  }
  b.nextCount=uint8_t(n);
  if(b.scanAt<BW::TargetCount)return;
  memcpy(b.links,b.next,n*sizeof(BowLink));b.linkCount=uint8_t(n);b.scanAt=0;
}
void lookBow(Host& h){s->b->scanAt=0;lookBowSome(h,BW::TargetCount);}

// ---- Curves and modifiers: the matrix ---------------------------------------------
// The matrix changes as a whole. One change is worked out in the session's
// copy, sent, and remembered word by word for Undo.
template<class Change> bool editMatrix(Host& h,Change change){
  auto& b=*s->b;b.matrixWas=h.bowMatrix();b.matrixNext=b.matrixWas;change(b.matrixNext);
  if(!memcmp(&b.matrixNext,&b.matrixWas,sizeof(PM::Patch)))return true;
  // A matrix with anything in it holds four curves: a new one starts with Sync's presets.
  if(b.matrixWas.empty())for(unsigned c=0;c<W::kMatrixCurves;++c)W::presetCurve(c,b.matrixNext.words+PM::kCurveBase+c*W::kCurveWords);
  if(!h.setBowMatrix(b.matrixNext))return refused(h);
  for(unsigned i=0;i<PM::kWords;++i)if(b.matrixNext.words[i]!=b.matrixWas.words[i])record(kMatrix,i,b.matrixWas.words[i]);
  return true;
}
unsigned bowCurve(Host& h,unsigned cell){
  const auto& m=h.bowMatrix();
  for(unsigned i=0;i<PM::kAssignments;++i)if(m.words[i]&&(m.words[i]&1023u)==cell)return m.words[i]>>10;
  return 0;
}
bool setBowCurve(Host& h,unsigned cell,unsigned curve){
  bool room=true;
  const bool ok=editMatrix(h,[&](PM::Patch& m){
    int at=-1,empty=-1;
    for(unsigned i=0;i<PM::kAssignments;++i){if(m.words[i]&&(m.words[i]&1023u)==cell)at=int(i);else if(!m.words[i]&&empty<0)empty=int(i);}
    if(at<0)at=empty;
    if(at<0){room=false;return;}
    m.words[at]=curve?uint16_t(cell|curve<<10):0;
  });
  if(!room)say("All 48 curves in use");
  return ok&&room;
}
// Takes a cell's curve and modifiers away, or gives them to another cell.
void moveCell(PM::Patch& m,unsigned cell,int to=-1){
  for(unsigned i=0;i<PM::kAssignments;++i)if(m.words[i]&&(m.words[i]&1023u)==cell)m.words[i]=to<0?0:uint16_t((m.words[i]&~1023u)|unsigned(to));
  for(unsigned i=0;i<PM::kModifiers;++i){
    uint16_t* w=m.words+PM::kAssignments+3*i;
    if(w[0]!=cell+1)continue;
    if(to<0)w[0]=w[1]=w[2]=0;else w[0]=uint16_t(to+1);
  }
}

// ---- Exciter ---------------------------------------------------------------------
// The pad's two controls, across then up: a strike's, and a bow's.
const uint8_t kStrikePad[2]={MusicalSpi::Hardness,MusicalSpi::StrikerResonance},kBowPad[2]={MusicalSpi::BowSpeed,MusicalSpi::BowForce};
void undoGroup(Host& h,uint8_t group);
// Another exciter. What is connected to the pad stays on it when the pad's
// controls change, with its range, curve, modifiers and bypass, and replaces
// what waited there. The arriving pad's connections go in while it is still
// out of use and the leaving pad's come out once it is, so the board weighs
// the whole change as the exciter lands.
bool setBowExciter(Host& h,unsigned index){
  if(index>kSampleExciter||(index==kSampleExciter&&!h.bowSample()))return false;
  const bool sample=index==kSampleExciter;const uint32_t word=sample?0:kExciterWords[index];
  const bool was=h.bow(MusicalSpi::ExcitationMode)>32767,now=word>32767;
  const uint8_t* from=now?kStrikePad:kBowPad;const uint8_t* to=now?kBowPad:kStrikePad;
  bool moving=false;
  if(was!=now)for(unsigned axis=0;axis<2;++axis)for(unsigned k=0;k<BW::kSources;++k){const unsigned c=BW::cell(from[axis],k);moving|=bowDepth(h,c).depth||heldAt(c)>=0;}
  const uint8_t group=s->group;bool ok=true;
  if(moving){
    for(unsigned axis=0;axis<2&&ok;++axis)for(unsigned k=0;k<BW::kSources&&ok;++k){
      const unsigned leaving=BW::cell(from[axis],k),arriving=BW::cell(to[axis],k);const BowDepth d=bowDepth(h,leaving);
      ok=setBowDepth(h,arriving,d.depth,d.range);
      if(const int at=heldAt(arriving);at>=0)s->parked[at]=s->parked[--s->parkedCount];
      if(const int at=heldAt(leaving);at>=0)s->parked[at].connection=uint16_t(arriving);
    }
    ok=ok&&editMatrix(h,[&](PM::Patch& m){for(unsigned axis=0;axis<2;++axis)for(unsigned k=0;k<BW::kSources;++k){moveCell(m,BW::cell(to[axis],k));moveCell(m,BW::cell(from[axis],k),int(BW::cell(to[axis],k)));}});
  }
  ok=ok&&setWord(h,MusicalSpi::ExcitationMode,word);
  if(ok&&(h.bowSample()==2)!=sample){
    if(h.setBowSample(sample))record(kSample,0,!sample);else ok=refused(h);
  }
  if(ok&&moving)for(unsigned axis=0;axis<2&&ok;++axis)for(unsigned k=0;k<BW::kSources&&ok;++k)ok=setBowDepth(h,BW::cell(from[axis],k),0,0);
  // Half a change would leave the pad's connections on the wrong controls.
  if(!ok)undoGroup(h,group);
  return ok;
}

// ---- Parts -----------------------------------------------------------------------
// Partner and Contact are on while they have a mode. Touch, Drive and Body are
// on while their amount is up or something moves it; switched on at zero they
// stay open for the session, so a part never folds under the stick.
constexpr uint8_t kPartAmount[ptCount]={0,MusicalSpi::Preparation,0,MusicalSpi::Drive,BW::BodyMix};
constexpr uint16_t kPartFallback[ptCount]={0,32768,0,22000,26000};
bool surfaceOn(Host& h){return bowSetting(h,PP::kSurface)!=0||bowRouted(h,BW::Surface);}
bool partOn(Host& h,unsigned part){
  if(part==ptPartner)return bowSetting(h,PP::kPartner)!=0;
  if(part==ptContact)return bowNow(h).contact!=0;
  const unsigned target=kPartAmount[part];
  return (s->b->open>>part&1)||bowBase(h,target)>0||bowRouted(h,target)||(part==ptTouch&&surfaceOn(h));
}
bool setPart(Host& h,unsigned part,bool on){
  if(partOn(h,part)==on)return true;
  auto& b=*s->b;
  if(part==ptPartner){
    const uint32_t mode=bowSetting(h,PP::kPartner);if(mode)b.remembered[part]=uint16_t(mode);
    return setBowSetting(h,PP::kPartner,on?(b.remembered[part]?b.remembered[part]:PP::kRatioBase+16*2+1):0);
  }
  if(part==ptContact){
    const uint32_t mode=h.bow(MusicalSpi::ContactMode);if(mode)b.remembered[part]=uint16_t(mode);
    return setWord(h,MusicalSpi::ContactMode,on?(b.remembered[part]?b.remembered[part]:32768u):0);
  }
  // Its connections are bypassed with it, so switching on brings back both.
  const unsigned target=kPartAmount[part];const uint32_t amount=bowBase(h,target);
  for(unsigned k=0;k<BW::kSources;++k)if(BW::connectable(target,k)){const unsigned c=BW::cell(target,k);if(!(on?bowRelease(h,c):bowHold(h,c)))return false;}
  if(on){b.open|=uint8_t(1u<<part);return setBowBase(h,target,b.remembered[part]?b.remembered[part]:kPartFallback[part],false);}
  b.open&=uint8_t(~(1u<<part));if(amount)b.remembered[part]=uint16_t(amount);
  if(part==ptTouch&&bowSetting(h,PP::kSurface)&&!setBowSetting(h,PP::kSurface,0))return false;
  return setBowBase(h,target,0,false);
}
// Solo: only Partner sounds. Balance goes all the way to it and what moves
// Balance rests, or it would bring String back. The sound saves that way.
bool soloed(Host& h){return bowSetting(h,PP::kPartner)!=0&&bowSetting(h,PP::kPartnerMix)==100&&!bowRouted(h,BW::PartnerMix);}
bool setSolo(Host& h,bool on){
  if(soloed(h)==on)return true;
  auto& b=*s->b;
  if(!bowSetting(h,PP::kPartner)){say("Switch Partner on");return false;}
  for(unsigned k=0;k<BW::kSources;++k){const unsigned c=BW::cell(BW::PartnerMix,k);if(!(on?bowHold(h,c):bowRelease(h,c)))return false;}
  if(on){b.soloMix=uint8_t(bowSetting(h,PP::kPartnerMix));return setBowSetting(h,PP::kPartnerMix,100);}
  return setBowSetting(h,PP::kPartnerMix,b.soloMix>=100?50:b.soloMix);
}
bool bowSwitch(Host& h,const Control& c){
  if(c.kind==Part)return partOn(h,c.id);
  return c.id==bxFollow?!bowSetting(h,PP::kPartnerAlone):soloed(h);
}
bool setBowSwitch(Host& h,const Control& c,bool on){
  if(c.kind==Part)return setPart(h,c.id,on);
  return c.id==bxFollow?setBowSetting(h,PP::kPartnerAlone,on?0:1):setSolo(h,on);
}
// The part a page belongs to, and what it says while that part is off.
int pagePart(unsigned page){return page==BowPartner?ptPartner:page==BowTouch?ptTouch:page==BowContact?ptContact:page==BowDrive?ptDrive:page==BowBody?ptBody:-1;}
const char* const kPartOffers[ptCount][3]={{"Adds a second string","with its own pitch.","Couple it or feed it."},{"A finger rests on the","string for harmonics,","or adds felt or buzz."},
  {"Adds a rattle, a mute","or falling marbles","against the string."},{"Adds warmth, grit or","folded overtones at","the bridge or pickup."},{"Adds a wood, ceramic","or glass body, or","sympathetic strings."}};
// Rows a page leaves out: a part that is off shows only its switch, and the
// exciter and Contact mode each bring their own controls. on: the page's part
// is on, or it has none.
bool bowShownWith(unsigned page,unsigned control,bool on,const BowNow& n){
  if(!on&&controls[control].kind!=Part)return false;
  switch(control){
    case cSStriker:case cSHardness:case cSStrikerRes:return !n.bowed&&!n.sample;
    case cSBowSpeed:case cSBowForce:return n.bowed;
    case cSTexture:return (page==BowExciter)==n.bowed;
    case cSDirect:return n.sample;
    case cSClearance:case cSMass:return n.contact!=4;
    case cSGravity:case cSDamping:return n.contact<3;
    case cSMarbles:case cSDropCenter:case cSDropSpread:case cSTiming:case cSMarble:case cSMarbleHard:case cSMarbleRes:return n.contact==4;
    default:return true;
  }
}
bool bowShown(Host& h,unsigned page,unsigned control){
  const int part=pagePart(page);
  return bowShownWith(page,control,part<0||partOn(h,unsigned(part)),bowNow(h));
}
// The rows a page shows now, worked out once for a visit: every row asks.
void bowRows(Host& h,unsigned page){
  auto& b=*s->b;
  if(b.rowsValid&&b.rowsPage==page)return;
  const int part=pagePart(page);const bool on=part<0||partOn(h,unsigned(part));const BowNow now=bowNow(h);
  b.rowsCount=0;
  for(unsigned i=0;i<pages[page].count&&b.rowsCount<sizeof(b.rows);++i)if(bowShownWith(page,pages[page].rows[i],on,now))b.rows[b.rowsCount++]=pages[page].rows[i];
  b.rowsPage=uint8_t(page);b.rowsValid=true;
}
// The pad's two controls on a SkyBow page: a part that is off has none.
void bowPad(Host& h,unsigned page,unsigned& x,unsigned& y){
  if(const int part=pagePart(page);part>=0&&!partOn(h,unsigned(part))){x=y=cNone;return;}
  const BowNow n=bowNow(h);
  if(page==BowExciter){x=n.sample?unsigned(cNone):n.bowed?unsigned(cSBowSpeed):unsigned(cSHardness);y=n.sample?unsigned(cNone):n.bowed?unsigned(cSBowForce):unsigned(cSStrikerRes);}
  else if(page==BowContact&&n.contact==4){x=cSDropCenter;y=cSDropSpread;}
}
// The words at a bow pad's corners: top left, top right, bottom left, bottom right.
const char* const* bowCorners(unsigned exciter){
  static const char* const words[8][4]={{"Firm","Snap","Soft","Quick"},{"Ticks","Rush","Sparse","Soft"},{"Deep","Rush","Light","Quick"},{"Open","Growl","Air","Pinched"},
    {"Flute","Overblow","Air","Whistle"},{"Full","Rasp","Soft","Glass"},{"Grip","Scrape","Slip","Glide"},{"Grip","Scrape","Slip","Glide"}};
  return exciter>=exPlectrum&&exciter<=exClean?words[exciter-exPlectrum]:nullptr;
}

// ---- The whole sound: Compare, Start fresh, Surprise me ----------------------------
void captureBow(Host& h,BowSnap& out){  // Too large for the stack: always into a session's copy.
  for(unsigned i=0;i<BW::kCount;++i)BW::put(out.sound,i,h.bow(i));
  out.matrix=h.bowMatrix();out.sample=h.bowSample()==2;
}
// One plucked string in tune with nothing added: no second string, touch,
// contact, drive or connections. Sync's Init Patch holds the same.
void freshBow(BowSnap& out){
  new(&out.sound) BW::Sound;memset(&out.matrix,0,sizeof(out.matrix));out.sample=false;  // In place: a sound is too large for the stack.
  BW::makePlain(out.sound);
}

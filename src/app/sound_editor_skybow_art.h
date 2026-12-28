// SkyBow's pictures for the on-board editor. Included by sound_editor.cpp
// alone, inside its namespace. Each is drawn on main from what main already
// knows: the sound's settings and the last key played. None asks audio for
// anything.

float along(float v){return .05f+.9f*v;}
// A sine by turns, within a pixel of the real one: these run for every point of every picture.
float wave(float turns){
  const float t=turns-float(int(turns))+(turns<0?1.f:0.f),y=t<.5f?16*t*(.5f-t):-16*(t-.5f)*(1-t);
  return .225f*(y*fabsf(y)-y)+y;
}
// tanh, near enough for a picture.
float squash(float x){const float a=fabsf(x);if(a>=3)return x<0?-1.f:1.f;return x*(27+x*x)/(27+9*x*x);}
float bowKnob(Host& h,unsigned target){return float(bowBase(h,target))*(1.f/65535.f);}
// Sync's own readouts for Ring and Release.
float ringSeconds(float v){const float stretch=std::max(0.f,5*v-4);return .15f*expf(4.38202663f*v+1.61f*stretch);}
float stringRelease(float v){return v<=.8f?.03f+.7125f*v:.6f*expf(23.028661f*(v-.8f));}
// How strongly the last key's string moves now, 0..1: it rings and lets go as the sound is set.
float vibration(Host& h){
  if(!s->struck)return 0;
  const unsigned exciter=bowExciter(h);const bool sustained=exciter>=exBrush&&exciter<=exClean;
  const float ring=ringSeconds(bowKnob(h,MusicalSpi::Decay)),hold=.72f*bowKnob(h,BW::Regeneration);
  const float t=float(s->now-s->onAt)*.001f;
  if(s->held)return sustained?std::min(1.f,6*t)*(.55f+.45f*s->in.pressure):std::max(expf(-4*t/ring),hold)*s->velocity;
  const float rang=float(s->offAt-s->onAt)*.001f,since=float(s->now-s->offAt)*.001f;
  return (sustained?.8f:std::max(expf(-4*rang/ring),hold)*s->velocity)*expf(-4*since/stringRelease(bowKnob(h,MusicalSpi::ReleaseTime)));
}
void glyph(int x,int y,const uint8_t* rows,uint16_t color){
  if(art->glyphs>=Art::kGlyphs||x<0||y<0||x>120||y>120)return;
  auto& g=art->glyph[art->glyphs++];g.x=px(x);g.y=px(y);g.color=color;memcpy(g.rows,rows,8);
}
// What sets the string moving, as a small tool above it.
const uint8_t kToolGlyphs[7][8]={
  {0x18,0x18,0x18,0x18,0x7e,0x7e,0x7e,0x00},  // A hammer: strike, felt, double strike.
  {0x7e,0x7e,0x3c,0x3c,0x18,0x18,0x00,0x00},  // A pick: pluck, plectrum.
  {0x03,0x06,0x0c,0x18,0x30,0x60,0xc0,0x00},  // A stick drawn along: scrape.
  {0x92,0x92,0x92,0x54,0x54,0x38,0x00,0x00},  // Bristles: brush.
  {0xc0,0x60,0x30,0x18,0x0c,0x06,0x03,0x00},  // A bow: tremolo and both bows.
  {0x80,0x60,0x18,0x06,0x18,0x60,0x80,0x00},  // Air: reed, jet.
  {0x7e,0x42,0x42,0x7e,0x24,0x24,0x24,0x00}}; // A driver held over the string: e-bow.
const uint8_t kSampleGlyph[8]={0x10,0x54,0x54,0xfe,0x54,0x54,0x10,0x00};
const uint8_t* toolGlyph(unsigned exciter){
  static const uint8_t which[kExciters]={0,1,0,0,2,1,3,4,5,5,6,4,4};
  return exciter<kExciters?kToolGlyphs[which[exciter]]:kSampleGlyph;
}
// The string between nut and bridge, moving as the last key's does, with the
// exciter above it and the pickups below.
void heroString(Host& h,Rect r,uint16_t color,bool mini){
  const int x0=r.x+(mini?2:6),x1=r.x+r.w-(mini?3:7),w=x1-x0,mid=r.y+(mini?r.h/2:r.h*58/100);
  const float amp=float(mini?5:9)*(.25f+.75f*vibration(h));
  const bool touched=partOn(h,ptTouch);const float n=touched?2+6*bowKnob(h,BW::Sweep):1,depth=touched?.4f+.6f*bowKnob(h,MusicalSpi::Preparation):1;
  const float phase=wave(float(s->now%1000u)*.006f),step=.5f/float(w);
  if(!mini){box(x0-2,mid-5,1,11,kGray);box(x1+1,mid-4,1,9,kGray);box(x1-1,mid+5,5,1,kGray);}
  if(!mini&&partOn(h,ptPartner))box(x0+18,mid-12,w-18,1,scale(color,150),Art::Dotted);
  const int count=std::min(w+1,127-x0);
  for(const int side:{-1,1}){
    uint8_t* ys=trace(x0,count,scale(color,70));if(!ys)return;
    for(int i=0;i<count;++i)ys[i]=px(mid+side*nearest(amp*wave(step*float(i))));
    seal();
  }
  if(uint8_t* ys=trace(x0,count,color)){
    for(int i=0;i<count;++i)ys[i]=px(mid-nearest(amp*depth*phase*wave(n*step*float(i))));
    seal();
  }
  const auto at=[&](unsigned target){return x0+nearest(float(w)*along(live(h,unsigned(controlForBow(target)))));};
  box(at(MusicalSpi::PickupPosition)-1,mid+(mini?3:5),3,mini?2:3,MenuDisplay::accent(Section::Tuning));
  box(at(MusicalSpi::RightPickupPosition)-1,mid+(mini?3:5),3,mini?2:3,kSoft);
  const int tx=at(MusicalSpi::ExcitationPosition);
  if(mini){disc(tx,mid-4,1,kWhite);return;}
  glyph(tx-4,mid-16,toolGlyph(bowExciter(h)),kWhite);
}
// Partials: where each lies (Stiffness spreads them, Contour bends the upper ones) and how fast it fades.
void heroPartials(Host& h,Rect r,uint16_t color,bool mini,bool big){
  const int x0=r.x+(mini?1:5),w=r.w-(mini?2:10),base=r.y+r.h-(mini?1:4),reach=r.h-(mini?2:9);
  const float stiffness=live(h,cSStiffness),loss=live(h,cSLoss),contour=live(h,cSContour),spread=.00002f+.012f*stiffness*stiffness;
  const float level=.35f+.65f*std::max(vibration(h),.6f);
  box(x0,base,w,1,scale(color,90));
  for(int n=1;n<=12;++n){
    const float f=float(n)*sqrtf(1+spread*float(n*n))*(1+.035f*contour*float(n-1));
    const int x=x0+nearest(float(w)*f/24);if(x>x0+w-2)break;
    const int tall=std::max(1,nearest(float(reach)*expf(-float(n-1)*(.04f+.55f*loss))*level));
    box(x,base-tall,mini?1:2,tall,n==1&&!big&&!mini?kWhite:color);
  }
}
const uint8_t kMarkDown[8]={0xfe,0x7c,0x7c,0x38,0x38,0x10,0x10,0x00},kMarkUp[8]={0x10,0x10,0x38,0x38,0x7c,0x7c,0xfe,0x00};
// Two octaves either way of the key's pitch: where String sits, and Partner beside it.
void heroPitch(Host& h,Rect r,uint16_t color){
  const int x0=r.x+8,w=r.w-16,mid=r.y+r.h/2+2;
  const auto at=[&](float v){return x0+nearest(float(w)*std::clamp(v,0.f,1.f));};
  box(x0,mid,w+1,1,kDim);for(int i=0;i<=4;++i)box(at(float(i)*.25f),mid-2,1,5,i==2?kGray:kDim);
  const bool paired=partOn(h,ptPartner);
  if(!paired){label(x0-6,r.y+r.h-9,"-2 oct",kGray);labelRight(x0+w+6,r.y+r.h-9,"+2 oct",kGray);}
  const float offset=live(h,cSOffset),fine=(live(h,cSFine)-.5f)*(1.f/12),string=offset+fine;
  const int x=at(string);
  glyph(x-3,mid-10,kMarkDown,color);
  if(x<64)label(x+6,mid-13,"String",color);else labelRight(x-6,mid-13,"String",color);
  if(!paired)return;
  const float ratio=log2f(float(bowRatio(h,0))/float(bowRatio(h,1)))*.25f;
  const float partner=(bowSwitch(h,controls[cSFollow])?string:.5f)+ratio+(live(h,cSPairOffset)-.5f)+(live(h,cSPairFine)-.5f)*(1.f/12);
  const int p=at(partner);
  glyph(p-3,mid+3,kMarkUp,kSoft);
  if(p<64)label(p+6,mid+5,"Partner",kSoft);else labelRight(p-6,mid+5,"Partner",kSoft);
}
// How a note rings while the key is down, and dies away after it comes up.
void heroRing(Host& h,Rect r,uint16_t color,bool mini){
  const int pad=mini?0:3,x0=r.x+pad,w=r.w-2*pad,mid=r.y+r.h/2,amp=r.h/2-(mini?1:3);
  const float seconds=ringSeconds(live(h,cSRing)),tail=stringRelease(live(h,cSRelease)),hold=std::min(seconds*.35f,3.f),total=hold+std::min(tail,4.f);
  const float kept=.72f*live(h,cSHold),volume=std::min(1.f,.55f+.75f*live(h,cSVolume));
  const auto level=[&](float t){return std::max(expf(-4*std::min(t,hold)/seconds),kept)*expf(-4*std::max(0.f,t-hold)/tail)*volume;};
  // Each pixel is the last one times a fixed step: two exponentials for the whole picture.
  const float dt=total/float(w-1),ringStep=expf(-4*dt/seconds),tailStep=expf(-4*dt/tail);
  const int up=x0+nearest(float(w-1)*hold/total);
  for(const int side:{-1,1}){
    uint8_t* ys=trace(x0,w,color,scale(color,50),mid);if(!ys)return;
    float ringing=1,fading=1;
    for(int i=0;i<w;++i){
      ys[i]=px(mid+side*nearest(float(amp)*std::min(1.f,std::max(ringing,kept)*fading*volume)));
      if(x0+i<up)ringing*=ringStep;else fading*=tailStep;
    }
    seal();
  }
  if(mini)return;
  box(up,r.y+2,1,r.h-4,kGray,Art::Dotted);
  if(up>80)labelRight(up-3,r.y+2,"Key up",kGray);else label(up+3,r.y+2,"Key up",kGray);
  // Where the last key is on it.
  if(vibration(h)<=.01f)return;
  const float now=s->held?std::min(float(s->now-s->onAt)*.001f,hold):hold+float(s->now-s->offAt)*.001f;
  if(now<=total)disc(x0+nearest(float(w-1)*now/total),mid-nearest(float(amp)*std::min(1.f,level(now))),2,kWhite);
}
// The first twelve harmonics as each pickup hears them: one at a harmonic's node hears none of it.
void heroPickups(Host& h,Rect r,uint16_t color,bool mini){
  const int step=mini?4:10,x0=r.x+4,base=r.y+r.h-(mini?1:10),reach=r.h-(mini?2:13);
  const float place[2]={along(live(h,cSLeft)),along(live(h,cSRight))};
  for(int i=0;i<12;++i)for(int side=0;side<2;++side){
    const int tall=1+nearest(float(reach-1)*fabsf(wave(.5f*float(i+1)*place[side])));
    box(x0+step*i+side*(mini?2:4),base-tall,mini?1:3,tall,side?kSoft:color);
  }
  if(mini)return;
  box(r.x+2,base,r.w-4,1,kDim);
  for(const int k:{1,4,8,12}){char text[3];Text(text,sizeof(text)).n(k);labelCentre(x0+step*(k-1)+4,base+2,text,kGray);}
}
// String and Partner side by side: their balance, Partner's pitch and ring, and how the two reach each other.
void heroPartner(Host& h,Rect r,uint16_t color){
  const int x0=r.x+3,w=r.w-6,mid=r.y+r.h/2;
  const float ratio=float(bowRatio(h,0))/float(bowRatio(h,1))*exp2f((live(h,cSPairOffset)*2-1)*2+(live(h,cSPairFine)-.5f)*(1.f/3));
  const float tone=live(h,cSPairTone),ring=1-live(h,cSPairRing),reach=std::min(1.f,5*live(h,cSCoupling)+live(h,cSFeed)),balance=live(h,cSBalance),am=live(h,cSAm);
  // Three cycles of String across the picture, Partner at its ratio, fading by a fixed step a pixel.
  const float fade=expf(-4*ring*ring/float(w-1)),turn=3.f/float(w-1);
  const auto pair=[&](int i,float faded){const float p=float(i)*turn*ratio;return (wave(p)+.22f*tone*wave(3*p))*reach*faded;};
  box(x0,mid,w,1,kDim,Art::Dotted);
  if(uint8_t* ys=trace(x0,w,kSoft)){float faded=1;for(int i=0;i<w;++i,faded*=fade)ys[i]=px(mid-nearest(12*std::min(1.f,2*balance)*pair(i,faded)));seal();}
  if(uint8_t* ys=trace(x0,w,color)){
    float faded=1;
    for(int i=0;i<w;++i,faded*=fade)ys[i]=px(mid-nearest(9*std::min(1.f,2-2*balance)*wave(float(i)*turn)*(1+am*pair(i,faded))));
    seal();
  }
  if(const float feed=live(h,cSFeed);feed>0)disc(x0+nearest(float(w)*along(live(h,cSFeedPoint))),mid,1+nearest(2*feed),kWhite);
}
// The string divided where a finger rests on it: its harmonic and the nodes between.
void heroTouch(Host& h,Rect r,uint16_t color){
  const int x0=r.x+6,w=r.w-12,mid=r.y+r.h/2,amp=r.h/2-5;
  const float n=2+6*live(h,cSTouchPos),touch=live(h,cSTouch);const uint16_t ink=scale(color,90+unsigned(nearest(165*touch)));
  for(const int side:{-1,1}){
    if(uint8_t* ys=trace(x0,w+1,kDark)){for(int i=0;i<=w;++i)ys[i]=px(mid+side*nearest(float(amp)*wave(.5f*float(i)/float(w))));seal();}
    if(uint8_t* ys=trace(x0,w+1,ink)){for(int i=0;i<=w;++i)ys[i]=px(mid+side*nearest(float(amp)*wave(.5f*n*float(i)/float(w))));seal();}
  }
  for(int i=1;i<=int(ceilf(n-.01f))-1;++i)disc(x0+nearest(float(w)*float(i)/n),mid,2,kWhite);
  const int surface=nearest(live(h,cSSurface)*200)-100;
  if(surface)labelRight(r.x+r.w-3,r.y+2,surface<0?"Felt":"Buzz",kGray);
}
// What touches the string: a ball that rattles on it, a mute resting above it, or marbles dropped along it.
void heroContact(Host& h,Rect r,uint16_t color){
  const int x0=r.x+6,w=r.w-12,y=r.y+r.h-14;const BowNow now=bowNow(h);
  const uint16_t lit=scale(kWhite,110+unsigned(nearest(145*live(h,cSStrength))));
  box(x0,y,w,1,color);
  if(now.contact==4){
    const float centre=along(live(h,cSDropCenter)),spread=.45f*live(h,cSDropSpread);
    // Each marble falls on from where it is, so a rate that moves only changes how fast.
    auto& fallen=s->b->fallen;
    fallen+=float(std::min<uint32_t>(s->now-s->b->fallAt,250))*.001f*(.4f+live(h,cSMarbles));fallen-=float(int(fallen));s->b->fallAt=s->now;
    for(int i=0;i<7;++i){
      const float x=std::clamp(centre+float(i-3)*(1.f/3)*spread,.03f,.97f),fall=fmodf(fallen+float(i)*.37f,1.f);
      disc(x0+nearest(float(w)*x),r.y+4+nearest(float(y-r.y-8)*fall),1+(bowKnob(h,MusicalSpi::MarbleHardness)>.5f),lit);
    }
    const int a=x0+nearest(float(w)*std::clamp(centre-spread,0.f,1.f)),b=x0+nearest(float(w)*std::clamp(centre+spread,0.f,1.f));
    box(a,r.y+1,std::max(1,b-a),1,kGray);
  }else if(now.contact==3){
    const int gap=nearest(10*live(h,cSClearance)),tall=5+nearest(5*live(h,cSMass));
    box(x0+w-34,y-2-gap-tall,26,tall,lit);box(x0+w-21,y-2-gap,1,gap+2,kGray,Art::Dotted);
  }else{
    const int radius=3+nearest(5*live(h,cSMass)),gap=nearest(float(16-radius)*live(h,cSClearance)),cx=x0+w-26;
    disc(cx,y-2-radius-gap,radius,lit);box(cx,y-1-gap,1,gap+1,kGray,Art::Dotted);
  }
  label(r.x+3,r.y+r.h-9,h.bow(MusicalSpi::ContactStart)>32767?"Note off":"Note on",kGray);
}
// A wave before and after Drive, as each shape bends it. For the picture only.
float driveShape(unsigned model,float amount,float x){
  const float gain=1+5*amount;
  switch(model){
    case 0:case 3:return squash(gain*x)/squash(gain);
    case 1:case 4:return std::clamp(gain*x,-1.f,1.f);
    case 2:case 5:{const float y=gain*x+1;const float m=y-4*float(int(y*.25f)-(y<0));return m<2?m-1:3-m;}
    case 6:return x<0?.4f*squash(3*gain*x):std::min(1.f,1.3f*x);
    case 7:return 2*fabsf(x)*(.4f+.6f*amount)+x*(1-amount)-.3f*amount;
    default:return (x<0?-1.f:1.f)*std::clamp((fabsf(x)-.3f*(1-amount))*gain,0.f,.8f);
  }
}
void heroDrive(Host& h,Rect r,uint16_t color){
  const int x0=r.x+4,w=r.w-8,mid=r.y+r.h/2,amp=r.h/2-4;const unsigned model=driveModel(h);const float amount=live(h,cSDrive);
  box(x0,mid,w,1,kDim,Art::Dotted);
  if(uint8_t* ys=trace(x0,w,kDim)){for(int i=0;i<w;++i)ys[i]=px(mid-nearest(float(amp)*.8f*wave(2*float(i)/float(w-1))));seal();}
  if(uint8_t* ys=trace(x0,w,color)){
    for(int i=0;i<w;++i)ys[i]=px(mid-nearest(float(amp)*.9f*std::clamp(driveShape(model,amount,.8f*wave(2*float(i)/float(w-1))),-1.f,1.f)));
    seal();
  }
}
// The body's eight resonances, low to high: the bank between the six built in, tuned and mixed as set.
const float kBodyHz[6][8]={{105,196,284,399,538,688,1043,2100},{176,269,408,588,870,1242,1598,2364},{294,445,673,934,1309,1747,2392,3187},
  {146.83f,220,293.66f,440,587.33f,880,1174.66f,1320},{146.83f,174.61f,196,220,261.63f,293.66f,349.23f,440},{294,367,440,514,587,661,734,881}};
void heroBody(Host& h,Rect r,uint16_t color,bool mini){
  const int x0=r.x+(mini?1:4),w=r.w-(mini?2:8),base=r.y+r.h-(mini?1:10),reach=r.h-(mini?3:14);
  const float position=bodyPosition(uint32_t(nearest(live(h,cSBodyMorph)*65535))),mix=live(h,cSBodyMix),tune=exp2f(2*live(h,cSBodyTune)-1);
  const unsigned bank=std::min<unsigned>(unsigned(position),5),next=std::min<unsigned>(bank+1,5);const float blend=position-float(bank);
  const float width=2+6/(1+3*bowKnob(h,BW::BodyDecay));
  const auto xAt=[&](float hz){return nearest(float(w)*std::clamp(log2f(hz*(1.f/50))*(1.f/7),0.f,1.f));};
  uint8_t* ys=trace(x0,w+1,color,scale(color,50),base);if(!ys)return;
  for(int k=0;k<=w;++k)ys[k]=px(base);
  for(unsigned j=0;j<8;++j){
    const float hz=(kBodyHz[bank][j]+(kBodyHz[next][j]-kBodyHz[bank][j])*blend)*tune;const int centre=xAt(hz);
    const float tall=float(reach)*(.25f+.75f*mix)/(1+hz*(1.f/3100));
    for(int k=std::max(0,centre-12);k<=std::min(w,centre+12);++k){const float d=float(k-centre)/width;ys[k]=std::min<uint8_t>(ys[k],px(base-nearest(tall/(1+3*d*d))));}
  }
  seal();
  if(mini)return;
  static const struct { float hz; const char* text; } marks[]={{100,"100"},{400,"400"},{1600,"1.6k"}};
  for(const auto& m:marks)labelCentre(x0+xAt(m.hz),base+2,m.text,kGray);
}
void heroBow(Host& h,unsigned kind,Rect r,uint16_t color,bool mini,bool big){
  switch(kind){
    case hBowString:heroString(h,r,color,mini);break;
    case hBowPartials:heroPartials(h,r,color,mini,big);break;
    case hBowPitch:heroPitch(h,r,color);break;
    case hBowPartner:heroPartner(h,r,color);break;
    case hBowTouch:heroTouch(h,r,color);break;
    case hBowContact:heroContact(h,r,color);break;
    case hBowPickups:heroPickups(h,r,color,mini);break;
    case hBowDrive:heroDrive(h,r,color);break;
    case hBowBody:heroBody(h,r,color,mini);break;
    case hBowRing:heroRing(h,r,color,mini);break;
    default:break;
  }
}
// Named settings sit where they are on the pad; a bow's pad names its corners.
void bowPadMarks(Host& h,unsigned page,Rect r){
  const PresetTable* table=page==BowString?&kPresetTables[1]:page==BowExciter&&!bowNow(h).bowed?&kPresetTables[0]:nullptr;
  if(table){
    // Where each name goes about its mark: right, left, above, or left and level.
    static const char kStrikerSides[]="rurld",kMaterialSides[]="rruLl";
    const char* sides=page==BowString?kMaterialSides:kStrikerSides;
    for(unsigned i=0;i<5;++i){
      const Named& m=table->names[i];const int x=r.x+nearest(float(m.x)*float(r.w-1)*(1.f/65535)),y=r.y+r.h-1-nearest(float(m.y)*float(r.h-1)*(1.f/65535));
      disc(x,y,1,kGray);
      if(sides[i]=='r')label(x+4,y-8,m.name,kGray);else if(sides[i]=='l')labelRight(x-3,y-8,m.name,kGray);else if(sides[i]=='L')labelRight(x-4,y-3,m.name,kGray);
      else if(sides[i]=='d')labelRight(x-3,y+3,m.name,kGray);else labelCentre(x,y-11,m.name,kGray);
    }
    return;
  }
  if(page!=BowExciter)return;
  if(const char* const* words=bowCorners(bowExciter(h))){label(4,27,words[0],kDim);labelRight(123,27,words[1],kDim);label(4,89,words[2],kDim);labelRight(123,89,words[3],kDim);}
}

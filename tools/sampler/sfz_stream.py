#!/usr/bin/env python3
"""Prepare validated, mono, paged HBS2-v3 instruments from an explicit SFZ subset.
SFZ inheritance and WAV smpl loops are interpreted; unsupported behavior fails
closed. Recorded endings are retained. Loop endpoints in SFZ/WAV are inclusive.
"""
import argparse,hashlib,json,math,re,shutil,struct,tempfile,zlib
from pathlib import Path
from piano_bank import read_wav,contained
PAGE=4096;RATE=44100
SUPPORTED={'default_path','sample','lokey','hikey','key','pitch_keycenter','lovel','hivel','volume','pan','tune','transpose','offset','end','loop_mode','loop_start','loop_end','ampeg_attack','ampeg_decay','ampeg_sustain','ampeg_release','ampeg_dynamic','amp_veltrack','cutoff','fil_type','width','seq_length','seq_position','group_label','label_key','label_cc7'}

def note(value):
 try:return float(value)
 except ValueError:
  m=re.fullmatch(r'([a-gA-G])([#b]?)(-?\d+)',value)
  if not m:raise ValueError('Invalid SFZ key: '+value)
  return (int(m[3])+1)*12+{'c':0,'d':2,'e':4,'f':5,'g':7,'a':9,'b':11}[m[1].lower()]+{'':0,'#':1,'b':-1}[m[2]]

def parse(path):
 text=Path(path).read_text(encoding='utf-8-sig');text=re.sub(r'/\*.*?\*/','',text,flags=re.S);text=re.sub(r'//[^\n]*','',text)
 if re.search(r'^\s*#',text,re.M):raise ValueError('SFZ preprocessor is unsupported')
 pattern=r'<[^>]+>|([A-Za-z_][A-Za-z_0-9]*)\s*=\s*(.*?)(?=\s+[A-Za-z_][A-Za-z_0-9]*\s*=|\s*<[^>]+>|$)'
 control={};glob={};master={};group={};region=None;section=None;out=[]
 def finish():
  if region is not None:out.append({**control,**glob,**master,**group,**region})
 for m in re.finditer(pattern,text,re.S):
  if m[0].startswith('<'):
   finish();region=None;section=m[0][1:-1].strip()
   if section=='global':glob={};master={};group={}
   elif section=='master':master={};group={}
   elif section=='group':group={}
   elif section=='region':region={}
   elif section!='control':raise ValueError('Unsupported SFZ header: '+section)
  else:
   key,value=m[1],m[2].strip().strip('"')
   if key not in SUPPORTED:raise ValueError('Unsupported SFZ opcode: '+key)
   target=control if section=='control' else glob if section=='global' else master if section=='master' else group if section=='group' else region
   if target is None:raise ValueError('Opcode outside SFZ section')
   target[key]=value
 finish()
 if not out:raise ValueError('SFZ has no regions')
 for r in out:
  if 'sample' not in r:raise ValueError('SFZ region has no recording')
  if int(r.get('seq_length',1))!=1 or int(r.get('seq_position',1))!=1:raise ValueError('This profile requires exclusive regions; round-robin sequencing is unsupported')
  if r.get('fil_type','lpf_2p')!='lpf_2p':raise ValueError('Unsupported SFZ filter')
  if float(r.get('ampeg_dynamic',1))!=1:raise ValueError('Unsupported SFZ envelope dynamic mode')
  if float(r.get('width',100))!=100:raise ValueError('Unsupported SFZ width')
 return out

def smpl(path):
 with Path(path).open('rb') as f:
  head=f.read(12)
  if len(head)!=12 or head[:4]!=b'RIFF' or head[8:]!=b'WAVE':raise ValueError('Invalid RIFF')
  limit=struct.unpack_from('<I',head,4)[0]+8
  while f.tell()+8<=limit:
   tag,n=struct.unpack('<4sI',f.read(8));at=f.tell()
   if at+n>limit:raise ValueError('Invalid WAV chunk')
   if tag==b'smpl':
    b=f.read(n)
    if n<36:raise ValueError('Truncated smpl chunk')
    count=struct.unpack_from('<I',b,28)[0]
    if count:
     if n<36+count*24:raise ValueError('Truncated smpl loops')
     _,kind,start,end,fraction,plays=struct.unpack_from('<6I',b,36)
     if kind or fraction or plays:raise ValueError('Only forward infinite WAV loops are supported')
     return start,end
   f.seek(at+n+(n&1))
 return None

def hzlog(midi):return round((math.log2(440)+(midi-69)/12)*2**24)
def align(n):return (n+PAGE-1)//PAGE*PAGE

def performance_record(velocity=0):
 b=bytearray(184);b[0]=1;b[1]=velocity
 values=[0,0,2,0,1,65,0,0,0,0,0,90,0,32768,0,0,1,1200,0,16,1,0,2,0]
 struct.pack_into('<24H',b,4,*values)
 struct.pack_into('<32I',b,52,*([1|(100<<2)|(100<<9)|(1<<16)]*32))
 struct.pack_into('<I',b,180,zlib.crc32(b[:180]));return b

def prepare(sfz,destination,name=None,*,shared_zones=False,room=0,dampers=None):
 import numpy as np
 sfz=Path(sfz).resolve();destination=Path(destination)
 if destination.exists():raise ValueError('Destination already exists')
 regions=parse(sfz);assets=[];zones=[];audit=[];peak=0;lookup={};previous_path=None
 for index,r in enumerate(regions):
  path=contained(sfz.parent,(r.get('default_path','')+r['sample']).replace('\\','/'))
  if path!=previous_path:
   audio,rate=read_wav(path);embedded=smpl(path);previous_path=path
  if rate!=RATE:raise ValueError('Streaming preparation requires 44.1 kHz source WAVs')
  source_frames=len(audio);start=int(r.get('offset',0));end=int(r.get('end',source_frames-1))+1
  if not 0<=start<end<=source_frames:raise ValueError('Invalid SFZ trim')
  mode=r.get('loop_mode','loop_continuous' if embedded else 'no_loop')
  if mode not in ['no_loop','loop_continuous','one_shot','loop_sustain']:raise ValueError('Unsupported loop mode')
  loop_start=int(r.get('loop_start',embedded[0] if embedded else start));loop_end=int(r.get('loop_end',embedded[1] if embedded else end-1))+1
  if mode in ['loop_continuous','loop_sustain']:
   if not start<=loop_start<loop_end<=end:raise ValueError('SFZ loop exceeds trimmed recording')
   loop_start-=start;loop_end-=start
  else:loop_start=loop_end=0
  root=note(r.get('pitch_keycenter',r.get('key','60')))
  tune=float(r.get('transpose',0))*100+float(r.get('tune',0))
  if shared_zones:
   if tune!=round(tune) or abs(tune)>1200:raise ValueError('Zone tuning must be integer cents within one octave')
  else:root-=tune/100;tune=0
  low=note(r.get('key',r.get('lokey','0')))-.5;high=note(r.get('key',r.get('hikey','127')))+.5
  vl=max(1,int(r.get('lovel',0)));vh=int(r.get('hivel',127))
  if not -0.5<=low<high<=127.5 or not 1<=vl<=vh<=127:raise ValueError('Invalid note/velocity range')
  maximum=2**((high-root+tune/100+2)/12)
  if maximum>2.000001:raise ValueError('SFZ zone plus +2 bend exceeds the qualified 2x reader envelope')
  attack=float(r.get('ampeg_attack',0));decay=float(r.get('ampeg_decay',0));sustain=float(r.get('ampeg_sustain',100))/100;release=float(r.get('ampeg_release',.001));cutoff=min(20000,float(r.get('cutoff',20000)))
  if not 0<=attack<=10 or not 0<=release<=20 or not 0<=decay<=20 or not 0<=sustain<=1 or not 40<=cutoff<=20000:raise ValueError('Unsupported envelope/filter range')

  veltrack=float(r.get('amp_veltrack',100))
  if not 0<=veltrack<=100 or veltrack!=int(veltrack):raise ValueError('SFZ velocity tracking must be an integer percentage from 0 to 100')
  gain=10**(float(r.get('volume',0))/20);pan=float(r.get('pan',0))/100
  if not -1<=pan<=1:raise ValueError('Invalid pan')
  if shared_zones and gain>=2:raise ValueError('Zone gain exceeds the shared-recording range')
  baked_gain=1 if shared_zones else gain
  key=(str(path),start,end,root,mode,loop_start,loop_end,baked_gain)
  if key not in lookup:
   mono=audio[start:end].mean(axis=1)*baked_gain;lookup[key]=len(assets)
   assets.append(dict(source=str(path.relative_to(sfz.parent)),source_sha256=hashlib.sha256(path.read_bytes()).hexdigest(),root=root,frames=len(mono),loop_start=loop_start,loop_end_exclusive=loop_end,mode=['no_loop','loop_continuous','one_shot','loop_sustain'].index(mode),audio=mono,peak=float(np.max(np.abs(mono))),source_offset=start,source_end_inclusive=end-1,embedded_loop=embedded,sfz_volume_db=0 if shared_zones else float(r.get('volume',0))))
  asset=lookup[key];zone_gain=gain if shared_zones else 1
  peak=max(peak,assets[asset]['peak']*zone_gain)
  damper=dampers.get(low+.5,0) if dampers is not None else 0
  zones.append(dict(asset=asset,low=low,high_exclusive=high,velocity_low=vl,velocity_high=vh,attack=attack,release=release,decay=decay,sustain=sustain,cutoff=cutoff,pan=pan,gain=zone_gain,tune_cents=int(tune),damper=damper,velocity_curve=1 if veltrack==100 else 2 if veltrack==0 else 3+int(veltrack)));audit.append(dict(region=index,sfz=r,asset=asset,maximum_rate_with_bend=maximum))
 for i,z in enumerate(zones):
  for other in zones[:i]:
   if max(z['low'],other['low'])<min(z['high_exclusive'],other['high_exclusive']) and max(z['velocity_low'],other['velocity_low'])<=min(z['velocity_high'],other['velocity_high']):raise ValueError('Overlapping SFZ layers require multiple readers and are unsupported')
 if not 1<=len(assets)<=2048 or len(zones)>4096:raise ValueError('Instrument exceeds directory capacity')
 # Preserve all SFZ layer balances with one instrument-wide gain. No individual
 # sample normalization, tail truncation, or invented sustain loops.
 global_gain=min(1,.9/max(peak,1e-20));pages=sum(align(a['frames']*2)//PAGE for a in assets)
 if pages>65535:raise ValueError('Instrument exceeds the 256 MiB streaming profile')
 base=128+len(assets)*48+len(assets)*16+len(zones)*48;metadata=align(base+pages*4+184);total=metadata+pages*PAGE;meta=bytearray(metadata);struct.pack_into('<IHHIHHHHII',meta,0,0x32534248,3,128,RATE,len(assets),len(assets),len(zones),3,total,metadata);struct.pack_into('<II',meta,40,pages,1);struct.pack_into('<8H',meta,48,1,0,65535,700,20000,0,0,0);label=(name or sfz.stem).encode('ascii');meta[64:64+min(32,len(label))]=label[:32]
 struct.pack_into('<H',meta,62,round(room*65535));meta[127]=int(dampers is not None)
 family=(name or sfz.stem).lower();expressive=any(k in family for k in ['cello','flute sustain','clarinet sustain']);organ='organ' in family;piano=any(k in family for k in ['piano','upright','salamander']);velocity=1 if expressive else 4 if organ else 0
 struct.pack_into('<5H',meta,96,110 if piano else 25 if organ else 80,58982 if piano else 65535,21845,140 if piano else 80 if organ else 150,49151 if expressive else 0)
 if expressive or organ:
  for zone in zones:zone['velocity_curve']=2
 payload=bytearray();checksums=[];asset_manifest=[]
 for i,a in enumerate(assets):
  rng=np.random.default_rng(0x53545200+i);audio=a.pop('audio')*global_gain;a.pop('peak');pcm=np.clip(np.rint(audio*32768+rng.random(len(audio))-rng.random(len(audio))),-32768,32767).astype('<i2').tobytes();offset=metadata+len(payload);struct.pack_into('<IiIIIHHBB',meta,128+i*48,a['frames'],hzlog(a['root']),a['loop_start'],a['loop_end_exclusive'],0,i,1,1,a['mode']);struct.pack_into('<III',meta,128+len(assets)*48+i*16,offset,a['frames'],zlib.crc32(pcm));padded=pcm+bytes(align(len(pcm))-len(pcm));checksums.extend(zlib.crc32(padded[n:n+PAGE]) for n in range(0,len(padded),PAGE));payload+=padded;asset_manifest.append({**a,'offset':offset,'bytes':len(pcm)})
 for i,z in enumerate(zones):
  at=128+len(assets)*64+i*48;struct.pack_into('<iiHHBBBBHh',meta,at,hzlog(z['low']),hzlog(z['high_exclusive'])-1,z['asset'],65535,z['velocity_low'],z['velocity_high'],0,0,min(65535,round(z['gain']*32768)),round(z['pan']*32767));meta[at+20]=z['damper']<<1;struct.pack_into('<HHHB',meta,at+25,round(z['attack']*1000),round(z['release']*1000),round(z['cutoff']),z['velocity_curve']);struct.pack_into('<5H',meta,at+32,round(z['decay']*1000),round(z['sustain']*65535),0,0,100);struct.pack_into('<h',meta,at+46,z['tune_cents'])
 struct.pack_into('<'+str(pages)+'I',meta,base,*checksums);meta[base+pages*4:base+pages*4+184]=performance_record(velocity);struct.pack_into('<I',meta,28,zlib.crc32(meta[128:]));struct.pack_into('<I',meta,32,zlib.crc32(payload));struct.pack_into('<I',meta,36,zlib.crc32(meta[:128]));destination.parent.mkdir(parents=True,exist_ok=True)
 with tempfile.NamedTemporaryFile(dir=destination.parent,prefix=destination.name+'.',delete=False) as f:temporary=Path(f.name);f.write(meta);f.write(payload)
 try:
  verify(temporary);temporary.rename(destination)
 except BaseException:temporary.unlink(missing_ok=True);raise
 gain_description='Per-key gains with shared recordings' if shared_zones else 'Baked SFZ gain'
 manifest=dict(format='HBS2',version=3,name=name or sfz.stem,source_sfz=sfz.name,sfz_sha256=hashlib.sha256(sfz.read_bytes()).hexdigest(),bytes=total,pages=pages,metadata_bytes=metadata,sha256=hashlib.sha256(destination.read_bytes()).hexdigest(),global_gain=global_gain,channels=1,rate=RATE,bend_semitones=2,conversion=gain_description+' and one headroom gain; mono PCM16, deterministic TPDF; full source durations; no invented loops',assets=asset_manifest,zones=zones,regions=audit)
 return manifest

def verify(path):
 with Path(path).open('rb') as f:
  h=f.read(128)
  if len(h)!=128 or struct.unpack_from('<IHHI',h)!=(0x32534248,3,128,RATE):raise ValueError('Invalid streaming header')
  a,l,z,flags,total,metadata=struct.unpack_from('<4HII',h,12);pages,mode=struct.unpack_from('<II',h,40);hc=bytearray(h);hc[36:40]=bytes(4)
  mixed_mode=mode&0x80000000 and mode&1 and not mode&0x60000000 and all((mode>>(1+7*i))&127<=(127 if i==3 else 121) for i in range(4))
  if flags not in (3,7) or (mode!=1 and not mixed_mode) or not 1<=a<=2048 or l!=a or not 1<=z<=4096 or not 1<=pages<=65535 or metadata!=align(128+a*48+l*16+z*48+pages*4+184+((z+1)*64 if flags&4 else 0)) or total!=metadata+pages*PAGE or total!=Path(path).stat().st_size or zlib.crc32(hc)!=struct.unpack_from('<I',h,36)[0]:raise ValueError('Invalid header bounds/CRC')
  f.seek(0);m=f.read(metadata)
  if zlib.crc32(m[128:])!=struct.unpack_from('<I',h,28)[0]:raise ValueError('Invalid metadata CRC')
  base=128+a*48+l*16+z*48;crc=0
  for i in range(pages):
   b=f.read(PAGE)
   if len(b)!=PAGE or zlib.crc32(b)!=struct.unpack_from('<I',m,base+i*4)[0]:raise ValueError('PCM page CRC failed')
   crc=zlib.crc32(b,crc)
  if crc!=struct.unpack_from('<I',h,32)[0]:raise ValueError('Payload CRC failed')
 return True

if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('operation',choices=['prepare','verify']);p.add_argument('source',type=Path);p.add_argument('destination',type=Path,nargs='?');p.add_argument('--name');a=p.parse_args()
 if a.operation=='verify':verify(a.source);print('Verified',a.source)
 else:print(json.dumps(prepare(a.source,a.destination,a.name),indent=2))

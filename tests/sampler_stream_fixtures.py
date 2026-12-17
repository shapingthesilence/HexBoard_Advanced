"""Dependency-free deterministic paged fixtures for the production player tests."""
import math,struct,sys,zlib
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools/sampler'))
from sfz_stream import verify,performance_record

def create(root):
 root=Path(root);page=4096;assets=16;frames=44100*12;pages_per=(frames*2+page-1)//page;pages=assets*pages_per;base=128+assets*112;metadata=(base+pages*4+184+4095)&~4095;total=metadata+pages*page
 meta=bytearray(metadata);struct.pack_into('<IHHI4HII',meta,0,0x32534248,3,128,44100,assets,assets,assets,3,total,metadata);struct.pack_into('<II',meta,40,pages,1);struct.pack_into('<8H',meta,48,1,0,65535,700,20000,0,0,0);meta[64:80]=b'Streaming stress'
 struct.pack_into('<5H',meta,96,80,65535,21845,150,0)
 # Constant repeating sine for deterministic byte-for-byte resident/stream equivalence.
 cycle=struct.pack('<441h',*(round(math.sin(n*2*math.pi*4/441)*10000) for n in range(441)));pcm=(cycle*((frames+440)//441))[:frames*2];payload=pcm+bytes(pages_per*page-len(pcm));checksums=[]
 for a in range(assets):
  offset=metadata+a*len(payload);loopStart,loopEnd,mode=(44100,110250,3) if a==0 else (0,0,0)
  struct.pack_into('<IiIIIHHBB',meta,128+a*48,frames,round(math.log2(440)*2**24),loopStart,loopEnd,0,a,1,1,mode);struct.pack_into('<III',meta,128+assets*48+a*16,offset,frames,zlib.crc32(pcm));at=128+assets*64+a*48;struct.pack_into('<iiHHBBBBHh',meta,at,0,16*2**24,a,a,1,127,0,0,32768,0);struct.pack_into('<HHHB',meta,at+25,1,700,20000,1);struct.pack_into('<5H',meta,at+32,65535,65535,0,0,100);checksums.extend(zlib.crc32(payload[i:i+page]) for i in range(0,len(payload),page))
 struct.pack_into('<'+str(pages)+'I',meta,base,*checksums);meta[base+pages*4:base+pages*4+184]=performance_record();struct.pack_into('<I',meta,28,zlib.crc32(meta[128:]));struct.pack_into('<I',meta,32,zlib.crc32(payload*assets));struct.pack_into('<I',meta,36,zlib.crc32(meta[:128]));file=root/'stream.hbs';file.write_bytes(meta+payload*assets);verify(file)
 limited=bytearray(file.read_bytes());limited[106]=14;limited[107]=3;limited[36:40]=bytes(4);struct.pack_into('<I',limited,36,zlib.crc32(limited[:128]));(root/'stream-voices.hbs').write_bytes(limited)
 bad=bytearray(file.read_bytes());bad[metadata+100]^=1;(root/'stream-bad.hbs').write_bytes(bad)
 # Stereo uses a distinct right channel, interleaved per frame; every asset
 # remains larger than the page cache and sustains the same independent voices.
 stereo_pcm=b''.join(struct.pack('<hh',struct.unpack_from('<h',pcm,i)[0],-struct.unpack_from('<h',pcm,i)[0]) for i in range(0,len(pcm),2));stereo_payload=stereo_pcm+bytes((-len(stereo_pcm))%page);stereo_pages=assets*len(stereo_payload)//page;stereo_meta_size=(base+stereo_pages*4+184+4095)&~4095;stereo_meta=bytearray(stereo_meta_size);stereo_meta[:base]=meta[:base];struct.pack_into('<II',stereo_meta,20,stereo_meta_size+stereo_pages*page,stereo_meta_size);struct.pack_into('<I',stereo_meta,40,stereo_pages)
 for a in range(assets):
  stereo_meta[128+a*48+24]=2;struct.pack_into('<I',stereo_meta,128+assets*48+a*16,stereo_meta_size+a*len(stereo_payload));struct.pack_into('<I',stereo_meta,128+assets*48+a*16+8,zlib.crc32(stereo_pcm))
 checks=[zlib.crc32(stereo_payload[i:i+page]) for i in range(0,len(stereo_payload),page)]*assets;struct.pack_into('<'+str(stereo_pages)+'I',stereo_meta,base,*checks);stereo_meta[base+stereo_pages*4:base+stereo_pages*4+184]=performance_record();struct.pack_into('<I',stereo_meta,28,zlib.crc32(stereo_meta[128:]));struct.pack_into('<I',stereo_meta,32,zlib.crc32(stereo_payload*assets));stereo_meta[36:40]=bytes(4);struct.pack_into('<I',stereo_meta,36,zlib.crc32(stereo_meta[:128]));(root/'stream-stereo.hbs').write_bytes(stereo_meta+stereo_payload*assets);verify(root/'stream-stereo.hbs')
 print('Streaming fixtures: 16 independent recordings, > 16 MiB, sustain loop with recorded tail, per-page CRC corruption.')
if __name__=='__main__':create(sys.argv[1])

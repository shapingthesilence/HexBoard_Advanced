import assert from 'node:assert/strict';
import {mkdir,writeFile} from 'node:fs/promises';
import {preparePatch as prepareAdvanced,downsample,resample,wav,crc32,rate} from '../tools/sampler/prepare.mjs';
const preparePatch=input=>prepareAdvanced({storage:'resident',...input});
const directory=process.argv[2];if(directory)await mkdir(directory,{recursive:true});
const sine=(frames,hz)=>Float32Array.from({length:frames},(_,i)=>.6*Math.sin(2*Math.PI*hz*i/rate));
const spectrum=(signal,hz)=>{let re=0,im=0;for(let n=0;n<signal.length;n++){const a=2*Math.PI*hz*n/rate;re+=signal[n]*Math.cos(a);im+=signal[n]*Math.sin(a);}return 2*Math.hypot(re,im)/signal.length;};
assert.equal(crc32(new TextEncoder().encode('123456789')),0xcbf43926);
const low=downsample([sine(32768,440)])[0],high=downsample([sine(32768,19000)])[0];
assert.equal(low.length,16384);
assert(spectrum(low.subarray(256,-256),880)>.59);
let energy=0;for(const x of high.subarray(256,-256))energy+=x*x;
assert(Math.sqrt(energy/(high.length-512))<.00001,'Offline pruning must reject the upper band.');
const odd=sine(4097,128*rate/4097),periodic=downsample([odd],true)[0];
assert.equal(periodic.length,2049);
// A periodic level must have exactly 128 cycles in its new frame count.
assert(spectrum(periodic,128*rate/periodic.length)>.59,'Odd loop length must preserve cycle count.');
const converted=resample([sine(4410,440)],48000);assert.equal(converted[0].length,4052);
assert.throws(()=>wav(new ArrayBuffer(8)),/complete/);
// WAVE_FORMAT_EXTENSIBLE PCM24, as used by the public-domain KW piano.
const extended=new ArrayBuffer(80),ev=new DataView(extended),eb=new Uint8Array(extended);
for(const [at,tag] of [[0,'RIFF'],[8,'WAVE'],[12,'fmt '],[60,'data']])eb.set(new TextEncoder().encode(tag),at);
ev.setUint32(4,72,true);ev.setUint32(16,40,true);ev.setUint16(20,65534,true);ev.setUint16(22,2,true);ev.setUint32(24,44100,true);ev.setUint32(28,264600,true);ev.setUint16(32,6,true);ev.setUint16(34,24,true);ev.setUint16(36,22,true);ev.setUint16(38,24,true);ev.setUint32(40,3,true);ev.setUint16(44,1,true);eb.set([0,0,0,0,16,0,128,0,0,170,0,56,155,113],46);ev.setUint32(64,12,true);eb[70]=64;eb[73]=192;
const ew=wav(extended);assert.equal(ew.channels.length,2);assert.equal(ew.channels[0][0],.5);assert.equal(ew.channels[1][0],-.5);
eb[59]^=1;assert.throws(()=>wav(extended),/extensible/);
await assert.rejects(preparePatch({assets:[{channels:[Float32Array.of(NaN,0,0,0)],rate,rootMidi:60}]}),/[Ii]nvalid/);
const packet=await preparePatch({name:'Sine loop',assets:[{name:'sine',channels:[sine(44100,440)],rate,rootMidi:69,mode:1}],settings:{attack:2,release:100,cutoff:19000,pressure:0}});
const view=new DataView(packet.bytes.buffer);assert.equal(view.getUint32(0,true),0x32534248);assert.equal(view.getUint32(20,true),packet.bytes.length);
assert(packet.sourceBytes*2<packet.bytes.length);assert(packet.bytes.length<packet.sourceBytes*2+12000);
const paged=await prepareAdvanced({name:'Flash loop',storage:'streaming',assets:[{channels:[sine(44100,440)],rate,rootMidi:69,mode:1}],zones:[{asset:0,lowMidi:68,highMidi:70,motion:{source:1,filter:100}}]});
assert(paged.streaming);
if(directory){
  await writeFile(`${directory}/paged-small.hbs`,paged.bytes);
  await writeFile(`${directory}/progressive.hbs`,(await preparePatch({name:'Progressive roots',assets:[{channels:[sine(44100,261.625565)],rate,rootMidi:60,mode:1},{channels:[sine(44100,523.25113)],rate,rootMidi:72,mode:1}],zones:[{asset:0,lowMidi:0,highMidi:65},{asset:1,lowMidi:65.01,highMidi:127}],settings:{attack:2,release:100,cutoff:19000,pressure:0}})).bytes);
  await writeFile(`${directory}/motion.hbs`,(await preparePatch({name:'Motion contract',dynamicJi:{movement:1,drift:4,leader:2,purity:65,glideMs:450,purityRoutes:[0,-300,0,0],glideRoutes:[0,0,0,1000],shareComma:true},motion:{vibratoDepth:35,vibratoRate:6,source:1,attack:500,release:350,pitch:200,filter:1200,lfoRate:3,lfoPitch:20,lfoFilter:500,lfoVolume:3},assets:[{channels:[sine(44100,440)],rate,rootMidi:69,mode:1}],zones:[{asset:0,lowMidi:68,highMidi:70,resonance:2,fixedVelocity:90}],settings:{space:.2,roomDecay:3000,roomTone:.2,roomWidth:0}})).bytes);
  const damaged=packet.bytes.slice();damaged[view.getUint32(128+48,true)+10]^=1;await writeFile(`${directory}/bad-pcm.hbs`,damaged);
  // A sound with its own effects rack, behind every other record: EQ then Reverb, the Reverb's amount changed,
  // one volume step changed, and a connection at each end of the rack's table.
  {const values=[[20000,16000,0,0],[41000,48589,35535,65535],[26214,35000,6000,47],[18000,22000,18000,0],[0,32768,32768,18000],[65535,10196,65535,0],[32768,52000,0,32768],[32768,32768,27626,32768],[41285,65535,0,0],[30583,45254,65535,0],[35208,32768,21928,32768],[39643,21928,41285,0],[29618,29618,0,0],[0,23200,16384,0],[39079,26000,16384,32768],[0,0,0,0]];
   const steps=Array.from({length:16},(_,i)=>i===3?1234:i%2?0:65535),routes=Array(168).fill(0);routes[0]=6000;routes[167]=-4000;
   const made=await preparePatch({name:'Rack contract',dynamicJi:{movement:1,drift:4,leader:2,purity:65,glideMs:450,purityRoutes:[0,-300,0,0],glideRoutes:[0,0,0,1000],shareComma:true},motion:{vibratoDepth:35,vibratoRate:6},rack:{order:[7,2],values,steps,routes},playback:{voices:12,tails:4},assets:[{channels:[sine(44100,440)],rate,rootMidi:69,mode:1}],settings:{attack:2}});
   assert.equal(new DataView(made.bytes.buffer).getUint16(18,true)&16,16);
   await writeFile(`${directory}/rack.hbs`,made.bytes);}
  // Groups that do more than silence themselves, in the section of further records: a closed hi-hat nothing cuts,
  // the open one it cuts, a group past the sixteenth, and a region with none. A record no firmware knows rides along;
  // the same file with that record marked as one that must be understood is for later firmware only.
  {const hit={channels:[sine(4410,440)],rate,rootMidi:69,mode:2},zones=[{asset:0,lowMidi:41.5,highMidi:42.5,choke:1,cutBy:0},{asset:0,lowMidi:45.5,highMidi:46.5,choke:2,cutBy:1},{asset:0,lowMidi:48.5,highMidi:49.5,choke:200},{asset:0,lowMidi:50.5,highMidi:51.5}];
   for(const [name,storage,flags] of [['groups','resident',0],['groups-paged','streaming',0],['newer','resident',1]]){
    const made=await prepareAdvanced({name:'Groups',storage,assets:[hit],zones,more:[{label:'z',version:3,flags,body:Uint8Array.of(9,8,7,6,5)}]});
    assert.equal(new DataView(made.bytes.buffer).getUint16(18,true)&32,32);
    await writeFile(`${directory}/${name}.hbs`,made.bytes);}
   // Every group silencing only itself needs no further record, and plays on firmware from before them.
   assert.equal(new DataView((await preparePatch({assets:[hit],zones:zones.map(z=>({...z,choke:Math.min(z.choke??0,16),cutBy:undefined}))})).bytes.buffer).getUint16(18,true)&32,0);}
  // Regions that fall straight in decibels: their 100 dB times ride in a falls record, and their own records
  // hold the nearest curved stages for firmware that does not read it. One region is left as it was.
  {const tone={channels:[sine(44100,440)],rate,rootMidi:69,mode:0},
    zones=[{asset:0,lowMidi:-.5,highMidi:59.5,straight:true,decay:4000,sustain:.1,release:2000},{asset:0,lowMidi:59.5,highMidi:71.5,decay:300,sustain:.5,release:200},{asset:0,lowMidi:71.5,highMidi:127.5,straight:true,decay:0,sustain:1,release:45000}];
   for(const [name,storage] of [['falls','resident'],['falls-paged','streaming']]){
    const made=await prepareAdvanced({name:'Falls',storage,assets:[tone],zones,settings:{decayShape:-.74,releaseShape:-.74}});
    assert.equal(new DataView(made.bytes.buffer).getUint16(18,true)&32,32);
    await writeFile(`${directory}/${name}.hbs`,made.bytes);}}
  // A kit whose keys hold several sounds: key 6 a soft and a hard hit by velocity, key 10 three takes that play in turn,
  // key 12 one sound. Each key's sounds are regions on that key alone.
  {const hit=(hz)=>({channels:[sine(2205,hz)],rate,rootMidi:69,mode:2}),pad=(asset,key,more={})=>({asset,key,lowMidi:0,highMidi:127,fixed:true,color:'#658eda',...more});
   const made=await prepareAdvanced({name:'Layered kit',storage:'streaming',assets:[220,330,440,550,660,770].map(hit),
    zones:[pad(0,5,{velocityLow:1,velocityHigh:63}),pad(1,5,{velocityLow:64,velocityHigh:127}),pad(2,9),pad(3,9,{roundRobin:1}),pad(4,9,{roundRobin:2}),pad(5,11)]});
   await writeFile(`${directory}/layered-kit.hbs`,made.bytes);}
  await writeFile(`${directory}/kit.hbs`,(await preparePatch({name:'Mapped kit',assets:[{channels:[sine(44100,440)],rate,rootMidi:69,mode:1}],zones:[{asset:0,key:132,fixed:true,color:'#dd6633'}],settings:{attack:2,cutoff:19000,pressure:0}})).bytes);
  await writeFile(`${directory}/sine.hbs`,packet.bytes);
  await writeFile(`${directory}/companion.hbs`,(await preparePatch({name:'Piano accessories',assets:[{channels:[sine(44100,440)],rate,rootMidi:69,mode:0}],settings:{attack:2,sustain:1,pressure:0,pianoDamper:1}})).bytes);
  await writeFile(`${directory}/voices.hbs`,(await preparePatch({name:"Two voices",playback:{voices:2,tails:1},assets:[{channels:[sine(44100,440)],rate,rootMidi:69,mode:1}],settings:{attack:2,release:500}})).bytes);
  await writeFile(`${directory}/bright.hbs`,(await preparePatch({assets:[{channels:[sine(44100,19000)],rate,rootMidi:69,mode:1}],settings:{attack:2,cutoff:19000,pressure:0}})).bytes);
  await writeFile(`${directory}/slow.hbs`,(await preparePatch({assets:[{channels:[sine(44100,16000)],rate,rootMidi:69,mode:1}],settings:{attack:2,cutoff:19000,pressure:0}})).bytes);
  await writeFile(`${directory}/odd.hbs`,(await preparePatch({name:'Odd loop',assets:[{channels:[odd,Float32Array.from(odd,x=>-x)],rate,rootMidi:69+12*Math.log2((128*rate/4097)/440),mode:1}],settings:{attack:2,release:100,cutoff:19000,pressure:0}})).bytes);
  for(const [name,hz] of [['stereo-bright',19000],['stereo-slow',16000]]){const left=sine(44100,hz);await writeFile(`${directory}/${name}.hbs`,(await preparePatch({assets:[{channels:[left,Float32Array.from(left,x=>-x)],rate,rootMidi:69,mode:1}],settings:{attack:2,cutoff:19000,pressure:0}})).bytes);}
  const bad=packet.bytes.slice();bad[bad.length-12]^=1;await writeFile(`${directory}/bad.hbs`,bad);
}
console.log('Sampler preparation: CRC, pruning, stereo/odd periodic lengths, rate conversion, validation and HBS2 fixtures passed.');

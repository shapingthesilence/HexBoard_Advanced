import {resolve} from 'node:path';import {pathToFileURL} from 'node:url';import {existsSync,writeFileSync} from 'node:fs';
const repo=resolve(process.env.WEB_SOURCE??'../HexBoard'),web=existsSync(resolve(repo,'src/advanced/synth/wavetable/prepare.mjs'))?repo:resolve(repo,'web');
const {prepareTable}=await import(pathToFileURL(resolve(web,'src/advanced/synth/wavetable/prepare.mjs')));
const n=2048,frames=33,bytes=new Uint8Array(44+n*frames*4),v=new DataView(bytes.buffer);const text=(at,s)=>[...s].forEach((c,i)=>bytes[at+i]=c.charCodeAt(0));text(0,'RIFF');v.setUint32(4,bytes.length-8,true);text(8,'WAVEfmt ');v.setUint32(16,16,true);v.setUint16(20,3,true);v.setUint16(22,1,true);v.setUint32(24,44100,true);v.setUint32(28,176400,true);v.setUint16(32,4,true);v.setUint16(34,32,true);text(36,'data');v.setUint32(40,bytes.length-44,true);
for(let f=0;f<frames;f++)for(let i=0;i<n;i++)v.setFloat32(44+4*(f*n+i),.8*Math.cos(2*Math.PI*i/n)+.2*f/(frames-1)*Math.sin(6*Math.PI*i/n),true);
writeFileSync(process.argv[2],prepareTable(bytes).bytes);

if(process.argv[3])writeFileSync(process.argv[3],bytes);

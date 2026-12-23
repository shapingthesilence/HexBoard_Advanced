// Prices the sounds dsp_budget_test.cpp wrote with Sync's estimate. The board
// and Sync must agree on every one.
import {readFileSync} from 'node:fs';import {registerHooks} from 'node:module';import {resolve} from 'node:path';import {pathToFileURL} from 'node:url';
// Node runs Sync's TypeScript as it is, but wants an attribute on JSON imports.
registerHooks({load:(url,context,next)=>url.endsWith('.json')?{format:'module',shortCircuit:true,source:`export default ${readFileSync(new URL(url),'utf8')}`}:next(url,context)});
const synth=resolve(process.env.WEB_SOURCE??'../HexBoard','web/src/advanced/synth'),load=name=>import(pathToFileURL(resolve(synth,name)));
const {wavetableCost,physicalCost}=await load('dspBudget.ts'),{wavetableFromWords}=await load('wavetableSchema.ts');
const sounds=JSON.parse(readFileSync(process.argv[2],'utf8')),rows=(v,n)=>Array.from({length:v.length/n},(_,i)=>v.slice(i*n,i*n+n));
let wrong=0;
for(const [i,s] of sounds.entries()){
 const effects={order:s.order,values:rows(s.values,4),routes:s.rackRoutes,steps:[]};
 const us=s.words?wavetableCost({...wavetableFromWords(s.words),effects}).us:physicalCost({parameters:s.parameters,routes:s.routes,tiltRoutes:s.tilt,controllerRoutes:s.controllers,matrix:s.matrix,
  modulation:{settings:s.settings,routes:s.modulation},effects,mono:{flags:s.mono?2:0,glideMs:0},sample:{enabled:!!s.sample,frames:s.sample?[0]:[]}}).us;
 if(us!==s.us&&++wrong<=5)console.error(`${s.words?'Wavetable':'Physical Strings'} sound ${i}: the board says ${s.us} µs, Sync ${us}`);
}
if(wrong)throw Error(`${wrong} of ${sounds.length} sounds are priced differently. Change src/synth/dsp_budget.h and Sync's dspBudget.ts together.`);
console.log(`Sync prices all ${sounds.length} sounds as the board does`);

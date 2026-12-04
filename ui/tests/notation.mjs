import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/notation.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
export const N = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
export const note = (id, pitch, startBeat, lengthBeats) => ({id,pitch,startBeat,lengthBeats,velocity:90});
export const score = (notes, options={}, meter=[{beat:0,numerator:4,denominator:4}], key={root:0,mode:'major'}, offset=0) => N.toScore(notes,meter,key,offset,{staves:'treble',grid:'1/8',...options});
const events = s => s.staves[0].measures.flatMap(m=>m.voices[0].events).filter(e=>e.kind==='chord');
function check(name, fn) { fn(); console.log('notation: '+name); }
check('syncopation ties, bar ties, aligned half',()=>{
 let e=events(score([note('a',60,1.5,1)])); assert.deepEqual(e.map(e=>e.durationTicks),[48,48]); assert.deepEqual(e[0].ties,['a']);
 e=events(score([note('a',60,3.5,1)])); assert.equal(e.length,2); assert.ok(e[1].notes[0].tieStop);
 e=events(score([note('a',60,2,2)])); assert.equal(e.length,1); assert.equal(e[0].durations[0].value,'h');
});
check('compound beams and dotted quarter',()=>{
 const meter=[{beat:0,numerator:6,denominator:8}];
 const s=score(Array.from({length:6},(_,i)=>note('n'+i,60,i/2,.5)),{},meter);
 assert.deepEqual(s.staves[0].measures[0].beams.map(b=>b.eventIndices),[[0,1,2],[3,4,5]]);
 assert.deepEqual(events(score([note('a',60,0,1.5)],{},meter))[0].durations,[{value:'q',dots:1}]);
});
check('auto triplets and 30ms timing errors',()=>{
 for (const jitter of [-.06,0,.06]) {
  const s=score([0,1,2].map(i=>note('t'+i,60,Math.max(0,i/3+jitter),1/3)),{grid:'auto'});
  const es=events(s); assert.deepEqual(es.map(e=>e.startTick),[0,32,64]); assert.ok(es.every(e=>e.tuplet));
 }
 const es=events(score([0,.5,1,1.5].map((b,i)=>note('s'+i,60,b+.06,.5)),{grid:'auto'})); assert.deepEqual(es.map(e=>e.startTick),[0,48,96,144]);
});
check('two voices and nearest third voice source retention',()=>{
 const s=score([note('long',72,0,4),note('short',60,0,1),note('third',62,.5,2)]);
 assert.equal(s.staves[0].measures[0].voices.length,2);
 assert.deepEqual(s.staves[0].measures[0].voices.map(v=>v.stem),['up','down']);
 assert.ok(s.staves[0].measures.flatMap(m=>m.voices.flatMap(v=>v.events)).some(e=>e.sourceIds.includes('third')));
});
check('grand staff chord split',()=>{
 const s=score([note('lo',48,0,1),note('hi',72,0,1)],{staves:'grand'});
 assert.deepEqual(s.staves.map(s=>s.measures[0].voices[0].events[0].sourceIds),[['hi'],['lo']]);
});
check('key spelling major/minor and accidental persistence',()=>{
 assert.equal(N.keyFifths({root:3,mode:'major'}),-3); assert.equal(N.keyFifths({root:9,mode:'major'}),3); assert.equal(N.keyFifths({root:9,mode:'minor'}),0);
 assert.deepEqual(N.spellPitch(63,-3),{step:'E',alter:-1,octave:4}); assert.equal(N.spellPitch(66,3).step,'F');
 assert.deepEqual([61,63,66,68,70].map(p=>N.spellPitch(p,0).step),['C','E','F','A','B']);
 const es=events(score([note('a',61,0,.5),note('b',61,1,.5),note('c',60,2,.5)]));
 assert.deepEqual(es.map(e=>e.notes[0].accidental),[1,undefined,0]);
 const tied=events(score([note('a',61,3.5,1)])); assert.equal(tied[1].notes[0].accidental,undefined);
});
check('empty measure and exact voice totals and source round trip',()=>{
 assert.ok(score([]).staves[0].measures[0].voices[0].events[0].measureRest);
 const input=[note('a',60,0,9),note('b',64,1.5,1),note('c',48,8,.5)], saved=JSON.stringify(input);
 const s=score(input,{staves:'grand'}); const found=new Set();
 for(const staff of s.staves) for(const m of staff.measures) for(const v of m.voices) {
  assert.equal(v.events.reduce((n,e)=>n+e.durationTicks,0),m.durationTicks);
  for(const e of v.events) for(const id of e.sourceIds) found.add(id);
 }
 assert.deepEqual([...found].sort(),['a','b','c']); assert.equal(JSON.stringify(input),saved);
 assert.ok(events(s).filter(e=>e.sourceIds.includes('a')).every(e=>e.notes.some(n=>n.sourceIds.includes('a'))));
});
check('offset padding, meter map and explicit grids',()=>{
 const s=score([note('a',60,0,1)],{},[{beat:0,numerator:4,denominator:4}],{root:0,mode:'major'},1.5);
 assert.equal(s.staves[0].measures[0].durationTicks,384); assert.equal(events(s)[0].startTick,144);
 const m=score([note('a',60,0,7)],{},[{beat:0,numerator:4,denominator:4},{beat:4,numerator:3,denominator:4}]);
 assert.deepEqual(m.staves[0].measures.map(m=>m.durationTicks),[384,288]);
 for (const grid of ['1/4','1/8','1/16','1/32','1/8T','1/16T']) {
  const s=score([note('a',60,0,1)],{grid});
  for(const m of s.staves[0].measures) assert.equal(m.voices[0].events.reduce((n,e)=>n+e.durationTicks,0),384);
 }
});
check('display cleaning and mixed per-beat auto grid',()=>{
 const ns=[note('a',60,0,.75),note('b',62,1,1)];
 assert.equal(events(score(ns,{grid:'1/16',clean:true}))[0].durationTicks,72);
 const close=[note('a',60,0,.875),note('b',62,1,1)];
 assert.equal(events(score(close,{grid:'1/16',clean:true}))[0].durationTicks,96);
 const mixed=score([note('a',60,0,1/3),note('b',60,1/3,1/3),note('c',60,2/3,1/3),note('d',60,1,.5),note('e',60,1.5,.5)],{grid:'auto'});
 const es=events(mixed); assert.ok(es.slice(0,3).every(e=>e.tuplet)); assert.ok(es.slice(3).every(e=>!e.tuplet));
});
check('triplet rests complete a beat and chromatic naturals',()=>{
 const s=score([note('a',60,0,1/3)],{grid:'1/8T'});
 assert.deepEqual(s.staves[0].measures[0].voices[0].events.slice(0,3).map(e=>e.durationTicks),[32,32,32]);
 assert.deepEqual(N.spellPitch(60,3),{step:'C',alter:0,octave:4});
 assert.deepEqual(N.spellPitch(71,-3),{step:'B',alter:0,octave:4});
});
check('odd-meter beam grouping',()=>{
 for(const [num,groups] of [[5,[3,2]],[7,[2,2,3]]]) {
  const s=score(Array.from({length:num},(_,i)=>note('n'+i,60,i/2,.5)),{},[{beat:0,numerator:num,denominator:8}]);
  assert.deepEqual(s.staves[0].measures[0].beams.map(b=>b.eventIndices.length),groups);
 }
});
check('key-dependent chromatic spelling and minor signatures',()=>{
 assert.equal(N.spellPitch(61,-3).step,'D'); assert.equal(N.spellPitch(63,3).step,'D');
 for(const [root,fifths] of [[0,-3],[2,-1],[4,1],[6,3],[7,-2],[11,2]]) assert.equal(N.keyFifths({root,mode:'minor'}),fifths);
});
check('half-grid cleaning can be disabled',()=>{
 const ns=[note('a',60,0,1/3),note('b',62,1/3,1/3),note('c',64,2/3,2/3),note('d',65,1.5,.5),note('end-grid',67,1+5/6,1/6)];
 // A sixteenth-triplet onset in beat two keeps c's end on that beat's triplet grid.
 const total=(s,id)=>s.staves[0].measures.flatMap(m=>m.voices.flatMap(v=>v.events)).filter(e=>e.sourceIds.includes(id)).reduce((n,e)=>n+e.durationTicks,0);
 assert.equal(total(score(ns,{grid:'auto',clean:false}),'c'),64);
 assert.equal(total(score(ns,{grid:'auto',clean:true}),'c'),80);
});
// Exact snapshots include local onset, integer duration, glyph, tuplet brackets and per-note ties.
const eventSnapshot = v => v.events.map(e => ({
 start:e.startTick, ticks:e.durationTicks, pitches:e.notes.map(n=>n.pitch),
 duration:e.durations[0], tuplet:e.tuplet ?? null,
 ties:e.notes.map(n=>[n.tieStop,n.tieStart]),
}));
const expectedEvent = (start,ticks,pitches,value,dots=0,triplet=null,ties=pitches.map(()=>[false,false])) =>
 ({start,ticks,pitches,duration:{value,dots},tuplet:triplet,ties});
const tripletMark = (group,start,stop) => ({actual:3,normal:2,group,start,stop});
check('real clip: local triplets, independent end grid and aligned half',()=>{
 const input=[[48,8,3.5],[52,8,3.5],[55,8,3.5],[69,8,1/3],[71,8+1/3,1/3],[72,8+2/3,1/3],[74,9,1],[76,10,2]].map(([p,s,l],i)=>note('real'+i,p,s,l));
 const s=score(input,{grid:'auto',staves:'grand',lengthBeats:16});
 assert.equal(s.staves[0].measures.length,4,'keep clip length rest padding');
 assert.deepEqual(eventSnapshot(s.staves[0].measures[2].voices[0]),[
  expectedEvent(0,32,[69],'8',0,tripletMark(8,true,false)),
  expectedEvent(32,32,[71],'8',0,tripletMark(8,false,false)),
  expectedEvent(64,32,[72],'8',0,tripletMark(8,false,true)),
  expectedEvent(96,96,[74],'q'), expectedEvent(192,192,[76],'h'),
 ]);
 assert.deepEqual(eventSnapshot(s.staves[1].measures[2].voices[0]),[
  expectedEvent(0,288,[55,52,48],'h',1,null,[[false,true],[false,true],[false,true]]),
  expectedEvent(288,48,[55,52,48],'8',0,null,[[true,false],[true,false],[true,false]]),
  expectedEvent(336,48,[],'8'),
 ]);
});
check('same staff: held whole chord in voice two under triplet melody',()=>{
 const s=score([note('lo',48,0,4),note('mid',52,0,4),note('hi',55,0,4),...Array.from({length:3},(_,i)=>note('mel'+i,72+i,i/3,1/3))],{grid:'auto'});
 assert.deepEqual(eventSnapshot(s.staves[0].measures[0].voices[1]),[expectedEvent(0,384,[55,52,48],'w')]);
 assert.deepEqual(eventSnapshot(s.staves[0].measures[0].voices[0]),[
  expectedEvent(0,32,[72],'8',0,tripletMark(0,true,false)),
  expectedEvent(32,32,[73],'8',0,tripletMark(0,false,false)),
  expectedEvent(64,32,[74],'8',0,tripletMark(0,false,true)),
  expectedEvent(96,96,[],'q'), expectedEvent(192,192,[],'h'),
 ]);
});
check('triplet-only bar exact events',()=>{
 const s=score(Array.from({length:12},(_,i)=>note('trip'+i,72,i/3,1/3)),{grid:'auto'});
 assert.deepEqual(eventSnapshot(s.staves[0].measures[0].voices[0]),Array.from({length:12},(_,i)=>expectedEvent(i*32,32,[72],'8',0,tripletMark(Math.floor(i/3),i%3===0,i%3===2))));
});
check('recorded and overlapping notes never fail and fill every bar',()=>{
 // Regression: humanised timing, triplet onsets ending in straight beats and overlapping
 // notes in one voice used to throw "Unrepresentable tick" and crash the score panel.
 let seed=7; const rnd=()=>{seed=(seed*16807)%2147483647; return seed/2147483647;};
 const meters=[[{beat:0,numerator:4,denominator:4}],[{beat:0,numerator:3,denominator:4}],[{beat:0,numerator:6,denominator:8}],[{beat:0,numerator:7,denominator:8}],[{beat:0,numerator:4,denominator:4},{beat:9,numerator:5,denominator:4}]];
 const fixed=[[note('a',60,0,7.3),note('b',64,.37,.2),note('c',67,1.01,5)],[note('a',60,0,1),note('b',60,0,2),note('c',60,.5,1)]];
 for (let k=0;k<400;k++) {
  const dense=k%3===0;
  const notes=k<fixed.length?fixed[k]:Array.from({length:dense?120:40},(_,i)=>note('n'+i,30+Math.floor(rnd()*70),Math.max(0,(dense?rnd()*16:Math.floor(rnd()*64)/4+(rnd()-.5)*.08)),dense?rnd()*2+.001:.04+rnd()*3));
  for (const grid of ['auto','1/16','1/8T']) {
   const s=N.toScore(notes,meters[k%meters.length],{root:k%12,mode:k%2?'minor':'major'},(k%4)/2,{staves:'grand',grid,lengthBeats:16});
   for (const st of s.staves) for (const m of st.measures) for (const v of m.voices) {
    const total=v.events.reduce((t,e)=>t+e.durationTicks,0);
    assert.equal(total,m.durationTicks,`case ${k} ${grid}: voice fills its bar`);
    for (const e of v.events) assert.ok(e.durationTicks>0,`case ${k}: no empty events`);
   }
  }
 }
});
check('negative or non-finite clip offset still draws',()=>{
 for (const off of [-0.25,-4,-1e-9,NaN]) {
  const s=score([note('a',60,0,1),note('b',62,1,1)],{},undefined,undefined,off);
  assert.equal(s.offsetTicks,0); assert.equal(events(s).length,2);
 }
});
check('interpretation writes short played notes up to the next onset',()=>{
 // Keys released early under the pedal: 16th-long notes on each 8th.
 const played=[0,0.5,1,1.5].map((b,i)=>note('p'+i,60+i,b,0.2));
 const rests=s=>s.staves[0].measures.flatMap(m=>m.voices[0].events).filter(e=>e.kind==='rest'&&!e.measureRest&&e.startTick<144).length;
 assert.ok(rests(score(played,{grid:'1/16'}))>0,'without interpretation the gaps are rests');
 const s=score(played,{grid:'1/16',interpret:true});
 assert.equal(rests(s),0); assert.deepEqual(events(s).slice(0,3).map(e=>e.durationTicks),[48,48,48]);
});
check('auto grid keeps jittered straight 16ths straight',()=>{
 // Onsets at 0, 30 and 70 ticks fit both a triplet-8th and a straight-16th grid; straight wins unless clearly worse.
 const s=score([note('a',60,0,0.25),note('b',62,30/96,0.25),note('c',64,70/96,0.25)],{grid:'auto'});
 assert.ok(events(s).every(e=>!e.tuplet));
 const t=score([note('a',60,0,1/3),note('b',62,1/3,1/3),note('c',64,2/3,1/3)],{grid:'auto'});
 assert.ok(events(t).some(e=>e.tuplet),'exact triplets stay triplets');
});

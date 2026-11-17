import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
globalThis.document = { documentElement: { style: { setProperty() {} } } };
const bundle = await build({entryPoints:[fileURLToPath(new URL('../src/bridge/mock.ts', import.meta.url))], bundle:true, write:false, platform:'node', format:'esm'});
const {createMockBackend} = await import('data:text/javascript,'+encodeURIComponent(bundle.outputFiles[0].text));
globalThis.requestAnimationFrame = (fn) => setTimeout(fn, 0);
const b = createMockBackend();
const call = async (method, params={}) => b.request(method, params);
const state = (await call('session.get')).result;
const clip = state.tracks.flatMap(t=>t.clips).find(c=>c.type==='audio');
assert.ok(clip);
for (const [key,value] of Object.entries({transpose:0,reversed:false,polarityInverted:false,channels:'stereo',pan:0,sourceChannels:2})) assert.equal(clip[key],value);
for (const [key,value,error] of [['transpose',25,'transpose must be between -24 and 24 semitones'],['pan',2,'pan must be between -1 and 1'],['channels','bad','channels must be stereo, left, right, mono or swap'],['reversed',1,'reversed must be boolean']]) {
  const before=await call('session.get');
  const r=await call('clip.audio_set',{clipId:clip.id,[key]:value,gainDb:-6});
  assert.equal(r.ok,false); assert.equal(r.error,error);
  const after=await call('session.get'); assert.equal(after.revision,before.revision); assert.deepEqual(after.result.tracks,before.result.tracks);
}
const peaks = (await call('audio.peaks',{clipId:clip.id,points:64})).result.peaks;
assert.equal((await call('clip.audio_set',{clipId:clip.id,transpose:.5,reversed:true,polarityInverted:true,channels:'swap',pan:-1})).ok,true);
const processed = (await call('audio.peaks',{clipId:clip.id,points:64})).result.peaks;
assert.deepEqual(processed, Array.from({length:64},(_,i)=>[-peaks[2*(63-i)+1],-peaks[2*(63-i)]]).flat());
assert.equal((await call('clip.normalize',{clipId:clip.id,targetDb:-.1})).result.gainDb,11.9);
assert.equal((await call('clip.normalize',{clipId:clip.id,targetDb:1})).error,'targetDb must be between -24 and 0');
console.log('Audio mock defaults, atomic validation, processing, waveform and normalize passed');
process.exit(0);

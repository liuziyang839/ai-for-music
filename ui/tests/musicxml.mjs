import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { N, note } from './notation.mjs';
const out=await build({entryPoints:[fileURLToPath(new URL('../src/lib/musicxml.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm'});
const {toMusicXml}=await import('data:text/javascript,'+encodeURIComponent(out.outputFiles[0].text));
const fixtures=[
 N.toScore([note('a',48,0,5),note('chord',52,0,5),note('b',73,1.5,1),note('c',76,0,2)], [{beat:0,numerator:4,denominator:4}],{root:3,mode:'major'},0,{staves:'grand',grid:'1/8'}),
 N.toScore([0,1,2].map(i=>note('t'+i,66,i/3,1/3)),[{beat:0,numerator:6,denominator:8}],{root:9,mode:'major'},0,{staves:'grand',grid:'1/8T'}),
 N.toScore([],[],{root:9,mode:'minor'})
];
for(const s of fixtures){
 const xml=toMusicXml(s,{title:'Score & <test> "谱"',partName:'Piano & keys',tempo:120});
 const validation=spawnSync('python',['-c',`
import sys,xml.etree.ElementTree as E
r=E.fromstring(sys.stdin.read())
assert r.tag=='score-partwise' and r.attrib['version']=='4.0'
p=r.find('part'); divisions=int(p.find('measure/attributes/divisions').text)
assert int(p.find('measure/attributes/staves').text)==2
assert r.find('work/work-title').text=='Score & <test> "谱"'
for m in p.findall('measure'):
 a=m.find('attributes'); expected=int(a.findtext('time/beats'))*4*divisions//int(a.findtext('time/beat-type'))
 totals={}; cursor=0; maxcursor=0
 for e in m:
  if e.tag=='backup': cursor-=int(e.findtext('duration')); assert cursor==0
  if e.tag=='note':
   key=(e.findtext('staff'),e.findtext('voice'))
   if e.find('chord') is None:
    d=int(e.findtext('duration')); totals[key]=totals.get(key,0)+d; cursor+=d; maxcursor=max(maxcursor,cursor)
   t=e.findtext('type')
   if t:
    base={'whole':4,'half':2,'quarter':1,'eighth':.5,'16th':.25,'32nd':.125}[t]*divisions
    dots=len(e.findall('dot')); base*=2-1/2**dots
    if e.find('time-modification') is not None: base*=2/3
    assert base==int(e.findtext('duration')),(base,E.tostring(e))
 assert set(totals.values())=={expected},totals
 assert maxcursor==expected
print('xml structure, attributes, staves, typed durations, exact voice totals: ok')
`],{input:xml,encoding:'utf8',env:{...process.env,PYTHONIOENCODING:'utf-8'}});
 assert.equal(validation.status,0,validation.stderr); console.log(validation.stdout.trim());
 assert.ok(xml.includes(`<fifths>${s.fifths}</fifths>`));
 if (s === fixtures[0]) for (const tag of ['<chord/>','<tie type="start"/>','<tied type="stop"/>','<accidental>','<voice>','<staff>','<sound tempo="120"/>']) assert.ok(xml.includes(tag),tag);
 if (s === fixtures[1]) for (const tag of ['<time-modification>','<tuplet type="start"/>','<beam number="1">']) assert.ok(xml.includes(tag),tag);
}
console.log('musicxml: ok');
// The browser bridge downloads UTF-8 without editing the session.
const mockBundle=await build({entryPoints:[fileURLToPath(new URL('../src/bridge/mock.ts',import.meta.url))],bundle:true,write:false,platform:'node',format:'esm'});
const oldDocument=globalThis.document;
globalThis.document={documentElement:{style:{setProperty(){}}}};
const {createMockBackend}=await import('data:text/javascript,'+encodeURIComponent(mockBundle.outputFiles[0].text));
const oldInterval=globalThis.setInterval;
let backend;
try { globalThis.setInterval=()=>0; backend=createMockBackend(); } finally { globalThis.setInterval=oldInterval; }
let downloaded;
globalThis.document={documentElement:{style:{setProperty(){}}},createElement:()=>{const a={click(){downloaded={name:a.download,url:a.href};}};return a;}};
try {
 const before=await backend.request('session.get');
 const r=await backend.request('file.save_text',{suggestedName:'Score.xml',extension:'musicxml',text:'谱 & music'});
 assert.equal(r.ok,true); assert.equal(downloaded.name,'Score.musicxml');
 assert.equal(await (await fetch(downloaded.url)).text(),'谱 & music');
 const after=await backend.request('session.get'); assert.equal(before.revision,after.revision);
 assert.equal((await backend.request('file.save_text',{extension:'../exe',text:'bad'})).ok,false);
 console.log('musicxml: mock save download and history: ok');
} finally { globalThis.document=oldDocument; }

"""Repeatable real-WebView synchronization benchmark; keeps before/after runs in one report.

python tests/sync_benchmark.py --label before --exe .runtime/sync-baseline.exe
python tests/sync_benchmark.py --label after
No desktop automation: a local page observes native bridge events directly.
"""
from __future__ import annotations
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import subprocess
import threading
import time
import uuid
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SCALES = [(34, 542, 21680), (100, 2500, 100000), (200, 5000, 200000)]


def generate(folder: Path, tracks: int, clips: int, notes: int):
    folder.mkdir(parents=True)
    root = ET.Element('EDIT', appVersion='AIForMusic sync benchmark', projectID='0/1')
    ET.SubElement(root, 'TRANSPORT', endToEnd='1')
    tempo = ET.SubElement(root, 'TEMPOSEQUENCE')
    ET.SubElement(tempo, 'TEMPO', startBeat='0', bpm='120', curve='1')
    ET.SubElement(tempo, 'TIMESIG', startBeat='0', numerator='4', denominator='4')
    master = ET.SubElement(root, 'MASTERVOLUME')
    ET.SubElement(master, 'PLUGIN', type='volume', id='1001', enabled='1', volume='1', pan='0')
    index = 2000
    for track in range(tracks):
        t = ET.SubElement(root, 'TRACK', id=str(index), name=f'Track {track+1}', colour='ff5a7fe0', AFM_KIND='instrument', AFM_OUTPUT='master')
        index += 1
        ET.SubElement(t, 'PLUGIN', type='volume', id=str(index), enabled='1', volume='0.4', pan='0', AFM_STATIC_VOLUME='0.4', AFM_STATIC_PAN='0')
        index += 1
        ET.SubElement(t, 'PLUGIN', type='level', id=str(index), enabled='1')
        index += 1
        for c in range(track, clips, tracks):
            clip = ET.SubElement(t, 'MIDICLIP', id=str(index), name=f'Clip {c}', start=str((c//tracks)*8), length='8', offset='0', sync='0', speed='1', colour='ff007aff')
            index += 1
            sequence = ET.SubElement(clip, 'SEQUENCE', ver='1', channelNumber='1')
            for n in range(c, notes, clips):
                ET.SubElement(sequence, 'NOTE', p=str(48 + n % 24), b=str((n//clips)*0.25), l='0.2', v='90', c='0')
    ET.ElementTree(root).write(folder/'session.tracktionedit', encoding='utf-8', xml_declaration=True)
    (folder/'project.aimusic').write_text(json.dumps(dict(format='ai-for-music-project', schemaVersion=1, id=str(uuid.uuid4()), editFile='session.tracktionedit')), encoding='utf-8')


PAGE = r'''<!doctype html><html><body>Sync benchmark<script type="module">
import {getNativeFunction} from '/interop.js';
const call = getNativeFunction('afm_request'), stats = getNativeFunction('afm_sync_stats');
const sleep = ms => new Promise(r => setTimeout(r,ms));
const req = async(method,params={}) => {const r=await call({id:crypto.randomUUID(),method,params}); if(!r.ok)throw Error(JSON.stringify(r)); return r.result;};
let state, last, messages=0, bytes=0;
function receive(event,p) {
  messages++; const size=new TextEncoder().encode(JSON.stringify(p)).length; bytes+=size;
  if(event==='afm_state') state=p;
  else if(state && p.baseRevision===state.syncRevision) {
    const tracks=new Map(state.tracks.map(t=>[t.id,t]));
    for(const id of p.removedTrackIds??[])tracks.delete(id);
    for(const t of p.tracks??[])tracks.set(t.id,{...t,clips:tracks.get(t.id)?.clips??[]});
    for(const {trackId,clip} of p.clips??[]) {const t=tracks.get(trackId); if(!t)throw Error('clip owner missing');t.clips=t.clips.some(c=>c.id===clip.id)?t.clips.map(c=>c.id===clip.id?clip:c):[...t.clips,clip];}
    for(const {trackId,clipIds} of p.clipOrder??[]) {const t=tracks.get(trackId),cs=new Map(t.clips.map(c=>[c.id,c]));t.clips=clipIds.map(id=>cs.get(id));}
    const removed=new Set(p.removedClipIds??[]);
    if(removed.size)for(const t of tracks.values())t.clips=t.clips.filter(c=>!removed.has(c.id));
    state={...state,...p.fields,tracks:(p.trackOrder??state.tracks.map(t=>t.id)).map(id=>tracks.get(id)),syncRevision:p.revision};
  } else return;
  last={at:performance.now(),size,revision:state.revision};
}
for(const event of ['afm_state','afm_state_patch'])window.__JUCE__.backend.addEventListener(event,p=>receive(event,p));
try {
 await sleep(1200);
 await req('autosave.set',{enabled:false}); // isolate sync timing from the 120-second disk writer
 state=await req('session.get');
 const sync=await call({id:crypto.randomUUID(),method:'session.sync',params:{}});
 if(sync.ok)state=sync.result.state;
 await sleep(1000);
 const begin=await stats(), idleAt=performance.now(); await sleep(3000); const end=await stats();
 const idle={messageThreadMsPerSecond:(end.milliseconds-begin.milliseconds)/((performance.now()-idleAt)/1000),calls:end.calls-begin.calls,messages:end.messages-begin.messages};
 const measurements={};
 const t=state.tracks[0],c=t.clips.find(c=>c.type==='midi'),note=c?.notes?.[0];
 for(const [name,method,params] of [
   ['note','midi.step_set',{clipId:c.id,pitch:note.pitch,startBeat:note.startBeat,lengthBeats:note.lengthBeats,velocity:91,enabled:true}],
   ['move','clip.move',{clipId:c.id,startBeat:c.startBeat+1}],
   ['fader','track.gain',{trackId:t.id,db:-8}],
 ]) {
   const samples=[];
   for(let i=0;i<5;i++) {
     const started=performance.now(), before=messages;
     if(name==='note')params.velocity=91+i;
     if(name==='move')params.startBeat=c.startBeat+1+i;
     if(name==='fader')params.db=-8+i;
     const response=await call({id:crypto.randomUUID(),method,params});
     if(!response.ok)throw Error(JSON.stringify(response));
     const deadline=performance.now()+30000;
     while(messages===before || !last || last.revision<response.revision){if(performance.now()>deadline)throw Error('update timeout '+name);await sleep(2);}
     samples.push({latencyMs:last.at-started,bytes:last.size});
     await sleep(250);
   }
   measurements[name]={samples,meanLatencyMs:samples.reduce((n,s)=>n+s.latencyMs,0)/samples.length,meanBytes:samples.reduce((n,s)=>n+s.bytes,0)/samples.length};
 }
 const full=await req('session.get');
 // Compare the materialized bridge state, excluding separate transport and entity versions.
 const clean=v=> {if(Array.isArray(v))return v.map(clean);if(v&&typeof v==='object')return Object.fromEntries(Object.entries(v).filter(([k])=>!['version','syncRevision','positionSeconds','positionBeats','meter','currentBpm','chainPlayback','scenePlayback'].includes(k)).map(([k,x])=>[k,clean(x)]));return v;};
 const canonical=v=>JSON.stringify(v,(_,x)=>x&&typeof x==='object'&&!Array.isArray(x)?Object.fromEntries(Object.entries(x).sort(([a],[b])=>a.localeCompare(b))):x);
 if(canonical(clean(full))!==canonical(clean(state))){await fetch('/result',{method:'POST',body:JSON.stringify({ok:false,error:'bridge state differs from session.get',full,state})});throw Error('bridge state differs from session.get');}
 await fetch('/result',{method:'POST',body:JSON.stringify({ok:true,idle,measurements,tracks:full.tracks.length,clips:full.tracks.reduce((n,t)=>n+t.clips.length,0),notes:full.tracks.reduce((n,t)=>n+t.clips.reduce((m,c)=>m+(c.notes?.length??0),0),0)})});
}catch(e){await fetch('/result',{method:'POST',body:JSON.stringify({ok:false,error:String(e.stack||e)})});}
</script></body></html>'''


def run(exe: Path, workspace: Path, timeout=240, page=PAGE, resources=None, project: Path | None = None):
    result, done = {}, threading.Event()
    interop = ROOT/'.deps/tracktion_engine/modules/juce/modules/juce_gui_extra/native/typescript/webview-interop/dist/index.js'
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_GET(self):
            data = interop.read_bytes() if self.path=='/interop.js' else (resources or {}).get(self.path,page.encode())
            mime = 'text/javascript' if self.path.endswith('.js') else 'text/css' if self.path.endswith('.css') else 'text/html'
            self.send_response(200); self.send_header('Content-Type',mime); self.end_headers(); self.wfile.write(data)
        def do_POST(self):
            result.update(json.loads(self.rfile.read(int(self.headers['Content-Length'])))); done.set()
            self.send_response(200); self.end_headers()
    server=ThreadingHTTPServer(('127.0.0.1',0),Handler)
    thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
    command = [str(exe), '--test-inputs', '--workspace', str(workspace), '--settings-dir',
               str(workspace/'.runtime/settings'), '--dev-ui', f'http://127.0.0.1:{server.server_port}']
    if project is not None:
        command.append(str(project.resolve()))
    child = subprocess.Popen(command, cwd=ROOT, creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        if not done.wait(timeout): raise TimeoutError(f'Benchmark timed out; host exit={child.poll()}, workspace={workspace}')
        if not result.get('ok'):
            (workspace/'sync-failure.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
            raise AssertionError(result.get('error'))
        return result
    finally:
        child.terminate()
        try:child.wait(15)
        except subprocess.TimeoutExpired:child.kill();child.wait()
        server.shutdown()


def main():
    parser=argparse.ArgumentParser();parser.add_argument('--label',required=True);parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe');parser.add_argument('--scale',type=int,choices=[34,100,200]);parser.add_argument('--project',type=Path);parser.add_argument('--source-commit')
    args=parser.parse_args(); exe=args.exe.resolve()
    output=ROOT/'.runtime/sync-benchmark.json'
    report=json.loads(output.read_text()) if output.exists() else {}
    entry=dict(commit=args.source_commit or subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),scales=[],
               measurement='Real WebView command dispatch to matching command revision received; compact payload UTF-8 bytes; cumulative pushState wall time on message thread',
               fixture='40 notes per clip; no instrument DSP; autosave disabled; five samples per operation')
    if args.scale and report.get(args.label,{}).get('executableSha256')==entry['executableSha256']:
        entry['scales']=[s for s in report[args.label]['scales'] if s['tracks']!=args.scale]
    report[args.label]=entry
    for tracks,clips,notes in SCALES:
        if args.scale and args.scale!=tracks:continue
        if args.project and tracks!=34:continue
        workspace=ROOT/'.runtime'/f'sync-{args.label}-{tracks}-{uuid.uuid4().hex[:8]}'
        project=workspace/'Projects/Benchmark'
        if args.project:
            shutil.copytree(args.project,project,ignore=shutil.ignore_patterns('.autosave'))
        else:generate(project,tracks,clips,notes)
        (workspace/'.runtime').mkdir(parents=True)
        (workspace/'.runtime/recent.txt').write_text(str(project/'project.aimusic'),encoding='utf-8')
        result=run(exe,workspace,project=project/"project.aimusic");result['workspace']=str(workspace);entry['scales'].append(result)
        output.write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(result),flush=True)


if __name__=='__main__':main()

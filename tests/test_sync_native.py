"""Validate cached stream against independent session.get after diverse command sources."""
from __future__ import annotations
import json
from pathlib import Path
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'ai'))
from client import HostClient


def clean(value):
    omitted={'version','syncRevision','positionSeconds','positionBeats','meter','currentBpm','chainPlayback','scenePlayback'}
    if isinstance(value,list):return [clean(v) for v in value]
    if isinstance(value,dict):return {k:clean(v) for k,v in value.items() if k not in omitted}
    return value


def apply(state, reply):
    if reply['kind']=='full':return reply['state']
    if reply['kind']=='unchanged':return state
    patch=reply['state'];assert state['syncRevision']==patch['baseRevision']
    assert patch['revision']==patch['baseRevision']+1
    tracks={t['id']:t for t in state['tracks']}
    for id in patch['removedTrackIds']:tracks.pop(id,None)
    for t in patch['tracks']:tracks[t['id']]={**t,'clips':tracks.get(t['id'],{}).get('clips',[])}
    for item in patch['clips']:
        t=tracks[item['trackId']];c=item['clip'];t['clips']=[x for x in t['clips'] if x['id']!=c['id']]+[c]
    for item in patch['clipOrder']:
        t=tracks[item['trackId']];clips={c['id']:c for c in t['clips']};t['clips']=[clips[id] for id in item['clipIds']]
    deleted=set(patch['removedClipIds'])
    for t in tracks.values():t['clips']=[c for c in t['clips'] if c['id'] not in deleted]
    return {**state,**patch['fields'],'syncRevision':patch['revision'],'tracks':[tracks[id] for id in patch.get('trackOrder',list(tracks))]}


def main():
    workspace=ROOT/'.runtime'/('sync-native-'+uuid.uuid4().hex[:8]);workspace.mkdir(parents=True)
    child=subprocess.Popen([str(ROOT/'app/AIForMusic.exe'),'--headless','--test-inputs','--workspace',str(workspace),'--settings-dir',str(workspace/'.runtime/settings')],cwd=ROOT,creationflags=subprocess.CREATE_NO_WINDOW)
    checks=[]
    try:
        endpoint=workspace/'.runtime/session.json';deadline=time.monotonic()+45
        while not endpoint.exists():
            assert child.poll() is None
            assert time.monotonic()<deadline
            time.sleep(.1)
        client=HostClient(endpoint)
        def call(method,params=None):
            return client.call(method,params or {},expected_revision=client.call('session.get')['revision'])['result']
        state=call('session.sync')['state']
        def verify(label):
            nonlocal state
            # A job may finish between two independent requests. Require bounded
            # convergence, while a missed invalidation continues failing on retry.
            for attempt in range(10):
                state=apply(state,call('session.sync',{'baseRevision':state['syncRevision']}))
                full=call('session.get')
                if clean(state)==clean(full):
                    checks.append(label)
                    return
                time.sleep(.05)
            (workspace/'mismatch.json').write_text(json.dumps({'label':label,'stream':state,'full':full},indent=2))
            raise AssertionError('Mismatch: '+label)
        one=call('track.add',{'name':'One','kind':'instrument','instrument':False})['trackId'];verify('track added')
        two=call('track.add',{'name':'Two','kind':'audio'})['trackId'];verify('second track')
        clip=call('midi.add',{'trackId':one,'startBeat':0,'lengthBeats':16,'notes':[{'pitch':60,'startBeat':0,'lengthBeats':1,'velocity':90}]})['clipId'];verify('MIDI added')
        call('midi.step_set',{'clipId':clip,'pitch':60,'startBeat':0,'lengthBeats':1,'velocity':91,'enabled':True});verify('single note')
        call('clip.move',{'clipId':clip,'trackId':two,'startBeat':0});verify('cross-track move without position change')
        call('edit.undo');verify('undo cross-track move')
        call('edit.redo');verify('redo cross-track move')
        call('clip.move',{'clipId':clip,'startBeat':3});verify('move position')
        call('track.gain',{'trackId':two,'db':-8});verify('fader')
        call('track.rename',{'trackId':two,'name':'Renamed'});verify('rename')
        call('tempo.set',{'beat':0,'bpm':135});verify('tempo coordinates')
        call('marker.set',{'name':'Range','startBeat':0,'endBeat':32});verify('marker globals')
        call('timesig.set',{'numerator':3,'denominator':4});verify('meter globals')
        call('transport.loop',{'enabled':True,'startBeat':0,'endBeat':16});verify('transport loop')
        call('transport.play');time.sleep(.15);verify('play')
        call('transport.stop');verify('stop')
        call('edit.undo');verify('undo transport')
        call('edit.redo');verify('redo transport')
        call('clip.delete',{'clipIds':[clip]});verify('clip deleted')
        call('edit.undo');verify('undo clip deletion')
        call('track.move',{'trackId':two,'index':0});verify('track order')
        call('track.delete',{'trackId':one});verify('track deletion')
        call('edit.undo');verify('undo track deletion')
        slots=call('articulation.map_set',{'trackId':two,'slots':[{'name':'Legato','kind':'key','number':1,'value':90}]})['slots'];verify('inherited articulation map')
        scene=call('scene.save',{'name':'Sync scene'})['sceneId'];verify('scene created')
        cell=call('scene.cell_set',{'sceneId':scene,'trackId':two,'clipId':clip,'loop':True})['clipId'];verify('scene clip created')
        call('articulation.marker_set',{'clipId':cell,'beat':1,'id':slots[0]['id']});verify('scene clip articulation edit')
        call('articulation.map_set',{'trackId':two,'slots':[]});verify('remove inherited articulation map')
        pattern=call('drum.pattern_save',{'name':'Sync pattern','stepCount':16,'stepBeats':.25,'lanes':[{'note':36,'steps':[{'index':0}]}]});verify('pattern library')
        placed=call('drum.pattern_place',{'trackId':two,'patternId':pattern['id'],'startBeat':32})['clipId'];verify('linked pattern reference count')
        call('clip.delete',{'clipIds':[placed]});verify('pattern reference count after deletion')
        call('edit.undo');verify('undo pattern reference deletion')
        (workspace/'missing-plugin.vst3').mkdir()
        job=call('plugins.scan',{'path':str(workspace/'missing-plugin.vst3')})
        verify('asynchronous scan job started')
        deadline=time.monotonic()+30
        while call('jobs.get',{'jobId':job['jobId']})['running']:
            assert time.monotonic()<deadline
            time.sleep(.1)
        verify('asynchronous job completion without editing command')
        call('autosave.set',{'enabled':False,'intervalSeconds':180});verify('engine-only recovery preferences')
        old=state['syncRevision']
        call('track.rename',{'trackId':one,'name':'Gap one'});verify('gap first materialization')
        call('track.rename',{'trackId':one,'name':'Gap two'});verify('gap second materialization')
        assert call('session.sync',{'baseRevision':old})['kind']=='full';checks.append('old base receives full recovery')
        call('project.new', {'unsaved': 'discard'});verify('project replacement')
        # Native hosted recording generates changes after transport.record, without a new request.
        recording=call('track.add',{'name':'Record','kind':'audio'})['trackId']
        inputs=call('session.get')['inputs'];audio=next(i for i in inputs if i['type']=='audio')
        call('track.input',{'trackId':recording,'inputId':audio['id']});call('track.arm',{'trackId':recording,'enabled':True})
        call('transport.record');time.sleep(.35);call('transport.stop');verify('recording completion')
        call('edit.undo');verify('undo recording')
        call('edit.redo');verify('redo recording')
        report={'ok':True,'checks':checks,'workspace':str(workspace)}
        (ROOT/'.runtime/sync-native-verification.json').write_text(json.dumps(report,indent=2))
        print(json.dumps(report))
    finally:
        child.terminate()
        try:child.wait(15)
        except subprocess.TimeoutExpired:child.kill();child.wait()


if __name__=='__main__':main()

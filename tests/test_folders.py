"""Folder gates through private hosted devices and float renders."""
import argparse
import json
import math
import traceback
from test_v3 import ROOT, native_host, rms
from test_isolation_phase1 import source_file
from test_pdc import offline
from integration import wait_for_job


def multitrack_identity(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit('track.gain',{'trackId':'master','db':0})
        ids=[]
        for i,gain in enumerate((-1.37,-9.18,-3.61,-6.78)):
            track=h.edit('track.add',{'kind':'audio','name':f'Source {i}'})['trackId'];ids.append(track)
            path=h.workspace/f'signal-{i}.wav'; source_file(path,seconds=2)
            h.edit('audio.import',{'trackId':track,'path':str(path),'startBeat':i*.0013})
            h.edit('track.gain',{'trackId':track,'db':gain})
        before=offline(h)
        adjacent=h.edit('folder.create',{'name':'Adjacent members','type':'organizational','trackIds':ids[:2]})['folderId']
        assert offline(h)==before, 'Adjacent organization changed samples'
        h.edit('edit.undo')
        folder=h.edit('folder.create',{'name':'Nonadjacent members','type':'organizational','trackIds':[ids[0],ids[2]]})['folderId']
        after=offline(h)
        different=sum(a!=b for ca,cb in zip(before,after) for a,b in zip(ca,cb))
        delta=max(abs(a-b) for ca,cb in zip(before,after) for a,b in zip(ca,cb))
        result={'workspace':str(h.workspace),'differentSamples':different,'maxAbsoluteDelta':delta,'folderId':folder}
        assert delta < 1e-6, ('Organizational reordering exceeded -120 dBFS',result)
        order=[t['id'] for t in h.read()['tracks'] if t['id'] in ids]
        h.edit('folder.set_collapsed',{'folderId':folder,'collapsed':True})
        assert offline(h)==after, 'Collapse changed samples'
        h.edit('folder.set_collapsed',{'folderId':folder,'collapsed':False})
        h.edit('track.color',{'trackId':folder,'color':'#dd8844'})
        h.edit('track.rename',{'trackId':folder,'name':'Renamed'})
        assert offline(h)==after, 'Metadata changed samples'
        h.edit('folder.delete',{'folderId':folder,'mode':'keep_tracks'})
        # Rebuild precisely the same source ordering with ordinary track.move.
        for index,track in enumerate(ids):
            h.edit('track.move',{'trackId':track,'index':index})
        assert offline(h)==before, 'Restoring source order changed samples'
        for index,track in enumerate(order):
            h.edit('track.move',{'trackId':track,'index':index})
        assert offline(h)==after, 'Plain source reordering does not null against folder organization'
        result.update(adjacentSampleIdentical=True, metadataSampleIdentical=True,
                      plainReorderSampleIdentical=True, maxDeltaDbFS=20*math.log10(delta) if delta else None)
        return result


def edges(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        def add(name,kind='audio'):
            return h.edit('track.add',{'name':name,'kind':kind})['trackId']
        def create(name,ids,type='organizational'):
            return h.edit('folder.create',{'name':name,'trackIds':ids,'type':type})['folderId']
        def roundtrip(method,params):
            before=h.read()['tracks']
            result=h.edit(method,params)
            after=h.read()['tracks']
            h.edit('edit.undo'); assert h.read()['tracks']==before, method
            h.edit('edit.redo'); assert h.read()['tracks']==after, method
            return result
        def reject(method,params):
            before=h.read()
            result=h.client.request(method,params,expected_revision=before['revision'])
            after=h.read()
            assert not result['ok'], (method,result)
            assert after['tracks']==before['tracks'] and after['revision']==before['revision'], method
        a,b,c=add('A'),add('B'),add('C')
        group=add('Original group','group')
        h.edit('routing.output_set',{'trackIds':[a,b],'outputId':group})
        inner=create('Inner',[a,b],'summing')
        outer=create('Outer',[inner],'summing')
        assert h.track(a)['outputId']==inner and h.track(inner)['outputId']==outer
        roundtrip('folder.set_type',{'folderId':inner,'type':'organizational'})
        assert h.track(a)['outputId']==outer
        roundtrip('folder.remove_tracks',{'folderId':outer,'trackIds':[inner]})
        assert h.track(a)['outputId']==group and h.track(inner)['outputId']=='master'
        h.edit('folder.set_type',{'folderId':inner,'type':'summing'})
        h.edit('routing.output_set',{'trackIds':[inner],'outputId':group})
        reject('folder.add_tracks',{'folderId':inner,'trackIds':[group]})
        h.edit('routing.output_set',{'trackIds':[inner],'outputId':'master'})
        reject('routing.output_set',{'trackIds':[a],'outputId':'master'})
        reject('track.delete',{'trackId':inner})
        reject('track.freeze',{'trackId':inner})
        plugin=h.edit('plugin.builtin',{'trackId':inner,'type':'reverb'})['instanceId']
        reject('folder.set_type',{'folderId':inner,'type':'organizational'})
        h.edit('plugin.remove',{'instanceId':plugin})
        roundtrip('track.arm',{'trackId':inner,'enabled':True})
        assert all(h.track(i)['armed'] for i in (a,b,inner))
        h.edit('track.arm',{'trackId':inner,'enabled':False})
        before_ids={t['id'] for t in h.read()['tracks']}
        duplicate=roundtrip('track.duplicate',{'trackId':inner})['trackId']
        copied=[t for t in h.read()['tracks'] if t['id'] not in before_ids]
        assert len(copied)==3
        assert all(t['folderId']==duplicate and t['outputId']==duplicate for t in copied if t['id']!=duplicate)
        roundtrip('track.move',{'trackId':duplicate,'index':0})
        assert [t['id'] for t in h.read()['tracks']][:3]==[t['id'] for t in copied]
        roundtrip('folder.delete',{'folderId':duplicate,'mode':'delete_tracks'})
        assert not any(t['id'] in {c['id'] for c in copied} for t in h.read()['tracks'])
        # Ordinary freeze/bounce works on members through the existing entry point.
        path=h.workspace/'signal.wav'; source_file(path,seconds=2)
        h.edit('audio.import',{'trackId':a,'path':str(path),'startBeat':0})
        frozen=wait_for_job(h.client,h.edit('track.freeze',{'trackId':a})['jobId'])
        assert frozen['ok'], frozen
        assert h.track(a)['frozen'] and h.track(a)['folderId']==inner
        reject('track.arm',{'trackId':inner,'enabled':True})
        h.edit('track.unfreeze',{'trackId':a})
        org=create('Export organization',[inner,c])
        result=wait_for_job(h.client,h.edit('render.stems',{'mode':'tracks','trackIds':[org],
            'startBeat':0,'endBeat':4,'format':'wav','bitDepth':32})['jobId'])
        assert result['ok'], result
        roundtrip('folder.delete',{'folderId':org,'mode':'keep_tracks'})
        assert h.track(inner)['folderId'] is None and h.track(a)['outputId']==inner
        return {'workspace':str(h.workspace),'routingRestoration':True,'atomicRejection':True,
                'arm':True,'duplicateSubtree':True,'moveSubtree':True,'deleteSubtree':True,
                'freezeMember':True,'stemFolderExpansion':True}


def contract(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track=h.edit('track.add',{'kind':'audio','name':'Member'})['trackId']
        path=h.workspace/'signal.wav'; source_file(path,seconds=2)
        h.edit('audio.import',{'trackId':track,'path':str(path),'startBeat':0})
        h.edit('track.gain',{'trackId':track,'db':0})
        h.edit('track.gain',{'trackId':'master','db':0})
        baseline=offline(h)
        def create(name, ids, type='organizational'):
            return h.edit('folder.create',{'name':name,'trackIds':ids,'type':type})['folderId']
        inner=create('Inner',[track]); middle=create('Middle',[inner]); outer=create('Outer',[middle])
        organized=offline(h)
        assert organized == baseline, 'Organizational folder must be sample identical'
        assert h.track(track)['folderDepth']==3 and h.track(track)['folderId']==inner
        assert h.track(outer)['folderOverview'] and h.track(outer)['folderChildren']==[middle]
        h.edit('track.mute',{'trackId':outer,'enabled':True})
        assert h.track(track)['muted'] and max(map(abs,offline(h)[0]))==0
        h.edit('track.mute',{'trackId':middle,'enabled':True})
        h.edit('track.mute',{'trackId':outer,'enabled':False})
        assert h.track(track)['muted'], 'Inner inherited mute must remain'
        h.edit('track.mute',{'trackId':middle,'enabled':False})
        assert not h.track(track)['muted'] and offline(h)==baseline
        other=h.edit('track.add',{'kind':'audio','name':'Other'})['trackId']
        h.edit('audio.import',{'trackId':other,'path':str(path),'startBeat':0})
        h.edit('track.gain',{'trackId':other,'db':-6})
        assert offline(h)!=baseline
        h.edit('track.solo',{'trackId':outer,'enabled':True})
        assert h.track(track)['solo'] and not h.track(other)['solo']
        assert offline(h)==baseline
        h.edit('track.solo',{'trackId':middle,'enabled':True})
        h.edit('track.solo',{'trackId':outer,'enabled':False})
        assert h.track(track)['solo'] and offline(h)==baseline
        h.edit('track.solo',{'trackId':middle,'enabled':False})
        assert not h.track(track)['solo']
        h.edit('track.mute',{'trackId':other,'enabled':True})
        h.edit('track.color',{'trackId':outer,'color':'#de8844'})
        assert all(h.track(i)['color']=='#de8844' for i in (track,inner,middle,outer))
        before=h.read()['tracks']
        h.edit('folder.set_collapsed',{'folderId':outer,'collapsed':True})
        assert h.track(outer)['folderCollapsed']
        h.edit('edit.undo'); assert h.read()['tracks']==before
        h.edit('edit.redo'); assert h.track(outer)['folderCollapsed']
        h.edit('folder.set_type',{'folderId':inner,'type':'summing'})
        assert h.track(track)['outputId']==inner
        h.edit('track.gain',{'trackId':inner,'db':-6})
        summed=offline(h)
        delta=20*math.log10(rms(summed[0])/rms(baseline[0]))
        assert abs(delta+6)<.01, delta
        h.edit('folder.set_type',{'folderId':inner,'type':'organizational'})
        assert h.track(track)['outputId']=='master' and offline(h)==baseline
        state=h.read()['tracks']; h.edit('project.save')
        h.edit('project.open',{'path':h.read()['projectPath']})
        assert h.read()['tracks']==state
        before=h.read()['tracks']
        h.edit('folder.remove_tracks',{'folderId':inner,'trackIds':[track]})
        assert h.track(track)['folderId'] == middle
        h.edit('edit.undo'); assert h.read()['tracks']==before
        h.edit('edit.redo'); assert h.track(track)['folderId'] == middle
        h.edit('folder.add_tracks',{'folderId':inner,'trackIds':[track]})
        invalid=h.client.request('folder.add_tracks',{'folderId':inner,'trackIds':[outer]},expected_revision=h.read()['revision'])
        assert not invalid['ok'], 'Cycles must be rejected'
        before=h.read()['tracks']
        h.edit('folder.delete',{'folderId':outer,'mode':'keep_tracks'})
        assert not any(t['id']==outer for t in h.read()['tracks']) and h.track(track)
        h.edit('edit.undo'); assert h.read()['tracks']==before
        h.edit('edit.redo')
        return {'workspace':str(h.workspace),'organizationalSampleIdentical':True,'summingDb':delta,
                'depth':3,'muteSoloInheritance':True,'persistenceUndoRedo':True}


def main():
    parser=argparse.ArgumentParser(); parser.add_argument('--exe',type=__import__('pathlib').Path,default=ROOT/'app/AIForMusic.exe')
    args=parser.parse_args()
    try:
        result=contract(args.exe)
        result['multitrackIdentity']=multitrack_identity(args.exe)
        result['edges']=edges(args.exe)
        result['passed']=True
    except Exception: result={'passed':False,'error':traceback.format_exc()}
    (ROOT/'.runtime/folders.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf8')
    print(json.dumps(result,ensure_ascii=False,indent=2))
    return 0 if result['passed'] else 1

if __name__=='__main__': raise SystemExit(main())

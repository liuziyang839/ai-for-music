"""Control-only VCA acceptance against private native hosts and float audio."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import time
import traceback
from unittest.mock import patch

from test_v3 import ROOT, native_host, rms
from test_isolation_phase1 import source_file
from test_pdc import offline
from test_pdc import metrics
from test_stems import float_wav
import test_fader_live as fader
from integration import wait_for_job


def create(h, name, ids):
    return h.edit('vca.create', {'name': name, 'trackIds': ids})['vcaId']


def normalized(h, track, db):
    h.edit('track.gain', {'trackId': track, 'db': db})
    return next(p['value'] for p in h.read('automation.params', {'trackId': track}) if p['param'] == 'volume')


def curve(h, track, levels):
    points = [{'beat': beat, 'value': normalized(h, track, db)} for beat, db in levels]
    h.edit('automation.set', {'trackId': track, 'param': 'volume', 'points': points})


def signal(h):
    track = h.edit('track.add', {'kind': 'audio', 'name': 'Member'})['trackId']
    path = h.workspace/'signal.wav'
    source_file(path, seconds=8)
    h.edit('audio.import', {'trackId': track, 'path': str(path), 'startBeat': 0})
    h.edit('track.gain', {'trackId': track, 'db': 0})
    h.edit('track.gain', {'trackId': 'master', 'db': 0})
    return track


def delta(before, after):
    assert len(before) == len(after) and all(len(a) == len(b) for a, b in zip(before, after))
    maximum = max(abs(a-b) for ca, cb in zip(before, after) for a, b in zip(ca, cb))
    return {'maxAbsoluteDelta': maximum, 'maxDeltaDbFS': 20*math.log10(maximum) if maximum else None,
            'sampleIdentical': before == after}


def roundtrip(h, method, params):
    before = h.read()['tracks']
    result = h.edit(method, params)
    after = h.read()['tracks']
    h.edit('edit.undo')
    assert h.read()['tracks'] == before, (method, 'undo')
    h.edit('edit.redo')
    restored = h.read()['tracks']
    assert restored == after, (method, 'redo',
        {t['id']:{k:(t.get(k),r.get(k)) for k in t.keys()|r.keys() if t.get(k)!=r.get(k)}
         for t,r in zip(after,restored) if t!=r})
    return result


def reject(h, method, params):
    before = h.read()
    reply = h.client.request(method, params, expected_revision=before['revision'])
    assert not reply['ok'], reply
    after = h.read()
    assert before['revision'] == after['revision'] and before['tracks'] == after['tracks'], method


def nested_audio(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        member = signal(h)
        baseline = offline(h)
        child = create(h, 'Child', [member])
        parent = create(h, 'Parent', [child])
        assert offline(h) == baseline, 'Unity VCA changed samples'
        curve(h, member, [(0,-4), (.8,-4), (1.2,-10), (4,-10)])
        curve(h, child, [(0,-3), (.8,-3), (1.2,-7), (4,-7)])
        curve(h, parent, [(0,-6), (.8,-6), (1.2,-1), (4,-1)])
        audio = offline(h)
        measured = []
        for start, end, expected in ((.15,.3,-13), (.8,1.5,-18)):
            a, b = round(start*48000), round(end*48000)
            level = 20*math.log10(rms(audio[0][a:b])/rms(baseline[0][a:b]))
            assert abs(level-expected) < .01, (level, expected)
            measured.append({'expectedDb': expected, 'measuredDb': level})
        assert h.track(member)['gainDb'] == -10, 'VCA moved member fader'
        assert {v['id'] for v in h.track(member)['vcaControllers']} == {child,parent}
        other = create(h, 'Parallel', [member])
        roundtrip(h, 'vca.gain', {'vcaId': other, 'db': -2})
        parallel = offline(h)
        level = 20*math.log10(rms(parallel[0])/rms(audio[0]))
        assert abs(level+2) < .01, level
        before = offline(h)
        roundtrip(h, 'vca.combine', {'vcaId': parent})
        after = offline(h)
        combined = delta(before, after)
        assert combined['maxAbsoluteDelta'] < 10**(-90/20), combined
        assert any(a['param'].startswith('vca:') for a in h.track(member)['automation'])
        saved = h.read()['tracks']
        h.edit('project.save')
        h.edit('project.open', {'path': h.read()['projectPath']})
        assert h.read()['tracks'] == saved
        reopened = delta(after, offline(h))
        assert reopened['sampleIdentical'], reopened
        return {'workspace':str(h.workspace), 'nestedLevels':measured, 'multipleVcaDb':level,
                'memberFaderPreserved':True, 'combine':combined, 'persistence':reopened, 'undoRedo':True}


def membership(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        member = signal(h)
        baseline = offline(h)
        folder = h.edit('folder.create', {'name':'Folder', 'type':'organizational', 'trackIds':[member]})['folderId']
        child = create(h, 'Child', [folder])
        parent = create(h, 'Parent', [child,member])
        h.edit('vca.gain', {'vcaId':child, 'db':-3})
        h.edit('vca.gain', {'vcaId':parent, 'db':-6})
        audio = offline(h)
        level = 20*math.log10(rms(audio[0])/rms(baseline[0]))
        assert abs(level+9)<.01, 'Shared VCA ancestor was counted twice'
        reject(h, 'vca.assign', {'vcaId':child, 'trackIds':[parent]})
        reject(h, 'vca.assign', {'vcaId':parent, 'trackIds':[parent]})
        reject(h, 'vca.create', {'name':'Invalid','trackIds':['missing']})
        reject(h, 'audio.import', {'trackId':child,'path':str(h.workspace/'signal.wav'),'startBeat':0})
        reject(h, 'plugin.builtin', {'trackId':child,'type':'reverb'})
        reject(h, 'routing.output_set', {'trackIds':[child],'outputId':'master'})
        reject(h, 'track.freeze', {'trackId':child})
        roundtrip(h, 'track.mute', {'trackId':parent,'enabled':True})
        assert h.track(member)['muted'] and max(map(abs,offline(h)[0]))==0
        h.edit('track.mute', {'trackId':member,'enabled':True})
        h.edit('track.mute', {'trackId':parent,'enabled':False})
        assert h.track(member)['muted']
        h.edit('track.mute', {'trackId':member,'enabled':False})
        outsider = h.edit('track.add', {'name':'Outside','kind':'audio'})['trackId']
        h.edit('audio.import', {'trackId':outsider,'path':str(h.workspace/'signal.wav'),'startBeat':0})
        h.edit('track.solo', {'trackId':parent,'enabled':True})
        assert h.track(member)['solo'] and not h.track(outsider)['solo'] and offline(h)==audio
        h.edit('track.solo', {'trackId':parent,'enabled':False})
        h.edit('track.delete', {'trackId':outsider})
        roundtrip(h, 'vca.combine', {'vcaId':child})
        combined = delta(audio, offline(h))
        assert combined['maxAbsoluteDelta'] < 10**(-90/20), combined
        h.edit('vca.gain', {'vcaId':parent,'db':-12})
        changed = offline(h)
        level = 20*math.log10(rms(changed[0])/rms(baseline[0]))
        assert abs(level+15)<.01, 'Alternate live ancestry was baked twice'
        roundtrip(h, 'vca.unassign', {'vcaId':parent,'trackIds':[member]})
        roundtrip(h, 'vca.assign', {'vcaId':parent,'trackIds':[folder]})
        h.edit('folder.set_type', {'folderId':folder,'type':'summing'})
        level = 20*math.log10(rms(offline(h)[0])/rms(baseline[0]))
        assert abs(level+15)<.01, 'Summing folder applied controller gain twice'
        roundtrip(h, 'track.delete', {'trackId':member})
        roundtrip(h, 'vca.delete', {'vcaId':parent})
        return {'workspace':str(h.workspace),'folderAndNestedMembership':True,'sharedAncestorCountedOnce':True,
                'cyclesAndAudioRoutesRejected':True,'muteSoloInheritance':True,'alternateAncestryCombine':combined,
                'summingFolderDb':level,'assignUnassignDeleteUndo':True}


def modes(exe):
    results = {}
    for mode in ('off','read','touch','latch','write'):
        with native_host(exe, inputs=True, audio_config={}) as h:
            member = signal(h)
            vca = create(h, mode, [member])
            curve(h, vca, [(0,-6),(16,-6)])
            h.edit('track.automation_mode', {'trackId':vca,'mode':mode})
            original = h.track(vca)['automation']
            h.edit('transport.play')
            time.sleep(.15)
            revision = h.read()['revision']
            fader.live(h,'vca-mode','begin',{'method':'vca.gain','params':{'vcaId':vca}},revision=revision)
            fader.live(h,'vca-mode','update',value=-18,revision=revision)
            time.sleep(.15)
            fader.live(h,'vca-mode','end',value=-18,revision=revision)
            time.sleep(.2)
            h.edit('transport.stop')
            recorded = h.track(vca)['automation']
            if mode in ('off','read'):
                assert recorded == original, mode
            else:
                assert recorded != original and len(recorded[0]['points']) >= 3, mode
                h.edit('edit.undo')
                assert h.track(vca)['automation'] == original, (mode,'undo')
                h.edit('edit.redo')
                assert h.track(vca)['automation'] == recorded, (mode,'redo')
            assert h.track(member)['gainDb']==0
            results[mode]={'workspace':str(h.workspace),'points':len(recorded[0]['points']),'passed':True}
    return results


def edge_audio(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        member = signal(h)
        baseline = offline(h)
        child = create(h, 'Child', [member])
        parent = create(h, 'Parent', [child])
        measurements = {}
        for db in (-60,12):
            h.edit('vca.gain', {'vcaId':child,'db':db})
            h.edit('vca.gain', {'vcaId':parent,'db':db})
            audio = offline(h)
            measured = 20*math.log10(rms(audio[0])/rms(baseline[0]))
            assert abs(measured-db*2)<.01, (db,measured)
            measurements[str(db)] = measured
        before = offline(h)
        roundtrip(h,'vca.combine',{'vcaId':parent})
        assert delta(before,offline(h))['maxAbsoluteDelta']<10**(-90/20)
        h.edit('track.automation_mode',{'trackId':member,'mode':'off'})
        curve(h,child,[(0,-6),(1,-18),(4,-3)])
        before = offline(h)
        roundtrip(h,'vca.combine',{'vcaId':child})
        combined = delta(before,offline(h))
        assert combined['maxAbsoluteDelta']<10**(-90/20), combined
        disabled = create(h,'Off',[member])
        curve(h,disabled,[(0,-6),(4,-18)])
        h.edit('track.automation_mode',{'trackId':disabled,'mode':'off'})
        before = offline(h)
        roundtrip(h,'vca.combine',{'vcaId':disabled})
        assert delta(before,offline(h))['maxAbsoluteDelta']<10**(-90/20)
        # Selecting a member mode releases the baked read policy. Undo/redo must
        # restore both that policy and its rendered result in one transaction.
        before = offline(h)
        roundtrip(h, 'track.automation_mode', {'trackId':member, 'mode':'read'})
        after_mode = offline(h)
        h.edit('edit.undo')
        assert delta(before, offline(h))['sampleIdentical']
        h.edit('edit.redo')
        assert delta(after_mode, offline(h))['sampleIdentical']
        envelopes = [a for a in h.track(member)['automation'] if a['param'].startswith('vca:')]
        assert envelopes
        target = envelopes[0]
        before = offline(h)
        roundtrip(h, 'automation.set', {'trackId':member, 'param':target['param'], 'points':target['points']})
        after_edit = offline(h)
        h.edit('edit.undo')
        assert delta(before, offline(h))['sampleIdentical']
        h.edit('edit.redo')
        assert delta(after_edit, offline(h))['sampleIdentical']
        before = offline(h)
        result = wait_for_job(h.client,h.edit('track.freeze',{'trackId':member})['jobId'])
        assert result['ok'], result
        assert delta(before,offline(h))['maxAbsoluteDelta']<10**(-90/20)
        h.edit('track.unfreeze',{'trackId':member})
        muted = create(h,'Muted',[member])
        h.edit('track.mute',{'trackId':muted,'enabled':True})
        before = offline(h)
        roundtrip(h,'vca.combine',{'vcaId':muted})
        assert offline(h)==before
        return {'workspace':str(h.workspace),'extendedDbSums':measurements,'offMemberCombine':combined,
                'offVcaCombine':True,'bakedModeAndCurveUndoRedo':True,'freezeCombinedMember':True,'muteCombine':True}


def positive_audio(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        member = signal(h)
        clip = h.track(member)['clips'][0]['id']
        h.edit('clip.audio_set', {'clipId':clip, 'gainDb':-36})
        baseline = offline(h)
        child = create(h, 'Child', [member])
        parent = create(h, 'Parent', [child])
        curve(h, member, [(0,6),(.8,6),(1.2,-6),(4,-6)])
        curve(h, child, [(0,12),(.8,12),(1.2,8),(4,8)])
        curve(h, parent, [(0,12),(.8,12),(1.2,4),(4,4)])
        audio = offline(h)
        measured = []
        for start, end, expected in ((.15,.3,30),(.8,1.5,6)):
            a, b = round(start*48000), round(end*48000)
            db = 20*math.log10(rms(audio[0][a:b])/rms(baseline[0][a:b]))
            assert abs(db-expected)<.01, (db,expected)
            measured.append({'expectedDb':expected,'measuredDb':db,'errorDb':abs(db-expected)})
        assert abs(h.track(child)['gainDb']-8)<.001 and abs(h.track(parent)['gainDb']-4)<.001
        roundtrip(h, 'vca.combine', {'vcaId':parent})
        combined = delta(audio, offline(h))
        assert combined['maxAbsoluteDelta']<10**(-90/20), combined
        h.edit('edit.undo')
        for track in (member, child, parent):
            h.edit('automation.set', {'trackId':track, 'param':'volume', 'points':[]})
        h.edit('track.gain', {'trackId':member,'db':6})
        for track in (child,parent):
            h.edit('vca.gain', {'vcaId':track,'db':12})
            assert abs(h.track(track)['gainDb']-12)<.001
        grand = create(h, 'Grand', [parent])
        h.edit('vca.gain', {'vcaId':grand,'db':12})
        audio = offline(h)
        db = 20*math.log10(rms(audio[0])/rms(baseline[0]))
        assert abs(db-30)<.01, db
        assert h.track(member)['vcaGainLimited'] and abs(h.track(member)['effectiveGainDb']-30)<.001
        assert h.track(member)['gainDb']==6 and h.track(member)['plugins']==[]
        capped = {'requestedVcaDb':36,'expectedVcaDb':24,'memberDb':6,'measuredTotalDb':db}
        roundtrip(h,'vca.combine',{'vcaId':parent})
        saturated_combine = delta(audio,offline(h))
        assert saturated_combine['maxAbsoluteDelta']<10**(-90/20), saturated_combine
        h.edit('vca.gain',{'vcaId':child,'db':-12})
        db = 20*math.log10(rms(offline(h)[0])/rms(baseline[0]))
        assert abs(db-18)<.01 and not h.track(member)['vcaGainLimited'], db
        saved_audio = offline(h)
        saved = h.read()['tracks']
        h.edit('project.save')
        h.edit('project.open',{'path':h.read()['projectPath']})
        assert h.read()['tracks']==saved
        assert delta(saved_audio,offline(h))['sampleIdentical']
        h.edit('vca.gain',{'vcaId':child,'db':-100})
        assert max(map(abs,offline(h)[0]))==0, 'VCA bottom must silence every member'
        h.edit('vca.gain',{'vcaId':child,'db':12})
        h.edit('track.gain',{'trackId':member,'db':-100})
        assert max(map(abs,offline(h)[0]))==0, 'Positive VCA must preserve member silence'
        empty = roundtrip(h,'vca.create',{'name':'Empty','trackIds':[]})['vcaId']
        assert h.track(empty)['vcaMembers']==[]
        reject(h,'vca.gain',{'vcaId':empty,'db':12.1})
        reject(h,'vca.create',{'name':'Invalid','trackIds':'bad'})
        return {'workspace':str(h.workspace),'automatedPositiveNestedLevels':measured,'combine':combined,
                'saturation':capped,'saturatedCombine':saturated_combine,'postCombineDb':db,
                'positivePersistence':True,'hiddenGainStage':True,'memberAndVcaSilence':True,'emptyVca':True}


def sends_audio(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        member = signal(h)
        dry = h.edit('track.add',{'kind':'group','name':'Dry sink'})['trackId']
        ret = h.edit('track.add',{'kind':'return','name':'Return'})['trackId']
        h.edit('routing.output_set',{'trackIds':[member],'outputId':dry})
        h.edit('track.gain',{'trackId':dry,'db':-100})
        h.edit('track.gain',{'trackId':ret,'db':0})
        params = {'trackId':member,'returnId':ret,'db':0,'preFader':True}
        h.edit('routing.send_set',params)
        baseline = offline(h)
        vca = create(h,'Sends',[member])
        h.edit('vca.gain',{'vcaId':vca,'db':12})
        pre = delta(baseline,offline(h))
        assert pre['sampleIdentical'],pre
        h.edit('routing.send_set',{**params,'preFader':False})
        post = offline(h)
        db = 20*math.log10(rms(post[0])/rms(baseline[0]))
        assert abs(db-12)<.01,db
        h.edit('routing.send_set',params)
        assert delta(baseline,offline(h))['sampleIdentical']
        h.edit('routing.send_set',{**params,'preFader':False})
        before = offline(h)
        roundtrip(h,'vca.combine',{'vcaId':vca})
        combined = delta(before,offline(h))
        assert combined['maxAbsoluteDelta']<10**(-90/20),combined
        return {'workspace':str(h.workspace),'preFader':pre,'postFaderDb':db,'combinedPostFader':combined}


def positive_live(exe):
    results = {}
    for method,key in (('vca.gain','vcaId'),('track.gain','trackId')):
        with native_host(exe, inputs=True, audio_config={}) as h:
            member = fader.setup_signal(h)
            h.edit('transport.stop')
            for track in h.read()['tracks']:
                for clip in track['clips']:
                    h.edit('clip.audio_set',{'clipId':clip['id'],'gainDb':-30})
            parent = create(h,'Parent',[])
            child = create(h,'Child',[member])
            h.edit('vca.assign',{'vcaId':parent,'trackIds':[child]})
            h.edit('vca.gain',{'vcaId':parent,'db':12})
            h.edit('transport.play')
            time.sleep(.35)
            before = metrics(h)
            revision = h.read()['revision']
            gesture = 'positive-'+method
            fader.live(h,gesture,'begin',{'method':method,'params':{key:child}},revision=revision)
            for db in range(1,13):
                fader.live(h,gesture,'update',value=db,revision=revision)
                time.sleep(1/60)
            time.sleep(.2)
            first = metrics(h)['frames']
            time.sleep(.15)
            last = metrics(h)['frames']
            levels,jump = fader.levels(h,first,last)
            assert all(abs(p['db']-24)<.01 for p in levels),levels
            fader.live(h,gesture,'end',value=12,revision=revision)
            time.sleep(.15)
            after = metrics(h)
            assert after['graphLatencySamples']==before['graphLatencySamples']==0
            assert after['vcaGainInitialisations']==before['vcaGainInitialisations'], (before,after)
            assert after['callbackOverruns']==before['callbackOverruns']
            assert h.track(member)['gainDb']==0
            h.edit('edit.undo')
            assert abs(h.track(child)['gainDb'])<.001
            h.edit('edit.redo')
            assert abs(h.track(child)['gainDb']-12)<.001
            h.edit('transport.stop')
            revision = h.read()['revision']
            fader.live(h,gesture+'-cancel','begin',{'method':method,'params':{key:child}},revision=revision)
            fader.live(h,gesture+'-cancel','update',value=-12,revision=revision)
            fader.live(h,gesture+'-cancel','cancel',revision=revision)
            assert h.read()['revision']==revision and abs(h.track(child)['gainDb']-12)<.001
            results[method]={'workspace':str(h.workspace),'measuredDb':sum(p['db'] for p in levels)/len(levels),
                             'maxAdjacentSampleDelta':jump,'addedLatencySamples':0,'gainStageReinitialisations':0,
                             'callbackOverruns':0,'undoRedo':True,'cancel':True}
    return {'aliases':results}


def render_edges(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        member = signal(h)
        h.edit('clip.audio_set',{'clipId':h.track(member)['clips'][0]['id'],'gainDb':-36})
        vca = create(h,'Render control',[member])
        curve(h,vca,[(0,12),(.8,12),(1.2,-12),(16,-12)])
        before = offline(h)
        result = wait_for_job(h.client,h.edit('track.freeze',{'trackId':member})['jobId'])
        assert result['ok'],result
        frozen = delta(before,offline(h))
        assert frozen['maxAbsoluteDelta']<10**(-90/20),frozen
        h.edit('track.unfreeze',{'trackId':member})
        assert delta(before,offline(h))['maxAbsoluteDelta']<10**(-90/20)
        batch = h.edit('render.stems',{'mode':'tracks','startBeat':0,'endBeat':4,'format':'wav','bitDepth':32,'sampleRate':48000})
        assert batch['total']==1,batch
        result = wait_for_job(h.client,batch['jobId'])
        assert result['ok'] and [f['trackId'] for f in result['files']]==[member],result
        rate,audio = float_wav(result['files'][0]['path'])
        assert rate==48000
        stem = delta(before,[audio[0::2],audio[1::2]])
        assert stem['maxAbsoluteDelta']<10**(-90/20),stem
        return {'workspace':str(h.workspace),'freezeLiveVca':frozen,'unfreeze':True,'stemVcaGain':stem,'vcaHeadExcludedFromStems':True}


def realtime_output(exe):
    original = fader.setup_signal
    def setup(h):
        member = original(h)
        vca = create(h, 'Realtime', [member])
        time.sleep(.2)
        return vca
    with patch.object(fader, 'setup_signal', setup):
        return fader.realtime_case(exe)


def realtime(exe):
    return fader.realtime_gate(exe, source='vca', output=lambda: realtime_output(exe))


from realtime_lock import realtime_suite


@realtime_suite('positive_live', 'realtime')
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only')
    args = parser.parse_args()
    cases = {'nested':nested_audio,'membership':membership,'modes':modes,'edges':edge_audio,
             'positive':positive_audio,'sends':sends_audio,'positive_live':positive_live,'render_edges':render_edges,
             'realtime':realtime,'realtime_output':realtime_output}
    report = {'executableSha256':hashlib.sha256(args.exe.read_bytes()).hexdigest(),'cases':{},'passed':False}
    for name in args.only.split(',') if args.only else [key for key in cases if key != 'realtime_output']:
        print('START',name,flush=True)
        try:
            result = {'passed':True,'measurements':cases[name](args.exe)}
        except Exception as error:
            result = {'passed':False,'error':traceback.format_exc(),'diagnostics':fader.failure_diagnostics(error)}
        report['cases'][name] = result
        report['passed'] = all(c['passed'] for c in report['cases'].values())
        (ROOT/'.runtime/vca.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
        print('DONE',name,result['passed'],flush=True)
    return 0 if report['passed'] else 1


if __name__=='__main__':
    raise SystemExit(main())

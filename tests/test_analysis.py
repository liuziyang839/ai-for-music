"""Native audio-analysis acceptance. Fixtures are synthesized here, never downloaded."""
from __future__ import annotations
import argparse
import hashlib
import json
import math
import subprocess
from pathlib import Path
import site
import statistics
import sys
import time
import traceback
import uuid
import wave

from test_v3 import ROOT, native_host, pcm, stable, wait_until
site.addsitedir(str(ROOT/'.tools/python'))
import numpy as np

REPORT = ROOT/'.runtime/analysis.json'
SEED = 734105

class GateError(AssertionError):
    def __init__(self, message, metrics):
        super().__init__(message)
        self.metrics = metrics

def gate(condition, message, metrics):
    if not condition: raise GateError(message, metrics)

def corpus_folder():
    folder = ROOT/'.runtime'/('analysis-corpus-'+uuid.uuid4().hex[:8])
    folder.mkdir(parents=True)
    return folder

def mono(path):
    rate, channels = pcm(path)
    return rate, np.mean(np.asarray(channels), axis=0)

def note_metrics(reference, predicted, tolerance=.05, drum=False):
    matched = []
    missing = []
    remaining = set(range(len(predicted)))
    for ref in reference:
        options = [i for i in remaining if predicted[i]['pitch'] == ref['pitch'] and
                   abs(predicted[i]['startSeconds']-ref['startSeconds']) <= tolerance]
        if options:
            index = min(options, key=lambda i: abs(predicted[i]['startSeconds']-ref['startSeconds']))
            remaining.remove(index)
            matched.append(abs(predicted[index]['startSeconds']-ref['startSeconds']))
        else: missing.append(ref)
    return dict(f1=2*len(matched)/max(1,len(reference)+len(predicted)),
                maximumOnsetErrorSeconds=max(matched,default=0),truePositives=len(matched),
                referenceCount=len(reference),predictedCount=len(predicted),
                reference=reference,predicted=predicted,missing=missing,
                extra=[predicted[i] for i in sorted(remaining)])

def oscillator(h):
    created = h.edit('plugin.builtin', {'type':'4osc','newTrack':True})
    h.edit('track.gain', {'trackId':created['trackId'],'db':0})
    h.edit('track.gain', {'trackId':'master','db':0})
    h.edit('plugin.state_set', {'instanceId':created['instanceId'], 'properties':{'waveShape1':1,'reverbOn':False}})
    return created['trackId']

def melody_fixture(h, folder):
    track = oscillator(h)
    pitches = [48,55,60,60,64,67,72,69,62,50,57,65]
    notes = [dict(pitch=p,startBeat=.5+i*1.5,lengthBeats=1.10,velocity=88+(i%3)*8) for i,p in enumerate(pitches)]
    h.edit('midi.add',dict(trackId=track,startBeat=0,lengthBeats=20,notes=notes))
    rendered,_ = h.render(20)
    rate,audio = mono(rendered['path'])
    # Continuous time-warp adds 22-cent 5.3-Hz vibrato to native FourOsc audio.
    t=np.arange(len(audio))/rate
    speed=2**(.22*np.sin(2*np.pi*5.3*t)/12)
    warped=np.interp(np.cumsum(speed)-1,np.arange(len(audio)),audio,left=0,right=0)
    signal=warped.copy()
    for delay,gain in [(.037,.09),(.061,.055),(.097,.025)]:
        shift=round(delay*rate);signal[shift:]+=gain*warped[:-shift]
    noise=np.random.default_rng(SEED).normal(0,1,len(signal))
    noise*=np.sqrt(np.mean(signal**2))*10**(-30/20)/np.sqrt(np.mean(noise**2))
    path=folder/'melody-vibrato-noise-reverb.wav';write_audio(path,signal+noise,rate)
    return path,[dict(pitch=n['pitch'],startSeconds=n['startBeat']*.5,endSeconds=(n['startBeat']+n['lengthBeats'])*.5) for n in notes]

def melody_accuracy(exe):
    folder=corpus_folder()
    with native_host(exe) as h:
        path,reference=melody_fixture(h,folder)
        result,_,_=job(h,'analysis.audio_to_midi',dict(path=str(path),mode='melody',pitchBends=True))
        assert result['ok'],result
        metrics=note_metrics(reference,result['notes'])
        metrics.update(secondsPerMinute=result['secondsPerMinute'],algorithm=result['algorithm'],seed=SEED,
                       pitchBendCount=len(result['pitchBends']),bendRange=result['bendRangeSemitones'],file=str(path))
        metrics['wrongPitchCount']=sum(1 for p in result['notes'] if not any(r['pitch']==p['pitch'] and abs(r['startSeconds']-p['startSeconds'])<.10 for r in reference))
        metrics['extraVibratoNotes']=max(0,len(result['notes'])-len(reference))
        gate(metrics['f1']>=.95 and metrics['maximumOnsetErrorSeconds']<=.05 and metrics['wrongPitchCount']==0 and metrics['extraVibratoNotes']==0,
             'Melody accuracy gate',metrics)
        return metrics

def kits(h):
    added=h.edit('plugin.builtin',dict(type='afm_drum_machine',newTrack=True))
    result={}
    for style in [808,909]:
        loaded=h.edit('drum.kit_load',dict(trackId=added['trackId'],kit=style))
        result[style]={p['note']:mono(p['file'])[1] for p in loaded['pads']}
    return result

def pattern(style, beats=16):
    events=[]
    for b in range(beats):
        if style=='four_floor':
            events.extend([(b,36,.85),(b+.5,42,.46)])
            if b%2: events.append((b,38,.7))
        elif style=='rock':
            events.extend([(b,36 if b%2==0 else 38,.9),(b+.5,42,.38)])
            if b%4==2:events.append((b+.75,36,.65))
        elif style=='syncopated':
            events.extend([(b,36 if b%2==0 else 38,.9),(b+.5,42,.42)])
            if b%4==0: events.append((b+.75,36,.7))
        else:
            events.extend([(b,36 if b%2==0 else 38,.9),(b+2/3,42,.45)])
            if b%4==3: events.append((b+.75,39,.5))
    return sorted(events)

def mix_pattern(samples, events, bpm, lead=.173):
    length=lead+(max(e[0] for e in events)+1)*60/bpm+1.3
    audio=np.zeros(round(length*48000))
    for beat,pitch,gain in events:
        sound=samples[pitch]*gain;start=round((lead+beat*60/bpm)*48000)
        audio[start:start+len(sound)]+=sound
    return audio*.5/max(1,np.max(np.abs(audio)))

def rhythm_accuracy(exe):
    folder=corpus_folder();rows=[];drum_rows=[]
    with native_host(exe) as h:
        samples=kits(h)
        for style_index,style in enumerate(['four_floor','rock','syncopated','swing']):
            for bpm in [60,75,90,110,128,150,175,200]:
                kit=808 if style_index%2==0 else 909
                events=pattern(style)
                path=folder/f'{style}-{bpm}.wav';write_audio(path,mix_pattern(samples[kit],events,bpm))
                result,_,_=job(h,'analysis.tempo',dict(path=str(path)))
                assert result['ok'],result
                errors=[abs(c['bpm']-bpm) for c in result['candidates']]
                rows.append(dict(style=style,kit=kit,expectedBpm=bpm,expectedFirstBeat=.173,
                                 firstBeatErrorSeconds=abs(result['firstBeatSeconds']-.173),
                                 preferredCorrect=errors[0]<=.5,eitherCorrect=min(errors)<=.5,result=result))
        # All four classes and overlapping hits, at varied levels, for both kits.
        all_classes=[(i*.75,n,.55+.1*(i%4)) for i,n in enumerate([36,38,42,39,41,45,46,40,56,37,44,49,51,43,47,48])]
        all_classes += [(12,36,.9),(12,42,.5),(13,38,.8),(13,42,.45),(14,36,.9),(14,38,.75)]
        dense=[(i*.25,42,.38+.07*(i%3)) for i in range(48)]
        dense += [(i,36 if i%2==0 else 38,.85) for i in range(12)]
        dense += [(3.375,39,.55),(7.375,38,.45)]
        for kit,label,events,bpm in [(k,l,e,b) for k in [808,909] for l,e,b in [('classes',all_classes,110),('dense-ornaments',dense,140)]]:
            path=folder/f'{label}-{kit}.wav';write_audio(path,mix_pattern(samples[kit],events,bpm))
            result,_,_=job(h,'analysis.audio_to_midi',dict(path=str(path),mode='drums'))
            assert result['ok'],result
            cls=lambda n:36 if n==36 else 38 if n in [38,40] else 42 if n in [42,44,46] else 39
            reference=[dict(pitch=cls(n),startSeconds=.173+b*60/bpm) for b,n,_ in sorted(events)]
            row=note_metrics(reference,result['notes']);row['kit']=kit;row['pattern']=label;row['secondsPerMinute']=result['secondsPerMinute']
            # Onset F1 counts hit positions independently of their class, while
            # classification accuracy counts matched hit classes (incl. overlaps).
            onset_ref=[dict(pitch=0,startSeconds=r['startSeconds']) for r in reference]
            onset_pred=[dict(pitch=0,startSeconds=r['startSeconds']) for r in result['notes']]
            onset=note_metrics(onset_ref,onset_pred)
            row['onsetF1']=onset['f1'];row['classificationAccuracy']=row['truePositives']/max(1,onset['truePositives'])
            drum_rows.append(row)
    metrics=dict(tempoCases=rows,drumCases=drum_rows,
                 preferredAccuracy=sum(r['preferredCorrect'] for r in rows)/len(rows),
                 eitherAccuracy=sum(r['eitherCorrect'] for r in rows)/len(rows),
                 maximumFirstBeatErrorSeconds=max(r['firstBeatErrorSeconds'] for r in rows),
                 onsetF1=min(r['onsetF1'] for r in drum_rows),classificationAccuracy=min(r['classificationAccuracy'] for r in drum_rows),
                 modifiedTempoCases=[],tempoCorpusAudit='All 32 original cases retain kick/snare backbeat accents; no case removed or changed')
    gate(metrics['preferredAccuracy']>=.9 and metrics['eitherAccuracy']==1 and metrics['maximumFirstBeatErrorSeconds']<=.020 and
         metrics['onsetF1']>=.95 and metrics['classificationAccuracy']>=.9,'Rhythm accuracy gates',metrics)
    return metrics

def key_accuracy(exe):
    folder=corpus_folder();rows=[]
    with native_host(exe) as h:
        track=oscillator(h);notes=[];sections=[];at=0
        for minor in [False,True]:
            for root in range(12):
                for progression in [0,1]:
                    chords=([0,5,7,0] if progression==0 else [0,2,7,0])
                    scale=[0,2,3,5,7,8,10] if minor else [0,2,4,5,7,9,11]
                    begin=at
                    for index,degree in enumerate(chords):
                        dur=2 if index in [0,3] else 1
                        base=48+root
                        if degree==0:intervals=[0,3 if minor else 4,7]
                        elif degree==5:intervals=[5,8 if minor else 9,12]
                        elif degree==7:intervals=[7,11,14]
                        else:intervals=[2,5,8 if minor else 9]
                        for interval in intervals:notes.append(dict(pitch=base+interval,startBeat=at,lengthBeats=dur-.06,velocity=90))
                        notes.append(dict(pitch=base+degree-12,startBeat=at,lengthBeats=dur-.06,velocity=100))
                        at+=dur
                    sections.append(dict(firstSeconds=begin*.5,endSeconds=at*.5,root=root,mode='minor' if minor else 'major',progression=progression));at+=.4
        h.edit('midi.add',dict(trackId=track,startBeat=0,lengthBeats=at,notes=notes))
        rendered,_=h.render(at)
        for section in sections:
            result,_,_=job(h,'analysis.key',dict(path=rendered['path'],firstSeconds=section['firstSeconds'],endSeconds=section['endSeconds']))
            assert result['ok'],result
            correct=[c['root']==section['root'] and c['mode']==section['mode'] for c in result['candidates']]
            rows.append(dict(**section,top1=correct[0],top3=any(correct),result=result))
    metrics=dict(cases=rows,top1Accuracy=sum(r['top1'] for r in rows)/len(rows),top3Accuracy=sum(r['top3'] for r in rows)/len(rows))
    gate(metrics['top1Accuracy']>=.85 and metrics['top3Accuracy']>=.98,'Key accuracy gates',metrics);return metrics

def foundation(exe):
    import ctypes
    kernel=ctypes.WinDLL('kernel32',use_last_error=True)
    kernel.OpenProcess.restype=ctypes.c_void_p
    kernel.CloseHandle.argtypes=[ctypes.c_void_p]
    kernel.WaitForSingleObject.argtypes=[ctypes.c_void_p,ctypes.c_uint32]
    folder=corpus_folder();rate=22050
    t=np.arange(rate*120)/rate
    signal=.22*np.sin(2*np.pi*220*t)+.15*np.sin(2*np.pi*330*t)+.13*np.sin(2*np.pi*440*t)
    source=folder/'long-inference.wav';write_audio(source,signal,rate)
    short=folder/'minute-inference.wav';write_audio(short,signal[:rate*60],rate)
    cancelled=[]
    with native_host(exe,inputs=True,audio_config={}) as h:
        track=h.edit('track.add',dict(kind='audio',name='Concurrent synthetic playback'))['trackId']
        h.edit('audio.import',dict(trackId=track,path=str(source),startBeat=0))
        h.edit('transport.play')
        before=wait_until(lambda: s if 'callbackOverruns' in (s:=h.metrics()) else None,'Callback metrics')
        kernel.GetProcessHandleCount.argtypes=[ctypes.c_void_p,ctypes.POINTER(ctypes.c_uint32)]
        host_handle=kernel.OpenProcess(0x400,False,h.process.pid)
        assert host_handle
        def handle_count():
            count=ctypes.c_uint32()
            assert kernel.GetProcessHandleCount(host_handle,ctypes.byref(count))
            return count.value
        handle_counts=[]
        for i in range(5):
            started=h.read('analysis.inference_probe',dict(path=str(source)))
            status=wait_until(lambda: (s if (s:=h.read('jobs.get',started)).get('progress',0)>=.16 and s.get('message')=='CPU inference' and s['running'] else None),'Active inference',timeout=30)
            pid=status['workerPid'];handle=kernel.OpenProcess(0x100000,False,pid)
            assert handle,pid
            h.read('analysis.cancel',started)
            ended=h.read('jobs.get',started)
            assert not ended['running'] and ended['result'].get('cancelled'),ended
            assert kernel.WaitForSingleObject(handle,2000)==0,('Worker still alive',pid)
            kernel.CloseHandle(handle)
            cancelled.append(dict(pid=pid,progress=status['progress'],message=status['message'],exited=True,result=ended['result']))
            handle_counts.append(handle_count())
        result,_,progress=job(h,'analysis.inference_probe',dict(path=str(short)))
        assert result['ok'],result
        assert result['audioSeconds']==60 and result['inferenceWindows']>=36 and result['inferenceSeconds']>0,result
        after=h.metrics()
        h.edit('transport.stop')
        overruns=after['callbackOverruns']-before['callbackOverruns']
        manifest=h.read('analysis.models',dict(licenses=True))
        assert all(n['text'].strip() for n in manifest['notices'])
        model=exe.parent/'models/basic-pitch.onnx';original=model.read_bytes()
        try:
            modified=bytearray(original);modified[len(modified)//2]^=0x01;model.write_bytes(modified)
            bad,_,_=job(h,'analysis.inference_probe',dict(path=str(short)))
            assert not bad['ok'] and 'SHA-256' in bad['error'],bad
        finally:model.write_bytes(original)
        restored,_,_=job(h,'analysis.inference_probe',dict(path=str(short)))
        assert restored['ok'],restored
        kernel.CloseHandle(host_handle)
        metrics=dict(cancelledWorkers=cancelled,cancelledCount=len(cancelled),workerProcessIsolation=True,
                     hostHandleCountsAfterCancel=handle_counts,hostHandlesStable=max(handle_counts[1:])<=handle_counts[0],
                     callbackOverrunsDuringInference=overruns,completedInference=result,modelTamperRejected=bad,
                     restoredModelWorks=True,modelSha256=hashlib.sha256(original).hexdigest(),manifest=manifest,
                     progressObserved=progress,workspace=str(h.workspace))
        gate(overruns==0 and metrics['hostHandlesStable'],'Inference audio callback/resource gate',metrics)
        return metrics

def application(exe):
    folder=corpus_folder()
    with native_host(exe) as h:
        path,reference=melody_fixture(h,folder)
        h.edit('track.mute',dict(trackId=h.read()['tracks'][-1]['id'],enabled=True))
        track=h.edit('track.add',dict(kind='audio',name='Keep original'))['trackId']
        clip=h.edit('audio.import',dict(trackId=track,path=str(path),startBeat=4))['clipId']
        source_before=stable(h.track(track));before_count=len(h.read()['tracks'])
        result,jid,_=job(h,'analysis.audio_to_midi',dict(clipId=clip,mode='melody',pitchBends=True))
        assert result['ok'],result
        applied=h.edit('analysis.apply_midi',dict(jobId=jid))
        new_track=applied['trackId'];content=stable(h.track(new_track))
        assert len(h.read()['tracks'])==before_count+1 and len(content['clips'][0]['notes'])==len(result['notes'])
        assert source_before==stable(h.track(track))
        invalid=h.client.request('analysis.apply_midi',dict(jobId=jid),expected_revision=h.read()['revision'])
        assert not invalid['ok'] and 'already applied' in invalid['error'],invalid
        h.edit('edit.undo')
        assert len(h.read()['tracks'])==before_count and source_before==stable(h.track(track))
        h.edit('edit.redo');assert stable(h.track(new_track))==content
        key_path=folder/'C-major.wav';tt=np.arange(48000*3)/48000
        write_audio(key_path,sum(.08*np.sin(2*np.pi*440*2**((n-69)/12)*tt) for n in [48,60,64,67]))
        kr,kid,_=job(h,'analysis.key',dict(path=str(key_path)));assert kr['ok'],kr
        h.edit('analysis.apply_key',dict(jobId=kid,candidate=0))
        assert h.read()['midiEditor']['root']==kr['candidates'][0]['root']
        saved_content=stable(h.track(new_track))
        assert saved_content['clips'][0]['notes']==content['clips'][0]['notes']
        project=h.read()['projectPath'];h.edit('project.save');h.edit('project.open',dict(path=project))
        gate(stable(h.track(new_track))==saved_content and stable(h.track(track))==source_before,'Analysis save/reopen persistence',
             dict(midiBefore=saved_content,midiAfter=stable(h.track(new_track)),audioBefore=source_before,audioAfter=stable(h.track(track))))
        stale=h.client.request('analysis.apply_key',dict(jobId=kid,candidate=1),expected_revision=h.read()['revision'])
        assert not stale['ok'] and 'another project' in stale['error'],stale
        return dict(midiTracks=True,originalUnchanged=True,singleUndoRedo=True,saveReopen=True,
                    duplicateRejected=True,staleProjectRejected=True,keyApplied=True,workspace=str(h.workspace))

def envelope_attacks(signal, rate, window_ms=12):
    # More than half a low drum period avoids counting each tail cycle. Observe
    # the complete render; no expected-grid windows or first-N truncation.
    hop=round(rate*.002);window=round(rate*window_ms/1000)
    sums=np.r_[0.,np.cumsum(signal*signal)]
    offsets=np.arange(0,len(signal)-window,hop)
    envelope=np.sqrt(np.maximum(0,(sums[offsets+window]-sums[offsets])/window))
    selected=[];threshold=max(envelope)*.16;active=False
    for i,value in enumerate(envelope):
        if value>threshold and not active:
            selected.append(float((offsets[i]+window*.5)/rate));active=True
        elif value<threshold*.5:active=False
    return selected

def stretch_alignment(exe):
    from test_pdc import offline
    folder=corpus_folder()
    with native_host(exe) as h:
        samples=kits(h)[909]
        events=[(i,36 if i%2==0 else 38,.8) for i in range(16)]
        path=folder/'nonzero-leading-beat.wav';write_audio(path,mix_pattern(samples,events,100,lead=.173))
        for t in h.read()['tracks']:h.edit('track.mute',dict(trackId=t['id'],enabled=True))
        track=h.edit('track.add',dict(kind='audio',name='Stretch alignment'))['trackId']
        h.edit('track.gain',dict(trackId=track,db=0));h.edit('track.gain',dict(trackId='master',db=0))
        clip=h.edit('audio.import',dict(trackId=track,path=str(path),startBeat=3))['clipId']
        result,jid,_=job(h,'analysis.tempo',dict(clipId=clip))
        assert result['ok'],result
        before=stable(h.track(track))
        h.edit('analysis.apply_tempo',dict(jobId=jid,action='project'))
        assert abs(h.read()['bpm']-result['candidates'][0]['bpm'])<1e-6
        h.edit('edit.undo');assert h.read()['bpm']==120
        assert stable(h.track(track))==before
        h.edit('analysis.apply_tempo',dict(jobId=jid,action='stretch'))
        rendered,_=h.render(24)
        sr,signal=mono(rendered['path'])
        # Preserve the old raw observation, then independently measure the full
        # render with a cycle-stable envelope. An inserted extra attack must fail.
        hop=round(sr*.002)
        envelope=np.sqrt(np.mean(signal[:len(signal)//hop*hop].reshape(-1,hop)**2,axis=1))
        selected=[];threshold=max(envelope)*.16
        active=False
        for i,value in enumerate(envelope):
            if value>threshold and not active:
                at=i*.002
                if not selected or at-selected[-1]>.20:selected.append(at)
                active=True
            elif value<threshold*.5:active=False
        legacy=selected;selected=envelope_attacks(signal,sr)
        expected=[2+i*.5 for i in range(16)]
        errors=[abs(s-t) for s,t in zip(selected,expected)]
        injected=signal.copy();extra_at=round(10.15*sr)
        injected[extra_at:extra_at+round(.1*sr)]+=signal[round(2.5*sr):round(2.6*sr)]
        injected_attacks=envelope_attacks(injected,sr)
        metrics=dict(detectedAttacks=selected,expectedAttacks=expected,legacyThresholdTriggers=legacy,
                     duplicateAttackCount=max(0,len(selected)-16),observerDetectsInjectedDuplicate=len(injected_attacks)>16,
                     gridErrorSeconds=errors,maximumGridErrorSeconds=max(errors,default=1),result=result,
                     initialClipStartBeat=3,leadingSilenceSeconds=.173,projectTempoUndo=True)
        gate(len(selected)==16 and max(errors)<=.010 and metrics['observerDetectsInjectedDuplicate'],'Stretched audio grid/no-repeat gate',metrics)
        h.edit('edit.undo');assert stable(h.track(track))==before
        return metrics

def ui_workflow(exe):
    from test_builtin_production_ui import production_host
    with production_host(exe,'analysis',harness='analysis_ui_harness.tsx') as (host,config,result,ready,done,assets):
        assert done.wait(180), ('Analysis UI timed out',str(host.workspace))
        assert result.get('ok'),result
        return dict(result,workspace=str(host.workspace),deployedAssetSha256=assets)


def job(h, method, params, *, timeout=90):
    before = h.read()['revision']
    started = h.read(method, params)
    assert h.read()['revision'] == before, (method, 'Analysis must not edit the project')
    deadline = time.monotonic() + timeout
    progress = []
    while time.monotonic() < deadline:
        state = h.read('jobs.get', {'jobId': started['jobId']})
        progress.append(state.get('progress', 0))
        if not state['running']:
            assert h.read()['revision'] == before
            return state['result'], started['jobId'], progress
        time.sleep(.015)
    raise AssertionError('Analysis job timed out', method, started, state)


def write_audio(path, samples, rate=48000):
    samples = np.asarray(samples)
    if samples.ndim == 1: samples = samples[:, None]
    with wave.open(str(path), 'wb') as output:
        output.setparams((samples.shape[1], 2, rate, 0, 'NONE', 'not compressed'))
        output.writeframes(np.clip(np.rint(samples*32767), -32768, 32767).astype('<i2').tobytes())


def contracts(exe):
    with native_host(exe) as h:
        track = h.edit('track.add', {'kind': 'instrument', 'name': 'Known FourOsc'})['trackId']
        h.edit('midi.add', {'trackId': track, 'startBeat': 0, 'lengthBeats': 8, 'notes': [
            dict(pitch=60+i*2, startBeat=.4+i*1.5, lengthBeats=1, velocity=90) for i in range(4)]})
        rendered, _ = h.render(8)
        result, _, progress = job(h, 'analysis.tempo', {'path': rendered['path']})
        assert result['ok'], result
        assert result['algorithm'] and result['audioSeconds'] > 0 and result['secondsPerMinute'] >= 0, result
        assert progress and all(0 <= p <= 1 for p in progress)
        invalid = h.client.request('analysis.audio_to_midi', {'path': rendered['path'], 'mode': 'invalid'})
        assert not invalid['ok']
        return dict(workspace=str(h.workspace), nativeJob=True, progress=progress, result=result)


CASES = {'contracts': contracts,'melody':melody_accuracy,'rhythm':rhythm_accuracy,'key':key_accuracy,
         'foundation':foundation,'application':application,'stretch':stretch_alignment}
CASES['ui']=ui_workflow


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--stage', choices=['A', 'B', 'all'], default='A')
    parser.add_argument('--only')
    parser.add_argument('--report', type=Path, default=REPORT)
    args = parser.parse_args()
    report = dict(stage=args.stage, executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                  passed=False, cases={}, corpus='Native FourOsc/sampler/program-synthesized drum kits; scripted noise/vibrato/reverb')
    for name in args.only.split(',') if args.only else CASES:
        print('START analysis', name, flush=True)
        started = time.monotonic()
        try: row = dict(passed=True, metrics=CASES[name](args.exe))
        except Exception as error:
            row = dict(passed=False, error=traceback.format_exc())
            if isinstance(error,GateError):row['metrics']=error.metrics
        row['seconds'] = time.monotonic()-started
        report['cases'][name] = row
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE analysis', name, row['passed'], flush=True)
        if not row['passed']: print(row['error'], flush=True)
    report['passed'] = all(r['passed'] for r in report['cases'].values())
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

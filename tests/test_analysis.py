"""Native audio-analysis acceptance. Fixtures are synthesized here, never downloaded."""
from __future__ import annotations
import argparse
import hashlib
import json
import math
import os
import shutil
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
from windows_handles import ProcessHandles, sustained_handles_stable
site.addsitedir(str(ROOT/'.tools/python'))
import numpy as np

REPORT = ROOT/'.runtime/analysis.json'
SEED = 734105
REFERENCE_PYTHON = None
REQUIRE_REFERENCE = False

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
                precision=len(matched)/max(1,len(predicted)),recall=len(matched)/max(1,len(reference)),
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

def foundation(exe, harmony=False):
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
        handle_counts=[];raw_handle_counts=[];handle_observations=[];handle_snapshots=[]
        method='analysis.audio_to_midi' if harmony else 'analysis.inference_probe'
        params=dict(mode='harmony') if harmony else {}
        with ProcessHandles(h.process.pid) as handles:
            initial_handles,initial_observations=handles.quiescent_count()
            handle_snapshots.append(dict(cycle=0,**handles.snapshot()))
            for i in range(50):
                started=h.read(method,dict(path=str(source),**params))
                status=wait_until(lambda: (s if (s:=h.read('jobs.get',started)).get('progress',0)>=(.30 if harmony else .16) and s.get('message')=='CPU inference' and s['running'] else None),'Active inference',timeout=30)
                pid=status['workerPid'];handle=kernel.OpenProcess(0x100000,False,pid)
                assert handle,pid
                try:
                    h.read('analysis.cancel',started)
                    ended=h.read('jobs.get',started)
                    assert not ended['running'] and ended['result'].get('cancelled'),ended
                    assert kernel.WaitForSingleObject(handle,2000)==0,('Worker still alive',pid)
                finally:kernel.CloseHandle(handle)
                cancelled.append(dict(pid=pid,progress=status['progress'],message=status['message'],exited=True,result=ended['result']))
                raw_handle_counts.append(handles.count())
                # A reply can arrive before the control socket closes, and the
                # capture writer briefly opens files for atomic metrics replacement.
                # Sample an unchanged 150 ms plateau, without selecting a minimum.
                count,observations=handles.quiescent_count()
                handle_counts.append(count);handle_observations.append(observations)
                if i in (0,29,49):handle_snapshots.append(dict(cycle=i+1,**handles.snapshot()))
        result,_,progress=job(h,method,dict(path=str(short),**params))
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
            bad,_,_=job(h,method,dict(path=str(short),**params))
            assert not bad['ok'] and 'SHA-256' in bad['error'],bad
        finally:model.write_bytes(original)
        restored,_,_=job(h,method,dict(path=str(short),**params))
        assert restored['ok'],restored
        metrics=dict(cancelledWorkers=cancelled,cancelledCount=len(cancelled),workerProcessIsolation=True,
                     hostHandleCountsAfterCancel=handle_counts,hostHandleCountsImmediatelyAfterCancel=raw_handle_counts,
                     hostHandleInitialCount=initial_handles,hostHandleInitialObservations=initial_observations,
                     hostHandleQuiescenceObservations=handle_observations,hostHandleSnapshots=handle_snapshots,
                     hostHandlesStable=sustained_handles_stable(handle_counts),
                     hostHandleSampling=dict(cycles=50,constantTail=20,plateauMilliseconds=150,pollMilliseconds=20,
                                             timeoutSeconds=3,requireConstantTail=True),
                     callbackOverrunsDuringInference=overruns,completedInference=result,modelTamperRejected=bad,inferenceMethod=method,
                     capturedFramesDuringInference=after['capturedFrames']-before['capturedFrames'],
                     restoredModelWorks=True,modelSha256=hashlib.sha256(original).hexdigest(),manifest=manifest,
                     progressObserved=progress,workspace=str(h.workspace))
        gate(overruns==0 and metrics['hostHandlesStable'] and metrics['capturedFramesDuringInference']>0,'Inference audio callback/resource gate',metrics)
        return metrics

POLYPHONY_PROGRESSIONS = {
    'tune-original': [[48,55],[50,57],[53,60],[55,62],
        [48,52,55],[45,48,52],[53,57,60],[55,59,62],
        [48,52,55,59],[50,53,57,60],[53,57,60,64],[55,59,62,65]],
    'tune-alternate': [[52,59],[47,54],[45,52],[50,57],
        [52,55,59],[48,52,57],[47,50,54],[50,54,57],
        [52,55,59,62],[48,52,55,59],[45,48,52,55],[47,50,54,57]],
    'holdout-minor': [[46,53],[51,58],[48,55],[53,60],
        [46,49,53],[51,55,58],[48,51,55],[53,57,60],
        [46,49,53,56],[51,55,58,62],[48,51,55,58],[53,57,60,64]],
    'holdout-voicing': [[43,55],[49,56],[54,61],[47,54],
        [43,50,59],[49,53,56],[54,57,61],[47,50,54],
        [43,50,55,59],[49,53,56,60],[54,57,61,64],[47,50,54,57]],
}

def polyphony_cases(split):
    """Split definitions are fixed before tuning; no held-out metrics enter selection."""
    progressions = (['tune-original','tune-alternate'] if split=='tuning'
                    else ['holdout-minor','holdout-voicing'])
    timbres = ['piano-warm','piano-bright'] + ([] if split=='tuning' else ['electric-piano','plucked-guitar'])
    seeds = [734105,194812] if split=='tuning' else [918273,582901]
    return [dict(split=split,timbre=timbre,progression=progression,seed=seeds[i],
                 decorated=progression!='tune-original')
            for timbre in timbres for i,progression in enumerate(progressions)]

def polyphony_fixture(h, folder, variant=0, spec=None):
    spec=spec or dict(timbre='piano-warm' if variant==0 else 'piano-bright',
                      progression='tune-original',seed=SEED,decorated=False)
    chords=POLYPHONY_PROGRESSIONS[spec['progression']]
    timbre=spec['timbre'];rng=np.random.default_rng(spec['seed'])
    if 'rhythm' in spec:
        from polyphony_short_corpus import short_notes
        notes,render_beats=short_notes(spec,chords)
    else:
        notes=[];render_beats=38
        for index,chord in enumerate(chords):
            for pitch in chord:
                velocity=int(rng.integers(82,112)) if spec['decorated'] else 96+index%3*5
                notes.append(dict(pitch=pitch,startBeat=.5+index*3,lengthBeats=2.35,velocity=velocity))
    pitches=sorted({n['pitch'] for n in notes});instance=None;track=None
    rate=48000;t=np.arange(rate*3)/rate
    for slot,pitch in enumerate(pitches):
        freq=440*2**((pitch-69)/12)
        signal=np.zeros(len(t))
        for harmonic in range(1,9):
            if timbre in ['piano-warm','piano-bright']:
                amplitude=1/harmonic**(1.6 if timbre=='piano-warm' else 1.25)
                signal+=amplitude*np.exp(-t*(.8+.22*harmonic))*np.sin(2*np.pi*freq*harmonic*(1+.00002*harmonic**2)*t)
            elif timbre=='electric-piano':
                amplitude=1/harmonic**1.8*(1 if harmonic%2 else .55)
                signal+=amplitude*np.exp(-t*(1.0+.32*harmonic))*np.sin(2*np.pi*freq*harmonic*t+
                    .9*np.exp(-t*5)*np.sin(2*np.pi*freq*2*t))
            else:
                amplitude=np.cos(harmonic*.18)/harmonic**1.15
                signal+=amplitude*np.exp(-t*(1.6+.45*harmonic))*np.sin(2*np.pi*freq*harmonic*t)
        signal*=.22*(1-np.exp(-t/.002))
        path=folder/f'{timbre}-{pitch}.wav';write_audio(path,signal,rate)
        fields=dict(path=str(path),root=pitch,note=pitch,slot=slot,zone=dict(keys=dict(low=pitch,high=pitch)))
        if instance:fields['instanceId']=instance
        else:fields['replaceAll']=True
        loaded=h.edit('sampler.load',fields);instance=loaded['instanceId'];track=loaded['trackId']
        if 'rhythm' in spec:
            # Do not let a long sampler release turn nominal short MIDI notes
            # into sustained audio and accidentally bypass the missing coverage.
            h.edit('plugin.parameter_set',dict(instanceId=instance,parameterId=f'p{slot+1}.release',normalized=.0005))
    h.edit('track.gain',dict(trackId=track,db=0));h.edit('track.gain',dict(trackId='master',db=0))
    h.edit('midi.add',dict(trackId=track,startBeat=0,lengthBeats=render_beats,notes=notes))
    rendered,_=h.render(render_beats);sr,audio=mono(rendered['path'])
    # Both implementations consume exactly this same PCM input at model rate.
    target=np.arange(round(len(audio)*22050/sr))*sr/22050
    audio=np.interp(target,np.arange(len(audio)),audio)
    if spec['decorated']:
        dry=audio.copy()
        for delay,gain in [(.029,.05),(.053,.025),(.089,.012)]:
            shift=round(delay*22050);audio[shift:]+=gain*dry[:-shift]
        noise=rng.normal(0,1,len(audio))
        audio+=noise*np.sqrt(np.mean(audio**2))*10**(-38/20)
    path=folder/f'polyphony-{timbre}.wav';write_audio(path,audio,22050)
    reference=[dict(pitch=n['pitch'],startSeconds=n['startBeat']*.5,endSeconds=(n['startBeat']+n['lengthBeats'])*.5) for n in notes]
    return path,reference,dict(**spec,chords=chords,notesPerChord=[len(c) for c in chords],
                               source='Native afm_sampler render',variant=variant,
                               **({'samplerReleaseMs':5,'bpm':120} if 'rhythm' in spec else {}))

def collect_polyphony_case(exe,folder,spec):
    folder.mkdir(parents=True,exist_ok=True)
    with native_host(exe) as h:
        path,reference,corpus=polyphony_fixture(h,folder,spec=spec)
        result,_,_=job(h,'analysis.audio_to_midi',dict(path=str(path),mode='harmony',captureTensors=True))
        assert result['ok'],result
        tensor=folder/'model-tensors.bin';shutil.copyfile(result['tensorFile'],tensor)
        result['tensorFile']=str(tensor)
        return dict(spec=spec,reference=reference,corpus=corpus,file=str(path),
                    inputSha256=hashlib.sha256(path.read_bytes()).hexdigest(),result=result)

def decode_polyphony_tensor(tensor,settings,folder):
    decoder=ROOT/'build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe'
    request=folder/'decode-request.json';output=folder/'decoded.json'
    request.write_text(json.dumps(dict(tensorFile=str(tensor),settings=settings,output=str(output))),encoding='utf8')
    subprocess.run([str(decoder),str(request)],cwd=ROOT,check=True,timeout=180)
    return json.loads(output.read_text(encoding='utf8'))

def official_comparison(exe,path,result,folder):
    # Isolate the official decoder from intentional product postprocessing.
    baseline=decode_polyphony_tensor(result['tensorFile'],[dict(onsetThreshold=.5,frameThreshold=.3,
        minimumNoteFrames=11,suppressHarmonics=False)],folder)[0]['notes']
    if not REFERENCE_PYTHON:
        input_hash=hashlib.sha256(path.read_bytes()).hexdigest()
        snapshots=[json.loads(p.read_text(encoding='utf8')) for p in (ROOT/'tests/fixtures').glob('basic-pitch-official-*.json')]
        snapshot=next((s for s in snapshots if s['inputSha256']==input_hash),None)
        gate(snapshot is not None,'No official snapshot for this exact PCM',dict(inputSha256=input_hash))
        gate(snapshot['modelSha256']==hashlib.sha256((exe.resolve().parent/'models/basic-pitch.onnx').read_bytes()).hexdigest(),
             'Official snapshot model hash mismatch',snapshot)
        reference=snapshot['officialNotes'];same=len(reference)==len(baseline)
        time_error=0;velocity_error=0
        for a,b in zip(baseline,reference):
            same=same and a['pitch']==b['pitch']
            time_error=max(time_error,*[abs(a[k]-b[k]) for k in ['startSeconds','endSeconds']])
            velocity_error=max(velocity_error,abs(a['velocity']-b['velocity']))
        metrics=dict(passed=same and time_error<1e-6 and velocity_error==0,
            source='Archived official Python events, exact regenerated PCM/model SHA-256 match',newPythonInvocation=False,
            officialVersion=snapshot['officialVersion'],runtimeVersion=snapshot['runtimeVersion'],
            inputSha256=input_hash,modelSha256=snapshot['modelSha256'],sourceReportSha256=snapshot['sourceReportSha256'],
            officialCount=len(reference),nativeRawCount=len(baseline),samePitchesAndEventCount=same,
            maximumEventTimeDifferenceSeconds=time_error,maximumVelocityDifference=velocity_error,
            historicalTensorDifferences=snapshot['tensors'],historicalTensorScope='Previous native build, not re-invoked Python in this run',
            nativeRawNotes=baseline,productNotes=result['notes'])
        gate(metrics['passed'],'Native raw decoding differs from archived official output',metrics)
        return metrics
    config=dict(input=str(path),model=str(exe.resolve().parent/'models/basic-pitch.onnx'),
                tensorFile=result['tensorFile'],nativeNotes=baseline,report=str(folder/'official-comparison.json'))
    request=folder/'official-request.json';request.write_text(json.dumps(config,ensure_ascii=False),encoding='utf8')
    env=os.environ.copy()
    cache=folder/'reference-cache'
    for key,sub in [('TMP','tmp'),('TEMP','tmp'),('NUMBA_CACHE_DIR','numba'),('MPLCONFIGDIR','mpl'),('LIBROSA_CACHE_DIR','librosa'),('XDG_CACHE_HOME','cache')]:
        directory=cache/sub;directory.mkdir(parents=True,exist_ok=True);env[key]=str(directory)
    ran=subprocess.run([str(REFERENCE_PYTHON),str(ROOT/'tests/basic_pitch_reference.py'),str(request)],
                       stdout=subprocess.PIPE,stderr=subprocess.STDOUT,env=env,timeout=180)
    (folder/'official-reference.log').write_bytes(ran.stdout)
    report=Path(config['report']);comparison=json.loads(report.read_text(encoding='utf8')) if report.exists() else {}
    gate(ran.returncode==0 and comparison.get('passed'),'Official Basic Pitch numerical/event parity',dict(exitCode=ran.returncode,comparison=comparison,log=str(folder/'official-reference.log')))
    return comparison

def polyphonic_accuracy(exe):
    from tune_polyphony import summarize
    defaults=json.loads((ROOT/'tests/fixtures/polyphony-defaults.json').read_text(encoding='utf8'))
    splits={};folder=corpus_folder()
    selection=ROOT/'.runtime/analysis-B-selected.json'
    selection_hash=hashlib.sha256(selection.read_bytes()).hexdigest() if selection.exists() else None
    for split in ['tuning','holdout']:
        rows=[]
        for index,spec in enumerate(polyphony_cases(split)):
            print('ACCURACY',split,spec['timbre'],spec['progression'],flush=True)
            collected=collect_polyphony_case(exe,folder/f'{split}-{index:02d}',spec)
            result=collected['result']
            assert result['sensitivity']==.5
            assert all(math.isclose(result['decoderSettings'][k],v,abs_tol=1e-6) for k,v in defaults['settings'].items()),result['decoderSettings']
            row=note_metrics(collected['reference'],result['notes'])
            row.update(corpus=collected['corpus'],inputSha256=collected['inputSha256'],secondsPerMinute=result['secondsPerMinute'],
                inferenceSecondsPerMinute=result['inferenceSecondsPerMinute'],algorithm=result['algorithm'],
                decoderSettings=result['decoderSettings'],suppressedHarmonics=result['suppressedHarmonics'],
                beforeHarmonicSuppression=note_metrics(collected['reference'],result['rawNotes']))
            if spec['progression']=='tune-original':
                row['official']=official_comparison(exe,Path(collected['file']),result,Path(collected['file']).parent)
            rows.append(row)
        splits[split]=dict(cases=rows,byTimbre=summarize(rows),minimumCaseF1=min(r['f1'] for r in rows))
    if selection_hash:assert hashlib.sha256(selection.read_bytes()).hexdigest()==selection_hash
    metrics=dict(splits=splits,f1=min(r['f1'] for r in splits['holdout']['byTimbre'].values()),
        minimumF1=.80,settings=defaults['settings'],selectionSha256=selection_hash,holdoutUsedForSelection=False,
        onsetToleranceSeconds=.05,referenceRequired=REQUIRE_REFERENCE)
    gate(metrics['f1']>=.80 and splits['holdout']['minimumCaseF1']>=.80,'Held-out polyphonic note F1 gate',metrics)
    return metrics

def polyphonic_sensitivity(exe):
    folder=corpus_folder();rows=[]
    with native_host(exe) as h:
        path,_,_=polyphony_fixture(h,folder)
        for value in [-.01,1.01,True,'0.5']:
            invalid=h.client.request('analysis.audio_to_midi',dict(path=str(path),mode='harmony',sensitivity=value))
            assert not invalid['ok'],invalid
        for sensitivity in [0,.5,1]:
            result,_,_=job(h,'analysis.audio_to_midi',dict(path=str(path),mode='harmony',sensitivity=sensitivity))
            assert result['ok'] and result['sensitivity']==sensitivity,result
            rows.append(dict(sensitivity=sensitivity,settings=result['decoderSettings'],noteCount=len(result['notes'])))
    for key in ['onsetThreshold','frameThreshold','minimumNoteFrames']:
        assert rows[0]['settings'][key]>rows[1]['settings'][key]>rows[2]['settings'][key],rows
    return dict(cases=rows,invalidRangeAndTypesRejected=True)

def polyphonic_application(exe):
    folder=corpus_folder()
    with native_host(exe) as h:
        path,_,_=polyphony_fixture(h,folder)
        track=h.edit('track.add',dict(kind='audio',name='Polyphony source'))['trackId']
        clip=h.edit('audio.import',dict(trackId=track,path=str(path),startBeat=4))['clipId']
        original=stable(h.track(track));count=len(h.read()['tracks'])
        result,jid,_=job(h,'analysis.audio_to_midi',dict(clipId=clip,mode='harmony'))
        assert result['ok'] and result['notes'],result
        applied=h.edit('analysis.apply_midi',dict(jobId=jid));content=stable(h.track(applied['trackId']))
        assert len(content['clips'][0]['notes'])==len(result['notes']) and stable(h.track(track))==original
        h.edit('edit.undo');assert len(h.read()['tracks'])==count
        h.edit('edit.redo');assert stable(h.track(applied['trackId']))==content
        project=h.read()['projectPath'];h.edit('project.save');h.edit('project.open',dict(path=project))
        assert stable(h.track(applied['trackId']))==content and stable(h.track(track))==original
        return dict(noteCount=len(result['notes']),originalPreserved=True,singleUndoRedo=True,saveReopen=True)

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


from realtime_lock import realtime_suite


@realtime_suite('foundation')
def main():
    global REFERENCE_PYTHON, REQUIRE_REFERENCE
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--stage', choices=['A', 'B', 'all'], default='A')
    parser.add_argument('--only')
    parser.add_argument('--report', type=Path, default=REPORT)
    parser.add_argument('--reference-python',type=Path)
    parser.add_argument('--require-reference',action='store_true')
    args = parser.parse_args()
    REFERENCE_PYTHON=args.reference_python;REQUIRE_REFERENCE=args.require_reference
    if REFERENCE_PYTHON is None and (ROOT/'.runtime/basic-pitch-reference-root.txt').exists():
        candidate=Path((ROOT/'.runtime/basic-pitch-reference-root.txt').read_text(encoding='utf8').strip())/'venv/Scripts/python.exe'
        if candidate.exists():REFERENCE_PYTHON=candidate
    selected=CASES.copy() if args.stage in ['A','all'] else {}
    if args.stage in ['B','all']:
        selected.update(polyphony=polyphonic_accuracy,poly_application=polyphonic_application,
                        sensitivity=polyphonic_sensitivity,foundation=lambda exe:foundation(exe,harmony=True),ui=ui_workflow)
    report = dict(stage=args.stage, executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                  passed=False, cases={}, corpus='Native FourOsc/sampler/program-synthesized drum kits; scripted noise/vibrato/reverb')
    for name in args.only.split(',') if args.only else selected:
        print('START analysis', name, flush=True)
        started = time.monotonic()
        try: row = dict(passed=True, metrics=selected[name](args.exe))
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

"""SCNet acceptance through real clip commands, isolated workers and Assets."""
from __future__ import annotations
import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import traceback
import zipfile
from test_v3 import ROOT, native_host, stable, wait_until
sys.path.insert(0,str(ROOT/'.tools/python'))
import numpy as np
from test_pdc import offline, metrics

EXE=ROOT/'app/AIForMusic.exe'
OUT=ROOT/'.runtime/scnet-evidence'

def write_audio(path,rate,audio):
    audio=np.asarray(audio,dtype='<f4')
    if audio.ndim==1:audio=audio[:,None]
    channels=audio.shape[1];data=audio.tobytes()
    header=struct.pack('<4sI4s4sIHHIIHH4sI',b'RIFF',36+len(data),b'WAVE',b'fmt ',
        16,3,channels,rate,rate*channels*4,channels*4,32,b'data',len(data))
    Path(path).write_bytes(header+data)


@contextmanager
def host(inputs=False):
    directory=None
    try:
        with native_host(EXE,inputs=inputs,audio_config={} if inputs else None) as h:
            directory=h.workspace
            try:yield h
            finally:
                for job in h.read()['jobs']:
                    if job['kind']=='separation' and job['running']:
                        h.read('stems.cancel',dict(jobId=job['jobId']))
    finally:
        if directory:
            assert directory.resolve().is_relative_to((ROOT/'.runtime').resolve())
            shutil.rmtree(directory)


def fixture(h,rate=44100,channels=2,seconds=7,start=2,source_name='Synthetic.wav'):
    t=np.arange(round(rate*seconds))/rate
    rng=np.random.default_rng(89117)
    signal=.13*np.sin(2*np.pi*73*t)+.07*np.sin(2*np.pi*311*t)*np.sin(np.pi*2*t)**2
    signal+=rng.normal(size=len(t))*.003
    for at in [.25,1.153,2.763,4.321,5.6]:
        i=round(at*rate)
        if i<len(signal):signal[i]+=.45
    audio=signal[:,None] if channels==1 else np.stack([signal,signal*.81+.025*np.sin(2*np.pi*509*t)],axis=1)
    path=h.workspace/source_name;write_audio(path,rate,audio.astype(np.float32))
    track=h.edit('track.add',dict(kind='audio',name='Synthetic separation'))['trackId']
    h.edit('track.gain',dict(trackId=track,db=0));h.edit('track.gain',dict(trackId='master',db=0))
    clip=h.edit('audio.import',dict(trackId=track,path=str(path),startBeat=start))['clipId']
    h.edit('clip.audio_set',dict(clipId=clip,fadeInMs=0,fadeOutMs=0))
    return track,clip,audio


def wait(h,job,timeout=900):
    first=time.monotonic();progress=[];pids=set()
    while True:
        status=h.read('stems.status',dict(jobId=job))
        message=status.get('message','')
        assert not any(ord(ch) in range(0x80,0xa0) for ch in message),('Invalid UTF-8 progress',message)
        progress.append(status.get('progress',0))
        if status.get('workerPid'):pids.add(status['workerPid'])
        if not status['running']:break
        assert time.monotonic()-first<timeout,status
        time.sleep(.2)
    assert progress==sorted(progress) and progress[-1]==1,progress
    return status['result'],dict(progress=progress,workerPids=sorted(pids),seconds=time.monotonic()-first)


def start(h,clip,**options):
    return h.edit('stems.separate',dict(clipId=clip,**options))['jobId']


def samples(result):
    audio=[]
    for f in result['files']:
        raw=Path(f['path']).read_bytes()
        audio.append((f['stem'],None,np.frombuffer(raw[-int(f['frames'])*int(f['channels'])*4:],dtype='<f4').reshape(-1,int(f['channels']))))
    return {stem:x for stem,_,x in audio}


def no_scratch(h):
    assert not list(h.workspace.glob('.runtime/stems-*'))
    assert not list(Path(h.read()['projectPath']).parent.glob('stems-source-*'))


def folders_undo_reopen():
    with host() as h:
        track,clip,source=fixture(h)
        h.edit('clip.resize',dict(clipId=clip,startBeat=4,lengthBeats=8))
        before=h.read();original=next(c for t in before['tracks'] for c in t['clips'] if c['id']==clip)
        job=start(h,clip);result,observe=wait(h,job)
        assert result['ok'],result
        state=h.read();folder=next(t for t in state['tracks'] if t['id']==result['folderId'])
        assert folder['kind']=='folder' and folder['folderType']=='organizational',folder
        assert len(folder['folderChildren'])==4 and len(state['tracks'])==len(before['tracks'])+5
        assert next(c for t in state['tracks'] for c in t['clips'] if c['id']==clip)['muted']
        values=samples(result);reconstructed=sum(values.values())
        expected=source[44100:44100*5].astype(np.float32)
        error=float(abs(reconstructed-expected).max())
        assert error<=1e-6,('trim reconstruction',error,
            {'gainRatio':float(np.sum(reconstructed*expected)/np.sum(expected*expected)),
             'firstActual':reconstructed[:4].tolist(),'firstExpected':expected[:4].tolist()},result)
        for f in result['files']:
            c=next(c for t in state['tracks'] for c in t['clips'] if c['id']==f['clipId'])
            assert c['startBeat']==original['startBeat'] and c['lengthBeats']==original['lengthBeats'] and f['frames']==len(expected),(c,f)
            assert Path(f['path']).is_relative_to(Path(state['projectPath']).parent/'Assets')
        h.edit('edit.undo');undone=h.read()
        assert stable(undone['tracks'])==stable(before['tracks']),(undone['undo'],undone['redo'])
        h.edit('edit.redo');redone=h.read()
        assert stable(redone['tracks'])==stable(state['tracks'])
        h.edit('project.save');h.edit('project.open',dict(path=h.read()['projectPath']))
        reopened=h.read()
        assert stable(reopened['tracks'])==stable(state['tracks'])
        hashes={f['stem']:hashlib.sha256(Path(f['path']).read_bytes()).hexdigest() for f in result['files']}
        no_scratch(h)
        return dict(result=result,observed=observe,maximumReconstructionError=error,oneUndo=True,redo=True,reopen=True,assetSha256=hashes)


def fades_and_alignment():
    with host() as h:
        _,clip,_=fixture(h,rate=48000)
        h.edit('clip.resize',dict(clipId=clip,startBeat=4,lengthBeats=8))
        h.edit('clip.audio_set',dict(clipId=clip,gainDb=-6,fadeInMs=120,fadeOutMs=240,fadeInCurve='smooth',fadeOutCurve='equal_power'))
        before=np.asarray(offline(h,end=14)).T
        result,_=wait(h,start(h,clip));assert result['ok'],result
        after=np.asarray(offline(h,end=14)).T
        error=float(abs(before-after).max());assert error<=1e-6,('post-fade live reconstruction',error)
        a=before[:,0];b=after[:,0]
        from numpy.fft import rfft,irfft
        n=1<<int(np.ceil(np.log2(2*len(a)-1)))
        corr=irfft(rfft(a,n)*np.conj(rfft(b,n)),n);lag=int(np.argmax(corr));lag=lag if lag<n//2 else lag-n
        assert lag==0,lag
        no_scratch(h)
        return dict(maximumRenderedError=error,lagSamples=lag,gainAndFadesRetained=True,result=result)


def modes_mono_high():
    rows=[]
    with host() as h:
        _,clip,source=fixture(h,rate=96000,channels=1,seconds=3,start=0)
        result,_=wait(h,start(h,clip,mode='vocals'));assert result['ok'],result
        values=samples(result);error=float(abs(sum(values.values())-source).max());assert error<=1e-6,error
        assert [f['stem'] for f in result['files']]==['vocals','instrumental']
        assert all(f['channels']==1 and f['sampleRate']==96000 and f['frames']==288000 for f in result['files'])
        accompaniment=values['instrumental'];h.edit('edit.undo')
        instrumental,_=wait(h,start(h,clip,mode='instrumental'));assert instrumental['ok'],instrumental
        actual=samples(instrumental);assert list(actual)==['instrumental']
        assert float(abs(actual['instrumental']-accompaniment).max())<=1e-6
        rows.append(dict(mode='vocals/instrumental',maximumReconstructionError=error,monoPreserved=True,sampleRate=96000))
    with host() as h:
        _,clip,source=fixture(h,seconds=3,start=0)
        result,_=wait(h,start(h,clip,quality='high',lossless=False))
        assert result['ok'] and result['model']=='scnet-large' and result['lossless'] is False,result
        values=samples(result);residual=source-sum(values.values())
        rms=float(20*np.log10(max(1e-30,np.sqrt(np.mean(residual**2)))))
        assert abs(rms-result['residualRmsDbfs'])<.05,(rms,result)
        rows.append(dict(mode='four',quality='high',residualRmsDbfs=rms,result=result))
    return dict(cases=rows)


def cancel_and_stale():
    rows=[]
    for phase in ['prepare','inference','stale']:
        with host() as h:
            _,clip,_=fixture(h,seconds=8)
            before=stable(h.read()['tracks']);assets=Path(h.read()['projectPath']).parent/'Assets'
            job=start(h,clip,quality='high')
            active=None
            if phase!='prepare':
                def inferring():
                    status=h.read('stems.status',dict(jobId=job))
                    return status if status['running'] and status.get('message') in ('SCNet CPU 推理','SCNet GPU 推理') else None
                active=wait_until(inferring, 'actual ONNX inference did not start',timeout=45)
                assert active.get('workerPid'),active
            if phase=='stale':
                h.edit('clip.audio_set',dict(clipId=clip,gainDb=-3));before=stable(h.read()['tracks'])
            else:h.read('stems.cancel',dict(jobId=job))
            result,observe=wait(h,job)
            assert result['ok'] is False,result
            assert result.get('cancelled') is (phase!='stale'),result
            assert stable(h.read()['tracks'])==before
            assert not list(assets.glob('Separated-*'))
            no_scratch(h)
            rows.append(dict(phase=phase,result=result,observed=observe,activeInference=active))
    return dict(cases=rows)


def playback_performance():
    rows=[]
    for quality in ['fast','high']:
        print('PERFORMANCE',quality,'60 seconds',flush=True)
        with host(inputs=True) as h:
            _,clip,_=fixture(h,rate=48000,seconds=60,start=0)
            h.edit('transport.loop',dict(startBeat=0,endBeat=120,enabled=True))
            h.edit('transport.play');time.sleep(.3);before=metrics(h)
            start_time=time.monotonic();job=start(h,clip,quality=quality)
            for i in range(80):
                # Editing an unrelated track property remains available while
                # neither the audio callback nor the UI loads the model DLL.
                h.edit('track.rename',dict(trackId=h.read()['tracks'][0]['id'],name=f'Playing {i}'))
                time.sleep(.25)
            result,observe=wait(h,job,timeout=1800);assert result['ok'],result
            # Include the entire inference, resampling, file publication and
            # live graph rebuild, rather than observing only a short window.
            time.sleep(.5)
            after=metrics(h);playing=h.read()['playing'];elapsed=time.monotonic()-start_time
            h.edit('transport.stop')
            assert playing and after['callbackOverruns']==before['callbackOverruns'] and after['captureOverflows']==0,(before,after)
            assert after['frames']-before['frames']>=max(19,elapsed-.7)*48000,(elapsed,before,after)
            print('PLAYBACK',quality,'whole task and publication, zero overruns',flush=True)
            rows.append(dict(quality=quality,audioSeconds=60,elapsedSeconds=time.monotonic()-start_time,
                secondsPerMinute=result['elapsedSeconds'],peakWorkingSetBytes=result['peakWorkingSetBytes'],
                callbackOverruns=after['callbackOverruns']-before['callbackOverruns'],captureOverflows=after['captureOverflows'],
                wholeTaskPlayback=True,publicationIncluded=True,playbackFrames=after['frames']-before['frames'],
                editorUpdates=80,result=result,observed=observe))
            (OUT/f'continuous-playback-{quality}.json').write_text(
                json.dumps(rows[-1],indent=2,ensure_ascii=False)+'\n',encoding='utf8')
            no_scratch(h)
            print('PERFORMANCE DONE',quality,rows[-1]['secondsPerMinute'],flush=True)
    return dict(cases=rows)


def progress_replacement():
    with host() as h:
        _,clip,_=fixture(h,seconds=8)
        job=start(h,clip,quality='high')
        def inferring():
            status=h.read('stems.status',dict(jobId=job))
            return status if status['running'] and status.get('message') in ('SCNet CPU 推理','SCNet GPU 推理') else None
        before=wait_until(inferring,'actual ONNX inference did not start',timeout=45)
        path=h.workspace/'.runtime'/('stems-'+job)/'progress.json'
        held=path.with_suffix('.held')
        # Reproduce the gap while the worker replaces its progress file.
        path.rename(held)
        try:
            during=h.read('stems.status',dict(jobId=job))
            assert during['progress']>=before['progress'],(before,during)
            assert during['message']==before['message'] and during['workerPid']==before['workerPid'],(before,during)
        finally:
            if path.exists(): held.unlink()
            else: held.rename(path)
        h.read('stems.cancel',dict(jobId=job))
        result,observed=wait(h,job)
        assert result['cancelled'] and not result['ok'],result
        no_scratch(h)
        return dict(before=before,during=during,result=result,observed=observed)


def fractional_alignment():
    with host() as h:
        _,clip,_=fixture(h,rate=48000)
        h.edit('clip.resize',dict(clipId=clip,startBeat=4.12345,lengthBeats=8))
        before=np.asarray(offline(h,end=14)).T
        result,_=wait(h,start(h,clip));assert result['ok'],result
        after=np.asarray(offline(h,end=14)).T
        error=float(abs(after-before).max());assert error<=1e-6,error
        return dict(startBeat=4.12345,maximumRenderedError=error,fractionalDeviceSampleStart=True)


def pipeline_reference():
    from stem_performance_gate import sdr, NAMES
    corpus=json.loads((OUT/'corpus.json').read_text(encoding='utf8'));row=corpus['rows'][0]
    mix=np.fromfile(row['mix'],dtype='<f4').reshape(2,485100).T
    outputs=[]
    for quality,model in [('fast','scnet'),('high','scnet-large')]:
        with host() as h:
            path=h.workspace/'Official comparison.wav';write_audio(path,44100,mix)
            track=h.edit('track.add',dict(kind='audio',name='Official comparison'))['trackId']
            clip=h.edit('audio.import',dict(trackId=track,path=str(path),startBeat=3.334))['clipId']
            h.edit('clip.audio_set',dict(clipId=clip,fadeInMs=0,fadeOutMs=0))
            result,_=wait(h,start(h,clip,quality=quality,lossless=False));assert result['ok'],result
            audio=samples(result)
            native=np.stack([audio[k].T for k in ['drums','bass','other','vocals']])
            output=OUT/f'{model}-production-pipeline.f32';native.astype('<f4').tofile(output)
            outputs.append(dict(model=model,output=str(output),result=result))
    truth=np.fromfile(row['truth'],dtype='<f4').reshape(4,2,485100);rows=[]
    for output in outputs:
        native=np.fromfile(output['output'],dtype='<f4').reshape(4,2,485100)
        ref=np.fromfile(Path(row['truth']).parent/(row['id']+'-'+output['model']+'-reference.f32'),dtype='<f4').reshape(4,2,485100)*row['std']
        a,b=sdr(truth,native),sdr(truth,ref);delta={k:abs(a[k]-b[k]) for k in NAMES}
        assert all(v<.5 for v in delta.values()),delta
        rows.append(dict(model=output['model'],nativeSdrDb=a,referenceSdrDb=b,absoluteDifferenceDb=delta))
    result=dict(passed=True,cases=rows)
    (OUT/'pipeline-reference.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    return result


def tamper_and_mcp():
    import asyncio
    from unittest.mock import patch
    sys.path.insert(0,str(ROOT/'ai'))
    import mcp_server as server
    model=ROOT/'app/models/scnet.int8.onnx'
    original=model.read_bytes();sha=hashlib.sha256(original).hexdigest()
    with host() as h:
        _,clip,_=fixture(h,seconds=3,start=0)
        before=stable(h.read()['tracks'])
        try:
            changed=bytearray(original);changed[4096]^=1;model.write_bytes(changed)
            result,_=wait(h,start(h,clip))
            assert result['ok'] is False and 'SHA-256' in result['error'] and '模型' in result['error'],result
            assert stable(h.read()['tracks'])==before
            no_scratch(h)
        finally:
            model.write_bytes(original)
        assert hashlib.sha256(model.read_bytes()).hexdigest()==sha
        def call(name,**params):return asyncio.run(server.mcp.call_tool(name,params))[1]
        with patch.object(server,'host',h.client):
            response=call('stems.separate',clip_id=clip,mode='vocals',quality='fast',lossless=True)
            job=response['result']['jobId'];progress=[]
            while True:
                status=call('stems.status',job_id=job);progress.append(status.get('progress',0))
                if not status['running']:break
                time.sleep(.2)
            assert status['result']['ok'] and len(status['result']['files'])==2,status
            h.edit('edit.undo');assert stable(h.read()['tracks'])==before
            second=call('stems.separate',clip_id=clip,mode='instrumental',quality='high',lossless=False)['result']['jobId']
            call('stems.cancel',job_id=second)
            cancelled=call('stems.status',job_id=second)
            assert not cancelled['running'] and cancelled['result']['cancelled'],cancelled
            assert stable(h.read()['tracks'])==before
            no_scratch(h)
            return dict(tamperRejected=True,restoredSha256=sha,mcpNativeComplete=True,mcpCancel=True,progress=progress)


def ui_workflow():
    from test_builtin_production_ui import production_host
    directory=None
    try:
        with production_host(EXE,'separation',harness='stem_separation_ui_harness.ts') as (h,config,result,ready,done,assets):
            directory=h.workspace
            try:
                assert done.wait(240),('production separation UI timeout',directory)
                assert result.get('ok'),result
                return dict(result,deployedAssetSha256=assets)
            finally:
                for job in h.read()['jobs']:
                    if job['kind']=='separation' and job['running']:
                        h.read('stems.cancel',dict(jobId=job['jobId']))
    finally:
        if directory:
            assert directory.resolve().is_relative_to((ROOT/'.runtime').resolve());shutil.rmtree(directory)


CASES=dict(folders_undo_reopen=folders_undo_reopen,fades_alignment=fades_and_alignment,
           modes_mono_high=modes_mono_high,cancel_stale=cancel_and_stale,pipeline_reference=pipeline_reference,
           tamper_mcp=tamper_and_mcp,fractional_alignment=fractional_alignment,progress_replacement=progress_replacement,
           performance=playback_performance,ui=ui_workflow)


from realtime_lock import realtime_suite


@realtime_suite('performance')
def main():
    global OUT
    parser=argparse.ArgumentParser();parser.add_argument('--only');parser.add_argument('--report',type=Path,default=ROOT/'.runtime/stems-integration.json')
    parser.add_argument('--evidence-directory',type=Path,default=OUT)
    args=parser.parse_args();selected=args.only.split(',') if args.only else list(CASES)
    OUT=args.evidence_directory;OUT.mkdir(exist_ok=True)
    report=dict(passed=False,executableSha256=hashlib.sha256(EXE.read_bytes()).hexdigest(),cases={})
    for name in selected:
        print('START',name,flush=True)
        try:
            result=CASES[name]();result['passed']=True
        except Exception:result=dict(passed=False,error=traceback.format_exc())
        report['cases'][name]=result;args.report.write_text(json.dumps(report,indent=2,ensure_ascii=False),encoding='utf8')
        print('DONE',name,result['passed'],result.get('error',''),flush=True)
        if not result['passed']:break
    report['passed']=len(report['cases'])==len(selected) and all(r['passed'] for r in report['cases'].values())
    args.report.write_text(json.dumps(report,indent=2,ensure_ascii=False),encoding='utf8')
    return 0 if report['passed'] else 1


if __name__=='__main__':raise SystemExit(main())

"""Numerical gate before enabling SCNet project/UI integration. No dataset input."""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / '.runtime/scnet-evidence'
CORPUS = ROOT / '.runtime/scnet-corpus'
REFERENCE = ROOT / '.runtime/scnet-reference-source'
RATE, LENGTH = 44100, 485100
NAMES = ['drums', 'bass', 'other', 'vocals']
LIMITS = dict(drums=7., bass=5., other=3., vocals=7.)
MODELS = ['scnet', 'scnet-large']
BENCH = ROOT / 'build/AFMSCNetTest_artefacts/Release/AFMSCNetTest.exe'


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def save(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n', encoding='utf8')


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def add(dest, sound, first):
    first = round(first * RATE)
    n = min(len(sound), len(dest) - first)
    if n > 0:
        dest[first:first+n] += sound[:n]


def piano_note(pitch, seconds):
    t = np.arange(round(seconds*RATE))/RATE
    hz = 440*2**((pitch-69)/12)
    note = np.zeros(len(t))
    for k in range(1, min(25, int(16000/hz))):
        # Decaying inharmonic partials and a short hammer excitation.
        note += np.sin(2*np.pi*hz*k*np.sqrt(1+0.00002*k*k)*t)*np.exp(-t*(1.8+k*.22))/(k**1.6)
    note *= np.minimum(t/.004, 1)*np.minimum((seconds-t)/.04, 1)
    return note


def prepare(exe):
    from scipy.signal import resample_poly
    from test_v3 import native_host
    from test_analysis import kits, oscillator, pattern
    from test_pdc import offline
    from test_pitch_engines import synth_vowel
    CORPUS.mkdir(exist_ok=False)
    rows = []
    owned = None
    try:
        with native_host(exe) as h:
            owned = h.workspace
            drums = kits(h)
            last = None
            for i in range(10):
                rng = np.random.default_rng(142607+i*137)
                bpm = [90,100,110,120,130,140,95,115,125,135][i]
                beat = 60/bpm
                root = [36,38,40,41,43,45,35,37,39,42][i]
                if last:
                    h.edit('track.mute', dict(trackId=last, enabled=True))
                last = oscillator(h)
                notes = [dict(pitch=root+[0,0,7,3,5,0,10,7][j%8], startBeat=.25+j,
                              lengthBeats=.7, velocity=82+(j%3)*9) for j in range(21)]
                h.edit('midi.add', dict(trackId=last, startBeat=0, lengthBeats=22, notes=notes))
                bass = np.asarray(offline(h, end=22)).mean(0)
                bass = resample_poly(bass,147,160)[:LENGTH]
                sources = np.zeros((4, LENGTH), dtype=np.float64)
                sources[1, :len(bass)] = bass
                style = ['four_floor','rock','syncopated','swing'][i%4]
                kit = 808 if i%2 == 0 else 909
                for b,n,gain in pattern(style, beats=round(10/beat)):
                    sound = resample_poly(drums[kit][n],147,160)*gain
                    add(sources[0], sound, .17+b*beat)
                for j in range(round(10/(beat*2))):
                    triad = [root+24,root+28+(i%2),root+31]
                    for pitch in triad:
                        add(sources[2], piano_note(pitch, min(2.4, beat*3)), .23+j*beat*2)
                vowels = ['a','e','u']
                for j in range(10):
                    pitch = root+24+[0,2,4,7,5,4,2,0,7,4][j]
                    sound = synth_vowel(RATE, 440*2**((pitch-69)/12), vowels[(i+j)%len(vowels)],
                                        seconds=.68+.03*(j%3), vibrato=18+2*(i%3))
                    add(sources[3], sound, .35+j*.97)
                    noise = rng.normal(size=round(RATE*.045))
                    noise = np.concatenate([[0],np.diff(noise)])*np.hanning(len(noise))*.018
                    add(sources[3], noise, .32+j*.97)
                levels = np.array([.10,.10,.08,.12])*np.array([1+.15*np.sin(i+j) for j in range(4)])
                sources *= (levels / np.maximum(1e-12,np.sqrt(np.mean(sources*sources,axis=1))))[:,None]
                stereo = np.stack([sources*.94, sources*np.array([.97,1.02,.91,1.01])[:,None]], axis=1)
                mixture = stereo.sum(0)
                gain = min(1., .9/np.max(abs(mixture)))
                stereo = (stereo*gain).astype('<f4'); mixture = stereo.sum(0,dtype=np.float32)
                mono = mixture.astype(np.float64).mean(0)
                mean, std = float(mono.mean()), float(mono.std(ddof=1)+1e-8)
                normalized = ((mixture-mean)/std).astype('<f4')
                key = f'{i+1:02d}'
                truth, mix, inp = [CORPUS/f'{key}-{n}.f32' for n in ['truth','mix','input']]
                stereo.tofile(truth); mixture.tofile(mix); normalized.tofile(inp)
                rows.append(dict(id=key, seed=142607+i*137, bpm=bpm, kit=kit, pattern=style,
                    input=str(inp), truth=str(truth), mix=str(mix), mean=mean, std=std,
                    inputSha256=digest(inp), truthSha256=digest(truth), mixSha256=digest(mix)))
                print('SYNTH',key,flush=True)
    finally:
        if owned:
            assert owned.resolve().is_relative_to((ROOT/'.runtime').resolve())
            shutil.rmtree(owned)
    save(EVIDENCE/'corpus.json', dict(rate=RATE, samples=LENGTH, seconds=11, rows=rows,
         nativeExeSha256=digest(exe), recipe='native 808/909, native FourOsc bass; decaying inharmonic piano partials; P1 formant vowels with vibrato and consonant noise',
         thresholds=LIMITS, dataDownloaded=False))


def native():
    corpus = read(EVIDENCE/'corpus.json')
    for model in MODELS:
        config = dict(applicationFolder=str(ROOT/'app'), modelId=model,
                      report=str(EVIDENCE/f'{model}-native.json'), inputs=[])
        for row in corpus['rows']:
            config['inputs'].append(dict(input=row['input'], output=str(CORPUS/f"{row['id']}-{model}-native.f32")))
        file = EVIDENCE/f'{model}-native-config.json'; save(file,config)
        print('NATIVE',model,flush=True)
        with (EVIDENCE/f'{model}-native.log').open('wb') as log:
            result = subprocess.run([str(BENCH),str(file)],cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,timeout=1800)
        assert result.returncode == 0, read(Path(config['report']))
        print('NATIVE DONE',model,read(Path(config['report']))['elapsedSeconds'],flush=True)


def fetch(url, path, sha=None):
    if not path.exists():
        tmp = path.with_suffix(path.suffix+'.part')
        urllib.request.urlretrieve(url,tmp);tmp.replace(path)
    if sha:
        assert digest(path) == sha, (path,'SHA-256 mismatch')


def reference():
    import torch
    import yaml
    torch.set_num_threads(2)
    torch.set_num_interop_threads(1)
    source_rev = '84b1eac0887756b4f1a9d7a1ff49105939749ed2'
    pkg = REFERENCE/'scnet_code/scnet'; pkg.mkdir(parents=True,exist_ok=True)
    (pkg/'__init__.py').touch()
    hashes = []
    for name in ['scnet.py','separation.py']:
        url=f'https://raw.githubusercontent.com/ZFTurbo/Music-Source-Separation-Training/{source_rev}/models/scnet/{name}'
        fetch(url,pkg/name); hashes.append(dict(file=name,url=url,sha256=digest(pkg/name)))
    sys.path.insert(0,str(REFERENCE/'scnet_code'))
    from scnet.scnet import SCNet
    class Loader(yaml.SafeLoader):
        pass
    Loader.add_constructor('tag:yaml.org,2002:python/tuple', lambda loader,node:tuple(loader.construct_sequence(node)))
    corpus = read(EVIDENCE/'corpus.json')
    specs=[('scnet','v.1.0.6','scnet_checkpoint_musdb18.ckpt','config_musdb18_scnet.yaml','1bc0d1abb20bfdf966dcd07637bafd03e4bc13653d09ef18bc9b3e342eafe2aa'),
           ('scnet-large','v1.0.9','SCNet-large_starrytong_fixed.ckpt','config_musdb18_scnet_large_starrytong.yaml','65900dfa07d6b6e5d784c0f143920200a4bd281d6e78a806c549d0b912d5885e')]
    for model,release,ckpt,cfg,sha in specs:
        base=f'https://github.com/ZFTurbo/Music-Source-Separation-Training/releases/download/{release}/'
        fetch(base+ckpt,REFERENCE/ckpt,sha); fetch(base+cfg,REFERENCE/cfg)
        config=yaml.load((REFERENCE/cfg).read_text(encoding='utf8'),Loader=Loader)
        net=SCNet(**config['model']).eval()
        net.load_state_dict(torch.load(REFERENCE/ckpt,map_location='cpu',weights_only=True),strict=True)
        times=[]
        with torch.inference_mode():
            for row in corpus['rows']:
                x=np.fromfile(row['input'],dtype='<f4').reshape(2,LENGTH)
                start=time.perf_counter()
                output=net(torch.from_numpy(x[None])).numpy()[0]
                assert output.shape == (4,2,LENGTH)
                output.astype('<f4').tofile(CORPUS/f"{row['id']}-{model}-reference.f32")
                times.append(time.perf_counter()-start)
                print('REFERENCE',model,row['id'],round(times[-1],3),flush=True)
        save(EVIDENCE/f'{model}-reference.json',dict(torchVersion=torch.__version__,sourceRevision=source_rev,
            sourceFiles=hashes,checkpointUrl=base+ckpt,checkpointSha256=sha,configUrl=base+cfg,configSha256=digest(REFERENCE/cfg),
            implementation='unchanged SCNet.forward supplied for the selected fixed checkpoints; no ONNX in reference',
            seconds=times,sources=list(net.sources)))
        del net


def scores(truth, estimate):
    import fast_bss_eval
    import torch
    # The source assignment is fixed: never select a permutation to improve SDR.
    # Concatenate stereo channels; 512-tap distortion filter, no time shifting.
    ref=truth.astype(np.float64).reshape(4,-1)
    est=estimate.astype(np.float64).reshape(4,-1)
    # The library's NumPy backend predates NumPy 2's batched solve semantics.
    # Its supported torch backend computes the same fixed-assignment metric.
    values=-fast_bss_eval.sdr_loss(torch.from_numpy(est),torch.from_numpy(ref),filter_length=512,pairwise=False)
    return dict(zip(NAMES,map(float,values)))


def score():
    from scipy.signal import correlate, correlation_lags
    corpus=read(EVIDENCE/'corpus.json')
    report=dict(passed=False,status='numerical-gate',thresholds=LIMITS,referenceToleranceDb=.5,
        scorer='fast-bss-eval 0.1.4, 512 taps, stereo concatenated, no permutation, float64',
        corpus=corpus,models={},integrationPerformed=False)
    for model in MODELS:
        rows=[]
        for row in corpus['rows']:
            truth=np.fromfile(row['truth'],dtype='<f4').reshape(4,2,LENGTH)
            mix=np.fromfile(row['mix'],dtype='<f4').reshape(2,LENGTH)
            native=np.fromfile(CORPUS/f"{row['id']}-{model}-native.f32",dtype='<f4').reshape(4,2,LENGTH)*row['std']
            official=np.fromfile(CORPUS/f"{row['id']}-{model}-reference.f32",dtype='<f4').reshape(4,2,LENGTH)*row['std']
            native_scores,official_scores=scores(truth,native),scores(truth,official)
            mixture_baseline=scores(truth,np.broadcast_to(mix,truth.shape).copy())
            corrected=native.copy()
            corrected[2]=(mix.astype(np.float64)-native[0].astype(np.float64)-native[1].astype(np.float64)-native[3].astype(np.float64)).astype(np.float32)
            corrected_scores=scores(truth,corrected)
            delta={n:abs(native_scores[n]-official_scores[n]) for n in NAMES}
            error=native.astype(np.float64)-official.astype(np.float64)
            snr=10*np.log10(np.sum(official.astype(np.float64)**2,axis=(1,2))/np.maximum(1e-30,np.sum(error**2,axis=(1,2))))
            alignment={}
            for s,name in enumerate(NAMES):
                a=native[s,0,RATE:RATE+32768].astype(np.float64)
                b=official[s,0,RATE:RATE+32768].astype(np.float64)
                corr=correlate(a,b,method='fft');lags=correlation_lags(len(a),len(b))
                select=abs(lags)<=64
                alignment[name]=int(lags[select][np.argmax(corr[select])])
            reconstructed=corrected.astype(np.float64).sum(0)
            residual=mix.astype(np.float64)-native.astype(np.float64).sum(0)
            rows.append(dict(id=row['id'],nativeSdrDb=native_scores,officialSdrDb=official_scores,
                mixtureBaselineSdrDb=mixture_baseline,
                losslessSdrDb=corrected_scores,absoluteDifferenceDb=delta,waveformSnrDb=dict(zip(NAMES,map(float,snr))),
                nativeToOfficialLagSamples=alignment,
                maximumReconstructionError=float(abs(reconstructed-mix).max()),
                residualRmsDbfs=float(20*np.log10(max(1e-30,np.sqrt(np.mean(residual**2)))))))
            print('SCORE',model,row['id'],{n:round(v,3) for n,v in native_scores.items()},'maxDelta',max(delta.values()),flush=True)
        means={kind:{n:float(np.mean([r[kind][n] for r in rows])) for n in NAMES} for kind in ['nativeSdrDb','officialSdrDb','losslessSdrDb']}
        parity=all(v<.5 for r in rows for v in r['absoluteDifferenceDb'].values())
        quality=all(means['nativeSdrDb'][n]>=LIMITS[n] for n in NAMES)
        native_metadata=read(EVIDENCE/f'{model}-native.json')
        report['models'][model]=dict(rows=rows,means=means,parityPassed=parity,qualityPassed=quality,
            alignmentPassed=all(v==0 for r in rows for v in r['nativeToOfficialLagSamples'].values()),
            native=native_metadata,reference=read(EVIDENCE/f'{model}-reference.json'),
            inferenceSecondsPerMinute=native_metadata['inferenceSeconds']*60/110,
            processingSecondsPerMinute=sum(r['elapsedSeconds'] for r in native_metadata['segments'])*60/110)
        save(ROOT/'.runtime/stems.json',report)
    report['passed']=all(v['parityPassed'] and v['qualityPassed'] for v in report['models'].values())
    report['status']='passed' if report['passed'] else 'stopped-for-Claude-review'
    save(ROOT/'.runtime/stems.json',report)
    print('NUMERICAL GATE',report['passed'],flush=True)
    return 0 if report['passed'] else 1


def scorer_controls():
    rng=np.random.default_rng(914117)
    truth=rng.normal(size=(4,2,16384))
    perfect=scores(truth,truth*2)
    noisy=scores(truth,truth+.1*rng.normal(size=truth.shape))
    swapped=scores(truth,truth[::-1])
    assert all(v>100 for v in perfect.values()),perfect
    assert all(19<v<22 for v in noisy.values()),noisy
    assert all(v<-10 for v in swapped.values()),swapped
    save(EVIDENCE/'scorer-controls.json',dict(passed=True,perfectGainDb={n:'infinite' if np.isinf(v) else v for n,v in perfect.items()},
         known20DbNoise=noisy,swappedSourcesDb=swapped,permutationAllowed=False))
    print('SCORER CONTROLS passed',flush=True)


def integrity():
    manifest=read(ROOT/'models/manifest.json')
    results=[]
    for ident in MODELS:
        entry=next(m for m in manifest['models'] if m['id']==ident)
        original=ROOT/'models'/entry['file']
        assert digest(original)==entry['sha256']
        with tempfile.TemporaryDirectory(prefix='scnet-tamper-',dir=ROOT/'.runtime') as directory:
            folder=Path(directory).resolve()
            assert folder.is_relative_to((ROOT/'.runtime').resolve())
            (folder/'models').mkdir()
            save(folder/'models/manifest.json',manifest)
            changed=folder/'models'/entry['file'];shutil.copyfile(original,changed)
            with changed.open('r+b') as stream:
                stream.seek(4096);value=stream.read(1);stream.seek(4096);stream.write(bytes([value[0]^1]))
            assert changed.stat().st_size==original.stat().st_size
            config=folder/'request.json';output=folder/'result.json'
            save(config,dict(applicationFolder=str(folder),modelId=ident,report=str(output),inputs=[]))
            run=subprocess.run([str(BENCH),str(config)],cwd=ROOT,capture_output=True,timeout=30)
            failed=read(output)
            assert run.returncode==1 and failed['ok'] is False and 'SHA-256' in failed['error'],failed
            save(config,dict(applicationFolder=str(ROOT/'app'),modelId=ident,report=str(output),inputs=[]))
            run=subprocess.run([str(BENCH),str(config)],cwd=ROOT,capture_output=True,timeout=60)
            assert run.returncode==0 and read(output)['ok'] is True,read(output)
            assert digest(original)==entry['sha256']
            results.append(dict(model=ident,tamperRejected=True,error=failed['error'],originalStillLoads=True,
                                originalSha256=digest(original),sizePreserved=True))
    save(EVIDENCE/'integrity.json',dict(passed=True,models=results,temporaryDirectoriesRemoved=True))
    print('INTEGRITY passed',flush=True)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--stage',choices=['prepare','native','reference','score','scorer-controls','integrity'],required=True)
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    options=parser.parse_args()
    EVIDENCE.mkdir(exist_ok=True)
    if options.stage=='prepare':prepare(options.exe)
    elif options.stage=='native':native()
    elif options.stage=='reference':reference()
    elif options.stage=='scorer-controls':scorer_controls()
    elif options.stage=='integrity':integrity()
    else:return score()
    return 0


if __name__=='__main__':
    raise SystemExit(main())

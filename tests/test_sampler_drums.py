"""Stage C checks through production sampler DSP, DrumRack and normal host APIs.

Every source is synthesized locally. Legacy PCM is captured from the accepted
stage-B executable before any stage-C implementation changes.
"""
from __future__ import annotations

import argparse
import asyncio
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import traceback
import uuid
import zipfile

from test_builtin_dynamics import ROOT, REPORT, FIXTURE, np, rms, db, set_parameter, automation, midi, regressions
from test_v3 import native_host, wait_until
from test_pdc import offline, metrics

TYPES = ['afm_sampler', 'afm_drum_machine']


def stereo(audio):
    audio = np.asarray(audio, dtype='<f4')
    return np.column_stack([audio, audio]) if audio.ndim == 1 else audio


def tone(frequency=440, seconds=1, rate=48000, amplitude=.25):
    return (amplitude*np.sin(2*np.pi*frequency*np.arange(round(seconds*rate))/rate+.17)).astype('<f4')


def write_sample(path, audio, rate=48000):
    audio = stereo(audio)
    raw = audio.astype('<f4').tobytes()
    fmt = struct.pack('<HHIIHH', 3, 2, rate, rate*8, 8, 32)
    path.write_bytes(b'RIFF'+struct.pack('<I', 36+len(raw))+b'WAVEfmt '+struct.pack('<I',16)+fmt+b'data'+struct.pack('<I',len(raw))+raw)
    return path


class SamplerDSP:
    def __init__(self):
        self.directory = ROOT/'.runtime'/('sampler-dsp-'+uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def run(self, pads, *, frames=48000, rate=48000, events=None, global_values=None, drums=False, channels=2, trace=False):
        self.index += 1
        prefix = self.directory/str(self.index)
        assets = []
        for slot, pad in enumerate(pads):
            audio, values, source_rate = pad if len(pad) == 3 else (*pad, rate)
            source = prefix.with_suffix(f'.{slot}.input')
            stereo(audio).tofile(source)
            assets.append(dict(slot=slot, input=str(source), parameters=values, sampleRate=source_rate))
        request = dict(type=TYPES[int(drums)], sampleRate=rate, blockSize=128, channels=channels,
                       pads=assets, frames=frames, events=events or [dict(frame=0,kind='on',note=60)],
                       output=str(prefix.with_suffix('.output')), **{'global':global_values or {}},
                       trace=trace, traceOutput=str(prefix.with_suffix('.trace')))
        path = prefix.with_suffix('.json')
        path.write_text(json.dumps(request), encoding='utf8')
        result = subprocess.run([str(FIXTURE),str(path)], cwd=ROOT, capture_output=True,text=True,
                                timeout=60,creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode == 0, result.stderr
        result = json.loads(result.stdout)
        audio = np.fromfile(prefix.with_suffix('.output'),dtype='<f4').reshape(frames,channels)
        assert np.all(np.isfinite(audio))
        if trace:
            result['trace'] = np.fromfile(prefix.with_suffix('.trace'),dtype='<f4').reshape(frames,2)
        return audio, result


def measured_frequency(signal, rate):
    crossings = np.flatnonzero((signal[:-1] < 0) & (signal[1:] >= 0))
    assert len(crossings) >= 3
    positions = crossings-signal[crossings]/(signal[crossings+1]-signal[crossings])
    return float(rate*(len(positions)-1)/(positions[-1]-positions[0]))


def root_pitch():
    dsp = SamplerDSP()
    exact, pitch = [], []
    for rate in [44100,48000,96000]:
        source = stereo(tone(440,1,rate))
        source[0] = [.123,-.234]
        output, result = dsp.run([(source,dict(root=69))],rate=rate,frames=rate,
                                 events=[dict(frame=0,kind='on',note=69)])
        delta = float(np.max(np.abs(output-source)))
        assert delta == 0 and result['latencySamples'] == 0, (rate,delta,result)
        assert result['roots'][0]['note'] == 69
        exact.append(dict(sampleRate=rate,maximumSampleDelta=delta,latencySamples=0,detectedRoot=69))
        for method in ['tune','keyboard']:
            values = dict(root=69,**({'tune':12} if method=='tune' else {}))
            rendered, _ = dsp.run([(tone(440,1,rate),values)],rate=rate,frames=rate//3,
                                   events=[dict(frame=0,kind='on',note=69 if method=='tune' else 81)])
            frequency = measured_frequency(rendered[100:,0],rate)
            cents = float(1200*np.log2(frequency/880))
            assert abs(cents) < 1, (rate,method,frequency,cents)
            pitch.append(dict(sampleRate=rate,method=method,frequencyHz=frequency,errorCents=cents))
    rendered, _ = dsp.run([(tone(440,1,44100),dict(root=69),44100)],frames=16000,
                           events=[dict(frame=0,kind='on',note=81)])
    frequency = measured_frequency(rendered[100:,0],48000)
    cents = float(1200*np.log2(frequency/880))
    assert abs(cents) < 1, cents
    pitch.append(dict(sampleRate=48000,sourceRate=44100,frequencyHz=frequency,errorCents=cents))
    return dict(exact=exact,octaves=pitch,workspace=str(dsp.directory))


def loop_envelopes():
    dsp = SamplerDSP()
    cases = []
    for rate in [44100,48000,96000]:
        source = tone(733,.3,rate)
        start, end = round(.0354*rate),round(.08335*rate)
        settings = dict(loop=1,loopStart=start/rate,loopEnd=end/rate,crossfade=10)
        output, _ = dsp.run([(source,settings)],rate=rate,frames=round(rate*.35))
        raw, _ = dsp.run([(source,{**settings,'crossfade':0})],rate=rate,frames=round(rate*.35))
        maximum = float(np.max(np.abs(np.diff(output[:,0]))))
        unblended = float(np.max(np.abs(np.diff(raw[:,0]))))
        slope_bound = 2*.25*np.sin(np.pi*733/rate)+.5/round(.01*rate)+2e-5
        assert maximum <= slope_bound and maximum < unblended*.5, (rate,maximum,unblended,slope_bound)
        off = round(.12*rate)
        settings = dict(attack=7.3,decay=18.7,sustain=.35,release=43.4,
                        filterAttack=11.2,filterDecay=9.8,filterSustain=.45,filterRelease=31.3)
        _, result = dsp.run([(np.ones(round(rate*.3),dtype='<f4'),settings)],rate=rate,frames=round(rate*.2),trace=True,
                            events=[dict(frame=0,kind='on'),dict(frame=off,kind='off')])
        traces = result.pop('trace')
        times = []
        for column,prefix in [(0,''),(1,'filter')]:
            key = lambda name: prefix+name[0].upper()+name[1:] if prefix else name
            values = traces[:,column]
            attack = (int(np.argmax(values[:off]))+1)*1000/rate
            sustain = settings[key('sustain')]
            plateau = np.flatnonzero(np.abs(values[:off]-sustain) < 1e-4)[0]
            decay = (plateau+1)*1000/rate-attack
            release = (np.flatnonzero(values[off:] < 1e-5)[0]+1)*1000/rate
            errors = [attack-settings[key('attack')],decay-settings[key('decay')],release-settings[key('release')]]
            assert max(abs(v) for v in errors) < 1, (rate,prefix,attack,decay,release,errors)
            times.append(dict(envelope=prefix or 'amplitude',attackMs=attack,decayMs=decay,releaseMs=release,signedErrorsMs=errors))
        cases.append(dict(sampleRate=rate,maximumLoopStep=maximum,unblendedMaximumStep=unblended,
                          continuousSlopeBound=slope_bound,envelopes=times))
    return dict(cases=cases,workspace=str(dsp.directory))


def voices_filters():
    dsp = SamplerDSP()
    responses = []
    for kind in [1,2,3]:
        gains = []
        for frequency in [100,1000,10000]:
            source = tone(frequency)
            output, _ = dsp.run([(source,dict(filter=kind,cutoff=1000))],frames=24000)
            gains.append(float(db(rms(output[4800:,0])/rms(source[4800:24000]))))
        if kind == 1:
            assert gains[0] > -.1 and gains[2] < -35, gains
        if kind == 2:
            assert gains[0] < -35 and gains[2] > -.1, gains
        if kind == 3:
            assert gains[1] > gains[0]+15 and gains[1] > gains[2]+15, gains
        responses.append(dict(filter=kind,frequenciesHz=[100,1000,10000],gainsDb=gains))
    resonant, _ = dsp.run([(tone(1000),dict(filter=1,cutoff=1000,resonance=3))],frames=24000)
    assert rms(resonant[4800:,0]) > rms(tone(1000)[4800:24000])*2.9
    levels = []
    for sensitivity in [0,.5,1]:
        output, _ = dsp.run([(np.full(4800,.2),dict(velocity=sensitivity,pan=-1,gain=-6))],frames=4800,
                            events=[dict(frame=0,kind='on',velocity=.25)])
        expected = np.float32(.2)*10**(-6/20)*(1-sensitivity*.75)
        assert np.max(np.abs(output[:,0]-expected)) < 1e-7 and np.max(np.abs(output[:,1])) == 0
        levels.append(dict(sensitivity=sensitivity,measured=float(output[100,0]),expected=float(expected)))
    events = [dict(frame=0,kind='on',note=60),dict(frame=2000,kind='off',note=60)]
    one, _ = dsp.run([(np.full(48000,.2),dict(mode=1,release=0))],frames=6000,events=events)
    classic, _ = dsp.run([(np.full(48000,.2),dict(mode=0,release=0))],frames=6000,events=events)
    assert np.all(one[:,0] == np.float32(.2)) and np.max(np.abs(classic[2000:])) == 0
    events = [dict(frame=index*32,kind='on',note=60) for index in range(12)]
    poly, result = dsp.run([(np.full(24000,.1),{})],frames=4000,events=events,global_values=dict(polyphony=4))
    assert result['activeVoices'] == 4 and abs(float(poly[-1,0])-.4) < 1e-6
    mono, result = dsp.run([(tone(440,2),dict(root=69))],frames=48000,
                          events=[dict(frame=0,kind='on',note=69),dict(frame=12000,kind='on',note=81)],
                          global_values=dict(mono=1,glide=100))
    assert result['activeVoices'] == 1
    settled = measured_frequency(mono[19000:30000,0],48000)
    middle = measured_frequency(mono[13000:14500,0],48000)
    assert abs(1200*np.log2(settled/880)) < 1 and 440 < middle < 880
    # Independent output buses expose the exact choke tail without summing pads.
    output, _ = dsp.run([(np.full(12000,.2),dict(choke=1,output=0)),
                          (np.full(12000,.3),dict(choke=1,output=1))],drums=True,channels=4,frames=8000,
                        events=[dict(frame=0,kind='on',slot=0),dict(frame=4000,kind='on',slot=1)])
    last = int(np.flatnonzero(np.abs(output[:,0]) > 1e-8)[-1])
    assert last == 4031 and np.max(np.abs(output[4032:,0:2])) == 0 and output[4000,2] > .2
    return dict(filters=responses,velocity=levels,oneShotIgnoresNoteOff=True,polyphony=4,
                monoSettledFrequencyHz=settled,monoGlideMidFrequencyHz=middle,chokeTailFrames=32,
                chokeTailMs=32/48,workspace=str(dsp.directory))


def live_waveform_controls():
    fixture = SamplerDSP()
    rate, count, change = 48000, 8192, 512
    source = np.linspace(.05, .3, 4096, dtype=np.float32)
    results = []
    for parameter, value in [('start', .04), ('end', .02), ('loopStart', .04),
                             ('loopEnd', .04), ('crossfade', 40)]:
        initial = dict(end=4096 / rate, loop=int(parameter.startswith('loop') or parameter == 'crossfade'),
                       loopEnd=4096 / rate, crossfade=0)
        events = [dict(frame=0, kind='on', note=60), dict(frame=change, kind='control', parameters={parameter: value})]
        audio, _ = fixture.run([(source, initial)], frames=count, events=events)
        unchanged, _ = fixture.run([(source, initial)], frames=count)
        values, position, active = dict(initial, start=0, loopStart=0), 0, True
        expected = []
        for frame in range(count):
            if frame == change:
                values[parameter] = value
            end = min(len(source), round(values['end'] * rate))
            trim = min(end - 1, round(values['start'] * rate))
            position = max(position, trim)
            start = min(end - 1, max(trim, round(values['loopStart'] * rate)))
            stop = min(end, max(start + 1, round(values['loopEnd'] * rate)))
            fade = min((stop - start) // 2, round(values['crossfade'] * rate / 1000))
            if values['loop'] and position >= stop:
                position = start + fade + (position - stop) % (stop - start - fade)
            active = active and position < end
            sample = float(source[position]) if active else 0
            if active and values['loop'] and fade and position >= stop - fade:
                distance = position - (stop - fade)
                sample += distance / fade * (float(source[start + distance]) - sample)
            expected.append(sample)
            position += 1
        delta = float(np.max(np.abs(audio[:, 0] - expected)))
        assert delta < 1e-7, (parameter, delta)
        differences = np.flatnonzero(np.abs(audio[:, 0] - unchanged[:, 0]) > 1e-6)
        assert differences.size and differences[0] >= change, parameter
        results.append(dict(parameter=parameter, maximumSampleDelta=delta, controlFrame=change,
                            firstAudibleChangedFrame=int(differences[0]), activeVoiceUpdated=True))
    return dict(cases=results, sampleRate=rate, workspace=str(fixture.directory))


def add_notes(h, track, notes, beats=4):
    return h.edit('midi.add',dict(trackId=track,startBeat=0,lengthBeats=beats,notes=notes))['clipId']


def unity(h, track):
    h.edit('track.gain',dict(trackId='master',db=0))
    h.edit('track.gain',dict(trackId=track,db=0))


def sample_load(h, path, **fields):
    if fields.get('mode') == 'slice':
        wait_until(lambda: h.read('sampler.slice_preview',dict(path=str(path),**fields))['status']=='ready',
                   'Sampler transient analysis unavailable',timeout=30)
    return h.edit('sampler.load',dict(path=str(path),**fields))


def host_assets(exe):
    with native_host(exe) as h:
        source = stereo(tone(440))
        path = write_sample(h.workspace/'root.wav',source)
        loaded = sample_load(h,path,root=69,note=69)
        track,instance = loaded['trackId'],loaded['instanceId']
        unity(h,track)
        parameters = h.read('plugin.parameters',dict(instanceId=instance))
        assert len(parameters) == 867 and all('minimum' in p and 'defaultValue' in p for p in parameters)
        pad = loaded['sampler']['pads'][0]
        asset = Path(pad['file'])
        assert asset.read_bytes() == path.read_bytes() and 'Assets' in asset.parts and pad['detectedRoot']==69
        path.unlink()
        # Keep note-off beyond the sample end. The MIDI clip reserves its final
        # few samples for note-off and would otherwise start the release early.
        add_notes(h,track,[dict(pitch=69,startBeat=0,lengthBeats=3,velocity=127)],beats=4)
        rendered = np.asarray(offline(h,end=2)).T
        delta = float(np.max(np.abs(rendered-source)))
        assert delta == 0, ('Sampler host root PCM',delta,float(np.max(np.abs(rendered))),str(h.workspace))
        before = h.read('sampler.get',dict(instanceId=instance))
        set_parameter(h,instance,'p1.tune',12)
        h.edit('edit.undo')
        assert h.read('sampler.get',dict(instanceId=instance)) == before
        h.edit('project.save')
        project = h.read()['projectPath']
        h.edit('project.open',dict(path=project))
        reopened = np.asarray(offline(h,end=2)).T
        assert np.array_equal(reopened,source)
        # Importing onto an ordinary instrument track has one atomic undo.
        other = h.edit('plugin.builtin',dict(newTrack=True,type='4osc'))
        target = other['trackId']
        old = h.track(target)['plugins']
        replacement = sample_load(h,asset,trackId=target,root=69)
        assert replacement['trackId'] == target and len(h.track(target)['plugins'])==1
        h.edit('edit.undo')
        assert h.track(target)['plugins'] == old
        h.edit('edit.redo')
        assert h.track(target)['plugins'][0]['builtinType']=='afm_sampler'
        return dict(rootHostMaximumSampleDelta=delta,assetCopiedByteExact=True,originalDeleted=True,reopenExact=True,
                    parameterCount=len(parameters),instrumentReplacementSingleUndo=True,workspace=str(h.workspace),projectPath=project)


def uploads(exe):
    with native_host(exe) as h:
        path=write_sample(h.workspace/'large-browser-source.wav',tone(997,6))
        data=path.read_bytes()
        before=h.read()['revision']
        upload=h.read('sampler.upload',dict(phase='begin',filename=path.name,bytes=len(data)))['uploadId']
        chunks=0
        for offset in range(0,len(data),256*1024):
            fields=dict(phase='chunk',uploadId=upload,offset=offset,
                        dataBase64=base64.b64encode(data[offset:offset+256*1024]).decode('ascii'))
            h.read('sampler.upload',fields)
            chunks+=1
            if offset==0:
                h.read('sampler.upload',fields)
                conflict=h.client.request('sampler.upload',{**fields,'dataBase64':base64.b64encode(b'different').decode('ascii')})
                assert not conflict['ok'] and 'differs' in conflict['error']
                incomplete=h.client.request('sampler.upload',dict(phase='end',uploadId=upload))
                assert not incomplete['ok'] and 'incomplete' in incomplete['error']
        completed=h.read('sampler.upload',dict(phase='end',uploadId=upload))
        transient=Path(completed['path'])
        assert transient.read_bytes()==data and h.read()['revision']==before
        loaded=h.edit('sampler.load',dict(uploadId=upload,root=69))
        assert not transient.exists() and Path(loaded['sampler']['pads'][0]['file']).read_bytes()==data
        assert h.read('sampler.upload',dict(phase='cancel',uploadId=upload)) is True
        assert not list((h.workspace/'.runtime/sampler-upload').iterdir())
        return dict(bytes=len(data),chunks=chunks,repeatedChunkIdempotent=True,conflictingChunkRejected=True,
                    incompleteEndRejected=True,assetByteExact=True,transientCleanup=True,workspace=str(h.workspace))


def slice_zones(exe):
    cases = []
    with native_host(exe) as h:
        rate = 48000
        source = np.zeros(rate,dtype='<f4')
        for start,frequency in [(0,220),(12000,440),(24000,880),(36000,1320)]:
            hit = tone(frequency,.16)*np.exp(-np.arange(7680)/2000)
            hit[0] = .6
            source[start:start+len(hit)] = hit
        path = write_sample(h.workspace/'transients.wav',source)
        loaded = sample_load(h,path,mode='slice',sensitivity=.6,gapMs=100)
        track,instance = loaded['trackId'],loaded['instanceId']
        unity(h,track)
        pads = loaded['sampler']['pads']
        assert len(pads) >= 4 and len(pads) <= 8, pads
        total = 0
        from test_stems import float_wav
        for index,pad in enumerate(pads):
            sample_rate, decoded = float_wav(pad['file'])
            decoded = np.asarray(decoded,dtype='<f4').reshape(-1,2)
            assert sample_rate == rate
            assert np.array_equal(decoded,stereo(source)[total:total+len(decoded)]), (index,total,len(decoded))
            total += len(decoded)
            if index:
                h.edit('clip.delete',dict(clipIds=[clip]))
            clip = add_notes(h,track,[dict(pitch=pad['note'],startBeat=0,lengthBeats=1,velocity=127)],beats=2)
            rendered = np.asarray(offline(h,end=2)).T
            assert np.array_equal(rendered[:len(decoded)],decoded), (index,float(np.max(np.abs(rendered[:len(decoded)]-decoded))))
            assert np.max(np.abs(rendered[len(decoded):])) == 0
            cases.append(dict(note=pad['note'],frames=len(decoded),maximumSampleDelta=0))
        assert total == len(source)
        h.edit('clip.delete',dict(clipIds=[clip]))
        for pad in pads:
            h.edit('drum.pad_remove',dict(trackId=track,note=pad['note']))
        expected = []
        for index,(key,velocity,frequency) in enumerate([(60,40,220),(60,100,440),(72,40,880),(72,100,1320)]):
            path = write_sample(h.workspace/f'zone-{index}.wav',tone(frequency,.3))
            zone = dict(keys=dict(low=key,high=key),velocity=dict(low=1 if velocity==40 else 64,high=63 if velocity==40 else 127))
            sample_load(h,path,instanceId=instance,note=index+36,root=key,slot=index,zone=zone)
            expected.append((key,velocity,frequency))
        zones = []
        for index,(key,velocity,frequency) in enumerate(expected):
            if index:
                h.edit('clip.delete',dict(clipIds=[clip]))
            clip = add_notes(h,track,[dict(pitch=key,startBeat=0,lengthBeats=.5,velocity=velocity)],beats=2)
            rendered = np.asarray(offline(h,end=2)).T
            actual = measured_frequency(rendered[100:10000,0],rate)
            cents = float(1200*np.log2(actual/frequency))
            expected_audio = tone(frequency,.3)[:10000]*(velocity/127)
            delta = float(np.max(np.abs(rendered[:10000,0]-expected_audio)))
            assert abs(cents) < 1 and delta < 2e-7, (key,velocity,frequency,actual,delta)
            zones.append(dict(note=key,velocity=velocity,frequencyHz=actual,errorCents=cents,maximumSampleDelta=delta))
        return dict(slices=cases,sliceConcatenationExact=True,zones=zones,workspace=str(h.workspace))


def probability_value(seed, note, index):
    value = (seed ^ ((note*0x9e3779b9)&0xffffffff) ^ ((index*0x85ebca6b)&0xffffffff))&0xffffffff
    value = ((value ^ (value>>16))*0x7feb352d)&0xffffffff
    value = ((value ^ (value>>15))*0x846ca68b)&0xffffffff
    value ^= value>>16
    return (value+.5)/4294967296


def outputs_sends(exe):
    with native_host(exe) as h:
        added=h.edit('plugin.builtin',dict(type='afm_drum_machine',newTrack=True))
        track,instance=added['trackId'],added['instanceId']
        unity(h,track)
        for pad in h.read('drum.rack_get',dict(trackId=track))['pads']:
            h.edit('drum.pad_remove',dict(trackId=track,note=pad['note']))
        for slot,(note,value,pan) in enumerate([(36,.12,-1),(38,.23,1)]):
            path=write_sample(h.workspace/f'output-{slot}.wav',np.full(14400,value,dtype='<f4'))
            h.edit('drum.pad_set',dict(trackId=track,note=note,slot=slot,path=str(path),pan=pan,sustain=1,decay=0))
        add_notes(h,track,[dict(pitch=note,startBeat=0,lengthBeats=.2,velocity=127) for note in [36,38]],beats=2)
        baseline=np.asarray(offline(h,end=2))
        assert np.max(np.abs(baseline[:,100:14000]-np.array([[.12],[.23]],dtype='<f4')))==0
        outputs=h.edit('drum.outputs_activate',dict(trackId=track))
        buses=outputs['outputBuses']
        assert len(buses)==32 and [row['index'] for row in buses if row['enabled']]==[0,1]
        receiver=next(row['trackId'] for row in buses if row['index']==1)
        h.edit('track.gain',dict(trackId=receiver,db=0))
        routed=np.asarray(offline(h,end=2))
        assert np.array_equal(routed,baseline), float(np.max(np.abs(routed-baseline)))
        h.edit('track.gain',dict(trackId=receiver,db=-6))
        attenuated=np.asarray(offline(h,end=2))
        ratio=float(np.mean(attenuated[1,100:14000]/baseline[1,100:14000]))
        assert abs(float(db(ratio))+6)<.0001 and np.array_equal(attenuated[0],baseline[0]), ratio
        h.edit('track.gain',dict(trackId=receiver,db=0))
        return_id=h.edit('track.add',dict(kind='return',name='Pad return'))['trackId']
        h.edit('track.gain',dict(trackId=return_id,db=0))
        h.edit('drum.pad_send_set',dict(trackId=track,note=38,returnId=return_id,db=-6))
        wet=np.asarray(offline(h,end=2))
        send_ratio=float(np.mean(wet[1,100:14000]/baseline[1,100:14000]))
        assert abs(send_ratio-(1+10**(-6/20)))<1e-6 and np.array_equal(wet[0],baseline[0]),send_ratio
        h.edit('edit.undo')
        undone=np.asarray(offline(h,end=2))
        assert np.array_equal(undone,baseline)
        h.edit('edit.redo')
        h.edit('project.save')
        project=h.read()['projectPath']
        h.edit('project.open',dict(path=project))
        reopened=np.asarray(offline(h,end=2))
        assert np.array_equal(reopened,wet)
        return dict(enabledBuses=[0,1],routedMaximumSampleDelta=0,receiverGainDb=float(db(ratio)),
                    measuredDryPlusSendRatio=send_ratio,expectedDryPlusSendRatio=1+10**(-6/20),
                    singleSendUndo=True,reopenExact=True,workspace=str(h.workspace))


def presets(exe):
    with native_host(exe) as h:
        source=write_sample(h.workspace/'portable.wav',tone())
        added=sample_load(h,source,root=69,note=69)
        track,instance=added['trackId'],added['instanceId']
        unity(h,track)
        add_notes(h,track,[dict(pitch=69,startBeat=0,lengthBeats=3,velocity=127)],beats=4)
        reference=np.asarray(offline(h,end=2))
        saved=h.edit('preset.save',dict(name='Portable sampler',kind='device',instanceId=instance))
        original_asset=Path(h.read('sampler.get',dict(instanceId=instance))['pads'][0]['file'])
        source.unlink()
        original_asset.unlink()
        h.edit('preset.apply',dict(presetId=saved['id'],instanceId=instance))
        restored=np.asarray(offline(h,end=2))
        assert np.array_equal(restored,reference)
        library=h.read('preset.list',dict(includeFactory=True))['presets']
        checked=[]
        for kind in TYPES:
            factory=[p for p in library if p.get('factory') and p['devices'][0]['key']=='builtin:'+kind]
            assert len(factory)==3, factory
            if kind==TYPES[1]:
                h.edit('track.mute',dict(trackId=track,enabled=True))
                added=h.edit('plugin.builtin',dict(type=kind,newTrack=True))
                track,instance=added['trackId'],added['instanceId']
                unity(h,track)
                add_notes(h,track,[dict(pitch=36,startBeat=0,lengthBeats=.1,velocity=127),
                                   dict(pitch=38,startBeat=.5,lengthBeats=.1,velocity=110)],beats=4)
            for preset in factory:
                before=np.asarray(offline(h,end=2))
                values=h.read('plugin.parameters',dict(instanceId=instance))
                h.edit('preset.apply',dict(presetId=preset['id'],instanceId=instance))
                current=h.read('sampler.get',dict(instanceId=instance))
                assert current['pads'] and (len(current['pads'])==16 if kind==TYPES[1] else True)
                h.edit('edit.undo')
                assert h.read('plugin.parameters',dict(instanceId=instance))==values
                undone=np.asarray(offline(h,end=2))
                assert np.array_equal(undone,before), (kind,preset['name'],float(np.max(np.abs(undone-before))))
                h.edit('edit.redo')
                expected=np.asarray(offline(h,end=2))
                h.edit('project.save')
                project=h.read()['projectPath']
                h.edit('project.open',dict(path=project))
                reopened=np.asarray(offline(h,end=2))
                assert np.array_equal(reopened,expected)
                checked.append(dict(type=kind,name=preset['name'],undoExact=True,reopenExact=True))
        return dict(portableEmbeddedAssetsExact=True,originalAssetsDeleted=True,factory=checked,workspace=str(h.workspace))


def realtime(exe):
    with native_host(exe,inputs=True,audio_config={}) as h:
        source=write_sample(h.workspace/'realtime.wav',tone(997,8,amplitude=.015))
        sampler=sample_load(h,source,root=60,note=60)
        drum=h.edit('plugin.builtin',dict(type=TYPES[1],newTrack=True))
        for added in [sampler,drum]:
            unity(h,added['trackId'])
            if added==sampler:
                set_parameter(h,added['instanceId'],'p1.loop',1)
                set_parameter(h,added['instanceId'],'p1.filter',1)
                notes=[dict(pitch=60+i,startBeat=0,lengthBeats=8,velocity=70) for i in range(16)]
            else:
                pads=h.read('sampler.get',dict(instanceId=added['instanceId']))['pads']
                notes=[dict(pitch=pad['note'],startBeat=step*.25,lengthBeats=.1,velocity=80)
                       for step in range(16) for pad in pads]
            add_notes(h,added['trackId'],notes,beats=8)
        outputs=h.edit('drum.outputs_activate',dict(trackId=drum['trackId']))
        h.edit('transport.play')
        time.sleep(.5)
        before=metrics(h)
        time.sleep(2.5)
        after=metrics(h)
        h.edit('transport.stop')
        overruns=after['callbackOverruns']-before['callbackOverruns']
        assert overruns==0 and after['capturedFrames']>before['capturedFrames'], after
        assert after['graphLatencySamples']==0 and after['captureOverflows']==0
        return dict(callbackOverruns=overruns,callbackFrames=480,voices=16,drumPads=16,
                    enabledOutputBuses=sum(row['enabled'] for row in outputs['outputBuses']),
                    graphLatencySamples=after['graphLatencySamples'],maxProcessingMicros=after['maxProcessingMicros'],
                    workspace=str(h.workspace))


def mcp(exe):
    from mcp import ClientSession,StdioServerParameters
    from mcp.client.stdio import stdio_client
    with native_host(exe) as h:
        source=write_sample(h.workspace/'mcp.wav',tone())
        async def exercise():
            environment=dict(os.environ,PYTHONPATH=str(ROOT/'.tools/python'),
                             AI_FOR_MUSIC_ENDPOINT=str(h.workspace/'.runtime/session.json'))
            server=StdioServerParameters(command=sys.executable,args=[str(ROOT/'ai/mcp_server.py')],env=environment)
            async with stdio_client(server) as (read,write):
                async with ClientSession(read,write) as client:
                    await client.initialize()
                    async def call(name,payload=None):
                        result=await client.call_tool(name,payload or {})
                        assert not result.isError,(name,result)
                        return json.loads(result.content[0].text)
                    loaded=await call('load_sampler',dict(source=dict(path=str(source),root=69,note=69)))
                    found=await call('get_sampler',dict(instance_id=loaded['instance_id']))
                    assert found['type']==TYPES[0] and found['pads'][0]['detected_root']==69
                    parameters=await call('get_plugin_parameters',dict(instance_id=found['instance_id']))
                    assert len(parameters['parameters'])==867
                    await call('set_plugin_parameters',dict(instance_id=found['instance_id'],values=[dict(parameter_id='p1.tune',normalized=.625)]))
                    drum=await call('add_plugin',dict(builtin_type=TYPES[1],new_track_name='MCP drum machine'))
                    kits=await call('list_builtin_drum_kits')
                    assert [kit['id'] for kit in kits['kits']]==[808,909]
                    kit=await call('load_builtin_drum_kit',dict(track_id=drum['track_id'],kit=909))
                    assert len(kit['pads'])==16
                    outputs=await call('activate_drum_outputs',dict(track_id=drum['track_id']))
                    assert sum(bus['enabled'] for bus in outputs['output_buses'])==16
                    return_id=h.edit('track.add',dict(kind='return',name='MCP return'))['trackId']
                    await call('set_drum_pad_send',dict(track_id=drum['track_id'],note=38,return_track_id=return_id,db=-9))
                    sliced=await call('load_sampler',dict(source=dict(path=str(source),mode='slice')))
                    assert sliced['pads'] and all(pad['mode']==2 for pad in sliced['pads'])
                    return dict(types=TYPES,tools=6,officialSdk=True,chunkedUiUploadSeparate=True,sliceMode=True)
        return dict(asyncio.run(exercise()),workspace=str(h.workspace))


def drum_patterns_kits(exe):
    with native_host(exe) as h:
        added = h.edit('plugin.builtin',dict(type='afm_drum_machine',newTrack=True))
        track,instance = added['trackId'],added['instanceId']
        assert len(h.read('plugin.parameters',dict(instanceId=instance)))==899
        initial = h.read('drum.rack_get',dict(trackId=track))
        assert len(initial['pads']) == 16
        kit_results = []
        for style in [808,909]:
            first = h.edit('drum.kit_load',dict(trackId=track,kit=style))
            hashes = [hashlib.sha256(Path(p['file']).read_bytes()).hexdigest() for p in first['pads']]
            second = h.edit('drum.kit_load',dict(trackId=track,kit=style))
            repeat = [hashlib.sha256(Path(p['file']).read_bytes()).hexdigest() for p in second['pads']]
            assert hashes==repeat and len(hashes)==16 and len(set(hashes))==16
            kit_results.append(dict(style=style,pads=16,sha256=hashes,repeatedBytesIdentical=True))
        assert kit_results[0]['sha256'] != kit_results[1]['sha256']
        h.edit('edit.undo')
        assert h.read('drum.rack_get',dict(trackId=track)) == first
        notes = {p['note'] for p in first['pads']}
        next_notes = [n for n in range(128) if n not in notes][:16]
        for index,note in enumerate(next_notes):
            h.edit('drum.pad_set',dict(trackId=track,note=note,path=first['pads'][0]['file'],slot=index+16))
        assert len(h.read('drum.rack_get',dict(trackId=track))['pads'])==32
        rejected = h.client.request('drum.pad_set',dict(trackId=track,note=next(n for n in range(128) if n not in notes and n not in next_notes),
                                                      path=first['pads'][0]['file']),expected_revision=h.read()['revision'])
        assert not rejected['ok'] and '32' in rejected['error']
        draft = dict(name='Seeded probability',stepCount=64,stepBeats=.125,seed=1317,
                     lanes=[dict(note=note,cycle=16,steps=[dict(index=i,probability=probability,velocity=50+i) for i in range(16)])
                            for note,probability in [(36,.25),(38,.5),(42,.75),(46,0),(49,1)]])
        patterns = []
        for seed in [1317,1317,99]:
            draft['seed']=seed
            preview=h.read('drum.pattern_preview',draft)
            actual=[(n['pitch'],round(n['startBeat']/.125),n['velocity']) for n in preview['notes']]
            expected=sorted([(lane['note'],i,50+i%16) for lane in draft['lanes'] for i in range(64)
                             if probability_value(seed,lane['note'],i)<lane['steps'][0]['probability']],key=lambda n:(n[1],n[0]))
            assert actual==expected, (actual,expected)
            patterns.append(actual)
        assert patterns[0]==patterns[1] and patterns[0]!=patterns[2]
        saved=h.edit('drum.pattern_save',draft)
        placed=h.edit('drum.pattern_place',dict(trackId=track,patternId=saved['id'],startBeat=0))
        before=h.track(track)['clips'][0]['notes']
        h.edit('drum.pattern_save',dict(patternId=saved['id'],seed=1317))
        changed=h.track(track)['clips'][0]['notes']
        assert changed!=before
        h.edit('edit.undo')
        assert h.track(track)['clips'][0]['notes']==before
        h.edit('project.save')
        project=h.read()['projectPath']
        h.edit('project.open',dict(path=project))
        assert h.track(track)['clips'][0]['notes']==before
        return dict(kits=kit_results,padCapacity=32,probabilitySeeds=[1317,1317,99],acceptedHits=[len(p) for p in patterns],
                    independentHashMatches=True,linkedUndoAndReopen=True,workspace=str(h.workspace))


def legacy(exe):
    fixture=ROOT/'tests/fixtures/builtin-legacy-golden.zip'
    with native_host(exe) as h:
        copy=h.workspace/'Legacy-copy'
        with zipfile.ZipFile(fixture) as archive:
            golden=json.loads(archive.read('manifest.json'))
            assert golden['sha256']=='e8cd43c93f40f8448104edd84f2124b04d9f369c7653829788724989fdd0d47b'
            for relative,digest in golden['files'].items():
                target=(copy/relative).resolve()
                assert target.is_relative_to(copy.resolve()), relative
                data=archive.read(relative)
                assert hashlib.sha256(data).hexdigest()==digest, relative
                target.parent.mkdir(parents=True,exist_ok=True)
                target.write_bytes(data)
        h.edit('project.open',dict(path=str(copy/golden['projectPath'])))
        # The pre-change golden used Bridge.render's 24-bit PCM export. Compare
        # the same render entry point and format on both accepted builds.
        _, (rate,current)=h.render(4)
        current=np.asarray(current)
        previous=np.load(copy/golden['golden'])
        assert previous.shape==tuple(golden['shape'])
        assert hashlib.sha256(previous.astype('<f8').tobytes()).hexdigest()==golden['sha256']
        assert current.shape==previous.shape and np.array_equal(current,previous), float(np.max(np.abs(current-previous)))
        digest=hashlib.sha256(current.astype('<f8').tobytes()).hexdigest()
        assert digest==golden['sha256']
        return dict(sourceCommit=golden['sourceCommit'],sourceExecutableSha256=golden['executableSha256'],
                    frames=current.shape[1],maximumSampleDelta=0,pcmSha256=digest,workspace=str(h.workspace),
                    fixtureSha256=hashlib.sha256(fixture.read_bytes()).hexdigest())


def wrapper_cpu(exe):
    directory=ROOT/'.runtime'/('sampler-wrapper-'+uuid.uuid4().hex[:8])
    result=subprocess.run([str(exe),'--headless','--builtin-sampler-benchmark','--workspace',str(directory),
                           '--settings-dir',str(directory/'.runtime/settings')],cwd=ROOT,capture_output=True,
                          timeout=120,creationflags=subprocess.CREATE_NO_WINDOW)
    assert result.returncode==0, result.stderr
    report=json.loads((directory/'.runtime/builtin-sampler-wrapper.json').read_text(encoding='utf8'))
    assert len(report['results'])==4 and all(row['maximumAudioDelta']==0 for row in report['results']),report
    return dict(report,workspace=str(directory))


def webview(exe):
    from test_builtin_eq_meters import webview as run_webview
    return run_webview(exe,'builtin_sampler_ui_harness.tsx',timeout=120)


def production_ui(exe):
    from test_builtin_production_ui import sampler
    return sampler(exe)


def spectrum_fader(exe):
    from test_builtin_production_ui import fader
    return fader(exe)


def previous_stages(exe):
    artifact=ROOT/'.runtime/builtin-C-stageB-replay.json'
    result=subprocess.run([sys.executable,str(ROOT/'tests/test_builtin_eq_meters.py'),'--exe',str(exe),'--report',str(artifact)],
                          cwd=ROOT,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=600)
    log=artifact.with_suffix('.log')
    log.write_bytes(result.stdout)
    report=json.loads(artifact.read_text(encoding='utf8'))
    assert result.returncode==0 and report['stageB']['acceptancePassed'],(str(log),str(artifact))
    return dict(stageBAcceptance=report['stageB']['acceptance'],stageAReplayed=True,report=str(artifact),log=str(log))


from realtime_lock import realtime_suite


@realtime_suite('realtime', 'wrapper_cpu', 'spectrum_fader', 'previous_stages')
def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only')
    parser.add_argument('--regressions',action='store_true')
    parser.add_argument('--report',type=Path,default=REPORT)
    args=parser.parse_args()
    cases=dict(root_pitch=root_pitch,loop_envelopes=loop_envelopes,voices_filters=voices_filters,
               live_waveform_controls=live_waveform_controls,
               host_assets=lambda:host_assets(args.exe),uploads=lambda:uploads(args.exe),slice_zones=lambda:slice_zones(args.exe),
               drum_patterns_kits=lambda:drum_patterns_kits(args.exe),outputs_sends=lambda:outputs_sends(args.exe),
               presets=lambda:presets(args.exe),legacy=lambda:legacy(args.exe),realtime=lambda:realtime(args.exe),
               wrapper_cpu=lambda:wrapper_cpu(args.exe),mcp=lambda:mcp(args.exe),webview=lambda:webview(args.exe),
               production_ui=lambda:production_ui(args.exe),spectrum_fader=lambda:spectrum_fader(args.exe),
               automation=lambda:automation(args.exe,TYPES),midi=lambda:midi(args.exe,TYPES),
               previous_stages=lambda:previous_stages(args.exe))
    prior=ROOT/'.runtime/builtin-B-accepted.json'
    aggregate=json.loads(prior.read_text(encoding='utf8')) if prior.exists() else dict(stages={})
    aggregate['commitsB']=['5e97101','c622ce8']
    aggregate['stages']['C']='in_progress'
    aggregate['passed']=False
    phase=dict(stage='C',passed=False,executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
               dspFixtureSha256=hashlib.sha256(FIXTURE.read_bytes()).hexdigest(),acceptance={},
               baseCommit=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip())
    def publish(_=None):
        aggregate['stageC']=phase
        args.report.write_text(json.dumps(aggregate,ensure_ascii=False,indent=2),encoding='utf8')
    for name in args.only.split(',') if args.only else cases:
        print('START C',name,flush=True)
        started=time.monotonic()
        try:
            phase['acceptance'][name]=dict(passed=True,metrics=cases[name]())
        except Exception:
            phase['acceptance'][name]=dict(passed=False,error=traceback.format_exc())
        phase['acceptance'][name]['seconds']=round(time.monotonic()-started,3)
        publish()
        print('DONE C',name,phase['acceptance'][name]['passed'],flush=True)
    phase['acceptancePassed']=set(phase['acceptance'])==set(cases) and all(row['passed'] for row in phase['acceptance'].values())
    if args.regressions and phase['acceptancePassed']:
        regressions(phase,stage='C',publish_report=publish)
    phase['passed']=phase['acceptancePassed'] and phase.get('regressionsPassed',False)
    if not args.only:
        aggregate['stages']['C']='passed' if phase['passed'] else 'failed' if args.regressions or not phase['acceptancePassed'] else 'regressions_pending'
    aggregate['passed']=phase['passed']
    aggregate['unverified']=['Physical devices and manual visual/listening review','Surround-channel EBU and original programme test files']
    publish()
    return 0 if (phase['passed'] if args.regressions else all(row['passed'] for row in phase['acceptance'].values())) else 1


if __name__=='__main__':
    raise SystemExit(main())

"""Stage B through the production DSP, synthetic host, UI and official MCP SDK.

Signals are synthesized from EBU Tech 3341/3342 definitions. No test audio or
third-party implementation is downloaded. Relative response checks use RBJ
coefficients independently constructed here, with rendered impulse validation.
"""
from __future__ import annotations

import argparse
import asyncio
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
import traceback
import uuid
import wave

from test_builtin_dynamics import ROOT, REPORT, FIXTURE, DSP, np, db, automation, midi, set_parameter, regressions
from test_v3 import native_host, wait_until
from test_pdc import metrics, offline

TYPES = ['afm_spectral_eq', 'afm_lufs', 'afm_spectrum']


def coefficients(kind, frequency, gain, q, rate):
    angle = 2*np.pi*min(frequency, rate*.49)/rate
    s, c = np.sin(angle), np.cos(angle)
    alpha = s/(2*q)
    a = 10**(gain/40)
    beta = 2*np.sqrt(a)*alpha
    if kind == 0:
        return [1+alpha*a, -2*c, 1-alpha*a], [1+alpha/a, -2*c, 1-alpha/a]
    if kind == 1:
        return [a*((a+1)-(a-1)*c+beta), 2*a*((a-1)-(a+1)*c), a*((a+1)-(a-1)*c-beta)], [(a+1)+(a-1)*c+beta, -2*((a-1)+(a+1)*c), (a+1)+(a-1)*c-beta]
    if kind == 2:
        return [a*((a+1)+(a-1)*c+beta), -2*a*((a-1)+(a+1)*c), a*((a+1)+(a-1)*c-beta)], [(a+1)-(a-1)*c+beta, 2*((a-1)-(a+1)*c), (a+1)-(a-1)*c-beta]
    if kind == 3:
        return [(1+c)/2, -(1+c), (1+c)/2], [1+alpha, -2*c, 1-alpha]
    if kind == 4:
        return [(1-c)/2, 1-c, (1-c)/2], [1+alpha, -2*c, 1-alpha]
    if kind == 5:
        return [1, -2*c, 1], [1+alpha, -2*c, 1-alpha]
    return [alpha, 0, -alpha], [1+alpha, -2*c, 1-alpha]


def response(kind, frequency, gain, q, slope, rate, probes):
    sections = []
    if kind in (3, 4):
        order = round(slope/6)
        if order % 2:
            k = np.tan(np.pi*min(frequency, rate*.49)/rate)
            b = (k if kind == 4 else 1)/(1+k)
            sections.append(([b, b if kind == 4 else -b, 0], [1, (k-1)/(k+1), 0]))
        for index in range(order//2):
            stage_q = 1/(2*np.sin(np.pi*(2*index+1)/(2*order)))
            if index == 0:
                stage_q *= q/np.sqrt(.5)
            sections.append(coefficients(kind, frequency, 0, stage_q, rate))
    elif kind == 7:
        sections = [coefficients(1, frequency, -gain/2, q, rate), coefficients(2, frequency, gain/2, q, rate)]
    else:
        sections = [coefficients(kind, frequency, gain, q, rate)]
    z = np.exp(-2j*np.pi*np.asarray(probes)/rate)
    output = np.ones_like(z)
    for b, a in sections:
        output *= (b[0]+b[1]*z+b[2]*z*z)/(a[0]+a[1]*z+a[2]*z*z)
    return output


def equaliser():
    dsp = DSP()
    cases = []
    maximum_rendered = maximum_coefficients = 0
    configurations = []
    for kind in range(8):
        for frequency in [80, 1000, 16000, 24000]:
            for q in [.25, np.sqrt(.5), 4, 18]:
                if kind in (3, 4):
                    configurations.extend((kind, frequency, 0, q, slope) for slope in [6, 12, 18, 24, 48, 96])
                else:
                    configurations.extend((kind, frequency, gain, q, 12) for gain in [-18, 0, 18])
    for kind, frequency, gain, q, slope in configurations:
        frames = 131072
        if kind in (3,4) and slope >= 12:
            order = round(slope/6)
            highest_q = q/np.sqrt(.5)/(2*np.sin(np.pi/(2*order)))
            decay_frames = 24*2*highest_q/np.sin(2*np.pi*min(frequency,48000*.49)/48000)
            frames = max(frames,2**math.ceil(math.log2(decay_frames)))
        impulse = np.zeros(frames,dtype=np.float32)
        impulse[0] = .001
        frequencies = np.fft.rfftfreq(frames,1/48000)
        p = dict(zip(['b1.enabled','b1.type','b1.frequency','b1.gain','b1.q','b1.slope'], [1,kind,frequency,gain,q,slope]))
        rendered, result = dsp.run(TYPES[0], impulse, p)
        curve = result['response']
        expected_curve = 20*np.log10(np.maximum(np.abs(response(kind, frequency, gain, q, slope, 48000, curve['frequenciesHz'])),1e-30))
        finite = np.ones(len(expected_curve),dtype=bool)
        if kind == 5:
            zero = np.isclose(curve['frequenciesHz'],min(frequency,48000*.49),rtol=1e-10)
            assert all(np.array(curve['leftDb'])[zero] < -160)
            finite &= ~zero
        curve_error = float(np.max(np.abs(np.array(curve['leftDb'])[finite]-expected_curve[finite])))
        assert curve_error < .1, ('RBJ/analytic coefficient response', p, curve_error)
        actual = np.fft.rfft(rendered[:,0])/.001
        expected = response(kind, frequency, gain, q, slope, 48000, frequencies)
        # The coefficient check above covers the deep stopband. Float WAV
        # quantisation limits relative dB tests of a rendered near-zero tail.
        selected = (frequencies >= 20) & (frequencies <= 48000*.49) & (np.abs(expected) >= .001)
        rendered_error = float(np.max(np.abs(db(actual[selected])-db(expected[selected]))))
        assert rendered_error < .1, ('Rendered response', p, rendered_error)
        assert result['latencySamples'] == 0
        maximum_rendered = max(maximum_rendered, rendered_error)
        maximum_coefficients = max(maximum_coefficients, curve_error)
        cases.append(dict(parameters=p, coefficientErrorDb=curve_error, renderedErrorDb=rendered_error))
    for rate in [44100,96000]:
        impulse = np.zeros(131072,dtype=np.float32)
        impulse[0] = .001
        probes = np.fft.rfftfreq(len(impulse),1/rate)
        for kind in range(8):
            settings = {'b1.enabled':1,'b1.type':kind,'b1.frequency':1000,'b1.gain':6,'b1.q':np.sqrt(.5),'b1.slope':24}
            output, result = dsp.run(TYPES[0],impulse,settings,rate=rate)
            curve = result['response']
            expected = 20*np.log10(np.maximum(np.abs(response(kind,1000,6,np.sqrt(.5),24,rate,curve['frequenciesHz'])),1e-30))
            error = float(np.max(np.abs(expected-np.array(curve['leftDb']))))
            assert error < .1, (rate,kind,error)
            expected_audio = response(kind,1000,6,np.sqrt(.5),24,rate,probes)
            selected = (probes>=20)&(probes<=rate*.49)&(np.abs(expected_audio)>=.001)
            rendered_error = float(np.max(np.abs(db(np.fft.rfft(output[:,0])[selected]/.001)-db(expected_audio[selected]))))
            assert rendered_error < .1, (rate,kind,rendered_error)
            maximum_coefficients = max(maximum_coefficients,error)
            maximum_rendered = max(maximum_rendered,rendered_error)
            cases.append(dict(rate=rate,parameters=settings,coefficientErrorDb=error,renderedErrorDb=rendered_error))
    bypass = []
    for rate in [44100, 48000, 96000]:
        audio = np.random.default_rng(80).uniform(-.5,.5,(16000,2)).astype(np.float32)
        output, result = dsp.run(TYPES[0], audio, rate=rate)
        assert np.array_equal(audio, output) and result['latencySamples'] == 0
        bypass.append(rate)
    t = np.arange(96000)/48000
    source = np.column_stack([.1*np.sin(2*np.pi*997*t), .2*np.cos(2*np.pi*997*t)]).astype(np.float32)
    factor = 10**(6/20)
    routes = []
    for channel in range(5):
        expected = source.astype(float).copy()
        if channel == 0:
            expected *= factor
        elif channel == 3:
            expected[:,0] *= factor
        elif channel == 4:
            expected[:,1] *= factor
        else:
            mid, side = (expected[:,0]+expected[:,1])*.5, (expected[:,0]-expected[:,1])*.5
            if channel == 1: mid *= factor
            else: side *= factor
            expected = np.column_stack([mid+side, mid-side])
        output, _ = dsp.run(TYPES[0], source, {'b1.enabled':1,'b1.frequency':997,'b1.gain':6,'b1.channel':channel})
        error = float(np.max(np.abs(output[48000:]-expected[48000:])))
        assert error < 3e-6, (channel, error)
        routes.append(dict(channel=channel, maximumSampleError=error))
    return dict(configurations=len(cases), cases=cases, maximumCoefficientErrorDb=maximum_coefficients,
                maximumRenderedErrorDb=maximum_rendered, bitExactDisabledRates=bypass, routes=routes,
                workspace=str(dsp.directory), frequencyClamp='.49 * sample rate')


def tone_segments(segments, rate=48000, frequency=1000):
    return np.concatenate([10**(level/20)*np.sin(2*np.pi*frequency*np.arange(round(seconds*rate))/rate)
                           if level is not None else np.zeros(round(seconds*rate)) for seconds, level in segments])


def loudness():
    dsp = DSP()
    results = []
    definitions = [([(20,-23)],-23), ([(20,-33)],-33),
                   ([(10,-36),(60,-23),(10,-36)],-23),
                   ([(10,-72),(10,-36),(60,-23),(10,-36),(10,-72)],-23),
                   ([(20,-26),(20.1,-20),(20,-26)],-23)]
    for index, (segments, expected) in enumerate(definitions, 1):
        _, result = dsp.run(TYPES[1], tone_segments(segments))
        reading = result['loudness']
        assert abs(reading['integrated']-expected) < .1, (index, reading)
        if index <= 2:
            for field in ['momentary','shortTerm']:
                assert abs(reading[field]-expected) < .1, (index, field, reading)
        results.append(dict(tech3341Case=index, expected=expected, measured={key:reading[key] for key in ['momentary','shortTerm','integrated']}))
    for number, segments, field, warmup in [
        (9, [(1.34,-20),(1.66,-30)]*5, 2, 3), (12,[(.18,-20),(.22,-30)]*25, 1, 1)]:
        _, result = dsp.run(TYPES[1], tone_segments(segments), trace=True)
        trace = np.array(json.loads(Path(result['trace']).read_text(encoding='utf-8-sig')))
        error = float(np.max(np.abs(trace[trace[:,0] >= warmup+.01,field]+23)))
        assert error < .1, (number, error)
        results.append(dict(tech3341Case=number, maximumErrorLU=error))
    for number, duration, spacing, ascending, field in [(10,3,.15,False,2),(11,3,.15,True,2),
                                                       (13,.4,.02,False,1),(14,.4,.02,True,1)]:
        segments, windows, start = [], [], 0
        for i in range(20):
            leading = i*spacing
            level = -38+i if ascending else -23
            trailing = duration-leading if ascending else 1
            segments.extend([(leading,None),(duration,level),(trailing,None)])
            windows.append((start+leading,start+leading+duration+.011,level))
            start += leading+duration+trailing
        _, result = dsp.run(TYPES[1], tone_segments(segments), trace=True)
        trace = np.array(json.loads(Path(result['trace']).read_text(encoding='utf-8-sig')))
        errors = []
        for first,last,expected in windows:
            maximum = float(np.max(trace[(trace[:,0] >= first)&(trace[:,0] <= last),field]))
            errors.append(abs(maximum-expected))
        assert max(errors) < .1, (number, errors)
        results.append(dict(tech3341Case=number, maximumErrorLU=max(errors)))
    return dict(cases=results, workspace=str(dsp.directory), generated=True)


def loudness_range():
    dsp = DSP()
    cases = []
    for levels, expected in [([-20,-30],10),([-20,-15],5),([-40,-20],20),([-50,-35,-20,-35,-50],15)]:
        source = tone_segments([(20, level) for level in levels]+[(1.5,None)])
        _, result = dsp.run(TYPES[1], source)
        measured = result['loudness']['lra']
        assert abs(measured-expected) < 1, (levels, expected, measured)
        cases.append(dict(levels=levels, expectedLU=expected, measuredLU=measured))
    return dict(tech3342Cases=cases, workspace=str(dsp.directory))


def true_peak():
    dsp = DSP()
    cases = []
    for rate in [44100,48000,96000]:
        for number, (divisor, phase, amplitude) in enumerate([(4,0,.5),(4,45,.5),(6,60,.5),(8,67.5,.5),(4,45,1.41)],15):
            source = amplitude*np.sin(2*np.pi*np.arange(rate)/divisor+phase*np.pi/180)
            fade = round(rate*.01)
            source[:fade] *= np.linspace(0,1,fade)
            source[-fade:] *= np.linspace(1,0,fade)
            _, result = dsp.run(TYPES[1], source, rate=rate)
            expected = 20*np.log10(amplitude)
            measured = result['loudness']['truePeakDbTP']
            error = measured-expected
            cases.append(dict(tech3341Case=number,rate=rate, divisor=divisor, phase=phase,
                              expectedDbTP=float(expected), measuredDbTP=measured,signedErrorDb=float(error),passed=bool(-.4 <= error <= .2)))
        # Tech 3341 Table 1 cases 20–23. Insert one fs/4 period into an fs/6
        # sinusoid at a zero crossing, maintaining phase continuity at both ends.
        high = np.arange(rate*4)
        start = (len(high)//2)//24*24
        phase = 2*np.pi*high/24
        phase[start:start+16] = 2*np.pi*np.arange(16)/16
        phase[start+16:] -= 2*np.pi*16/24
        source = .5*np.sin(phase)
        source[start:start+16] *= 2
        fade = round(rate*4*.01)
        source[:fade] *= np.linspace(0,1,fade)
        source[-fade:] *= np.linspace(1,0,fade)
        taps = np.arange(-256,257)
        antialias = .25*np.sinc(.25*taps)*np.kaiser(len(taps),10)
        antialias /= antialias.sum()
        source = np.convolve(source,antialias,mode='same')
        for offset in range(4):
            _, result = dsp.run(TYPES[1], source[offset::4],rate=rate)
            measured = result['loudness']['truePeakDbTP']
            cases.append(dict(tech3341Case=20+offset,rate=rate,downsampleOffset=offset,expectedDbTP=0,
                              measuredDbTP=measured,signedErrorDb=measured,passed=-.4 <= measured <= .2))
    report = dict(cases=cases, workspace=str(dsp.directory),toleranceDb=dict(underestimate=-.4,overestimate=.2),
                  standard='EBU Tech 3341 (2023) section 2.9, Table 1, cases 15–23, printed page 9',
                  source='https://tech.ebu.ch/docs/tech/tech3341.pdf',
                  filter='4x grid, 64 taps per fractional phase, Kaiser beta 8.6; original samples provide phase zero')
    (ROOT/'.runtime/builtin-true-peak-signed.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    assert all(row['passed'] for row in cases), [row for row in cases if not row['passed']]
    return report


def spectrum():
    dsp = DSP()
    cases = []
    for size in range(5):
        for frequency in [93.75, 997, 6000]:
            source = .25*np.sin(2*np.pi*frequency*np.arange(48000*4)/48000)
            _, result = dsp.run(TYPES[2], source, dict(fftSize=size, slope=0), spectrum=True)
            spectrum = result['spectrum']
            assert spectrum['fftSize'] == 2**(10+size)
            channel = spectrum['channels'][0]
            assert abs(channel['peakFrequencyHz']-frequency) < 48000/spectrum['fftSize']*.02+1, channel
            assert abs(channel['peakLevelDbFS']-20*np.log10(.25)) < .1, channel
            assert result['droppedSamples'] == 0
            cases.append(dict(size=spectrum['fftSize'], frequency=frequency, measuredFrequency=channel['peakFrequencyHz'], levelDbFS=channel['peakLevelDbFS']))
    source = .1*np.sin(2*np.pi*1000*np.arange(48000*3)/48000)
    _, result = dsp.run(TYPES[2], np.column_stack([source,-source]), dict(channelMode=1), spectrum=True)
    channels = result['spectrum']['channels']
    assert channels[0]['peakLevelDbFS'] <= -119 and abs(channels[1]['peakLevelDbFS']+20) < .1
    return dict(cases=cases, midSide=True, workspace=str(dsp.directory))


def host_signal(h, seconds=16):
    h.edit('track.gain',dict(trackId='master',db=0))
    track = h.edit('track.add',dict(kind='audio',name='Meter signal'))['trackId']
    h.edit('track.gain',dict(trackId=track,db=0))
    source = h.workspace/'meter-signal.wav'
    audio = tone_segments([(seconds,-20)], frequency=997)
    with wave.open(str(source),'wb') as output:
        output.setparams((2,2,48000,0,'NONE','not compressed'))
        stereo = np.column_stack([audio,audio])
        output.writeframes((stereo*32767).astype('<i2').tobytes())
    h.edit('audio.import',dict(trackId=track,path=str(source),startBeat=0))
    return track


def host(exe):
    rows = []
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = host_signal(h)
        reference = offline(h)
        factory = h.read('preset.list',dict(includeFactory=True))['presets']
        for kind in TYPES:
            instance = h.edit('plugin.builtin',dict(trackId=track,type=kind))['instanceId']
            parameters = h.read('plugin.parameters',dict(instanceId=instance))
            assert len(parameters) == {'afm_spectral_eq':71,'afm_lufs':2,'afm_spectrum':7}[kind]
            assert all('minimum' in p and 'maximum' in p for p in parameters)
            assert np.array_equal(np.asarray(reference),np.asarray(offline(h))), kind
            first = parameters[0]
            h.edit('plugin.parameter_set',dict(instanceId=instance,parameterId=first['id'],normalized=.75))
            h.edit('edit.undo')
            assert abs(h.read('plugin.parameters',dict(instanceId=instance))[0]['normalized']-first['normalized']) < 1e-6
            before = h.read('plugin.parameters',dict(instanceId=instance))
            h.edit('project.save'); h.edit('project.open',dict(path=h.read()['projectPath']))
            assert h.read('plugin.parameters',dict(instanceId=instance)) == before
            sounds = [preset for preset in factory if preset['devices'][0]['key']=='builtin:'+kind]
            assert 3 <= len(sounds) <= 6
            for sound in sounds:
                h.edit('preset.apply',dict(presetId=sound['id'],instanceId=instance)); h.edit('edit.undo')
            assert h.read('plugin.parameters',dict(instanceId=instance)) == before
            rows.append(dict(type=kind, parameters=len(parameters), factoryPresets=len(sounds), saveReopen=True, undo=True, exactPassthrough=True))
            h.edit('plugin.remove',dict(instanceId=instance))
    return dict(plugins=rows)


def realtime(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = host_signal(h)
        eq = h.edit('plugin.builtin',dict(trackId=track,type=TYPES[0]))['instanceId']
        meter = h.edit('plugin.builtin',dict(trackId='master',type=TYPES[1]))['instanceId']
        analyser = h.edit('plugin.builtin',dict(trackId='master',type=TYPES[2]))['instanceId']
        h.edit('transport.play'); time.sleep(.4)
        before = metrics(h)
        time.sleep(1)
        closed = metrics(h)
        assert closed['callbackOverruns']-before['callbackOverruns'] == 0, dict(before=before, closed=closed)
        assert h.read('plugin.telemetry',dict(instanceId=eq))['fftFrames'] == 0
        for instance in [eq,analyser]:
            h.read('plugin.analysis_subscribe',dict(instanceId=instance,subscriptionId='gate',enabled=True))
        # Renew the leases while the production 30 Hz timers drain the queues.
        for _ in range(4):
            time.sleep(.5)
            for instance in [eq,analyser]:
                h.read('plugin.analysis_subscribe',dict(instanceId=instance,subscriptionId='gate',enabled=True))
        opened = metrics(h)
        assert opened['callbackOverruns']-closed['callbackOverruns'] == 0, dict(closed=closed, opened=opened)
        snapshots = {instance:h.read('plugin.telemetry',dict(instanceId=instance)) for instance in [eq,meter,analyser,'master']}
        assert all(row['droppedSamples']==row['droppedPackets']==0 for row in snapshots.values())
        assert snapshots[eq]['fftFrames'] > 0 and snapshots[analyser]['fftFrames'] > 0
        assert snapshots['master']['loudness']['integrated'] > -30
        set_parameter(h,analyser,'freeze',1); time.sleep(.1)
        frozen = h.read('plugin.telemetry',dict(instanceId=analyser)); time.sleep(.25)
        held = h.read('plugin.telemetry',dict(instanceId=analyser))
        assert held['fftFrames']==frozen['fftFrames'] and held['spectrum']==frozen['spectrum']
        for instance in [eq,analyser]:
            h.read('plugin.analysis_subscribe',dict(instanceId=instance,subscriptionId='gate',enabled=False))
        shut = h.read('plugin.telemetry',dict(instanceId=eq)); time.sleep(.2)
        assert h.read('plugin.telemetry',dict(instanceId=eq))['fftFrames']==shut['fftFrames']
        revision = h.read()['revision']
        reset = h.read('plugin.analysis_reset',dict(instanceId=meter))
        assert reset['loudness']['integrated']==-120 and reset['loudness']['lra']==0
        assert h.read()['revision']==revision
        h.edit('transport.stop')
        return dict(callbackOverrunsClosed=closed['callbackOverruns']-before['callbackOverruns'],
                    callbackOverrunsOpen=opened['callbackOverruns']-closed['callbackOverruns'],
                    maxProcessingMicros=opened['maxProcessingMicros'], freeze=True, noFftClosed=True,
                    resetTransient=True, telemetry={key:{field:row[field] for field in
                        ['messageThreadMeanMicros','messageThreadMaximumMicros','droppedSamples','droppedPackets','fftFrames']}
                        for key,row in snapshots.items()}, workspace=str(h.workspace))


def wrapper_cpu(exe):
    directory = ROOT/'.runtime'/('analysis-wrapper-'+uuid.uuid4().hex[:8])
    result = subprocess.run([str(exe),'--headless','--builtin-analysis-benchmark','--workspace',str(directory),
                             '--settings-dir',str(directory/'settings')],cwd=ROOT,capture_output=True,timeout=120,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    assert result.returncode == 0, result.stderr
    report = json.loads((directory/'.runtime/builtin-analysis-wrapper.json').read_text(encoding='utf-8-sig'))
    assert len(report['results']) == 5
    assert all(row['maximumAudioDelta']==0 and row['droppedSamples']==row['droppedPackets']==0 for row in report['results'])
    return report


def grouped_gestures(exe):
    with native_host(exe,inputs=True,audio_config={}) as h:
        instance = h.edit('plugin.builtin',dict(trackId='master',type=TYPES[0]))['instanceId']
        targets = [dict(method='plugin.parameter_set',params=dict(instanceId=instance,parameterId=key))
                   for key in ['b1.frequency','b1.gain']]
        def values():
            return [p['normalized'] for p in h.read('plugin.parameters',dict(instanceId=instance))
                    if p['id'] in ['b1.frequency','b1.gain']]
        before = values()
        h.edit('parameter.live',dict(gestureId='xy',phase='begin',targets=targets))
        h.edit('parameter.live',dict(gestureId='xy',phase='update',values=[.2,.7]))
        valid = values()
        assert all(abs(a-b)<1e-6 for a,b in zip(valid,[.2,.7])), valid
        for invalid in [[.3,2],[.3],['invalid',.6]]:
            try:
                h.edit('parameter.live',dict(gestureId='xy',phase='update',values=invalid))
            except RuntimeError:
                pass
            else:
                raise AssertionError(('Invalid grouped update accepted',invalid))
            assert values() == valid, 'Partially applied grouped update'
        h.edit('parameter.live',dict(gestureId='xy',phase='end',values=[.25,.75]))
        changed = values()
        h.edit('edit.undo'); assert values() == before
        h.edit('edit.redo'); assert values() == changed
        h.edit('parameter.live',dict(gestureId='cancel',phase='begin',targets=targets))
        h.edit('parameter.live',dict(gestureId='cancel',phase='update',values=[.8,.2]))
        h.edit('parameter.live',dict(gestureId='cancel',phase='cancel'))
        assert values() == changed
        h.edit('edit.undo'); assert values() == before
        track = h.edit('track.add',dict(name='XY automation',kind='audio'))['trackId']
        automated = h.edit('plugin.builtin',dict(trackId=track,type=TYPES[0]))['instanceId']
        targets = [dict(method='plugin.parameter_set',params=dict(instanceId=automated,parameterId=key))
                   for key in ['b1.frequency','b1.gain']]
        lanes = [automated+':'+key for key in ['b1.frequency','b1.gain']]
        modes = []
        for mode in ['off','read','touch','latch','write']:
            for lane in lanes:
                h.edit('automation.set',dict(trackId=track,param=lane,points=[dict(beat=0,value=.5),dict(beat=20,value=.5)]))
            h.edit('track.automation_mode',dict(trackIds=[track],mode=mode))
            prior = h.track(track)['automation']
            h.edit('transport.play')
            time.sleep(.15)
            h.edit('parameter.live',dict(gestureId=mode,phase='begin',targets=targets))
            for value in [.6,.7,.8]:
                h.edit('parameter.live',dict(gestureId=mode,phase='update',values=[value,1-value]))
                time.sleep(.035)
            h.edit('parameter.live',dict(gestureId=mode,phase='end',values=[.8,.2]))
            time.sleep(.18)
            h.edit('transport.stop')
            after = h.track(track)['automation']
            if mode in ['off','read']:
                assert after == prior, mode
            else:
                for lane,expected in zip(lanes,[.8,.2]):
                    actual = next(row for row in after if row['param']==lane)
                    assert any(abs(point['value']-expected)<.01 for point in actual['points']), (mode,lane,actual)
                h.edit('edit.undo')
                assert h.track(track)['automation'] == prior, (mode,'One pass undo must restore both lanes')
                h.edit('edit.redo')
                assert h.track(track)['automation'] == after
            h.edit('transport.seek',dict(beat=0))
            modes.append(mode)
        return dict(singleUndo=True,redo=True,cancelHasNoUndoItem=True,atomicInvalidUpdates=3,before=before,after=changed,
                    groupedAutomationModes=modes,entirePassUndo=True)


def webview(exe, harness='builtin_analysis_ui_harness.tsx', timeout=60):
    prefix = 'builtin-analysis-webview-' if harness == 'builtin_analysis_ui_harness.tsx' else 'builtin-sampler-webview-'
    workspace = ROOT/'.runtime'/(prefix+uuid.uuid4().hex[:8])
    runtime = workspace/'.runtime'
    runtime.mkdir(parents=True)
    (runtime/'test-audio.json').write_text('{}',encoding='utf8')
    source = workspace/'signal.wav'
    audio = tone_segments([(30,-18)],frequency=997)
    with wave.open(str(source),'wb') as output:
        output.setparams((2,2,48000,0,'NONE','not compressed'))
        output.writeframes((np.column_stack([audio,audio])*32767).astype('<i2').tobytes())
    bundle = runtime/'harness.js'
    subprocess.run(['node',str(ROOT/'ui/node_modules/esbuild/bin/esbuild'),str(ROOT/'tests'/harness),
                    '--bundle','--format=esm','--jsx=automatic','--jsx-import-source='+str(ROOT/'ui/node_modules/react'),
                    '--define:process.env.NODE_ENV="production"','--outfile='+str(bundle)],check=True,cwd=ROOT)
    root_style = ' style="width:900px;padding:12px"' if harness == 'builtin_analysis_ui_harness.tsx' else ''
    page = ('<!doctype html><html><head><link rel="stylesheet" href="/styles.css"></head><body><div id="root"'+root_style+'></div><script type="module" src="/harness.js"></script></body></html>').encode()
    resources = {'/':(page,'text/html'),'/harness.js':(bundle.read_bytes(),'text/javascript'),
                 '/styles.css':((ROOT/'ui/src/styles.css').read_bytes(),'text/css'),
                 '/source':(json.dumps(dict(path=str(source))).encode(),'application/json'),
                 '/audio':(source.read_bytes(),'audio/wav')}
    result, done = {}, threading.Event()
    class Handler(BaseHTTPRequestHandler):
        def log_message(self,*_):
            pass
        def do_GET(self):
            if self.path == '/metrics':
                path = runtime/'test-inputs.json'
                data,mime = path.read_bytes(),'application/json'
            else:
                data,mime = resources.get(self.path,resources['/'])
            self.send_response(200); self.send_header('Content-Type',mime); self.end_headers(); self.wfile.write(data)
        def do_POST(self):
            data = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            self.send_response(200)
            self.end_headers()
            if self.path == '/diagnostic':
                (workspace/'timings.json').write_text(json.dumps(data,indent=2),encoding='utf8')
            else:
                result.update(data)
                done.set()
    server = ThreadingHTTPServer(('127.0.0.1',0),Handler)
    threading.Thread(target=server.serve_forever,daemon=True).start()
    child = subprocess.Popen([str(exe),'--test-inputs','--workspace',str(workspace),'--settings-dir',str(runtime/'settings'),
                              '--dev-ui',f'http://127.0.0.1:{server.server_port}'],cwd=ROOT,creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        assert done.wait(timeout), ('WebView timed out',child.poll(),str(workspace))
        (workspace/'result.json').write_text(json.dumps(result,indent=2),encoding='utf8')
        assert result.get('ok'), result
        return dict(result,workspace=str(workspace))
    finally:
        if child.poll() is None:
            child.terminate(); child.wait(timeout=15)
        server.shutdown(); server.server_close()


def mcp(exe):
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client
    with native_host(exe,inputs=True,audio_config={}) as h:
        host_signal(h)
        h.edit('transport.play')
        async def exercise():
            environment = dict(os.environ,PYTHONPATH=str(ROOT/'.tools/python'),AI_FOR_MUSIC_ENDPOINT=str(h.workspace/'.runtime/session.json'))
            server = StdioServerParameters(command=sys.executable,args=[str(ROOT/'ai/mcp_server.py')],env=environment)
            checked = []
            async with stdio_client(server) as (reader,writer):
                async with ClientSession(reader,writer) as client:
                    await client.initialize()
                    async def call(name, params):
                        result = await client.call_tool(name,params)
                        assert not result.isError, (name,result)
                        return json.loads(result.content[0].text)
                    for kind in TYPES:
                        added = await call('add_plugin',dict(track_id='master',builtin_type=kind))
                        instance = added['instance_id']
                        parameters = await call('get_plugin_parameters',dict(instance_id=instance))
                        first = parameters['parameters'][0]
                        await call('set_plugin_parameters',dict(instance_id=instance,values=[dict(parameter_id=first['parameter_id'],normalized=.5)]))
                        telemetry = await call('get_builtin_plugin_telemetry',dict(instance_id=instance))
                        assert telemetry['latencySamples']==0
                        if kind != TYPES[1]:
                            spectrum = await call('get_builtin_spectrum',dict(instance_id=instance))
                            assert spectrum['status']=='ready' and spectrum['spectrum']['channels']
                        await call('reset_builtin_analysis',dict(instance_id=instance))
                        checked.append(kind)
                    master = await call('get_builtin_plugin_telemetry',dict(instance_id='master'))
                    assert 'loudness' in master
            return checked
        return dict(officialSdk=True,types=asyncio.run(exercise()))


def dynamics_regression(exe):
    destination = ROOT/'.runtime/builtin-B-repair-dynamics-regression.json'
    command = [sys.executable,'tests/test_builtin_dynamics.py','--exe',str(exe),'--report',str(destination)]
    result = subprocess.run(command,cwd=ROOT,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    log = ROOT/'.runtime/builtin-B-repair-dynamics-regression.log'
    log.write_bytes(result.stdout)
    report = json.loads(destination.read_text(encoding='utf8'))
    assert result.returncode == 0 and report['acceptancePassed'], (result.returncode,str(log))
    return dict(acceptanceGroups=13,report=str(destination),log=str(log))


from realtime_lock import realtime_suite


@realtime_suite('realtime', 'wrapper_cpu', 'dynamics_regression')
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only')
    parser.add_argument('--regressions',action='store_true')
    parser.add_argument('--report',type=Path,default=REPORT)
    args = parser.parse_args()
    cases = dict(eq=equaliser,loudness=loudness,lra=loudness_range,true_peak=true_peak,spectrum=spectrum,
                 host=lambda:host(args.exe),automation=lambda:automation(args.exe,TYPES),midi=lambda:midi(args.exe,TYPES),
                 realtime=lambda:realtime(args.exe),wrapper_cpu=lambda:wrapper_cpu(args.exe),mcp=lambda:mcp(args.exe),
                 grouped_gestures=lambda:grouped_gestures(args.exe),webview=lambda:webview(args.exe),
                 dynamics_regression=lambda:dynamics_regression(args.exe))
    prior = ROOT/'.runtime/builtin-A-accepted.json'
    stage_a = json.loads(prior.read_text(encoding='utf8')) if prior.exists() else {}
    aggregate = dict(stages=dict(A='passed',B='in_progress',C='pending'),stageA=stage_a,
                     commitsA=['b01659a','a48df22','1b82cb1'],passed=False)
    phase = dict(stage='B',passed=False,executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                 dspFixtureSha256=hashlib.sha256(FIXTURE.read_bytes()).hexdigest(),acceptance={},
                 baseCommit=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip())
    def publish(_=None):
        aggregate['stageB'] = phase
        args.report.write_text(json.dumps(aggregate,ensure_ascii=False,indent=2),encoding='utf8')
    for name in args.only.split(',') if args.only else cases:
        print('START B',name,flush=True)
        started = time.monotonic()
        try:
            phase['acceptance'][name] = dict(passed=True,metrics=cases[name]())
        except Exception:
            phase['acceptance'][name] = dict(passed=False,error=traceback.format_exc())
        phase['acceptance'][name]['seconds'] = round(time.monotonic()-started,3)
        publish()
        print('DONE B',name,phase['acceptance'][name]['passed'],flush=True)
    phase['acceptancePassed'] = set(phase['acceptance'])==set(cases) and all(row['passed'] for row in phase['acceptance'].values())
    if args.regressions and phase['acceptancePassed']:
        regressions(phase,stage='B',publish_report=publish)
    phase['passed'] = phase['acceptancePassed'] and phase.get('regressionsPassed',False)
    if not args.only:
        aggregate['stages']['B'] = 'passed' if phase['passed'] else 'failed' if args.regressions or not phase['acceptancePassed'] else 'regressions_pending'
    aggregate['unverified'] = ['Stage C','Physical devices, manual visual/listening review','Surround-channel EBU and original programme test files']
    publish()
    return 0 if (phase['passed'] if args.regressions else all(row['passed'] for row in phase['acceptance'].values())) else 1


if __name__=='__main__':
    raise SystemExit(main())

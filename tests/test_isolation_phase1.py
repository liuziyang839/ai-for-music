"""Repeatable production isolation verification. All hosts use private hosted devices.

No physical audio hardware or desktop automation. Individual groups can be rerun
while debugging; a final --only all produces the complete functional report.
"""
from __future__ import annotations
import argparse
import asyncio
import os
import site
import hashlib
import ctypes
import json
import math
from pathlib import Path
import struct
import shutil
import subprocess
import sys
import time
import traceback
import wave

from integration import wait_for_job
from test_v3 import ROOT, native_host, wait_until, pcm, rms
from test_stems import float_wav

REPORT = ROOT / '.runtime/isolation-phase1-verification.json'
SERUM = Path(r'C:\Program Files\Common Files\VST3\Serum.vst3')
PROQ = Path(r'C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3')


def publish(data):
    temporary=REPORT.with_suffix('.tmp')
    temporary.write_text(json.dumps(data,indent=2,ensure_ascii=False),encoding='utf-8')
    temporary.replace(REPORT)


def source_file(path, seconds=12):
    second=b''.join(struct.pack('<hh', round(.1*32767*math.sin(i*2*math.pi*220/48000)),
                                round(.08*32767*math.sin(i*2*math.pi*330/48000))) for i in range(48000))
    with wave.open(str(path),'wb') as w:
        w.setparams((2,2,48000,0,'NONE','not compressed'));w.writeframes(second*seconds)


def scan(host,path, name=None):
    wait_for_job(host.client,host.edit('plugins.scan',{'path':str(path.resolve())})['jobId'])
    catalog=host.read('plugins.list')
    candidates=[p for p in catalog if (name is None or name.lower() in p['name'].lower())]
    assert candidates, (str(path),catalog)
    return candidates[0]


def plugin(host,instance):
    state=host.read()
    for track in [state['master'],*state['tracks']]:
        for p in track['plugins']:
            if p['id']==instance:return p
    raise AssertionError('Plugin disappeared: '+instance)


def parameters(host,instance):
    return host.read('plugin.parameters',{'instanceId':instance})


def parameter(host,instance,name,value=None):
    found=next(p for p in parameters(host,instance) if p['name'].lower()==name.lower())
    if value is not None:
        host.edit('plugin.parameter_set',{'instanceId':instance,'parameterId':found['id'],'normalized':value})
        return next(p for p in parameters(host,instance) if p['id']==found['id'])
    return found


def isolation(host,instance):
    return host.read('plugin.isolation.status',{'instanceId':instance})


def mode(host,instance,value):
    result=host.edit('plugin.isolation.set',{'instanceId':instance,'mode':value})
    wait_until(lambda:isolation(host,instance).get('mode')==value,'Mode did not persist',timeout=30)
    if value=='per_instance':
        wait_until(lambda:isolation(host,instance).get('status')=='running','Remote did not start',timeout=30)
    return result


def render(host,beats=8):
    result=wait_for_job(host.client,host.edit('render.start',{'startBeat':0,'endBeat':beats,'format':'wav','bitDepth':32,'sampleRate':48000})['jobId'])
    return float_wav(result['path'])


def stem(host,track):
    result=wait_for_job(host.client,host.edit('render.stems',{'mode':'tracks','trackIds':[track],
        'startBeat':0,'endBeat':8,'bitDepth':32,'sampleRate':48000,'includeMix':False})['jobId'])
    target=next(f for f in result['files'] if f['trackId']==track)
    return float_wav(target['path'])


def compare(a,b):
    assert a[0]==b[0] and len(a[1])==len(b[1]), (a[0],b[0],len(a[1]),len(b[1]))
    different=sum(x!=y for x,y in zip(a[1],b[1]))
    maximum=max((abs(x-y) for x,y in zip(a[1],b[1])),default=0)
    return dict(samples=len(a[1]),differentSamples=different,maxDelta=maximum)


def add_effect(host,description,mode_name='in_process'):
    track=host.edit('track.add',{'name':'Isolated effect','kind':'audio'})['trackId']
    file=host.workspace/'isolation-source.wav';source_file(file)
    host.edit('audio.import',{'trackId':track,'path':str(file),'startBeat':0})
    result=host.edit('plugin.load',{'trackId':track,'pluginId':description['id'],'isolationMode':mode_name})
    instance=result['instanceId']
    wait_until(lambda:plugin(host,instance).get('ready'), 'Effect not ready',timeout=30)
    return track,instance


def basic(exe,fixture):
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test')
        track,instance=add_effect(host,desc)
        before=parameters(host,instance)
        gain=parameter(host,instance,'Gain',.73)
        host.edit('automation.set',{'trackId':track,'param':instance+':'+gain['id'],
                                  'points':[{'beat':0,'value':.73},{'beat':8,'value':.47}]})
        curves=host.track(track)['automation']
        native=render(host)
        mode(host,instance,'per_instance')
        assert [p['id'] for p in parameters(host,instance)]==[p['id'] for p in before]
        assert host.track(track)['automation']==curves
        isolated=render(host)
        equality=compare(native,isolated);assert equality['differentSamples']==0,equality
        latency_checks=[]
        for choice,samples in [(1,64),(2,256)]:
            mode(host,instance,'in_process')
            parameter(host,instance,'Latency',choice/2)
            host.edit('transport.play')
            wait_until(lambda:isolation(host,instance).get('latencySamples')==samples,'Native latency did not update')
            host.edit('transport.stop')
            native=render(host)
            mode(host,instance,'per_instance')
            wait_until(lambda:isolation(host,instance).get('latencySamples')==samples,'Remote latency did not update')
            exact=compare(native,render(host));assert exact['differentSamples']==0,(samples,exact)
            latency_checks.append(dict(samples=samples,waveEquality=exact))
        host.edit('project.save')
        manifest=host.read()['projectPath']
        host.edit('project.open',{'path':manifest})
        wait_until(lambda:isolation(host,instance).get('status')=='running','Saved isolation did not reopen',timeout=30)
        assert host.track(track)['automation']==curves
        reopened=compare(native,render(host));assert reopened['differentSamples']==0,reopened
        # Mode is a project transaction; undo/redo must update actual backend too.
        mode(host,instance,'in_process')
        host.edit('edit.undo')
        wait_until(lambda:isolation(host,instance).get('mode')=='per_instance','Mode undo failed',timeout=30)
        host.edit('edit.redo')
        wait_until(lambda:isolation(host,instance).get('mode')=='in_process','Mode redo failed',timeout=30)
        assert host.track(track)['automation']==curves
        mode(host,instance,'per_instance');host.edit('project.save')
        legacy_result=legacy_compatibility(host,fixture,instance,native)
        return dict(legacyHost=legacy_result,workspace=str(host.workspace),waveEquality=equality,reopenedEquality=reopened,
                    nativeParameterIdsPreserved=True,automationPreserved=True,modePersistence=True,undoRedo=True,latencyChanges=latency_checks)


def legacy_compatibility(host,fixture,instance,reference):
    old=ROOT/'build/isolation-phase1-gate-c7331ae9.exe'
    assert old.exists(),'Measured pre-product host must be preserved for legacy check'
    manifest=Path(host.read()['projectPath'])
    with native_host(old,inputs=True) as legacy:
        scan(legacy,fixture,'AFM Crash Test')
        target=legacy.workspace/'LegacyProject'
        shutil.copytree(manifest.parent,target,ignore=shutil.ignore_patterns('.autosave','Exports'))
        assert 'AFM_ISOLATION_MODE' in (target/'session.tracktionedit').read_text(encoding='utf-8-sig')
        legacy.edit('project.open',{'path':str(target/manifest.name)})
        wait_until(lambda:plugin(legacy,instance).get('ready'),'Legacy native load failed',timeout=20)
        result=compare(reference,render(legacy));assert result['differentSamples']==0,result
        return dict(preIsolationExecutableSha256=hashlib.sha256(old.read_bytes()).hexdigest(),
                    ignoredIsolationSetting=True,waveEquality=result,workspace=str(legacy.workspace))


def automation_repeat(exe, fixture):
    with native_host(exe, inputs=True) as host:
        description = scan(host, fixture, 'AFM Crash Test')
        track, instance = add_effect(host, description)
        gain = parameter(host, instance, 'Gain', .73)
        host.edit('automation.set', {
            'trackId': track, 'param': instance + ':' + gain['id'],
            'points': [{'beat': 0, 'value': .73}, {'beat': 8, 'value': .47}],
        })
        latencies = []
        for choice, samples in [(0, 0), (1, 64), (2, 256)]:
            mode(host, instance, 'in_process')
            parameter(host, instance, 'Latency', choice / 2)
            host.edit('transport.play')
            wait_until(lambda: isolation(host, instance).get('latencySamples') == samples,
                       'Native latency did not update')
            host.edit('transport.stop')
            reference = None
            comparisons = []
            for hosting in ['in_process', 'per_instance']:
                mode(host, instance, hosting)
                for repetition in range(10):
                    # Each export starts from a stopped value away from beat 0.
                    # This exercises native restoration plus the first curve
                    # block, including pending native listener notifications.
                    host.edit('transport.seek', {'beat': 2 + repetition / 10})
                    start = host.metrics().get('frames', 0)
                    host.edit('transport.play')
                    wait_until(lambda: host.metrics().get('frames', 0) >= start + 1920,
                               'Automation warmup did not process four hosted blocks')
                    host.edit('transport.stop')
                    audio = render(host)
                    if reference is None:
                        reference = audio
                    equality = compare(reference, audio)
                    assert equality['differentSamples'] == 0, (samples, hosting, repetition + 1, equality)
                    comparisons.append(dict(mode=hosting, repetition=repetition + 1, **equality))
                print('AUTOMATION REPEAT PASSED', samples, hosting, 10, flush=True)
            latencies.append(dict(latencySamples=samples, comparisons=comparisons))
        return dict(workspace=str(host.workspace),rendersPerModePerLatency=10,latencies=latencies)


def process_memory(pid):
    class Counters(ctypes.Structure):
        _fields_=[('cb',ctypes.c_uint32),('pageFaults',ctypes.c_uint32),
                  *[(name,ctypes.c_size_t) for name in ('peakWorkingSet','workingSet','peakPaged','paged',
                     'peakNonPaged','nonPaged','pagefile','peakPagefile','privateBytes')]]
    kernel=ctypes.windll.kernel32
    kernel.OpenProcess.argtypes=[ctypes.c_uint32,ctypes.c_int,ctypes.c_uint32]
    kernel.OpenProcess.restype=ctypes.c_void_p;kernel.CloseHandle.argtypes=[ctypes.c_void_p]
    get=ctypes.windll.psapi.GetProcessMemoryInfo
    get.argtypes=[ctypes.c_void_p,ctypes.POINTER(Counters),ctypes.c_uint32]
    handle=kernel.OpenProcess(0x410,0,pid);assert handle,('Cannot inspect test child',pid)
    try:
        data=Counters();data.cb=ctypes.sizeof(data);assert get(handle,ctypes.byref(data),data.cb)
        return dict(workingSet=data.workingSet,privateBytes=data.privateBytes)
    finally:kernel.CloseHandle(handle)


def recording_metrics(host,timeout=1):
    # Win32 ReplaceFile can briefly deny reads or hide the target. Bridge.metrics
    # returns {} for those I/O failures; that is not an observed zero frame count.
    # Wait only for a readable snapshot, never for its counter to reach a target.
    return wait_until(host.metrics,'Recording metrics unavailable',timeout=timeout)


def faults(exe,fixture,progress=None,only=None):
    results=[]
    for index,label in [(1,'access_violation'),(2,'infinite_loop'),(3,'slow'),(4,'memory_growth'),(5,'corrupt_state')]:
        if only is not None and label not in only:
            continue
        with native_host(exe,inputs=True) as host:
            desc=scan(host,fixture,'AFM Crash Test')
            track,instance=add_effect(host,desc,'per_instance')
            parameter(host,instance,'Gain',.67)
            host.edit('project.save')  # establish coherent pre-fault cache
            cached=parameter(host,instance,'Gain')['normalized']
            reference=host.edit('track.add',{'name':'Unaffected source','kind':'audio'})['trackId']
            host.edit('audio.import',{'trackId':reference,'path':str(host.workspace/'isolation-source.wav'),'startBeat':0})
            clean_stem=stem(host,reference)
            other=host.edit('track.add',{'name':'Continuous recording','kind':'audio'})['trackId']
            host.edit('track.arm',{'trackId':other,'enabled':True})
            parameter(host,instance,'Fault',index/5)
            record_start=recording_metrics(host)['frames']
            host.edit('transport.record')
            wait_until(lambda:host.metrics().get('frames',0)>=record_start+48000,'Recording did not run before fault injection')
            start=recording_metrics(host)['frames']
            memory_before=process_memory(isolation(host,instance)['pid']) if index==4 else None
            parameter(host,instance,'Trigger',1)
            time.sleep(.35)
            if index in (1,2,3):
                wait_until(lambda:isolation(host,instance).get('crashCount',0)>0,'Fault was not detected',timeout=15)
            time.sleep(1.2)
            assert host.read()['recording'],label
            end=recording_metrics(host)['frames']
            assert end>start+48000,(label,start,end)
            memory_after=process_memory(isolation(host,instance)['pid']) if index==4 else None
            if index==4:
                assert memory_after['privateBytes']-memory_before['privateBytes']>48*1024*1024,(memory_before,memory_after)
            host.edit('transport.stop')
            if index==5:
                host.edit('project.save')  # state-corruption exception is exercised at safe stopped boundary
            clips=host.track(other)['clips'];assert clips,(label,'Recording file missing')
            rate,channels=pcm(clips[0]['file'])
            signal=channels[0][rate//10:-rate//10]
            assert len(signal)>rate*.15 and rms(signal)>.05,(label,len(signal))
            jump=max(abs(y-x) for x,y in zip(signal,signal[1:]));assert jump<.004,(label,jump)
            fault_status=isolation(host,instance)
            if index in (1,2,3,5):
                expected='process_exited' if index==1 else 'native_state_rejected' if index==5 else 'deadline_exceeded'
                wait_until(lambda:isolation(host,instance).get('lastCrash',{}).get('reason')==expected,
                           'Incorrect fault classification '+label,timeout=10)
                fault_status=isolation(host,instance)
            protected=compare(clean_stem,stem(host,reference))
            assert protected['differentSamples']==0,(label,protected)
            old_undo=host.read()['undo']
            host.edit('plugin.isolation.reload',{'instanceId':instance})
            wait_until(lambda:isolation(host,instance).get('status')=='running','Reload failed '+label,timeout=30)
            assert host.read()['undo']==old_undo,(label,'Reload changed undo')
            restored=parameter(host,instance,'Gain')['normalized']
            assert abs(restored-cached)<1e-6,(label,cached,restored)
            assert host.read()['projectPath']
            results.append(dict(fault=label,hostSurvived=True,recordedFrames=len(channels[0]),maxAdjacentDelta=jump,
                                frameStart=start,frameEnd=end,observedFrameIncrease=end-start,
                                recoveredGain=restored,memoryBefore=memory_before,memoryAfter=memory_after,unaffectedStem=protected,stateCaptureDeferredUntilStop=index==5,status=fault_status,workspace=str(host.workspace)))
            if progress:progress(results)
            print('FAULT PASSED',label,flush=True)
    return results


def late_block(exe,fixture):
    """One live block that misses its deadline (a page fault in a sampler) is skipped, not treated as a hang:
    the same child keeps running, nothing is quarantined, and processing continues. A plugin that is always
    too slow is still classified deadline_exceeded by the 'slow' fault case."""
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test')
        track,instance=add_effect(host,desc,'per_instance')
        warm(host)
        before=isolation(host,instance)
        host.edit('transport.play')
        wait_until(lambda:host.read()['positionBeats']>.5,'Playback did not start',timeout=10)
        parameter(host,instance,'Single Stall',1)
        wait_until(lambda:isolation(host,instance)['audioDiagnostics']['lateBlocks']>=1,'Late block was not observed',timeout=10)
        trips=isolation(host,instance)['group']['roundTrips']
        wait_until(lambda:isolation(host,instance)['group']['roundTrips']>trips+50,'Processing did not continue after a late block',timeout=10)
        after=isolation(host,instance)
        host.edit('transport.stop')
        assert after['status']=='running' and after['crashCount']==0,(after['status'],after['crashCount'],after.get('lastFault'))
        assert after['pid']==before['pid'] and after['generation']==before['generation'],(before['pid'],after['pid'])
        assert after['group']['timeouts']==0,after['group']
        return dict(lateBlocks=after['audioDiagnostics']['lateBlocks'],lateDebtMs=after['audioDiagnostics']['lateDebtMs'],
                    sameProcess=True,crashCount=0)


def warm(host):
    host.edit('transport.seek',{'beat':0})
    start=host.metrics().get('frames',0)
    host.edit('transport.play')
    wait_until(lambda:host.metrics().get('frames',0)>=start+512*256,
               'Did not process phase0-equivalent warmup samples',timeout=10)
    host.edit('transport.stop')
    host.edit('transport.seek',{'beat':0})


def auto_reload_cap(exe,fixture):
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test')
        track,instance=add_effect(host,desc,'per_instance')
        host.edit('project.save');host.edit('transport.play')
        observations=[]
        for count in range(1,4):
            parameter(host,instance,'Fault',.2);parameter(host,instance,'Trigger',1)
            wait_until(lambda:isolation(host,instance).get('crashCount',0)>=count,'Crash count missing',timeout=15)
            if count<3:
                wait_until(lambda:isolation(host,instance).get('status')=='running','Automatic reload did not run',timeout=30)
            observations.append(isolation(host,instance))
        status=isolation(host,instance)
        assert status['autoReloadBlocked'] and status['status']!='running',status
        generation=status['generation'];time.sleep(.7)
        assert isolation(host,instance)['generation']==generation,'Unbounded automatic recovery'
        old=host.read()['undo'];host.edit('plugin.isolation.reload',{'instanceId':instance})
        wait_until(lambda:isolation(host,instance).get('status')=='running','Manual reload incorrectly blocked',timeout=30)
        assert host.read()['undo']==old
        host.edit('transport.stop')
        return dict(observations=observations,cap=3,manualReloadAfterCap=True,workspace=str(host.workspace))


def controller_and_clock(exe,fixture):
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test')
        track=host.edit('track.add',{'name':'MIDI and clock probe','kind':'instrument','instrument':False})['trackId']
        instance=host.edit('plugin.load',{'trackId':track,'pluginId':desc['id'],'isolationMode':'per_instance'})['instanceId']
        wait_until(lambda:isolation(host,instance).get('status')=='running','Probe not ready',timeout=30)
        parameter(host,instance,'Controller Test',1)
        wait_until(lambda:abs(parameter(host,instance,'Gain')['normalized']-.37)<1e-6,
                   'Child-origin callback did not reach native host',timeout=8)
        parameter(host,instance,'Probe',1)
        host.edit('tempo.replace',{'points':[{'beat':0,'bpm':150,'transition':'step'}]})
        host.edit('timesig.set',{'beat':0,'numerator':6,'denominator':8})
        host.edit('midi.add',{'trackId':track,'startBeat':0,'lengthBeats':8,'notes':[
            {'pitch':57,'startBeat':2.1375,'lengthBeats':.5,'velocity':95}]})
        host.edit('transport.seek',{'beat':0});host.edit('transport.play')
        latest={}
        def valid_probe():
            nonlocal latest
            status=isolation(host,instance)
            latest={p['name']:p['child'] for p in status.get('audioDiagnostics',{}).get('nativeValues',[])}
            if latest.get('Observed MIDI',0)*10000<1.5:return False
            if abs(latest.get('Observed BPM',0)*300-150)>1e-3:return False
            if abs(latest.get('Observed Signature',0)*4096-392)>1e-3:return False
            if abs(latest.get('Observed Note',0)*127-57)>1e-3:return False
            samples=latest.get('Observed Samples',0)*1e8
            ppq=latest.get('Observed PPQ',0)*1024
            return samples>0 and abs(ppq-samples*150/(60*48000))<1e-3
        wait_until(valid_probe,'Plugin did not observe correct MIDI/tempo/signature/PPQ: '+str(latest),timeout=8)
        absolute=latest['Observed Note Sample']*1e8
        assert min(abs(absolute-x) for x in (41040,50640))<8,(absolute,latest)
        offset=latest['Observed Note Offset']*32768
        assert 0<=offset<480 and abs(offset-round(offset))<1e-4,latest
        before_save_frames=host.metrics().get('frames',0)
        host.edit('project.save')
        assert host.read()['playing'], 'Checkpoint stopped the transport'
        assert parameter(host,instance,'Probe')['normalized']==1, 'Checkpoint restored state into the live processor'
        wait_until(lambda:host.metrics().get('frames',0)>before_save_frames+4800,
                   'Graph did not keep processing during checkpoint validation')
        parameter(host,instance,'Probe',0);host.edit('transport.stop')
        return dict(observed=latest,noteAbsoluteSample=absolute,noteBlockOffset=offset,
                    bidirectionalGain=.37,liveCheckpointDidNotRestoreProcessor=True,workspace=str(host.workspace))


async def mcp_commands(endpoint,instance):
    site.addsitedir(str(ROOT/'.tools/python'))
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client
    env=dict(os.environ,PYTHONPATH=str(ROOT/'.tools/python'),AI_FOR_MUSIC_ENDPOINT=str(endpoint))
    config=StdioServerParameters(command=sys.executable,args=[str(ROOT/'ai/mcp_server.py')],env=env)
    async with stdio_client(config) as (read,write):
        async with ClientSession(read,write) as session:
            await session.initialize()
            available={t.name for t in (await session.list_tools()).tools}
            assert {'read_plugin_isolation','set_plugin_isolation','reload_plugin'}<=available
            observations=[]
            for name,args in [('read_plugin_isolation',{'instance_id':instance}),
                              ('set_plugin_isolation',{'instance_id':instance,'mode':'in_process'}),
                              ('set_plugin_isolation',{'instance_id':instance,'mode':'per_instance'}),
                              ('reload_plugin',{'instance_id':instance})]:
                response=await session.call_tool(name,args)
                assert not response.isError,(name,response)
                observations.append(dict(tool=name,result=json.loads(response.content[0].text)))
            return observations


def mcp_verification(exe,fixture):
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test');track,instance=add_effect(host,desc,'per_instance')
        calls=asyncio.run(mcp_commands(host.workspace/'.runtime/session.json',instance))
        assert isolation(host,instance)['status']=='running'
        return dict(calls=calls,workspace=str(host.workspace))


def repeated_reload(exe,fixture):
    k=ctypes.windll.kernel32
    k.OpenProcess.argtypes=[ctypes.c_uint32,ctypes.c_int,ctypes.c_uint32];k.OpenProcess.restype=ctypes.c_void_p
    k.GetProcessHandleCount.argtypes=[ctypes.c_void_p,ctypes.POINTER(ctypes.c_uint32)]
    k.CloseHandle.argtypes=[ctypes.c_void_p]
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test');track,instance=add_effect(host,desc)
        pid=isolation(host,instance)['pid'];handle=k.OpenProcess(0x1000,0,pid);assert handle
        try:
            mode(host,instance,'per_instance');host.edit('project.save')
            def handles():
                value=ctypes.c_uint32();assert k.GetProcessHandleCount(handle,ctypes.byref(value));return value.value
            counts=[handles()];generations=[]
            for index in range(6):
                host.edit('plugin.isolation.reload',{'instanceId':instance})
                wait_until(lambda:isolation(host,instance).get('status')=='running','Repeated reload failed',timeout=30)
                time.sleep(.05);counts.append(handles());generations.append(isolation(host,instance)['generation'])
            assert len(set(generations))==6,generations
            assert counts[-1]-counts[0]<=12,('Retired mapping/handle leak',counts)
            return dict(parentHandleCounts=counts,generations=generations,boundedRetirement=True,workspace=str(host.workspace))
        finally:k.CloseHandle(handle)


def mode_cycles(exe,fixture):
    with native_host(exe,inputs=True) as host:
        desc=scan(host,fixture,'AFM Crash Test');track,instance=add_effect(host,desc)
        gain=parameter(host,instance,'Gain',.63)
        host.edit('automation.set',{'trackId':track,'param':instance+':'+gain['id'],
            'points':[{'beat':0,'value':.63},{'beat':8,'value':.41}]})
        curves=host.track(track)['automation'];reference=render(host)
        ids=[p['id'] for p in parameters(host,instance)]
        for index in range(12):
            mode(host,instance,'per_instance')
            if index%3==0:
                host.edit('edit.undo')
                assert isolation(host,instance)['mode']=='in_process'
                host.edit('edit.redo')
                assert isolation(host,instance)['mode']=='per_instance'
            mode(host,instance,'in_process')
            assert [p['id'] for p in parameters(host,instance)]==ids
            assert host.track(track)['automation']==curves
        exact=compare(reference,render(host));assert exact['differentSamples']==0,exact
        return dict(cycles=12,undoRedoCycles=4,parameterIdsPreserved=True,automationPreserved=True,
                    finalWaveEquality=exact,workspace=str(host.workspace))


def real_wave_equality(exe):
    result=[]
    for file,name,instrument in [(PROQ,'Pro-Q 3',False),(SERUM,'Serum',True)]:
        assert file.exists(),str(file)
        with native_host(exe,inputs=True) as host:
            desc=scan(host,file,name)
            if instrument:
                loaded=host.edit('plugin.load',{'pluginId':desc['id'],'newTrack':True})
                track,instance=loaded['trackId'],loaded['instanceId']
                wait_until(lambda:plugin(host,instance).get('ready'),'Instrument not ready',timeout=30)
                changes=[]
                for param in parameters(host,instance):
                    if 'randphase' in param['name'].lower() or param['name']=='Noise Level':
                        host.edit('plugin.parameter_set',{'instanceId':instance,'parameterId':param['id'],'normalized':0})
                        changes.append(param['name'])
                assert changes,'Serum random-phase controls missing'
                parameter(host,instance,'A Phase',.31)
                host.edit('midi.add',{'trackId':track,'startBeat':8,'lengthBeats':4,'midiChannel':2,
                                     'notes':[{'pitch':57,'startBeat':0,'lengthBeats':3.9,'velocity':95}]})
            else:
                track,instance=add_effect(host,desc)
                for param in parameters(host,instance):
                    if param['name']=='Band 1 Used':
                        host.edit('plugin.parameter_set',{'instanceId':instance,'parameterId':param['id'],'normalized':1})
                    if param['name']=='Band 1 Gain':
                        host.edit('plugin.parameter_set',{'instanceId':instance,'parameterId':param['id'],'normalized':.65})
                parameter(host,instance,'Output Level',.44)
            warm(host)
            native=render(host,16 if instrument else 8)
            assert rms(native[1])>.001,(name,'No sound')
            before_ids=[p['id'] for p in parameters(host,instance)]
            mode(host,instance,'per_instance');warm(host)
            assert [p['id'] for p in parameters(host,instance)]==before_ids
            equality=compare(native,render(host,16 if instrument else 8));assert equality['differentSamples']==0,(name,equality)
            host.edit('project.save');manifest=host.read()['projectPath']
            host.edit('project.open',{'path':manifest})
            wait_until(lambda:isolation(host,instance).get('status')=='running','Real plugin reopen failed',timeout=30)
            warm(host)
            reopened=compare(native,render(host,16 if instrument else 8));assert reopened['differentSamples']==0,(name,reopened)
            result.append(dict(plugin=name,version=desc['version'],waveEquality=equality,reopenedEquality=reopened,
                               parameterIdsPreserved=True,workspace=str(host.workspace)))
    return result


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--fixture',type=Path)
    parser.add_argument('--only',choices=['basic','automation-repeat','faults','late-block','plugins','clock','reload','mcp','cycles','all'],default='all')
    args=parser.parse_args()
    if args.fixture is None:
        args.fixture=next((ROOT/'build/AFMCrashTest_artefacts').glob('**/AFM Crash Test.vst3'))
    report=dict(schemaVersion=1,executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                fixture=str(args.fixture),groups={},failures=[],complete=False)
    try:
        groups=['basic','automation-repeat','cycles','clock','reload','faults','late-block','plugins','mcp'] if args.only=='all' else [args.only]
        for group in groups:
            print('START',group,flush=True)
            if group=='basic':report['groups'][group]=basic(args.exe,args.fixture)
            elif group=='automation-repeat':report['groups'][group]=automation_repeat(args.exe,args.fixture)
            elif group=='faults':
                def fault_progress(cases):
                    report['groups'][group]=dict(cases=list(cases),automaticReload=None)
                    publish(report)
                cases=faults(args.exe,args.fixture,fault_progress)
                report['groups'][group]=dict(cases=cases,automaticReload=auto_reload_cap(args.exe,args.fixture))
            elif group=='late-block':report['groups'][group]=late_block(args.exe,args.fixture)
            elif group=='clock':report['groups'][group]=controller_and_clock(args.exe,args.fixture)
            elif group=='cycles':report['groups'][group]=mode_cycles(args.exe,args.fixture)
            elif group=='mcp':report['groups'][group]=mcp_verification(args.exe,args.fixture)
            elif group=='reload':report['groups'][group]=repeated_reload(args.exe,args.fixture)
            elif group=='plugins':report['groups'][group]=real_wave_equality(args.exe)
            publish(report);print('DONE',group,flush=True)
        report['complete']=args.only=='all'
        report['passed']=True
    except Exception as error:
        report['passed']=False
        report['failures'].append(dict(error=str(error),traceback=traceback.format_exc()))
        raise
    finally:
        publish(report)


if __name__=='__main__':main()

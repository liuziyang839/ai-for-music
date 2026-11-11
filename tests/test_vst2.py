"""Native x64 VST2 acceptance. Private hosted devices; never opens audio hardware.

The default run records the mandatory real-plugin gate and stops before migration.
Editors are opened only with --editors, and closed in a finally block. No desktop clicks.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
from pathlib import Path
import traceback

from integration import wait_for_job
from test_v3 import ROOT, native_host, wait_until
from test_isolation_real_plugins import (add_midi, source_file, audio_measurement,
    parameter_values, parameter_continuity, wait_running, saved_state, warm)
from test_isolation_phase1 import parameter, mode, render, compare, auto_reload_cap, faults

VST = Path('C:/Program Files/Steinberg/VstPlugins')
FX = Path('C:/Program Files/VSTPlugins')
CASES = {
    'agml2': VST/'AGML2.dll', 'ott': VST/'OTT_x64.dll',
    'valhalla': FX/'ValhallaRoom_x64.dll', 'serum': VST/'Serum_x64.dll',
    'camel': VST/'CamelCrusher.dll', 'sausage': VST/'Sausage Fattener x64.dll',
    'kontakt': FX/'Native Instruments/Kontakt.dll', 'omnisphere': FX/'Omnisphere.dll',
}


def scan(host, path):
    job = host.edit('plugins.scan', {'path': str(path)})['jobId']
    result = wait_for_job(host.client, job, timeout=110)
    descriptions = [p for p in host.read('plugins.list', {'showAllFormats': True})
                    if Path(p['path']) == path]
    assert descriptions, result
    return descriptions


def real_case(exe, path, record, editors=False):
    record.update(path=str(path), status='not_verified', editor='not tested', crashRecovery='not tested')
    assert path.is_file(), 'Plugin DLL is missing'
    with native_host(exe, inputs=True) as host:
        record['workspace'] = str(host.workspace)
        desc = scan(host, path)[0]
        record['scan'] = desc
        assert desc['format'] == 'VST2' and desc['architecture'] == 64, desc
        loaded = host.edit('plugin.load', {'pluginId': desc['id'], 'newTrack': True})
        instance, track = loaded['instanceId'], loaded['trackId']
        record['isolation'] = wait_running(host, instance)
        record['loaded'] = True
        if desc['instrument']:
            add_midi(host, track)
        else:
            source = host.workspace/'input.wav'
            source_file(source)
            host.edit('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0})
        record['warmup'] = warm(host, instance)
        if editors:
            try:
                host.edit('plugin.editor', {'instanceId': instance, 'open': True})
                wait_until(lambda: host.read('plugin.isolation.status', {'instanceId': instance}).get('editorOpen'),
                           'Original editor did not open', timeout=10)
                record['editor'] = 'opened in child'
            except Exception as error:
                record['editorError'] = str(error)
                record['editorStatus'] = host.read('plugin.isolation.status', {'instanceId': instance})
            finally:
                host.edit('plugin.editor', {'instanceId': instance, 'open': False})
        before = parameter_values(host, instance)
        record['parameterCount'] = len(before)
        record['audioBefore'] = audio_measurement(host)
        host.edit('project.save')
        record['stateBefore'] = saved_state(host, instance)
        manifest = host.read()['projectPath']
        host.edit('project.open', {'path': manifest})
        wait_running(host, instance)
        record['parameters'] = parameter_continuity(before, parameter_values(host, instance))
        record['audioAfter'] = audio_measurement(host)
        host.edit('project.save')
        record['stateAfter'] = saved_state(host, instance)
        record['stateBytesEqual'] = record['stateBefore']['componentStateSha256'] == record['stateAfter']['componentStateSha256']
        record['rmsDeltaDb'] = 20*math.log10(max(record['audioAfter']['rms'], 1e-15)/max(record['audioBefore']['rms'], 1e-15))
        assert record['audioBefore']['audibleSignal'] and record['audioAfter']['audibleSignal'], 'No audible signal from known default patch'
        assert record['stateBytesEqual'] or (record['parameters']['persisted'] and abs(record['rmsDeltaDb']) < .5), 'State continuity failed'
        host.edit('plugin.isolation.reload', {'instanceId': instance})
        wait_running(host, instance)
        record['reload'] = True
        record['status'] = 'not_verified' if record.get('editorError') else 'passed'


def fixture_case(exe, fixture):
    with native_host(exe, inputs=True) as host:
        desc = scan(host, fixture)[0]
        loaded = host.edit('plugin.load', {'pluginId': desc['id'], 'newTrack': True})
        instance, track = loaded['instanceId'], loaded['trackId']
        wait_running(host, instance)
        source = host.workspace/'fixture.wav'; source_file(source)
        host.edit('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0})
        gain = parameter(host, instance, 'Gain', .73)
        host.edit('automation.set', {'trackId': track, 'param': instance+':'+gain['id'],
                  'points': [{'beat': 0, 'value': .73}, {'beat': 8, 'value': .47}]})
        reference = render(host)
        mode(host, instance, 'in_process')
        equality = compare(reference, render(host)); assert equality['differentSamples'] == 0, equality
        mode(host, instance, 'per_instance')
        host.edit('edit.undo'); assert host.read('plugin.isolation.status', {'instanceId': instance})['mode'] == 'in_process'
        host.edit('edit.redo'); wait_running(host, instance)
        preset = host.edit('preset.save', {'kind': 'device', 'name': 'VST2 fixture', 'instanceId': instance})
        host.edit('preset.apply', {'presetId': preset['id'], 'newTrack': True})
        host.edit('project.save')
        return dict(workspace=str(host.workspace), defaultIsolation=True, modeUndoRedo=True,
                    automationWaveEquality=equality, preset=True)


def scan_contract(exe):
    with native_host(exe, inputs=True) as host:
        defaults = host.read('plugins.settings')['paths']
        assert len(defaults) == 4 and all('Program Files (x86)' not in p for p in defaults), defaults
        before = host.read()
        empty = host.edit('plugins.settings_set', {'paths': []})
        assert empty == {'paths': []}
        assert host.read()['revision'] == before['revision'] and host.read()['undo'] == before['undo']
        job = host.edit('plugins.scan_folder')['jobId']
        result = wait_for_job(host.client, job)
        assert result['added'] == 0 and not result['failed'], result
        # Inspect an already installed legacy DLL; never build or execute it.
        legacy = FX/'dblue_TapeStop.dll'
        if legacy.exists():
            job = host.edit('plugins.scan', {'path': str(legacy)})['jobId']
            wait_until(lambda: not host.read('jobs.get', {'jobId': job})['running'], 'Scan did not finish')
            rejected = host.read('jobs.get', {'jobId': job})['result']
            assert rejected.get('unsupported') and rejected.get('error') == '32 位插件不受支持', rejected
        else:
            rejected = {'status': 'installed legacy DLL missing'}
        return dict(defaults=defaults, emptyPathsHonored=True, settingsDoNotEditProject=True,
                    unsupported=rejected, workspace=str(host.workspace))


def serum_preference(exe):
    with native_host(exe, inputs=True) as host:
        scan(host, CASES['serum'])
        scan(host, Path('C:/Program Files/Common Files/VST3/Serum.vst3'))
        entries = [p for p in host.read('plugins.list') if 'serum' in p['name'].lower()]
        return {'passed': len(entries) == 1 and entries[0]['format'] == 'VST3', 'defaultCatalog': entries}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only', default='scan,agml2,ott,valhalla,serum,camel,sausage,kontakt,omnisphere,shell,preference,fixture')
    parser.add_argument('--editors', action='store_true')
    args = parser.parse_args()
    report = {'executableSha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(), 'cases': {},
              'phaseB': 'not started; phase A gate required'}
    output = ROOT/'.runtime/vst2-verification.json'
    for key in args.only.split(','):
        record = report['cases'][key] = {}
        try:
            if key == 'scan':
                record.update(scan_contract(args.exe), status='passed')
            elif key == 'preference':
                record.update(serum_preference(args.exe))
                record['status'] = 'passed' if record['passed'] else 'not implemented; phase B deferred'
            elif key == 'fixture':
                fixture = ROOT/'build/AFMCrashTest_artefacts/Release/VST/AFM Crash Test.dll'
                record.update(fixture_case(args.exe, fixture), status='passed')
                record['crashCap'] = auto_reload_cap(args.exe, fixture)
                record['faults'] = []
                record['faults'] = faults(args.exe, fixture, lambda cases: record.update(faults=list(cases)))
            elif key == 'shell':
                with native_host(args.exe, inputs=True) as host:
                    record['plugins'] = scan(host, FX/'WaveShell1-VST 11.0_x64.dll')
                    record['status'] = 'scan passed; loading/licensing not verified'
            else:
                real_case(args.exe, CASES[key], record, args.editors)
        except Exception as error:
            record.update(status='not_verified', error=str(error), traceback=traceback.format_exc())
        print(key, record['status'], record.get('error', ''), flush=True)
        report['phaseAGatePassed'] = all(report['cases'].get(k, {}).get('status') == 'passed'
                                              for k in ('agml2','ott','valhalla','serum','preference'))
        output.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    return 0 if report['phaseAGatePassed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

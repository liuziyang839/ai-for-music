"""ARA host regression and real Auto-Tune acceptance using private synthetic audio."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback
import uuid
import wave
import xml.etree.ElementTree as ET
import zipfile
from unittest.mock import patch

from test_v3 import ROOT, native_host, wait_until, stable
from test_isolation_phase1 import scan, parameter
from test_pitch_engines import np, synth_vowel, pitch_frequency
from test_pdc import offline, capture_blocks, metrics
from test_stems import float_wav
from integration import wait_for_job
from acceptance_results import summarize_results
from probe_ara_factory import installed_candidates

EXE = ROOT/'app/AIForMusic.exe'
FIXTURE = ROOT/'build/AFMAraTest_artefacts/Release/VST3/AFM ARA Test.vst3'
OWNED: list[Path] = []
REAL_PATHS: list[Path] = []


class GateError(AssertionError):
    def __init__(self, message, measurements):
        super().__init__(message)
        self.measurements = measurements


def gate(condition, message, measurements):
    if not condition:
        raise GateError(message, measurements)


@contextmanager
def host(inputs=False, midi_script=None):
    dumps = ROOT/'.runtime'/('ara-crashes-'+uuid.uuid4().hex[:10])
    dumps.mkdir()
    OWNED.append(dumps)
    with native_host(EXE, inputs=inputs, midi_script=midi_script,
                     audio_config={} if inputs else None, crash_dump_dir=dumps) as h:
        OWNED.append(h.workspace)
        try:
            yield h
        except Exception:
            # Give the existing native stack/dump writer time to finish before teardown.
            if h.process.poll() is None:
                time.sleep(2)
            raise


def add_audio(h, name='ARA vocal', start=2, detune_cents=0):
    track = h.edit('track.add', {'kind': 'audio', 'name': name})['trackId']
    h.edit('track.gain', {'trackId': track, 'db': 0})
    path = h.workspace/(name+'.wav')
    voice = synth_vowel(48000, 110*2**(detune_cents/1200), 'a', seconds=4)*.05
    # The upstream reference renderer requires matching source/output channels.
    with wave.open(str(path), 'wb') as writer:
        writer.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
        writer.writeframes((np.column_stack([voice, voice*.7])*32767).astype('<i2').tobytes())
    h.edit('audio.import', {'trackId': track, 'path': str(path), 'startBeat': start})
    return track, h.track(track)['clips'][0]['id'], path


def status(h, clip):
    return h.read('ara.get', {'clipId': clip})


def enable_reference(h, clip):
    description = scan(h, FIXTURE)
    gate(description.get('ara') is True, 'ARA positive detection control', description)
    enabled = h.edit('ara.enable', {'clipId': clip, 'pluginId': description['id']})
    gate(enabled['enabled'] and enabled['ready'] and enabled['diagnostics']['bound'], 'Reference binding', enabled)
    return description, enabled


def sdk_provenance():
    manifest = json.loads((ROOT/'third_party/ara/manifest.json').read_text(encoding='utf8'))
    measured = {'version': manifest['version'], 'parts': {}}
    for name, part in manifest['parts'].items():
        archive = ROOT/'.deps/ara-archives'/f"{name}-{part['commit']}.zip"
        root = ROOT/'.deps/ara_sdk'/('' if name == 'ARA_SDK' else name)
        actual = dict(bytes=archive.stat().st_size, sha256=hashlib.sha256(archive.read_bytes()).hexdigest(),
                      headerSha256=hashlib.sha256((root/part['verifyFile']).read_bytes()).hexdigest())
        measured['parts'][name] = actual
        gate(actual['bytes'] == part['archiveBytes'] and actual['sha256'] == part['archiveSha256']
             and actual['headerSha256'] == part['verifySha256'], 'Pinned official SDK provenance', measured)
    return measured


def ordinary_and_rejections():
    with host() as h:
        track, clip, source = add_audio(h)
        before = np.asarray(offline(h, end=12))
        initial = h.read()
        untouched = status(h, clip)
        catalog = h.read('ara.plugins')
        gate(not untouched['enabled'] and not untouched['ready'] and catalog['inProcess'], 'Explicit opt-in', untouched)
        gate(h.read()['revision'] == initial['revision'], 'ARA reads preserve command revision', initial)
        responses = []
        for method, params in [('ara.enable', {'clipId': clip, 'pluginId': 'missing'}),
                               ('ara.editor', {'clipId': clip, 'visible': 'yes'}),
                               ('ara.unknown', {'clipId': clip})]:
            snapshot = h.read()
            result = h.client.request(method, params, expected_revision=snapshot['revision'])
            after = h.read()
            responses.append(result)
            gate(not result['ok'] and snapshot['revision'] == after['revision']
                 and stable(snapshot['tracks']) == stable(after['tracks'])
                 and snapshot['undo'] == after['undo'] and snapshot['redo'] == after['redo'],
                 'Atomic ARA rejection', {'response': result, 'before': snapshot, 'after': after})
        h.edit('ara.disable', {'clipId': clip})
        after = np.asarray(offline(h, end=12))
        gate(np.array_equal(before, after), 'Ordinary audio remains sample-exact', {'maximumSampleError': float(np.max(abs(after-before)))})
        return {'ordinarySampleExact': True, 'frames': before.shape[1], 'invalidResponses': responses,
                'sourceSha256': hashlib.sha256(source.read_bytes()).hexdigest(), 'workspace': str(h.workspace)}


def reference_audio():
    with host(inputs=True) as h:
        track, clip, source = add_audio(h)
        original_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        baseline = np.asarray(offline(h, end=12))
        description, enabled = enable_reference(h, clip)
        source_asset = Path(enabled['sourcePath'])
        asset_hash = hashlib.sha256(source_asset.read_bytes()).hexdigest()
        first = metrics(h)['frames'] + 480
        h.edit('transport.seek', {'beat': 0})
        h.edit('transport.play')
        wait_until(lambda: metrics(h)['frames'] > first+48000*3, 'ARA hosted playback', timeout=12)
        h.edit('transport.stop')
        blocks = capture_blocks(h, first)
        live = np.asarray([row[4:] for row in blocks], dtype=float)
        ready = status(h, clip)
        output = np.asarray(offline(h, end=12))
        maximum_error = float(np.max(abs(output-baseline*.5)))
        measured = {'plugin': description, 'enabled': enabled, 'status': ready,
            'baselinePeak': float(np.max(abs(baseline))), 'processedPeak': float(np.max(abs(output))),
            'livePeak': float(np.max(abs(live))), 'maximumGainReferenceError': maximum_error,
            'liveFinite': bool(np.all(np.isfinite(live))), 'metrics': metrics(h), 'workspace': str(h.workspace)}
        gate(measured['baselinePeak'] > .001 and measured['processedPeak'] > .0005
             and measured['livePeak'] > .0005 and maximum_error < 1e-6 and measured['liveFinite'],
             'Actual processed playback and offline audio', measured)
        gate(ready['diagnostics']['sourceReadCalls'] > 0 and ready['diagnostics']['sourceReadFrames'] > 0
             and ready['diagnostics']['sourceReadFailures'] == 0, 'Actual plugin source reads', measured)
        gate(ready['isolation']['mode'] == 'in_process' and ready['isolation']['pid'] == h.process.pid,
             'ARA main-process hosting', measured)
        # This reference publishes no analysis. Reads and an idle analyser alone cannot pass the real gate.
        gate(not ready['diagnostics']['analysisReportedComplete'], 'Analysis completion requires a plugin report', measured)
        response = h.client.request('plugin.isolation.set', {'instanceId': ready['instanceId'], 'mode': 'per_instance'},
                                    expected_revision=h.read()['revision'])
        gate(not response['ok'] and status(h, clip)['isolation']['mode'] == 'in_process', 'Main-process policy', response)
        h.edit('ara.disable', {'clipId': clip})
        bypass = np.asarray(offline(h, end=12))
        gate(np.array_equal(baseline, bypass), 'Disabled ARA restores ordinary audio', measured)
        gate(hashlib.sha256(source.read_bytes()).hexdigest() == original_hash
             and hashlib.sha256(source_asset.read_bytes()).hexdigest() == asset_hash, 'Sources remain unchanged', measured)
        measured.update(disabledSampleExact=True, originalSourceUnchanged=True)
        return measured


def matching_region(h, clip):
    def match():
        info = status(h, clip)
        regions = info.get('diagnostics', {}).get('regions', [])
        if len(regions) != 1:
            return False
        region = regions[0]
        matches = region['valid'] and all(abs(a-b) < 1e-8 for a, b in [
            (region['playbackStart'], info['hostStartSeconds']),
            (region['playbackDuration'], info['hostDurationSeconds']),
            (region['modificationStart'], info['sourceOffsetSeconds']),
            (region['modificationDuration'], info['hostDurationSeconds'])])
        return info if matches else False
    return wait_until(match, 'Submitted ARA region matches host', timeout=8)


def reference_regions_history():
    with host() as h:
        track, clip, _ = add_audio(h)
        _, initial = enable_reference(h, clip)
        h.edit('clip.move', {'clipId': clip, 'startBeat': 4})
        moved = matching_region(h, clip)
        h.edit('clip.resize', {'clipId': clip, 'startBeat': 5, 'lengthBeats': 5})
        trimmed = matching_region(h, clip)
        parameter(h, trimmed['instanceId'], 'Fixture Gain', .25)
        copied = h.edit('clip.duplicate', {'clipId': clip, 'startBeat': 12})['clipId']
        duplicate = matching_region(h, copied)
        measured = {'initial': initial, 'moved': moved, 'trimmed': trimmed, 'duplicate': duplicate}
        gate(moved['sourceId'] == initial['sourceId'] == trimmed['sourceId'] == duplicate['sourceId']
             and trimmed['modificationId'] != duplicate['modificationId']
             and trimmed['instanceId'] != duplicate['instanceId'], 'Shared source and distinct copied modification', measured)
        gate(abs(parameter(h, duplicate['instanceId'], 'Fixture Gain')['normalized']-.25) < 1e-6,
             'Copy inherits current processor state', measured)
        h.edit('ara.disable', {'clipId': clip})
        gate(not status(h, clip)['enabled'], 'Disable ARA', measured)
        h.edit('edit.undo')
        restored = matching_region(h, clip)
        gate(h.read()['canRedo'] and abs(parameter(h, restored['instanceId'], 'Fixture Gain')['normalized']-.25) < 1e-6,
             'Disable is one undo step and preserves redo', restored)
        h.edit('edit.redo')
        gate(not status(h, clip)['enabled'], 'Redo disable', measured)
        h.edit('edit.undo')
        # Undo the copy, then the parameter gesture after the processor has been recreated.
        h.edit('edit.undo')
        gate(len(h.track(track)['clips']) == 1, 'Copy undo', h.track(track))
        h.edit('edit.undo')
        current = status(h, clip)
        gate(abs(parameter(h, current['instanceId'], 'Fixture Gain')['normalized']-.5) < 1e-6,
             'Parameter undo resolves current ARA instance', current)
        measured.update(oneStepDisableUndo=True, redoDisable=True, copyUndo=True, parameterUndoAfterRecreation=True)
        return measured


def reference_render_edit_stress():
    """Keep the real renderer active while rebuilding live ARA playback regions."""
    directory = ROOT/'.runtime'/('ara-stress-'+uuid.uuid4().hex[:10])
    directory.mkdir(); OWNED.append(directory)
    signal = directory/'offline-processing.pid'
    midi_script = dict(clock='playing', events=[dict(kind='on' if i % 2 == 0 else 'off',
                        number=69, value=100 if i % 2 == 0 else 0, seconds=i*.005) for i in range(12000)])
    # Only the reference fixture sleeps, and only its non-realtime processor.
    with patch.dict(os.environ, {'AFM_ARA_TEST_RENDER_BLOCK_MS': '5',
                                'AFM_ARA_TEST_RENDER_SIGNAL': str(signal)}), host(inputs=True, midi_script=midi_script) as h:
        track, clip, source = add_audio(h)
        source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        baseline = np.asarray(offline(h, end=12))
        _, enabled = enable_reference(h, clip)
        initial = matching_region(h, clip)
        job_id = h.edit('render.start', dict(startBeat=0, endBeat=120, format='wav',
                                            bitDepth=32, sampleRate=48000))['jobId']
        wait_until(lambda: signal.exists(), 'Reference offline processor started', timeout=15)
        worker_pid = int(signal.read_text().strip())
        gate(worker_pid != h.process.pid, 'Offline plugin belongs to its render worker',
             dict(hostPid=h.process.pid, renderPid=worker_pid))
        h.edit('transport.play')
        rounds = []
        for i in range(40):
            gate(h.read('jobs.get', {'jobId': job_id})['running'], 'Edits overlap active rendering', rounds)
            h.edit('clip.move', {'clipId': clip, 'startBeat': 4+(i % 3)})
            h.edit('clip.resize', {'clipId': clip, 'startBeat': 5+(i % 3), 'lengthBeats': 5})
            copied = h.edit('clip.duplicate', {'clipId': clip, 'startBeat': 16+(i % 3)})['clipId']
            duplicate = matching_region(h, copied)
            h.edit('edit.undo'); h.edit('edit.undo'); h.edit('edit.undo')
            restored = matching_region(h, clip)
            gate(len(h.track(track)['clips']) == 1 and restored['sourceId'] == initial['sourceId']
                 and restored['hostStartSeconds'] == initial['hostStartSeconds']
                 and restored['hostDurationSeconds'] == initial['hostDurationSeconds'],
                 'Stress edits undo to the original ARA region', restored)
            rounds.append(dict(round=i+1, duplicateInstance=duplicate['instanceId'],
                               restoredInstance=restored['instanceId'], running=True))
        gate(h.read('jobs.get', {'jobId': job_id})['running'], 'All stress edits overlap rendering', rounds)
        rendered = wait_for_job(h.client, job_id)
        h.edit('transport.stop')
        rate, values = float_wav(rendered['path'])
        output = np.asarray(values).reshape(-1, 2).T
        error = float(np.max(abs(output[:, :baseline.shape[1]]-baseline*.5)))
        tail_peak = float(np.max(abs(output[:, baseline.shape[1]:])))
        measured = dict(rounds=rounds, roundCount=len(rounds), hostPid=h.process.pid, renderPid=worker_pid,
                        maximumSnapshotError=error, tailPeak=tail_peak, frames=output.shape[1],
                        rate=rate, workspace=str(h.workspace), hostSurvived=h.process.poll() is None)
        gate(measured['hostSurvived'] and error < 1e-6 and tail_peak < 1e-6
             and source_hash == hashlib.sha256(source.read_bytes()).hexdigest(),
             'Concurrent ARA edits preserve the offline snapshot and source', measured)
        return measured


def reference_persistence():
    with host(inputs=True) as h:
        _, clip, source = add_audio(h)
        baseline = np.asarray(offline(h, end=12))
        _, enabled = enable_reference(h, clip)
        parameter(h, enabled['instanceId'], 'Fixture Gain', .3)
        parameter(h, enabled['instanceId'], 'Toggle Model Dim', 1.)
        wait_until(lambda: parameter(h, enabled['instanceId'], 'Toggle Model Dim')['normalized'] == 0,
                   'Reference model edit completed on its message thread', timeout=8)
        modified = np.asarray(offline(h, end=12))
        model_error = float(np.max(abs(modified-baseline*.3*.25)))
        gate(model_error < 1e-6, 'Reference ARA model edit changes audio', {'maximumSampleError': model_error})
        original = hashlib.sha256(source.read_bytes()).hexdigest()
        h.edit('project.save')
        project = Path(h.read()['projectPath'])
        tree = ET.parse(project.parent/'session.tracktionedit')
        archives = [node.attrib for node in tree.iter('ARAPLUGIN') if node.get('data')]
        processors = [node.attrib for node in tree.iter('AFM_ARA_PROCESSOR')]
        gate(bool(archives) and bool(processors), 'Document and processor archives persisted', {'archives': archives, 'processors': processors})
        h.edit('project.open', {'path': str(project)})
        reopened = matching_region(h, clip)
        saved_gain = parameter(h, reopened['instanceId'], 'Fixture Gain')['normalized']
        gate(abs(saved_gain-.3) < 1e-6 and reopened['sourceId'] == enabled['sourceId'], 'Reopen restores ARA state', reopened)
        copy = h.workspace/'Project copy'
        h.edit('project.save_as', {'path': str(copy)})
        copied = matching_region(h, clip)
        copy_gain = parameter(h, copied['instanceId'], 'Fixture Gain')['normalized']
        gate(abs(copy_gain-.3) < 1e-6 and Path(copied['sourcePath']).is_relative_to(copy), 'Copied project remaps its audio source', copied)
        gate(hashlib.sha256(source.read_bytes()).hexdigest() == original, 'Original source remains unchanged', copied)
        copied_audio = np.asarray(offline(h, end=12))
        copy_error = float(np.max(abs(copied_audio-baseline*.3*.25)))
        gate(copy_error < 1e-6, 'Copied project restores ARA document edits', {'maximumSampleError': copy_error})
        copied_manifest = Path(h.read()['projectPath'])
        result = {'documentArchives': archives, 'processorArchives': processors, 'reopened': reopened,
                  'copiedProject': copied, 'reopenedGain': saved_gain, 'copiedGain': copy_gain,
                  'documentEditMaximumSampleError': copy_error, 'originalSourceUnchanged': True, 'workspace': str(h.workspace)}
    with host() as fresh:
        scan(fresh, FIXTURE)
        fresh.edit('project.open', {'path': str(copied_manifest)})
        restored = matching_region(fresh, clip)
        gain = parameter(fresh, restored['instanceId'], 'Fixture Gain')['normalized']
        audio = np.asarray(offline(fresh, end=12))
        error = float(np.max(abs(audio-baseline*.3*.25)))
        gate(abs(gain-.3) < 1e-6 and error < 1e-6, 'Fresh process restores processor and ARA document state',
             {'gain': gain, 'maximumSampleError': error, 'status': restored})
        result.update(freshProcessState=restored, freshProcessGain=gain, freshProcessMaximumSampleError=error)
    return result


def production_ui():
    from test_builtin_production_ui import production_host
    with production_host(EXE, 'ara', harness='ara_ui_harness.ts') as (h, config, result, ready, done, assets):
        OWNED.append(h.workspace)
        config.update(pluginPath=str(FIXTURE), sourcePath=str(h.workspace/'signal.wav'))
        gate(done.wait(120), 'Production ARA UI timed out', result)
        gate(result.get('ok'), 'Production ARA UI', result)
        return dict(result, deployedAssetSha256=assets)


def captured_voice(h):
    h.edit('transport.seek', {'seconds': 0})
    first = metrics(h)['frames']+480
    h.edit('transport.play')
    wait_until(lambda: metrics(h)['frames'] > first+3.2*48000, 'Real ARA hosted playback', timeout=12)
    h.edit('transport.stop')
    time.sleep(.1)
    driver = metrics(h)['outputLatencySamples']
    output = np.full(48000*4, np.nan)
    for block in capture_blocks(h, first):
        timeline = block[1]-block[2]-driver
        if block[3] and timeline >= 0 and timeline+480 <= len(output):
            output[timeline:timeline+480] = block[4::2]
    return output[round(1.25*48000):round(2.75*48000)]


REAL_GATES = ['reportedSourceAnalysis', 'processedPlayback', 'moveTrimCopy', 'saveReopen']


def pending_plugin(reason):
    return {'passed': None, 'status': 'pending', 'reason': reason,
            'gates': {name: 'pending' for name in REAL_GATES}}


def verify_real_plugin(description):
    with host(inputs=True) as h:
        candidate = scan(h, Path(description['path']))
        measured = {'plugin': candidate, 'workspace': str(h.workspace), 'editorOpened': False,
                    'authorizationState': 'unverified'}
        _, clip, source = add_audio(h, name='ARA detuned vocal', detune_cents=35)
        original_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        baseline = captured_voice(h)
        try:
            enabled = h.edit('ara.enable', {'clipId': clip, 'pluginId': candidate['id']})
        except Exception:
            measured['bindingError'] = traceback.format_exc()
            return {'passed': False, 'status': 'failed', 'measurements': measured,
                'reason': 'The installed ARA-capable plugin did not bind. Check its reported error, ARA mode and authorization.',
                'gates': {name: 'pending' for name in REAL_GATES}}
        measured['enabled'] = enabled
        parameters = h.read('plugin.parameters', {'instanceId': enabled['instanceId']})
        retune = next((item for item in parameters if 'retune' in item['name'].lower()), None)
        if retune is not None:
            measured['retuneBefore'] = retune
            h.edit('plugin.parameter_set', {'instanceId': enabled['instanceId'], 'parameterId': retune['id'], 'normalized': 0.0})
        deadline = time.monotonic()+30
        while time.monotonic() < deadline:
            current = status(h, clip)
            if current.get('diagnostics', {}).get('analysisReportedComplete'):
                break
            time.sleep(.25)
        measured['status'] = current
        processed = captured_voice(h)
        valid = np.isfinite(baseline) & np.isfinite(processed)
        count = int(np.count_nonzero(valid))
        difference = float(np.sqrt(np.mean((processed[valid]-baseline[valid])**2))) if count else 0
        source_rms = float(np.sqrt(np.mean(baseline[valid]**2))) if count else 0
        peak = float(np.max(abs(processed[valid]))) if count else 0
        measured['playback'] = {'alignedSamples': count, 'rmsDifference': difference, 'baselineRms': source_rms,
            'relativeRmsDifference': difference/max(source_rms, 1e-30), 'processedPeak': peak, 'metrics': metrics(h)}
        if valid.all():
            try:
                measured['playback']['sourcePitchHz'] = float(pitch_frequency(baseline, 48000, 110*2**(35/1200)))
                measured['playback']['processedPitchHz'] = float(pitch_frequency(processed, 48000, 110))
            except AssertionError as error:
                measured['playback']['pitchObservation'] = str(error)

        h.edit('clip.move', {'clipId': clip, 'startBeat': 4})
        moved = matching_region(h, clip)
        h.edit('clip.resize', {'clipId': clip, 'startBeat': 5, 'lengthBeats': 5})
        trimmed = matching_region(h, clip)
        copied = h.edit('clip.duplicate', {'clipId': clip, 'startBeat': 12})['clipId']
        duplicate = matching_region(h, copied)
        measured['regions'] = {'moved': moved, 'trimmed': trimmed, 'duplicate': duplicate}
        region_passed = trimmed['sourceId'] == duplicate['sourceId'] and trimmed['modificationId'] != duplicate['modificationId']

        saved_parameters = h.read('plugin.parameters', {'instanceId': trimmed['instanceId']})
        h.edit('project.save')
        project = Path(h.read()['projectPath'])
        tree = ET.parse(project.parent/'session.tracktionedit')
        archives = [node.attrib for node in tree.iter('ARAPLUGIN') if node.get('data')]
        h.edit('project.open', {'path': str(project)})
        reopened = matching_region(h, clip)
        restored_parameters = h.read('plugin.parameters', {'instanceId': reopened['instanceId']})
        restored_values = {item['id']: item['normalized'] for item in restored_parameters}
        parameter_errors = {item['id']: abs(item['normalized']-restored_values.get(item['id'], -1)) for item in saved_parameters}
        measured['persistence'] = {'archives': archives, 'savedParameters': saved_parameters,
            'restoredParameters': restored_parameters, 'maximumParameterError': max(parameter_errors.values(), default=0),
            'reopened': reopened}
        source_unchanged = hashlib.sha256(source.read_bytes()).hexdigest() == original_hash
        gate(source_unchanged and region_passed, 'Real-plugin source and region synchronization', measured)
        state_passed = bool(archives) and max(parameter_errors.values(), default=0) < 1e-5
        analysis_passed = bool(current.get('diagnostics', {}).get('analysisReportedComplete'))
        playback_passed = count > 48000 and peak > .0001 and difference/max(source_rms, 1e-30) > .001
        gates = {'reportedSourceAnalysis': 'passed' if analysis_passed else 'pending',
                 'processedPlayback': 'passed' if playback_passed else 'pending',
                 'moveTrimCopy': 'passed', 'saveReopen': 'passed' if state_passed else 'failed'}
        invalid_playback = analysis_passed and (count <= 48000 or peak <= .0001)
        if not state_passed or invalid_playback:
            if invalid_playback:
                gates['processedPlayback'] = 'failed'
            return {'passed': False, 'status': 'failed', 'measurements': measured, 'gates': gates,
                    'reason': 'The available ARA2 plugin failed state recovery or processed playback.'}
        if not analysis_passed or not playback_passed:
            return {'passed': None, 'status': 'pending', 'measurements': measured, 'gates': gates,
                    'reason': 'Plugin-reported analysis or a deliberate audible correction still needs verification in its editor.'}
        return {'passed': True, 'status': 'passed', 'measurements': measured, 'gates': gates, 'reason': ''}


def real_plugins():
    paths = REAL_PATHS or installed_candidates()
    with host() as h:
        for path in paths:
            scan(h, path)
        scanned = [item for item in h.read('plugins.list', {'showAllFormats': True})
                   if 'auto-tune' in item['name'].lower() or 'melodyne' in item['name'].lower()]
        proof_path = h.workspace / 'independent-factory.json'
        command = [sys.executable, str(ROOT / 'tests/probe_ara_factory.py'), '--components', '--report', str(proof_path)]
        for path in paths:
            command.extend(['--plugin', str(path)])
        proof_run = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        gate(proof_run.returncode == 0, 'Independent factory probe completed', {'output': proof_run.stdout.decode(errors='replace')})
        proof = json.loads(proof_path.read_text())
        direct = {str(Path(row['pluginPath']).resolve()).casefold(): row for row in proof['plugins']}
        measured = {'plugins': scanned, 'independentFactory': proof, 'editorOpened': False, 'authorizationState': 'unverified'}
        for entry in scanned:
            native = direct[str(Path(entry['path']).resolve()).casefold()]
            gate(entry.get('ara') == bool(native['reportedAraFactories']) and entry.get('ara2') == native['supportsARA2'],
                 'Host capability matches independent VST3 factory', {'scanned': entry, 'direct': native})
        exposed = h.read('ara.plugins')['plugins']
        legacy = [entry for entry in scanned if entry.get('ara') and not entry.get('ara2')]
        gate(not any(entry['id'] in {item['id'] for item in exposed} for entry in legacy),
             'ARA1 is excluded from the ARA2 selector', measured)
        if legacy:
            _, clip, _ = add_audio(h, name='Legacy ARA rejection')
            before = h.read()
            response = h.client.request('ara.enable', {'clipId': clip, 'pluginId': legacy[0]['id']}, expected_revision=before['revision'])
            after = h.read()
            gate(not response['ok'] and before['revision'] == after['revision']
                 and stable(before['tracks']) == stable(after['tracks']) and before['undo'] == after['undo'],
                 'Legacy ARA rejection is atomic', {'response': response, 'before': before, 'after': after})
            measured['legacyAraRejectedAsAra2'] = True
    vendors = {}
    for family, match in [('Auto-Tune', 'auto-tune'), ('Melodyne', 'melodyne')]:
        candidates = [item for item in scanned if match in item['name'].lower() and item.get('ara2')]
        if not candidates:
            vendors[family] = pending_plugin(f'本机没有暴露 ARA 2 扩展的 {family} VST3 插件。')
            continue
        try:
            vendors[family] = verify_real_plugin(candidates[0])
        except Exception as error:
            vendors[family] = {'passed': False, 'status': 'failed', 'reason': str(error),
                               'traceback': traceback.format_exc(), 'measurements': getattr(error, 'measurements', {})}
    summary = summarize_results(vendors, 2)
    reason = ' '.join(row['reason'] for row in vendors.values() if row['status'] != 'passed')
    return {'passed': summary['passed'], 'status': summary['status'], 'reason': reason,
            'measurements': measured, 'vendors': vendors,
            'gates': {family: row.get('gates', {}) for family, row in vendors.items()}}


CASES = {'sdk': sdk_provenance, 'ordinary': ordinary_and_rejections, 'reference_audio': reference_audio,
         'reference_regions_history': reference_regions_history, 'reference_persistence': reference_persistence,
         'reference_render_edit_stress': reference_render_edit_stress,
         'production_ui': production_ui, 'real_plugins': real_plugins}


def main():
    global EXE
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=EXE)
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/ara-acceptance.json')
    parser.add_argument('--only')
    parser.add_argument('--host-only', action='store_true')
    parser.add_argument('--plugin', type=Path, action='append')
    args = parser.parse_args()
    EXE = args.exe.resolve()
    REAL_PATHS.extend(args.plugin or [])
    chosen = set(args.only.split(',')) if args.only else set(CASES)
    if 'real_autotune' in chosen:
        chosen.remove('real_autotune')
        chosen.add('real_plugins')
    if args.host_only:
        chosen.discard('real_plugins')
    assert chosen and chosen <= set(CASES), 'Unknown ARA case'
    report = {'executableSha256': hashlib.sha256(EXE.read_bytes()).hexdigest(),
              'fixtureSha256': hashlib.sha256(next(FIXTURE.rglob('*.vst3')).read_bytes()).hexdigest(),
              'realPluginChecksIncluded': 'real_plugins' in chosen, 'requestedCases': sorted(chosen),
              'completeAcceptanceCoverage': chosen == set(CASES), 'cases': {}, 'passed': False}
    try:
        for name, function in CASES.items():
            if name not in chosen:
                continue
            print('START', name, flush=True)
            began = time.monotonic()
            try:
                value = function()
                result = value if name == 'real_plugins' else {'passed': True, 'status': 'passed', 'measurements': value}
            except Exception as error:
                result = {'passed': False, 'error': str(error), 'traceback': traceback.format_exc(),
                          'measurements': getattr(error, 'measurements', {})}
            result['seconds'] = time.monotonic()-began
            report['cases'][name] = result
            args.report.write_text(json.dumps(report, indent=2), encoding='utf8')
            print('DONE', name, result['passed'], result.get('status', ''), flush=True)
    finally:
        archive = args.report.with_suffix('.zip')
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as zipped:
            for directory in OWNED:
                for path in directory.rglob('*'):
                    if path.is_file() and path.suffix.lower() in ['.wav', '.json', '.log', '.txt', '.dmp', '.blocks', '.tracktionedit', '.aimusic']:
                        zipped.write(path, str(Path(directory.name)/path.relative_to(directory)))
        failures = []
        for directory in OWNED:
            try:
                assert directory.resolve().is_relative_to((ROOT/'.runtime').resolve())
                shutil.rmtree(directory)
            except Exception as error:
                failures.append({'path': str(directory), 'error': str(error)})
        report['cleanup'] = {'ownedDirectories': len(OWNED), 'failures': failures, 'evidence': str(archive),
                             'archiveSha256': hashlib.sha256(archive.read_bytes()).hexdigest()}
    automated = {name: row for name, row in report['cases'].items() if name != 'real_plugins'}
    report['automatedPassed'] = all(row['passed'] for row in automated.values()) and not failures
    report['completeAutomatedCoverage'] = set(automated) == set(CASES)-{'real_plugins'}
    report.update(summarize_results(report['cases'], len(chosen)))
    if failures:
        report.update(accepted=False, passed=False, status='failed', reason='Owned-directory cleanup failed')
    args.report.write_text(json.dumps(report, indent=2), encoding='utf8')
    print('SUMMARY', report['summary'], flush=True)
    return 0 if report['accepted'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

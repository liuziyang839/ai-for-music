"""White-box AI Mixing & Mastering Assistant end-to-end acceptance on the live native host."""
from __future__ import annotations

import argparse
import asyncio
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import site
import struct
import subprocess
import sys
import time
import traceback
import wave

from test_v3 import ROOT, assert_hardware_midi_isolated, native_host, wait_until
from integration import wait_for_job
from realtime_lock import RealtimeLock

site.addsitedir(str(ROOT / '.tools/python'))
os.environ['OPENBLAS_NUM_THREADS'] = '1'
import numpy as np

REPORT = ROOT / '.runtime/mix-assistant.json'
CASE_LIST = (
    'polarity',
    'diagnostics_and_solver',
    'reference_and_audition',
    'apply_undo_stale',
    'cancel_and_isolation',
    'realtime_performance',
    'mcp',
    'ui_node',
)


@contextmanager
def host(exe: Path, **options):
    with native_host(exe, **options) as h:
        devices = h.read('audio.devices')
        assert devices.get('hardwareMidiInputs') == 0, devices
        assert devices.get('hardwareMidiOutputs') == 0, devices
        yield h
        after_devices = h.read('audio.devices')
        assert after_devices.get('hardwareMidiInputs') == 0, after_devices
        assert after_devices.get('hardwareMidiOutputs') == 0, after_devices


def write_float_wav(path: Path, audio: np.ndarray, sample_rate: int = 48000) -> Path:
    arr = np.asarray(audio, dtype=np.float32)
    if arr.ndim == 1:
        arr = np.column_stack([arr, arr])
    frames, channels = arr.shape
    pcm_bytes = np.clip(arr, -1.0, 1.0).astype('<f4').tobytes()
    data_size = len(pcm_bytes)
    header = struct.pack(
        '<4sI4s4sIHHIIHH4sI',
        b'RIFF',
        36 + data_size,
        b'WAVE',
        b'fmt ',
        16,
        3,  # IEEE float
        channels,
        sample_rate,
        sample_rate * channels * 4,
        channels * 4,
        32,
        b'data',
        data_size,
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + pcm_bytes)
    return path


def build_multitrack_fixtures(folder: Path, duration_sec: float = 6.0, sr: int = 48000) -> dict[str, Path]:
    n = int(round(duration_sec * sr))
    t = np.arange(n, dtype=np.float64) / sr
    local = np.mod(t, 0.5)

    # 1. Punchy 55 Hz Kick on every beat (0.5 s @ 120 BPM)
    kick_env = np.exp(-local * 14.0)
    kick_click = 0.25 * np.exp(-local * 120.0) * np.sin(2.0 * np.pi * 1800.0 * local)
    kick_sig = 0.72 * kick_env * np.sin(2.0 * np.pi * 55.0 * local) + kick_click
    kick = np.column_stack([kick_sig, kick_sig])

    # 2. Out-of-phase (-1.0) 55 Hz 808 Bass aligned with Kick -> triggers 180° polarity flip
    bass_env = np.minimum(1.0, local * 80.0) * np.exp(-local * 3.2)
    bass_sig = -0.68 * bass_env * (
        np.sin(2.0 * np.pi * 55.0 * local) + 0.25 * np.sin(2.0 * np.pi * 110.0 * local)
    )
    bass = np.column_stack([bass_sig, bass_sig])

    # 3. Lead Vocal harmonic stack + persistent narrowband 2850 Hz resonance
    gate = np.where(np.mod(t, 1.0) < 0.82, 1.0, 0.15)
    f0 = 220.0 * (1.0 + 0.008 * np.sin(2.0 * np.pi * 5.2 * t))
    phase = 2.0 * np.pi * np.cumsum(f0) / sr
    vocal_harm = sum((0.28 / h) * np.sin(h * phase) for h in range(1, 11))
    whistle = 0.24 * np.sin(2.0 * np.pi * 2850.0 * t)
    vocal_sig = gate * (vocal_harm + whistle)
    vocal = np.column_stack([vocal_sig, vocal_sig])

    # 4. Wide stereo Pad masking Vocal across 500–3000 Hz
    freqs = [261.63, 329.63, 392.0, 523.25, 1046.5, 1567.98, 2093.0, 2637.0]
    pad_l = sum(0.14 * np.sin(2.0 * np.pi * f * t + idx * 0.3) for idx, f in enumerate(freqs))
    pad_r = sum(0.14 * np.sin(2.0 * np.pi * (f * 1.002) * t + idx * 0.9) for idx, f in enumerate(freqs))
    pad = np.column_stack([pad_l, pad_r])

    # 5. Dense full-band Reference track
    ref_sub = 0.46 * np.exp(-local * 7.0) * np.sin(2.0 * np.pi * 55.0 * local)
    ref_mid = 0.26 * np.sin(2.0 * np.pi * 440.0 * t) + 0.18 * np.sin(2.0 * np.pi * 2100.0 * t)
    ref_air = 0.10 * np.sin(2.0 * np.pi * 8800.0 * t + 0.4)
    ref = np.column_stack([ref_sub + ref_mid + ref_air, ref_sub + ref_mid - 0.5 * ref_air])

    return {
        'kick': write_float_wav(folder / 'kick.wav', kick, sr),
        'bass': write_float_wav(folder / 'bass808.wav', bass, sr),
        'vocal': write_float_wav(folder / 'vocal.wav', vocal, sr),
        'pad': write_float_wav(folder / 'pad.wav', pad, sr),
        'reference': write_float_wav(folder / 'reference.wav', ref, sr),
    }


def setup_mix_project(h, duration_sec: float = 6.0) -> dict[str, str]:
    wavs = build_multitrack_fixtures(h.workspace / 'fixtures', duration_sec=duration_sec)
    t_kick = h.edit('track.add', {'kind': 'audio', 'name': 'Kick'})['trackId']
    t_bass = h.edit('track.add', {'kind': 'audio', 'name': '808 Bass'})['trackId']
    t_vocal = h.edit('track.add', {'kind': 'audio', 'name': 'Lead Vocal'})['trackId']
    t_pad = h.edit('track.add', {'kind': 'audio', 'name': 'Synth Pad'})['trackId']
    t_ret = h.edit('track.add', {'kind': 'return', 'name': 'Plate Reverb'})['trackId']

    h.edit('track.gain', {'trackId': t_pad, 'db': 3.5})
    h.edit('track.gain', {'trackId': t_vocal, 'db': -4.0})
    h.edit('routing.send_set', {'trackId': t_vocal, 'returnId': t_ret, 'db': -12.0})
    h.edit('routing.send_set', {'trackId': t_pad, 'returnId': t_ret, 'db': -14.0})

    c_kick = h.edit('audio.import', {'trackId': t_kick, 'path': str(wavs['kick']), 'startBeat': 0})['clipId']
    c_bass = h.edit('audio.import', {'trackId': t_bass, 'path': str(wavs['bass']), 'startBeat': 0})['clipId']
    c_vocal = h.edit('audio.import', {'trackId': t_vocal, 'path': str(wavs['vocal']), 'startBeat': 0})['clipId']
    c_pad = h.edit('audio.import', {'trackId': t_pad, 'path': str(wavs['pad']), 'startBeat': 0})['clipId']

    return {
        'kick': t_kick,
        'bass': t_bass,
        'vocal': t_vocal,
        'pad': t_pad,
        'return': t_ret,
        'kickClip': c_kick,
        'bassClip': c_bass,
        'vocalClip': c_vocal,
        'padClip': c_pad,
        'referencePath': str(wavs['reference']),
    }


def count_mix_workers() -> int:
    if os.name != 'nt':
        return 0
    out = subprocess.run(
        ['powershell', '-NoProfile', '-Command',
         "(Get-CimInstance Win32_Process -Filter \"Name = 'AIForMusic.exe'\" | "
         "Where-Object { $_.CommandLine -like '*--mix-worker*' } | Measure-Object).Count"],
        capture_output=True, text=True, encoding='utf8', errors='replace',
    )
    try:
        return int(out.stdout.strip().splitlines()[-1])
    except (IndexError, ValueError):
        return 0


def polarity(exe: Path):
    with host(exe) as h:
        tr = h.edit('track.add', {'kind': 'audio', 'name': 'Phase Track'})['trackId']
        sync0 = h.read('session.sync', {'baseRevision': -1})
        assert sync0['kind'] == 'full', sync0
        rev0 = h.read()['revision']

        res = h.edit('track.polarity', {'trackId': tr, 'inverted': True})
        assert res['polarityInverted'] is True
        state1 = h.read()
        assert state1['revision'] == rev0 + 1
        assert next(t for t in state1['tracks'] if t['id'] == tr).get('polarityInverted') is True

        # StateSync patch reflects polarity change
        patch = h.read('session.sync', {'baseRevision': sync0['state']['syncRevision']})
        assert patch['kind'] == 'patch', patch
        assert any(t['id'] == tr and t.get('polarityInverted') is True for t in patch['state']['tracks']), patch

        # Master polarity toggle + single-step undo/redo + save/reopen persistence
        m_res = h.edit('track.polarity', {'trackId': 'master', 'inverted': True})
        assert m_res['polarityInverted'] is True
        assert h.read()['master'].get('polarityInverted') is True

        h.edit('edit.undo')
        assert not h.read()['master'].get('polarityInverted')
        h.edit('edit.redo')
        assert h.read()['master'].get('polarityInverted') is True

        saved = h.edit('project.save')['path']
        h.edit('project.new')
        assert not h.read()['master'].get('polarityInverted')
        h.edit('project.open', {'path': str(Path(saved) / 'project.aimusic')})
        reopened = h.read()
        assert reopened['master'].get('polarityInverted') is True
        assert next(t for t in reopened['tracks'] if t['id'] == tr).get('polarityInverted') is True

        return {
            'trackPolarity': True,
            'masterPolarity': True,
            'undoRedo': True,
            'saveReopenPersistence': True,
        }


def diagnostics_and_solver(exe: Path):
    with host(exe) as h:
        ids = setup_mix_project(h, duration_sec=6.0)
        started = h.read('mix.analyze', {
            'goal': 'vocal_focus',
            'ceilingDbTp': -1.0,
            'maxEvaluations': 128,
            'seed': 20261114,
            'roles': {
                ids['kick']: 'kick',
                ids['bass']: 'bass',
                ids['vocal']: 'vocal',
                ids['pad']: 'pad',
            },
        })
        job_res = wait_for_job(h.client, started['jobId'], timeout=60)
        assert job_res['ok'], job_res

        plan_resp = h.read('mix.get_plan', {'jobId': started['jobId']})
        assert plan_resp['available'] and not plan_resp['stale'] and not plan_resp['applied']
        plan = plan_resp['plan']

        # 1. Kick-808 low-end phase diagnostic recommends 180° polarity flip
        phase_reports = plan['lowEndPhaseReports']
        assert len(phase_reports) >= 1, phase_reports
        kick_bass = next(
            (r for r in phase_reports if {r['anchorTrackId'], r['targetTrackId']} == {ids['kick'], ids['bass']}),
            phase_reports[0],
        )
        assert kick_bass['recommendPolarityFlip'] is True, kick_bass
        assert kick_bass['polarityFlipGainDb'] > 1.5, kick_bass

        # 2. Directional cross-track masking detected on Vocal
        masking = plan['maskingConflicts']
        assert any(m['maskedTrackId'] == ids['vocal'] for m in masking), masking

        # 3. Persistent narrowband resonance detected near 2850 Hz on Vocal
        vocal_report = next(t for t in plan['tracks'] if t['trackId'] == ids['vocal'])
        assert any(2600.0 <= r['frequencyHz'] <= 3100.0 for r in vocal_report['before']['resonances']), vocal_report

        # 4. True peak ceiling & holdout generalization
        assert plan['afterMaster']['truePeakDbTp'] <= -1.0 + 0.15, plan['afterMaster']
        assert isinstance(plan['holdoutImprovedOrNeutral'], bool)
        assert plan['fitAfterObjective']['total'] <= plan['fitBeforeObjective']['total'] + 1e-6

        # 5. Determinism check with identical seed
        started2 = h.read('mix.analyze', {
            'goal': 'vocal_focus',
            'ceilingDbTp': -1.0,
            'maxEvaluations': 128,
            'seed': 20261114,
            'roles': {
                ids['kick']: 'kick',
                ids['bass']: 'bass',
                ids['vocal']: 'vocal',
                ids['pad']: 'pad',
            },
        })
        wait_for_job(h.client, started2['jobId'], timeout=60)
        plan2 = h.read('mix.get_plan', {'jobId': started2['jobId']})['plan']
        sig1 = [(c['changeId'], round(c['afterValue'], 5)) for c in plan['changes']]
        sig2 = [(c['changeId'], round(c['afterValue'], 5)) for c in plan2['changes']]
        assert sig1 == sig2, (sig1[:8], sig2[:8])

        return {
            'polarityFlipGainDb': round(kick_bass['polarityFlipGainDb'], 3),
            'maskingConflicts': len(masking),
            'vocalResonances': len(vocal_report['before']['resonances']),
            'afterTruePeakDbTp': round(plan['afterMaster']['truePeakDbTp'], 3),
            'holdoutImprovedOrNeutral': plan['holdoutImprovedOrNeutral'],
            'deterministicChanges': len(sig1),
        }


def reference_and_audition(exe: Path):
    with host(exe, inputs=True, audio_config={}) as h:
        # Sparse single-track arrangement vs dense full-band reference -> arrangementMismatchWarning
        wavs = build_multitrack_fixtures(h.workspace / 'ref_fixtures', duration_sec=6.0)
        n = 48000 * 6
        t = np.arange(n, dtype=np.float64) / 48000.0
        # Sparse high-pitched plucks only active 10% of the time, zero sub-bass
        sparse_env = np.where(np.mod(t, 2.0) < 0.12, np.exp(-np.mod(t, 2.0) * 35.0), 0.0)
        sparse_sig = 0.35 * sparse_env * np.sin(2.0 * np.pi * 1760.0 * t)
        sparse_path = write_float_wav(h.workspace / 'ref_fixtures/sparse.wav', sparse_sig, 48000)

        t_sparse = h.edit('track.add', {'kind': 'audio', 'name': 'Sparse Pluck'})['trackId']
        h.edit('audio.import', {'trackId': t_sparse, 'path': str(sparse_path), 'startBeat': 0})

        started = h.read('mix.analyze', {
            'goal': 'balanced',
            'referencePath': str(wavs['reference']),
            'maxEvaluations': 64,
            'seed': 77,
        })
        wait_for_job(h.client, started['jobId'], timeout=60)
        plan = h.read('mix.get_plan', {'jobId': started['jobId']})['plan']
        assert plan['hasReference'] is True
        assert plan['arrangementMismatchWarning'] is True, plan

        # Audition A / B / Reference / LoudnessMatch off / Stop without changing revision or undo
        rev_before = h.read()['revision']
        undo_before = h.read()['canUndo']

        aud_before = h.edit('mix.audition', {'jobId': started['jobId'], 'mode': 'before', 'loudnessMatch': True})
        assert aud_before['playing'] is True and aud_before['mode'] == 'before'
        assert h.read()['mixAudition']['mode'] == 'before'

        aud_after = h.edit('mix.audition', {'jobId': started['jobId'], 'mode': 'after', 'loudnessMatch': False})
        assert aud_after['playing'] is True and aud_after['mode'] == 'after'
        assert aud_after['loudnessMatch'] is False and aud_after['appliedGainDb'] == 0.0

        aud_ref = h.edit('mix.audition', {'jobId': started['jobId'], 'mode': 'reference', 'loudnessMatch': True})
        assert aud_ref['playing'] is True and aud_ref['mode'] == 'reference' and aud_ref['hasReference'] is True

        assert h.read()['revision'] == rev_before
        assert h.read()['canUndo'] == undo_before

        # Any musical edit automatically stops mix audition
        h.edit('track.gain', {'trackId': t_sparse, 'db': -1.0})
        assert not h.read().get('mixAudition')

        return {
            'arrangementMismatchWarning': plan['arrangementMismatchWarning'],
            'auditionModesVerified': ['before', 'after', 'reference', 'auto_stop_on_edit'],
            'revisionUnchangedDuringAudition': True,
        }


def apply_undo_stale(exe: Path):
    with host(exe) as h:
        ids = setup_mix_project(h, duration_sec=6.0)
        started = h.read('mix.analyze', {
            'goal': 'vocal_focus',
            'ceilingDbTp': -1.0,
            'maxEvaluations': 96,
            'seed': 20261114,
        })
        wait_for_job(h.client, started['jobId'], timeout=60)
        plan_state = h.read('mix.get_plan', {'jobId': started['jobId']})
        assert not plan_state['stale'] and not plan_state['applied']
        fp_before = started['sourceFingerprint']

        # Full apply in 1 undo step
        rev0 = h.read()['revision']
        applied = h.edit('mix.apply', {'jobId': started['jobId']})
        assert applied['appliedChanges'] >= 2, applied
        state_after = h.read()
        assert state_after['revision'] == rev0 + 1
        assert state_after['undo'] == 'mix.apply'

        # Plan is now marked applied & stale; duplicate apply is rejected
        after_plan_state = h.read('mix.get_plan', {'jobId': started['jobId']})
        assert after_plan_state['applied'] is True and after_plan_state['stale'] is True
        dup = h.client.request('mix.apply', {'jobId': started['jobId']}, expected_revision=state_after['revision'])
        assert not dup['ok'], dup

        # Single-step undo restores exact pre-apply state & clears staleness!
        h.edit('edit.undo')
        restored_plan_state = h.read('mix.get_plan', {'jobId': started['jobId']})
        assert restored_plan_state['stale'] is False, restored_plan_state
        assert restored_plan_state['plan']['sourceFingerprint'] == fp_before

        # Redo and Undo again cleanly
        h.edit('edit.redo')
        assert h.read('mix.get_plan', {'jobId': started['jobId']})['stale'] is True
        h.edit('edit.undo')
        assert h.read('mix.get_plan', {'jobId': started['jobId']})['stale'] is False

        # Selective changeIds apply (only polarity change)
        polarity_ids = [
            c['changeId'] for c in restored_plan_state['plan']['changes']
            if c['actionKind'] == 'track_polarity'
        ]
        assert polarity_ids, restored_plan_state['plan']['changes']
        sel = h.edit('mix.apply', {'jobId': started['jobId'], 'changeIds': polarity_ids})
        assert sel['appliedChanges'] == len(polarity_ids)
        assert len(sel['insertedDevices']) == 0
        h.edit('edit.undo')

        # Stale guard when project mutates after analysis
        started2 = h.read('mix.analyze', {'goal': 'balanced', 'maxEvaluations': 48, 'seed': 99})
        wait_for_job(h.client, started2['jobId'], timeout=60)
        h.edit('track.gain', {'trackId': ids['kick'], 'db': -2.5})
        stale_check = h.read('mix.get_plan', {'jobId': started2['jobId']})
        assert stale_check['stale'] is True
        rejected = h.client.request('mix.apply', {'jobId': started2['jobId']}, expected_revision=h.read()['revision'])
        assert not rejected['ok']

        return {
            'fullAppliedChanges': applied['appliedChanges'],
            'insertedDevices': len(applied['insertedDevices']),
            'singleStepUndoRestoresFingerprint': True,
            'selectivePolarityCount': len(polarity_ids),
            'staleMutationRejected': True,
        }


def cancel_and_isolation(exe: Path):
    with host(exe) as h:
        setup_mix_project(h, duration_sec=24.0)
        started1 = h.read('mix.analyze', {'goal': 'wide', 'maxEvaluations': 256, 'seed': 1})
        time.sleep(0.15)
        assert h.read('mix.cancel', {'jobId': started1['jobId']}) is True
        status1 = h.read('jobs.get', {'jobId': started1['jobId']})
        assert not status1['running'] and status1['result'].get('cancelled') is True, status1

        # Also test cancelling via shared jobs.cancel
        started2 = h.read('mix.analyze', {'goal': 'punchy', 'maxEvaluations': 256, 'seed': 2})
        time.sleep(0.15)
        h.edit('jobs.cancel', {'jobId': started2['jobId']})
        status2 = h.read('jobs.get', {'jobId': started2['jobId']})
        assert not status2['running'] and status2['result'].get('cancelled') is True, status2

        wait_until(lambda: count_mix_workers() == 0, 'Zero orphan --mix-worker processes after cancel', timeout=8)
        return {
            'mixCancel': True,
            'jobsCancel': True,
            'orphanMixWorkers': count_mix_workers(),
        }


def realtime_performance(exe: Path):
    with RealtimeLock(lane='mix-assistant') as lease, host(exe, inputs=True, audio_config={}) as h:
        setup_mix_project(h, duration_sec=8.0)
        h.edit('transport.loop', {'enabled': True, 'startBeat': 0, 'endBeat': 16})
        h.edit('transport.play')
        before = wait_until(
            lambda: h.metrics() if 'callbackOverruns' in h.metrics() and h.metrics().get('frames', 0) > 0 else None,
            'Audio callback metrics active',
        )
        t0 = time.perf_counter()
        started = h.read('mix.analyze', {'goal': 'balanced', 'maxEvaluations': 96, 'seed': 2026})
        res = wait_for_job(h.client, started['jobId'], timeout=60)
        wall = time.perf_counter() - t0
        after = h.metrics()
        h.edit('transport.stop')

        assert res['ok'], res
        overruns = after['callbackOverruns'] - before['callbackOverruns']
        assert overruns == 0, (before, after)
        assert after['frames'] > before['frames'], (before, after)

        return {
            'wallSeconds': round(wall, 3),
            'workerSeconds': round(res.get('elapsedSeconds', wall), 3),
            'callbackOverruns': overruns,
            'framesAdvanced': after['frames'] - before['frames'],
            'lock': str(lease.path),
        }


def mcp(exe: Path):
    sys.path.insert(0, str(ROOT / 'ai'))
    import mcp_server as server

    async def run():
        with host(exe) as h:
            server.host = h.client
            tools = {tool.name: tool for tool in await server.mcp.list_tools()}
            expected = ('track.polarity', 'mix.analyze', 'mix.get_plan', 'mix.audition', 'mix.apply')
            assert all(name in tools for name in expected), list(tools)
            assert tools['mix.analyze'].annotations.readOnlyHint is True
            assert tools['mix.get_plan'].annotations.readOnlyHint is True

            ids = setup_mix_project(h, duration_sec=6.0)
            pol = (await server.mcp.call_tool('track.polarity', {'track_id': ids['kick'], 'inverted': True}))[1]
            assert pol['polarity_inverted'] is True
            pol_reset = (await server.mcp.call_tool('track.polarity', {'track_id': ids['kick'], 'inverted': False}))[1]
            assert pol_reset['polarity_inverted'] is False

            started = (await server.mcp.call_tool('mix.analyze', {
                'goal': 'balanced',
                'ceiling_dbtp': -1.0,
                'max_evaluations': 64,
                'seed': 5150,
            }))[1]
            wait_for_job(h.client, started['jobId'], timeout=60)

            plan_resp = (await server.mcp.call_tool('mix.get_plan', {'job_id': started['jobId']}))[1]
            assert plan_resp['available'] is True

            aud = (await server.mcp.call_tool('mix.audition', {
                'job_id': started['jobId'],
                'mode': 'after',
                'loudness_match': True,
            }))[1]
            assert aud['playing'] is True and aud['mode'] == 'after'
            aud_off = (await server.mcp.call_tool('mix.audition', {'mode': 'off'}))[1]
            assert aud_off['playing'] is False

            applied = (await server.mcp.call_tool('mix.apply', {'job_id': started['jobId']}))[1]
            assert applied['applied_changes'] >= 1
            undone = (await server.mcp.call_tool('edit_history', {'action': 'undo'}))[1]
            assert undone['applied'] is True

            return {
                'toolsVerified': list(expected),
                'appliedChanges': applied['applied_changes'],
                'undoVerified': True,
            }

    return asyncio.run(run())


def ui_node(exe: Path):
    result = subprocess.run(
        ['node', str(ROOT / 'ui/tests/mix-assistant.mjs'), '--exe', str(exe)],
        cwd=ROOT, capture_output=True, text=True, encoding='utf8', errors='replace',
    )
    log = ROOT / '.runtime/mix-assistant-ui-node.log'
    log.write_text(result.stdout + result.stderr, encoding='utf8')
    assert result.returncode == 0, log.read_text(encoding='utf8')[-2500:]
    lines = [line.strip() for line in result.stdout.splitlines() if line.strip().startswith('{')]
    assert lines, result.stdout
    return json.loads(lines[-1])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--section', '--only', dest='section', default='all')
    parser.add_argument('--report', type=Path, default=REPORT)
    args = parser.parse_args()
    args.report.parent.mkdir(parents=True, exist_ok=True)

    cases = {
        'polarity': polarity,
        'diagnostics_and_solver': diagnostics_and_solver,
        'reference_and_audition': reference_and_audition,
        'apply_undo_stale': apply_undo_stale,
        'cancel_and_isolation': cancel_and_isolation,
        'realtime_performance': realtime_performance,
        'mcp': mcp,
        'ui_node': ui_node,
    }
    selected = list(cases) if args.section == 'all' else [s.strip() for s in args.section.split(',') if s.strip()]
    report = {
        'passed': False,
        'completeSuite': args.section == 'all',
        'selectedCases': selected,
        'executableSha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(),
        'cases': {},
        'unverified': ['真实商业多轨录音主观听感', 'WebView2 嵌入桌面窗口人工盲听复核（已由 ui_node 实机桥接回归覆盖）'],
    }
    for name in selected:
        print('START mix-assistant', name, flush=True)
        try:
            report['cases'][name] = {'passed': True, 'metrics': cases[name](args.exe)}
        except Exception:
            report['cases'][name] = {'passed': False, 'error': traceback.format_exc()}
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE mix-assistant', name, report['cases'][name]['passed'], flush=True)
        if not report['cases'][name]['passed']:
            print(report['cases'][name]['error'], flush=True)
            break

    report['passed'] = bool(report['cases']) and all(c['passed'] for c in report['cases'].values())
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

"""Smart Tempo acceptance using locally synthesized performances and the native host."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import site
import subprocess
import sys
import time
import traceback

from test_v3 import ROOT, native_host, pcm, stable, wait_until
from integration import wait_for_job

site.addsitedir(str(ROOT / '.tools/python'))
os.environ['OPENBLAS_NUM_THREADS'] = '1'
import numpy as np

MAIN_ROOT = ROOT.parent.parent if ROOT.parent.name == '.worktrees' else ROOT
REPORT = ROOT / '.runtime/smart-tempo.json'
KINDS = ('constant', 'ritardando', 'accelerando', 'rubato', 'step', 'swing')


def _process_identity(pid):
    if not isinstance(pid, int) or pid <= 0:
        return None
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        handle = kernel.OpenProcess(0x1000, False, pid)
        if not handle:
            return 'access-denied' if ctypes.get_last_error() == 5 else None
        try:
            creation, exit_time, kernel_time, user_time = (wintypes.FILETIME() for _ in range(4))
            if not kernel.GetProcessTimes(handle, ctypes.byref(creation), ctypes.byref(exit_time),
                                          ctypes.byref(kernel_time), ctypes.byref(user_time)):
                return 'access-denied'
            if exit_time.dwHighDateTime or exit_time.dwLowDateTime:
                return None
            return str((creation.dwHighDateTime << 32) | creation.dwLowDateTime)
        finally:
            kernel.CloseHandle(handle)
    try:
        os.kill(pid, 0)
        return 'alive'
    except ProcessLookupError:
        return None
    except PermissionError:
        return 'access-denied'


@contextmanager
def _lock_guard(path, deadline):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('a+b') as stream:
        stream.seek(0, os.SEEK_END)
        if stream.tell() == 0:
            stream.write(b'\0')
            stream.flush()
        while True:
            try:
                stream.seek(0)
                if os.name == 'nt':
                    import msvcrt
                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise TimeoutError(f'Realtime metadata guard timed out: {path}')
                time.sleep(.05)
        try:
            yield
        finally:
            stream.seek(0)
            if os.name == 'nt':
                import msvcrt
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                import fcntl
                fcntl.flock(stream, fcntl.LOCK_UN)


@contextmanager
def realtime_lock(timeout=7200, poll=30):
    """Serialize timing checks with every lane, using the required exclusive file."""
    import socket
    import uuid
    override = os.environ.get('AFM_REALTIME_LOCK_PATH')
    path = Path(override).resolve() if override else (MAIN_ROOT / '.runtime/locks/realtime.lock').resolve()
    path.parent.mkdir(parents=True, exist_ok=True)
    deadline = time.monotonic() + timeout
    token = uuid.uuid4().hex
    inherited = False
    while True:
        current = None
        with _lock_guard(path.with_suffix('.guard'), deadline):
            try:
                current = json.loads(path.read_text(encoding='utf8'))
            except (OSError, ValueError):
                current = None
            if isinstance(current, dict):
                identity = _process_identity(current.get('pid', 0))
                alive = identity is not None and (
                    not current.get('processIdentity') or identity in (current['processIdentity'], 'access-denied'))
                env_token = os.environ.get('AFM_REALTIME_LOCK_TOKEN')
                if alive and env_token and env_token == current.get('token'):
                    inherited = True
                    break
                if not alive:
                    path.unlink(missing_ok=True)
            elif path.exists():
                try:
                    if time.time() - path.stat().st_mtime >= 30:
                        path.unlink(missing_ok=True)
                except OSError:
                    pass
            try:
                owner = dict(lane='smart-tempo', pid=os.getpid(),
                             processIdentity=_process_identity(os.getpid()),
                             hostname=socket.gethostname(), token=token, createdAt=time.time())
                with path.open('x', encoding='utf8') as stream:
                    json.dump(owner, stream)
                    stream.flush()
                    os.fsync(stream.fileno())
                break
            except FileExistsError:
                pass
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError(f'Realtime lock timed out: {path}, owner={current}')
        print('Waiting for realtime.lock', flush=True)
        time.sleep(min(poll, remaining))
    try:
        yield str(path)
    finally:
        if not inherited:
            with _lock_guard(path.with_suffix('.guard'), time.monotonic() + 10):
                try:
                    existing = json.loads(path.read_text(encoding='utf8'))
                except FileNotFoundError:
                    existing = None
                except (OSError, ValueError):
                    existing = None
                if isinstance(existing, dict) and (existing.get('token') == token or existing.get('pid') == os.getpid()):
                    try:
                        path.unlink()
                    except FileNotFoundError:
                        pass


@contextmanager
def host(exe, **options):
    workspace = None
    try:
        with native_host(exe, **options) as native:
            workspace = native.workspace
            try:
                yield native
            finally:
                for job in native.read()['jobs']:
                    if job['kind'] == 'analysis' and job['running']:
                        native.read('analysis.cancel', dict(jobId=job['jobId']))
    finally:
        if workspace:
            assert workspace.resolve().is_relative_to((ROOT / '.runtime').resolve())
            shutil.rmtree(workspace)


def write_audio(path, samples, rate=48000):
    import struct
    audio = np.asarray(samples, dtype='<f4')
    if audio.ndim == 1:
        audio = audio[:, None]
    data = audio.tobytes()
    channels = audio.shape[1]
    path.write_bytes(struct.pack('<4sI4s4sIHHIIHH4sI', b'RIFF', 36 + len(data), b'WAVE', b'fmt ',
                                16, 3, channels, rate, rate * channels * 4, channels * 4, 32,
                                b'data', len(data)) + data)


def drum_kit(h):
    track = h.edit('plugin.builtin', dict(type='afm_drum_machine', newTrack=True))['trackId']
    loaded = h.edit('drum.kit_load', dict(trackId=track, kit=909))
    sounds = {}
    for pad in loaded['pads']:
        rate, channels = pcm(pad['file'])
        assert rate == 48000
        sounds[pad['note']] = np.mean(channels, axis=0)
    h.edit('track.delete', dict(trackId=track))
    return sounds


def piano(pitch, rate=48000):
    t = np.arange(round(rate * .42)) / rate
    fundamental = 440 * 2 ** ((pitch - 69) / 12)
    envelope = (1 - np.exp(-t / .0012)) * np.exp(-t * 9)
    sound = sum(np.sin(2 * np.pi * fundamental * partial * t) / partial ** 1.5
                for partial in range(1, 7))
    return .22 * envelope * sound


def performance(kind, timbre, kit, *, count=32, phase=0, rate=48000, seed=41238):
    rng = np.random.default_rng(seed)
    index = np.arange(count, dtype=float)
    bpms = np.full(count, 108.)
    if kind == 'ritardando':
        bpms = np.linspace(128, 76, count)
    elif kind == 'accelerando':
        bpms = np.linspace(76, 144, count)
    elif kind == 'rubato':
        bpms = 108 * (1 + .05 * np.sin(index * .57 + .8))
    elif kind == 'step':
        bpms[:count // 2] = 90
        bpms[count // 2:] = 120
    periods = 60 / bpms
    times = np.r_[.173 + phase * .017, .173 + phase * .017 + np.cumsum(periods[:-1])]
    events = []
    for i, at in enumerate(times):
        beat = (i + phase) % 4
        velocity = 120 if beat == 0 else 84 + (i % 3) * 3
        if timbre == 'drums':
            events.append((at, 36 if beat % 2 == 0 else 38, velocity / 127))
        else:
            pitches = [48, 60, 64] if beat == 0 else [60 + (i % 4) * 2]
            events.extend((at, pitch, velocity / 127) for pitch in pitches)
        fraction = 2 / 3 if kind == 'swing' else .5
        events.append((at + periods[i] * fraction, 42 if timbre == 'drums' else 79, .18))
    duration = times[-1] + periods[-1] + .65
    audio = np.zeros(round(duration * rate))
    for at, pitch, gain in events:
        sound = kit[pitch] if timbre == 'drums' else piano(pitch, rate)
        if timbre == 'drums' and rate != 48000:
            sound = np.interp(np.arange(round(len(sound) * rate / 48000)) * 48000 / rate,
                              np.arange(len(sound)), sound)
        begin = round(at * rate)
        end = min(len(audio), begin + len(sound))
        audio[begin:end] += gain * sound[:end - begin]
    audio *= .65 / max(1., np.max(np.abs(audio)))
    audio += rng.normal(0, 2e-6, len(audio))
    notes = [dict(pitch=pitch, velocity=max(1, round(gain * 127)), startBeat=at * 2,
                  lengthBeats=.16 * 2) for at, pitch, gain in events]
    return dict(audio=audio.astype('<f4'), times=times, notes=notes, duration=duration,
                downbeat=(-phase) % 4, periods=periods)


def add_audio(h, fixture, name='Performance', *, start=0, rate=48000):
    path = h.workspace / (name + '.wav')
    write_audio(path, fixture['audio'], rate)
    track = h.edit('track.add', dict(kind='audio', name=name))['trackId']
    h.edit('track.gain', dict(trackId=track, db=0))
    h.edit('track.gain', dict(trackId='master', db=0))
    clip = h.edit('audio.import', dict(trackId=track, path=str(path), startBeat=start))['clipId']
    h.edit('clip.audio_set', dict(clipId=clip, fadeInMs=0, fadeOutMs=0))
    return track, clip


def add_midi(h, fixture, name='MIDI performance', *, start=0):
    track = h.edit('track.add', dict(kind='instrument', name=name))['trackId']
    clip = h.edit('midi.add', dict(trackId=track, startBeat=start,
                                 lengthBeats=fixture['duration'] * 2, notes=fixture['notes']))['clipId']
    return track, clip


def detect(h, clip):
    revision = h.read()['revision']
    job = h.read('tempo.detect_curve', dict(clipId=clip))['jobId']
    result = wait_for_job(h.client, job, timeout=30)
    assert result['ok'], result
    assert h.read()['revision'] == revision, 'Detection must be read-only'
    return job, result


def score(reference, result):
    predicted = np.array([beat['seconds'] for beat in result['beats']])
    row = dict(referenceSeconds=reference['times'].tolist(), predictedSeconds=predicted.tolist(),
               referenceCount=len(reference['times']), predictedCount=len(predicted),
               downbeatIndex=result['downbeatIndex'], expectedDownbeatIndex=reference['downbeat'],
               confidence=result['confidence'], downbeatConfidence=result['downbeatConfidence'])
    assert len(predicted) == len(reference['times']), row
    errors = np.abs(predicted - reference['times']) * 1000
    row.update(medianMs=float(np.median(errors)), p95Ms=float(np.percentile(errors, 95)),
               maximumMs=float(np.max(errors)), errorsMs=errors.tolist(),
               downbeatCorrect=result['downbeatIndex'] == reference['downbeat'])
    assert row['medianMs'] <= 10 and row['p95Ms'] <= 25, row
    return row


def detection(exe):
    rows = []
    with realtime_lock(), host(exe) as h:
        kit = drum_kit(h)
        for kind in KINDS:
            for timbre in ('drums', 'piano'):
                for phase in (0, 1, 2, 3):
                    reference = performance(kind, timbre, kit, phase=phase)
                    for media, add in (('audio', add_audio), ('midi', add_midi)):
                        track, clip = add(h, reference, f'{kind}-{timbre}-{phase}-{media}')
                        job, result = detect(h, clip)
                        row = score(reference, result)
                        row.update(kind=kind, timbre=timbre, phase=phase, media=media,
                                   elapsedSeconds=result['elapsedSeconds'])
                        rows.append(row)
                        print(kind, timbre, phase, media, row['medianMs'], row['p95Ms'], row['downbeatCorrect'], flush=True)
                        h.edit('track.delete', dict(trackId=track))
        accuracy = sum(row['downbeatCorrect'] for row in rows) / len(rows)
        assert accuracy >= .95, dict(downbeatAccuracy=accuracy, cases=rows)
    return dict(cases=rows, downbeatAccuracy=accuracy, count=len(rows))


def clip_state(h, clip):
    return next(c for t in h.read()['tracks'] for c in t['clips'] if c['id'] == clip)


def convert(h, values, *, seconds=False):
    result = []
    for begin in range(0, len(values), 64):
        result += h.read('tempo.convert', {'seconds' if seconds else 'beats': values[begin:begin + 64]})
    return result


def midi_seconds(h, clip):
    source = clip_state(h, clip)
    starts = [source['startBeat'] + note['startBeat'] for note in source['notes']]
    ends = [source['startBeat'] + note['startBeat'] + note['lengthBeats'] for note in source['notes']]
    return [(a['seconds'], b['seconds']) for a, b in zip(convert(h, starts), convert(h, ends))]


def rendered(h, seconds):
    result = wait_for_job(h.client, h.edit('render.start', dict(seconds=seconds))['jobId'])
    rate, channels = pcm(result['path'])
    return rate, np.asarray(channels)


def editing(exe):
    rows = []
    with host(exe) as h:
        kit = drum_kit(h)
        for media in ('audio', 'midi'):
            for policy in ('time', 'bars'):
                print('Editing case', media, policy, flush=True)
                h.edit('project.new')
                fixture = performance('rubato', 'piano' if media == 'midi' else 'drums', kit, phase=2)
                track, source = (add_audio if media == 'audio' else add_midi)(h, fixture, 'Source', start=4)
                other_audio_track, other_audio = add_audio(h, fixture, 'Other audio', start=8)
                other_midi_track, other_midi = add_midi(h, fixture, 'Other MIDI', start=12)
                h.edit('track.mute', dict(trackId=other_audio_track, enabled=True))
                h.edit('track.mute', dict(trackId=other_midi_track, enabled=True))
                if media == 'audio':
                    rate, original = rendered(h, 25)
                else:
                    original_notes = midi_seconds(h, source)
                others = {c: clip_state(h, c) for c in (other_audio, other_midi)}
                other_notes = midi_seconds(h, other_midi)
                job, result = detect(h, source)
                before = h.read()
                source_before = clip_state(h, source)
                args = dict(clipId=source, jobId=job)
                if policy == 'bars':
                    args['otherContent'] = policy
                applied = h.edit('tempo.adapt_to_clip', args)
                positions = [applied['firstBeat'] + i for i in range(len(fixture['times']))]
                actual = np.array([row['seconds'] for row in convert(h, positions)])
                error = np.abs(actual - (2 + fixture['times'])) * 1000
                assert max(error) <= 15, error.tolist()
                for other in others:
                    after = clip_state(h, other)
                    if policy == 'time':
                        assert after['startSeconds'] == others[other]['startSeconds'], (other, after, others[other])
                        assert after['lengthSeconds'] == others[other]['lengthSeconds']
                    else:
                        assert abs(after['startBeat'] - others[other]['startBeat']) < 1e-8
                        if after['type'] == 'midi':
                            assert abs(after['lengthBeats'] - others[other]['lengthBeats']) < 1e-8
                after_source = clip_state(h, source)
                assert after_source['startSeconds'] == source_before['startSeconds']
                assert after_source['lengthSeconds'] == source_before['lengthSeconds']
                if media == 'audio':
                    after_rate, adapted = rendered(h, 25)
                    assert rate == after_rate and np.array_equal(original, adapted), 'Adapted source PCM changed'
                else:
                    assert np.max(np.abs(np.array(original_notes) - np.array(midi_seconds(h, source)))) < 1e-9
                if policy == 'time':
                    assert np.max(np.abs(np.array(other_notes) - np.array(midi_seconds(h, other_midi)))) < 1e-9
                after = h.read()
                h.edit('edit.undo')
                undone = h.read()
                for field in ('tracks', 'tempoMap', 'timeSignatureMap'):
                    assert stable(undone[field]) == stable(before[field]), ('undo', field)
                h.edit('edit.redo')
                redone = h.read()
                for field in ('tracks', 'tempoMap', 'timeSignatureMap'):
                    assert stable(redone[field]) == stable(after[field]), ('redo', field)
                h.edit('project.save')
                h.edit('project.open', dict(path=h.read()['projectPath']))
                saved = h.read('tempo.get_curve', dict(clipId=source))
                assert len(saved['curve']['beats']) == len(result['beats'])
                rows.append(dict(media=media, policy=policy, maxBarErrorMs=float(max(error)),
                                 otherPositionErrorSamples=0, sourceUnchanged=True, undoRedoSaveReopen=True))
        return rows


def conform(exe):
    rows = []
    with host(exe) as h:
        kit = drum_kit(h)
        for media in ('audio', 'midi'):
            h.edit('project.new')
            fixture = performance('step', 'piano', kit, count=16)
            track, source = (add_audio if media == 'audio' else add_midi)(h, fixture, 'Conform', start=4)
            job, result = detect(h, source)
            before = h.read()
            applied = h.edit('tempo.conform_clip', dict(clipId=source, jobId=job))
            target = applied['firstTargetBeat'] + np.arange(len(fixture['times']))
            expected = np.array([row['seconds'] for row in convert(h, target.tolist())])
            if media == 'audio':
                rate, audio = rendered(h, float(expected[-1] + 1))
                # Attack observer uses a separate energy rise, not detector output or Warp metadata.
                mono = np.mean(audio, axis=0)
                errors = []
                for at in expected:
                    lo = round((at - .06) * rate)
                    region = mono[lo:round((at + .06) * rate)]
                    power = np.convolve(region * region, np.ones(round(.001 * rate)) / round(.001 * rate), mode='valid')
                    edge = int(np.flatnonzero(power >= max(power) * .12)[0])
                    errors.append((lo + edge) / rate - at)
            else:
                note_starts = np.array([pair[0] for pair in midi_seconds(h, source)])
                errors = [float(np.min(np.abs(note_starts - at))) for at in expected]
            assert max(abs(value) for value in errors) <= .010, errors
            after = h.read()
            h.edit('edit.undo')
            assert stable(h.read()['tracks']) == stable(before['tracks'])
            h.edit('edit.redo')
            assert stable(h.read()['tracks']) == stable(after['tracks'])
            h.edit('project.save')
            h.edit('project.open', dict(path=h.read()['projectPath']))
            assert stable(h.read()['tracks']) == stable(after['tracks'])
            rows.append(dict(media=media, maximumGridErrorMs=max(abs(value) for value in errors) * 1000,
                             errorsMs=[value * 1000 for value in errors], undoRedoSaveReopen=True))
        return rows


def contracts(exe):
    with host(exe) as h:
        assert h.read('tempo.settings') == dict(autoAnalyzeRecording=False)
        kit = drum_kit(h)
        fixture = performance('constant', 'piano', kit, count=12)
        track, source = add_audio(h, fixture)
        job, result = detect(h, source)
        beats = [dict(seconds=beat['seconds']) for beat in result['beats']]
        beats[3]['seconds'] += .007
        h.edit('tempo.set_curve', dict(clipId=source, jobId=job, beats=beats, downbeatIndex=1))
        stored = h.read('tempo.get_curve', dict(clipId=source))['curve']
        assert stored['beats'][3]['seconds'] == beats[3]['seconds'] and stored['downbeatIndex'] == 1
        for bad in ([beats[0]] * 4, [dict(seconds=-1)] * 4, beats[:3]):
            before = h.read()
            response = h.client.request('tempo.set_curve', dict(clipId=source, beats=bad), expected_revision=before['revision'])
            assert not response['ok'], response
            assert h.read()['revision'] == before['revision']
        h.edit('clip.move', dict(clipId=source, startBeat=8))
        response = h.client.request('tempo.adapt_to_clip', dict(clipId=source, jobId=job), expected_revision=h.read()['revision'])
        assert not response['ok'] and 'changed' in response['error'], response
        stale_read = h.client.request('tempo.get_curve', dict(clipId=source))
        assert not stale_read['ok'] and 'changed' in stale_read['error'], stale_read
        h.edit('edit.undo')
        h.edit('warp.enable', dict(clipId=source))
        stale_warp = h.client.request('tempo.get_curve', dict(clipId=source))
        assert not stale_warp['ok'] and 'changed' in stale_warp['error'], stale_warp
        h.edit('edit.undo')
        midi_track, midi_source = add_midi(h, fixture)
        midi_job, _ = detect(h, midi_source)
        h.edit('tempo.set_curve', dict(clipId=midi_source, jobId=midi_job, downbeatIndex=2))
        h.edit('project.save')
        h.edit('project.open', dict(path=h.read()['projectPath']))
        reopened_audio = h.read('tempo.get_curve', dict(clipId=source))['curve']
        assert abs(reopened_audio['beats'][3]['seconds'] - beats[3]['seconds']) < 1e-9 and reopened_audio['downbeatIndex'] == 1
        reopened_midi = h.read('tempo.get_curve', dict(clipId=midi_source))['curve']
        assert reopened_midi['downbeatIndex'] == 2 and len(reopened_midi['beats']) == len(result['beats'])
        h.edit('midi.toggle_note', dict(clipId=midi_source, pitch=72, startBeat=1, lengthBeats=.25, velocity=90))
        stale_note = h.client.request('tempo.get_curve', dict(clipId=midi_source))
        assert not stale_note['ok'] and 'changed' in stale_note['error'], stale_note
        h.edit('edit.undo')
        h.edit('tempo.set', dict(beat=0, bpm=132))
        stale_tempo = h.client.request('tempo.get_curve', dict(clipId=midi_source))
        assert not stale_tempo['ok'] and 'changed' in stale_tempo['error'], stale_tempo
        h.edit('edit.undo')
        job = h.read('tempo.detect_curve', dict(clipId=source))['jobId']
        h.read('analysis.cancel', dict(jobId=job))
        assert h.read('jobs.get', dict(jobId=job))['result']['cancelled']
        return dict(defaultAutoAnalysis=False, manualBeatAndDownbeat=True, malformedCurvesRejected=True,
                    staleSourceRejected=True, saveReopenPreservesSignature=True, cancellation=True)


def recording(exe):
    script = dict(clock='playing', startBeat=0, events=[])
    for index in range(12):
        script['events'] += [dict(seconds=.25 + index * .5, kind='on', number=60,
                                 value=120 if index % 4 == 0 else 85),
                             dict(seconds=.4 + index * .5, kind='off', number=60, value=0)]
    rows = []
    with realtime_lock():
        for enabled in (False, True):
            with host(exe, inputs=True, midi_script=script) as h:
                assert h.read('tempo.settings')['autoAnalyzeRecording'] is False
                revision = h.read()['revision']
                h.read('tempo.settings_set', dict(autoAnalyzeRecording=enabled))
                assert h.read()['revision'] == revision
                track = h.edit('track.add', dict(kind='instrument', name='Free record'))['trackId']
                midi_input = next(device['id'] for device in h.read()['inputs'] if device['type'] == 'midi')
                h.edit('track.input', dict(trackId=track, inputId=midi_input))
                h.edit('track.arm', dict(trackId=track, enabled=True))
                h.edit('transport.record')
                wait_until(lambda: h.read()['positionSeconds'] >= 6.5, 'Recorded MIDI performance', timeout=12)
                h.edit('transport.stop')
                clips = h.track(track)['clips']
                assert len(clips) == 1 and len(clips[0]['notes']) == 12, clips
                tempo = h.read()['tempoMap']
                if enabled:
                    completed = wait_until(lambda: next((job for job in h.read()['jobs']
                        if (job.get('result') or {}).get('clipId') == clips[0]['id']), None), 'Automatic tempo job', timeout=15)
                    assert completed['result']['ok'] and len(completed['result']['beats']) == 12, completed
                else:
                    time.sleep(.35)
                    assert not h.read()['jobs'], h.read()['jobs']
                assert h.read()['tempoMap'] == tempo
                h.edit('project.save')
                h.edit('project.open', dict(path=h.read()['projectPath']))
                assert h.read('tempo.settings')['autoAnalyzeRecording'] is enabled
                rows.append(dict(enabled=enabled, recordingPreserved=True, automaticallyAnalyzed=enabled,
                                 automaticallyApplied=False, preferenceRetained=True))
    return rows


def ranges(exe):
    rows = []
    with host(exe) as h:
        kit = drum_kit(h)
        for rate in (22050, 44100, 48000, 96000):
            fixture = performance('accelerando', 'piano', kit, count=16, phase=1, rate=rate)
            fixture['audio'] = np.column_stack([fixture['audio'], fixture['audio'] * (-1 if rate == 48000 else .71)])
            track, source = add_audio(h, fixture, f'Stereo-{rate}', rate=rate, start=2)
            # Crop both sides while retaining every reference beat and its attack.
            h.edit('clip.resize', dict(clipId=source, startBeat=2.2,
                                      lengthBeats=fixture['duration'] * 2 - .4))
            reference = dict(fixture, times=fixture['times'] - .1)
            job, result = detect(h, source)
            row = score(reference, result)
            row.update(sampleRate=rate, channels=2, cropped=True, oppositePolarity=rate == 48000)
            rows.append(row)
            h.edit('track.delete', dict(trackId=track))
    return rows


def legacy_midi(exe):
    import xml.etree.ElementTree as xml
    with host(exe) as h:
        fixture = performance('rubato', 'piano', {}, count=16)
        source_track, source = add_audio(h, fixture, 'Tempo source', start=4)
        other_track, other = add_midi(h, fixture, 'Quantized legacy MIDI', start=8)
        loop_track = h.edit('track.add', dict(kind='instrument', name='Looped legacy MIDI'))['trackId']
        loop = h.edit('midi.add', dict(trackId=loop_track, startBeat=12, lengthBeats=16,
                                     notes=[dict(pitch=60 + i, velocity=90, startBeat=i, lengthBeats=.3) for i in range(4)]))['clipId']
        manifest = h.read()['projectPath']
        h.edit('project.new')
        edit_file = Path(manifest).parent / 'session.tracktionedit'
        tree = xml.parse(edit_file)
        midi = next(node for node in tree.iter('MIDICLIP') if node.get('id') == other)
        midi.find('QUANTISATION').set('type', '1 beat')
        xml.SubElement(midi.find('SEQUENCE'), 'CONTROL', dict(b='.37', type='64', val='16256'))
        repeated = next(node for node in tree.iter('MIDICLIP') if node.get('id') == loop)
        repeated.set('loopStartBeats', '0')
        repeated.set('loopLengthBeats', '4')
        tree.write(edit_file, encoding='utf-8', xml_declaration=True)
        h.edit('project.open', dict(path=manifest))
        original = clip_state(h, other)
        expected = sorted((note['pitch'], round(original['startBeat'] + note['startBeat']) / 2,
                           (round(original['startBeat'] + note['startBeat']) + note['lengthBeats']) / 2)
                          for note in original['notes'])
        loop_before = clip_state(h, loop)
        assert loop_before['looped'] and len(loop_before['sourceNotes']) == 4 and loop_before['loopLengthBeats'] == 4, loop_before
        loop_starts = [loop_before['startBeat'] + rep * 4 + note['startBeat']
                       for rep in range(4) for note in loop_before['sourceNotes']]
        loop_ends = [start + note['lengthBeats']
                     for start, note in zip(loop_starts, loop_before['sourceNotes'] * 4)]
        loop_times = sorted((a['seconds'], b['seconds']) for a, b in zip(convert(h, loop_starts), convert(h, loop_ends)))
        job, result = detect(h, source)
        h.edit('tempo.adapt_to_clip', dict(clipId=source, jobId=job))
        after = clip_state(h, other)
        actual = sorted((note['pitch'], begin, end) for note, (begin, end) in zip(after['notes'], midi_seconds(h, other)))
        assert np.max(np.abs(np.array(expected) - np.array(actual))) < 1e-9, (expected, actual)
        assert not clip_state(h, loop)['looped'] and len(clip_state(h, loop)['notes']) == 16
        repeated_times = sorted(midi_seconds(h, loop))
        assert np.max(np.abs(np.array(loop_times) - np.array(repeated_times))) < 1e-9
        h.edit('edit.undo')
        assert clip_state(h, loop)['looped']
        assert stable(clip_state(h, other)['notes']) == stable(original['notes'])
        h.edit('edit.redo')
        h.edit('project.save')
        tree = xml.parse(edit_file)
        saved = next(node for node in tree.iter('MIDICLIP') if node.get('id') == other)
        assert saved.find('QUANTISATION').get('type', '') in ('', '(none)')
        control = saved.find('SEQUENCE/CONTROL')
        absolute = after['startBeat'] - after['offsetBeats'] + float(control.get('b'))
        assert abs(convert(h, [absolute])[0]['seconds'] - original['startSeconds']) < 1e-9
        assert control.get('val') == '16256'
        h.edit('project.open', dict(path=manifest))
        assert not clip_state(h, loop)['looped']
        return dict(quantizedMidiTimingErrorSamples=0, loopedMidiTimingErrorSamples=0,
                    controllerTimingErrorSamples=0, undoRedoSaveReopen=True)


def performance_gate(exe):
    with realtime_lock() as lock, host(exe, inputs=True, audio_config={}) as h:
        kit = drum_kit(h)
        fixture = performance('rubato', 'drums', kit, count=112)
        fixture['audio'] = np.pad(fixture['audio'][:48000 * 60], (0, max(0, 48000 * 60 - len(fixture['audio']))))
        fixture['duration'] = 60
        track, clip = add_audio(h, fixture, 'One minute')

        def callback_metrics():
            sample = h.metrics()
            return sample if {'callbackOverruns', 'frames'} <= sample.keys() else None

        h.edit('transport.play')
        before = wait_until(callback_metrics, 'Callback metrics before analysis')
        started = time.perf_counter()
        job, result = detect(h, clip)
        wall = time.perf_counter() - started
        after = wait_until(callback_metrics, 'Callback metrics after analysis')
        h.edit('transport.stop')
        overruns = after['callbackOverruns'] - before['callbackOverruns']
        assert result['elapsedSeconds'] <= 3 and wall <= 3, (result, wall)
        assert overruns == 0, (before, after)
        assert after['frames'] > before['frames'], (before, after)
        return dict(audioSeconds=60, workerSeconds=result['elapsedSeconds'], wallSeconds=wall,
                    callbackOverruns=overruns, framesAdvanced=after['frames'] - before['frames'], lock=lock)


def ui_node(exe):
    result = subprocess.run(
        ['node', str(ROOT / 'ui/tests/smart-tempo.mjs'), '--exe', str(exe)],
        cwd=ROOT, capture_output=True, text=True, encoding='utf8', errors='replace',
    )
    log = ROOT / '.runtime/smart-tempo-ui-node.log'
    log.write_text(result.stdout + result.stderr, encoding='utf8')
    assert result.returncode == 0, log.read_text(encoding='utf8')[-2000:]
    lines = [line.strip() for line in result.stdout.splitlines() if line.strip().startswith('{')]
    assert lines, result.stdout
    return json.loads(lines[-1])


def ui(exe):
    from test_builtin_production_ui import production_host
    with production_host(exe, 'smart-tempo', harness='smart_tempo_ui_harness.ts') as (h, config, result, ready, done, assets):
        assert done.wait(150), ('Smart Tempo UI timed out', str(h.workspace))
        assert result.get('ok'), result
        return dict(result, deployedAssetSha256=assets, evidence=str(h.workspace))


def mcp(exe):
    import asyncio
    sys.path.insert(0, str(ROOT / 'ai'))
    import mcp_server as server

    async def run():
        with host(exe) as h:
            server.host = h.client
            tools = {tool.name: tool for tool in await server.mcp.list_tools()}
            names = ('tempo.detect_curve', 'tempo.adapt_to_clip', 'tempo.conform_clip')
            assert all(name in tools for name in names)
            assert tools[names[0]].annotations.readOnlyHint
            kit = drum_kit(h)
            fixture = performance('rubato', 'piano', kit, count=12)
            track, clip = add_midi(h, fixture)
            detected = server.detect_tempo_curve(clip)
            result = wait_for_job(h.client, detected['jobId'])
            assert result['ok']
            applied = server.adapt_tempo_to_clip(clip, detected['jobId'])
            assert applied['result']['beatCount'] == 12, applied
            h.edit('edit.undo')
            conformed = server.conform_tempo_clip(clip, detected['jobId'])
            assert conformed['result']['beatCount'] == 12, conformed
            return dict(names=names, schemas=True, nativeDetectionAdaptConform=True)
    return asyncio.run(run())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--section', '--only', dest='section', default='all')
    parser.add_argument('--skip-webview', action='store_true')
    parser.add_argument('--report', type=Path, default=REPORT)
    args = parser.parse_args()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    cases = dict(detection=detection, contracts=contracts, ranges=ranges, legacy_midi=legacy_midi, recording=recording, editing=editing, conform=conform,
                 performance=performance_gate, mcp=mcp, ui_node=ui_node)
    if not args.skip_webview:
        cases['ui'] = ui
    unverified = ['真实录音', '真实演奏的听感']
    if args.skip_webview:
        unverified.append('WebView2 嵌入窗口交互（受隔离桌面边界限制跳过，已由 ui_node 原生宿主组件回归覆盖）')
    report = dict(passed=False, completeSuite=args.section == 'all' and not args.skip_webview,
                  skippedWebview=args.skip_webview,
                  selectedCases=list(cases) if args.section == 'all' else args.section.split(','),
                  executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                  thresholds=dict(beatMedianMs=10, beatP95Ms=25, downbeatAccuracy=.95, barErrorMs=15,
                                  conformGridMs=10, otherPositionErrorSamples=0, minuteSeconds=3, callbackOverruns=0),
                  corpus='Native synthesized 909 drum kit and harmonic piano synthesis with known onset times',
                  cases={}, unverified=unverified)
    for name in cases if args.section == 'all' else args.section.split(','):
        print('START smart-tempo', name, flush=True)
        try:
            report['cases'][name] = dict(passed=True, metrics=cases[name](args.exe))
        except Exception:
            report['cases'][name] = dict(passed=False, error=traceback.format_exc())
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE smart-tempo', name, report['cases'][name]['passed'], flush=True)
        if not report['cases'][name]['passed']:
            print(report['cases'][name]['error'], flush=True)
            break
    report['passed'] = all(case['passed'] for case in report['cases'].values())
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

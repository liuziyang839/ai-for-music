"""Stage-A numerical and normal-host pitch editing acceptance with synthetic audio."""
from __future__ import annotations
import argparse
from contextlib import contextmanager
import copy
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time
import traceback
import uuid
import zipfile
from test_pitch_engines import ROOT, BENCH, np, synth_vowel, read_audio, write_audio, pitch_frequency, envelope_observation
from test_v3 import native_host, wait_until
from test_pdc import capture_blocks, metrics, offline
EXE = ROOT / 'app/AIForMusic.exe'
OWNED: list[Path] = []

class GateError(AssertionError):

    def __init__(self, message, measurements):
        super().__init__(message)
        self.measurements = measurements

def gate(condition, message, measurements):
    if not condition:
        raise GateError(message, measurements)

def folder():
    path = ROOT / '.runtime' / ('pitch-edit-' + uuid.uuid4().hex[:10])
    path.mkdir()
    OWNED.append(path)
    return path

@contextmanager
def host(inputs=False):
    with native_host(EXE, inputs=inputs, audio_config={} if inputs else None) as h:
        OWNED.append(h.workspace)
        try:
            yield h
        finally:
            try:
                for status in h.read().get('jobs', []):
                    if status.get('kind') == 'pitch' and status.get('running'):
                        h.read('pitch.cancel', {'jobId': status['jobId']})
            except Exception:
                pass

def bench(directory, audio, rate=48000, **params):
    key = uuid.uuid4().hex[:8]
    source, output = (directory / f'{key}-in.wav', directory / f'{key}-out.wav')
    write_audio(source, rate, audio)
    report = directory / f'{key}-metadata.json'
    request = dict(input=str(source), output=str(output), report=str(report), engine='hybrid', **params)
    path = directory / f'{key}-request.json'
    path.write_text(json.dumps(request), encoding='utf8')
    ran = subprocess.run([str(BENCH), str(path)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    (directory / f'{key}.log').write_bytes(ran.stdout)
    assert ran.returncode == 0, ran.stdout.decode(errors='replace')
    return (read_audio(output)[1], json.loads(report.read_text(encoding='utf8')))

def fixture(rate=48000):
    reference = [dict(first=0.2, end=1.7, midi=45.15, vowel='a'), dict(first=2.05, end=3.55, midi=46.25, vowel='e'), dict(first=4.05, end=5.55, midi=50.12, vowel='u')]
    audio = np.zeros(rate * 7, dtype=np.float32)
    for row in reference:
        start, end = (round(row['first'] * rate), round(row['end'] * rate))
        audio[start:end] = synth_vowel(rate, 440 * 2 ** ((row['midi'] - 69) / 12), row['vowel'], seconds=(end - start) / rate) * 0.1
    noise = np.random.default_rng(734105)
    for first, end in [(1.78, 1.94), (3.7, 3.9)]:
        audio[round(first * rate):round(end * rate)] = noise.normal(0, 0.003, round((end - first) * rate)).astype(np.float32)
    return (audio, reference)

def detection_and_edits():
    directory = folder()
    audio, reference = fixture()
    _, info = bench(directory, audio, operation='detect')
    model = info['model']
    blobs = model['blobs']
    measured = dict(model=model, reference=reference, noteCount=len(blobs))
    gate(len(blobs) == len(reference), 'Detected blob count', measured)
    starts = [abs(b['first'] - r['first']) for b, r in zip(blobs, reference)]
    ends = [abs(b['end'] - r['end']) for b, r in zip(blobs, reference)]
    pitch_errors = [abs(b['centre'] - r['midi']) * 100 for b, r in zip(blobs, reference)]
    measured.update(startErrorsSeconds=starts, endErrorsSeconds=ends, centreErrorsCents=pitch_errors)
    gate(max(starts + ends) <= 0.03 and np.mean(pitch_errors) <= 10, 'Detection timing and pitch gates', measured)
    edited = copy.deepcopy(model)
    edited['blobs'][0]['transpose'] = 2
    output, _ = bench(directory, audio, model=edited)
    b = blobs[0]
    first, end = (round(b['first'] * 48000), round(b['end'] * 48000))
    before = pitch_frequency(audio[first:end], 48000, 110)
    after = pitch_frequency(output[first:end], 48000, before * 2 ** (2 / 12))
    cents = abs(1200 * np.log2(after / (before * 2 ** (2 / 12))))
    ep0 = envelope_observation(audio[first:end], 48000, before, 'a')[0]
    ep1 = envelope_observation(output[first:end], 48000, after, 'a')[0]
    formants = np.abs(ep1 / ep0 - 1)
    untouched = np.array_equal(audio[:first], output[:first]) and np.array_equal(audio[end:], output[end:])
    bypass, _ = bench(directory, audio, model=model)
    measured.update(transposeErrorCents=float(cents), formantChanges=formants.tolist(), untouchedExact=untouched, resetExact=np.array_equal(bypass, audio))
    gate(cents <= 5 and max(formants) < 0.05 and untouched and measured['resetExact'], 'Pitch, formant, untouched and reset gates', measured)
    return measured

def quantization():
    directory = folder()
    audio, reference = fixture()
    _, info = bench(directory, audio, operation='detect')
    original = info['model']
    scale = [pitch for pitch in range(128) if pitch % 12 in {0, 2, 4, 5, 7, 9, 11}]
    results = {}
    for strength in [1.0, 0.5]:
        model = copy.deepcopy(original)
        for b in model['blobs']:
            b['quantize'] = strength
            b['quantizeShift'] = min(scale, key=lambda pitch: abs(pitch - b['centre'])) - b['centre']
        output, _ = bench(directory, audio, model=model)
        rows = []
        for b, r in zip(model['blobs'], reference):
            first, end = (round(b['first'] * 48000), round(b['end'] * 48000))
            target = min(scale, key=lambda pitch: abs(pitch - b['centre']))
            expected = 440 * 2 ** ((target - 69) / 12)
            actual = pitch_frequency(output[first:end], 48000, expected)
            source = pitch_frequency(audio[first:end], 48000, expected)
            rows.append(dict(errorCents=float(1200 * np.log2(actual / expected)), appliedCents=float(1200 * np.log2(actual / source))))
        results[str(strength)] = rows
    maximum = max((abs(r['errorCents']) for r in results['1.0']))
    half_errors = [abs(a['appliedCents'] * 0.5 - b['appliedCents']) for a, b in zip(results['1.0'], results['0.5'])]
    measured = dict(results=results, maximumCentreErrorCents=maximum, halfCorrectionErrorsCents=half_errors)
    gate(maximum <= 5 and max(half_errors) <= 1, 'Full and half quantization', measured)
    return measured

def pitch_trace(audio, rate=48000, expected=110.0):
    half = round(0.06 * rate)
    size = 1 << int(np.ceil(np.log2(half * 16)))
    bins = np.fft.rfftfreq(size, 1 / rate)
    band = (bins > expected * 0.9) & (bins < expected * 1.1)
    values = []
    for centre in range(round(0.4 * rate), len(audio) - round(0.4 * rate), round(0.02 * rate)):
        window = audio[centre - half:centre + half] * np.hanning(2 * half)
        power = abs(np.fft.rfft(window, size)) ** 2
        values.append(1200 * np.log2(np.sum(bins[band] * power[band]) / np.sum(power[band]) / expected))
    return np.asarray(values)

def modulation_and_formants():
    directory = folder()
    rows = {}
    for name, parameters, edit in [('drift', dict(drift=60), dict(drift=0.5)), ('vibrato', dict(vibrato=25), dict(vibrato=0.5))]:
        audio = synth_vowel(48000, 110, seconds=3.2, **parameters)
        _, info = bench(directory, audio, operation='detect')
        model = info['model']
        assert len(model['blobs']) == 1, model
        model['blobs'][0].update(edit)
        output, _ = bench(directory, audio, model=model)
        before, after = (float(np.std(pitch_trace(audio))), float(np.std(pitch_trace(output))))
        rows[name] = dict(sourceStdCents=before, outputStdCents=after, ratio=after / before)
    audio = synth_vowel(48000, 110)
    output, _ = bench(directory, audio, semitones=0, formantSemitones=float(12 * np.log2(1.1)))
    before = envelope_observation(audio, 48000, pitch_frequency(audio, 48000, 110), 'a')[0]
    after = envelope_observation(output, 48000, pitch_frequency(output, 48000, 110), 'a')[0]
    rows['formantShift'] = dict(knownFactor=1.1, measuredChanges=(after / before - 1).tolist())
    gate(all((abs(rows[k]['ratio'] - 0.5) <= 0.05 for k in ['drift', 'vibrato'])), 'Drift and vibrato proportional reduction', rows)
    gate(max(abs(after / before - 1.1)) < 0.025, 'Grain-resampling formant shift', rows)
    return rows

def routing_and_consonants():
    directory = folder()
    rate = 48000
    source = np.concatenate([synth_vowel(rate, 110, seconds=1), np.random.default_rng(19).normal(0, 0.02, rate // 3).astype(np.float32), synth_vowel(rate, 147, seconds=1)])
    output, info = bench(directory, source, semitones=2)
    first, end = (round(1.08 * rate), round(1.25 * rate))
    result = dict(mono=info['diagnostics'], unvoicedSamplesExact=np.array_equal(source[first:end], output[first:end]))
    t = np.arange(rate * 2.4) / rate
    chord = sum((np.sin(2 * np.pi * f * t) for f in [110.0, 146.83, 185.0])) / 20
    _, chord_info = bench(directory, chord.astype(np.float32), semitones=2)
    noisy = synth_vowel(rate, 110) + np.random.default_rng(23).normal(0, 0.1, round(rate * 2.4))
    _, noise_info = bench(directory, noisy.astype(np.float32), semitones=2)
    result.update(polyphonic=chord_info['diagnostics'], noisy=noise_info['diagnostics'])
    gate(result['mono']['selectedEngine'] == 'psola' and result['unvoicedSamplesExact'] and (result['polyphonic']['selectedEngine'] == 'rubberband') and (result['noisy']['selectedEngine'] == 'rubberband'), 'Material routing and consonants', result)
    return result

def time_edit():
    directory = folder()
    audio, _ = fixture()
    _, info = bench(directory, audio, operation='detect')
    model = info['model']
    blob = model['blobs'][0]
    for point in blob['time']:
        point['target'] = 0.45 + (point['source'] - blob['first']) * 0.9
    output, _ = bench(directory, audio, model=model)
    target_first, target_end = (blob['time'][0]['target'], blob['time'][-1]['target'])
    window = output[round((target_first - 0.03) * 48000):round((target_end + 0.03) * 48000)]
    envelope = np.convolve(abs(window), np.ones(96) / 96, mode='same')
    onset = np.flatnonzero(envelope > max(envelope) * 0.03)[0] / 48000 + target_first - 0.03
    actual = pitch_frequency(output[round(target_first * 48000):round(target_end * 48000)], 48000, 110)
    source = pitch_frequency(audio[round(blob['first'] * 48000):round(blob['end'] * 48000)], 48000, 110)
    result = dict(expectedStartSeconds=target_first, observedStartSeconds=float(onset), onsetErrorSeconds=abs(onset - target_first), pitchErrorCents=float(abs(1200 * np.log2(actual / source))))
    gate(result['onsetErrorSeconds'] <= 0.005 and result['pitchErrorCents'] <= 5, 'Time placement and preserved pitch', result)
    return result


def rubberband_curves():
    directory = folder()
    clean = synth_vowel(48000, 110.)
    _, info = bench(directory, clean, operation='detect')
    original = info['model']
    noise = np.random.default_rng(1452).normal(0, 1, len(clean))
    bins = np.fft.rfftfreq(len(noise), 1 / 48000)
    spectrum = np.fft.rfft(noise)
    spectrum[(bins < 4000) | (bins > 8000)] = 0
    noise = np.fft.irfft(spectrum, len(noise))
    noisy = (clean + noise * .08 / np.std(noise)).astype(np.float32)
    measurements = {}
    for name in ['constant', 'varying']:
        model = copy.deepcopy(original)
        blob = model['blobs'][0]
        if name == 'constant':
            blob['transpose'] = 2
        else:
            for point in blob['curve']:
                point['baseMidi'] = point['nativeMidi'] + (2 if point['seconds'] < 1.2 else -1)
            blob['centre'] = sum(point['baseMidi'] for point in blob['curve']) / len(blob['curve'])
        output, metadata = bench(directory, noisy, model=model)
        regions = metadata['diagnostics']['regions']
        assert regions and all(region['selectedEngine'] == 'rubberband' for region in regions), regions
        errors = []
        for first, end, semitones in [(0, 1.1, 2), (1.3, 2.4, 2 if name == 'constant' else -1)]:
            expected = 110 * 2 ** (semitones / 12)
            actual = pitch_frequency(output[round(first * 48000):round(end * 48000)], 48000, expected)
            errors.append(float(1200 * np.log2(actual / expected)))
        measurements[name] = dict(pitchErrorsCents=errors, frames=len(output), regions=regions)
    gate(all(abs(error) <= 5 for row in measurements.values() for error in row['pitchErrorsCents']),
         'Rubber Band honors constant and varying saved pitch curves', measurements)
    return measurements

def finish(h, method, params):
    started = h.edit(method, params)
    if 'jobId' not in started:
        return started
    status = wait_until(lambda: s if not (s := h.read('jobs.get', {'jobId': started['jobId']}))['running'] else None, 'Pitch worker timed out', timeout=120)
    assert status['result'].get('ok'), status
    return status['result']

def setup(h):
    audio, reference = fixture()
    path = h.workspace / 'vocal.wav'
    write_audio(path, 48000, audio)
    track = h.edit('track.add', {'kind': 'audio', 'name': 'Vocal pitch'})['trackId']
    h.edit('track.gain', {'trackId': track, 'db': 0})
    h.edit('track.gain', {'trackId': 'master', 'db': 0})
    clip = h.edit('audio.import', {'trackId': track, 'path': str(path), 'startBeat': 0})['clipId']
    finish(h, 'pitch.analyze', {'clipId': clip})
    return (clip, audio, reference)

def host_workflow():
    with host() as h:
        clip, audio, _ = setup(h)
        original = h.read('pitch.get', {'clipId': clip})
        blob = original['model']['blobs'][0]
        source = Path(original['sourcePath'])
        source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        finish(h, 'pitch.edit', {'clipId': clip, 'blobIds': [blob['id']], 'transposeCents': 200})
        edited = h.read('pitch.get', {'clipId': clip})
        rate, cache = read_audio(edited['playbackPath'])
        h.edit('edit.undo')
        undone = h.read('pitch.get', {'clipId': clip})
        gate(undone['model'] == original['model'] and undone['playbackPath'] == original['playbackPath'], 'One edit produces one undo step', dict(original=original, undone=undone))
        h.edit('edit.redo')
        redone = h.read('pitch.get', {'clipId': clip})
        assert redone['model'] == edited['model'] and redone['playbackPath'] == edited['playbackPath']
        h.edit('project.key', {'root': 0, 'mode': 'major'})
        finish(h, 'pitch.quantize', {'clipId': clip, 'strength': 0.5})
        quantized = h.read('pitch.get', {'clipId': clip})
        assert all((b['quantize'] == 0.5 for b in quantized['model']['blobs']))
        allowed = [pitch for pitch in range(128) if pitch % 12 in {0, 2, 4, 5, 7, 9, 11}]
        for b in quantized['model']['blobs']:
            centre = b['centre'] + b['transpose']
            expected_shift = min(allowed, key=lambda pitch: abs(pitch - centre)) - centre
            assert abs(b['quantizeShift'] - expected_shift) < 1e-10
        finish(h, 'pitch.reset', {'clipId': clip})
        reset = h.read('pitch.get', {'clipId': clip})
        assert reset['playbackPath'] == original['playbackPath']
        assert np.array_equal(read_audio(reset['playbackPath'])[1], audio)
        finish(h, 'pitch.split', {'clipId': clip, 'blobId': blob['id'], 'sourceSeconds': (blob['first'] + blob['end']) / 2})
        split = h.read('pitch.get', {'clipId': clip})
        assert len(split['model']['blobs']) == 4
        finish(h, 'pitch.merge', {'clipId': clip, 'blobIds': [b['id'] for b in split['model']['blobs'][:2]]})
        assert len(h.read('pitch.get', {'clipId': clip})['model']['blobs']) == 3
        # Several notes, each its own transpose, in one edit (a group drag or a scale/chord snap in the editor).
        merged = h.read('pitch.get', {'clipId': clip})['model']['blobs']
        wanted = {merged[0]['id']: 150, merged[1]['id']: -250}
        finish(h, 'pitch.edit', {'clipId': clip, 'blobIds': list(wanted), 'transposeCentsById': wanted})
        moved = {b['id']: b['transpose'] for b in h.read('pitch.get', {'clipId': clip})['model']['blobs']}
        gate(all(abs(moved[i] - c / 100) < 1e-9 for i, c in wanted.items()), 'Per-note transposes land in one edit', moved)
        h.edit('edit.undo')
        back = {b['id']: b['transpose'] for b in h.read('pitch.get', {'clipId': clip})['model']['blobs']}
        gate(all(abs(back[i]) < 1e-9 for i in wanted), 'One undo step takes back every per-note transpose', back)
        finish(h, 'pitch.edit', {'clipId': clip, 'blobIds': [blob['id']], 'transposeCents': 200})
        edited = h.read('pitch.get', {'clipId': clip})
        cache = read_audio(edited['playbackPath'])[1]
        playback = np.asarray(offline(h, end=14)[0])
        playback_error = float(np.max(abs(playback - cache)))
        gate(playback_error < 10 ** (-80 / 20), 'Solidified cache matches playback render', {'maximumSampleError': playback_error})
        manifest = h.edit('project.save')['path'] + '/project.aimusic'
        h.edit('project.open', {'path': manifest})
        reopened = h.read('pitch.get', {'clipId': clip})
        assert reopened['model'] == edited['model'] and np.array_equal(read_audio(reopened['playbackPath'])[1], cache)
        bounced = finish(h, 'pitch.bounce', {'clipId': clip})
        bounce = h.read('pitch.get', {'clipId': clip})
        equal = np.array_equal(read_audio(bounced['path'])[1], cache)
        assert equal and (not bounce['model'])
        h.edit('edit.undo')
        assert h.read('pitch.get', {'clipId': clip})['model'] == edited['model']
        before = h.read('pitch.get', {'clipId': clip})
        rejected = h.client.request('pitch.edit', {'clipId': clip, 'blobIds': [blob['id']], 'targetFirstSeconds': 2.2, 'targetEndSeconds': 3.4}, expected_revision=h.read()['revision'])
        assert not rejected['ok'] and h.read('pitch.get', {'clipId': clip})['model'] == before['model']
        return dict(oneStepUndo=True, redoExact=True, saveReopenExact=True, bounceSampleExact=equal, resetSampleExact=True, splitMerge=True, scaleCommand=True, invalidTimeAtomic=True, originalFileUnchanged=source_hash == hashlib.sha256(source.read_bytes()).hexdigest(), cachePlaybackMaximumSampleError=playback_error, cacheFrames=len(cache), sampleRate=rate, workspace=str(h.workspace))


def cache_recovery():
    with host() as h:
        path = h.workspace / 'long-vocal.wav'
        audio = synth_vowel(48000, 110, seconds=32.) * .1
        write_audio(path, 48000, audio)
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Cache recovery'})['trackId']
        clip = h.edit('audio.import', {'trackId': track, 'path': str(path), 'startBeat': 0})['clipId']
        finish(h, 'pitch.analyze', {'clipId': clip})
        original = h.read('pitch.get', {'clipId': clip})
        blob_id = original['model']['blobs'][0]['id']
        started = h.edit('pitch.edit', {'clipId': clip, 'blobIds': [blob_id], 'transposeCents': 200})
        pending_at_save = h.read('pitch.get', {'clipId': clip})['pending']
        manifest = h.edit('project.save')['path'] + '/project.aimusic'
        h.edit('project.open', {'path': manifest})
        reopened = wait_until(lambda: (state if (state := h.read('pitch.get', {'clipId': clip}))['ready'] else None), 'Reopened pending cache resumes', timeout=90)
        assert reopened['model']['blobs'][0]['transpose'] == 2
        assert pending_at_save, 'Fixture must save while the background render is pending'
        expected = read_audio(reopened['playbackPath'])[1]
        cache = Path(reopened['playbackPath'])
        assert cache.resolve().is_relative_to(h.workspace.resolve())
        cache.unlink()
        h.edit('project.open', {'path': manifest})
        recovered = wait_until(lambda: (state if (state := h.read('pitch.get', {'clipId': clip}))['ready'] else None), 'Missing cache rebuilt', timeout=90)
        assert np.array_equal(read_audio(recovered['playbackPath'])[1], expected)
        first = h.edit('pitch.edit', {'clipId': clip, 'blobIds': [blob_id], 'transposeCents': 100})
        second = h.edit('pitch.edit', {'clipId': clip, 'blobIds': [blob_id], 'transposeCents': 300})
        for request in [first, second]:
            status = wait_until(lambda: (value if not (value := h.read('jobs.get', request))['running'] else None), 'Concurrent cache render', timeout=90)
            assert status['result']['ok'], status
        latest = h.read('pitch.get', {'clipId': clip})
        assert latest['ready'] and latest['model']['blobs'][0]['transpose'] == 3
        latest_audio = read_audio(latest['playbackPath'])[1]
        h.edit('edit.undo')
        undone = h.read('pitch.get', {'clipId': clip})
        gate(undone['ready'] and undone['model']['blobs'][0]['transpose'] == 1,
             'Concurrent publication preserves undo cache identity', {'undone': undone, 'latest': latest})
        h.edit('edit.redo')
        assert np.array_equal(read_audio(h.read('pitch.get', {'clipId': clip})['playbackPath'])[1], latest_audio)
        cancelled = h.edit('pitch.edit', {'clipId': clip, 'blobIds': [blob_id], 'transposeCents': 400})
        h.read('pitch.cancel', cancelled)
        cancelled_status = h.read('jobs.get', cancelled)
        assert not cancelled_status['running'] and cancelled_status['result']['cancelled']
        finish(h, 'pitch.render', {'clipId': clip})
        assert h.read('pitch.get', {'clipId': clip})['ready']
        copy_path = h.workspace / 'Copied pitch project'
        h.edit('project.save_as', {'path': str(copy_path)})
        copied = h.read('pitch.get', {'clipId': clip})
        assert copied['ready'] and Path(copied['playbackPath']).is_relative_to(copy_path)
        source = Path(copied['sourcePath'])
        assert source.resolve().is_relative_to(h.workspace.resolve())
        rate, changed = read_audio(source)
        changed[len(changed) // 2] += .001
        write_audio(source, rate, changed)
        invalidated = wait_until(lambda: (state if not (state := h.read('pitch.get', {'clipId': clip}))['ready'] and state['error'] else None), 'Changed source invalidates cache', timeout=5)
        wait_until(lambda: h.read('pitch.get', {'clipId': clip})['playbackPath'] == str(source), 'Invalidated cache leaves playback', timeout=5)
        finish(h, 'pitch.analyze', {'clipId': clip})
        assert h.read('pitch.get', {'clipId': clip})['ready']
        return dict(savedWhileRendering=pending_at_save, reopenResumes=True, missingCacheSampleExact=True,
                    concurrentLastEditWins=True, concurrentUndoRedo=True, cancelAndRetry=True,
                    copiedProjectCacheReady=True, changedSourceInvalidated=True, reanalysisRestoresOriginal=True)

def realtime():
    with host(inputs=True) as h:
        clip, _, _ = setup(h)
        state = h.read('pitch.get', {'clipId': clip})
        blob = state['model']['blobs'][0]
        finish(h, 'pitch.edit', {'clipId': clip, 'blobIds': [blob['id']], 'transposeCents': 200})
        expected = np.asarray(offline(h, end=14)[0])
        h.edit('transport.seek', {'seconds': 0})
        first = metrics(h)['frames'] + 480
        before_overruns = metrics(h)['callbackOverruns']
        h.edit('transport.play')
        wait_until(lambda: metrics(h)['frames'] > first + 7.2 * 48000, 'Realtime pitch playback', timeout=15)
        h.edit('transport.stop')
        time.sleep(0.15)
        blocks = [b for b in capture_blocks(h, first) if b[3]]
        errors = []
        latencies = []
        observed = []
        driver = metrics(h)['outputLatencySamples']
        for b in blocks:
            timeline = b[1] - b[2] - driver
            if timeline < round(0.1 * 48000) or timeline + 480 >= len(expected):
                continue
            values = np.asarray(b[4::2])
            errors.extend(values - expected[timeline:timeline + 480])
            latencies.append(b[2])
            observed.extend(values)
        rms_error = float(np.sqrt(np.mean(np.asarray(errors) ** 2))) if errors else 1.0
        equality_db = 20 * np.log10(max(rms_error, 1e-30))
        h.edit('transport.loop', {'enabled': True, 'startBeat': 0, 'endBeat': 14})
        h.edit('transport.play')
        transition_first = metrics(h)['frames'] + 480
        for cents in [0, 100, 200, -100, 0]:
            finish(h, 'pitch.edit', {'clipId': clip, 'blobIds': [blob['id']], 'transposeCents': cents})
            time.sleep(0.12)
        h.edit('transport.stop')
        time.sleep(0.1)
        transitions = [b for b in capture_blocks(h, transition_first) if b[3]]
        signal = np.concatenate([np.asarray(b[4::2]) for b in transitions]) if transitions else np.asarray([1.0, -1.0])
        result = dict(extraLatencySamples=max(latencies, default=-1), realtimeOfflineErrorDbFS=float(equality_db), observedSamples=len(errors), maximumSampleStep=float(np.max(abs(np.diff(signal)))), maximumPeak=float(np.max(abs(signal))), finite=bool(np.all(np.isfinite(signal))), callbackOverruns=metrics(h)['callbackOverruns'] - before_overruns, captureOverflows=metrics(h)['captureOverflows'], workspace=str(h.workspace))
        gate(result['extraLatencySamples'] == 0 and equality_db < -80 and (len(errors) > 48000) and (result['maximumSampleStep'] < 0.02) and (result['maximumPeak'] < 0.051) and result['finite'] and (result['callbackOverruns'] == 0) and (result['captureOverflows'] == 0), 'Cached latency, solidified/live equality and editing continuity', result)
        return result

def production_ui():
    from test_builtin_production_ui import production_host
    with production_host(EXE, 'pitch', harness='pitch_ui_harness.ts') as (h, config, result, ready, done, assets):
        OWNED.append(h.workspace)
        assert done.wait(180), 'Production pitch UI timed out'
        gate(result.get('ok'), 'Production pitch UI', result)
        return dict(result, deployedAssetSha256=assets)
CASES = {'detection_edits': detection_and_edits, 'quantization': quantization, 'modulation_formants': modulation_and_formants, 'routing_consonants': routing_and_consonants, 'time': time_edit, 'rubberband_curves': rubberband_curves, 'host': host_workflow, 'cache_recovery': cache_recovery, 'realtime': realtime, 'production_ui': production_ui}

from realtime_lock import realtime_suite


@realtime_suite('realtime')
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/pitch-A.json')
    parser.add_argument('--only')
    args = parser.parse_args()
    report = dict(executableSha256=hashlib.sha256(EXE.read_bytes()).hexdigest(), benchSha256=hashlib.sha256(BENCH.read_bytes()).hexdigest(), cases={}, passed=False)
    try:
        for name, function in CASES.items():
            if args.only and name not in args.only.split(','):
                continue
            print('START', name, flush=True)
            start = time.monotonic()
            try:
                result = dict(passed=True, measurements=function())
            except Exception as error:
                result = dict(passed=False, error=str(error), measurements=getattr(error, 'measurements', {}), traceback=traceback.format_exc())
            result['seconds'] = time.monotonic() - start
            report['cases'][name] = result
            report['passed'] = all((r['passed'] for r in report['cases'].values()))
            args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='utf8')
            print('DONE', name, result['passed'], flush=True)
    finally:
        archive = args.report.with_suffix('.zip')
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as zipped:
            for directory in OWNED:
                for path in directory.rglob('*'):
                    if path.is_file() and path.suffix.lower() in ['.wav', '.json', '.log', '.blocks', '.tracktionedit', '.aimusic']:
                        zipped.write(path, str(Path(directory.name) / path.relative_to(directory)))
        failures = []
        for directory in OWNED:
            try:
                assert directory.resolve().is_relative_to((ROOT / '.runtime').resolve())
                shutil.rmtree(directory)
            except Exception as error:
                failures.append(dict(path=str(directory), error=str(error)))
        report['cleanup'] = dict(ownedDirectories=len(OWNED), failures=failures, evidence=str(archive))
        report['passed'] &= not failures
        args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='utf8')
    return 0 if report['passed'] else 1
if __name__ == '__main__':
    raise SystemExit(main())

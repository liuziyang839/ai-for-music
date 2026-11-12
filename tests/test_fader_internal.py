"""Absolute gain-application latency on release hosts, using only host QPC.

The original 60 Hz output/1600-frame checks remain in test_fader_live.py and
test_vca.py. This collector samples every update without catch-up/coalescing.
"""
import argparse
import hashlib
import json
from pathlib import Path
import time
import traceback

from test_v3 import ROOT, native_host, wait_until
from realtime_latency import observations, absolute_gate


def collect_case(exe, source):
    from test_fader_live import setup_signal, live, target
    from test_pdc import metrics
    assert source in ('fader', 'vca')
    with native_host(exe, inputs=True, test_latency=True, audio_config={}) as host:
        track = setup_signal(host)
        if source == 'vca':
            track = host.edit('vca.create', {'name': 'Internal VCA', 'trackIds': [track]})['vcaId']
            time.sleep(.2)
        destination = target(track) if source == 'fader' else {'method': 'vca.gain', 'params': {'vcaId': track}}
        revision = host.read()['revision']
        gesture = 'internal-'+source
        live(host, gesture, 'begin', destination, revision=revision)
        host.read('test.realtime.start', {'trackId': track})
        before = metrics(host)
        expected = []
        capture = None
        for index in range(120):
            time.sleep(((index*7+3) % 11)/1000)
            value = -24+(16+(index*37) % 112)/127*24
            expected.append(value)
            live(host, gesture, 'update', value=value, revision=revision)
            deadline = time.monotonic()+1
            while True:
                capture = host.read('test.realtime.get')
                assert capture['dropped'] == 0, capture
                if len(capture['updates']) == len(expected):
                    status = capture['updates'][-1]['status']
                    if status == 'applied': break
                    assert status != 'superseded', ('Internal update coalesced', capture)
                assert time.monotonic() < deadline, ('Missing internal application', capture)
                time.sleep(.002)
        values = observations(capture, source, expected)
        final_frame = capture['updates'][-1]['deviceBlockFrame']+capture['blockSizeSamples']
        wait_until(lambda: host.metrics().get('frames', 0) >= final_frame,
                   'Final application metrics were not published')
        after = metrics(host)
        result = dict(workspace=str(host.workspace), internalCapture=capture,
                      internalLatencyMs=values,
                      inputPacing='application acknowledgement and deterministic 0..10 ms phase dither; no catch-up',
                      callbackOverruns=after['callbackOverruns']-before['callbackOverruns'],
                      captureOverflows=after['captureOverflows'])
        try:
            result['internalDelayMs'] = absolute_gate(values, capture['sampleRate'], capture['blockSizeSamples'])
        except AssertionError as error:
            raise AssertionError('Absolute internal latency gate failed', result, error.args) from error
        assert result['callbackOverruns'] == result['captureOverflows'] == 0, result
        assert host.read()['revision'] == revision
        live(host, gesture, 'end', value=expected[-1], revision=revision)
        host.edit('transport.stop')
        return result


def measure_rounds(exe, source, destination=None):
    destination = destination or ROOT/'.runtime'/f'{source}-internal.json'
    report = dict(source=source, executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                  clock='host ingress to first gain application; JUCE QPC', rounds=[], passed=False)
    for index in range(10):
        row = dict(round=index+1, passed=False)
        report['rounds'].append(row)
        try:
            row['measurements'] = collect_case(exe, source)
            row['passed'] = True
        except Exception as error:
            from test_fader_live import failure_diagnostics
            row['error'] = traceback.format_exc()
            row['diagnostics'] = failure_diagnostics(error)
            destination.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
            raise
        destination.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        gate = row['measurements']['internalDelayMs']
        print('INTERNAL', source, index+1, 'median', gate['median'], 'p95', gate['p95'], flush=True)
    values = [v for row in report['rounds'] for v in row['measurements']['internalLatencyMs']]
    capture = report['rounds'][0]['measurements']['internalCapture']
    report['internalDelayMs'] = absolute_gate(values, capture['sampleRate'], capture['blockSizeSamples'])
    report['internalLatencyMs'] = values
    report['passed'] = True
    destination.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    return report


def guard(exe):
    from test_fader_live import live
    with native_host(exe, inputs=True, audio_config={}) as host:
        for method in ('test.realtime.start', 'test.realtime.get'):
            reply = host.client.request(method, {'trackId': 'missing'})
            assert not reply['ok'] and 'require' in reply['error'], reply
    with native_host(exe, inputs=True, test_latency=True, audio_config={}) as host:
        assert not host.client.request('test.realtime.get')['ok']
        track = host.edit('track.add', {'kind': 'audio', 'name': 'Probe guard'})['trackId']
        before = host.read()
        host.read('test.realtime.start', {'trackId': track})
        assert not host.client.request('test.realtime.start', {'trackId': track})['ok']
        for method, params in [('test.midi.capture', {}),
                               ('test.midi.inject', {'messages': [{'bytes': [176, 7, 64]}]})]:
            assert not host.client.request(method, params)['ok'], 'Release latency mode enabled MIDI injection'
        after = host.read()
        assert (after['revision'], after['undo'], after['redo']) == (before['revision'], before['undo'], before['redo'])
        # Replacement must release the retained parameter before destroying its Edit.
        host.edit('project.new')
        assert not host.client.request('test.realtime.get')['ok']
        controller = host.edit('vca.create', {'name': 'No audio members'})['vcaId']
        revision = host.read()['revision']
        destination = {'method': 'vca.gain', 'params': {'vcaId': controller}}
        live(host, 'empty-vca', 'begin', destination, revision=revision)
        host.read('test.realtime.start', {'trackId': controller})
        live(host, 'empty-vca', 'update', value=-12, revision=revision)
        time.sleep(.05)
        capture = host.read('test.realtime.get')
        assert len(capture['updates']) == 1 and capture['updates'][0]['status'] == 'pending', (
            'VCA without audio members acknowledged application', capture)
        live(host, 'empty-vca', 'end', value=-12, revision=revision)
    return True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--source', choices=['fader', 'vca', 'all'], default='all')
    parser.add_argument('--repeats', type=int, default=2)
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/fader-vca-internal.json')
    args = parser.parse_args()
    report = {'executableSha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              'guard': False, 'runs': [], 'passed': False}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    try:
        report['guard'] = guard(args.exe)
    except Exception:
        report['guardError'] = traceback.format_exc()
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        raise
    for index in range(args.repeats):
        for source in ['fader', 'vca'] if args.source == 'all' else [args.source]:
            path = args.report.with_name(args.report.stem+f'-{source}-{index+1}.json')
            run = measure_rounds(args.exe, source, path)
            report['runs'].append(dict(source=source, run=index+1, report=str(path),
                                       internalDelayMs=run['internalDelayMs'], passed=run['passed']))
            args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    report['passed'] = all(row['passed'] for row in report['runs'])
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')


if __name__ == '__main__':
    main()

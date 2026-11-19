"""Verify deployed app/ui assets in WebView2, with private synthetic audio only."""
from contextlib import contextmanager
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import mimetypes
import os
import re
from pathlib import Path
import subprocess
import threading
import time
import traceback
import uuid
import wave

from test_v3 import ROOT, Bridge, wait_until
from client import HostClient
from test_fader_live import realtime_case, summary, failure_diagnostics, setup_signal, clock_anchor
from test_builtin_dynamics import np


def deployed_assets():
    def hashes(folder):
        return {str(path.relative_to(folder)): hashlib.sha256(path.read_bytes()).hexdigest()
                for path in folder.rglob('*') if path.is_file()}
    built, deployed = hashes(ROOT/'ui/dist'), hashes(ROOT/'app/ui')
    assert built and all(deployed.get(name)==digest for name,digest in built.items()), 'app/ui must match every production Vite artifact'
    # An obsolete hashed chunk may remain when Windows refuses its deletion.
    # Require exact current assets and prove every extra is an unreferenced JS
    # chunk; the loaded entry/CSS/imports still have to match the build exactly.
    extras=set(deployed)-set(built)
    entry_text='\n'.join((ROOT/'app/ui'/name).read_text(encoding='utf8') for name in built if Path(name).suffix in ['.html','.js','.css'])
    assert all(re.fullmatch(r'index-[\w-]+\.js',Path(name).name) and Path(name).name not in entry_text for name in extras), ('Unexpected or referenced deployed asset',extras)
    return deployed


@contextmanager
def production_host(exe, mode, opened=False, *, harness='builtin_production_ui_harness.ts'):
    assets = deployed_assets()
    workspace = ROOT/'.runtime'/('builtin-production-'+uuid.uuid4().hex[:8])
    runtime = workspace/'.runtime'
    runtime.mkdir(parents=True)
    (runtime/'test-audio.json').write_text('{}', encoding='utf8')
    bundle = runtime/'harness.js'
    subprocess.run(['node', str(ROOT/'ui/node_modules/esbuild/bin/esbuild'),
                    str(ROOT/'tests'/harness), '--bundle', '--format=esm',
                    '--outfile='+str(bundle)], check=True, cwd=ROOT, capture_output=True)
    signal = (.15*np.sin(2*np.pi*997*np.arange(48000*30)/48000)).astype(np.float32)
    with wave.open(str(workspace/'signal.wav'), 'wb') as output:
        output.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
        output.writeframes((np.column_stack([signal, signal])*32767).astype('<i2').tobytes())
    page = (ROOT/'app/ui/index.html').read_text(encoding='utf8').replace(
        '</body>', '<script type="module" src="/harness.js"></script></body>').encode()
    result, ready, done = {}, threading.Event(), threading.Event()
    config = dict(mode=mode, opened=opened, finished=False)

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            path = self.path.split('?')[0]
            if path == '/config':
                data, mime = json.dumps(config).encode(), 'application/json'
            elif path == '/metrics':
                def published_metrics():
                    try:
                        return (runtime/'test-inputs.json').read_bytes()
                    except (FileNotFoundError, PermissionError):
                        # JUCE can be replacing the preceding metrics file on Windows.
                        return None
                data, mime = wait_until(published_metrics, 'Hosted metrics unavailable', timeout=1), 'application/json'
            elif path == '/harness.js':
                data, mime = bundle.read_bytes(), 'text/javascript'
            elif path == '/audio':
                data, mime = (workspace/'signal.wav').read_bytes(), 'audio/wav'
            elif path == '/':
                data, mime = page, 'text/html'
            else:
                asset = ROOT/'app/ui'/path.lstrip('/')
                assert asset.resolve().is_relative_to((ROOT/'app/ui').resolve())
                if not asset.is_file():
                    self.send_error(404)
                    return
                data = asset.read_bytes()
                mime = 'text/javascript' if asset.suffix == '.js' else mimetypes.guess_type(asset)[0] or 'application/octet-stream'
            self.send_response(200)
            self.send_header('Content-Type', mime)
            self.end_headers()
            self.wfile.write(data)

        def do_POST(self):
            payload = self.rfile.read(int(self.headers['Content-Length']))
            self.send_response(200)
            self.end_headers()
            if self.path == '/ready':
                ready.set()
            else:
                result.update(json.loads(payload))
                (workspace/'result.json').write_text(json.dumps(result, indent=2), encoding='utf8')
                done.set()

    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    child = subprocess.Popen([str(exe), '--test-inputs', '--workspace', str(workspace),
                              '--settings-dir', str(runtime/'settings'), '--dev-ui',
                              f'http://127.0.0.1:{server.server_port}'], cwd=ROOT,
                             env=dict(os.environ, AFM_DISABLE_HARDWARE_MIDI='1'),
                             creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        endpoint = runtime/'session.json'
        wait_until(lambda: endpoint.exists(), 'Production host endpoint', timeout=30)
        host = Bridge(HostClient(endpoint), workspace)
        yield host, config, result, ready, done, assets
    finally:
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=15)
        server.shutdown()
        server.server_close()


def sampler(exe):
    with production_host(exe, 'sampler') as (host, config, result, ready, done, assets):
        assert done.wait(150), ('Production sampler timed out', str(host.workspace))
        assert result.get('ok'), result
        return dict(result, workspace=str(host.workspace), deployedAssetSha256=assets)


def fader(exe, rounds=10, *, opened_states=(False, True), artifact=None, continue_on_failure=False,
          enforce_ui_budget=True):
    artifact = artifact or ROOT/'.runtime/builtin-C-production-fader.json'
    report = dict(executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(), runs=[], passed=False, rounds=rounds,
                  thresholds=dict(roundTripFrames=1600, perUpdateFollowMs=40, followDelayMs=40,
                                  medianDifferenceMs=1, p95DifferenceMs=2, callbackBusyP95Micros=4000))

    def save():
        artifact.write_text(json.dumps(report, indent=2), encoding='utf8')

    for index in range(rounds):
        for opened in opened_states:
            row = dict(round=index+1, opened=opened, passed=False)
            report['runs'].append(row)
            try:
                with production_host(exe, 'fader', opened) as (host, config, result, ready, done, assets):
                    row['workspace'] = str(host.workspace)

                    def configure(h, track):
                        for kind in ['afm_spectral_eq', 'afm_spectrum', 'afm_lufs']:
                            h.edit('plugin.builtin', dict(trackId=track, type=kind))
                        wait_until(lambda: ready.is_set() or done.is_set(), 'Production analysis panel ready', timeout=35)
                        assert ready.is_set(), result

                    try:
                        row['realtime'] = realtime_case(exe, host=host, configure=configure)
                    finally:
                        config['finished'] = True
                        if done.wait(15):
                            row['ui'] = result
                    assert done.is_set(), 'Production frame measurements did not finish'
                    assert result.get('ok'), result
                    row['ui'] = result
                    if opened and enforce_ui_budget:
                        assert result['callbackBusyP95Micros'] < 4000, result
                        assert result['telemetryCalls'] == 0, 'Live spectra must use meter events without full-FFT polling'
                    row['passed'] = True
                    report['deployedAssetSha256'] = assets
            except Exception as error:
                row.update(error=traceback.format_exc(), diagnostics=failure_diagnostics(error))
                row.setdefault('realtime', next((value for value in row['diagnostics']
                    if isinstance(value, dict) and 'followDelayMs' in value), None))
                save()
                if not continue_on_failure:
                    raise
            save()
            print('Production fader', index+1, 'open' if opened else 'closed', row['passed'], flush=True)
    if len(opened_states) == 1 or any(not row['passed'] for row in report['runs']):
        report['passed'] = all(row['passed'] for row in report['runs'])
        save()
        return report
    return finish_fader_report(exe, report, artifact)


def finish_fader_report(exe, report, artifact):
    assert report['executableSha256'] == hashlib.sha256(exe.read_bytes()).hexdigest()
    assert report['deployedAssetSha256'] == deployed_assets()
    rounds = report.get('rounds', len(report['runs']) // 2)
    assert len(report['runs']) == rounds * 2 and all(row['passed'] for row in report['runs'])
    comparisons = {}
    for metric, values in {
        'requestRoundTripMs': lambda row: [1000*(update['frameAfter']-update['frameBefore'])/48000 for update in row['realtime']['updates']],
        'perUpdateFollowMs': lambda row: row['realtime']['perUpdateFollowMs'],
        'fittedFollowDelayMs': lambda row: [row['realtime']['followDelayMs']],
    }.items():
        closed = summary([value for row in report['runs'] if not row['opened'] for value in values(row)])
        opened = summary([value for row in report['runs'] if row['opened'] for value in values(row)])
        comparison = dict(closed=closed, opened=opened, medianDifferenceMs=opened['median']-closed['median'],
                          p95DifferenceMs=opened['p95']-closed['p95'])
        comparison['role'] = ('duration comparison' if metric == 'requestRoundTripMs'
                              else 'independent-anchor observation; fine gate uses common-clock pairs')
        comparisons[metric] = comparison
        # Request duration subtracts two observations on the same anchor. An
        # output-follow time also contains that anchor's absolute offset, so its
        # fine open/closed comparison belongs to the common-clock pairs below.
        if metric == 'requestRoundTripMs':
            assert comparison['medianDifferenceMs'] <= 1 and comparison['p95DifferenceMs'] <= 2, comparison
    # Independent clock anchors have a documented 10 ms observation uncertainty.
    # Compare fitted and per-update audio delay in the same host using one anchor.
    paired = paired_follow_delay(exe, rounds)
    assert paired['passed'], paired
    report.update(passed=True, comparisons=comparisons, pairedFollowDelay=paired,
                  fineOutputFollowGate='pairedFollowDelay.comparisons.perUpdateFollowMs',
                  independentAnchorUncertaintyMs=10)
    artifact.write_text(json.dumps(report, indent=2), encoding='utf8')
    return dict(report=str(artifact), comparisons=comparisons, pairedFollowDelay=paired,
                rounds=rounds, allRealtimeCasesPassed=True,
                deployedAssetSha256=report['deployedAssetSha256'])


def paired_output_comparisons(rows, expected_rounds=10):
    assert len(rows) == expected_rounds, ('Incomplete common-clock pairs', len(rows), expected_rounds)
    for row in rows:
        assert row['passed'] and row['closedClockAnchor'] == row['openedClockAnchor'], row
        assert row['closed']['workspace'] == row['opened']['workspace'] == row['workspace'], row
        for state in ('closed', 'opened'):
            observed = row[state]
            assert len(observed['updates']) == 120 and len(observed['perUpdateFollowMs']) == 120, (state, observed)
    comparisons = {}
    for metric, extract in {
        'requestRoundTripMs': lambda observed: [1000*(u['frameAfter']-u['frameBefore'])/48000 for u in observed['updates']],
        'perUpdateFollowMs': lambda observed: observed['perUpdateFollowMs'],
    }.items():
        values = {state: summary([value for row in rows for value in extract(row[state])])
                  for state in ('closed', 'opened')}
        closed, opened = values['closed'], values['opened']
        comparisons[metric] = dict(closed=closed, opened=opened,
            medianDifferenceMs=opened['median']-closed['median'],
            p95DifferenceMs=opened['p95']-closed['p95'])
        comparisons[metric]['passed'] = (comparisons[metric]['medianDifferenceMs'] <= 1
                                        and comparisons[metric]['p95DifferenceMs'] <= 2)
    return comparisons


def paired_follow_delay(exe, rounds=10):
    artifact = ROOT/'.runtime/builtin-C-fader-shared-clock.json'
    report = dict(executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(), rounds=[], passed=False,
                  thresholds=dict(medianDifferenceMs=1, p95DifferenceMs=2), sharedClockPerPair=True)
    for index in range(rounds):
        with production_host(exe, 'fader_pair', False) as (host, config, ui, ready, done, assets):
            row = dict(round=index+1, workspace=str(host.workspace))
            report['rounds'].append(row)
            try:
                track = setup_signal(host)
                for kind in ['afm_spectral_eq', 'afm_spectrum', 'afm_lufs']:
                    host.edit('plugin.builtin', dict(trackId=track, type=kind))
                wait_until(lambda: ready.is_set() or done.is_set(), 'Shared-clock closed UI ready', timeout=35)
                assert ready.is_set(), ui
                clock = clock_anchor(host)
                row['closedClockAnchor'] = list(clock)
                row['closed'] = realtime_case(exe, host=host, track_id=track, clock=clock)
                ready.clear()
                config['opened'] = True
                wait_until(lambda: ready.is_set() or done.is_set(), 'Shared-clock open UI ready', timeout=35)
                assert ready.is_set(), ui
                row['openedClockAnchor'] = list(clock)
                row['opened'] = realtime_case(exe, host=host, track_id=track, clock=clock)
                config['finished'] = True
                assert done.wait(15) and ui.get('ok'), ui
                row['passed'] = True
            except Exception as error:
                row.update(passed=False, error=traceback.format_exc(), diagnostics=failure_diagnostics(error))
                artifact.write_text(json.dumps(report, indent=2), encoding='utf8')
                raise
            artifact.write_text(json.dumps(report, indent=2), encoding='utf8')
            print('Shared-clock fader pair', index+1, row['closed']['followDelayMs'], row['opened']['followDelayMs'], flush=True)
    closed = summary([row['closed']['followDelayMs'] for row in report['rounds']])
    opened = summary([row['opened']['followDelayMs'] for row in report['rounds']])
    difference = dict(medianDifferenceMs=opened['median']-closed['median'], p95DifferenceMs=opened['p95']-closed['p95'])
    comparisons = paired_output_comparisons(report['rounds'], rounds)
    report.update(closed=closed, opened=opened, comparison=difference, comparisons=comparisons)
    report['passed'] = (difference['medianDifferenceMs'] <= 1 and difference['p95DifferenceMs'] <= 2
                        and all(row['passed'] for row in comparisons.values()))
    artifact.write_text(json.dumps(report, indent=2), encoding='utf8')
    assert report['passed'], dict(fitted=difference, perUpdate=comparisons)
    return dict(report=str(artifact), closed=closed, opened=opened, comparison=difference,
                comparisons=comparisons, pairs=rounds, passed=True)


def compare_fader_builds(current, baseline, artifact, *, opened=True):
    report = dict(currentSha256=hashlib.sha256(current.read_bytes()).hexdigest(),
                  baselineSha256=hashlib.sha256(baseline.read_bytes()).hexdigest(), rounds=[], passed=False)
    for index in range(10):
        order = [('current', current), ('baseline', baseline)]
        if index % 2:
            order.reverse()
        pair = dict(round=index+1, order=[name for name, _ in order])
        report['rounds'].append(pair)
        for name, executable in order:
            detail = artifact.with_name(artifact.stem+f'-{index+1}-{name}.json')
            result = fader(executable, rounds=1, opened_states=[opened], artifact=detail,
                           continue_on_failure=True, enforce_ui_budget=False)
            pair[name] = result['runs'][0]
            artifact.write_text(json.dumps(report, indent=2), encoding='utf8')
    report['passCounts'] = {name: sum(row[name]['passed'] for row in report['rounds']) for name in ['current', 'baseline']}
    report['distributions'] = {name: summary([value for row in report['rounds']
        for value in [1000*(update['frameAfter']-update['frameBefore'])/48000
                      for update in row[name]['realtime']['updates']]]) for name in ['current', 'baseline']}
    now, before = report['distributions']['current'], report['distributions']['baseline']
    report['comparison'] = dict(medianDifferenceMs=now['median']-before['median'], p95DifferenceMs=now['p95']-before['p95'])
    report['passed'] = (report['passCounts']['current'] == 10 and abs(now['median']-before['median']) <= 1
                        and now['p95'] <= before['p95']+2)
    artifact.write_text(json.dumps(report, indent=2), encoding='utf8')
    return report

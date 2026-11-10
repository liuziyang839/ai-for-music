"""Real Tracktion graph, paced hosted callbacks. No physical audio devices."""
import argparse
import datetime
import hashlib
import json
import math
from pathlib import Path
import subprocess
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / 'app/AIForMusic.exe'
OUT = ROOT / '.runtime/isolation-phase1-gate.json'

def publish(path, data):
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(data, indent=2), encoding='utf-8')
    temporary.replace(path)

def run(config):
    workspace = ROOT / '.runtime' / ('isolation-gate-' + uuid.uuid4().hex[:10])
    workspace.mkdir(parents=True)
    cfg = workspace / 'config.json'
    publish(cfg, config)
    result = workspace / '.runtime/isolation-gate-result.json'
    process = subprocess.Popen([str(EXE), '--headless', '--test-inputs', '--workspace', str(workspace),
        '--settings-dir', str(workspace / 'settings'), '--isolation-gate', str(cfg)], cwd=ROOT,
        creationflags=subprocess.CREATE_NO_WINDOW)
    start = time.monotonic()
    try:
        while process.poll() is None:
            if time.monotonic() - start > config['seconds'] + 180:
                raise TimeoutError(f'Gate process timed out: {workspace}')
            time.sleep(1)
        if process.returncode != 0 or not result.exists():
            error = workspace / 'startup-error.log'
            detail = error.read_text(encoding='utf-8') if error.exists() else 'No result file'
            raise RuntimeError(f'Gate failed {process.returncode}: {workspace}; {detail}')
        row = json.loads(result.read_text(encoding='utf-8-sig'))
        if 'error' in row:
            raise RuntimeError(row['error'])
        row['workspace'] = str(workspace.relative_to(ROOT))
        return row
    finally:
        if process.poll() is None:
            process.terminate()
        process.wait(timeout=15)  # KILL_ON_JOB_CLOSE reaps only this run's children.

def evaluate(rows):
    pairs = []
    for tracks, depth in [(35, 3), (100, 1)]:
        for frames in [256, 512]:
            matched = [r for r in rows if r['config']['tracks'] == tracks and r['config']['frames'] == frames]
            if len(matched) != 2:
                continue
            local = next(r for r in matched if not r['config']['remote'])
            remote = next(r for r in matched if r['config']['remote'])
            valid = all(r['config']['seconds'] == 600 and r['callbacks'] == math.ceil(600 * 48000 / frames)
                and r['mmcssError'] == 0 and r['calls'] == r['callbacks'] * tracks * depth
                and r['missingInputCalls'] == 0 and r['missingAcOutputBlocks'] == 0 and r['droppedPeriods'] == 0
                and r['silentBlocks'] == 0 and r['totalFallbacks'] == 0 and r['processExits'] == 0
                and r['children'] == (tracks * depth if r['config']['remote'] else 0) for r in [local, remote])
            pairs.append(dict(tracks=tracks, depth=depth, frames=frames, valid=valid,
                latencyPass=remote['p999Us'] <= remote['periodUs'] * .5,
                overrunPass=remote['overruns'] <= local['overruns']))
    return dict(pairs=pairs, passed=len(pairs) == 4 and all(p['valid'] and p['latencyPass'] and p['overrunPass'] for p in pairs))

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--smoke', action='store_true')
    parser.add_argument('--resume', action='store_true')
    args = parser.parse_args()
    digest = hashlib.sha256(EXE.read_bytes()).hexdigest()
    output = OUT.with_name('isolation-phase1-gate-smoke.json') if args.smoke else OUT
    data = dict(schemaVersion=2, startedAtUtc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                rejectedMeasurement='isolation-phase1-gate-rejected-silent-input.json', executableSha256=digest, rows=[], gate=dict(passed=False), status='running')
    if args.resume and output.exists():
        data = json.loads(output.read_text(encoding='utf-8'))
        assert data['executableSha256'] == digest, 'Cannot mix builds'
    publish(output, data)
    for tracks, depth in [(35, 3), (100, 1)]:
        for frames in [256, 512]:
            for remote in [False, True]:
                config = dict(tracks=tracks, depth=depth, frames=frames, remote=remote, seconds=5 if args.smoke else 600)
                if any(r['config'] == config for r in data['rows']):
                    continue
                print('START', config, flush=True)
                row = run(config)
                data['rows'].append(row)
                data['gate'] = evaluate(data['rows'])
                publish(output, data)
                print('DONE', {k: row[k] for k in ['p999Us','maxUs','overruns','calls','totalFallbacks','silentBlocks','missingInputCalls','missingAcOutputBlocks','droppedPeriods','children']}, flush=True)
    data['status'] = 'complete'
    publish(output, data)
    print(json.dumps(data['gate']), flush=True)

if __name__ == '__main__':
    main()

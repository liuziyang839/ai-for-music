"""Phase 0 Windows-only experiments. Never opens an audio device or user project."""
from __future__ import annotations
import argparse
import contextlib
import hashlib
import itertools
import json
import os
from pathlib import Path
import platform
import random
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / 'build/AFMIsolationProbe_artefacts/Release/AFMIsolationProbe.exe'
WORK = ROOT / 'build/isolation-phase0'
OUTPUT = ROOT / '.runtime/isolation-phase0.json'

def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')
    # Readers/virus scanners on Windows can transiently deny DELETE sharing.
    # Retry only publication, without rerunning an expensive measurement row.
    for attempt in range(100):
        try:
            temporary.replace(path)
            break
        except PermissionError:
            if attempt == 99:
                raise
            time.sleep(.05)

def execute(mode, config, label, timeout=120):
    source, result = WORK / f'{label}-config.json', WORK / f'{label}-result.json'
    write(source, config)
    result.unlink(missing_ok=True)
    started = time.monotonic()
    try:
        run = subprocess.run([str(EXE), mode, str(source), str(result)], cwd=ROOT,
                             capture_output=True, timeout=timeout, creationflags=subprocess.CREATE_NO_WINDOW)
        if run.returncode or not result.exists():
            return {'error': f'exit {run.returncode}', 'stderr': run.stderr.decode(errors='replace'),
                    'stdout': run.stdout.decode(errors='replace'), 'config': config}
        return json.loads(result.read_text(encoding='utf-8-sig'))
    except subprocess.TimeoutExpired:
        # The native parent owns a KILL_ON_JOB_CLOSE job containing its children.
        return {'error': f'supervisor timeout {timeout}s', 'config': config,
                'elapsed_seconds': time.monotonic() - started}

@contextlib.contextmanager
def pressure(enabled):
    processes = []
    try:
        if enabled:
            for _ in range(4):
                processes.append(subprocess.Popen([str(EXE), '--burn', '60'], cwd=ROOT,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                  creationflags=subprocess.CREATE_NO_WINDOW))
            time.sleep(.1)
        yield processes
    finally:
        for process in processes:
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=5)

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--smoke', action='store_true', help='short IPC/fault sanity run, no plugin windows')
    ap.add_argument('--resume', action='store_true', help='resume matrix with matching executable hash')
    ap.add_argument('--only', choices=['matrix', 'plugins', 'faults'])
    ap.add_argument('--windows', action='store_true', help='open Pro-Q editor once in a dedicated probe host')
    args = ap.parse_args()
    if not EXE.exists():
        ap.error('Build scripts/build-isolation-probe.ps1 first')
    WORK.mkdir(parents=True, exist_ok=True)
    digest = hashlib.sha256(EXE.read_bytes()).hexdigest()
    output = OUTPUT.with_name('isolation-phase0-smoke.json') if args.smoke else OUTPUT
    data = {'schema': 1, 'created_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
            'machine': platform.uname()._asdict(), 'logical_cpus': os.cpu_count(),
            'exe_sha256': digest, 'qpc': 'QueryPerformanceCounter; reported microseconds',
            'method': 'unpaced 30 seconds audio per instance, 64 warmup blocks, 8 host workers maximum',
            'stress': 'four separate one-thread normal-priority CPU burners; each self-exits after 60s, explicitly reaped after each row',
            'matrix': [], 'plugins': [], 'faults': []}
    if (args.resume or args.only in ('plugins', 'faults')) and output.exists():
        data = json.loads(output.read_text(encoding='utf-8'))
        if data['exe_sha256'] != digest:
            ap.error('Executable changed; use a fresh run rather than mixing builds')
    if args.only in (None, 'matrix'):
        configs = []
        for frames, instances, org, spin, load in itertools.product(
                [64, 128, 256, 512], [1, 16, 64], ['per_instance', 'grouped', 'chain8'], [0, 5, 20], [0, 1]):
            configs.append(dict(frames=frames, instances=instances, organization=org, spin_us=spin,
                                load=load, audio_seconds=.15 if args.smoke else 30, workers=8))
        random.Random(20261110).shuffle(configs)
        if args.smoke:
            configs = [dict(frames=64, instances=16, organization=o, spin_us=s, load=1,
                            audio_seconds=.15, workers=8) for o in ['per_instance', 'grouped', 'chain8'] for s in [0, 5, 20]]
        existing = {json.dumps(r['config'], sort_keys=True) for r in data['matrix'] if 'error' not in r}
        for stress in [False, True]:
            for config in configs:
                config = dict(config, stress=stress)
                if json.dumps(config, sort_keys=True) in existing:
                    continue
                with pressure(stress) as burners:
                    row = execute('--bench', config, 'bench', timeout=120)
                    row['burners_still_running_at_end'] = sum(p.poll() is None for p in burners)
                data['matrix'] = [r for r in data['matrix'] if r.get('config') != config]
                data['matrix'].append(row)
                write(output, data)
                summary = row.get('roundtrip', {})
                print(f"{len(data['matrix'])}/{'18' if args.smoke else '432'} {config} "
                      f"p999={summary.get('p999_us')} max={summary.get('max_us')} {row.get('error', '')}", flush=True)
    if args.only in (None, 'faults'):
        data['faults'] = execute('--faults', {}, 'faults')
        write(output, data)
        print('faults:', json.dumps(data['faults']), flush=True)
    if not args.smoke and args.only in (None, 'plugins'):
        paths = [r'C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3',
                 r'C:\Program Files\Common Files\VST3\Serum.vst3']
        data['plugins'] = []
        for index, path in enumerate(paths):
            row = execute('--plugins', dict(path=path, directory=str(WORK), window=args.windows and index == 0),
                          f'plugin-{index}', timeout=120)
            data['plugins'].append(row)
            if row.get('window'):
                data.setdefault('window_experiments', []).append({'exe_sha256': digest, 'path': path, 'result': row['window']})
            write(output, data)
            print('plugin:', path, row.get('error', 'ok'), row.get('unequal_samples'), flush=True)
    write(output, data)
    print(output, flush=True)
    errors = [r for r in data['matrix'] + data['plugins'] if 'error' in r]
    return 1 if errors else 0

if __name__ == '__main__':
    raise SystemExit(main())

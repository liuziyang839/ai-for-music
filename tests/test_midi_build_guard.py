"""Default builds reject MIDI fixtures, including valid private startup flags."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import uuid

from test_midi_learn import guard
from test_v3 import ROOT


def contract(exe, report_path=None):
    result = {'sha256': hashlib.sha256(exe.read_bytes()).hexdigest(), 'normalStartup': guard(exe), 'flags': []}
    for flags in (['--headless', '--test-inputs', '--test-midi'], ['--headless', '--test-midi'], ['--test-inputs', '--test-midi']):
        workspace = ROOT/'.runtime'/('midi-default-guard-'+uuid.uuid4().hex[:8])
        workspace.mkdir()
        child = subprocess.run([str(exe.resolve()), *flags, '--workspace', str(workspace),
                                '--settings-dir', str(workspace/'settings')], cwd=ROOT, timeout=30,
                               creationflags=subprocess.CREATE_NO_WINDOW)
        error = (workspace/'startup-error.log').read_text(encoding='utf8')
        assert child.returncode == 1 and ('does not enable' in error or 'requires --headless --test-inputs' in error), (flags, child.returncode, error)
        result['flags'].append({'flags': flags, 'exitCode': child.returncode, 'error': error, 'workspace': str(workspace)})
    result['passed'] = True
    (report_path or ROOT/'.runtime/midi-build-guard.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf8')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    print(json.dumps(contract(args.exe, args.report), indent=2))

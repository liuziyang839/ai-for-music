"""Compare VST2 serialization and reopen audio in the main process.
Private hosted devices only. Complements tests/test_vst2.py isolated cases.
"""
import argparse
import hashlib
import json
import traceback
from test_vst2 import ROOT, CASES, real_case

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default='agml2,serum,omnisphere')
    args = parser.parse_args()
    exe = ROOT/'app/AIForMusic.exe'
    report = {'executableSha256': hashlib.sha256(exe.read_bytes()).hexdigest(), 'cases': {}}
    for key in args.only.split(','):
        row = report['cases'][key] = {'mode': 'in_process'}
        try:
            real_case(exe, CASES[key], row, mode_name='in_process')
        except Exception as error:
            row.update(status='not_verified', error=str(error), traceback=traceback.format_exc())
        (ROOT/'.runtime/vst2-state-modes.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
        print(key, row['status'], row.get('error', ''), flush=True)
    raise SystemExit(0 if all(r['status']=='passed' for r in report['cases'].values()) else 1)

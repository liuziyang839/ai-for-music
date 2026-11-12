"""Hold a private metrics file during the original 60 Hz fader/output test.

Windows readers that deny delete sharing can delay atomic replacement. The
before host must demonstrate the original failure; the repaired host must pass
the unchanged realtime gate while the same 250 ms file contention occurs.
"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import threading
import time
import traceback
from unittest.mock import patch

from test_fader_live import ROOT, realtime_case, failure_diagnostics


def run(exe):
    lease = {}
    helpers = []

    def configure(host, _track):
        path = host.workspace/'.runtime/test-inputs.json'

        def hold():
            time.sleep(.4)
            kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                          wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
            kernel.CreateFileW.restype = wintypes.HANDLE
            kernel.CloseHandle.argtypes = [wintypes.HANDLE]
            # Permit normal reads/writes, but prevent rename/delete temporarily.
            handle = kernel.CreateFileW(str(path), 0x80000000, 0x1 | 0x2, None, 3, 0x80, None)
            if handle == wintypes.HANDLE(-1).value:
                lease['error'] = str(ctypes.WinError(ctypes.get_last_error()))
                return
            try:
                lease['path'] = str(path)
                lease['start'] = time.perf_counter()
                time.sleep(.25)
                lease['end'] = time.perf_counter()
            finally:
                kernel.CloseHandle(handle)

        helper = threading.Thread(target=hold, name='AFM private metrics-file lease')
        helpers.append(helper)
        helper.start()

    with patch.dict(os.environ, {'AFM_MESSAGE_THREAD_TRACE': '1'}):
        try:
            measurements = realtime_case(exe, configure=configure)
            result = dict(passed=True, measurements=measurements)
        except Exception as error:
            details = failure_diagnostics(error)
            measurements = next((r for r in details if isinstance(r, dict) and 'updates' in r), None)
            result = dict(passed=False, error=traceback.format_exc(), diagnostics=details, measurements=measurements)
        finally:
            for helper in helpers:
                helper.join(timeout=5)
                assert not helper.is_alive(), 'Owned file-lease helper did not finish'
    assert 'error' not in lease and lease.get('end', 0)-lease.get('start', 0) >= .24, lease
    result['fileLease'] = lease
    result['executableSha256'] = hashlib.sha256(exe.read_bytes()).hexdigest()
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--before-exe', type=Path)
    parser.add_argument('--before-only', action='store_true')
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/realtime-file-contention.json')
    args = parser.parse_args()
    report = {'thresholdsChanged': False, 'lockMilliseconds': 250, 'cases': {}}
    if args.before_exe:
        result = run(args.before_exe.resolve())
        report['cases']['before'] = result
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        assert not result['passed'], 'Before executable did not reproduce the controlled regression'
        measured = result['measurements']
        assert measured and measured['requestRoundTripFrames']['max'] >= 1600, result
        print('BEFORE reproduces unchanged realtime-gate failure:', measured['requestRoundTripFrames'], flush=True)
    if not args.before_only:
        result = run(args.exe.resolve())
        report['cases']['after'] = result
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        assert result['passed'], result
        print('AFTER passes original realtime gate under the same file contention:',
              result['measurements']['requestRoundTripFrames'], flush=True)
    report['passed'] = True
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')


if __name__ == '__main__':
    main()

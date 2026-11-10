"""Read-only supplementary AC check of running gate slots, not a continuity test."""
import argparse
import ctypes
import datetime
import json
from pathlib import Path
import re
import struct
import time

ROOT = Path(__file__).resolve().parents[1]
k = ctypes.windll.kernel32
k.OpenFileMappingW.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_wchar_p]
k.OpenFileMappingW.restype = ctypes.c_void_p
k.MapViewOfFile.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_size_t]
k.MapViewOfFile.restype = ctypes.c_void_p
k.UnmapViewOfFile.argtypes = [ctypes.c_void_p]
k.CloseHandle.argtypes = [ctypes.c_void_p]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('label')
    args = parser.parse_args()
    inventory = json.loads((ROOT / '.runtime/isolation-gate-child-inventory.json').read_text(encoding='utf-8-sig'))
    checks = []
    for process in inventory:
        name = re.search(r'--plugin-host "([^"\r\n]+)"', process['CommandLine'])[1]
        handle = k.OpenFileMappingW(4, 0, name)  # FILE_MAP_READ; never create/write mapping
        if not handle:
            raise ctypes.WinError()
        view = k.MapViewOfFile(handle, 4, 0, 0, 8320)
        try:
            if not view:
                raise ctypes.WinError()
            for attempt in range(20):
                a = ctypes.string_at(view, 8320)
                b = ctypes.string_at(view, 8320)
                magic, version, size, frames = struct.unpack_from('<4I', a)
                request, complete = struct.unpack_from('<2q', a, 16)
                assert (magic, version, size) == (0x304d4641, 1, 8320)
                assert frames in (256, 512)
                if request > 0 and request == complete and a == b:
                    channels = [struct.unpack_from('<' + str(frames) + 'f', a, 72+c*512*4) for c in (0, 1)]
                    ranges = [max(x)-min(x) for x in channels]
                    checks.append(dict(pid=process['ProcessId'], frames=frames, sequence=request, ranges=ranges))
                    assert min(ranges) > .001, f'Missing AC signal: {checks[-1]}'
                    break
                time.sleep(.001)
            else:
                raise RuntimeError(f'No stable snapshot: {name}')
        finally:
            if view:
                k.UnmapViewOfFile(view)
            k.CloseHandle(handle)
    assert checks
    result = dict(label=args.label, utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                  scope='Current read-only snapshots only; not historical continuity proof', slots=checks)
    out = ROOT / '.runtime/isolation-gate-signal-checks'
    out.mkdir(exist_ok=True)
    (out / (args.label + '.json')).write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(f'{args.label}: {len(checks)} slots have AC input; minimum sample range {min(min(x["ranges"]) for x in checks):.8f}')

if __name__ == '__main__':
    main()

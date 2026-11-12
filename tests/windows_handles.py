"""Read-only Windows process handle diagnostics; never injected into the host."""
from __future__ import annotations

import ctypes as c
from collections import Counter
from contextlib import AbstractContextManager
import time


def sustained_handles_stable(counts):
    """Require a sustained plateau after fifty exited workers, including warmup."""
    return len(counts) >= 50 and len(set(counts[-20:])) == 1


class _Entry(c.Structure):
    _fields_ = [('object', c.c_void_p), ('pid', c.c_size_t), ('handle', c.c_size_t),
                ('access', c.c_uint32), ('creator', c.c_uint16), ('type_index', c.c_uint16),
                ('attributes', c.c_uint32), ('reserved', c.c_uint32)]


class _Unicode(c.Structure):
    _fields_ = [('length', c.c_uint16), ('capacity', c.c_uint16), ('buffer', c.c_void_p)]


class _ProcessEntry(c.Structure):
    _fields_ = [('handle', c.c_void_p), ('handle_count', c.c_size_t), ('pointer_count', c.c_size_t),
                ('access', c.c_uint32), ('type_index', c.c_uint32),
                ('attributes', c.c_uint32), ('reserved', c.c_uint32)]


class ProcessHandles(AbstractContextManager):
    def __init__(self, pid):
        self.pid = pid
        self.k = c.WinDLL('kernel32', use_last_error=True)
        self.nt = c.WinDLL('ntdll')
        self.ps = c.WinDLL('psapi')
        self.k.OpenProcess.argtypes = [c.c_uint32, c.c_int, c.c_uint32]
        self.k.OpenProcess.restype = c.c_void_p
        self.k.CloseHandle.argtypes = [c.c_void_p]
        self.k.GetCurrentProcess.restype = c.c_void_p
        self.k.DuplicateHandle.argtypes = [c.c_void_p, c.c_void_p, c.c_void_p,
                                           c.POINTER(c.c_void_p), c.c_uint32, c.c_int, c.c_uint32]
        self.k.GetProcessHandleCount.argtypes = [c.c_void_p, c.POINTER(c.c_uint32)]
        self.k.GetFileType.argtypes = [c.c_void_p]
        self.k.GetFinalPathNameByHandleW.argtypes = [c.c_void_p, c.c_wchar_p, c.c_uint32, c.c_uint32]
        self.k.GetThreadId.argtypes = [c.c_void_p]
        self.k.GetThreadDescription.argtypes = [c.c_void_p, c.POINTER(c.c_void_p)]
        self.k.LocalFree.argtypes = [c.c_void_p]
        self.ps.GetMappedFileNameW.argtypes = [c.c_void_p, c.c_void_p, c.c_wchar_p, c.c_uint32]
        self.nt.NtQueryInformationThread.argtypes = [c.c_void_p, c.c_uint32, c.c_void_p, c.c_uint32, c.c_void_p]
        self.nt.NtQuerySystemInformation.argtypes = [c.c_uint32, c.c_void_p, c.c_uint32, c.POINTER(c.c_uint32)]
        self.nt.NtQueryObject.argtypes = [c.c_void_p, c.c_uint32, c.c_void_p, c.c_uint32, c.POINTER(c.c_uint32)]
        self.nt.NtQueryInformationProcess.argtypes = [c.c_void_p, c.c_uint32, c.c_void_p, c.c_uint32, c.POINTER(c.c_uint32)]
        self.process = self.k.OpenProcess(0x400 | 0x40 | 0x10, False, pid)
        if not self.process:
            raise c.WinError(c.get_last_error())
        self.types = {}

    def __exit__(self, *args):
        self.k.CloseHandle(self.process)

    def count(self):
        value = c.c_uint32()
        if not self.k.GetProcessHandleCount(self.process, c.byref(value)):
            raise c.WinError(c.get_last_error())
        return value.value

    def _text(self, handle, info):
        size = 4096
        needed = c.c_uint32()
        while size <= 1024 * 1024:
            buf = c.create_string_buffer(size)
            status = self.nt.NtQueryObject(handle, info, buf, size, c.byref(needed))
            if status >= 0:
                value = _Unicode.from_buffer(buf)
                return c.wstring_at(value.buffer, value.length // 2) if value.buffer else ''
            size = max(size * 2, needed.value)
        return '<query failed>'

    def snapshot(self, *, local=True):
        size = 1024 * 1024
        needed = c.c_uint32()
        while True:
            buf = c.create_string_buffer(size)
            status = (self.nt.NtQueryInformationProcess(self.process, 51, buf, size, c.byref(needed)) if local
                      else self.nt.NtQuerySystemInformation(64, buf, size, c.byref(needed)))
            if status >= 0:
                break
            if status != -1073741820:  # STATUS_INFO_LENGTH_MISMATCH
                raise OSError(f'NtQuerySystemInformation: {status:#x}')
            size = max(size * 2, needed.value + 65536)
        rows = []
        entry_type = _ProcessEntry if local else _Entry
        entries = (entry_type * c.c_size_t.from_buffer(buf).value).from_buffer(buf, 2 * c.sizeof(c.c_size_t))
        # Resolve short-lived, high-numbered publication files before long-lived handles.
        for entry in sorted(entries, key=lambda e: e.handle or 0, reverse=True):
            if not local and entry.pid != self.pid:
                continue
            duplicate = c.c_void_p()
            row = dict(handle=entry.handle, typeIndex=entry.type_index, access=entry.access)
            if not local:
                row['object'] = entry.object
            if self.k.DuplicateHandle(self.process, entry.handle, self.k.GetCurrentProcess(),
                                      c.byref(duplicate), 0, False, 2):
                try:
                    if entry.type_index not in self.types:
                        self.types[entry.type_index] = self._text(duplicate, 2)
                    row['type'] = self.types[entry.type_index]
                    if row['type'] == 'File':
                        kind = self.k.GetFileType(duplicate)
                        row['fileType'] = kind
                        # Synchronous pipe name queries can block behind pending I/O.
                        if kind == 1:
                            name = c.create_unicode_buffer(32768)
                            self.k.GetFinalPathNameByHandleW(duplicate, name, len(name), 0)
                            row['name'] = name.value
                        else:
                            row['name'] = '<pipe/socket>' if kind == 3 else '<non-disk>'
                    else:
                        row['name'] = self._text(duplicate, 1)
                        if row['type'] == 'Thread':
                            row['threadId'] = self.k.GetThreadId(duplicate)
                            description = c.c_void_p()
                            if self.k.GetThreadDescription(duplicate, c.byref(description)) >= 0 and description:
                                row['description'] = c.wstring_at(description)
                                self.k.LocalFree(description)
                            address = c.c_void_p()
                            if self.nt.NtQueryInformationThread(duplicate, 9, c.byref(address), c.sizeof(address), None) >= 0:
                                row['startAddress'] = address.value
                                module = c.create_unicode_buffer(32768)
                                if self.ps.GetMappedFileNameW(self.process, address, module, len(module)):
                                    row['startModule'] = module.value
                finally:
                    self.k.CloseHandle(duplicate)
            else:
                row.update(type=self.types.get(entry.type_index, '<unavailable>'), name='<not duplicable or already closed>')
            rows.append(row)
        return dict(count=len(rows), types=dict(Counter(row['type'] for row in rows)), handles=rows)

    def quiescent_count(self, *, timeout=3, interval=.02, stable_for=.15):
        """Require an idle plateau, without selecting the minimum observed count."""
        started = time.monotonic()
        since = started
        previous = None
        observations = []
        while time.monotonic() - started < timeout:
            value = self.count()
            observations.append(value)
            now = time.monotonic()
            if value != previous:
                previous, since = value, now
            elif now - since >= stable_for:
                return value, observations
            time.sleep(interval)
        raise AssertionError(f'Host handles never quiesced: {observations}')

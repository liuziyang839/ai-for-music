"""Cross-worktree realtime lease, also usable by standalone acceptance suites."""
from __future__ import annotations

from contextlib import contextmanager
import ctypes
import functools
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import time
import uuid


def default_lock_path():
    override = os.environ.get('AFM_REALTIME_LOCK_PATH')
    if override:
        return Path(override).resolve()
    root = Path(__file__).resolve().parents[1]
    result = subprocess.run(['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                            cwd=root, capture_output=True, text=True)
    common = Path(result.stdout.strip()) if result.returncode == 0 else root / '.git'
    return common.parent / '.runtime/locks/realtime.lock'


def process_identity(pid):
    """A creation timestamp prevents a reused PID from keeping a dead lease alive."""
    try:
        pid = int(pid)
    except (TypeError, ValueError):
        return None
    if pid <= 0:
        return None
    if os.name == 'nt':
        from ctypes import wintypes
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        handle = kernel.OpenProcess(0x1000, False, pid)
        if not handle:
            if ctypes.get_last_error() == 5:
                return 'access-denied'
            return None
        try:
            creation, exit_time, kernel_time, user_time = (wintypes.FILETIME() for _ in range(4))
            if not kernel.GetProcessTimes(handle, ctypes.byref(creation), ctypes.byref(exit_time),
                                          ctypes.byref(kernel_time), ctypes.byref(user_time)):
                return 'access-denied'
            if exit_time.dwHighDateTime or exit_time.dwLowDateTime:
                return None
            return str((creation.dwHighDateTime << 32) | creation.dwLowDateTime)
        finally:
            kernel.CloseHandle(handle)
    try:
        stat = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
        return None if stat[0] == 'Z' else stat[19]
    except FileNotFoundError:
        return None
    except OSError:
        try:
            os.kill(pid, 0)
            return 'alive'
        except ProcessLookupError:
            return None


@contextmanager
def _metadata_guard(path, deadline):
    """OS locking serializes creation/reaping and releases automatically on crash."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('a+b') as stream:
        stream.seek(0, os.SEEK_END)
        if stream.tell() == 0:
            stream.write(b'\0')
            stream.flush()
        while True:
            try:
                stream.seek(0)
                if os.name == 'nt':
                    import msvcrt
                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise TimeoutError(f'Realtime metadata guard timed out: {path}')
                time.sleep(.05)
        try:
            yield
        finally:
            stream.seek(0)
            if os.name == 'nt':
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(stream, fcntl.LOCK_UN)


class RealtimeLock:
    def __init__(self, path=None, *, timeout=7200, poll=30, lane=None):
        self.path = Path(path or default_lock_path()).resolve()
        self.timeout, self.poll = timeout, poll
        self.lane = lane or os.environ.get('AFM_LANE', 'test-infra')
        self.owner = None
        self.inherited = False

    def _read(self):
        try:
            raw = self.path.read_text(encoding='utf8').strip()
        except OSError:
            return None
        if not raw:
            return None
        try:
            parsed = json.loads(raw)
            if isinstance(parsed, dict):
                if 'pid' in parsed:
                    try:
                        parsed = dict(parsed, pid=int(parsed['pid']))
                    except (TypeError, ValueError):
                        return None
                return parsed
        except ValueError:
            pass
        # Cross-lane writers may write plain "<lane> <pid>" or "pid=<pid>" text.
        match = re.search(r'(?:pid\s*[:=]\s*|\b)(\d+)\b', raw, re.IGNORECASE)
        if match:
            return dict(lane=raw, pid=int(match.group(1)))
        return None

    def __enter__(self):
        deadline = time.monotonic() + self.timeout
        self.path.parent.mkdir(parents=True, exist_ok=True)
        while True:
            with _metadata_guard(self.path.with_suffix('.guard'), deadline):
                owner = self._read()
                if owner:
                    identity = process_identity(owner.get('pid', 0))
                    alive = identity is not None and (
                        not owner.get('processIdentity') or identity in (owner['processIdentity'], 'access-denied'))
                    token = os.environ.get('AFM_REALTIME_LOCK_TOKEN')
                    if alive and token and token == owner.get('token'):
                        self.owner, self.inherited = owner, True
                        return self
                    if not alive:
                        self.path.unlink(missing_ok=True)
                elif self.path.exists():
                    # Older lanes may be interrupted between exclusive creation and writing.
                    # Our writers hold the OS guard, so a malformed file here has no live writer.
                    age = time.time() - self.path.stat().st_mtime
                    if age >= 30:
                        self.path.unlink(missing_ok=True)
                try:
                    with self.path.open('x', encoding='utf8') as stream:
                        self.owner = dict(lane=self.lane, pid=os.getpid(),
                                          processIdentity=process_identity(os.getpid()),
                                          hostname=socket.gethostname(), token=uuid.uuid4().hex,
                                          createdAt=time.time())
                        json.dump(self.owner, stream)
                        stream.flush()
                        os.fsync(stream.fileno())
                    return self
                except FileExistsError:
                    pass
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f'Realtime lock timed out: {self.path}, owner={owner}')
            print(f'WAIT realtime lock {self.path}', flush=True)
            time.sleep(min(self.poll, remaining))

    def environment(self):
        return {'AFM_REALTIME_LOCK_PATH': str(self.path),
                'AFM_REALTIME_LOCK_TOKEN': self.owner['token'], 'AFM_LANE': self.lane}

    def __exit__(self, *_):
        if self.inherited or not self.owner:
            return
        with _metadata_guard(self.path.with_suffix('.guard'), time.monotonic() + 10):
            owner = self._read()
            if owner and owner.get('token') == self.owner['token']:
                self.path.unlink(missing_ok=True)


def realtime_suite(*case_names):
    """Guard standalone entry points, including nested subprocess suite replays."""
    def decorate(function):
        @functools.wraps(function)
        def run(*args, **kwargs):
            selected = None
            if '--only' in sys.argv:
                selected = set(sys.argv[sys.argv.index('--only') + 1].split(','))
            if selected is not None and case_names and not selected.intersection(case_names):
                return function(*args, **kwargs)
            with RealtimeLock() as lease:
                previous = {key: os.environ.get(key) for key in lease.environment()}
                os.environ.update(lease.environment())
                try:
                    return function(*args, **kwargs)
                finally:
                    for key, value in previous.items():
                        if value is None:
                            os.environ.pop(key, None)
                        else:
                            os.environ[key] = value
        return run
    return decorate

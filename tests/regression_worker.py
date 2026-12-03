"""Private suite roots and owned subprocess trees for the regression scheduler."""
from __future__ import annotations

import ctypes
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import time


def directory_link(source, destination):
    if not source.is_dir():
        return
    if os.name == 'nt':
        # Both paths are argv values passed to a fixed PowerShell command.
        environment = dict(os.environ, AFM_LINK_SOURCE=str(source), AFM_LINK_DEST=str(destination))
        subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command',
                        'New-Item -ItemType Junction -Path $env:AFM_LINK_DEST -Target $env:AFM_LINK_SOURCE | Out-Null'],
                       env=environment, check=True, capture_output=True)
    else:
        destination.symlink_to(source, target_is_directory=True)


def copy_payload(executable, destination, fallback=None):
    """Copy mutable models too. Integrity gates intentionally corrupt their private copy."""
    destination.mkdir(parents=True, exist_ok=True)
    shutil.copy2(executable, destination / 'AIForMusic.exe')
    dlls = list(executable.parent.glob('*.dll'))
    if not dlls and fallback and fallback.is_dir():
        dlls = list(fallback.glob('*.dll'))
    for path in dlls:
        shutil.copy2(path, destination / path.name)
    for name in ('models', 'ui', 'inference', 'licenses'):
        path = executable.parent / name
        if not path.is_dir() and fallback and (fallback / name).is_dir():
            path = fallback / name
        if path.is_dir():
            shutil.copytree(path, destination / name, dirs_exist_ok=True)


class ProcessTree:
    """Closing the Windows job kills only this suite's remaining descendants."""
    def __init__(self, process):
        self.process, self.handle = process, None
        if os.name != 'nt':
            return
        from ctypes import wintypes

        class BasicLimits(ctypes.Structure):
            _fields_ = [('processTime', ctypes.c_int64), ('jobTime', ctypes.c_int64),
                        ('flags', wintypes.DWORD), ('minimum', ctypes.c_size_t), ('maximum', ctypes.c_size_t),
                        ('activeProcesses', wintypes.DWORD), ('affinity', ctypes.c_size_t),
                        ('priority', wintypes.DWORD), ('scheduling', wintypes.DWORD)]

        class IoCounters(ctypes.Structure):
            _fields_ = [(name, ctypes.c_uint64) for name in
                        ('readOps', 'writeOps', 'otherOps', 'readBytes', 'writeBytes', 'otherBytes')]

        class ExtendedLimits(ctypes.Structure):
            _fields_ = [('basic', BasicLimits), ('io', IoCounters),
                        ('processMemory', ctypes.c_size_t), ('jobMemory', ctypes.c_size_t),
                        ('peakProcessMemory', ctypes.c_size_t), ('peakJobMemory', ctypes.c_size_t)]

        self.kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel.CreateJobObjectW.restype = wintypes.HANDLE
        self.kernel.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
        self.kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
        self.kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        self.handle = self.kernel.CreateJobObjectW(None, None)
        limits = ExtendedLimits()
        limits.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not self.handle or not self.kernel.SetInformationJobObject(
                self.handle, 9, ctypes.byref(limits), ctypes.sizeof(limits)) or not self.kernel.AssignProcessToJobObject(
                    self.handle, wintypes.HANDLE(int(process._handle))):
            error = ctypes.WinError(ctypes.get_last_error())
            process.terminate()
            process.wait()
            if self.handle:
                self.kernel.CloseHandle(self.handle)
            raise error

    def close(self):
        if self.handle:
            self.kernel.CloseHandle(self.handle)
            self.handle = None
        elif os.name != 'nt':
            try:
                os.killpg(self.process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass


class SuiteWorkspace:
    def __init__(self, source, destination, executable, tracked_files):
        self.root = destination
        self.links = []
        try:
            self.root.mkdir(parents=True)
            for relative in tracked_files:
                path = source / relative
                if not path.is_file():
                    continue
                output = destination / relative
                output.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, output)
            # New test scripts and MCP modules can be untracked during development.
            for directory in ('tests', 'ai'):
                for path in (source / directory).glob('*.py'):
                    output = destination / directory / path.name
                    output.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(path, output)
            for relative in ('.tools', '.deps', 'build', 'ui/node_modules'):
                origin, target = source / relative, destination / relative
                if origin.is_dir():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    directory_link(origin, target)
                    self.links.append(target)
            runtime = destination / '.runtime'
            runtime.mkdir(exist_ok=True)
            for name in ('builtin-A-accepted.json', 'builtin-B-accepted.json', 'basic-pitch-reference-root.txt'):
                path = source / '.runtime' / name
                if path.is_file():
                    shutil.copy2(path, runtime / name)
            copy_payload(executable, destination / 'app', fallback=source / 'app')
            if (destination / 'app/models').is_dir():
                shutil.copytree(destination / 'app/models', destination / 'models', dirs_exist_ok=True)
            if (destination / 'app/ui').is_dir():
                shutil.copytree(destination / 'app/ui', destination / 'ui/dist', dirs_exist_ok=True)
        except BaseException:
            self.cleanup()
            raise

    def run(self, command, log, *, environment, timeout, cancelled):
        effective = [str(self.root / 'build' / Path(value).relative_to(environment['AFM_SOURCE_ROOT'] + '/build'))
                     if value.replace('\\', '/').startswith(environment['AFM_SOURCE_ROOT'] + '/build/') else value
                     for value in command]
        private_environment = dict(environment, TEMP=str(self.root / '.runtime/temp'),
                                   TMP=str(self.root / '.runtime/temp'), AFM_SUITE_ROOT=str(self.root),
                                   PYTHONPATH=str(self.root / '.tools/python'),
                                   PYTHONDONTWRITEBYTECODE='1', PYTHONIOENCODING='utf-8',
                                   OPENBLAS_NUM_THREADS='1', OMP_NUM_THREADS='1', MKL_NUM_THREADS='1',
                                   AFM_DISABLE_HARDWARE_MIDI='1')
        Path(private_environment['TEMP']).mkdir(exist_ok=True)
        started = time.monotonic()
        with log.open('wb') as output:
            if cancelled.is_set():
                return dict(exitCode=130, seconds=0, error='Suite cancelled before process startup', command=command, log=str(log))
            child = subprocess.Popen(effective, cwd=self.root, env=private_environment,
                                     stdout=output, stderr=subprocess.STDOUT,
                                     creationflags=subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0,
                                     start_new_session=os.name != 'nt')
            tree = ProcessTree(child)
            try:
                while child.poll() is None:
                    if cancelled.is_set() or time.monotonic() - started >= timeout:
                        tree.close()
                        if child.poll() is None:
                            child.kill()
                        child.wait(timeout=15)
                        return dict(exitCode=124, seconds=round(time.monotonic() - started, 3),
                                    error='Suite cancelled' if cancelled.is_set() else 'Suite timed out',
                                    command=command, log=str(log))
                    time.sleep(.1)
                return dict(exitCode=child.returncode, seconds=round(time.monotonic() - started, 3),
                            command=command, log=str(log))
            finally:
                tree.close()

    def cleanup(self, *, remove_root=False):
        failures = []
        # Remove junctions first. Never recursively traverse a source-tree link.
        remaining_links = []
        for path in self.links:
            try:
                path.rmdir() if os.name == 'nt' else path.unlink()
            except FileNotFoundError:
                pass
            except OSError as error:
                failures.append(dict(path=str(path), error=str(error)))
                remaining_links.append(path)
        self.links = remaining_links
        if remove_root and not remaining_links and self.root.exists():
            last_error = None
            for _ in range(10):
                try:
                    shutil.rmtree(self.root)
                    return failures
                except OSError as error:
                    last_error = error
                    time.sleep(0.1)
            if last_error is not None and self.root.exists():
                failures.append(dict(path=str(self.root), error=str(last_error)))
                return failures
        for name in ('app', 'models', 'ui/dist'):
            path = self.root / name
            if not path.exists():
                continue
            try:
                if not path.resolve().is_relative_to(self.root.resolve()):
                    raise ValueError(f'Cleanup escaped private workspace: {path}')
                shutil.rmtree(path)
            except (OSError, ValueError) as error:
                failures.append(dict(path=str(path), error=str(error)))
        return failures

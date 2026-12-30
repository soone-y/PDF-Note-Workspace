"""Lifetime of reproducible files created by one Windows UI smoke run."""
import ctypes as ct
from ctypes import wintypes as wt
from functools import wraps
import msvcrt
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys

_ROOT = Path(__file__).resolve().parents[2] / 'out/tests'
_kernel = ct.WinDLL('kernel32', use_last_error=True)
_open = _kernel.CreateFileW
_open.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
_open.restype = wt.HANDLE
_set_info = _kernel.SetFileInformationByHandle
_set_info.argtypes = [wt.HANDLE, ct.c_int, wt.LPVOID, wt.DWORD]
_set_info.restype = wt.BOOL
_kernel.CloseHandle.argtypes = [wt.HANDLE]


def _check_parent(path):
    if '..' in path.parts or not path.parent.is_relative_to(_ROOT):
        raise ValueError(f'Outside test output: {path}')
    for folder in path.parents:
        if folder.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f'Redirected test output: {folder}')
        if folder == _ROOT.parent:
            break


def _remove(path, original):
    _check_parent(path)
    # Open the entry itself, exclusively. Mark only the checked handle for deletion,
    # so a rename or replacement cannot redirect a subsequent path-based unlink.
    delete, read_attributes, open_existing, open_reparse = 0x10000, 0x80, 3, 0x200000
    handle = _open(str(path), delete | read_attributes, 0, None, open_existing, open_reparse, None)
    if handle == wt.HANDLE(-1).value:
        raise ct.WinError(ct.get_last_error())
    try:
        fd = msvcrt.open_osfhandle(handle, os.O_RDONLY)
    except BaseException:
        _kernel.CloseHandle(handle)
        raise
    try:
        current = os.fstat(fd)
        if (not original.st_ino or not os.path.samestat(current, original) or current.st_nlink != 1
                or current.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise RuntimeError('file identity or link count changed')
        disposition = wt.BOOL(True)
        if not _set_info(handle, 4, ct.byref(disposition), ct.sizeof(disposition)):  # FileDispositionInfo
            raise ct.WinError(ct.get_last_error())
    finally:
        os.close(fd)
    try:
        path.lstat()
    except FileNotFoundError:
        return
    raise RuntimeError('path still present after cleanup')


class SmokeFiles:
    def __init__(self):
        self.files = {}
        self.processes = []

    def create(self, path):
        _check_parent(path)
        stream = path.open('x+b')
        try:
            self.files[path] = os.fstat(stream.fileno())
        except BaseException:
            stream.close()
            print(f'Cleanup unconfirmed: {path} (identity unavailable)', file=sys.stderr)
            raise
        return stream

    def copy(self, source, destination):
        source, destination = Path(source), Path(destination)
        with source.open('rb') as src, self.create(destination) as dst:
            shutil.copyfileobj(src, dst)
        return destination

    def launch(self, *args, **kwargs):
        process = subprocess.Popen(*args, **kwargs)
        self.processes.append(process)
        return process

    def cleanup(self):
        active = [p.pid for p in self.processes if p.poll() is None]
        errors = []
        for path, original in self.files.items():
            try:
                if active:
                    raise RuntimeError(f'processes still active: {active}')
                _remove(path, original)
            except Exception as error:
                errors.append(f'{path}: {error}')
        if errors:
            raise RuntimeError('Smoke cleanup incomplete:\n' + '\n'.join(errors))
        if self.files:
            print(f'Cleanup verified: {len(self.files)} temporary files', flush=True)


def with_smoke_files(check):
    @wraps(check)
    def run():
        files = SmokeFiles()
        try:
            result = check(files)
        except BaseException:
            try:
                files.cleanup()
            except Exception as error:
                print(error, file=sys.stderr, flush=True)
            raise
        files.cleanup()
        return result
    return run

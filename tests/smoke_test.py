"""Runs a copy of the built exe on its own and checks that its window opens and it carries the right version.

    python tests/smoke_test.py dist/MediaCast.exe 1.0.0
"""
import ctypes, os, shutil, subprocess, sys, tempfile, time
from ctypes import wintypes
exe, version = os.path.abspath(sys.argv[1]), sys.argv[2]
got = subprocess.run(["powershell", "-NoProfile", "-Command", "$v = (Get-Item -LiteralPath $env:EXE).VersionInfo; \"$($v.FileVersion) $($v.ProductVersion) $($v.FileVersionRaw)\""],
                     env={**os.environ, "EXE": exe}, capture_output=True, text=True).stdout.strip()
if got != f"{version} {version} {version}.0": sys.exit(f"FAIL: the exe says '{got}', expected {version}")
user = ctypes.windll.user32
def window(pid):
    found = []
    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def each(h, _):
        owner, name = wintypes.DWORD(), ctypes.create_unicode_buffer(64)
        user.GetWindowThreadProcessId(h, ctypes.byref(owner)); user.GetClassNameW(h, name, 64)
        if owner.value == pid and name.value == "MediaCastWindow" and user.IsWindowVisible(h): found.append(h)
        return True
    user.EnumWindows(each, 0)
    return bool(found)
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
    p = subprocess.Popen([shutil.copy(exe, d), "--box", "http://127.0.0.1:9/d.xml"], cwd=d)     # no such TV, and off the network
    try:
        end = time.time() + 20
        while not window(p.pid) and p.poll() is None and time.time() < end: time.sleep(.2)
        opened = window(p.pid)
        time.sleep(4)      # past the splash screen
        if not opened or p.poll() is not None: sys.exit(f"FAIL: window opened: {opened}, exit code: {p.poll()}")
    finally:
        p.kill(); p.wait()
print(f"smoke test passed: {version} opens")

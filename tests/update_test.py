"""Checks the update banner of a built exe against a pretend GitHub, in copies that run at the same time.

    python tests/update_test.py dist/MediaCast.exe [folder for pictures]
"""
import ctypes as C, http.server, os, shutil, subprocess, sys, tempfile, threading, time
from concurrent.futures import ThreadPoolExecutor
from ctypes import wintypes as W
exe, pictures = os.path.abspath(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else None
u, g = C.windll.user32, C.windll.gdi32
u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
bad, asked = 0, []
def check(what, ok):
    global bad
    bad += not ok; print("ok  " if ok else "FAIL", what, flush=True)

class GitHub(http.server.BaseHTTPRequestHandler):      # /<test>/<version>
    def do_HEAD(self):
        _, test, version = self.path.split("/"); asked.append(test)
        self.send_response(404 if version == "none" else 302)
        if version != "none": self.send_header("Location", f"http://127.0.0.1:9/o/r/releases/tag/v{version}")
        self.end_headers()
    def log_message(self, *a): pass
server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), GitHub); threading.Thread(target=server.serve_forever, daemon=True).start()

def window(pid):
    out = []
    @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
    def each(h, _):
        p, t = W.DWORD(), C.create_unicode_buffer(64); u.GetWindowThreadProcessId(h, C.byref(p)); u.GetClassNameW(h, t, 64)
        if p.value == pid and t.value == "MediaCastWindow" and u.IsWindowVisible(h): out.append(h)
        return True
    u.EnumWindows(each, 0); return out[0] if out else None
def click(h, right, y):      # from the right-hand edge, in DIPs below the title bar
    r = W.RECT(); u.GetClientRect(h, C.byref(r)); s = u.GetDpiForWindow(h) / 96
    at = int((y + 36) * s) << 16 | int(r.right - right * s)
    u.PostMessageW(h, 0x201, 1, at); u.PostMessageW(h, 0x202, 0, at); time.sleep(1)
def picture(h, name):
    from PIL import Image
    r = W.RECT(); u.GetClientRect(h, C.byref(r)); w, n = r.right, r.bottom
    for f in (u.GetDC, g.CreateCompatibleDC, g.CreateCompatibleBitmap): f.restype = C.c_void_p
    dc = u.GetDC(None); mem = g.CreateCompatibleDC(C.c_void_p(dc)); bmp = g.CreateCompatibleBitmap(C.c_void_p(dc), w, n)
    g.SelectObject(C.c_void_p(mem), C.c_void_p(bmp)); u.PrintWindow(h, C.c_void_p(mem), 3)
    b = C.create_string_buffer(w * n * 4); g.GetBitmapBits(C.c_void_p(bmp), len(b), b)
    Image.frombuffer("RGB", (w, n), b, "raw", "BGRX", 0, 1).save(os.path.join(pictures, name + ".png"))
DOWNLOAD, SKIP = (110, 88), (36, 88)
def run(d, test, version, clicks=(), ini="", pic=None):
    """Opens the app, clicks, exits it properly. Gives its log and settings."""
    if ini: open(os.path.join(d, "mediacast.ini"), "w").write(ini)
    log = os.path.join(d, "mediacast.log")
    if os.path.exists(log): os.remove(log)
    p = subprocess.Popen([os.path.join(d, "MediaCast.exe"), "--box", "http://127.0.0.1:9/d.xml", "--update-from", f"http://127.0.0.1:{server.server_port}/{test}/{version}"], cwd=d)
    try:
        end = time.time() + 15
        while not window(p.pid) and time.time() < end: time.sleep(.1)
        h = window(p.pid); time.sleep(5)
        if pic and pictures: picture(h, pic)
        for c in clicks: click(h, *c)
        u.PostMessageW(h, 0x111, 102, 0); p.wait(20)
    finally:
        if p.poll() is None: p.kill(); p.wait()
    read = lambda f: open(f, encoding="utf-8").read() if os.path.exists(f) else ""
    return read(log), read(os.path.join(d, "mediacast.ini"))
def fresh(f):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d: shutil.copy(exe, os.path.join(d, "MediaCast.exe")); f(d)
FOUND, OPENED = "update: 99.0.0 is available", "update: opening the download page"

def newer(d):
    log, _ = run(d, "newer", "99.0.0", [DOWNLOAD], pic="dark", ini="theme=dark\n")
    check("a newer version shows the banner, and Download opens the page", FOUND in log and OPENED in log)
def skip(d):
    log, ini = run(d, "skip", "99.0.0", [SKIP, DOWNLOAD], pic="light", ini="theme=light\n")
    check("X closes the banner and is remembered", FOUND in log and OPENED not in log and "skip_update=99.0.0" in ini)
    log, _ = run(d, "skip", "99.0.0", [DOWNLOAD]); check("a skipped version stays away", "update:" not in log)
    log, _ = run(d, "skip", "99.0.1", [DOWNLOAD]); check("the one after it shows", "99.0.1 is available" in log and OPENED in log)
def older(d):
    log, _ = run(d, "older", "0.9.0", [DOWNLOAD], pic="none"); check("an older version is ignored", "older" in asked and "update:" not in log)
def missing(d):
    log, _ = run(d, "missing", "none", [DOWNLOAD]); check("no answer is silent", "missing" in asked and "update:" not in log)
def off(d):
    log, ini = run(d, "off", "99.0.0", [DOWNLOAD], ini="check_updates=0\n"); check("check_updates=0 asks nothing, and is kept", "off" not in asked and "update:" not in log and "check_updates=0" in ini)
with ThreadPoolExecutor(5) as pool:
    for r in [pool.submit(fresh, f) for f in (newer, skip, older, missing, off)]: r.result()
print("FAILED" if bad else "all update checks passed"); sys.exit(bad != 0)

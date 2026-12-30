"""Closing the app while the TV is paused (connected, but not reading) must not hang.
Usage: python close_paused_test.py <MediaCast.exe> <large media file> <fake box port>
Start fake_box.py on that port first."""
import ctypes as C, ctypes.wintypes as W, os, re, socket, subprocess, sys, time, urllib.request
exe, media, port = sys.argv[1], sys.argv[2], sys.argv[3]
u = C.WinDLL("user32"); u.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
PROC = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
def windows(pid):
    out = []
    def each(h, _):
        p = W.DWORD(); u.GetWindowThreadProcessId(W.HWND(h), C.byref(p))
        t = C.create_unicode_buffer(99); u.GetWindowTextW(W.HWND(h), t, 99)
        if p.value == pid and u.IsWindowVisible(W.HWND(h)): out.append((h, t.value))
        return True
    u.EnumWindows(PROC(each), 0); return out
def box(action):
    q = urllib.request.Request(f"http://127.0.0.1:{port}/AVTransport", b"<x/>", {"SOAPACTION": f'"x#{action}"'})
    return urllib.request.urlopen(q).read().decode()
with open(os.path.join(os.path.dirname(exe), "mediacast.ini"), "w", encoding="utf-8") as f: f.write("last_dir=" + os.path.dirname(media) + "\n")
p = subprocess.Popen([exe, "--box", f"http://127.0.0.1:{port}/d.xml"]); time.sleep(2.5)
h = next(w for w, t in windows(p.pid) if t == "MediaCast (test)")
u.PostMessageW(h, 0x100, 0x28, 0); u.PostMessageW(h, 0x100, 0x0D, 0); time.sleep(3)      # Down, Enter: cast the first file
m = re.search(r"<TrackURI>http://127.0.0.1:(\d+)(/media\S+?)</", box("GetPositionInfo"))
s = socket.create_connection(("127.0.0.1", int(m[1]))); s.sendall(f"GET {m[2]} HTTP/1.1\r\nHost: x\r\n\r\n".encode())
print("stream started:", s.recv(12)); box("Pause"); time.sleep(2.5)                        # connected, no longer reading
u.PostMessageW(h, 0x10, 0, 0); time.sleep(.7)                                             # X only hides it...
assert p.poll() is None and not u.IsWindowVisible(W.HWND(h)), "X should hide the window, not quit"
u.PostMessageW(h, 0x111, 102, 0); time.sleep(.7)                                          # ...Exit in the tray menu quits
for w, t in windows(p.pid):
    if t == "Close MediaCast?": u.PostMessageW(w, 0x111, 1, 0); print("close confirmed")
t0 = time.time()
try: p.wait(8); print(f"PASS closed in {time.time() - t0:.1f} s"); code = 0
except subprocess.TimeoutExpired: print("FAIL still running after 8 s"); p.kill(); code = 1
sys.exit(code)

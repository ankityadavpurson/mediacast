"""The PC's volume keys control the TV while a film is on, and the PC otherwise.
Usage: python volume_keys_test.py <copy of MediaCast.exe> <media file> <fake box port>
Start fake_box.py on that port first. Really presses the volume keys, so close other MediaCasts that are playing;
the PC's own volume is put back at the end. Use a copy: this replaces the mediacast.ini beside it."""
import ctypes as C, ctypes.wintypes as W, os, re, subprocess, sys, time, urllib.request
exe, media, port = sys.argv[1:4]
u, ole = C.WinDLL("user32"), C.OleDLL("ole32")
u.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
def guid(s): b = (C.c_byte * 16)(); ole.CLSIDFromString(s, b); return b
def com(p, n, *a, types=()):                                                # calls method n of a COM object
    f = C.cast(C.cast(p, C.POINTER(C.c_void_p))[0], C.POINTER(C.c_void_p))[n]
    return C.WINFUNCTYPE(C.HRESULT, C.c_void_p, *types)(f)(p, *a)
P = C.c_void_p
ole.CoInitialize(None); en, dev, ep = P(), P(), P()
ole.CoCreateInstance(guid("{BCDE0395-E52F-467C-8E3D-C4579291692E}"), None, 23, guid("{A95664D2-9614-4F35-A746-DE8DB63617E6}"), C.byref(en))
com(en, 4, 0, 1, C.byref(dev), types=(C.c_int, C.c_int, P))                 # GetDefaultAudioEndpoint
com(dev, 3, guid("{5CDF2C82-841E-4546-9722-0CF74078229A}"), 23, None, C.byref(ep), types=(P, C.c_uint, P, P))
def pc():
    v, m = C.c_float(), C.c_int()
    com(ep, 9, C.byref(v), types=(P,)); com(ep, 15, C.byref(m), types=(P,)); return round(v.value, 3), m.value
def setPc(s): com(ep, 7, s[0], None, types=(C.c_float, P)); com(ep, 14, s[1], None, types=(C.c_int, P))
bad = 0
def check(n, ok):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", n)
def ask(service, action, tag):
    q = urllib.request.Request(f"http://127.0.0.1:{port}/{service}", b"<x/>", {"SOAPACTION": f'"x#{action}"'})
    return re.search(f"<{tag}>(.*?)</", urllib.request.urlopen(q).read().decode())[1]
tv = lambda: (int(ask("RenderingControl", "GetVolume", "CurrentVolume")), int(ask("RenderingControl", "GetMute", "CurrentMute")))
state = lambda: ask("AVTransport", "GetTransportInfo", "CurrentTransportState")
MUTE, DOWN, UP, CTRL = 0xAD, 0xAE, 0xAF, 0x11
def press(k, times=1, ctrl=False):
    if ctrl: u.keybd_event(CTRL, 0, 0, 0)
    for _ in range(times): u.keybd_event(k, 0, 1, 0); u.keybd_event(k, 0, 3, 0); time.sleep(.05)
    if ctrl: u.keybd_event(CTRL, 0, 2, 0)
    time.sleep(1.5)
def send(m, w=0, wait=1.5): u.PostMessageW(main, m, w, 0); time.sleep(wait)
with open(os.path.join(os.path.dirname(exe), "mediacast.ini"), "w", encoding="utf-8") as f: f.write("last_dir=" + os.path.dirname(media) + "\ntray_hint=1\n")
before = pc()
app = subprocess.Popen([exe, "--box", f"http://127.0.0.1:{port}/d.xml"]); time.sleep(2.5)
try:
    main = u.FindWindowW("MediaCastWindow", "MediaCast (test)")
    setPc((.1, 0)); time.sleep(.3); p, t = pc(), tv()
    press(UP); check("with no film on, the key changes the PC", pc()[0] > p[0] and tv() == t)
    setPc((.1, 0)); send(0x100, 0x28, .2); send(0x100, 0x0D, 4); check("film is playing", state() == "PLAYING")
    send(0x10); p, t = pc(), tv()                                           # X: hidden from here on
    press(UP, 5); check("five presses raise the TV by 10", tv() == (t[0] + 10, 0))
    press(DOWN, 2); check("two lower it by 4", tv() == (t[0] + 6, 0))
    press(MUTE); check("mute key mutes the TV", tv()[1] == 1)
    press(MUTE); check("and unmutes it", tv()[1] == 0)
    check("the PC's volume stayed put", pc() == p)
    t = tv(); press(UP, ctrl=True); check("with Ctrl the key changes the PC", pc()[0] > p[0] and tv() == t)
    send(0x111, 104); p = pc(); press(UP); check("paused, it is still the TV's", state() == "PAUSED_PLAYBACK" and tv()[0] == t[0] + 2 and pc() == p)
    send(0x111, 104); urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{port}/AVTransport", b"<x/>", {"SOAPACTION": '"x#Stop"'})).read()
    time.sleep(4); p, t = pc(), tv(); press(UP); check("after the film stops, the PC's again", pc()[0] > p[0] and tv() == t)
finally:
    if app.poll() is None: app.kill()
    setPc(before)
check("the PC's volume was put back", pc() == before)
print("FAILED" if bad else "all volume key checks passed"); sys.exit(bad != 0)

"""X hides the window, and the tray icon's mini player and the taskbar buttons control the TV.
Usage: python tray_test.py <copy of MediaCast.exe> <media file> <fake box port> [picture of the mini player.png]
Start fake_box.py on that port first; with HUNG=1 set for both, checks what a TV that ignores commands leads to.
With MORE=<port>,<port> naming further pretend TVs, checks switching between them instead.
Run one at a time: the mini player closes when another window takes the focus. Use a copy: this replaces the mediacast.ini beside it. The picture needs Pillow."""
import ctypes as C, ctypes.wintypes as W, os, re, subprocess, sys, time, urllib.request
exe, media, port = sys.argv[1:4]
u, g = C.WinDLL("user32"), C.WinDLL("gdi32")
u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
u.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
PROC = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
bad = 0
def check(n, ok):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", n)
def window(cls):
    out = []
    def each(h, _):
        p = W.DWORD(); u.GetWindowThreadProcessId(W.HWND(h), C.byref(p))
        t = C.create_unicode_buffer(99); u.GetClassNameW(W.HWND(h), t, 99)
        if p.value == app.pid and t.value == cls: out.append(h)
        return True
    u.EnumWindows(PROC(each), 0); return out[0] if out else None
def ask(service, action, tag):
    q = urllib.request.Request(f"http://127.0.0.1:{port}/{service}", b"<x/>", {"SOAPACTION": f'"x#{action}"'})
    return re.search(f"<{tag}>(.*?)</", urllib.request.urlopen(q).read().decode())[1]
state = lambda: ask("AVTransport", "GetTransportInfo", "CurrentTransportState")
def pos(): h, m, s = map(int, ask("AVTransport", "GetPositionInfo", "RelTime").split(":")); return h * 3600 + m * 60 + s
volume = lambda: int(ask("RenderingControl", "GetVolume", "CurrentVolume"))
shown = lambda h: bool(u.IsWindowVisible(W.HWND(h)))
def send(h, m, w=0, l=0, wait=1.5): u.PostMessageW(h, m, w, l); time.sleep(wait)
def click(x, y):
    s = u.GetDpiForWindow(W.HWND(mini)) / 96; l = int(y * s) << 16 | int(x * s)
    u.PostMessageW(mini, 0x201, 1, l); send(mini, 0x202, 0, l)
def picture(h, file):
    from PIL import Image
    r = W.RECT(); u.GetClientRect(W.HWND(h), C.byref(r)); w, n = r.right, r.bottom
    for f in (u.GetDC, g.CreateCompatibleDC, g.CreateCompatibleBitmap): f.restype = C.c_void_p
    dc = u.GetDC(None); mem = g.CreateCompatibleDC(C.c_void_p(dc)); bmp = g.CreateCompatibleBitmap(C.c_void_p(dc), w, n)
    g.SelectObject(C.c_void_p(mem), C.c_void_p(bmp)); u.PrintWindow(W.HWND(h), C.c_void_p(mem), 3)
    b = C.create_string_buffer(w * n * 4); g.GetBitmapBits(C.c_void_p(bmp), len(b), b)
    Image.frombuffer("RGB", (w, n), b, "raw", "BGRX", 0, 1).save(file)
TRAY, SHOWME, SELECT = 0x8005, 0x8006, 1 << 16 | 0x400
with open(os.path.join(os.path.dirname(exe), "mediacast.ini"), "w", encoding="utf-8") as f: f.write("last_dir=" + os.path.dirname(media) + "\ntray_hint=1\n")
ports = [port] + [p for p in os.environ.get("MORE", "").split(",") if p]
app = subprocess.Popen([exe, "--box", ",".join(f"http://127.0.0.1:{p}/d.xml" for p in ports)]); time.sleep(2.5)
try:
    main, mini = window("MediaCastWindow"), window("MediaCastMini")
    send(main, 0x100, 0x28, 0, .2); send(main, 0x100, 0x0D, 0, 4)          # Down, Enter: cast the first file
    if len(ports) > 1:
        def each():                                                         # what every TV is doing
            global port
            r = []
            for port in ports: r.append(state())
            return r
        row = lambda i: 48 + 54 * min(i, 3) + 27                            # four fit; the chosen one is kept in view
        n = len(ports) - 1; start = each(); one = start.index("PLAYING")
        check("film is playing on one TV", start.count("PLAYING") == 1)
        send(main, 0x10); send(mini, TRAY, 0, SELECT)
        click(60, 24)
        if len(sys.argv) > 4: picture(mini, sys.argv[4])
        if n < 3: click(128, 168); check("the list covers the controls", each() == start)
        send(mini, 0x100, 0x1B); check("Esc closes only the list", shown(mini))
        send(mini, 0x100, 0x54)                                             # T, down to the last, Enter
        for _ in ports: send(mini, 0x100, 0x28, 0, .1)
        if len(sys.argv) > 4: time.sleep(.3); picture(mini, sys.argv[4] + ".last.png")
        send(mini, 0x100, 0x0D)
        send(mini, 0x100, 0x20); check("the last TV has nothing to play, and the first plays on", each() == start)
        click(60, 24); send(mini, 0x20A, 120 * 9 << 16); click(100, row(one))  # wheel to the top, click the first
        click(128, 168); time.sleep(1); check("clicking a TV controls it", each()[one] == "PAUSED_PLAYBACK")
        send(main, 0x111, 0x1800 << 16 | 104); check("taskbar buttons follow", each()[one] == "PLAYING")
        raise SystemExit(print("FAILED" if bad else "all switching checks passed") or bad != 0)
    if "HUNG" in os.environ:
        log = lambda: open(os.path.join(os.path.dirname(exe), "mediacast.log"), encoding="utf-8").read()
        time.sleep(2); send(mini, TRAY, 0, SELECT)
        n = log().count("stopped obeying"); click(128, 168); time.sleep(4.5)
        check("Pause on a hung TV says so", log().count("stopped obeying") == n + 1)
        if len(sys.argv) > 4: picture(mini, sys.argv[4])
        click(200, 168); time.sleep(4.5); check("so does Stop", log().count("stopped obeying") == n + 2)
        send(main, 0x100, 0x0D, 0, .5); time.sleep(1); click(270, 168)        # cast again: refused after 16 s
        if len(sys.argv) > 4: picture(mini, sys.argv[4] + ".waiting.png")
        time.sleep(17); check("a refused film is not sent again", log().count("stopped obeying") == n + 3 and log().count("SetAVTransportURI: ") == 1)
        raise SystemExit(print("FAILED" if bad else "all hung-TV checks passed") or bad != 0)
    check("film is playing", state() == "PLAYING")
    send(main, 0x10)                                                        # X
    check("X hides the window and the film plays on", app.poll() is None and not shown(main) and state() == "PLAYING")
    send(mini, TRAY, 0, SELECT); check("icon opens the mini player", shown(mini) and not shown(main))
    if len(sys.argv) > 4: picture(mini, sys.argv[4])
    click(128, 168); check("mini player pauses", state() == "PAUSED_PLAYBACK")
    p = pos(); click(270, 168); check("mini player skips 15 s", 13 <= pos() - p <= 17)
    v = volume(); click(324, 236); check("mini player volume", volume() == v + 2)
    send(mini, 0x100, 0x20); check("Space plays", state() == "PLAYING")
    send(mini, 0x100, 0x1B); check("Esc closes the mini player", not shown(mini))
    send(main, 0x111, 0x1800 << 16 | 104); check("taskbar button pauses", state() == "PAUSED_PLAYBACK")
    send(main, SHOWME); check("starting it again shows the window", shown(main))
    send(main, 0x10); send(main, 0x111, 102)                                # Exit, with a film paused
    box = window("#32770"); check("Exit asks first", box is not None)
    send(box, 0x111, 2); check("Cancel keeps it running", app.poll() is None)
    send(main, 0x111, 102); send(window("#32770"), 0x111, 1, 0, 3); check("Exit quits", app.poll() == 0)
finally:
    if app.poll() is None: app.kill()
print("FAILED" if bad else "all tray checks passed"); sys.exit(bad != 0)

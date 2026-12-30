"""A pretend TV box, so casting can be tested without touching the real one.
Usage: python fake_box.py [port] [speed]   (speed 10 = plays ten times too fast)
Logs every command and media request to stdout."""
import re, sys, threading, time, html, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9100
SPEED = float(sys.argv[2]) if len(sys.argv) > 2 else 1
S = dict(state="NO_MEDIA_PRESENT", uri="", meta="", dur=0, base=0.0, at=0.0, vol=30, mute="0")
L = threading.RLock()
def log(*a): print(*a, flush=True)
def hms(s): s = int(s); return f"{s//3600:02d}:{s%3600//60:02d}:{s%60:02d}"
def pos():
    p = S["base"] + ((time.time() - S["at"]) * SPEED if S["state"] == "PLAYING" else 0)
    if S["dur"] and p >= S["dur"]:
        S.update(state="STOPPED", base=0.0); log("END of", S["uri"]); return 0
    return p
def fetch(uri):
    try:
        r = urllib.request.urlopen(urllib.request.Request(uri, headers={"Range": "bytes=0-99999"}), timeout=5)
        log("MEDIA", r.status, r.headers["Content-Range"], len(r.read()), r.headers["Content-Type"])
    except Exception as e: log("MEDIA FAILED", e)
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def out(self, code, body):
        b = body.encode(); self.send_response(code); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        svc = "".join(f"<service><serviceType>urn:schemas-upnp-org:service:{n}:1</serviceType><controlURL>/{n}</controlURL></service>" for n in ("AVTransport", "RenderingControl"))
        self.out(200, f"<root><device><friendlyName>Fake TV</friendlyName><serviceList>{svc}</serviceList></device></root>")
    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        act = self.headers["SOAPACTION"].strip('"').split("#")[1]
        arg = lambda n: html.unescape((re.search(f"<{n}>(.*?)</{n}>", body, re.S) or [0, ""])[1])
        r = {}
        with L:
            p = pos()
            if not act.startswith("Get"): log(act, arg("CurrentURI") or arg("Target") or arg("DesiredVolume") or arg("DesiredMute"))
            if act == "SetAVTransportURI":
                m = arg("CurrentURIMetaData"); d = re.search(r'duration="(\d+):(\d+):(\d+)', m)
                S.update(uri=arg("CurrentURI"), meta=m, state="STOPPED", base=0.0, dur=sum(int(x) * k for x, k in zip(d.groups(), (3600, 60, 1))) if d else 0)
                threading.Thread(target=fetch, args=(S["uri"],), daemon=True).start()
            elif act == "Play": S.update(state="PLAYING", at=time.time())
            elif act == "Pause": S.update(state="PAUSED_PLAYBACK", base=p)
            elif act == "Stop": S.update(state="STOPPED", base=0.0)
            elif act == "Seek":
                h, m, s = map(int, arg("Target").split(":")); S.update(base=h * 3600 + m * 60 + s, at=time.time())
            elif act == "SetVolume": S["vol"] = int(arg("DesiredVolume"))
            elif act == "SetMute": S["mute"] = arg("DesiredMute")
            elif act == "GetTransportInfo": r = {"CurrentTransportState": S["state"]}
            elif act == "GetPositionInfo": r = {"TrackDuration": hms(S["dur"]), "TrackMetaData": html.escape(S["meta"]), "TrackURI": html.escape(S["uri"]), "RelTime": hms(p)}
            elif act == "GetVolume": r = {"CurrentVolume": S["vol"]}
            elif act == "GetMute": r = {"CurrentMute": S["mute"]}
        self.out(200, f'<s:Envelope><s:Body><u:{act}Response>' + "".join(f"<{k}>{v}</{k}>" for k, v in r.items()) + f"</u:{act}Response></s:Body></s:Envelope>")
log("fake box on", PORT)
ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()

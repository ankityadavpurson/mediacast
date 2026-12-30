"""A pretend TV box, so casting can be tested without touching the real one.
Usage: python fake_box.py [port] [speed] [refusals]
speed 10 = plays ten times too fast; refusals 2 = refuses each command twice first, like a busy TV
Environment: SLOW=7 answers Play after 7 s and refuses commands meanwhile, STUCK=1 says STOPPED while playing,
HUNG=1 plays on whatever it is told, as the Jio box can,
NAME="Bedroom TV" sets its name, MEMORY=1 starts a film near where it was last, as the Jio box does.
Logs every command and media request to stdout."""
import os, re, sys, threading, time, html, http.client, urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9100
SPEED = float(sys.argv[2]) if len(sys.argv) > 2 else 1
HUNG = "HUNG" in os.environ
SLOW, STUCK, MEMORY = float(os.environ.get("SLOW", 0)), "STUCK" in os.environ or HUNG, "MEMORY" in os.environ
busy = [0.0]; places = {}
NAME, HOST = os.environ.get("NAME", "Fake TV"), os.environ.get("HOST", "127.0.0.1")   # HOST=127.0.0.2 gives it its own address
REFUSE = int(sys.argv[3]) if len(sys.argv) > 3 else 0
tries = {}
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
        u = urllib.parse.urlparse(uri)
        c = http.client.HTTPConnection(u.hostname, u.port or 80, timeout=5, source_address=(HOST, 0))
        c.request("GET", u.path + ("?" + u.query if u.query else ""), headers={"Range": "bytes=0-99999"})
        r = c.getresponse()
        log("MEDIA", r.status, r.headers["Content-Range"], len(r.read()), r.headers["Content-Type"])
    except Exception as e: log("MEDIA FAILED", e)
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def out(self, code, body):
        b = body.encode(); self.send_response(code); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        svc = "".join(f"<service><serviceType>urn:schemas-upnp-org:service:{n}:1</serviceType><controlURL>/{n}</controlURL></service>" for n in ("AVTransport", "RenderingControl", "ConnectionManager"))
        self.out(200, f"<root><device><friendlyName>{NAME}</friendlyName><manufacturer>Tests &amp; Co</manufacturer><modelName>Pretend 1</modelName><modelDescription>Pretend Media Renderer</modelDescription><UDN>uuid:13933a1c-0000-1ce7-9524-{PORT:012d}</UDN><dlna:X_DLNADOC>DMR-1.50</dlna:X_DLNADOC><serviceList>{svc}</serviceList></device></root>")
    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        act = self.headers["SOAPACTION"].strip('"').split("#")[1]
        arg = lambda n: html.unescape((re.search(f"<{n}>(.*?)</{n}>", body, re.S) or [0, ""])[1])
        r = {}
        if time.time() < busy[0] and act in ("Play", "Pause", "Seek", "Stop"):
            log("busy, refused", act); return self.out(500, "<s:Fault><errorCode>501</errorCode><errorDescription>Action Failed</errorDescription></s:Fault>")
        if SLOW and act == "Play": log("Play received"); busy[0] = time.time() + SLOW; time.sleep(SLOW)
        if HUNG and act == "Stop": log("hung, ignored Stop"); return self.out(200, "<ok/>")
        if HUNG and act == "SetAVTransportURI" and S["state"] == "PLAYING":
            time.sleep(16); log("hung, refused a film"); return self.out(500, "<s:Fault><errorCode>501</errorCode></s:Fault>")
        if STUCK and act == "Pause":
            log("stuck, refused Pause"); return self.out(500, "<s:Fault><errorCode>701</errorCode></s:Fault>")
        if REFUSE and act in ("Play", "Pause", "Seek"):
            tries[act] = tries.get(act, 0) + 1
            if tries[act] % (REFUSE + 1):
                log("refused", act); return self.out(500, "<s:Fault><errorCode>501</errorCode><errorDescription>Action Failed</errorDescription></s:Fault>")
        with L:
            p = pos()
            title = lambda m: (re.search("<dc:title>(.*?)</dc:title>", m) or [0, ""])[1]
            if p: places[title(S["meta"])] = p
            if not act.startswith("Get"): log(act, arg("CurrentURI") or arg("Target") or arg("DesiredVolume") or arg("DesiredMute"))
            if act == "SetAVTransportURI":
                m = arg("CurrentURIMetaData"); d = re.search(r'duration="(\d+):(\d+):(\d+)', m)
                S.update(uri=arg("CurrentURI"), meta=m, state="STOPPED", base=0.0, dur=sum(int(x) * k for x, k in zip(d.groups(), (3600, 60, 1))) if d else 0)
                if MEMORY: S["base"] = max(0, places.get(title(m), 0) - 10)
                threading.Thread(target=fetch, args=(S["uri"],), daemon=True).start()
            elif act == "Play": S.update(state="PLAYING", at=time.time())
            elif act == "Pause": S.update(state="PAUSED_PLAYBACK", base=p)
            elif act == "Stop": S.update(state="STOPPED", base=0.0)
            elif act == "Seek":
                h, m, s = map(int, arg("Target").split(":")); S.update(base=h * 3600 + m * 60 + s, at=time.time())
            elif act == "SetVolume": S["vol"] = int(arg("DesiredVolume"))
            elif act == "SetMute": S["mute"] = arg("DesiredMute")
            elif act == "GetTransportInfo": r = {"CurrentTransportState": "STOPPED" if STUCK and S["state"] == "PLAYING" else S["state"]}
            elif act == "GetPositionInfo": r = {"TrackDuration": hms(S["dur"]), "TrackMetaData": html.escape(S["meta"]), "TrackURI": html.escape(S["uri"]), "RelTime": hms(p)}
            elif act == "GetVolume": r = {"CurrentVolume": S["vol"]}
            elif act == "GetProtocolInfo": r = {"Sink": "http-get:*:video/mp4:DLNA.ORG_PN=A,http-get:*:video/mp4:*,http-get:*:audio/mpeg:*,http-get:*:audio/L16;channels=1:*,http-get:*:image/png:*"}
            elif act == "GetMute": r = {"CurrentMute": S["mute"]}
        self.out(200, f'<s:Envelope><s:Body><u:{act}Response>' + "".join(f"<{k}>{v}</{k}>" for k, v in r.items()) + f"</u:{act}Response></s:Body></s:Envelope>")
log("fake box on", PORT)
ThreadingHTTPServer((HOST, PORT), H).serve_forever()

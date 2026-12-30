"""Two TVs at once: separate films, queues and commands, and no peeking at each other's files.
Start two pretend TVs with HOST=127.0.0.2 / 127.0.0.3 and one MediaCast with both in --box and its phone remote on.
Usage: python two_tvs_test.py <phone port> <pin> <file A> <file B> <log A> <log B>"""
import http.client, json, re, sys, time, urllib.parse
port, pin, fa, fb, la, lb = int(sys.argv[1]), *sys.argv[2:7]
if port == 8180: sys.exit("8180 may be the real app: start the test copy on its own port")
bad = 0
def check(n, ok):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", n)
def req(m, path, form=None, ck=""):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    c.request(m, path, urllib.parse.urlencode(form) if form else None, {"X-MediaCast": "1", "Cookie": ck})
    r = c.getresponse(); return r.status, json.loads(r.read()), r.getheader("Set-Cookie")
ck = req("POST", "/api/login", {"pin": pin})[2].split(";")[0]
st = lambda tv="": req("GET", "/api/status?tv=" + urllib.parse.quote(tv), ck=ck)[1]
do = lambda tv, a, v="", t="": req("POST", "/api/do", dict(tv=tv, a=a, v=v, t=t), ck)[0]
before = len(st()["tvs"])
do("", "reconnect")                       # "Search again" also finds a TV that was switched on late
for _ in range(20):
    tvs = {t["name"]: t["id"] for t in st()["tvs"] if t["online"]}
    if len(tvs) == 2: break
    time.sleep(.5)
check(f"both TVs listed ({before} before searching again)", len(tvs) == 2)
A, B = tvs["Living Room TV"], tvs["Bedroom TV"]
do(A, "cast", t=fa); do(B, "cast", t=fb); time.sleep(4)
a, b = st(A), st(B)
check("different films at once", a["state"] == b["state"] == "PLAYING" and a["title"] != b["title"])
do(A, "enqueue", t=fb); check("queues are separate", len(st(A)["queue"]) == 1 and not st(B)["queue"])
do(B, "playpause"); do(A, "volume", 70); time.sleep(2.5); a, b = st(A), st(B)
check("pause reaches only one", a["state"] == "PLAYING" and b["state"] == "PAUSED_PLAYBACK")
check("volume reaches only one", a["volume"] == 70 and b["volume"] == 30)
check("autoplay switch is per TV", do(A, "autonext", 0) == 200 and not st(A)["autoNext"] and st(B)["autoNext"])
check("unknown TV refused", do("uuid:nope", "stop") == 409 and st(A)["state"] == "PLAYING")
url = lambda f: re.findall(r"SetAVTransportURI (\S+)", open(f, encoding="utf-8").read())[-1]
def get(u, ip):
    p = urllib.parse.urlparse(u); c = http.client.HTTPConnection(p.hostname, p.port, timeout=5, source_address=(ip, 0))
    try: c.request("GET", p.path + "?" + p.query, headers={"Range": "bytes=0-9"}); return c.getresponse().status
    except OSError: return 0
check("each TV opens its own film", get(url(la), "127.0.0.2") == 206 and get(url(lb), "127.0.0.3") == 206)
check("a TV can't open the other's film", get(url(la), "127.0.0.3") == 404 and get(url(lb), "127.0.0.2") == 404)
check("another device gets nothing", get(url(la), "127.0.0.4") == 0)
print("FAILED" if bad else "all two-TV checks passed"); sys.exit(bad != 0)

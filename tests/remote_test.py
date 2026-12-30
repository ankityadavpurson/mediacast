"""Checks the phone remote's access rules against a test copy of the app.
Usage: python remote_test.py <port> <pin> <media file>"""
import http.client, json, sys, urllib.parse
port, pin, media = int(sys.argv[1]), sys.argv[2], sys.argv[3]
if port == 8180: sys.exit("8180 may be the real app: start the test copy on its own port")
bad = 0
def req(m, path, form=None, cookie=None, host=None, mark=True):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    h = {"Host": host or f"127.0.0.1:{port}"}
    if cookie: h["Cookie"] = cookie
    if m == "POST" and mark: h["X-MediaCast"] = "1"
    c.request(m, path, urllib.parse.urlencode(form or {}) if m == "POST" else None, h)
    r = c.getresponse(); b = r.read()
    return r.status, b, r.getheader("Set-Cookie")
def check(name, ok):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", name)
do = lambda ck, a, v="", t="": req("POST", "/api/do", dict(a=a, v=v, t=t), ck)[0]
check("page loads without PIN", req("GET", "/")[0] == 200)
for p in ("/api/status", "/api/browse"): check(p + " needs PIN", req("GET", p)[0] == 401)
check("commands need PIN", do(None, "stop") == 401)
check("made-up cookie refused", req("GET", "/api/status", cookie="mediacast=" + "0" * 32)[0] == 401)
check("empty cookie refused", req("GET", "/api/status", cookie="mediacast=")[0] == 401)
check("wrong PIN refused", req("POST", "/api/login", {"pin": "x"})[0] == 403)
check("login from another site refused", req("POST", "/api/login", {"pin": pin}, mark=False)[0] == 403)
check("named host refused", req("GET", "/", host="evil.example")[0] == 403)
s, _, ck = req("POST", "/api/login", {"pin": pin})
check("right PIN accepted", s == 200 and "HttpOnly" in ck and "SameSite=Strict" in ck)
ck = ck.split(";")[0]
st = lambda: json.loads(req("GET", "/api/status", cookie=ck)[1])
check("status after PIN", st()["device"] == "Fake TV")
check("command without marker refused", req("POST", "/api/do", {"a": "stop"}, ck, mark=False)[0] == 403)
check("network share path refused", req("GET", "/api/browse?path=" + urllib.parse.quote(r"\\srv\share"), cookie=ck)[0] == 400)
check("cast of non-media refused", do(ck, "cast", t=r"C:\Windows\win.ini") == 400)
check("cast of share path refused", do(ck, "cast", t=r"\\srv\s\a.mp4") == 400)
rows = json.loads(req("GET", "/api/browse?path=" + urllib.parse.quote(media.rsplit("\\", 1)[0]), cookie=ck)[1])["rows"]
check("folder listing", any(r["path"] == media for r in rows))
check("queue add", do(ck, "enqueue", t=media) == 200 and len(st()["queue"]) == 1)
check("stale queue entry refused", do(ck, "remove", 0, "other") == 409)
check("queue remove", do(ck, "remove", 0, st()["queue"][0]) == 200 and not st()["queue"])
check("unknown action refused", do(ck, "format") == 400)
codes = [req("POST", "/api/login", {"pin": "999999x"})[0] for _ in range(5)]
check("locks after 5 wrong PINs", codes == [403] * 4 + [429])
check("right PIN also waits while locked", req("POST", "/api/login", {"pin": pin})[0] == 429)
check("signed-in phone still works", req("GET", "/api/status", cookie=ck)[0] == 200)
print("FAILED" if bad else "all remote checks passed"); sys.exit(bad != 0)

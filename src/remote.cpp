#include "remote.h"
#include "browser.h"
#include "util.h"
#include <bcrypt.h>
#include <memory>

namespace {
constexpr int kFirstPort = 8180;
constexpr int kFreeTries = 5;          // wrong PINs before a wait, which then doubles

std::string randomHex(int bytes) {
    std::vector<unsigned char> b(bytes);
    if (BCryptGenRandom(nullptr, b.data(), bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) throw std::runtime_error("No random numbers available");
    std::string r;
    for (auto c : b) { r += "0123456789abcdef"[c >> 4]; r += "0123456789abcdef"[c & 15]; }
    return r;
}
std::string randomPin() {
    unsigned long long v = std::stoull(randomHex(7), nullptr, 16) % 1000000;
    char b[8];
    sprintf_s(b, "%06d", (int)v);
    return b;
}
std::string header(const std::string& h, const char* name) {
    size_t n = strlen(name);
    for (size_t p = 0; p < h.size();) {
        size_t e = h.find("\r\n", p);
        if (e == std::string::npos) e = h.size();
        if (e - p > n && h[p + n] == ':' && !_strnicmp(h.data() + p, name, n)) {
            size_t v = h.find_first_not_of(' ', p + n + 1);
            return v == std::string::npos || v >= e ? "" : h.substr(v, e - v);
        }
        p = e + 2;
    }
    return {};
}
std::string page() {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10));   // RT_RCDATA
    return r ? std::string((const char*)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r)) : "";
}
std::string jsonText(const std::wstring& s) { return ::jsonText(toUtf8(s)); }
std::string flag(const char* k, bool v) { return std::string("\"") + k + "\":" + (v ? "true" : "false") + ","; }
std::string num(const char* k, long long v) { return std::string("\"") + k + "\":" + std::to_string(v) + ","; }
std::string str(const char* k, const std::wstring& v) { return std::string("\"") + k + "\":" + jsonText(v) + ","; }

std::string statusJson(const Snapshot& s, const std::vector<TvInfo>& tvs) {
    std::string r = "{" + flag("online", s.online) + flag("searching", s.searching) + flag("casting", s.casting) + flag("mute", s.mute) +
        flag("autoNext", s.autoNext) + str("device", s.device) + str("title", s.title) + str("state", toWide(s.state)) + num("pos", s.pos) +
        num("dur", s.dur) + num("volume", s.volume) + str("message", s.message) + num("messageId", s.messageId) + num("messageTone", (int)s.messageTone) + "\"queue\":[";
    for (size_t i = 0; i < s.queue.size(); i++) r += (i ? "," : "") + jsonText(s.queue[i].title);
    r += "],\"tvs\":[";
    for (size_t i = 0; i < tvs.size(); i++) {
        auto& t = tvs[i];
        r += (i ? ",{" : "{") + str("id", toWide(t.id)) + str("name", t.name) + str("title", t.title) + num("pos", t.pos) + flag("online", t.online) +
            flag("searching", t.searching) + flag("casting", t.casting) + "\"state\":" + ::jsonText(t.state) + "}";
    }
    return r + "]," + str("tv", toWide(s.tv)) + "\"v\":2}";
}
std::string listingJson(const std::wstring& path) {
    std::unique_ptr<Listing> l(listFolder(path));
    std::string r = "{" + str("path", l->path) + str("parent", l->path.empty() ? L"" : parentDir(l->path)) + str("error", l->error) + "\"rows\":[";
    bool first = true;
    for (auto& f : l->rows) {
        r += (first ? "{" : ",{") + str("name", f.name) + str("path", f.path) + num("size", (long long)f.size) + "\"dir\":" + (f.dir ? "true}" : "false}");
        first = false;
    }
    return r + "]}";
}
}  // namespace

bool isHomeAddress(in_addr a) {
    auto b = a.S_un.S_un_b;
    return b.s_b1 == 10 || b.s_b1 == 127 || (b.s_b1 == 192 && b.s_b2 == 168) || (b.s_b1 == 172 && b.s_b2 >= 16 && b.s_b2 < 32);
}
bool isAddressHost(const std::string& host) {
    std::string h = host.substr(0, host.find(':'));
    in_addr a;
    return h == "localhost" || inet_pton(AF_INET, h.c_str(), &a) == 1;
}
bool isLocalPath(const std::wstring& p) { return p.size() >= 3 && iswascii(p[0]) && iswalpha(p[0]) && p[1] == ':' && p[2] == '\\'; }

std::map<std::string, std::string> parseForm(const std::string& s) {
    auto decode = [](const std::string& in) {
        std::string r;
        for (size_t i = 0; i < in.size(); i++) {
            if (in[i] == '%' && i + 2 < in.size() && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
                r += (char)std::stoi(in.substr(i + 1, 2), nullptr, 16);
                i += 2;
            } else r += in[i] == '+' ? ' ' : in[i];
        }
        return r;
    };
    std::map<std::string, std::string> r;
    for (size_t p = 0; p < s.size();) {
        size_t e = std::min(s.find('&', p), s.size()), q = s.find('=', p);
        if (q < e) r[decode(s.substr(p, q - p))] = decode(s.substr(q + 1, e - q - 1));
        p = e + 1;
    }
    return r;
}
std::string jsonText(const std::string& s) {
    std::string r = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { r += '\\'; r += c; }
        else if ((unsigned char)c < 32) { char b[8]; sprintf_s(b, "\\u%04x", c); r += b; }
        else r += c;
    }
    return r + "\"";
}

bool RemoteServer::start(bool thisPcOnly) {
    if (running()) return true;
    {
        std::lock_guard g(m_);
        cfg_ = engine_.remote();
        if (cfg_.pin.size() != 6 || cfg_.pin.find_first_not_of("0123456789") != std::string::npos) { cfg_.pin = randomPin(); cfg_.sessions.clear(); }
        cfg_.on = true;
        engine_.setRemote(cfg_);
    }
    for (int port = kFirstPort; port < kFirstPort + 10; port++) {
        SOCKET l = socket(AF_INET, SOCK_STREAM, 0);
        BOOL yes = TRUE;
        setsockopt(l, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char*)&yes, sizeof yes);
        sockaddr_in a{AF_INET, htons((u_short)port)};
        a.sin_addr.s_addr = htonl(thisPcOnly ? INADDR_LOOPBACK : INADDR_ANY);
        if (!bind(l, (sockaddr*)&a, sizeof a) && !listen(l, 16)) {
            stopping_ = false;
            listen_ = l;
            port_ = port;
            thread_ = std::thread([this, l] { acceptLoop(l); });
            logLine("phone remote on, port " + std::to_string(port));
            return true;
        }
        closesocket(l);
    }
    return false;
}
void RemoteServer::stop() {
    if (!running()) return;
    stopping_ = true;
    closesocket(listen_);
    listen_ = INVALID_SOCKET;
    thread_.join();
    { std::lock_guard g(m_); for (SOCKET s : open_) shutdown(s, SD_BOTH); }
    // A phone may be listing a dead network drive; don't wait for that.
    for (int i = 0; active_ && i < 100; i++) Sleep(5);
}
std::string RemoteServer::pin() { std::lock_guard g(m_); return cfg_.pin; }
void RemoteServer::newPin() {
    std::lock_guard g(m_);
    cfg_.pin = randomPin();
    cfg_.sessions.clear();
    fails_ = 0;
    lockedUntil_ = 0;
    engine_.setRemote(cfg_);
}

void RemoteServer::acceptLoop(SOCKET l) {
    for (;;) {
        sockaddr_in from{};
        int n = sizeof from;
        SOCKET s = accept(l, (sockaddr*)&from, &n);
        if (s == INVALID_SOCKET) {
            if (stopping_) return;
            Sleep(50);
            continue;
        }
        std::lock_guard g(m_);
        if (!isHomeAddress(from.sin_addr) || open_.size() >= 24) { closesocket(s); continue; }
        open_.insert(s);
        active_++;
        std::thread([this, s] {
            try { serve(s); } catch (const std::exception& e) { logLine(std::string("remote: ") + e.what()); }
            { std::lock_guard g2(m_); open_.erase(s); }
            closesocket(s);
            active_--;
        }).detach();
    }
}

void RemoteServer::serve(SOCKET s) {
    DWORD tmo = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&tmo, sizeof tmo);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char*)&tmo, sizeof tmo);
    ULONGLONG deadline = GetTickCount64() + 10000;
    std::string in;
    char b[4096];
    size_t end, need = 0;
    auto more = [&] {
        int n = GetTickCount64() < deadline ? recv(s, b, sizeof b, 0) : 0;
        if (n > 0) in.append(b, n);
        return n > 0;
    };
    while ((end = in.find("\r\n\r\n")) == std::string::npos) if (in.size() > 16384 || !more()) return;
    size_t line = in.find("\r\n"), a = in.find(' '), z = in.find(' ', a + 1);
    Reply r;
    if (z == std::string::npos || z > line) r = {400, "{}"};
    else {
        std::string headers = line < end ? in.substr(line + 2, end - line - 2) : "", length = header(headers, "Content-Length");
        need = strtoul(length.c_str(), nullptr, 10);
        if (need > 65536) r = {413, "{}"};
        else {
            while (in.size() < end + 4 + need) if (!more()) return;
            r = handle(in.substr(0, a), in.substr(a + 1, z - a - 1), headers, in.substr(end + 4, need));
        }
    }
    std::string out = "HTTP/1.1 " + std::to_string(r.status) + (r.status == 200 ? " OK" : " Error") + "\r\nContent-Type: " + r.type +
        "; charset=utf-8\r\nContent-Length: " + std::to_string(r.body.size()) +
        "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n" +
        (r.cookie.empty() ? "" : "Set-Cookie: " + r.cookie + "\r\n") + "Connection: close\r\n\r\n" + r.body;
    for (size_t p = 0; p < out.size();) {
        int n = send(s, out.data() + p, (int)(out.size() - p), 0);
        if (n <= 0) return;
        p += n;
    }
    shutdown(s, SD_SEND);
}

bool RemoteServer::signedIn(const std::string& cookie) {
    size_t p = cookie.find("mediacast=");
    if (p == std::string::npos) return false;
    std::string t = cookie.substr(p + 10, 32);
    std::lock_guard g(m_);
    return t.size() == 32 && std::find(cfg_.sessions.begin(), cfg_.sessions.end(), t) != cfg_.sessions.end();
}

RemoteServer::Reply RemoteServer::handle(const std::string& method, const std::string& target, const std::string& headers, const std::string& body) {
    // Web pages elsewhere can point a name at this PC or post forms to it, so
    // only plain addresses are answered and changes need a header they can't send.
    if (!isAddressHost(header(headers, "Host"))) return {403, "{}"};
    size_t q = target.find('?');
    std::string path = target.substr(0, q);
    if (method == "GET" && path == "/") return {200, page(), "text/html"};
    if (method != "GET" && (method != "POST" || header(headers, "X-MediaCast") != "1")) return {403, "{}"};
    if (method == "POST" && path == "/api/login") return login(parseForm(body)["pin"]);
    if (path.rfind("/api/", 0) != 0) return {404, "{}"};
    if (!signedIn(header(headers, "Cookie"))) return {401, "{}"};
    if (method == "GET" && path == "/api/status") {
        // A phone keeps its own choice of TV; without one it follows the window.
        std::string want = parseForm(q == std::string::npos ? "" : target.substr(q + 1))["tv"];
        auto tv = want.empty() ? nullptr : engine_.tv(want);
        return {200, statusJson((tv ? tv : engine_.tv())->snapshot(), engine_.tvs())};
    }
    if (method == "GET" && path == "/api/browse") {
        auto f = parseForm(q == std::string::npos ? "" : target.substr(q + 1));
        std::wstring p = f.count("path") ? toWide(f["path"]) : engine_.lastDir();
        if (!p.empty()) p = fullPath(p);
        if (!p.empty() && !isLocalPath(p)) return {400, "{\"error\":\"Not a folder on this PC\"}"};
        return {200, listingJson(p)};
    }
    if (method == "POST" && path == "/api/do") return command(parseForm(body));
    return {404, "{}"};
}

RemoteServer::Reply RemoteServer::login(const std::string& pin) {
    std::lock_guard g(m_);
    ULONGLONG now = GetTickCount64();
    if (now < lockedUntil_) return {429, "{\"wait\":" + std::to_string((lockedUntil_ - now + 999) / 1000) + "}"};
    if (pin != cfg_.pin) {
        if (++fails_ >= kFreeTries) {
            int wait = std::min(3600, 60 << std::min(fails_ - kFreeTries, 6));
            lockedUntil_ = now + wait * 1000ull;
            logLine("phone remote: wrong PIN " + std::to_string(fails_) + " times, waiting " + std::to_string(wait) + " s");
            return {429, "{\"wait\":" + std::to_string(wait) + "}"};
        }
        return {403, "{\"left\":" + std::to_string(kFreeTries - fails_) + "}"};
    }
    fails_ = 0;
    std::string token = randomHex(16);
    cfg_.sessions.push_back(token);
    if (cfg_.sessions.size() > 10) cfg_.sessions.erase(cfg_.sessions.begin());
    engine_.setRemote(cfg_);
    logLine("phone remote: a phone signed in");
    Reply r;
    r.cookie = "mediacast=" + token + "; Max-Age=31536000; Path=/; HttpOnly; SameSite=Strict";
    return r;
}

RemoteServer::Reply RemoteServer::command(std::map<std::string, std::string> f) {
    std::string a = f["a"];
    int v = std::clamp(atoi(f["v"].c_str()), -86400, 864000);
    auto tv = f["tv"].empty() ? engine_.tv() : engine_.tv(f["tv"]);
    if (!tv) return {409, "{\"error\":\"That TV is no longer in the list\"}"};
    if (a == "playpause") tv->playPause();
    else if (a == "stop") tv->stopPlayback();
    else if (a == "next") tv->next();
    else if (a == "skip") tv->seekBy(v);
    else if (a == "seek") tv->seekTo(v);
    else if (a == "volume") tv->setVolume(v);
    else if (a == "mute") tv->setMute(v != 0);
    else if (a == "autonext") tv->setAutoNext(v != 0);
    else if (a == "reconnect") engine_.search();
    else if (a == "clear") tv->clearQueue();
    else if (a == "remove" || a == "playqueued") {
        // The queue may have moved on since the phone last looked.
        auto s = tv->snapshot();
        if (v < 0 || v >= (int)s.queue.size() || toUtf8(s.queue[v].title) != f["t"]) return {409, "{\"error\":\"The queue has changed\"}"};
        if (a == "remove") tv->removeQueued(v); else tv->playQueued(v);
    } else if (a == "cast" || a == "enqueue") {
        std::wstring t = cleanTarget(toWide(f["t"]));
        if (t.empty()) return {400, "{\"error\":\"Nothing to play\"}"};
        Item it = Item::from(t);
        if (!it.url && (!isLocalPath(it.target) || !mimeFor(it.target))) return {400, "{\"error\":\"Not a media file or link\"}"};
        if (a == "cast") tv->cast(it); else tv->enqueue({it});
    } else return {400, "{\"error\":\"Unknown action\"}"};
    return {};
}

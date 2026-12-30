#include "mediaserver.h"
#include "dlna.h"
#include "util.h"
#include <bcrypt.h>
#include <mstcpip.h>

RangeKind parseRange(const std::string& h, unsigned long long size, unsigned long long& start, unsigned long long& end) {
    start = 0;
    end = size ? size - 1 : 0;
    if (h.rfind("bytes=", 0) != 0 || h.find(',') != std::string::npos) return RangeKind::Full;
    auto dash = h.find('-', 6);
    if (dash == std::string::npos) return RangeKind::Full;
    std::string a = h.substr(6, dash - 6), b = h.substr(dash + 1);
    while (!b.empty() && b.back() == ' ') b.pop_back();
    auto digits = [](const std::string& s) { return s.size() < 20 && s.find_first_not_of("0123456789") == std::string::npos; };
    if (!digits(a) || !digits(b) || (a.empty() && b.empty())) return RangeKind::Full;
    if (a.empty()) {
        auto n = std::stoull(b);
        if (!n || !size) return RangeKind::Invalid;
        start = n >= size ? 0 : size - n;
        return RangeKind::Partial;
    }
    auto s = std::stoull(a);
    if (s >= size) return RangeKind::Invalid;
    if (!b.empty()) {
        auto e = std::stoull(b);
        if (e < s) return RangeKind::Full;
        end = std::min(e, size - 1);
    }
    start = s;
    return RangeKind::Partial;
}

bool MediaServer::start(bool thisPcOnly) {
    for (int port : {8100, 0}) {   // a steady port when free, else any
        listen_ = socket(AF_INET, SOCK_STREAM, 0);
        BOOL yes = TRUE;
        setsockopt(listen_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char*)&yes, sizeof yes);
        sockaddr_in a{AF_INET, htons((u_short)port)};
        a.sin_addr.s_addr = htonl(thisPcOnly ? INADDR_LOOPBACK : INADDR_ANY);
        int n = sizeof a;
        if (!bind(listen_, (sockaddr*)&a, sizeof a) && !listen(listen_, 16) && !getsockname(listen_, (sockaddr*)&a, &n)) {
            port_ = ntohs(a.sin_port);
            thread_ = std::thread([this] { acceptLoop(); });
            return true;
        }
        closesocket(listen_);
        listen_ = INVALID_SOCKET;
    }
    return false;
}
void MediaServer::stop() {
    if (listen_ == INVALID_SOCKET) return;
    stopping_ = true;
    closesocket(listen_);
    listen_ = INVALID_SOCKET;
    thread_.join();
    {
        std::lock_guard g(m_);
        for (SOCKET s : open_) shutdown(s, SD_BOTH);
    }
    while (active_) Sleep(5);
}
void MediaServer::allow(int tv, const std::string& ip) {
    std::lock_guard g(m_);
    inet_pton(AF_INET, ip.c_str(), &clients_[tv].ip);
}
std::shared_ptr<Traffic> MediaServer::traffic(int tv) { std::lock_guard g(m_); return clients_[tv].traffic; }
std::string MediaServer::publish(int tv, const std::wstring& path, const std::string& mime) {
    unsigned char r[16];
    if (BCryptGenRandom(nullptr, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) throw std::runtime_error("No random numbers available");
    std::string token;
    for (unsigned char c : r) { token += "0123456789abcdef"[c >> 4]; token += "0123456789abcdef"[c & 15]; }
    std::lock_guard g(m_);
    entries_.push_front({tv, token, path, mime});
    int kept = 0;
    std::erase_if(entries_, [&](const Entry& e) { return e.tv == tv && ++kept > 2; });
    return "/media?t=" + token;
}

void MediaServer::acceptLoop() {
    SOCKET l = listen_;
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
        bool known = std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return clients_[e.tv].ip.s_addr == from.sin_addr.s_addr; });
        if (!known || open_.size() >= 64) { closesocket(s); continue; }
        open_.insert(s);
        active_++;
        std::thread([this, s, ip = from.sin_addr] {
            try { serve(s, ip); } catch (...) {}
            { std::lock_guard g2(m_); open_.erase(s); }
            if (stopping_) {   // drop what the TV has not taken, instead of lingering
                linger now{1, 0};
                setsockopt(s, SOL_SOCKET, SO_LINGER, (char*)&now, sizeof now);
            }
            closesocket(s);
            active_--;
        }).detach();
    }
}

// A paused TV stops reading for as long as the pause lasts, so there is no time
// limit, but closing the app must still get through: wait in short steps.
static bool sendAll(SOCKET s, const char* p, size_t n, const std::atomic<bool>& stopping) {
    while (n) {
        if (stopping) return false;
        int k = send(s, p, (int)std::min<size_t>(n, 1 << 20), 0);
        if (k < 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wr;
            FD_ZERO(&wr);
            FD_SET(s, &wr);
            timeval tv{0, 200000};
            if (select(0, nullptr, &wr, nullptr, &tv) < 0) return false;
            continue;
        }
        if (k <= 0) return false;
        p += k;
        n -= k;
    }
    return true;
}

void MediaServer::serve(SOCKET s, in_addr from) {
    DWORD tmo = 10000, got;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&tmo, sizeof tmo);
    tcp_keepalive ka{1, 30000, 5000};
    WSAIoctl(s, SIO_KEEPALIVE_VALS, &ka, sizeof ka, nullptr, 0, &got, nullptr, nullptr);

    std::string req;
    char b[4096];
    while (req.find("\r\n\r\n") == std::string::npos) {
        int n = recv(s, b, sizeof b, 0);
        if (n <= 0 || req.size() > 16384) return;
        req.append(b, n);
    }
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    auto fail = [&](const char* status, const std::string& extra = "") {
        std::string r = std::string("HTTP/1.1 ") + status + "\r\nContent-Length: 0\r\n" + extra + "Connection: close\r\n\r\n";
        sendAll(s, r.data(), r.size(), stopping_);
        shutdown(s, SD_SEND);
    };
    bool head = req.rfind("HEAD ", 0) == 0;
    if (!head && req.rfind("GET ", 0) != 0) return fail("405 Method Not Allowed");
    size_t ps = head ? 5 : 4;
    std::string target = req.substr(ps, req.find(' ', ps) - ps);

    Entry e;
    std::shared_ptr<Traffic> traffic;
    {
        std::lock_guard g(m_);
        for (auto& x : entries_)
            if (target == "/media?t=" + x.token && clients_[x.tv].ip.s_addr == from.s_addr) { e = x; traffic = clients_[x.tv].traffic; }
    }
    if (e.token.empty()) return fail("404 Not Found");
    struct Open { Traffic& t; Open(Traffic& t) : t(t) { t.open++; } ~Open() { t.open--; } } open{*traffic};
    HANDLE f = CreateFileW(e.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) { logLine("media: cannot open file, error " + std::to_string(GetLastError())); return fail("404 Not Found"); }
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } closer{f};
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz)) return fail("500 Internal Server Error");
    unsigned long long size = sz.QuadPart, start, end;

    std::string range;
    for (size_t p = req.find("\r\n") + 2; p < req.size();) {
        size_t le = req.find("\r\n", p);
        if (le == p || le == std::string::npos) break;
        if (_strnicmp(req.data() + p, "Range:", 6) == 0) {
            size_t v = req.find_first_not_of(' ', p + 6);
            if (v < le) range = req.substr(v, le - v);
        }
        p = le + 2;
    }
    auto kind = parseRange(range, size, start, end);
    if (kind == RangeKind::Invalid) return fail("416 Range Not Satisfiable", "Content-Range: bytes */" + std::to_string(size) + "\r\n");
    unsigned long long left = size ? end - start + 1 : 0;
    bool image = e.mime.rfind("image", 0) == 0;
    std::string h = kind == RangeKind::Partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
    h += "Content-Type: " + e.mime + "\r\nAccept-Ranges: bytes\r\nContent-Length: " + std::to_string(left) + "\r\n";
    if (kind == RangeKind::Partial) h += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(size) + "\r\n";
    h += std::string("transferMode.dlna.org: ") + (image ? "Interactive" : "Streaming") + "\r\ncontentFeatures.dlna.org: " + kDlnaFeatures + "\r\nConnection: close\r\n\r\n";
    if (!sendAll(s, h.data(), h.size(), stopping_) || head) { shutdown(s, SD_SEND); return; }

    LARGE_INTEGER off;
    off.QuadPart = (LONGLONG)start;
    SetFilePointerEx(f, off, nullptr, FILE_BEGIN);
    std::vector<char> buf(256 * 1024);
    while (left && !stopping_) {
        DWORD n = 0;
        if (!ReadFile(f, buf.data(), (DWORD)std::min<unsigned long long>(buf.size(), left), &n, nullptr) || !n) {
            logLine("media: file read stopped, error " + std::to_string(GetLastError()));
            return;
        }
        if (!sendAll(s, buf.data(), n, stopping_)) return;
        traffic->sent += n;
        left -= n;
    }
    shutdown(s, SD_SEND);
}

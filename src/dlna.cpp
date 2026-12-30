#include "dlna.h"
#include "util.h"
#include <winhttp.h>
#include <iphlpapi.h>
#include <memory>

// Tells the box the stream supports byte ranges. Without this and a duration in
// the metadata it refuses Seek (UPnP error 711).
const char* const kDlnaFeatures = "DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000";

namespace {
struct HClose { void operator()(void* h) const { if (h) WinHttpCloseHandle(h); } };
using HInet = std::unique_ptr<void, HClose>;

struct Response { int status = 0; std::string body; bool timedOut = false; };   // status 0 = no answer

Response request(const wchar_t* method, const std::string& url, const std::wstring& headers, const std::string& body, int timeoutMs) {
    static HInet session(WinHttpOpen(L"MediaCast", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0));
    std::wstring u = toWide(url);
    URL_COMPONENTS c{sizeof c};
    wchar_t host[256], path[2048];
    c.lpszHostName = host; c.dwHostNameLength = 256;
    c.lpszUrlPath = path; c.dwUrlPathLength = 2048;
    Response r;
    if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c) || c.nScheme != INTERNET_SCHEME_HTTP) return r;
    HInet con(WinHttpConnect(session.get(), host, c.nPort, 0));
    if (!con) return r;
    HInet req(WinHttpOpenRequest(con.get(), method, path, nullptr, nullptr, nullptr, 0));
    if (!req) return r;
    int connectMs = std::min(timeoutMs, 5000);
    WinHttpSetTimeouts(req.get(), connectMs, connectMs, connectMs, timeoutMs);
    if (!WinHttpSendRequest(req.get(), headers.empty() ? nullptr : headers.c_str(), (DWORD)-1L, (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0)
        || !WinHttpReceiveResponse(req.get(), nullptr)) {
        r.timedOut = GetLastError() == ERROR_WINHTTP_TIMEOUT;
        return r;
    }
    DWORD status = 0, n = sizeof status;
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
    char buf[8192];
    while (WinHttpReadData(req.get(), buf, sizeof buf, &n) && n && r.body.size() < (1u << 20)) r.body.append(buf, n);
    r.status = (int)status;
    return r;
}

std::vector<in_addr> localAddresses() {
    std::vector<in_addr> r;
    ULONG size = 32 * 1024;
    std::vector<char> buf(size);
    auto* a = (IP_ADAPTER_ADDRESSES*)buf.data();
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG e = GetAdaptersAddresses(AF_INET, flags, nullptr, a, &size);
    if (e == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        a = (IP_ADAPTER_ADDRESSES*)buf.data();
        e = GetAdaptersAddresses(AF_INET, flags, nullptr, a, &size);
    }
    if (e != NO_ERROR) return r;
    for (; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            in_addr ip = ((sockaddr_in*)u->Address.lpSockaddr)->sin_addr;
            if (ip.S_un.S_un_b.s_b1 == 169 && ip.S_un.S_un_b.s_b2 == 254) continue;
            r.push_back(ip);
        }
    }
    return r;
}

std::string headerValue(const std::string& msg, const char* name) {
    size_t n = strlen(name), p = 0;
    while (p < msg.size()) {
        size_t e = msg.find("\r\n", p);
        if (e == std::string::npos) e = msg.size();
        if (e - p > n && _strnicmp(msg.data() + p, name, n) == 0 && msg[p + n] == ':') {
            size_t v = msg.find_first_not_of(' ', p + n + 1);
            return v == std::string::npos || v >= e ? "" : msg.substr(v, e - v);
        }
        p = e + 2;
    }
    return {};
}
}  // namespace

std::optional<Device> parseDescription(const std::string& location, const std::string& xml) {
    size_t hs = location.find("://");
    if (hs == std::string::npos) return std::nullopt;
    hs += 3;
    size_t he = location.find('/', hs);
    std::string origin = location.substr(0, he);
    Device d;
    d.location = location;
    d.host = origin.substr(hs);
    d.host = d.host.substr(0, d.host.find(':'));
    d.name = xmlUnescape(xmlTag(xml, "friendlyName"));
    if (d.name.empty()) d.name = "Media Renderer";
    auto get = [&](const char* tag) { return xmlUnescape(xmlTag(xml, tag)); };
    d.maker = get("manufacturer");
    d.model = get("modelName");
    d.about = get("modelDescription");
    d.id = get("UDN");
    d.dlna = get("X_DLNADOC");
    size_t p = 0;
    while (auto svc = xmlNext(xml, "service", p)) {
        std::string type = xmlTag(*svc, "serviceType"), url = xmlUnescape(xmlTag(*svc, "controlURL"));
        if (url.empty()) continue;
        if (url.rfind("http://", 0) != 0) url = origin + (url[0] == '/' ? "" : "/") + url;
        if (type.find(":AVTransport:") != std::string::npos) d.avtUrl = url;
        else if (type.find(":RenderingControl:") != std::string::npos) d.rcUrl = url;
        else if (type.find(":ConnectionManager:") != std::string::npos) d.cmUrl = url;
    }
    if (d.avtUrl.empty() || d.rcUrl.empty()) return std::nullopt;
    return d;
}
std::optional<Device> describe(const std::string& location, int timeoutMs) {
    auto r = request(L"GET", location, L"", "", timeoutMs);
    if (r.status != 200) return std::nullopt;
    return parseDescription(location, r.body);
}

std::vector<Device> discover(int timeoutMs) {
    static const char msg[] =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
        "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n";
    sockaddr_in to{AF_INET, htons(1900)};
    inet_pton(AF_INET, "239.255.255.250", &to.sin_addr);

    // Ask on every network separately. With a VPN such as Tailscale running,
    // Windows may otherwise send the search there and the box never hears it.
    std::vector<SOCKET> socks;
    for (in_addr ip : localAddresses()) {
        SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s == INVALID_SOCKET) continue;
        sockaddr_in me{AF_INET, 0, ip};
        if (bind(s, (sockaddr*)&me, sizeof me) || setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (char*)&ip, sizeof ip)) { closesocket(s); continue; }
        for (int i = 0; i < 2; i++) sendto(s, msg, sizeof msg - 1, 0, (sockaddr*)&to, sizeof to);
        socks.push_back(s);
    }
    std::vector<std::string> locations;
    ULONGLONG end = GetTickCount64() + timeoutMs;
    while (!socks.empty()) {
        ULONGLONG now = GetTickCount64();
        if (now >= end) break;
        fd_set rd;
        FD_ZERO(&rd);
        for (SOCKET s : socks) FD_SET(s, &rd);
        timeval tv{(long)((end - now) / 1000), (long)((end - now) % 1000 * 1000)};
        if (select(0, &rd, nullptr, nullptr, &tv) <= 0) break;
        for (SOCKET s : socks) {
            if (!FD_ISSET(s, &rd)) continue;
            char b[4096];
            int n = recv(s, b, sizeof b, 0);
            if (n <= 0) continue;
            std::string loc = headerValue(std::string(b, n), "LOCATION");
            if (!loc.empty() && std::find(locations.begin(), locations.end(), loc) == locations.end()) {
                locations.push_back(loc);
                end = std::min(end, GetTickCount64() + 1000);   // others get one more second
            }
        }
    }
    for (SOCKET s : socks) closesocket(s);
    std::vector<Device> r;
    for (auto& l : locations) if (auto d = describe(l, 3000)) r.push_back(*d);
    return r;
}

std::string soap(const Device& d, Service s, const std::string& action, const std::string& args) {
    bool avt = s == Service::AVTransport;
    bool cm = s == Service::ConnectionManager;
    std::string urn = std::string("urn:schemas-upnp-org:service:") + (avt ? "AVTransport:1" : cm ? "ConnectionManager:1" : "RenderingControl:1");
    std::string body =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" + urn +
        "\">" + (cm ? "" : "<InstanceID>0</InstanceID>") + args + "</u:" + action + "></s:Body></s:Envelope>";
    std::wstring h = L"Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPACTION: \"" + toWide(urn + "#" + action) + L"\"\r\n";
    // The TV answers Play, Seek and the like only once it has opened the film, which can
    // take many seconds. Hanging up before that leaves it playing but claiming to be stopped.
    bool question = action.rfind("Get", 0) == 0 || !avt;
    auto r = request(L"POST", avt ? d.avtUrl : cm ? d.cmUrl : d.rcUrl, h, body, question ? 5000 : 30000);
    if (r.status == 200) return r.body;
    if (!r.status) throw SoapError(r.timedOut ? "The TV took too long to answer" : "The TV box is not reachable", 0);
    int code = atoi(xmlTag(r.body, "errorCode").c_str());
    if (!code) code = r.status;
    std::string desc = xmlTag(r.body, "errorDescription");
    throw SoapError("The TV refused " + action + " (error " + std::to_string(code) + (desc.empty() ? "" : ", " + desc) + ")", code);
}

std::string didl(const std::string& url, const std::string& mime, const std::string& title, int dur, unsigned long long size) {
    const char* cls = mime.rfind("video", 0) == 0 ? "object.item.videoItem"
                    : mime.rfind("audio", 0) == 0 || mime == "application/ogg" ? "object.item.audioItem.musicTrack"
                    : mime.rfind("image", 0) == 0 ? "object.item.imageItem.photo" : "object.item";
    std::string attrs;
    if (dur) attrs += " duration=\"" + toHms(dur) + ".000\"";
    if (size) attrs += " size=\"" + std::to_string(size) + "\"";
    return "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
           "xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\"><item id=\"1\" parentID=\"0\" restricted=\"1\"><dc:title>" +
           xmlEscape(title) + "</dc:title><upnp:class>" + cls + "</upnp:class><res protocolInfo=\"http-get:*:" + mime + ":" +
           (dur ? kDlnaFeatures : "*") + "\"" + attrs + ">" + xmlEscape(url) + "</res></item></DIDL-Lite>";
}

std::string localIpFor(const std::string& host) {
    std::string r = "127.0.0.1";
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{AF_INET, htons(80)};
    int n = sizeof a;
    char b[64];
    if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) == 1 && !connect(s, (sockaddr*)&a, sizeof a) &&
        !getsockname(s, (sockaddr*)&a, &n) && inet_ntop(AF_INET, &a.sin_addr, b, sizeof b)) r = b;
    closesocket(s);
    return r;
}

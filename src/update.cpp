#include "update.h"
#include "util.h"
#include <winhttp.h>
#include <array>
#include <memory>

const char* const kLatestRelease = "https://github.com/ankityadavpurson/mediacast/releases/latest";

static std::optional<std::array<int, 3>> parts(const std::string& v) {
    std::array<int, 3> r{};
    size_t p = 0;
    for (int i = 0; i < 3; i++) {
        size_t e = i < 2 ? v.find('.', p) : v.size();
        if (e == std::string::npos || e == p || e - p > 6 || v.find_first_not_of("0123456789", p) < e) return std::nullopt;
        r[i] = std::stoi(v.substr(p, e - p));
        p = e + 1;
    }
    return r;
}
std::string versionInTag(const std::string& address) {
    const std::string mark = "/releases/tag/v";
    size_t p = address.find(mark);
    std::string v = p == std::string::npos ? "" : address.substr(p + mark.size());
    return parts(v) ? v : "";
}
bool isNewer(const std::string& version, const std::string& than) {
    auto a = parts(version), b = parts(than);
    return a && b && *a > *b;
}

// GitHub answers with a redirect to the release's own page, whose address ends in the version. So one small
// request is enough: nothing is downloaded, and nothing about this PC is sent beyond the app's name.
std::string latestVersion(const std::string& from) {
    struct HClose { void operator()(void* h) const { WinHttpCloseHandle(h); } };
    using HInet = std::unique_ptr<void, HClose>;
    std::wstring u = toWide(from);
    URL_COMPONENTS c{sizeof c};
    wchar_t host[256], path[1024];
    c.lpszHostName = host; c.dwHostNameLength = 256;
    c.lpszUrlPath = path; c.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c)) return "";
    HInet session(WinHttpOpen(L"MediaCast", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session) return "";
    WinHttpSetTimeouts(session.get(), 10000, 10000, 10000, 10000);
    HInet con(WinHttpConnect(session.get(), host, c.nPort, 0));
    if (!con) return "";
    HInet req(WinHttpOpenRequest(con.get(), L"HEAD", path, nullptr, nullptr, nullptr, c.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
    if (!req) return "";
    DWORD stay = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &stay, sizeof stay);
    wchar_t to[1024];
    DWORD n = sizeof to;
    if (!WinHttpSendRequest(req.get(), nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(req.get(), nullptr) ||
        !WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_LOCATION, nullptr, to, &n, nullptr)) return "";
    return versionInTag(toUtf8(to));
}

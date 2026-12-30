#include "util.h"
#include <shlwapi.h>
#include <cstdio>
#include <mutex>

std::string toUtf8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
std::wstring toWide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring r(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n);
    return r;
}

std::string xmlEscape(std::string_view s) {
    std::string r;
    for (char c : s) switch (c) {
        case '&': r += "&amp;"; break;
        case '<': r += "&lt;"; break;
        case '>': r += "&gt;"; break;
        case '"': r += "&quot;"; break;
        case '\'': r += "&apos;"; break;
        default: r += c;
    }
    return r;
}
std::string xmlUnescape(std::string_view s) {
    static const std::pair<std::string_view, char> ents[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&#39;", '\''}};
    std::string r;
    for (size_t i = 0; i < s.size();) {
        bool hit = false;
        if (s[i] == '&')
            for (auto& [e, c] : ents)
                if (s.substr(i, e.size()) == e) { r += c; i += e.size(); hit = true; break; }
        if (!hit) r += s[i++];
    }
    return r;
}

std::optional<std::string> xmlNext(std::string_view xml, std::string_view name, size_t& pos) {
    while ((pos = xml.find('<', pos)) != std::string_view::npos) {
        size_t s = pos + 1, e = xml.find_first_of(" \t\r\n/>", s);
        if (e == std::string_view::npos) break;
        auto raw = xml.substr(s, e - s);
        auto colon = raw.find(':');
        auto local = colon == std::string_view::npos ? raw : raw.substr(colon + 1);
        if (raw.empty() || local != name) { pos = s; continue; }
        size_t gt = xml.find('>', e);
        if (gt == std::string_view::npos) break;
        pos = gt + 1;
        if (xml[gt - 1] == '/') return std::string();
        size_t c = xml.find("</" + std::string(raw) + ">", pos);
        if (c == std::string_view::npos) break;
        auto body = xml.substr(pos, c - pos);
        pos = c;
        auto a = body.find_first_not_of(" \t\r\n");
        if (a == std::string_view::npos) return std::string();
        return std::string(body.substr(a, body.find_last_not_of(" \t\r\n") - a + 1));
    }
    pos = std::string_view::npos;
    return std::nullopt;
}
std::string xmlTag(std::string_view xml, std::string_view name) {
    size_t p = 0;
    return xmlNext(xml, name, p).value_or("");
}

int parseHms(std::string_view t) {
    int h = 0, m = 0, s = 0;
    if (sscanf_s(std::string(t).c_str(), "%d:%d:%d", &h, &m, &s) != 3) return 0;
    return h < 0 || m < 0 || s < 0 ? 0 : h * 3600 + m * 60 + s;
}
std::string toHms(int v) {
    v = std::max(0, v);
    char b[32];
    sprintf_s(b, "%02d:%02d:%02d", v / 3600, v % 3600 / 60, v % 60);
    return b;
}
std::wstring clockText(int v) {
    v = std::max(0, v);
    wchar_t b[32];
    if (v >= 3600) swprintf_s(b, L"%d:%02d:%02d", v / 3600, v % 3600 / 60, v % 60);
    else swprintf_s(b, L"%02d:%02d", v / 60, v % 60);
    return b;
}

bool isUrl(std::wstring_view s) {
    auto starts = [&](std::wstring_view p) {
        return s.size() >= p.size() && _wcsnicmp(s.data(), p.data(), p.size()) == 0;
    };
    return starts(L"http://") || starts(L"https://");
}
std::wstring cleanTarget(std::wstring s) {
    const wchar_t* junk = L" \t\r\n\"'";
    auto a = s.find_first_not_of(junk);
    if (a == std::wstring::npos) return {};
    // A name may really end in an apostrophe, so only strip quotes that come in pairs.
    s = s.substr(s.find_first_not_of(L" \t\r\n"));
    s.erase(s.find_last_not_of(L" \t\r\n") + 1);
    if (s.size() >= 2 && s.front() == s.back() && (s[0] == '"' || s[0] == '\'')) s = s.substr(1, s.size() - 2);
    return s;
}
std::wstring fullPath(const std::wstring& path) {
    std::wstring b(32768, 0);
    DWORD n = GetFullPathNameW(path.c_str(), (DWORD)b.size(), b.data(), nullptr);
    return n && n < b.size() ? b.substr(0, n) : path;
}
std::wstring exeDir() {
    std::wstring b(32768, 0);
    b.resize(GetModuleFileNameW(nullptr, b.data(), (DWORD)b.size()));
    return b.substr(0, b.find_last_of(L'\\'));
}
std::wstring fileName(const std::wstring& p) {
    auto i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}
std::wstring parentDir(const std::wstring& path) {
    std::wstring p = path;
    while (!p.empty() && p.back() == '\\') p.pop_back();
    if (p.size() <= 2 || PathIsUNCServerShareW(p.c_str()) || PathIsUNCServerW(p.c_str())) return {};
    auto i = p.find_last_of(L'\\');
    if (i == std::wstring::npos) return {};
    p = p.substr(0, i);
    return p.size() == 2 && p[1] == ':' ? p + L"\\" : p;
}

const char* mimeFor(const std::wstring& path) {
    static const std::pair<const wchar_t*, const char*> t[] = {
        {L".mp4", "video/mp4"}, {L".m4v", "video/mp4"}, {L".mov", "video/mp4"},
        {L".mkv", "video/x-matroska"}, {L".avi", "video/x-msvideo"},
        {L".mp3", "audio/mpeg"}, {L".m4a", "audio/mp4"}, {L".aac", "audio/mp4"},
        {L".wav", "audio/x-wav"}, {L".flac", "audio/x-flac"}, {L".ogg", "application/ogg"},
        {L".jpg", "image/jpeg"}, {L".jpeg", "image/jpeg"}, {L".png", "image/png"}, {L".gif", "image/gif"}};
    const wchar_t* ext = PathFindExtensionW(path.c_str());
    for (auto& [e, m] : t) if (_wcsicmp(ext, e) == 0) return m;
    return nullptr;
}

std::vector<std::wstring> mediaFilesIn(const std::wstring& dir) {
    std::vector<std::wstring> r;
    std::wstring base = dir;
    if (!base.empty() && base.back() != '\\') base += L'\\';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((base + L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return r;
    do {
        if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) && wcsncmp(fd.cFileName, L"._", 2) && mimeFor(fd.cFileName))
            r.push_back(base + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(r.begin(), r.end(), [](auto& a, auto& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    return r;
}

void logLine(const std::string& s) {
    static std::mutex m;
    std::lock_guard g(m);
    static FILE* f = [] {
        std::wstring p = exeDir() + L"\\mediacast.log";
        WIN32_FILE_ATTRIBUTE_DATA a;
        bool big = GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow > 512 * 1024;
        return _wfsopen(p.c_str(), big ? L"wb" : L"ab", _SH_DENYNO);
    }();
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d  %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, s.c_str());
    fflush(f);
}

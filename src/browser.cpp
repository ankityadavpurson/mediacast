#include "browser.h"
#include "util.h"
#include <shlwapi.h>
#include <winnetwk.h>

Listing* listFolder(const std::wstring& path) {
    auto* l = new Listing;
    l->path = path;
    if (path.empty()) {
        DWORD mask = GetLogicalDrives();
        for (wchar_t c = 'A'; c <= 'Z'; c++) {
            if (!(mask & (1u << (c - 'A')))) continue;
            std::wstring d = std::wstring(1, c) + L":", name = d;
            wchar_t remote[512];
            DWORD n = 512;
            if (WNetGetConnectionW(d.c_str(), remote, &n) == NO_ERROR) name += std::wstring(L"  ") + remote;
            l->rows.push_back({name, d + L"\\", true, 0});
        }
        return l;
    }
    std::wstring base = path.back() == '\\' ? path : path + L"\\";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((base + L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        l->error = e == ERROR_ACCESS_DENIED ? L"Windows doesn't allow opening this folder"
                 : e == ERROR_FILE_NOT_FOUND ? L"" : L"This folder can't be reached right now";
        return l;
    }
    do {
        bool dir = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        // "._name" files are macOS leftovers on shared drives, not real media.
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN || fd.cFileName[0] == '.' || (!dir && !mimeFor(fd.cFileName))) continue;
        l->rows.push_back({fd.cFileName, base + fd.cFileName, dir, ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(l->rows.begin(), l->rows.end(), [](auto& a, auto& b) {
        return a.dir != b.dir ? a.dir : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
    });
    return l;
}

void Browser::start() { thread_ = std::thread([this] { run(); }); }
void Browser::stop() {
    { std::lock_guard g(m_); quit_ = true; }
    cv_.notify_all();
    // May be stuck on a dead network drive for a long time; the process is ending anyway.
    if (WaitForSingleObject(thread_.native_handle(), 500) == WAIT_OBJECT_0) thread_.join();
    else thread_.detach();
}
void Browser::open(const std::wstring& path) {
    int g = ++gen_;
    { std::lock_guard l(m_); jobs_.push_back([this, path, g] {
        if (g != gen_) return;
        Listing* r = listFolder(path);
        if (g == gen_) onListing(r); else delete r;
    }); }
    cv_.notify_all();
}
void Browser::expand(std::vector<std::wstring> in, bool queueOnly) {
    { std::lock_guard l(m_); jobs_.push_back([this, in, queueOnly] {
        std::vector<std::wstring> out;
        for (auto& p : in) {
            if (!isUrl(p) && PathIsDirectoryW(p.c_str())) { auto f = mediaFilesIn(p); out.insert(out.end(), f.begin(), f.end()); }
            else out.push_back(p);
        }
        onFiles(out, queueOnly);
    }); }
    cv_.notify_all();
}
void Browser::run() {
    for (;;) {
        std::function<void()> j;
        {
            std::unique_lock l(m_);
            cv_.wait(l, [this] { return quit_ || !jobs_.empty(); });
            if (quit_) return;
            j = std::move(jobs_.front());
            jobs_.erase(jobs_.begin());
        }
        j();
    }
}

// Command-line tool for testing the casting core.
#include "engine.h"
#include "probe.h"
#include "util.h"
#include "version.h"
#include <cstdio>

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    std::vector<std::wstring> a(argv + 1, argv + argc);
    std::string box;
    if (a.size() >= 2 && a[0] == L"--box") { box = toUtf8(a[1]); a.erase(a.begin(), a.begin() + 2); }
    if (a.size() == 1 && a[0] == L"--version") { puts(APP_VERSION); return 0; }
    if (a.empty()) {
        puts("mediacast-cli [--box <description url>] --version | discover | status | probe <file> | cast <file>...");
        return 2;
    }
    if (a[0] == L"discover") {
        for (auto& d : discover(3000)) printf("%s\n  %s\n  %s\n  %s\n", d.name.c_str(), d.location.c_str(), d.avtUrl.c_str(), d.rcUrl.c_str());
        return 0;
    }
    if (a[0] == L"probe" && a.size() > 1) { printf("%d\n", probeDuration(a[1])); return 0; }
    if (a[0] != L"status" && a[0] != L"cast") return 2;

    Engine e;
    e.onMessage = [](const std::wstring& s, Tone) { printf("* %s\n", toUtf8(s).c_str()); fflush(stdout); };
    e.start(exeDir() + L"\\mediacast-cli.ini", box);
    if (a[0] == L"cast") {
        std::vector<Item> v;
        for (size_t i = 1; i < a.size(); i++) v.push_back(Item::from(cleanTarget(a[i])));
        e.tv()->castAll(v);
    }
    for (int i = 0; a[0] == L"cast" || i < 6; i++) {
        Sleep(1000);
        for (auto& one : e.tvs()) if (!one.selected) printf("  also: %s %s %s\n", toUtf8(one.name).c_str(), one.online ? "online" : "offline", one.state.c_str());
        auto s = e.tv()->snapshot();
        printf("%s %s | %s | %s %s / %s | vol %d%s | queue %zu\n", toUtf8(s.device).c_str(), s.online ? "online" : "offline", s.state.c_str(),
               toUtf8(s.title).c_str(), toHms(s.pos).c_str(), toHms(s.dur).c_str(), s.volume, s.mute ? " muted" : "", s.queue.size());
        fflush(stdout);
    }
    e.stop();
}

#pragma once
#include "common.h"
#include <map>

struct ResumePoint { int pos = 0, dur = 0; long long when = 0; };

struct RemoteConfig {
    bool on = false;
    std::string pin;
    std::vector<std::string> sessions;   // phones that have signed in
};

// Everything remembered between runs: a UTF-8 text file beside the exe.
struct Settings {
    std::wstring lastDir;
    std::string  boxLocation, boxName;
    std::string  theme;                 // "light", "dark" or empty to follow Windows
    std::string  lastUrl;               // what this app last sent to the TV...
    std::wstring lastTarget;            // ...and the file or link it was
    bool showRemaining = false, showNerd = false;
    bool autoNext = true;
    int  x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 0, h = 0;   // window, in pixels
    RemoteConfig remote;
    std::map<std::wstring, ResumePoint> resume;

    void load(const std::wstring& file);
    bool save(const std::wstring& file) const;
    void remember(const std::wstring& path, int pos, int dur);   // forgets when near either end
};

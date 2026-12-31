#pragma once
#include "common.h"
#include <map>

struct ResumePoint { int pos = 0, dur = 0; long long when = 0; };

struct RemoteConfig {
    bool on = false;
    std::string pin;
    std::vector<std::string> sessions;   // phones that have signed in
};

struct KnownTv {
    std::string id;                      // its own device id, so a new IP address doesn't matter
    std::string name, location;          // location = address of its description
    std::string lastUrl;                 // what this app last sent to it...
    std::wstring lastTarget;             // ...and the file or link it was
    bool autoNext = true;
};

// Everything remembered between runs: a UTF-8 text file beside the exe.
struct Settings {
    std::wstring lastDir;
    std::vector<KnownTv> tvs;           // in the order they were first seen
    std::string  selected;              // id of the TV the window controls
    std::string  theme;                 // "light", "dark" or empty to follow Windows
    bool showRemaining = false, showNerd = false;
    bool trayHint = false;              // has been told that closing the window leaves it running
    bool checkUpdates = true;           // only the file can turn it off
    std::string skipUpdate;             // the version whose banner was closed
    int  x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 0, h = 0;   // window, in pixels
    RemoteConfig remote;
    std::map<std::wstring, ResumePoint> resume;

    KnownTv* tv(const std::string& id);   // nullptr when unknown
    void load(const std::wstring& file);
    bool save(const std::wstring& file) const;
    void remember(const std::wstring& path, int pos, int dur);   // forgets when near either end
};

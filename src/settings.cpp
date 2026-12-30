#include "settings.h"
#include "util.h"
#include <ctime>
#include <fstream>
#include <sstream>

void Settings::load(const std::wstring& file) {
    std::ifstream f(file, std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "last_dir") lastDir = toWide(v);
        else if (k == "box_location") boxLocation = v;
        else if (k == "box_name") boxName = v;
        else if (k == "theme") theme = v;
        else if (k == "last_url") lastUrl = v;
        else if (k == "last_target") lastTarget = toWide(v);
        else if (k == "show_nerd") showNerd = v == "1";
        else if (k == "show_remaining") showRemaining = v == "1";
        else if (k == "auto_next") autoNext = v != "0";
        else if (k == "remote") remote.on = v == "1";
        else if (k == "remote_pin") remote.pin = v;
        else if (k == "remote_phone") { if (v.size() == 32) remote.sessions.push_back(v); }
        else if (k == "window") { if (sscanf_s(v.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) != 4) w = h = 0; }
        else if (k == "resume") {
            ResumePoint r;
            std::istringstream s(v);
            std::string path;
            if (s >> r.pos >> r.dur >> r.when && s.get() == ' ' && std::getline(s, path) && !path.empty()) resume[toWide(path)] = r;
        }
    }
}
bool Settings::save(const std::wstring& file) const {
    std::wstring tmp = file + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << "last_dir=" << toUtf8(lastDir) << "\nbox_location=" << boxLocation << "\nbox_name=" << boxName
          << "\ntheme=" << theme << "\nlast_url=" << lastUrl << "\nlast_target=" << toUtf8(lastTarget)
          << "\nshow_remaining=" << showRemaining << "\nshow_nerd=" << showNerd << "\nauto_next=" << autoNext << "\nwindow=" << x << ',' << y << ',' << w << ',' << h << "\n";
        f << "remote=" << remote.on << "\nremote_pin=" << remote.pin << "\n";
        for (auto& t : remote.sessions) f << "remote_phone=" << t << "\n";
        for (auto& [p, r] : resume) f << "resume=" << r.pos << ' ' << r.dur << ' ' << r.when << ' ' << toUtf8(p) << "\n";
        f.close();
        if (!f) return false;
    }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}
void Settings::remember(const std::wstring& path, int pos, int dur) {
    if (pos < 60 || dur <= 0 || dur - pos < std::max(60, dur / 20)) { resume.erase(path); return; }
    resume[path] = {pos, dur, (long long)time(nullptr)};
    if (resume.size() > 200)
        resume.erase(std::min_element(resume.begin(), resume.end(), [](auto& a, auto& b) { return a.second.when < b.second.when; }));
}

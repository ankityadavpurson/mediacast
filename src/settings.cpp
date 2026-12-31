#include "settings.h"
#include "util.h"
#include <ctime>
#include <fstream>
#include <sstream>

KnownTv* Settings::tv(const std::string& id) {
    for (auto& t : tvs) if (t.id == id) return &t;
    return nullptr;
}
static std::string field(std::string s) {   // tabs separate the fields of a "tv" line
    for (char& c : s) if ((unsigned char)c < 32) c = ' ';
    return s;
}

void Settings::load(const std::wstring& file) {
    KnownTv old;   // versions before several TVs were supported kept just one, without its id
    std::ifstream f(file, std::ios::binary);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "last_dir") lastDir = toWide(v);
        else if (k == "tv") {
            std::vector<std::string> p;
            for (size_t a = 0; a <= v.size();) { size_t e = std::min(v.find('\t', a), v.size()); p.push_back(v.substr(a, e - a)); a = e + 1; }
            if (p.size() == 6 && !p[0].empty() && !tv(p[0])) tvs.push_back({p[0], p[1], p[2], p[3], toWide(p[4]), p[5] != "0"});
        }
        else if (k == "selected_tv") selected = v;
        else if (k == "box_location") old.location = v;
        else if (k == "box_name") old.name = v;
        else if (k == "theme") theme = v;
        else if (k == "last_url") old.lastUrl = v;
        else if (k == "last_target") old.lastTarget = toWide(v);
        else if (k == "show_nerd") showNerd = v == "1";
        else if (k == "tray_hint") trayHint = v == "1";
        else if (k == "check_updates") checkUpdates = v != "0";
        else if (k == "skip_update") skipUpdate = v;
        else if (k == "show_remaining") showRemaining = v == "1";
        else if (k == "auto_next") old.autoNext = v != "0";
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
    if (tvs.empty() && !old.location.empty()) tvs.push_back(old);
}
bool Settings::save(const std::wstring& file) const {
    std::wstring tmp = file + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << "last_dir=" << toUtf8(lastDir) << "\nselected_tv=" << selected << "\ntheme=" << theme
          << "\nshow_remaining=" << showRemaining << "\nshow_nerd=" << showNerd << "\ntray_hint=" << trayHint << "\nwindow=" << x << ',' << y << ',' << w << ',' << h << "\n";
        f << "check_updates=" << checkUpdates << "\nskip_update=" << skipUpdate << "\n";
        f << "remote=" << remote.on << "\nremote_pin=" << remote.pin << "\n";
        for (auto& t : tvs) if (!t.id.empty())
            f << "tv=" << field(t.id) << '\t' << field(t.name) << '\t' << field(t.location) << '\t' << field(t.lastUrl) << '\t' << field(toUtf8(t.lastTarget)) << '\t' << t.autoNext << "\n";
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

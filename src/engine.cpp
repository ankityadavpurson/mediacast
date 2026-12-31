#include "engine.h"
#include "util.h"
#include <shlwapi.h>
using namespace std::chrono_literals;

void Engine::start(const std::wstring& file, const std::string& fixedTvs) {
    store_.open(file);
    for (size_t p = 0; p < fixedTvs.size();) {
        size_t e = std::min(fixedTvs.find(',', p), fixedTvs.size());
        fixed_.push_back(fixedTvs.substr(p, e - p));
        p = e + 1;
    }
    // A pretend TV on this PC needs no network access, so no firewall question either.
    bool served = server_.start(!fixed_.empty() && fixed_[0].rfind("http://127.", 0) == 0);
    auto known = store_.with([](Settings& s) { return s.tvs; });
    std::string chosen = store_.with([](Settings& s) { return s.selected; });
    {
        std::lock_guard g(list_);
        for (auto& t : known) {
            auto p = add(t);
            if (!selected_ || (!chosen.empty() && t.id == chosen)) selected_ = p;
        }
        if (!selected_) selected_ = add({});   // takes the first TV that is found
    }
    if (!served && onMessage) onMessage(L"Could not start the file server; only links will play", Tone::Error);
    thread_ = std::thread([this] { run(); });
}
void Engine::stop() {
    if (!thread_.joinable()) return;
    { std::lock_guard g(m_); quit_ = true; }
    cv_.notify_all();
    auto all = players();
    { std::lock_guard g(list_); all.insert(all.end(), retired_.begin(), retired_.end()); }
    for (auto& p : all) p->quit();
    ULONGLONG deadline = GetTickCount64() + 3000;
    for (auto& p : all) p->join(deadline);
    // A search may still be listening for a few seconds; nothing is lost by leaving it.
    ULONGLONG now = GetTickCount64();
    if (WaitForSingleObject(thread_.native_handle(), now < deadline ? (DWORD)(deadline - now) : 0) == WAIT_OBJECT_0) thread_.join();
    else thread_.detach();
    store_.save();
    server_.stop();
}

std::shared_ptr<Player> Engine::add(const KnownTv& known) {
    auto p = std::make_shared<Player>(store_, server_, ++nextNumber_, known);
    p->onChange = [this] { if (onChange) onChange(); };
    Player* raw = p.get();
    p->onLost = [this, raw](bool urgent) {
        // A TV that is simply switched off is no reason to keep searching, unless it is the one in view.
        if (!urgent && tv().get() != raw) return;
        { std::lock_guard g(m_); wantScan_ = true; urgent_ |= urgent; }
        cv_.notify_all();
    };
    p->onMessage = [this, raw](const std::wstring& s, Tone t) {
        if (onMessage) onMessage(tv().get() == raw ? s : raw->snapshot().device + L": " + s, t);
    };
    players_.push_back(p);
    p->start();
    return p;
}
std::vector<std::shared_ptr<Player>> Engine::players() { std::lock_guard g(list_); return players_; }
std::shared_ptr<Player> Engine::tv() { std::lock_guard g(list_); return selected_; }
std::shared_ptr<Player> Engine::tv(const std::string& id) {
    for (auto& p : players()) if (p->id() == id) return p;
    return nullptr;
}
std::vector<TvInfo> Engine::tvs() {
    auto chosen = tv();
    std::vector<TvInfo> r;
    std::vector<std::wstring> hosts;
    for (auto& p : players()) {
        auto s = p->snapshot();
        if (s.tv.empty() && !s.online && r.empty() && players().size() > 1) continue;   // a place nothing has taken
        r.push_back({s.tv, s.device, s.title, s.state, s.pos, s.online, s.searching, s.casting, p == chosen, s.servingFile});
        hosts.push_back(s.host);
    }
    for (size_t i = 0; i < r.size(); i++)      // two TVs of the same make often share a name
        for (size_t j = 0; j < r.size(); j++)
            if (i != j && r[j].name == r[i].name && !hosts[i].empty()) { r[i].name += L" (" + hosts[i] + L")"; break; }
    return r;
}
void Engine::select(const std::string& id) {
    auto p = tv(id);
    if (!p) return;
    { std::lock_guard g(list_); selected_ = p; }
    store_.with([&](Settings& s) { s.selected = id; });
    saveSoon();
    if (onChange) onChange();
}
void Engine::forget(const std::string& id) {
    auto p = tv(id);
    {
        std::lock_guard g(list_);
        if (!p || p == selected_) return;
        std::erase(players_, p);
        retired_.push_back(p);      // phones may still be holding it
    }
    p->quit();
    store_.with([&](Settings& s) { std::erase_if(s.tvs, [&](auto& t) { return t.id == id; }); });
    saveSoon();
    if (onChange) onChange();
}
void Engine::search() {
    for (auto& p : players()) p->searching(true);
    { std::lock_guard g(m_); wantScan_ = urgent_ = true; }
    cv_.notify_all();
}

// ---- background: searching and saving ----------------------------------------------
void Engine::run() {
    Clock::time_point last{};
    std::unique_lock l(m_);
    while (!quit_) {
        // At once when asked, every 10 seconds while a TV is missing, else once a minute for new ones.
        auto due = !last.time_since_epoch().count() ? Clock::now() : last + (urgent_ ? 0s : wantScan_ ? 10s : 60s);
        if (!wantSave_ && Clock::now() < due) { cv_.wait_until(l, due); continue; }
        bool save = std::exchange(wantSave_, false), look = Clock::now() >= due;
        if (look) wantScan_ = urgent_ = false;
        l.unlock();
        if (save) store_.save();
        if (look) { scan(); last = Clock::now(); }
        l.lock();
    }
}
void Engine::scan() {
    std::vector<Device> found;
    if (fixed_.empty()) found = discover(3000);
    else for (auto& u : fixed_) if (auto d = describe(u, 3000)) found.push_back(*d);
    // Nothing chosen yet: prefer the Jio box, as this app was made for it.
    std::stable_partition(found.begin(), found.end(), [](const Device& d) { return StrStrIW(toWide(d.name).c_str(), L"jio") != nullptr; });
    for (auto& d : found) {
        std::shared_ptr<Player> match;
        {
            std::lock_guard g(list_);
            for (auto& p : players_) if (p->id() == tvId(d)) match = p;
            for (auto& p : players_) if (!match && p->matches(d)) match = p;
            if (!match) match = add({tvId(d), d.name, d.location});
        }
        match->offer(d);
    }
    for (auto& p : players()) p->searching(false);
    if (onChange) onChange();
}
void Engine::saveSoon() { { std::lock_guard g(m_); wantSave_ = true; } cv_.notify_all(); }

// ---- settings of the window ----------------------------------------------------------
std::wstring Engine::lastDir() { return store_.with([](Settings& s) { return s.lastDir; }); }
void Engine::setLastDir(const std::wstring& d) { store_.with([&](Settings& s) { s.lastDir = d; }); saveSoon(); }
bool Engine::trayHint() { return store_.with([](Settings& s) { return s.trayHint; }); }
void Engine::setTrayHint() { store_.with([](Settings& s) { s.trayHint = true; }); saveSoon(); }
bool Engine::checkUpdates() { return store_.with([](Settings& s) { return s.checkUpdates; }); }
std::string Engine::skippedUpdate() { return store_.with([](Settings& s) { return s.skipUpdate; }); }
void Engine::skipUpdate(const std::string& v) { store_.with([&](Settings& s) { s.skipUpdate = v; }); saveSoon(); }
bool Engine::showNerd() { return store_.with([](Settings& s) { return s.showNerd; }); }
void Engine::setShowNerd(bool on) { store_.with([&](Settings& s) { s.showNerd = on; }); saveSoon(); }
bool Engine::showRemaining() { return store_.with([](Settings& s) { return s.showRemaining; }); }
void Engine::setShowRemaining(bool on) { store_.with([&](Settings& s) { s.showRemaining = on; }); saveSoon(); }
std::string Engine::theme() { return store_.with([](Settings& s) { return s.theme; }); }
void Engine::setTheme(const std::string& t) { store_.with([&](Settings& s) { s.theme = t; }); saveSoon(); }
RemoteConfig Engine::remote() { return store_.with([](Settings& s) { return s.remote; }); }
void Engine::setRemote(const RemoteConfig& c) { store_.with([&](Settings& s) { s.remote = c; }); saveSoon(); }
void Engine::windowRect(int& x, int& y, int& w, int& h) { store_.with([&](Settings& s) { x = s.x; y = s.y; w = s.w; h = s.h; }); }
void Engine::setWindowRect(int x, int y, int w, int h) { store_.with([&](Settings& s) { s.x = x; s.y = y; s.w = w; s.h = h; }); }

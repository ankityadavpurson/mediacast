#include "engine.h"
#include "probe.h"
#include "util.h"
#include <shlwapi.h>
using namespace std::chrono_literals;

Item Item::from(const std::wstring& target) {
    Item i;
    i.url = isUrl(target);
    i.target = i.url ? target : fullPath(target);
    i.title = fileName(i.url ? target.substr(0, target.find_first_of(L"?#")) : i.target);
    if (i.url) UrlUnescapeInPlace(i.title.data(), URL_UNESCAPE_AS_UTF8), i.title.resize(wcslen(i.title.c_str()));
    if (i.title.empty()) i.title = L"Stream";
    return i;
}

// ---- called from the window ------------------------------------------------
void Engine::start(const std::wstring& file, const std::string& fixedBox) {
    settingsFile_ = file;
    fixedBox_ = fixedBox;
    settings_.load(file);
    snap_.autoNext = settings_.autoNext;
    snap_.device = settings_.boxName.empty() ? L"TV box" : toWide(settings_.boxName);
    thread_ = std::thread([this] { run(); });
}
void Engine::stop() {
    if (!thread_.joinable()) return;
    { std::lock_guard g(m_); quit_ = true; }
    cv_.notify_all();
    thread_.join();
    server_.stop();
}
Snapshot Engine::snapshot() { std::lock_guard g(m_); return snap_; }

void Engine::post(std::function<void()> f) {
    { std::lock_guard g(m_); commands_.push_back(std::move(f)); }
    cv_.notify_all();
}
void Engine::cast(Item it) { post([this, it] { doCast(it); }); }
void Engine::castAll(std::vector<Item> v) {
    if (v.empty()) return;
    Item first = v.front();
    v.erase(v.begin());
    if (!v.empty()) enqueue(std::move(v));
    cast(first);
}
void Engine::enqueue(std::vector<Item> v) {
    { std::lock_guard g(m_); snap_.queue.insert(snap_.queue.end(), v.begin(), v.end()); }
    changed();
}
void Engine::removeQueued(size_t i) {
    { std::lock_guard g(m_); if (i < snap_.queue.size()) snap_.queue.erase(snap_.queue.begin() + i); }
    changed();
}
void Engine::playQueued(size_t i) {
    Item it;
    {
        std::lock_guard g(m_);
        if (i >= snap_.queue.size()) return;
        it = snap_.queue[i];
        snap_.queue.erase(snap_.queue.begin() + i);
    }
    cast(it);
}
void Engine::clearQueue() { { std::lock_guard g(m_); snap_.queue.clear(); } changed(); }
void Engine::next() { post([this] { advance(true); }); }
void Engine::playPause() {
    post([this] {
        needBox();
        auto s = snapshot();
        if (s.playing()) { avt("Pause"); saveProgress(); }
        else if (s.state == "NO_MEDIA_PRESENT") say(L"Pick a file to play first");
        else avt("Play", "<Speed>1</Speed>");
    });
}
void Engine::stopPlayback() {
    post([this] {
        needBox();
        saveProgress();
        wasPlaying_ = false;
        resumeAt_ = 0;
        avt("Stop");
    });
}
void Engine::seekBy(int d) { post([this, d] { auto s = snapshot(); if (s.playing() || s.paused()) doSeek(s.pos + d); }); }
void Engine::seekTo(int p) { post([this, p] { auto s = snapshot(); if (s.playing() || s.paused()) doSeek(p); }); }
void Engine::setVolume(int v) {
    // While the slider moves only the newest value matters. Show it at once, so
    // quick repeated presses add up instead of starting from the old value.
    v = std::clamp(v, 0, 100);
    bool waiting = wantVolume_.exchange(v) >= 0;
    { std::lock_guard g(m_); snap_.volume = v; }
    if (waiting) return;
    post([this] {
        int v = wantVolume_.exchange(-1);
        needBox();
        rc("SetVolume", "<Channel>Master</Channel><DesiredVolume>" + std::to_string(v) + "</DesiredVolume>");
        std::lock_guard g(m_);
        if (wantVolume_ < 0) snap_.volume = v;   // unless a newer value is already waiting
    });
}
void Engine::setMute(bool on) {
    post([this, on] {
        needBox();
        rc("SetMute", std::string("<Channel>Master</Channel><DesiredMute>") + (on ? "1" : "0") + "</DesiredMute>");
        std::lock_guard g(m_);
        snap_.mute = on;
    });
}
void Engine::setAutoNext(bool on) {
    { std::lock_guard g(m_); snap_.autoNext = settings_.autoNext = on; }
    post([this] { save(); });
    changed();
}
void Engine::reconnect() { post([this] { if (!find()) say(L"TV box not found. Is it switched on and on this Wi-Fi?"); }); }

std::wstring Engine::lastDir() { std::lock_guard g(m_); return settings_.lastDir; }
void Engine::setLastDir(const std::wstring& d) {
    { std::lock_guard g(m_); if (settings_.lastDir == d) return; settings_.lastDir = d; }
    post([this] { save(); });
}
std::string Engine::theme() { std::lock_guard g(m_); return settings_.theme; }
void Engine::setTheme(const std::string& t) {
    { std::lock_guard g(m_); settings_.theme = t; }
    post([this] { save(); });
}
RemoteConfig Engine::remote() { std::lock_guard g(m_); return settings_.remote; }
void Engine::setRemote(const RemoteConfig& c) {
    { std::lock_guard g(m_); settings_.remote = c; }
    post([this] { save(); });
}
void Engine::windowRect(int& x, int& y, int& w, int& h) {
    std::lock_guard g(m_);
    x = settings_.x; y = settings_.y; w = settings_.w; h = settings_.h;
}
void Engine::setWindowRect(int x, int y, int w, int h) {
    std::lock_guard g(m_);
    settings_.x = x; settings_.y = y; settings_.w = w; settings_.h = h;
}

// ---- worker thread -----------------------------------------------------------
void Engine::run() {
    // A pretend box on this PC needs no network access, so no firewall question either.
    if (!server_.start(fixedBox_.rfind("http://127.", 0) == 0)) say(L"Could not start the file server; only links will play");
    find();
    for (;;) {
        std::function<void()> cmd;
        {
            std::unique_lock l(m_);
            cv_.wait_until(l, nextPoll_, [this] { return quit_ || !commands_.empty(); });
            if (quit_) break;
            if (!commands_.empty()) { cmd = std::move(commands_.front()); commands_.pop_front(); }
        }
        if (cmd) {
            try { cmd(); }
            catch (const SoapError& e) {
                logLine(e.what());
                bool skip = e.upnpCode == 710 || e.upnpCode == 711;
                say(skip ? L"The TV can't skip in this item" : toWide(e.what()));
            }
            catch (const std::exception& e) { logLine(e.what()); say(toWide(e.what())); }
            { std::lock_guard g(m_); snap_.casting = false; }
            std::lock_guard g(m_);
            if (!commands_.empty()) continue;
        }
        poll();
        keepAwake();
        nextPoll_ = Clock::now() + (snapshot().playing() ? 1000ms : 2000ms);
        changed();
    }
    saveProgress();
    save();
    SetThreadExecutionState(ES_CONTINUOUS);
}

void Engine::needBox() {
    if (!box_ && !find()) throw std::runtime_error("TV box not found. Is it switched on and on this Wi-Fi?");
}

bool Engine::find() {
    { std::lock_guard g(m_); snap_.searching = true; }
    changed();
    std::string location, name;
    { std::lock_guard g(m_); location = settings_.boxLocation; name = settings_.boxName; }
    std::optional<Device> d;
    if (!fixedBox_.empty()) d = describe(fixedBox_, 3000);
    else {
        if (!location.empty()) d = describe(location, 1500);
        if (!d) {
            int best = -1;
            for (auto& c : discover(3000)) {
                int score = c.name == name ? 2 : StrStrIW(toWide(c.name).c_str(), L"jio") ? 1 : 0;
                if (score > best) { best = score; d = c; }
            }
        }
    }
    lastSearch_ = Clock::now();
    if (d) {
        if (!box_ || box_->location != d->location) logLine("box: " + d->name + " at " + d->location);
        box_ = d;
        failures_ = 0;
        server_.allow(d->host);
        std::lock_guard g(m_);
        snap_.device = toWide(d->name);
        snap_.host = toWide(d->host);
        if (fixedBox_.empty()) { settings_.boxLocation = d->location; settings_.boxName = d->name; }
    }
    { std::lock_guard g(m_); snap_.searching = false; if (!d) snap_.online = false; }
    if (d) save();
    changed();
    return d.has_value();
}

void Engine::poll() {
    if (!box_ || failures_ >= 2) {
        if (Clock::now() - lastSearch_ < 10s) return;
        if (!find()) return;
    }
    try {
        std::string state = xmlTag(avt("GetTransportInfo"), "CurrentTransportState");
        std::string pi = avt("GetPositionInfo");
        std::string uri = xmlUnescape(xmlTag(pi, "TrackURI"));
        int pos = parseHms(xmlTag(pi, "RelTime")), dur = parseHms(xmlTag(pi, "TrackDuration"));
        int vol = -1, mute = -1;
        if (polls_++ % 3 == 0) {
            vol = atoi(xmlTag(rc("GetVolume", "<Channel>Master</Channel>"), "CurrentVolume").c_str());
            std::string mu = xmlTag(rc("GetMute", "<Channel>Master</Channel>"), "CurrentMute");
            mute = mu == "1" || mu == "true";
        }
        failures_ = 0;
        if (state != lastState_) {
            logLine("state " + lastState_ + " -> " + state + " at " + toHms(pos) + " of " + toHms(dur));
            if (state == "PAUSED_PLAYBACK") pausedSince_ = Clock::now();
            lastState_ = state;
        }

        // Another app or phone started something else on the TV.
        if (current_ && !uri.empty() && uri != curUrl_) {
            logLine("another sender took over the TV");
            saveProgress();
            current_.reset();
            wasPlaying_ = false;
            resumeAt_ = 0;
        }
        if (current_ && !dur) dur = curDur_;

        // After a skip the box reports the old position for a moment, and while
        // paused it does so until playback resumes.
        if (holding_) {
            bool caughtUp = std::abs(pos - holdTarget_) <= 4;
            bool wait = state == "PAUSED_PLAYBACK" ? holdPaused_ : Clock::now() < holdUntil_;
            if (state != "PAUSED_PLAYBACK" && holdPaused_) { holdPaused_ = false; holdUntil_ = Clock::now() + 4s; wait = true; }
            if (caughtUp || !wait) holding_ = false;
            else pos = holdTarget_;
        }

        bool stopped = state == "STOPPED" || state == "NO_MEDIA_PRESENT";
        bool finished = false;
        if (current_) {
            if (state == "PLAYING") {
                wasPlaying_ = true;
                lastPos_ = pos;
                if (resumeAt_) {
                    int to = resumeAt_;
                    resumeAt_ = 0;
                    try { doSeek(to); pos = to; say(L"Resumed from " + clockText(to) + L". Press Home to start over."); }
                    catch (const SoapError& e) { logLine(e.what()); }
                } else if (Clock::now() - lastSave_ > 10s) saveProgress();
            } else if (stopped && wasPlaying_) {
                wasPlaying_ = false;
                finished = dur > 0 && lastPos_ >= dur - 15;
                logLine(finished ? "finished" : "stopped on the TV at " + toHms(lastPos_));
                if (!finished) saveProgress();
            }
        }
        std::wstring title;
        if (current_) title = current_->title;
        else if (!stopped) title = toWide(xmlUnescape(xmlTag(xmlUnescape(xmlTag(pi, "TrackMetaData")), "title")));
        {
            std::lock_guard g(m_);
            snap_.online = true;
            snap_.state = state;
            snap_.pos = stopped ? 0 : pos;
            snap_.dur = dur;
            snap_.title = title;
            snap_.ours = current_.has_value();
            snap_.servingFile = current_ && !current_->url;
            if (vol >= 0 && wantVolume_ < 0) snap_.volume = vol;
            if (mute >= 0) snap_.mute = mute;
        }
        if (finished) {
            if (!current_->url) { std::lock_guard g(m_); settings_.resume.erase(current_->target); }
            try { advance(false); }
            catch (const std::exception& e) { logLine(e.what()); say(toWide(e.what())); }
            std::lock_guard g(m_);
            snap_.casting = false;
        }
    } catch (const SoapError& e) {
        if (++failures_ == 2) {
            logLine(std::string("lost the box: ") + e.what());
            lastSearch_ = {};
            std::lock_guard g(m_);
            snap_.online = false;
        }
    }
}

void Engine::doCast(const Item& it) {
    needBox();
    { std::lock_guard g(m_); snap_.casting = true; }
    changed();
    const char* mime = mimeFor(it.url ? it.target.substr(0, it.target.find_first_of(L"?#")) : it.target);
    unsigned long long size = 0;
    if (!it.url) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(it.target.c_str(), GetFileExInfoStandard, &a) || a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            throw std::runtime_error("File not found: " + toUtf8(it.target));
        if (!mime) throw std::runtime_error("Not a media file: " + toUtf8(it.title));
        if (!server_.port()) throw std::runtime_error("The file server is not running");
        size = ((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    }
    std::string m = mime ? mime : "video/mp4";
    int dur = m.rfind("image", 0) == 0 ? 0 : probeDuration(it.target);
    std::string url = it.url ? toUtf8(it.target)
        : "http://" + localIpFor(box_->host) + ":" + std::to_string(server_.port()) + server_.publish(it.target, m);
    saveProgress();
    logLine("cast " + toUtf8(it.title) + " (" + toHms(dur) + ")");
    avt("SetAVTransportURI", "<CurrentURI>" + xmlEscape(url) + "</CurrentURI><CurrentURIMetaData>" +
        xmlEscape(didl(url, m, toUtf8(it.title), dur, size)) + "</CurrentURIMetaData>");
    current_ = it;
    curUrl_ = url;
    curDur_ = dur;
    lastPos_ = 0;
    wasPlaying_ = holding_ = false;
    resumeAt_ = 0;
    {   // the previous item's length must not limit where this one resumes
        std::lock_guard g(m_);
        snap_.pos = 0;
        snap_.dur = dur;
        snap_.state = "TRANSITIONING";
    }
    if (!it.url && dur) {
        std::lock_guard g(m_);
        auto r = settings_.resume.find(it.target);
        if (r != settings_.resume.end() && r->second.pos < dur) resumeAt_ = r->second.pos;
    }
    Sleep(400);   // the box needs a moment between the two calls
    avt("Play", "<Speed>1</Speed>");
}

void Engine::doSeek(int pos) {
    auto s = snapshot();
    pos = std::max(0, pos);
    if (s.dur) pos = std::min(pos, std::max(0, s.dur - 2));
    resumeAt_ = 0;
    avt("Seek", "<Unit>REL_TIME</Unit><Target>" + toHms(pos) + "</Target>");
    holding_ = true;
    holdTarget_ = lastPos_ = pos;
    holdPaused_ = s.paused();
    holdUntil_ = Clock::now() + 4s;
    std::lock_guard g(m_);
    snap_.pos = pos;   // quick repeated presses add up
}

std::optional<Item> Engine::nextInFolder() {
    if (!current_ || current_->url) return std::nullopt;
    std::string kind = std::string(mimeFor(current_->target)).substr(0, 5);
    if (kind == "image") return std::nullopt;
    for (auto& f : mediaFilesIn(parentDir(current_->target)))
        if (StrCmpLogicalW(f.c_str(), current_->target.c_str()) > 0 && kind == std::string(mimeFor(f)).substr(0, 5)) return Item::from(f);
    return std::nullopt;
}
void Engine::advance(bool userAsked) {
    std::optional<Item> n;
    bool folder;
    {
        std::lock_guard g(m_);
        folder = snap_.autoNext || userAsked;
        if (!snap_.queue.empty()) { n = snap_.queue.front(); snap_.queue.erase(snap_.queue.begin()); }
    }
    if (!n && folder) n = nextInFolder();
    if (n) { say(L"Next: " + n->title); doCast(*n); }
    else if (userAsked) say(L"Nothing next in the queue or folder");
}

void Engine::saveProgress() {
    lastSave_ = Clock::now();
    if (!current_ || current_->url || !curDur_ || resumeAt_ || !lastPos_) return;
    { std::lock_guard g(m_); settings_.remember(current_->target, lastPos_, curDur_); }
    save();
}
void Engine::save() {
    bool ok;
    { std::lock_guard g(m_); ok = settings_.save(settingsFile_); }
    if (!ok && !saveWarned_) { saveWarned_ = true; say(L"Can't save settings in this folder"); }
}
void Engine::keepAwake() {
    // Also for the first half hour of a pause, so a tea break doesn't end the film.
    auto s = snapshot();
    bool on = s.online && s.servingFile && (s.playing() || (s.paused() && Clock::now() - pausedSince_ < 30min));
    SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED : 0));
}

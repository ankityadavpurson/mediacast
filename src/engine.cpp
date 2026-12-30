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
    // The worker may be waiting up to 30 seconds for a slow TV. Progress is saved
    // every few seconds, so write what we have and let the process end.
    if (WaitForSingleObject(thread_.native_handle(), 3000) == WAIT_OBJECT_0) thread_.join();
    else {
        thread_.detach();
        logLine("closing while the TV is still busy");
        save();
    }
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
    // The TV can take seconds to react. Extra clicks meanwhile would undo the first.
    if (playPausePending_.exchange(true)) return;
    bool pause = snapshot().playing();   // what the button showed when it was pressed
    post([this, pause] {
        struct Done { std::atomic<bool>& b; ~Done() { b = false; } } done{playPausePending_};
        needBox();
        std::string state = snapshot().state;
        if (pause) {
            bool stuck = Clock::now() < movingUntil_;   // playing, but the TV believes it is stopped
            try {
                if (stuck) avt("Pause"); else playbackCommand("Pause", "", "PAUSED_PLAYBACK");
                saveProgress();
            }
            catch (const SoapError& e) {
                if (!e.upnpCode || (!current_ && !stale_)) throw;
                if (stale_) { auto now = snapshot(); std::lock_guard g(m_); settings_.remember(stale_->target, now.pos, now.dur); }
                saveProgress();          // stuck: stopping works, and Play continues from the saved place
                wasPlaying_ = false;
                playbackCommand("Stop", "");
                say(L"The TV wouldn't pause, so it was stopped. Play continues from here.", Tone::Warning);
            }
            return;
        }
        // A stopped film, or one sent before a restart, is sent again and resumes at its saved place.
        if (stale_) return doCast(Item(*stale_));
        if (current_ && (state == "STOPPED" || state == "NO_MEDIA_PRESENT")) return doCast(Item(*current_));
        if (state == "NO_MEDIA_PRESENT") return say(L"Pick a file to play first", Tone::Warning);
        try { playbackCommand("Play", "<Speed>1</Speed>", "PLAYING"); }
        catch (const SoapError& e) {
            if (!e.upnpCode || !current_) throw;
            doCast(Item(*current_));
        }
    });
}
void Engine::stopPlayback() {
    post([this] {
        needBox();
        saveProgress();
        wasPlaying_ = false;
        resumeAt_ = 0;
        playbackCommand("Stop", "");
    });
}
void Engine::seekBy(int d) {
    if (wantSkip_.fetch_add(d)) return;   // one is waiting already and will take this along
    post([this] {
        int by = wantSkip_.exchange(0);
        if (by && seekable()) doSeek(snapshot().pos + by);
    });
}
void Engine::seekTo(int p) { post([this, p] { if (seekable()) doSeek(p); }); }
bool Engine::seekable() {
    if (stale_) { say(L"Press Play first to continue this film", Tone::Warning); return false; }
    auto s = snapshot();
    return s.playing() || s.paused();
}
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
void Engine::reconnect() { post([this] { if (!find()) say(L"TV box not found. Is it switched on and on this Wi-Fi?", Tone::Error); }); }

std::wstring Engine::lastDir() { std::lock_guard g(m_); return settings_.lastDir; }
void Engine::setLastDir(const std::wstring& d) {
    { std::lock_guard g(m_); if (settings_.lastDir == d) return; settings_.lastDir = d; }
    post([this] { save(); });
}
bool Engine::showNerd() { std::lock_guard g(m_); return settings_.showNerd; }
void Engine::setShowNerd(bool on) {
    { std::lock_guard g(m_); settings_.showNerd = on; }
    post([this] { save(); });
}
bool Engine::showRemaining() { std::lock_guard g(m_); return settings_.showRemaining; }
void Engine::setShowRemaining(bool on) {
    { std::lock_guard g(m_); settings_.showRemaining = on; }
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
    if (!server_.start(fixedBox_.rfind("http://127.", 0) == 0)) say(L"Could not start the file server; only links will play", Tone::Error);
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
                if (e.upnpCode == 710 || e.upnpCode == 711) say(L"The TV can't skip in this item", Tone::Warning);
                else if (e.upnpCode == 501 || e.upnpCode == 701) say(L"The TV is busy and didn't accept that. Try again in a moment.", Tone::Warning);
                else say(toWide(e.what()), Tone::Error);
            }
            catch (const std::exception& e) { logLine(e.what()); say(toWide(e.what()), Tone::Error); }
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

// What the TV is doing. It can get stuck saying "stopped" while the film runs, so a
// position that moves on counts as playing.
std::string Engine::tvState(const std::string& positionInfo) {
    auto asked = Clock::now();
    std::string state = xmlTag(avt("GetTransportInfo"), "CurrentTransportState");
    replyMs_ = (int)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - asked).count();
    rawState_ = state;
    std::string pi = positionInfo.empty() ? avt("GetPositionInfo") : positionInfo;
    std::string uri = xmlUnescape(xmlTag(pi, "TrackURI"));
    int pos = parseHms(xmlTag(pi, "RelTime"));
    bool moving = uri == rawUri_ && rawPos_ > 0 && pos > rawPos_ && pos - rawPos_ < 60;
    bool same = uri == rawUri_ && pos == rawPos_;
    if (state != "STOPPED") movingUntil_ = {};
    else if (moving) movingUntil_ = Clock::now() + 4s;      // positions come in whole seconds
    else if (!same) movingUntil_ = {};
    rawUri_ = uri;
    rawPos_ = pos;
    return state == "STOPPED" && Clock::now() < movingUntil_ ? "PLAYING" : state;
}

// The TV refuses commands (501, 701) while it is still busy with the last one, and often
// carries them out all the same. So watch for the result, and ask again only if none comes.
void Engine::playbackCommand(const char* action, const std::string& args, const char* wanted) {
    { std::lock_guard g(m_); snap_.casting = true; }   // the window shows "Loading" if this takes long
    for (int attempt = 1;; attempt++) {
        try { avt(action, args); return; }
        catch (const SoapError& e) {
            logLine(std::string(action) + ": " + e.what() + ", attempt " + std::to_string(attempt));
            bool busy = e.upnpCode == 501 || e.upnpCode == 701;
            SYSTEMTIME t;
            GetLocalTime(&t);
            char at[16];
            sprintf_s(at, "%02d:%02d  ", t.wHour, t.wMinute);
            lastError_ = at + std::string(action) + (e.upnpCode ? " refused, error " + std::to_string(e.upnpCode) : " got no answer");
            if (e.upnpCode && !busy) throw;
            changed();
            if (!*wanted) {
                if (!busy || attempt == 4) throw;
                Sleep(1500);
                continue;
            }
            for (int i = 0; i < attempt * 3; i++) {
                Sleep(1000);
                try { if (tvState() == wanted) { logLine(std::string(action) + " worked after all"); return; } }
                catch (const SoapError&) { if (!e.upnpCode) throw; }
            }
            if (attempt == 3) throw;
        }
    }
}

void Engine::updateDetails() {
    if (!box_) return;
    auto w = [](const std::string& t) { return toWide(t.empty() ? "Not given" : t); };
    Facts about{{L"IP address", w(box_->host)}, {L"Made by", w(box_->maker)}, {L"Model", w(box_->model)}, {L"Type", w(box_->about)}};

    auto now = Clock::now();
    unsigned long long sent = server_.sent();
    double secs = std::chrono::duration<double>(now - sentAt_).count(), rate = secs > 0 && secs < 30 ? (sent - sentBefore_) * 8 / secs / 1e6 : 0;
    sentBefore_ = sent;
    sentAt_ = now;
    char traffic[96];
    sprintf_s(traffic, "%.1f MB sent, now %.1f Mbit/s, %d open", sent / 1048576.0, rate, server_.connections());
    std::string from = curUrl_.substr(0, curUrl_.find("/media?"));   // without the private part of the address
    Facts nerd{{L"TV reports", w(rawState_ + " at " + toHms(rawPos_))},
               {L"Reply time", std::to_wstring(replyMs_) + L" ms"},
               {L"Streaming from", current_ ? toWide(from) : L"Nothing sent yet"},
               {L"File type", current_ ? w(curMime_) : L"Nothing sent yet"},
               {L"Traffic", toWide(traffic)},
               {L"Can play", w(formats_)},
               {L"DLNA version", w(box_->dlna)},
               {L"Device ID", w(box_->id)},
               {L"Description", w(box_->location)},
               {L"Last problem", lastError_.empty() ? L"None since the app opened" : toWide(lastError_)}};
    std::lock_guard g(m_);
    snap_.about = std::move(about);
    snap_.nerd = std::move(nerd);
}

static std::string countFormats(const std::string& sink) {
    int video = 0, audio = 0, image = 0;
    std::vector<std::string> seen;
    for (size_t p = 0; p < sink.size();) {
        size_t e = std::min(sink.find(',', p), sink.size());
        std::string one = sink.substr(p, e - p);        // http-get:*:video/mp4:DLNA...
        p = e + 1;
        size_t a = one.find(':', one.find(':') + 1);
        if (one.rfind("http-get:", 0) != 0 || a == std::string::npos) continue;
        std::string type = one.substr(a + 1, one.find_first_of(":;", a + 1) - a - 1);
        if (std::find(seen.begin(), seen.end(), type) != seen.end()) continue;
        seen.push_back(type);
        video += type.rfind("video/", 0) == 0;
        audio += type.rfind("audio/", 0) == 0;
        image += type.rfind("image/", 0) == 0;
    }
    if (seen.empty()) return {};
    return std::to_string(video) + " video, " + std::to_string(audio) + " audio and " + std::to_string(image) + " picture formats";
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
        if (!box_ || box_->location != d->location) {
            logLine("box: " + d->name + " at " + d->location);
            formats_.clear();
            try { if (!d->cmUrl.empty()) formats_ = countFormats(xmlUnescape(xmlTag(soap(*d, Service::ConnectionManager, "GetProtocolInfo"), "Sink"))); }
            catch (const SoapError&) {}
        }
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
        std::string pi = avt("GetPositionInfo");
        std::string state = tvState(pi);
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
        stale_.reset();
        if (!current_ && !uri.empty()) {
            std::string sent;
            std::wstring target;
            { std::lock_guard g(m_); sent = settings_.lastUrl; target = settings_.lastTarget; }
            if (uri == sent && !target.empty()) {
                Item it = Item::from(target);
                if (!it.url) stale_ = it;
                else { current_ = it; curUrl_ = uri; curDur_ = dur; lastPos_ = pos; }   // a link plays on without us
            }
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
                    // The TV remembers its own place, and may even have played on after we closed.
                    bool there = pos >= to - 30 && pos <= to + 600;
                    if (there) to = pos;
                    try { if (!there) { doSeek(to); pos = to; } say(L"Resumed from " + clockText(to) + L". Press Home to start over."); }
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
        else if (stale_) title = stale_->title;
        else if (!stopped) title = toWide(xmlUnescape(xmlTag(xmlUnescape(xmlTag(pi, "TrackMetaData")), "title")));
        {
            std::lock_guard g(m_);
            snap_.online = true;
            snap_.state = state;
            snap_.pos = stopped ? 0 : pos;
            snap_.dur = dur;
            snap_.title = title;
            snap_.ours = current_ || stale_;
            snap_.servingFile = current_ && !current_->url;
            if (vol >= 0 && wantVolume_ < 0) snap_.volume = vol;
            if (mute >= 0) snap_.mute = mute;
        }
        updateDetails();
        if (finished) {
            if (!current_->url) { std::lock_guard g(m_); settings_.resume.erase(current_->target); }
            try { advance(false); }
            catch (const std::exception& e) { logLine(e.what()); say(toWide(e.what()), Tone::Error); }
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
    playbackCommand("SetAVTransportURI", "<CurrentURI>" + xmlEscape(url) + "</CurrentURI><CurrentURIMetaData>" +
        xmlEscape(didl(url, m, toUtf8(it.title), dur, size)) + "</CurrentURIMetaData>");
    current_ = it;
    stale_.reset();
    curUrl_ = url;
    curMime_ = m;
    curDur_ = dur;
    lastPos_ = 0;
    wasPlaying_ = holding_ = false;
    resumeAt_ = rawPos_ = 0;
    movingUntil_ = {};
    {   // the previous item's length must not limit where this one resumes
        std::lock_guard g(m_);
        snap_.pos = 0;
        snap_.dur = dur;
        snap_.state = "TRANSITIONING";
        settings_.lastUrl = url;
        settings_.lastTarget = it.target;
    }
    if (!it.url && dur) {
        std::lock_guard g(m_);
        auto r = settings_.resume.find(it.target);
        if (r != settings_.resume.end() && r->second.pos < dur) resumeAt_ = r->second.pos;
    }
    save();
    Sleep(400);   // the box needs a moment between the two calls
    playbackCommand("Play", "<Speed>1</Speed>", "PLAYING");
}

void Engine::doSeek(int pos) {
    auto s = snapshot();
    pos = std::max(0, pos);
    if (s.dur) pos = std::min(pos, std::max(0, s.dur - 2));
    resumeAt_ = 0;
    playbackCommand("Seek", "<Unit>REL_TIME</Unit><Target>" + toHms(pos) + "</Target>");
    rawPos_ = std::max(1, pos);   // our own jump is not a sign of anything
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
    else if (userAsked) say(L"Nothing next in the queue or folder", Tone::Warning);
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
    if (!ok && !saveWarned_) { saveWarned_ = true; say(L"Can't save settings in this folder", Tone::Error); }
}
void Engine::keepAwake() {
    // Also for the first half hour of a pause, so a tea break doesn't end the film.
    auto s = snapshot();
    bool on = s.online && s.servingFile && (s.playing() || (s.paused() && Clock::now() - pausedSince_ < 30min));
    SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED : 0));
}

#include "player.h"
#include "probe.h"
#include "util.h"
#include <shlwapi.h>
#include <utility>
using namespace std::chrono_literals;

// The Jio box's DLNA side can lose touch with its own player: the film runs on, while Pause is
// refused, Stop is accepted but does nothing, and a new film is refused after 25 seconds.
static const char* kHung = "The TV has stopped obeying commands. Press Back on the TV's own remote, then Play here.";
Item Item::from(const std::wstring& target) {
    Item i;
    i.url = isUrl(target);
    i.target = i.url ? target : fullPath(target);
    i.title = fileName(i.url ? target.substr(0, target.find_first_of(L"?#")) : i.target);
    if (i.url) UrlUnescapeInPlace(i.title.data(), URL_UNESCAPE_AS_UTF8), i.title.resize(wcslen(i.title.c_str()));
    if (i.title.empty()) i.title = L"Stream";
    return i;
}

std::string tvId(const Device& d) { return d.id.empty() ? "at " + d.location : d.id; }

// ---- called from other threads ---------------------------------------------------
Player::Player(Store& store, MediaServer& server, int number, const KnownTv& known)
    : store_(store), server_(server), number_(number), traffic_(server.traffic(number)) {
    id_ = snap_.tv = known.id;
    location_ = known.location;
    snap_.autoNext = known.autoNext;
    snap_.device = known.name.empty() ? L"TV box" : toWide(known.name);
}
void Player::start() { thread_ = std::thread([this] { run(); }); }
void Player::quit() {
    { std::lock_guard g(m_); quit_ = true; }
    cv_.notify_all();
}
void Player::join(ULONGLONG deadline) {
    if (!thread_.joinable()) return;
    // The worker may be waiting up to 30 seconds for a slow TV. Its progress is saved
    // every few seconds, so after a while let the process end without it.
    ULONGLONG now = GetTickCount64();
    if (WaitForSingleObject(thread_.native_handle(), now < deadline ? (DWORD)(deadline - now) : 0) == WAIT_OBJECT_0) thread_.join();
    else {
        thread_.detach();
        log("closing while a TV is still busy");
    }
}
void Player::log(const std::string& s) {
    std::string name;
    { std::lock_guard g(m_); name = toUtf8(snap_.device); }
    logLine("[" + name + "] " + s);
}
std::string Player::id() { std::lock_guard g(m_); return id_; }
bool Player::matches(const Device& d) {
    std::lock_guard g(m_);
    return id_.empty() ? location_.empty() || location_ == d.location : id_ == tvId(d);
}
void Player::offer(const Device& d) {
    {
        std::lock_guard g(m_);
        if (snap_.online && location_ == d.location) return;
        if (id_.empty()) id_ = snap_.tv = tvId(d);   // taken, so no second TV gets this place
        offered_ = d;
    }
    post([this] { reach(); });
}
void Player::searching(bool on) {
    { std::lock_guard g(m_); if (snap_.online || snap_.searching == on) return; snap_.searching = on; }
    changed();
}
Snapshot Player::snapshot() { std::lock_guard g(m_); return snap_; }

void Player::post(std::function<void()> f) {
    { std::lock_guard g(m_); commands_.push_back(std::move(f)); }
    cv_.notify_all();
}
void Player::cast(Item it) { post([this, it] { doCast(it); }); }
void Player::castAll(std::vector<Item> v) {
    if (v.empty()) return;
    Item first = v.front();
    v.erase(v.begin());
    if (!v.empty()) enqueue(std::move(v));
    cast(first);
}
void Player::enqueue(std::vector<Item> v) {
    { std::lock_guard g(m_); snap_.queue.insert(snap_.queue.end(), v.begin(), v.end()); }
    changed();
}
void Player::removeQueued(size_t i) {
    { std::lock_guard g(m_); if (i < snap_.queue.size()) snap_.queue.erase(snap_.queue.begin() + i); }
    changed();
}
void Player::playQueued(size_t i) {
    Item it;
    {
        std::lock_guard g(m_);
        if (i >= snap_.queue.size()) return;
        it = snap_.queue[i];
        snap_.queue.erase(snap_.queue.begin() + i);
    }
    cast(it);
}
void Player::clearQueue() { { std::lock_guard g(m_); snap_.queue.clear(); } changed(); }
void Player::next() { post([this] { advance(true); }); }
void Player::playPause() {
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
                if (stale_) { auto now = snapshot(); store_.with([&](Settings& s) { s.remember(stale_->target, now.pos, now.dur); }); }
                saveProgress();          // stuck: stopping works, and Play continues from the saved place
                playbackCommand("Stop", "");
                if (ignoredStop()) throw std::runtime_error(kHung);
                wasPlaying_ = false;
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
void Player::stopPlayback() {
    post([this] {
        needBox();
        saveProgress();
        bool stuck = Clock::now() < movingUntil_, was = std::exchange(wasPlaying_, false);
        resumeAt_ = 0;
        playbackCommand("Stop", "");
        if (stuck && ignoredStop()) { wasPlaying_ = was; throw std::runtime_error(kHung); }
    });
}
void Player::seekBy(int d) {
    if (wantSkip_.fetch_add(d)) return;   // one is waiting already and will take this along
    post([this] {
        int by = wantSkip_.exchange(0);
        if (by && seekable()) doSeek(snapshot().pos + by);
    });
}
void Player::seekTo(int p) { post([this, p] { if (seekable()) doSeek(p); }); }
bool Player::seekable() {
    if (stale_) { say(L"Press Play first to continue this film", Tone::Warning); return false; }
    auto s = snapshot();
    return s.playing() || s.paused();
}
void Player::setVolume(int v) {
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
void Player::setMute(bool on) {
    post([this, on] {
        needBox();
        rc("SetMute", std::string("<Channel>Master</Channel><DesiredMute>") + (on ? "1" : "0") + "</DesiredMute>");
        std::lock_guard g(m_);
        snap_.mute = on;
    });
}
void Player::setAutoNext(bool on) {
    { std::lock_guard g(m_); snap_.autoNext = on; }
    store_.with([&](Settings& s) { if (auto* t = s.tv(id())) t->autoNext = on; });
    post([this] { save(); });
    changed();
}
bool Player::ignoredStop() {
    auto at = [this] { return parseHms(xmlTag(avt("GetPositionInfo"), "RelTime")); };
    Sleep(1000);
    int a = at();
    if (a <= 0) return false;
    Sleep(2000);          // positions come in whole seconds
    return at() > a;
}
// ---- worker thread -----------------------------------------------------------
void Player::run() {
    reach();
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
                log(e.what());
                if (e.upnpCode == 710 || e.upnpCode == 711) say(L"The TV can't skip in this item", Tone::Warning);
                else if (e.upnpCode == 501 || e.upnpCode == 701) say(L"The TV is busy and didn't accept that. Try again in a moment.", Tone::Warning);
                else say(toWide(e.what()), Tone::Error);
            }
            catch (const std::exception& e) { log(e.what()); say(toWide(e.what()), Tone::Error); }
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

void Player::needBox() {
    if (box_ || reach()) return;
    if (onLost) onLost(true);
    for (int i = 0; i < 50; i++) {   // a search takes a few seconds
        Sleep(100);
        bool found;
        { std::lock_guard g(m_); if (quit_) break; found = offered_.has_value(); }
        if (found && reach()) return;
    }
    throw std::runtime_error("TV not found. Is it switched on and on this Wi-Fi?");
}

// What the TV is doing. It can get stuck saying "stopped" while the film runs, so a
// position that moves on counts as playing.
std::string Player::tvState(const std::string& positionInfo) {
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
void Player::playbackCommand(const char* action, const std::string& args, const char* wanted) {
    { std::lock_guard g(m_); snap_.casting = true; }   // the window shows "Loading" if this takes long
    for (int attempt = 1;; attempt++) {
        auto asked = Clock::now();
        try { avt(action, args); return; }
        catch (const SoapError& e) {
            log(std::string(action) + ": " + e.what() + ", attempt " + std::to_string(attempt));
            bool busy = e.upnpCode == 501 || e.upnpCode == 701;
            SYSTEMTIME t;
            GetLocalTime(&t);
            char at[16];
            sprintf_s(at, "%02d:%02d  ", t.wHour, t.wMinute);
            lastError_ = at + std::string(action) + (e.upnpCode ? " refused, error " + std::to_string(e.upnpCode) : " got no answer");
            if (e.upnpCode && !busy) throw;
            changed();
            if (!*wanted) {
                if (busy && Clock::now() - asked > 15s) throw std::runtime_error(kHung);   // asking again only waits again
                if (!busy || attempt == 4) throw;
                Sleep(1500);
                continue;
            }
            for (int i = 0; i < attempt * 3; i++) {
                Sleep(1000);
                try { if (tvState() == wanted) { log(std::string(action) + " worked after all"); return; } }
                catch (const SoapError&) { if (!e.upnpCode) throw; }
            }
            if (attempt == 3) throw;
        }
    }
}

void Player::updateDetails() {
    if (!box_) return;
    auto w = [](const std::string& t) { return toWide(t.empty() ? "Not given" : t); };
    Facts about{{L"IP address", w(box_->host)}, {L"Made by", w(box_->maker)}, {L"Model", w(box_->model)}, {L"Type", w(box_->about)}};

    auto now = Clock::now();
    unsigned long long sent = traffic_->sent.load();
    double secs = std::chrono::duration<double>(now - sentAt_).count(), rate = secs > 0 && secs < 30 ? (sent - sentBefore_) * 8 / secs / 1e6 : 0;
    sentBefore_ = sent;
    sentAt_ = now;
    char traffic[96];
    sprintf_s(traffic, "%.1f MB sent, now %.1f Mbit/s, %d open", sent / 1048576.0, rate, traffic_->open.load());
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

bool Player::reach() {
    std::optional<Device> d;
    std::string id, location;
    {
        std::lock_guard g(m_);
        d.swap(offered_);
        id = id_;
        location = location_;
    }
    if (!d && !location.empty()) {
        d = describe(location, 1500);
        if (d && !id.empty() && tvId(*d) != id) d.reset();   // something else has that address now
    }
    lastSearch_ = Clock::now();
    if (d) {
        if (!box_ || box_->location != d->location) {
            log("TV: " + d->name + " at " + d->location);
            formats_.clear();
            try { if (!d->cmUrl.empty()) formats_ = countFormats(xmlUnescape(xmlTag(soap(*d, Service::ConnectionManager, "GetProtocolInfo"), "Sink"))); }
            catch (const SoapError&) {}
        }
        box_ = d;
        failures_ = 0;
        server_.allow(number_, d->host);
        std::string now = tvId(*d);
        bool autoNext = store_.with([&](Settings& s) {
            KnownTv* t = s.tv(now);
            if (!t && id != now) t = s.tv("");          // remembered by an older version, without its id
            if (!t && (t = s.tv("")) && t->location != d->location) t = nullptr;
            if (!t) t = &s.tvs.emplace_back();
            t->id = now;
            t->name = d->name;
            t->location = d->location;
            return t->autoNext;
        });
        std::lock_guard g(m_);
        id_ = snap_.tv = now;
        location_ = d->location;
        snap_.device = toWide(d->name);
        snap_.host = toWide(d->host);
        snap_.autoNext = autoNext;
        snap_.searching = false;
    } else {
        std::lock_guard g(m_);
        snap_.online = false;
    }
    if (d) save();
    changed();
    return d.has_value();
}

void Player::poll() {
    if (!box_ || failures_ >= 2) {
        if (Clock::now() - lastSearch_ < 10s) return;
        if (!reach()) { if (onLost) onLost(false); return; }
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
            log("state " + lastState_ + " -> " + state + " at " + toHms(pos) + " of " + toHms(dur));
            if (state == "PAUSED_PLAYBACK") pausedSince_ = Clock::now();
            lastState_ = state;
        }

        // Another app or phone started something else on the TV.
        if (current_ && !uri.empty() && uri != curUrl_) {
            log("another sender took over the TV");
            saveProgress();
            current_.reset();
            wasPlaying_ = false;
            resumeAt_ = 0;
        }
        stale_.reset();
        if (!current_ && !uri.empty()) {
            std::string sent;
            std::wstring target;
            store_.with([&](Settings& s) { if (auto* t = s.tv(id())) { sent = t->lastUrl; target = t->lastTarget; } });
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
                    catch (const SoapError& e) { log(e.what()); }
                } else if (Clock::now() - lastSave_ > 10s) saveProgress();
            } else if (stopped && wasPlaying_) {
                wasPlaying_ = false;
                finished = dur > 0 && lastPos_ >= dur - 15;
                log(finished ? "finished" : "stopped on the TV at " + toHms(lastPos_));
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
            if (!current_->url) store_.with([&](Settings& s) { s.resume.erase(current_->target); });
            try { advance(false); }
            catch (const std::exception& e) { log(e.what()); say(toWide(e.what()), Tone::Error); }
            std::lock_guard g(m_);
            snap_.casting = false;
        }
    } catch (const SoapError& e) {
        if (++failures_ == 2) {
            log(std::string("lost the box: ") + e.what());
            lastSearch_ = {};
            std::lock_guard g(m_);
            snap_.online = false;
        }
    }
}

void Player::doCast(const Item& it) {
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
        : "http://" + localIpFor(box_->host) + ":" + std::to_string(server_.port()) + server_.publish(number_, it.target, m);
    saveProgress();
    log("cast " + toUtf8(it.title) + " (" + toHms(dur) + ")");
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
    }
    store_.with([&](Settings& s) { if (auto* t = s.tv(id())) { t->lastUrl = url; t->lastTarget = it.target; } });
    if (!it.url && dur) {
        store_.with([&](Settings& s) {
            auto r = s.resume.find(it.target);
            if (r != s.resume.end() && r->second.pos < dur) resumeAt_ = r->second.pos;
        });
    }
    save();
    Sleep(400);   // the box needs a moment between the two calls
    playbackCommand("Play", "<Speed>1</Speed>", "PLAYING");
}

void Player::doSeek(int pos) {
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

std::optional<Item> Player::nextInFolder() {
    if (!current_ || current_->url) return std::nullopt;
    std::string kind = std::string(mimeFor(current_->target)).substr(0, 5);
    if (kind == "image") return std::nullopt;
    for (auto& f : mediaFilesIn(parentDir(current_->target)))
        if (StrCmpLogicalW(f.c_str(), current_->target.c_str()) > 0 && kind == std::string(mimeFor(f)).substr(0, 5)) return Item::from(f);
    return std::nullopt;
}
void Player::advance(bool userAsked) {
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

void Player::saveProgress() {
    lastSave_ = Clock::now();
    if (!current_ || current_->url || !curDur_ || resumeAt_ || !lastPos_) return;
    store_.with([&](Settings& s) { s.remember(current_->target, lastPos_, curDur_); });
    save();
}
void Player::save() {
    if (!store_.save() && !saveWarned_) { saveWarned_ = true; say(L"Can't save settings in this folder", Tone::Error); }
}
void Player::keepAwake() {
    // Also for the first half hour of a pause, so a tea break doesn't end the film.
    auto s = snapshot();
    bool on = s.online && s.servingFile && (s.playing() || (s.paused() && Clock::now() - pausedSince_ < 30min));
    SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED : 0));
}

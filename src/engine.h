#pragma once
#include "dlna.h"
#include "mediaserver.h"
#include "settings.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

struct Item {
    std::wstring target, title;   // file path or URL
    bool url = false;
    static Item from(const std::wstring& target);
};

enum class Tone { Info, Warning, Error };   // how a message is coloured

using Facts = std::vector<std::pair<std::wstring, std::wstring>>;   // label, value

struct Snapshot {
    bool online = false, searching = true, casting = false;
    bool ours = false;        // the TV is playing what this app sent
    bool servingFile = false; // ...and it is a file on this PC
    std::wstring device, host, title;
    std::string state = "UNKNOWN";
    int pos = 0, dur = 0, volume = -1;
    bool mute = false, autoNext = true;
    std::vector<Item> queue;
    Facts about, nerd;        // for the TV details panel
    std::wstring message;     // last notice, for the phone page
    int messageId = 0;
    Tone messageTone = Tone::Info;
    bool playing() const { return state == "PLAYING" || state == "TRANSITIONING"; }
    bool paused() const { return state == "PAUSED_PLAYBACK"; }
};

// Owns the box, the media server, queue and resume points. Every network call
// runs on its one worker thread; the public calls return at once.
class Engine {
public:
    std::function<void()> onChange;                      // called on the worker
    std::function<void(const std::wstring&, Tone)> onMessage;  // called on the worker

    void start(const std::wstring& settingsFile, const std::string& fixedBox = "");
    void stop();
    Snapshot snapshot();

    void cast(Item it);
    void castAll(std::vector<Item> items);   // plays the first, queues the rest
    void enqueue(std::vector<Item> items);
    void removeQueued(size_t i);
    void playQueued(size_t i);
    void clearQueue();
    void next();
    void playPause();
    void stopPlayback();
    void seekBy(int delta);
    void seekTo(int pos);
    void setVolume(int v);
    void setMute(bool on);
    void setAutoNext(bool on);
    void reconnect();

    std::wstring lastDir();
    void setLastDir(const std::wstring& d);
    bool showNerd();
    void setShowNerd(bool on);
    bool showRemaining();
    void setShowRemaining(bool on);
    std::string theme();
    void setTheme(const std::string& t);
    RemoteConfig remote();
    void setRemote(const RemoteConfig& c);
    void windowRect(int& x, int& y, int& w, int& h);
    void setWindowRect(int x, int y, int w, int h);
private:
    using Clock = std::chrono::steady_clock;
    void post(std::function<void()> f);
    void run();
    void poll();
    bool find();
    void doCast(const Item& it);
    void doSeek(int pos);
    void advance(bool userAsked);
    std::optional<Item> nextInFolder();
    void saveProgress();
    void save();
    void keepAwake();
    void say(const std::wstring& s, Tone t = Tone::Info) {
        { std::lock_guard g(m_); snap_.message = s; snap_.messageId++; snap_.messageTone = t; }
        if (onMessage) onMessage(s, t);
    }
    void changed() { if (onChange) onChange(); }
    std::string avt(const char* a, const std::string& x = "") { return soap(*box_, Service::AVTransport, a, x); }
    std::string rc(const char* a, const std::string& x = "") { return soap(*box_, Service::RenderingControl, a, x); }
    void needBox();
    void playbackCommand(const char* action, const std::string& args, const char* wanted = "");
    bool seekable();
    void updateDetails();
    std::string tvState(const std::string& positionInfo = "");

    std::mutex m_;                 // guards snap_, settings_, commands_
    std::condition_variable cv_;
    std::deque<std::function<void()>> commands_;
    Snapshot snap_;
    Settings settings_;
    std::wstring settingsFile_;
    std::string fixedBox_;
    std::thread thread_;
    bool quit_ = false;
    std::atomic<int> wantVolume_{-1}, wantSkip_{0};
    std::atomic<bool> playPausePending_{false};

    // Worker thread only:
    MediaServer server_;
    std::optional<Device> box_;
    std::optional<Item> current_;
    std::optional<Item> stale_;     // sent before this app was restarted: on the TV, but its stream is gone
    std::string curUrl_, lastState_;
    std::string rawUri_;           // last position the TV itself gave, and for what
    int rawPos_ = 0;
    std::string rawState_, formats_, lastError_, curMime_;
    int replyMs_ = 0;
    unsigned long long sentBefore_ = 0;
    Clock::time_point sentAt_{};
    int curDur_ = 0, lastPos_ = 0, resumeAt_ = 0, failures_ = 0, polls_ = 0;
    bool wasPlaying_ = false, saveWarned_ = false;
    int holdTarget_ = 0;           // shown until the box catches up with a skip
    bool holding_ = false, holdPaused_ = false;
    Clock::time_point holdUntil_{}, lastSearch_{}, lastSave_{}, movingUntil_{}, pausedSince_{}, nextPoll_{};
};

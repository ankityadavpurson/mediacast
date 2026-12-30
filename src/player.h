#pragma once
#include "dlna.h"
#include "mediaserver.h"
#include "store.h"
#include <condition_variable>
#include <deque>
#include <memory>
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
    std::string tv;           // its device id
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

std::string tvId(const Device& d);   // its own id, or its address if it has none

// Controls one TV: what it plays, its queue and its place. Every network call runs on
// its own worker thread, so a slow TV holds up nobody else; the public calls return at once.
class Player {
public:
    std::function<void()> onChange;                            // these are called on the worker
    std::function<void(const std::wstring&, Tone)> onMessage;
    std::function<void(bool urgent)> onLost;                   // not at its last address; urgent = someone is waiting

    // "number" tells the TVs of this run apart. A TV without an id takes the first one offered.
    Player(Store& store, MediaServer& server, int number, const KnownTv& known);
    void start();
    void quit();                             // asks the worker to finish; join() waits for it
    void join(ULONGLONG deadline);
    Snapshot snapshot();

    std::string id();
    bool matches(const Device& d);
    void offer(const Device& d);             // found on the network, perhaps at a new address
    void searching(bool on);                 // shown only while the TV isn't connected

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
private:
    using Clock = std::chrono::steady_clock;
    void post(std::function<void()> f);
    void run();
    void poll();
    bool reach();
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
    void log(const std::string& s);
    void changed() { if (onChange) onChange(); }
    std::string avt(const char* a, const std::string& x = "") { return soap(*box_, Service::AVTransport, a, x); }
    std::string rc(const char* a, const std::string& x = "") { return soap(*box_, Service::RenderingControl, a, x); }
    void needBox();
    void playbackCommand(const char* action, const std::string& args, const char* wanted = "");
    bool seekable();
    bool ignoredStop();
    void updateDetails();
    std::string tvState(const std::string& positionInfo = "");

    std::mutex m_;                 // guards everything down to quit_
    std::condition_variable cv_;
    std::deque<std::function<void()>> commands_;
    Snapshot snap_;
    std::string id_, location_;
    std::optional<Device> offered_;
    bool quit_ = false;

    Store& store_;
    MediaServer& server_;
    const int number_;
    std::shared_ptr<Traffic> traffic_;
    std::thread thread_;
    std::atomic<int> wantVolume_{-1}, wantSkip_{0};
    std::atomic<bool> playPausePending_{false};

    // Worker thread only:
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

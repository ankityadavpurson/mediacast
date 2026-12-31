#pragma once
#include "player.h"

struct TvInfo {   // one line of the TV list
    std::string id;
    std::wstring name, title;
    std::string state;
    int pos = 0;
    bool online = false, searching = false, casting = false, selected = false, servingFile = false;
};

// Finds the TVs and gives each a player; holds what they share: settings and file server.
class Engine {
public:
    std::function<void()> onChange;                            // called on worker threads
    std::function<void(const std::wstring&, Tone)> onMessage;

    // fixedTvs: comma-separated description URLs to use instead of searching (for testing).
    void start(const std::wstring& settingsFile, const std::string& fixedTvs = "");
    void stop();

    std::shared_ptr<Player> tv();                              // the one the window controls; never null
    std::shared_ptr<Player> tv(const std::string& id);         // nullptr when there is none
    std::vector<TvInfo> tvs();
    void select(const std::string& id);
    void forget(const std::string& id);                        // until it is seen again
    void search();                                             // look for TVs now

    std::wstring lastDir();
    void setLastDir(const std::wstring& d);
    bool showNerd();
    void setShowNerd(bool on);
    bool trayHint();
    void setTrayHint();
    bool checkUpdates();
    std::string skippedUpdate();
    void skipUpdate(const std::string& version);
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
    void run();
    void scan();
    std::shared_ptr<Player> add(const KnownTv& known);         // list_ must be locked
    std::vector<std::shared_ptr<Player>> players();
    void saveSoon();

    Store store_;
    MediaServer server_;
    std::vector<std::string> fixed_;
    std::thread thread_;
    std::mutex list_;                                          // guards players_, retired_, selected_
    std::vector<std::shared_ptr<Player>> players_, retired_;
    std::shared_ptr<Player> selected_;
    int nextNumber_ = 0;
    std::mutex m_;                                             // guards the flags below
    std::condition_variable cv_;
    bool quit_ = false, wantScan_ = true, wantSave_ = false, urgent_ = true;
};

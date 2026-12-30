#pragma once
#include "common.h"
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

enum class RangeKind { Full, Partial, Invalid };
// Parses one "bytes=a-b", "bytes=a-" or "bytes=-n" header value.
RangeKind parseRange(const std::string& header, unsigned long long size, unsigned long long& start, unsigned long long& end);

struct Traffic { std::atomic<unsigned long long> sent{0}; std::atomic<int> open{0}; };   // for one TV

// Serves only published files, at unguessable addresses, each only to the TV it was sent to.
class MediaServer {
public:
    ~MediaServer() { stop(); }
    bool start(bool thisPcOnly);
    void stop();
    void allow(int tv, const std::string& ip);
    std::string publish(int tv, const std::wstring& path, const std::string& mime);   // -> "/media?t=..."
    int port() const { return port_; }
    std::shared_ptr<Traffic> traffic(int tv);
private:
    struct Client { in_addr ip{}; std::shared_ptr<Traffic> traffic = std::make_shared<Traffic>(); };
    struct Entry { int tv = 0; std::string token; std::wstring path; std::string mime; };
    void acceptLoop();
    void serve(SOCKET s, in_addr from);
    SOCKET listen_ = INVALID_SOCKET;
    int port_ = 0;
    std::thread thread_;
    std::mutex m_;
    std::deque<Entry> entries_;   // current and previous of each TV
    std::map<int, Client> clients_;
    std::set<SOCKET> open_;
    std::atomic<int> active_{0};
    std::atomic<bool> stopping_{false};
};

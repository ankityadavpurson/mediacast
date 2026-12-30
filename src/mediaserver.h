#pragma once
#include "common.h"
#include <deque>
#include <mutex>
#include <set>
#include <thread>

enum class RangeKind { Full, Partial, Invalid };
// Parses one "bytes=a-b", "bytes=a-" or "bytes=-n" header value.
RangeKind parseRange(const std::string& header, unsigned long long size, unsigned long long& start, unsigned long long& end);

// Serves only published files, at unguessable addresses, and only to the TV box.
class MediaServer {
public:
    ~MediaServer() { stop(); }
    bool start(bool thisPcOnly);
    void stop();
    void allow(const std::string& ip);
    std::string publish(const std::wstring& path, const std::string& mime);   // -> "/media?t=..."
    int port() const { return port_; }
    unsigned long long sent() const { return sent_; }   // bytes, since the start
    int connections() const { return active_; }
private:
    struct Entry { std::string token; std::wstring path; std::string mime; };
    void acceptLoop();
    void serve(SOCKET s);
    SOCKET listen_ = INVALID_SOCKET;
    int port_ = 0;
    std::thread thread_;
    std::mutex m_;
    std::deque<Entry> entries_;   // current and previous
    std::set<SOCKET> open_;
    std::atomic<unsigned long long> sent_{0};
    std::atomic<int> active_{0};
    std::atomic<bool> stopping_{false};
    in_addr allowed_{};
};

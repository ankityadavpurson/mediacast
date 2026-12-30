#pragma once
#include "common.h"
#include <condition_variable>
#include <mutex>
#include <thread>

struct Row { std::wstring name, path; bool dir = false; unsigned long long size = 0; };
struct Listing { std::wstring path, error; std::vector<Row> rows; };   // empty path = drives

Listing* listFolder(const std::wstring& path);   // blocks; caller owns the result

// Lists folders on its own thread, so slow network drives never freeze the window.
class Browser {
public:
    std::function<void(Listing*)> onListing;              // called on the worker; owns the pointer
    std::function<void(std::vector<std::wstring>, bool)> onFiles;  // dropped items, folders expanded
    void start();
    void stop();
    void open(const std::wstring& path);                  // only the newest request matters
    void expand(std::vector<std::wstring> dropped, bool queueOnly);
private:
    void run();
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<std::function<void()>> jobs_;
    std::atomic<int> gen_{0};
    bool quit_ = false;
};

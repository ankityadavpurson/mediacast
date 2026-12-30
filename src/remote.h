#pragma once
#include "engine.h"
#include <map>
#include <set>

// The phone page: a small web server for phones on the same home network.
// Everything except the page itself and signing in needs the PIN.
class RemoteServer {
public:
    explicit RemoteServer(Engine& e) : engine_(e) {}
    ~RemoteServer() { stop(); }
    bool start(bool thisPcOnly);     // makes a PIN the first time
    void stop();
    bool running() const { return listen_ != INVALID_SOCKET; }
    int port() const { return port_; }
    std::string pin();
    void newPin();                   // also signs every phone out
private:
    struct Reply { int status = 200; std::string body = "{}", type = "application/json", cookie; };
    void acceptLoop(SOCKET l);
    void serve(SOCKET s);
    Reply handle(const std::string& method, const std::string& target, const std::string& headers, const std::string& body);
    Reply login(const std::string& pin);
    Reply command(std::map<std::string, std::string> f);
    bool signedIn(const std::string& cookie);

    Engine& engine_;
    SOCKET listen_ = INVALID_SOCKET;
    int port_ = 0;
    std::thread thread_;
    std::mutex m_;                   // guards everything below
    RemoteConfig cfg_;
    std::set<SOCKET> open_;
    int fails_ = 0;
    ULONGLONG lockedUntil_ = 0;
    std::atomic<int> active_{0};
    std::atomic<bool> stopping_{false};
};

bool isHomeAddress(in_addr a);                       // private Wi-Fi ranges and this PC
bool isAddressHost(const std::string& host);         // "192.168.1.6:8180", not a name
bool isLocalPath(const std::wstring& p);             // "X:\..." only
std::map<std::string, std::string> parseForm(const std::string& s);
std::string jsonText(const std::string& s);          // quoted and escaped

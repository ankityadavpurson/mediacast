#pragma once
#include "common.h"

struct Device {
    std::string name, host, location;   // location = description URL
    std::string avtUrl, rcUrl, cmUrl;   // absolute control URLs; cmUrl may be missing
    std::string maker, model, about, id, dlna;   // as the device describes itself
};

struct SoapError : std::runtime_error {
    int upnpCode;   // 0 when the box could not be reached at all
    SoapError(const std::string& m, int c) : std::runtime_error(m), upnpCode(c) {}
};

enum class Service { AVTransport, RenderingControl, ConnectionManager };

std::vector<Device>   discover(int timeoutMs);
std::optional<Device> describe(const std::string& location, int timeoutMs);
std::optional<Device> parseDescription(const std::string& location, const std::string& xml);
std::string soap(const Device& d, Service s, const std::string& action, const std::string& args = "");

std::string didl(const std::string& url, const std::string& mime, const std::string& title, int dur, unsigned long long size);
std::string localIpFor(const std::string& host);   // this PC's address as the box sees it

extern const char* const kDlnaFeatures;

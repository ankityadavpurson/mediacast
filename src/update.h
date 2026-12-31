#pragma once
#include "common.h"

extern const char* const kLatestRelease;   // the page of the newest release; also where Download goes

// The version in an address like .../releases/tag/v1.2.3, or empty when it is anything else.
std::string versionInTag(const std::string& address);
bool isNewer(const std::string& version, const std::string& than);   // false when either is not like 1.2.3
// Asks where kLatestRelease leads. Waits for the network; empty when there is no answer or no release.
std::string latestVersion(const std::string& from = kLatestRelease);

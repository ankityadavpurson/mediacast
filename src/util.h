#pragma once
#include "common.h"

std::string  toUtf8(std::wstring_view s);
std::wstring toWide(std::string_view s);

std::string xmlEscape(std::string_view s);
std::string xmlUnescape(std::string_view s);
// Raw inner text of the next element with this local name (any prefix), from pos.
// Moves pos past it. nullopt when there is none.
std::optional<std::string> xmlNext(std::string_view xml, std::string_view name, size_t& pos);
std::string xmlTag(std::string_view xml, std::string_view name);

int         parseHms(std::string_view t);   // "01:33:03.000" -> seconds, 0 if invalid
std::string toHms(int seconds);             // 01:33:03
std::wstring clockText(int seconds);        // 1:33:03 or 33:03

bool         isUrl(std::wstring_view s);
std::wstring cleanTarget(std::wstring s);   // trims spaces and "Copy as path" quotes
std::wstring fullPath(const std::wstring& path);     // absolute, with backslashes
std::wstring exeDir();
std::wstring fileName(const std::wstring& path);
std::wstring parentDir(const std::wstring& path);   // empty at a drive or share root

const char* mimeFor(const std::wstring& path);      // nullptr when not a media file
std::vector<std::wstring> mediaFilesIn(const std::wstring& dir);  // full paths, Explorer order

void logLine(const std::string& s);         // mediacast.log beside the exe

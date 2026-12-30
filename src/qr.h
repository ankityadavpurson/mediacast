#pragma once
#include <string>
#include <vector>
// QR code for a short text (at most 42 bytes): 29 x 29, true = dark. Empty when too long.
std::vector<std::vector<bool>> qrCode(const std::string& text);

// The one QR size this app needs: version 3, error correction M, byte mode, mask 0.
#include "qr.h"
#include <cstdint>
#include <cstdlib>
#include <algorithm>

static uint8_t mul(uint8_t a, uint8_t b) {   // in GF(256), polynomial 0x11D
    int r = 0;
    for (int i = 7; i >= 0; i--) r = (r << 1) ^ ((r >> 7) * 0x11D) ^ ((b >> i & 1) * a);
    return (uint8_t)r;
}

std::vector<std::vector<bool>> qrCode(const std::string& text) {
    constexpr int N = 29, kData = 44, kEcc = 26;
    if (text.size() > kData - 2) return {};

    // Mode 4 (bytes), length, text, end mark, then the standard padding.
    std::vector<uint8_t> cw{(uint8_t)(0x40 | text.size() >> 4)};
    uint8_t carry = (uint8_t)(text.size() << 4);
    for (unsigned char c : text) { cw.push_back((uint8_t)(carry | c >> 4)); carry = (uint8_t)(c << 4); }
    cw.push_back(carry);
    for (uint8_t pad = 0xEC; cw.size() < kData; pad ^= 0xEC ^ 0x11) cw.push_back(pad);

    // Reed-Solomon error correction.
    std::vector<uint8_t> gen(kEcc), ecc(kEcc);
    gen.back() = 1;
    uint8_t root = 1;
    for (int i = 0; i < kEcc; i++, root = mul(root, 2))
        for (int j = 0; j < kEcc; j++) gen[j] = (uint8_t)(mul(gen[j], root) ^ (j + 1 < kEcc ? gen[j + 1] : 0));
    for (int i = 0; i < kData; i++) {
        uint8_t f = cw[i] ^ ecc[0];
        ecc.erase(ecc.begin());
        ecc.push_back(0);
        for (int j = 0; j < kEcc; j++) ecc[j] ^= mul(gen[j], f);
    }
    cw.insert(cw.end(), ecc.begin(), ecc.end());

    std::vector<std::vector<bool>> m(N, std::vector<bool>(N)), fixed = m;
    auto set = [&](int x, int y, bool dark) { if (x >= 0 && y >= 0 && x < N && y < N) { m[y][x] = dark; fixed[y][x] = true; } };
    for (int i = 0; i < N; i++) { set(6, i, i % 2 == 0); set(i, 6, i % 2 == 0); }
    const int finders[][2] = {{3, 3}, {N - 4, 3}, {3, N - 4}};
    for (auto& f : finders)
        for (int dy = -4; dy <= 4; dy++) for (int dx = -4; dx <= 4; dx++) {
            int d = std::max(std::abs(dx), std::abs(dy));
            set(f[0] + dx, f[1] + dy, d != 2 && d != 4);
        }
    for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) set(22 + dx, 22 + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
    const int format = 0x5412;   // level M, mask 0
    auto bit = [&](int i) { return (format >> i & 1) != 0; };
    for (int i = 0; i < 6; i++) set(8, i, bit(i));
    set(8, 7, bit(6)); set(8, 8, bit(7)); set(7, 8, bit(8));
    for (int i = 9; i < 15; i++) set(14 - i, 8, bit(i));
    for (int i = 0; i < 8; i++) set(N - 1 - i, 8, bit(i));
    for (int i = 8; i < 15; i++) set(8, N - 15 + i, bit(i));
    set(8, N - 8, true);

    // Data runs up and down in two-wide columns from the right.
    size_t n = 0;
    for (int right = N - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        bool up = ((right + 1) & 2) == 0;
        for (int v = 0; v < N; v++) for (int j = 0; j < 2; j++) {
            int x = right - j, y = up ? N - 1 - v : v;
            if (fixed[y][x]) continue;
            bool dark = n < cw.size() * 8 && (cw[n / 8] >> (7 - n % 8) & 1);
            n++;
            m[y][x] = dark != ((x + y) % 2 == 0);
        }
    }
    return m;
}

"""Draws res/app.ico: a play triangle on a blue rounded square. Standard library only."""
import os, struct, zlib
def png(n):
    k, rows = 4, b""
    def ink(x, y):                       # x, y in 0..1
        r = .22; dx = max(r - x, x - 1 + r, 0); dy = max(r - y, y - 1 + r, 0)
        if dx * dx + dy * dy > r * r: return None
        return (255, 255, 255) if .36 <= x <= .74 and abs(y - .5) <= (.74 - x) * .62 else (47, 129, 247)
    for y in range(n):
        rows += b"\0"
        for x in range(n):
            hits = [c for i in range(k) for j in range(k) if (c := ink((x + (i + .5) / k) / n, (y + (j + .5) / k) / n))]
            rows += bytes(sum(c[i] for c in hits) // len(hits) for i in range(3)) + bytes([len(hits) * 255 // (k * k)]) if hits else b"\0\0\0\0"
    ch = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) + ch(b"IDAT", zlib.compress(rows, 9)) + ch(b"IEND", b"")
sizes = (16, 24, 32, 48, 256); imgs = [png(n) for n in sizes]; off = 6 + 16 * len(sizes); head = struct.pack("<HHH", 0, 1, len(sizes))
for n, d in zip(sizes, imgs): head += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), off); off += len(d)
open(os.path.join(os.path.dirname(__file__), "..", "res", "app.ico"), "wb").write(head + b"".join(imgs))

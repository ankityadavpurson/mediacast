"""Draws res/app.ico: a blue cast symbol with a play arrow, on a transparent background. Needs Pillow."""
import math, os, struct
from io import BytesIO
from PIL import Image, ImageChops, ImageDraw, ImageFilter
BLUE = (14, 165, 233)
# canvas, frame centre lines x0 y0 x1 y1, stroke, arc radii (the last one joins the frame), arrow, frame corner radius, arrow tip radius
BIG = (1000, 26, 170, 974, 830, 52, (212, 368, 524), ((306, 252), (884, 500), (306, 748)), 95, 26)
SMALL = {  # drawn on the pixel grid, so that straight edges stay sharp
    16: (16, .5, 2.5, 15.5, 13.5, 1, (4, 7.5), ((6, 4), (14, 8), (6, 12)), 1.5, .35),
    20: (20, 1, 3, 19, 17, 2, (5, 10.5), ((7, 5), (17, 10), (7, 15)), 2.5, .5),
    24: (24, 1, 4, 23, 20, 2, (6, 12), ((8, 6.5), (20.5, 12), (8, 17.5)), 3, .6),
    32: (32, 1, 6, 31, 27, 2, (6, 11.5, 17), ((10, 9), (28, 16.5), (10, 24)), 3.5, .8),
    40: (40, 1.5, 7.5, 38.5, 32.5, 3, (7.5, 14, 20.5), ((12.5, 11.5), (34.5, 20), (12.5, 28.5)), 4.5, 1.1),
    48: (48, 1.5, 8.5, 46.5, 39.5, 3, (9.5, 17, 24.5), ((15, 13), (42, 24), (15, 35)), 5, 1.3),
}
def shape(S, grid):
    c, x0, y0, x1, y1, w, radii, tri, corner, tip = grid
    k, h, last = S / c, w / 2, radii[-1]
    def draw(f):
        m = Image.new("L", (S, S), 0); f(ImageDraw.Draw(m)); return m
    def dot(d, x, y, r, v=255): d.ellipse([(x - r) * k, (y - r) * k, (x + r) * k - 1, (y + r) * k - 1], fill=v)
    def frame(d):
        d.rounded_rectangle([(x0 - h) * k, (y0 - h) * k, (x1 + h) * k - 1, (y1 + h) * k - 1], (corner + h) * k, fill=255)
        d.rounded_rectangle([(x0 + h) * k, (y0 + h) * k, (x1 - h) * k - 1, (y1 - h) * k - 1], (corner - h) * k, fill=0)
    def arrow(d):  # shrunk towards its incentre, then grown back with round tips
        s = [math.dist(tri[(i + 1) % 3], tri[(i + 2) % 3]) for i in range(3)]
        cx, cy = (sum(s[i] * tri[i][j] for i in range(3)) / sum(s) for j in (0, 1))
        (ax, ay), (bx, by), (ex, ey) = tri
        q = 1 - tip * sum(s) / abs((bx - ax) * (ey - ay) - (ex - ax) * (by - ay))
        pts = [(cx + (x - cx) * q, cy + (y - cy) * q) for x, y in tri]
        d.polygon([(x * k, y * k) for x, y in pts], fill=255)
        for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1]):
            l = math.dist((ax, ay), (bx, by)); u, v = (by - ay) / l * tip, (ax - bx) / l * tip
            d.polygon([(x * k, y * k) for x, y in ((ax + u, ay + v), (bx + u, by + v), (bx - u, by - v), (ax - u, ay - v))], fill=255)
            dot(d, ax, ay, tip)
    def outside(d):  # everything beyond the last arc
        d.rectangle([0, 0, S, S], fill=255); dot(d, x0, y1, last, 0)
        d.rectangle([0, (y1 - last) * k, x0 * k, S], fill=0); d.rectangle([0, y1 * k, (x0 + last) * k, S], fill=0)
    m = ImageChops.multiply(ImageChops.lighter(draw(frame), draw(arrow)), draw(outside))
    quarter = draw(lambda d: d.rectangle([x0 * k, 0, S, y1 * k - 1], fill=255))
    for r in radii:
        def ring(d): dot(d, x0, y1, r + h); dot(d, x0, y1, r - h, 0)
        def ends(d): dot(d, x0, y1 - r, h); dot(d, x0 + r, y1, h)
        m = ImageChops.lighter(m, ImageChops.lighter(ImageChops.multiply(draw(ring), quarter), draw(ends)))
    return m
def icon(n):
    if n in SMALL: m = shape(2048 // n * n, SMALL[n]).resize((n, n), Image.BOX)
    else:  # the blur and threshold soften the corners where shapes meet
        S, pad = 2048, 100
        m = Image.new("L", (S + 2 * pad, S + 2 * pad), 0); m.paste(shape(S, BIG), (pad, pad))
        m = m.filter(ImageFilter.GaussianBlur(S * .005)).point(lambda v: 255 * (v > 127))
        m = m.crop((pad, pad, S + pad, S + pad)).resize((n, n), Image.LANCZOS)
    i = Image.new("RGBA", (n, n), BLUE + (0,)); i.putalpha(m); return i
def png(n):
    b = BytesIO(); icon(n).save(b, "PNG", optimize=True); return b.getvalue()
if __name__ == "__main__":
    sizes = (16, 20, 24, 32, 40, 48, 64, 256); imgs = [png(n) for n in sizes]; off = 6 + 16 * len(sizes); head = struct.pack("<HHH", 0, 1, len(sizes))
    for n, d in zip(sizes, imgs): head += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), off); off += len(d)
    open(os.path.join(os.path.dirname(__file__), "..", "res", "app.ico"), "wb").write(head + b"".join(imgs))

// The MediaCast window: drawn with Direct2D, plus one native text box.
#include "browser.h"
#include "qr.h"
#include "remote.h"
#include "util.h"
#include <commctrl.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <cmath>
#include <map>
#include <memory>
using Microsoft::WRL::ComPtr;

namespace {
enum : UINT { WM_ENGINE = WM_APP + 1, WM_TOAST, WM_LISTING, WM_FILES };
enum Id { None, Reconnect, Back, Play, Stop, Forward, Next, SeekBar, Mute, Volume, CastBtn, Up, Refresh,
          FileRow, FileAdd, FileScroll, QueueRow, QueueRemove, QueueClear, AutoNext,
          RemoteBtn, PanelBody, PanelClose, RemoteSwitch, RemoteNewPin };
constexpr UINT_PTR kToastTimer = 1;
constexpr UINT kBg = 0x0d1117, kCard = 0x161b22, kLine = 0x273040, kText = 0xe6edf3, kMuted = 0x8b98a9, kAccent = 0x2f81f7,
               kAccentDark = 0x1f6feb, kOk = 0x2ea043, kBad = 0xda3633, kWarn = 0xd29922, kField = 0x0a0e14, kButton = 0x21262d, kHover = 0x1b2230;
constexpr float kRowH = 34, kQueueRowH = 32;

struct Hot { D2D1_RECT_F r; Id id; int index; };
struct FilesMsg { std::vector<std::wstring> files; bool queueOnly; };

HWND hwnd, edit;
HFONT editFont;
HBRUSH fieldBrush;
float scale = 1;                      // pixels per DIP
ComPtr<ID2D1Factory> d2d;
ComPtr<IDWriteFactory> dw;
ComPtr<ID2D1HwndRenderTarget> rt;
ComPtr<ID2D1SolidColorBrush> brush;
std::map<int, ComPtr<IDWriteTextFormat>> formats;
const wchar_t* iconFont = L"Segoe Fluent Icons";

Engine engine;
Browser browser;
RemoteServer remote(engine);
bool remotePanel = false, testBox = false;
Snapshot S;
Listing L;
bool loading = true;
std::wstring selectAfter;             // folder to highlight after going up
std::vector<Hot> hots;
Hot hover{{}, None, -1}, pressed{{}, None, -1};
int selected = -1;
float fileScroll = 0, queueScroll = 0, dragOffset = 0;
int dragSeek = -1, dragVolume = -1;
std::wstring toast;
D2D1_RECT_F fileArea{}, queueArea{}, seekRect{}, volRect{}, scrollTrack{};
float thumbH = 0;

D2D1_RECT_F rc(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }
bool in(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// ---- drawing helpers ---------------------------------------------------------
ID2D1Brush* color(UINT c, float a = 1) { brush->SetColor(D2D1::ColorF(c, a)); return brush.Get(); }
void fill(D2D1_RECT_F r, UINT c, float radius = 0, float a = 1) {
    if (radius) rt->FillRoundedRectangle({r, radius, radius}, color(c, a)); else rt->FillRectangle(r, color(c, a));
}
void outline(D2D1_RECT_F r, UINT c, float radius) {
    r.left += .5f; r.top += .5f; r.right -= .5f; r.bottom -= .5f;
    rt->DrawRoundedRectangle({r, radius, radius}, color(c), 1);
}
enum Style { Left = 0, Center = 1, Right = 2, Bold = 4, Icon = 8 };
void text(const std::wstring& s, D2D1_RECT_F r, float size, UINT c, int style = Left) {
    if (s.empty() || r.right <= r.left) return;
    auto& f = formats[(int)(size * 2) * 16 + style];
    if (!f) {
        dw->CreateTextFormat(style & Icon ? iconFont : L"Segoe UI", nullptr, style & Bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetTextAlignment(style & Center ? DWRITE_TEXT_ALIGNMENT_CENTER : style & Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
        if (!(style & Icon)) {
            ComPtr<IDWriteInlineObject> dots;
            dw->CreateEllipsisTrimmingSign(f.Get(), &dots);
            DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            f->SetTrimming(&t, dots.Get());
        }
    }
    rt->DrawText(s.c_str(), (UINT32)s.size(), f.Get(), r, color(c), D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}
bool isHover(Id id, int i = 0) { return hover.id == id && hover.index == i; }
void hot(D2D1_RECT_F r, Id id, int i = 0) { hots.push_back({r, id, i}); }
void button(D2D1_RECT_F r, Id id, const std::wstring& s, float size, int style, bool primary = false, UINT fg = kText) {
    bool h = isHover(id), p = h && pressed.id == id;
    fill(r, primary ? (h ? kAccent : kAccentDark) : (h ? 0x2b323b : kButton), 9, p ? .75f : 1);
    outline(r, primary || h ? kAccent : kLine, 9);
    text(s, r, size, fg, style | Center);
    hot(r, id);
}
void smallIcon(D2D1_RECT_F r, Id id, int i, const wchar_t* glyph) {
    if (isHover(id, i)) fill(r, 0x303a48, 6);
    text(glyph, r, 13, isHover(id, i) ? kText : kMuted, Icon | Center);
    hot(r, id, i);
}
std::wstring sizeText(unsigned long long n) {
    wchar_t b[32];
    if (n >= 1ull << 30) swprintf_s(b, L"%.1f GB", n / 1073741824.0);
    else swprintf_s(b, L"%.0f MB", std::max(1.0, n / 1048576.0));
    return b;
}

void toggleSwitch(D2D1_RECT_F r, bool on, bool h);

// ---- layout and painting -----------------------------------------------------
struct Layout { D2D1_RECT_F player, volume, queue, cast, field; };
Layout layout() {
    RECT c;
    GetClientRect(hwnd, &c);
    float W = c.right / scale, H = c.bottom / scale, p = 20, gap = 14, w = (W - 2 * p - gap) / 2, top = 74;
    Layout l;
    l.player = rc(p, top, w, 184);
    l.volume = rc(p, top + 184 + gap, w, 60);
    float q = l.volume.bottom + gap;
    l.queue = rc(p, q, w, H - p - q);
    l.cast = rc(p + w + gap, top, w, H - p - top);
    l.field = rc(l.cast.left + 16, top + 44, w - 32 - 84, 36);
    return l;
}
void placeEdit() {
    auto f = layout().field;
    int h = (int)(20 * scale);
    MoveWindow(edit, (int)((f.left + 10) * scale), (int)((f.top + 18) * scale) - h / 2, (int)((f.right - f.left - 20) * scale), h, TRUE);
}

void paintPlayer(D2D1_RECT_F r) {
    fill(r, kCard, 14); outline(r, kLine, 14);
    float x = r.left + 18, w = r.right - r.left - 36;
    bool active = S.online && !S.title.empty();
    text(active ? S.title : L"Nothing playing", rc(x, r.top + 14, w, 26), 17, kText, Bold);
    std::wstring st = S.casting ? L"Loading\x2026" : !S.online ? (S.searching ? L"Looking for the TV box\x2026" : L"TV box not reachable")
        : S.state == "PLAYING" ? L"Playing" : S.paused() ? L"Paused" : S.state == "TRANSITIONING" ? L"Loading\x2026"
        : S.state == "STOPPED" ? L"Stopped" : L"Idle";
    if (active && !S.ours && (S.playing() || S.paused())) st += L" \x00B7 sent from another app";
    text(st, rc(x, r.top + 40, w, 20), 12.5f, kMuted);

    int pos = dragSeek >= 0 ? dragSeek : S.pos;
    bool canSeek = S.online && S.dur > 0 && (S.playing() || S.paused());
    seekRect = rc(x, r.top + 66, w, 20);
    auto bar = rc(x, r.top + 73, w, 6);
    fill(bar, kField, 3);
    if (S.dur > 0) {
        float f = std::clamp((float)pos / S.dur, 0.f, 1.f);
        if (f > 0) fill(rc(bar.left, bar.top, std::max(6.f, w * f), 6), kAccent, 3);
        if (canSeek && (hover.id == SeekBar || dragSeek >= 0))
            rt->FillEllipse({{bar.left + w * f, bar.top + 3}, 7, 7}, color(kText));
    }
    if (canSeek) hot(seekRect, SeekBar);
    text(clockText(pos), rc(x, r.top + 86, 80, 18), 12, kMuted);
    text(S.dur > 0 ? clockText(S.dur) : S.playing() ? L"live" : L"--:--", rc(x + w - 80, r.top + 86, 80, 18), 12, kMuted, Right);

    float b = 52, g = 10, bx = x + (w - 5 * b - 4 * g) / 2, by = r.top + 114;
    button(rc(bx, by, b, b), Back, L"-15", 14, Bold);
    button(rc(bx + (b + g), by, b, b), Play, S.playing() ? L"\xE769" : L"\xE768", 19, Icon, true);
    button(rc(bx + 2 * (b + g), by, b, b), Stop, L"\xE71A", 17, Icon);
    button(rc(bx + 3 * (b + g), by, b, b), Forward, L"+15", 14, Bold);
    button(rc(bx + 4 * (b + g), by, b, b), Next, L"\xE893", 17, Icon);
}

void paintVolume(D2D1_RECT_F r) {
    fill(r, kCard, 14); outline(r, kLine, 14);
    auto m = rc(r.left + 14, r.top + 12, 44, 36);
    button(m, Mute, S.mute ? L"\xE74F" : L"\xE767", 16, Icon, false, S.mute ? kWarn : kText);
    int v = dragVolume >= 0 ? dragVolume : std::max(0, S.volume);
    volRect = rc(m.right + 16, r.top + 18, r.right - m.right - 16 - 60, 24);
    float w = volRect.right - volRect.left, y = r.top + 27;
    fill(rc(volRect.left, y, w, 6), kField, 3);
    if (v) fill(rc(volRect.left, y, std::max(6.f, w * v / 100), 6), S.mute ? kMuted : kAccent, 3);
    rt->FillEllipse({{volRect.left + w * v / 100, y + 3}, 7, 7}, color(hover.id == Volume || dragVolume >= 0 ? kText : 0xc4ced9));
    text(S.volume < 0 ? L"--" : std::to_wstring(v), rc(r.right - 54, r.top + 18, 36, 24), 13, kMuted, Right);
    if (S.online) hot({volRect.left - 8, volRect.top, volRect.right + 8, volRect.bottom}, Volume);
}

void paintQueue(D2D1_RECT_F r) {
    fill(r, kCard, 14); outline(r, kLine, 14);
    float x = r.left + 18, right = r.right - 18;
    text(L"Up next", rc(x, r.top + 10, 120, 24), 13, kText, Bold);
    if (!S.queue.empty()) {
        auto c = rc(right - 50, r.top + 10, 50, 24);
        text(L"Clear", c, 12.5f, isHover(QueueClear) ? kText : kMuted, Right);
        hot(c, QueueClear);
    }
    // Footer switch
    auto sw = rc(right - 38, r.bottom - 34, 38, 20);
    text(L"Then play the next file in the folder", rc(x, r.bottom - 34, right - x - 48, 20), 12.5f, kMuted);
    toggleSwitch(sw, S.autoNext, isHover(AutoNext));
    hot({x, r.bottom - 38, right, r.bottom - 10}, AutoNext);

    queueArea = {r.left + 8, r.top + 38, r.right - 8, r.bottom - 42};
    float h = queueArea.bottom - queueArea.top;
    queueScroll = std::clamp(queueScroll, 0.f, std::max(0.f, S.queue.size() * kQueueRowH - h));
    if (S.queue.empty()) {
        text(L"Queue is empty. Use + on a file to add it.", queueArea, 12.5f, kMuted, Center);
        return;
    }
    rt->PushAxisAlignedClip(queueArea, D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = (int)(queueScroll / kQueueRowH); i < (int)S.queue.size(); i++) {
        float y = queueArea.top + i * kQueueRowH - queueScroll;
        if (y >= queueArea.bottom) break;
        auto row = rc(queueArea.left, y, queueArea.right - queueArea.left, kQueueRowH);
        auto del = rc(row.right - 32, y + 3, 26, 26);
        if (isHover(QueueRow, i) || isHover(QueueRemove, i)) fill(row, kHover, 6);
        text(std::to_wstring(i + 1), rc(row.left + 4, y, 24, kQueueRowH), 12, kMuted, Center);
        text(S.queue[i].title, {row.left + 34, y, del.left - 6, y + kQueueRowH}, 13, kText);
        hot({row.left, std::max(y, queueArea.top), del.left, std::min(y + kQueueRowH, queueArea.bottom)}, QueueRow, i);
        if (y + 16 > queueArea.top && y + 16 < queueArea.bottom) smallIcon(del, QueueRemove, i, L"\xE711");
    }
    rt->PopAxisAlignedClip();
}

void paintCast(D2D1_RECT_F r, D2D1_RECT_F field) {
    fill(r, kCard, 14); outline(r, kLine, 14);
    float x = r.left + 16, right = r.right - 16;
    text(L"Cast a file or link", rc(x, r.top + 10, 300, 24), 13, kText, Bold);
    fill(field, kField, 9);
    outline(field, GetFocus() == edit ? kAccent : kLine, 9);
    button(rc(field.right + 8, field.top, right - field.right - 8, 36), CastBtn, L"Cast", 14, Bold, true);

    float y = field.bottom + 12;
    auto up = rc(x, y, 30, 28);
    if (!L.path.empty()) smallIcon(up, Up, 0, L"\xE74A"); else text(L"\xE7F4", up, 14, kMuted, Icon | Center);
    text(L.path.empty() ? L"This PC" : L.path, {x + 36, y, right - 36, y + 28}, 12.5f, kMuted);
    smallIcon(rc(right - 30, y, 30, 28), Refresh, 0, L"\xE72C");
    rt->DrawLine({r.left + 1, y + 34}, {r.right - 1, y + 34}, color(kLine));

    fileArea = {r.left + 8, y + 40, r.right - 8, r.bottom - 34};
    text(L"Double-click to cast, or drop files here", {x, r.bottom - 32, right, r.bottom - 6}, 12, kMuted, Center);
    if (fileArea.bottom <= fileArea.top) return;
    float h = fileArea.bottom - fileArea.top, total = L.rows.size() * kRowH;
    fileScroll = std::clamp(fileScroll, 0.f, std::max(0.f, total - h));
    if (loading || L.rows.empty()) {
        text(loading ? L"Opening\x2026" : !L.error.empty() ? L.error : L"No media files or folders here", fileArea, 13, L.error.empty() || loading ? kMuted : kWarn, Center);
        return;
    }
    bool bar = total > h;
    rt->PushAxisAlignedClip(fileArea, D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = (int)(fileScroll / kRowH); i < (int)L.rows.size(); i++) {
        float ry = fileArea.top + i * kRowH - fileScroll;
        if (ry >= fileArea.bottom) break;
        auto& f = L.rows[i];
        auto row = rc(fileArea.left, ry, fileArea.right - fileArea.left - (bar ? 12 : 0), kRowH);
        bool h2 = isHover(FileRow, i) || isHover(FileAdd, i);
        if (i == selected) fill(row, kAccentDark, 7, .35f); else if (h2) fill(row, kHover, 7);
        bool audio = !f.dir && std::string(mimeFor(f.name)).rfind("audio", 0) == 0, image = !f.dir && std::string(mimeFor(f.name)).rfind("image", 0) == 0;
        text(f.dir ? (L.path.empty() ? L"\xEDA2" : L"\xE8B7") : audio ? L"\xE8D6" : image ? L"\xEB9F" : L"\xE714",
             rc(row.left + 6, ry, 26, kRowH), 15, f.dir ? 0xe3b341 : 0x9fd0ff, Icon | Center);
        float end = row.right - 8;
        hot({row.left, std::max(ry, fileArea.top), row.right, std::min(ry + kRowH, fileArea.bottom)}, FileRow, i);
        if (!f.dir) {
            if (ry + 17 > fileArea.top && ry + 17 < fileArea.bottom) smallIcon(rc(end - 26, ry + 4, 26, 26), FileAdd, i, L"\xE710");
            text(sizeText(f.size), rc(end - 96, ry, 64, kRowH), 11.5f, kMuted, Right);
            end -= 102;
        }
        text(f.name, {row.left + 38, ry, end, ry + kRowH}, 13, kText);
    }
    rt->PopAxisAlignedClip();
    if (bar) {
        thumbH = std::max(28.f, h * h / total);
        scrollTrack = rc(fileArea.right - 9, fileArea.top, 9, h);
        float ty = fileArea.top + (h - thumbH) * fileScroll / (total - h);
        bool on = hover.id == FileScroll || pressed.id == FileScroll;
        fill(rc(fileArea.right - 7, ty, 6, thumbH), on ? kMuted : 0x3a4556, 3);
        hot(scrollTrack, FileScroll);
    }
}

void toggleSwitch(D2D1_RECT_F r, bool on, bool h) {
    fill(r, on ? kAccentDark : kButton, 10);
    outline(r, on || h ? kAccent : kLine, 10);
    rt->FillEllipse({{on ? r.right - 10 : r.left + 10, r.top + 10}, 6, 6}, color(kText));
}
void paintRemotePanel(float W, float H) {
    fill(rc(0, 0, W, H), 0x000000, 0, .6f);
    hots.clear();                       // nothing behind the panel reacts
    hot(rc(0, 0, W, H), PanelClose);
    bool on = remote.running();
    float pw = on ? 580.f : 400.f;
    auto r = rc((W - pw) / 2, 84, pw, on ? 330.f : 150.f);
    fill(r, kCard, 14); outline(r, 0x465367, 14);
    hot(r, PanelBody);
    float x = r.left + 22;
    text(L"Phone remote", rc(x, r.top + 16, 200, 28), 17, kText, Bold);
    smallIcon(rc(r.right - 44, r.top + 16, 28, 28), PanelClose, 1, L"\xE711");
    text(L"Control MediaCast from a phone on this Wi-Fi", rc(x, r.top + 56, 306, 20), 13, kMuted);
    toggleSwitch(rc(r.right - 60, r.top + 56, 38, 20), on, isHover(RemoteSwitch));
    hot({x, r.top + 50, r.right - 16, r.top + 82}, RemoteSwitch);
    if (!on) {
        text(L"Off. Phones can't connect.", rc(x, r.top + 98, 356, 20), 13, kMuted);
        return;
    }
    std::string pin = remote.pin(), ip = localIpFor(S.host.empty() ? "192.168.1.1" : toUtf8(S.host));
    std::string url = "http://" + ip + ":" + std::to_string(remote.port());

    // The PIN follows a #, which browsers keep to themselves, so it is never sent in an address.
    auto code = qrCode(url + "/#" + pin);
    float cell = std::floor(5 * scale) / scale, side = cell * (code.size() + 8);   // whole pixels, with the white margin scanners need
    float qx = std::round((x + 91 - side / 2) * scale) / scale, qy = std::round((r.top + 96) * scale) / scale;
    fill(rc(qx, qy, side, side), 0xffffff, 8);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t cy = 0; cy < code.size(); cy++) for (size_t cx = 0; cx < code.size(); cx++)
        if (code[cy][cx]) fill(rc(qx + (cx + 4) * cell, qy + (cy + 4) * cell, cell, cell), 0x000000);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    text(L"Scan with the phone's camera", rc(x - 10, r.top + 290, 202, 20), 13, kText, Center);

    float tx = x + 214, tw = r.right - 22 - tx;
    text(L"Or open this address", rc(tx, r.top + 98, tw, 20), 13, kMuted);
    text(toWide(url), rc(tx, r.top + 120, tw, 32), 20, kText, Bold);
    text(L"and enter this PIN", rc(tx, r.top + 164, tw, 20), 13, kMuted);
    text(toWide(pin.substr(0, 3) + " " + pin.substr(3)), rc(tx, r.top + 184, tw, 44), 32, kText, Bold);
    button(rc(tx, r.top + 246, 110, 34), RemoteNewPin, L"New PIN", 13, 0);
    text(L"Signs out every phone", rc(tx + 122, r.top + 246, tw - 122, 34), 12.5f, kMuted);
}

void paint() {
    PAINTSTRUCT ps;
    BeginPaint(hwnd, &ps);
    if (!rt) {
        RECT c;
        GetClientRect(hwnd, &c);
        float dpi = 96 * scale;
        d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi),
                                    D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(c.right, c.bottom)), &rt);
        if (rt) rt->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
    }
    if (rt && brush) {
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(kBg));
        hots.clear();
        auto l = layout();
        float W = rt->GetSize().width, H = rt->GetSize().height;
        rt->FillEllipse({{29, 30}, 5, 5}, color(S.online ? kOk : S.searching ? kWarn : kBad));
        text(L"MediaCast", rc(44, 14, 300, 32), 22, kText, Bold);
        text(S.device + (S.online ? L" \x00B7 " + S.host : S.searching ? L" \x00B7 searching\x2026" : L" \x00B7 not reachable"), rc(20, 44, W - 40, 20), 12.5f, kMuted);
        if (!S.online && !S.searching) button(rc(W - 270, 20, 110, 32), Reconnect, L"Reconnect", 13, 0);
        button(rc(W - 150, 20, 130, 32), RemoteBtn, L"Phone remote", 13, 0);
        if (remote.running()) rt->FillEllipse({{W - 138, 36}, 3.5f, 3.5f}, color(kOk));
        paintPlayer(l.player);
        paintVolume(l.volume);
        paintQueue(l.queue);
        paintCast(l.cast, l.field);
        if (remotePanel) paintRemotePanel(W, H);
        if (!toast.empty()) {
            float w = std::min(W - 40, 40 + toast.size() * 7.4f);
            auto t = rc((W - w) / 2, H - 62, w, 38);
            fill(t, 0x2b323b, 10); outline(t, 0x465367, 10);
            text(toast, {t.left + 12, t.top, t.right - 12, t.bottom}, 13, kText, Center);
        }
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) { brush.Reset(); rt.Reset(); InvalidateRect(hwnd, nullptr, FALSE); }
    }
    EndPaint(hwnd, &ps);
}
void redraw() { InvalidateRect(hwnd, nullptr, FALSE); }

// ---- actions -----------------------------------------------------------------
void showToast(const std::wstring& s) { toast = s; SetTimer(hwnd, kToastTimer, 3500, nullptr); redraw(); }
void openDir(const std::wstring& p) { loading = true; browser.open(p); redraw(); }
void goUp() { if (!L.path.empty()) { selectAfter = L.path; openDir(parentDir(L.path)); } }
void castFile(const std::wstring& p) { S.casting = true; engine.cast(Item::from(p)); redraw(); }
void activate(int i) {
    if (loading || i < 0 || i >= (int)L.rows.size()) return;
    if (L.rows[i].dir) openDir(L.rows[i].path); else castFile(L.rows[i].path);
}
void castField() {
    std::wstring s(GetWindowTextLengthW(edit) + 1, 0);
    s.resize(GetWindowTextW(edit, s.data(), (int)s.size()));
    s = cleanTarget(s);
    if (s.empty()) return showToast(L"Paste a file path or link first");
    browser.expand({s}, false);   // a folder path plays the whole folder
    SetFocus(hwnd);
}
void select(int i) {
    if (loading || L.rows.empty()) return;
    selected = std::clamp(i, 0, (int)L.rows.size() - 1);
    float h = fileArea.bottom - fileArea.top, y = selected * kRowH;
    fileScroll = std::clamp(fileScroll, y + kRowH - h, y);
    redraw();
}
int seekAt(float x) { return (int)(std::clamp((x - seekRect.left) / (seekRect.right - seekRect.left), 0.f, 1.f) * S.dur); }
int volumeAt(float x) { return (int)(std::clamp((x - volRect.left) / (volRect.right - volRect.left), 0.f, 1.f) * 100 + .5f); }
void setVolume(int v) { S.volume = std::clamp(v, 0, 100); engine.setVolume(S.volume); redraw(); }

void showRemotePanel(bool on) {
    remotePanel = on;
    ShowWindow(edit, on ? SW_HIDE : SW_SHOW);   // the native box would show through
    SetFocus(hwnd);
    redraw();
}
void toggleRemote() {
    if (!remote.running()) {
        if (!remote.start(testBox)) showToast(L"Could not start the phone remote");
    } else {
        remote.stop();
        auto c = engine.remote();
        c.on = false;
        engine.setRemote(c);
    }
    redraw();
}

Hot hitTest(float x, float y) {
    for (auto i = hots.rbegin(); i != hots.rend(); ++i) if (in(i->r, x, y)) return *i;
    return {{}, None, -1};
}
void click(const Hot& h) {
    switch (h.id) {
        case RemoteBtn: showRemotePanel(true); break;
        case PanelClose: showRemotePanel(false); break;
        case RemoteSwitch: toggleRemote(); break;
        case RemoteNewPin: remote.newPin(); showToast(L"New PIN set"); break;
        case Reconnect: engine.reconnect(); break;
        case Back: engine.seekBy(-15); break;
        case Forward: engine.seekBy(15); break;
        case Play: engine.playPause(); break;
        case Stop: engine.stopPlayback(); break;
        case Next: engine.next(); break;
        case Mute: engine.setMute(!S.mute); break;
        case CastBtn: castField(); break;
        case Up: goUp(); break;
        case Refresh: openDir(L.path); break;
        case FileRow: select(h.index); if (h.index < (int)L.rows.size() && L.rows[h.index].dir) activate(h.index); break;
        case FileAdd: if (h.index < (int)L.rows.size()) { engine.enqueue({Item::from(L.rows[h.index].path)}); showToast(L"Added to queue"); } break;
        case QueueRemove: engine.removeQueued(h.index); break;
        case QueueClear: engine.clearQueue(); break;
        case AutoNext: engine.setAutoNext(!S.autoNext); break;
        default: break;
    }
}
void drag(float x, float y) {
    if (pressed.id == SeekBar) dragSeek = seekAt(x);
    else if (pressed.id == Volume) { int v = volumeAt(x); if (v != dragVolume) { dragVolume = v; engine.setVolume(v); } }
    else if (pressed.id == FileScroll) {
        float h = scrollTrack.bottom - scrollTrack.top, total = L.rows.size() * kRowH;
        fileScroll = (y - dragOffset - scrollTrack.top) / (h - thumbH) * (total - h);
    } else return;
    redraw();
}
void key(WPARAM k) {
    if (remotePanel) { if (k == VK_ESCAPE) showRemotePanel(false); return; }
    int page = std::max(1, (int)((fileArea.bottom - fileArea.top) / kRowH) - 1);
    if (GetKeyState(VK_CONTROL) < 0) {
        if (k == 'V') { SetFocus(edit); SendMessageW(edit, EM_SETSEL, 0, -1); SendMessageW(edit, WM_PASTE, 0, 0); }
        return;
    }
    switch (k) {
        case VK_SPACE: engine.playPause(); break;
        case VK_LEFT: engine.seekBy(-15); break;
        case VK_RIGHT: engine.seekBy(15); break;
        case VK_HOME: engine.seekTo(0); break;
        case VK_UP: select(selected - 1); break;
        case VK_DOWN: select(selected + 1); break;
        case VK_PRIOR: select(selected - page); break;
        case VK_NEXT: select(selected + page); break;
        case VK_RETURN: activate(selected); break;
        case VK_BACK: goUp(); break;
        case VK_TAB: SetFocus(edit); break;
        case VK_F5: openDir(L.path); break;
        case 'M': engine.setMute(!S.mute); break;
        case 'N': engine.next(); break;
        case VK_OEM_PLUS: case VK_ADD: if (S.volume >= 0) setVolume(S.volume + 2); break;
        case VK_OEM_MINUS: case VK_SUBTRACT: if (S.volume >= 0) setVolume(S.volume - 2); break;
    }
}
void makeEditFont() {
    if (editFont) DeleteObject(editFont);
    editFont = CreateFontW(-(int)(14 * scale), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SendMessageW(edit, WM_SETFONT, (WPARAM)editFont, TRUE);
}
LRESULT CALLBACK editProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_KEYDOWN && w == VK_RETURN) { castField(); return 0; }
    if (m == WM_KEYDOWN && (w == VK_ESCAPE || w == VK_TAB)) { SetFocus(hwnd); return 0; }
    if (m == WM_CHAR && (w == '\r' || w == 27 || w == '\t')) return 0;   // no beep
    if (m == WM_SETFOCUS || m == WM_KILLFOCUS) redraw();
    return DefSubclassProc(h, m, w, l);
}

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    float x = GET_X_LPARAM(l) / scale, y = GET_Y_LPARAM(l) / scale;
    switch (m) {
    case WM_PAINT: paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (rt) rt->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
        if (edit && w != SIZE_MINIMIZED) placeEdit();
        redraw();
        return 0;
    case WM_DPICHANGED: {
        scale = LOWORD(w) / 96.f;
        if (rt) rt->SetDpi(96 * scale, 96 * scale);
        makeEditFont();
        auto* r = (RECT*)l;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        placeEdit();
        return 0;
    }
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)l)->ptMinTrackSize = {(LONG)(780 * scale), (LONG)(560 * scale)};
        return 0;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)w, RGB(0xe6, 0xed, 0xf3));
        SetBkColor((HDC)w, RGB(0x0a, 0x0e, 0x14));
        return (LRESULT)fieldBrush;
    case WM_MOUSEMOVE: {
        if (pressed.id) drag(x, y);
        Hot n = hitTest(x, y);
        if (n.id != hover.id || n.index != hover.index) { hover = n; redraw(); }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: hover = {{}, None, -1}; redraw(); return 0;
    case WM_LBUTTONDOWN:
        SetFocus(h);
        pressed = hitTest(x, y);
        if (pressed.id) SetCapture(h);
        if (pressed.id == FileScroll) {
            float vh = scrollTrack.bottom - scrollTrack.top, total = L.rows.size() * kRowH;
            float ty = scrollTrack.top + (vh - thumbH) * fileScroll / (total - vh);
            dragOffset = y >= ty && y < ty + thumbH ? y - ty : thumbH / 2;
        }
        drag(x, y);
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        Hot p = pressed, n = hitTest(x, y);
        if (dragSeek >= 0) { S.pos = dragSeek; engine.seekTo(dragSeek); }
        if (dragVolume >= 0) S.volume = dragVolume;
        ReleaseCapture();   // WM_CAPTURECHANGED then clears the drag state
        if (p.id && p.id == n.id && p.index == n.index) click(p);
        redraw();
        return 0;
    }
    case WM_CAPTURECHANGED: pressed = {{}, None, -1}; dragSeek = dragVolume = -1; redraw(); return 0;
    case WM_LBUTTONDBLCLK: {
        Hot n = hitTest(x, y);
        if (n.id == FileRow && n.index < (int)L.rows.size()) {
            // The first click of a pair on a folder has already opened it.
            if (!L.rows[n.index].dir && n.index == selected) activate(n.index);
        } else if (n.id == QueueRow) engine.playQueued(n.index);
        else return wndProc(h, WM_LBUTTONDOWN, w, l);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &p);
        float px = p.x / scale, py = p.y / scale, d = -GET_WHEEL_DELTA_WPARAM(w) / 120.f * 3;
        if (remotePanel) return 0;
        if (in(fileArea, px, py)) fileScroll += d * kRowH;
        else if (in(queueArea, px, py)) queueScroll += d * kQueueRowH;
        else if (hover.id == Volume && S.volume >= 0) setVolume(S.volume - (int)(d / 3 * 2));
        redraw();
        return 0;
    }
    case WM_KEYDOWN: key(w); return 0;
    case WM_DROPFILES: {
        HDROP d = (HDROP)w;
        std::vector<std::wstring> v;
        for (UINT i = 0, n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0); i < n; i++) {
            std::wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0);
            s.resize(DragQueryFileW(d, i, s.data(), (UINT)s.size()));
            v.push_back(s);
        }
        POINT p;
        DragQueryPoint(d, &p);
        DragFinish(d);
        browser.expand(v, in(layout().queue, p.x / scale, p.y / scale));   // dropped on "Up next" = queue
        return 0;
    }
    case WM_FILES: {
        std::unique_ptr<FilesMsg> f((FilesMsg*)l);
        std::vector<Item> items;
        for (auto& p : f->files) if (f->files.size() == 1 || isUrl(p) || mimeFor(p)) items.push_back(Item::from(p));
        if (items.empty()) showToast(L"No media files there");
        else if (f->queueOnly) { showToast(L"Added to queue"); engine.enqueue(items); }
        else { S.casting = true; engine.castAll(items); redraw(); }
        return 0;
    }
    case WM_ENGINE: S = engine.snapshot(); redraw(); return 0;
    case WM_TOAST: { std::unique_ptr<std::wstring> s((std::wstring*)l); showToast(*s); return 0; }
    case WM_LISTING: {
        std::unique_ptr<Listing> n((Listing*)l);
        L = std::move(*n);
        loading = false;
        selected = -1;
        fileScroll = 0;
        if (L.error.empty()) engine.setLastDir(L.path);
        for (int i = 0; i < (int)L.rows.size(); i++) if (L.rows[i].path == selectAfter) select(i);
        selectAfter.clear();
        redraw();
        return 0;
    }
    case WM_TIMER: if (w == kToastTimer) { KillTimer(h, kToastTimer); toast.clear(); redraw(); } return 0;
    case WM_CLOSE:
        if (S.online && S.servingFile && (S.playing() || S.paused()) &&
            MessageBoxW(h, L"The TV is playing a file from this PC. Closing MediaCast will stop it.\n\nYour place will be remembered.", L"Close MediaCast?",
                        MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return 0;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: {
        WINDOWPLACEMENT p{sizeof p};
        GetWindowPlacement(h, &p);
        auto& r = p.rcNormalPosition;
        engine.setWindowRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
        PostQuitMessage(0);
        return 0;
    }
    case WM_ENDSESSION: if (w) { remote.stop(); engine.stop(); } return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    // MediaCast.exe --box <description url>  uses that box instead of searching (for testing).
    std::string box;
    int argc;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 3 && !wcscmp(argv[1], L"--box")) box = toUtf8(argv[2]);
    LocalFree(argv);
    testBox = !box.empty();   // may run beside the real app, and stays off the network
    CreateMutexW(nullptr, FALSE, L"MediaCastNative");
    if (!testBox && GetLastError() == ERROR_ALREADY_EXISTS) {   // launched twice: show the open window
        if (HWND w = FindWindowW(L"MediaCastWindow", L"MediaCast")) { if (IsIconic(w)) ShowWindow(w, SW_RESTORE); SetForegroundWindow(w); }
        return 0;
    }
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dw.GetAddressOf());
    if (!d2d || !dw) return 1;
    {
        ComPtr<IDWriteFontCollection> fonts;
        UINT32 i;
        BOOL found = FALSE;
        if (SUCCEEDED(dw->GetSystemFontCollection(&fonts))) fonts->FindFamilyName(iconFont, &i, &found);
        if (!found) iconFont = L"Segoe MDL2 Assets";
    }


    engine.onChange = [] { PostMessageW(hwnd, WM_ENGINE, 0, 0); };
    engine.onMessage = [](const std::wstring& s) { PostMessageW(hwnd, WM_TOAST, 0, (LPARAM) new std::wstring(s)); };
    browser.onListing = [](Listing* n) { PostMessageW(hwnd, WM_LISTING, 0, (LPARAM)n); };
    browser.onFiles = [](std::vector<std::wstring> v, bool q) { PostMessageW(hwnd, WM_FILES, 0, (LPARAM) new FilesMsg{std::move(v), q}); };

    fieldBrush = CreateSolidBrush(RGB(0x0a, 0x0e, 0x14));
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MediaCastWindow";
    RegisterClassExW(&wc);
    hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, testBox ? L"MediaCast (test)" : L"MediaCast", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                           CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    scale = GetDpiForWindow(hwnd) / 96.f;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, nullptr, inst, nullptr);
    SendMessageW(edit, EM_LIMITTEXT, 32767, 0);
    SendMessageW(edit, EM_SETCUEBANNER, TRUE, (LPARAM)L"File path or https:// link");
    SetWindowSubclass(edit, editProc, 1, 0);
    makeEditFont();

    engine.start(exeDir() + L"\\mediacast.ini", box);
    S = engine.snapshot();
    int x, y, w, h;
    engine.windowRect(x, y, w, h);
    RECT want{x, y, x + w, y + h};
    if (w > 0 && h > 0 && MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER);
    else SetWindowPos(hwnd, nullptr, 0, 0, (int)(1000 * scale), (int)(680 * scale), SWP_NOZORDER | SWP_NOMOVE);
    placeEdit();
    ShowWindow(hwnd, show);
    SetFocus(hwnd);
    if (engine.remote().on && !remote.start(testBox)) showToast(L"Could not start the phone remote");
    browser.start();
    browser.open(engine.lastDir());

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    remote.stop();
    engine.stop();
    browser.stop();
    logLine("closed");
    ExitProcess(0);   // skip teardown while a stuck drive may still hold a thread
}

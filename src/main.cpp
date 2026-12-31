// The MediaCast window: drawn with Direct2D, plus one native text box.
// Also its icon beside the clock, with the mini player that opens from it.
#include "browser.h"
#include "qr.h"
#include "remote.h"
#include "update.h"
#include "util.h"
#include "version.h"
#include <commctrl.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite_1.h>
#include <shellapi.h>
#include <shobjidl_core.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <cmath>
#include <map>
#include <memory>
using Microsoft::WRL::ComPtr;

namespace {
enum : UINT { WM_ENGINE = WM_APP + 1, WM_TOAST, WM_LISTING, WM_FILES, WM_TRAY, WM_SHOWME, WM_UPDATE };
enum Command { CmdOpen = 101, CmdExit, CmdBack, CmdPlay, CmdForward };   // tray menu and taskbar preview buttons
enum Id { None, Reconnect, Back, Play, Stop, Forward, Next, SeekBar, TimeBtn, Mute, Volume, VolumeDown, VolumeUp, CastBtn, Up, Refresh,
          FileRow, FileAdd, FileScroll, QueueRow, QueueRemove, QueueClear, AutoNext,
          ThemeBtn, RemoteBtn, PanelBody, PanelClose, RemoteSwitch, RemoteNewPin, CopyUrl, CopyPin,
          InfoBtn, NerdSwitch, DetailRow, PickerBtn, TvRow, TvForget, TvSearch, OpenApp, UpdateGet, UpdateSkip };
constexpr UINT_PTR kToastTimer = 1, kHoldTimer = 2, kBusyTimer = 3, kSplashTimer = 4, kUpdateTimer = 5;

// Colours from Xedonium's styles.css (its --color-app-* and --color-status-* tokens).
struct Theme { UINT bg, card, line, text, muted, soft, strong, hover, success, warning, danger, dangerText, warnText, successSolid, warnSolid, dangerSolid; };
constexpr Theme kLight{0xefeff0, 0xffffff, 0xb5b5b5, 0x151515, 0x626262, 0x3a3a3a, 0x222222, 0x151515, 0x10b981, 0xf59e0b, 0xef4444, 0xb91c1c, 0x92400e, 0x047857, 0xfbbf24, 0xb91c1c};
constexpr Theme kDark{0x252529, 0x1f1f1f, 0x5e5e5e, 0xffffff, 0xa3a3a3, 0xd8d8d8, 0xe8e8e8, 0xffffff, 0x10b981, 0xf59e0b, 0xef4444, 0xf87171, 0xfbbf24, 0x047857, 0xfbbf24, 0xb91c1c};
Theme T = kDark;
bool dark = true;
constexpr float kLogo = 20, kSplashLogo = 128;   // the app icon in the title bar, and while starting
constexpr float kTitle = 36;            // our own title bar; everything below it is laid out from 0
constexpr float kPlayerH = 264, kMiniW = 400;
// One scale for the whole window, so nothing is sized by eye.
constexpr float kPad = 20;              // window edge, and inside every card
constexpr float kGap = 16;              // between cards and between groups
constexpr float kCtl = 40;              // every button and the text box; icon buttons are square
constexpr float kIcon = 32;             // icon buttons inside a row, whose glyph lines up with kPad
constexpr float kHead = 48;             // card headers, footers and toolbars
constexpr float kRowH = 40, kQueueRowH = 40;
constexpr float kBarH = 64;             // app bar
constexpr float kBannerH = 48;          // under the app bar, when there is a new version
constexpr float kTextX = 48;            // text after a leading icon or number
constexpr float kIconInset = 12;        // from a card's edge to a kIcon button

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
enum class Panel { None, Remote, Tv, Picker } panel = Panel::None;
bool testBox = false, showNerd = false;
std::string updateFrom = kLatestRelease, update;   // where to ask, and the newer version there is, if any
Snapshot S;                           // the TV in view
std::vector<TvInfo> TVs;              // all of them
int pickerRow = 0;                    // chosen with the arrow keys
Listing L;
bool loading = true;
std::wstring selectAfter;             // folder to highlight after going up
std::vector<Hot> hots;
Hot hover{{}, None, -1}, pressed{{}, None, -1};
int selected = -1;
float fileScroll = 0, queueScroll = 0, dragOffset = 0;
int dragSeek = -1, dragVolume = -1;
std::wstring toast;
Tone toastTone = Tone::Info;
bool showRemaining = false;           // right-hand time: what is left, or the full length
D2D1_RECT_F fileArea{}, queueArea{}, seekRect{}, volRect{}, scrollTrack{};
float thumbH = 0;
WPARAM capHover = 0, capPressed = 0;   // HTMINBUTTON, HTMAXBUTTON or HTCLOSE
bool windowActive = true;

// The mini player is a second window drawn by the same code: swapMini() puts its state in
// place of the main window's, only while it is being painted.
struct MiniState {
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    std::vector<Hot> hots;
    Hot hover{{}, None, -1}, pressed{{}, None, -1};
    float scale = 1;
    D2D1_RECT_F seek{}, vol{};
} mini;
HWND miniWnd;
bool miniPicking = false;              // it lists the TVs instead of the controls
void swapMini() {
    std::swap(rt, mini.rt); std::swap(brush, mini.brush); std::swap(hots, mini.hots); std::swap(hover, mini.hover);
    std::swap(pressed, mini.pressed); std::swap(scale, mini.scale); std::swap(seekRect, mini.seek); std::swap(volRect, mini.vol);
}

D2D1_RECT_F rc(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }
bool in(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// ---- drawing helpers ---------------------------------------------------------
ID2D1Brush* color(UINT c, float a = 1) { brush->SetColor(D2D1::ColorF(c, a)); return brush.Get(); }
void fill(D2D1_RECT_F r, UINT c, float a = 1) { rt->FillRectangle(r, color(c, a)); }
void outline(D2D1_RECT_F r, UINT c) { rt->DrawRectangle({r.left + .5f, r.top + .5f, r.right - .5f, r.bottom - .5f}, color(c), 1); }
enum Style { Left = 0, Center = 1, Right = 2, Bold = 4, Icon = 8, Label = 16, Wrap = 32 };
void text(const std::wstring& s, D2D1_RECT_F r, float size, UINT c, int style = Left) {
    if (s.empty() || r.right <= r.left) return;
    auto& f = formats[(int)(size * 2) * 64 + style];
    if (!f) {
        dw->CreateTextFormat(style & Icon ? iconFont : L"Segoe UI", nullptr, style & Bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        f->SetWordWrapping(style & Wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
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
// Xedonium's "text-xs font-semibold uppercase tracking-widest"
void label(std::wstring s, D2D1_RECT_F r, float size, UINT c, int style = Left) {
    CharUpperBuffW(s.data(), (DWORD)s.size());
    text(L" ", r, size, c, style | Bold);       // makes the format if it is new
    ComPtr<IDWriteTextLayout> l;
    ComPtr<IDWriteTextLayout1> l1;
    dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), formats[(int)(size * 2) * 64 + (style | Bold)].Get(), r.right - r.left, r.bottom - r.top, &l);
    if (!l) return;
    if (SUCCEEDED(l.As(&l1))) l1->SetCharacterSpacing(0, size * .1f, 0, {0, (UINT32)s.size()});
    rt->DrawTextLayout({r.left + (style & Center ? size * .05f : 0), r.top}, l.Get(), color(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
float textWidth(const std::wstring& s, float size, int style) {
    text(L" ", {0, 0, 1, 1}, size, 0, style);   // makes the format if it is new
    ComPtr<IDWriteTextLayout> l;
    DWRITE_TEXT_METRICS m{};
    dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), formats[(int)(size * 2) * 64 + style].Get(), 9999, 99, &l);
    if (l) l->GetMetrics(&m);
    return std::ceil(m.widthIncludingTrailingWhitespace);
}
bool isHover(Id id, int i = 0) { return hover.id == id && hover.index == i; }
void hot(D2D1_RECT_F r, Id id, int i = 0) { hots.push_back({r, id, i}); }
void button(D2D1_RECT_F r, Id id, const std::wstring& s, float size, int style, bool primary = false, UINT fg = 0xffffffff) {
    bool h = isHover(id), p = h && pressed.id == id;
    fill(r, primary ? (h ? T.hover : T.strong) : T.bg, p ? .7f : 1);
    outline(r, primary ? (h ? T.hover : T.strong) : h ? T.strong : T.line);
    if (fg == 0xffffffff) fg = primary ? T.bg : T.text;
    if (style & Label) label(s, r, size, fg, Center); else text(s, r, size, fg, style | Center);
    hot(r, id);
}
void smallIcon(D2D1_RECT_F r, Id id, int i, const wchar_t* glyph) {
    if (isHover(id, i)) { fill(r, T.card); outline(r, T.line); }
    text(glyph, r, 14, isHover(id, i) ? T.text : T.muted, Icon | Center);
    hot(r, id, i);
}
std::wstring sizeText(unsigned long long n) {
    wchar_t b[32];
    if (n >= 1ull << 30) swprintf_s(b, L"%.1f GB", n / 1073741824.0);
    else swprintf_s(b, L"%.0f MB", std::max(1.0, n / 1048576.0));
    return b;
}

// ---- layout and painting -----------------------------------------------------
struct Layout { D2D1_RECT_F player, queue, cast, field; };
Layout layout() {
    RECT c;
    GetClientRect(hwnd, &c);
    float W = c.right / scale, H = c.bottom / scale - kTitle, top = kBarH + (update.empty() ? 0 : kBannerH) + kPad, w = std::round((W - 2 * kPad - kGap) / 2);
    Layout l;
    l.player = rc(kPad, top, w, kPlayerH);
    float q = l.player.bottom + kGap;
    l.queue = rc(kPad, q, w, H - kPad - q);
    l.cast = {kPad + w + kGap, top, W - kPad, H - kPad};
    l.field = {l.cast.left + kPad, top + kHead + kGap, l.cast.right - kPad - 96, top + kHead + kGap + kCtl};
    return l;
}
void placeEdit() {
    auto f = layout().field;
    int h = (int)(20 * scale);
    MoveWindow(edit, (int)((f.left + 10) * scale), (int)((f.top + kCtl / 2 + kTitle) * scale) - h / 2, (int)((f.right - f.left - 20) * scale), h, TRUE);
}

// The layout follows Xedonium's Card: square, 1px border, header row with a spaced uppercase title.
void line(float x0, float x1, float y) { fill({x0, y, x1, y + 1}, T.line); }
void card(D2D1_RECT_F r, const std::wstring& title, float titleW = 260) {
    fill(r, T.card);
    outline(r, T.line);
    label(title, rc(r.left + kPad, r.top, titleW, kHead), 13, T.text);
    line(r.left, r.right, r.top + kHead);
}
float badge(float right, float cy, const std::wstring& s, UINT bg, UINT fg) {   // returns its left edge
    float w = 14 + s.size() * 8.4f;
    auto r = rc(right - w, cy - 10, w, 20);
    fill(r, bg);
    label(s, r, 11, fg, Center);
    return r.left;
}
float stateBadge(float right, float cy, bool online, bool searching, bool casting, const std::string& state) {
    if (casting || state == "TRANSITIONING") return badge(right, cy, L"Loading", T.warnSolid, 0x000000);
    if (!online) return badge(right, cy, searching ? L"Searching" : L"Offline", searching ? T.muted : T.dangerSolid, searching ? T.bg : 0xffffff);
    if (state == "PLAYING") return badge(right, cy, L"Playing", T.successSolid, 0xffffff);
    return badge(right, cy, state == "PAUSED_PLAYBACK" ? L"Paused" : state == "STOPPED" ? L"Stopped" : L"Idle", T.muted, T.bg);
}
void slider(D2D1_RECT_F r, float f, UINT c, bool thumb, bool lit) {
    float w = r.right - r.left, y = std::round((r.top + r.bottom) / 2), x = std::round(r.left + 7 + (w - 14) * f);
    fill({r.left, y - 2, r.right, y + 2}, T.line);
    if (!thumb) return;
    fill({r.left, y - 2, x, y + 2}, c);
    fill(rc(x - 8, y - 8, 16, 16), c);              // square thumb: ring, gap, core
    fill(rc(x - 7, y - 7, 14, 14), T.card);
    fill(lit ? rc(x - 6, y - 6, 12, 12) : rc(x - 5, y - 5, 10, 10), c);
}
void toggleSwitch(D2D1_RECT_F r, bool on, bool h) {   // 36 x 20
    fill(r, on ? T.strong : T.bg);
    outline(r, on || h ? T.strong : T.line);
    fill(rc(on ? r.right - 17 : r.left + 3, r.top + 3, 14, 14), on ? T.bg : T.muted);
    text(on ? L"I" : L"O", rc(on ? r.left + 2 : r.right - 17, r.top, 15, 20), 10, on ? T.bg : T.muted, Center | Bold);
}

// The app's own icon, as bitmaps for the main window's render target.
ComPtr<ID2D1Bitmap> logo, splashLogo;
void loadLogo(ComPtr<ID2D1Bitmap>& to, float dips) {
    int n = (int)std::lround(dips * scale);
    HICON icon = nullptr;
    LoadIconWithScaleDown(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), n, n, &icon);
    ICONINFO ii{};
    if (icon && GetIconInfo(icon, &ii)) {
        BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB}};
        std::vector<UINT> px(n * n);
        HDC dc = GetDC(nullptr);
        if (GetDIBits(dc, ii.hbmColor, 0, n, px.data(), &bi, DIB_RGB_COLORS) == n) {
            for (UINT& c : px) {                    // Direct2D wants the colours multiplied by the alpha
                UINT a = c >> 24;
                c = a << 24 | (c >> 16 & 255) * a / 255 << 16 | (c >> 8 & 255) * a / 255 << 8 | (c & 255) * a / 255;
            }
            rt->CreateBitmap(D2D1::SizeU(n, n), px.data(), n * 4,
                             D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96 * scale, 96 * scale), &to);
        }
        ReleaseDC(nullptr, dc);
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
    }
    if (icon) DestroyIcon(icon);
}
void drawLogo(ComPtr<ID2D1Bitmap>& b, float dips, float x, float y, float opacity = 1) {   // y is its middle
    if (!b) loadLogo(b, dips);
    if (!b) return;
    auto size = b->GetSize();
    x = std::round(x * scale) / scale;              // on whole pixels, so that it stays sharp
    y = std::round((y - size.height / 2) * scale) / scale;
    rt->DrawBitmap(b.Get(), rc(x, y, size.width, size.height), opacity);
}

// ---- splash screen -----------------------------------------------------------
// Covers the window while the first folder opens and the TV is found, then fades. It never holds the app up:
// everything loads behind it, a key or click ends it, and a TV that is off is waited for only kSplashMax.
constexpr ULONGLONG kSplashMin = 900, kSplashMax = 2500, kSplashFade = 200;
bool splash = true, animations = true;
ULONGLONG splashStart = 0, splashEnd = 0;   // splashEnd: when the fade began
void startSplash() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    animations = on;
    splashStart = GetTickCount64();
    ShowWindow(edit, SW_HIDE);                      // the native box would show through
    SetTimer(hwnd, kSplashTimer, 15, nullptr);
}
void endSplash() {
    if (!splash) return;
    splash = false;
    KillTimer(hwnd, kSplashTimer);
    if (panel == Panel::None) ShowWindow(edit, SW_SHOW);
    InvalidateRect(hwnd, nullptr, FALSE);
}
void splashTick() {
    auto now = GetTickCount64(), age = now - splashStart;
    if (!splashEnd && ((age >= kSplashMin && !loading && (S.online || !S.searching)) || age >= kSplashMax)) splashEnd = now;
    if (splashEnd && (!animations || now - splashEnd >= kSplashFade)) endSplash();
    else InvalidateRect(hwnd, nullptr, FALSE);
}
void paintSplash(float W, float H) {
    float mid = std::round(W / 2), y = std::round(H / 2) - 60;
    fill(rc(0, 0, W, H), T.bg);
    drawLogo(splashLogo, kSplashLogo, mid - kSplashLogo / 2, y);
    text(L"MediaCast", rc(0, y + 62, W, 36), 24, T.text, Center | Bold);
    text(loading ? L"Opening your files\x2026" : S.online ? L"Connected to " + S.device : S.searching ? L"Looking for your TV\x2026" : L"TV not reachable",
         rc(0, y + 100, W, 24), 13, T.muted, Center);
    text(toWide(APP_VERSION), rc(0, H - 40, W, 20), 11, T.muted, Center);
    if (!animations) return;
    float t = (GetTickCount64() - splashStart) / 1000.f, x = mid - 80 + 56 * (1 - std::cos(t * 4));   // a 48 wide piece sliding along 160
    fill(rc(mid - 80, y + 142, 160, 2), T.line);
    fill(rc(x, y + 142, 48, 2), 0x0ea5e9);
}

// The Windows title bar about 10% larger, with its icon in line with the content.
constexpr float kCapW = 50;
void paintTitle(float W) {
    fill(rc(0, 0, W, kTitle), T.bg);
    UINT c = windowActive ? T.text : T.muted;
    drawLogo(logo, kLogo, 20, kTitle / 2, windowActive ? 1 : .6f);
    std::wstring name = testBox ? L"MediaCast (test)" : L"MediaCast";
    text(name, rc(48, 0, 220, kTitle), 13, c);
    text(toWide(APP_VERSION), rc(56 + textWidth(name, 13, Left), 0, 100, kTitle), 11, T.muted);
    const std::pair<WPARAM, const wchar_t*> buttons[] = {
        {HTMINBUTTON, L"\xE921"}, {HTMAXBUTTON, IsZoomed(hwnd) ? L"\xE923" : L"\xE922"}, {HTCLOSE, L"\xE8BB"}};
    for (int i = 0; i < 3; i++) {
        auto b = rc(W - kCapW * (3 - i), 0, kCapW, kTitle);
        bool h = capHover == buttons[i].first, close = buttons[i].first == HTCLOSE;
        if (h) fill(b, close ? T.dangerSolid : T.soft, close ? 1 : capPressed == capHover ? .3f : .18f);
        text(buttons[i].second, b, 11, h && close ? 0xffffff : c, Icon | Center);
    }
}
// Which part of the window a point in the title bar is; Windows then does the moving, snapping and menus.
LRESULT titleHit(POINT screen) {
    POINT p = screen;
    RECT c;
    ScreenToClient(hwnd, &p);
    GetClientRect(hwnd, &c);
    int edge = GetSystemMetricsForDpi(SM_CYSIZEFRAME, (UINT)(96 * scale)) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, (UINT)(96 * scale));
    if (p.y >= kTitle * scale) return HTCLIENT;
    if (!IsZoomed(hwnd) && p.y < edge) return p.x < edge ? HTTOPLEFT : p.x >= c.right - edge ? HTTOPRIGHT : HTTOP;
    int i = (int)std::floor((c.right - p.x) / (kCapW * scale));
    if (p.x < c.right && i < 3) return i == 0 ? HTCLOSE : i == 1 ? HTMAXBUTTON : HTMINBUTTON;
    return p.x >= 20 * scale && p.x < 40 * scale ? HTSYSMENU : HTCAPTION;
}
bool isCaptionButton(WPARAM ht) { return ht == HTMINBUTTON || ht == HTMAXBUTTON || ht == HTCLOSE; }

void paintBar(float W) {
    float mid = kBarH / 2, y = mid - kCtl / 2;
    line(0, W, kBarH - 1);
    auto theme = rc(W - kPad - kCtl, y, kCtl, kCtl), phone = rc(theme.left - 8 - 168, y, 168, kCtl), again = rc(phone.left - 8 - 124, y, 124, kCtl);
    bool lost = !S.online && !S.searching;
    // The app's name is in the title bar just above, so this says which TV it is talking to.
    // It is a button that opens the list of TVs.
    float x = kPad + 12 + 8 + 12, end = (lost ? again : phone).left - kGap;
    float nw = std::min(textWidth(S.device, 16, Bold), end - x - 40 - kIcon - 6);
    auto pick = rc(kPad, y, x - kPad + nw + 36, kCtl);
    bool open = panel == Panel::Picker;
    fill(pick, T.bg);
    outline(pick, open || isHover(PickerBtn) ? T.strong : T.line);
    fill(rc(kPad + 12, mid - 4, 8, 8), S.online ? T.success : S.searching ? T.warning : T.danger);
    text(S.device, {x, 0, x + nw, kBarH}, 16, T.text, Bold);
    text(open ? L"\xE70E" : L"\xE70D", rc(x + nw + 10, y, 16, kCtl), 12, T.muted, Icon | Center);
    hot(pick, PickerBtn);
    smallIcon(rc(pick.right + 4, mid - kIcon / 2, kIcon, kIcon), InfoBtn, 0, L"\xE946");
    if (!S.online) text(S.searching ? L"Searching\x2026" : L"Not reachable", {pick.right + 4 + kIcon + 6, 1, end, kBarH}, 13, S.searching ? T.muted : T.dangerText);
    if (lost) button(again, Reconnect, L"Reconnect", 12, Label);
    bool on = remote.running();
    button(phone, RemoteBtn, on ? L"" : L"Phone remote", 12, Label);
    if (on) {
        fill(rc(phone.left + 16, mid - 4, 8, 8), T.success);
        label(L"Phone remote", {phone.left + 34, y, phone.right - 8, y + kCtl}, 12, T.text);
    }
    button(theme, ThemeBtn, dark ? L"\xE708" : L"\xE706", 16, Icon);
}

void paintBanner(float W) {
    fill(rc(0, kBarH, W, kBannerH), T.card);
    fill(rc(0, kBarH, 4, kBannerH), 0x0ea5e9);
    line(0, W, kBarH + kBannerH - 1);
    float y = kBarH + (kBannerH - kIcon) / 2;
    auto skip = rc(W - kPad - kIcon, y, kIcon, kIcon), get = rc(skip.left - 8 - 112, y, 112, kIcon);
    text(L"\xE896", rc(kPad, kBarH, 16, kBannerH), 16, 0x0ea5e9, Icon | Center);
    text(L"MediaCast " + toWide(update) + L" is available. You have " + toWide(APP_VERSION) + L".", {kTextX, kBarH, get.left - kGap, kBarH + kBannerH - 1}, 13, T.text);
    button(get, UpdateGet, L"Download", 12, Label, true);
    smallIcon(skip, UpdateSkip, 0, L"\xE711");
}

void paintPlayer(D2D1_RECT_F r, bool compact = false) {   // compact = the mini player, headed by the TV's name
    float badgeRight = r.right - kPad;
    if (compact) {
        auto open = rc(r.right - kIconInset - kIcon, r.top + 8, kIcon, kIcon);
        bool several = TVs.size() > 1;          // then the name is a button that lists them
        std::wstring name = S.device;
        CharUpperBuffW(name.data(), (DWORD)name.size());
        float nw = std::min(textWidth(name, 13, Bold) + name.size() * 1.3f + 2, several ? 190.f : 220.f);
        card(r, S.device, nw);
        if (several) {
            auto pick = rc(r.left + kIconInset, r.top + 8, nw + 36, kIcon);
            if (isHover(PickerBtn) || miniPicking) outline(pick, isHover(PickerBtn) ? T.strong : T.line);
            text(miniPicking ? L"\xE70E" : L"\xE70D", rc(pick.right - 24, pick.top, 16, kIcon), 12, T.muted, Icon | Center);
            hot(pick, PickerBtn);
        }
        smallIcon(open, OpenApp, 0, L"\xE8A7");
        badgeRight = open.left - 4;
    } else card(r, L"Now playing");
    float x = r.left + kPad, w = r.right - r.left - 2 * kPad;
    bool active = S.online && !S.title.empty();
    stateBadge(badgeRight, r.top + kHead / 2, S.online, S.searching, S.casting, S.state);

    float y = r.top + kHead;
    text(active ? S.title : L"Nothing playing", rc(x, y + 14, w, 26), 16, T.text, Bold);
    std::wstring note = TVs.size() > 1 && !compact ? L"On " + S.device : L"";
    if (active && !S.ours && (S.playing() || S.paused())) note += note.empty() ? L"Sent from another app" : L", sent from another app";
    if (active) text(note, rc(x + 80, y + 70, w - 160, 18), 12, T.muted, Center);

    int pos = dragSeek >= 0 ? dragSeek : S.pos;
    bool canSeek = S.online && S.dur > 0 && (S.playing() || S.paused());
    seekRect = rc(x, y + 48, w, 20);
    slider(seekRect, S.dur > 0 ? std::clamp((float)pos / S.dur, 0.f, 1.f) : 0, T.strong, canSeek, hover.id == SeekBar || dragSeek >= 0);
    if (canSeek) hot(seekRect, SeekBar);
    text(clockText(pos), rc(x, y + 70, 80, 18), 12, T.muted);
    text(S.dur > 0 ? (showRemaining ? L"-" + clockText(S.dur - pos) : clockText(S.dur)) : S.playing() ? L"live" : L"--:--",
         rc(x + w - 80, y + 70, 80, 18), 12, isHover(TimeBtn) ? T.text : T.muted, Right);
    if (S.dur > 0) hot(rc(x + w - 64, y + 68, 64, 24), TimeBtn);

    float g = 8, b = (w - 4 * g) / 5, by = y + 160 - kPad - kCtl;
    button(rc(x, by, b, kCtl), Back, L"-15", 13, Bold);
    button(rc(x + (b + g), by, b, kCtl), Play, S.playing() ? L"\xE769" : L"\xE768", 16, Icon, true);
    button(rc(x + 2 * (b + g), by, b, kCtl), Stop, L"\xE71A", 16, Icon);
    button(rc(x + 3 * (b + g), by, b, kCtl), Forward, L"+15", 13, Bold);
    button(rc(x + 4 * (b + g), by, b, kCtl), Next, L"\xE893", 16, Icon);

    // Card footer: volume
    y += 160;
    line(r.left, r.right, y);
    float cy = y + 8, right = r.right - kPad;
    button(rc(x, cy, kCtl, kCtl), Mute, S.mute ? L"\xE74F" : L"\xE767", 16, Icon, false, S.mute ? T.warnText : T.text);
    button(rc(x + kCtl + 8, cy, kCtl, kCtl), VolumeDown, L"\xE738", 16, Icon);
    button(rc(right - 36 - kCtl, cy, kCtl, kCtl), VolumeUp, L"\xE710", 16, Icon);
    int v = dragVolume >= 0 ? dragVolume : std::max(0, S.volume);
    volRect = {x + 2 * kCtl + 8 + kGap, cy + 10, right - 36 - kCtl - kGap, cy + 30};
    slider(volRect, v / 100.f, S.mute ? T.muted : T.strong, S.volume >= 0, hover.id == Volume || dragVolume >= 0);
    text(S.volume < 0 ? L"--" : std::to_wstring(v), rc(right - 36, cy, 36, kCtl), 13, T.text, Right | Bold);
    if (S.online) hot(volRect, Volume);
}

void paintQueue(D2D1_RECT_F r) {
    card(r, L"Up next");
    float x = r.left + kPad, right = r.right - kPad, foot = r.bottom - kHead;
    if (!S.queue.empty()) {
        auto c = rc(r.right - kIconInset - 62, r.top + 8, 62, kIcon);
        if (isHover(QueueClear)) { fill(c, T.bg); outline(c, T.line); }
        label(L"Clear", c, 12, T.text, Center);
        hot(c, QueueClear);
    }
    line(r.left, r.right, foot);
    text(L"Then play the next file in the folder", {x, foot + 1, right - 36 - kGap, r.bottom}, 13, T.muted);
    toggleSwitch(rc(right - 36, foot + 14, 36, 20), S.autoNext, isHover(AutoNext));
    hot({r.left, foot + 1, r.right, r.bottom}, AutoNext);

    queueArea = {r.left + 1, r.top + kHead + 1, r.right - 1, foot};
    float h = queueArea.bottom - queueArea.top;
    queueScroll = std::clamp(queueScroll, 0.f, std::max(0.f, S.queue.size() * kQueueRowH - h));
    if (S.queue.empty()) {
        text(L"Queue is empty. Use + on a file to add it.", queueArea, 13, T.muted, Center);
        return;
    }
    rt->PushAxisAlignedClip(queueArea, D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = (int)(queueScroll / kQueueRowH); i < (int)S.queue.size(); i++) {
        float y = queueArea.top + i * kQueueRowH - queueScroll;
        if (y >= queueArea.bottom) break;
        auto row = rc(queueArea.left, y, queueArea.right - queueArea.left, kQueueRowH);
        auto del = rc(r.right - kIconInset - kIcon, y + 4, kIcon, kIcon);
        if (isHover(QueueRow, i) || isHover(QueueRemove, i)) fill(row, T.bg);
        text(std::to_wstring(i + 1), rc(x, y, 24, kQueueRowH), 12, T.muted);
        text(S.queue[i].title, {r.left + kTextX, y, del.left - 8, y + kQueueRowH}, 13, T.text);
        line(row.left, row.right, y + kQueueRowH - 1);
        hot({row.left, std::max(y, queueArea.top), del.left, std::min(y + kQueueRowH, queueArea.bottom)}, QueueRow, i);
        if (y + 20 > queueArea.top && y + 20 < queueArea.bottom) smallIcon(del, QueueRemove, i, L"\xE711");
    }
    rt->PopAxisAlignedClip();
}

void paintCast(D2D1_RECT_F r, D2D1_RECT_F field) {
    card(r, L"Cast a file or link");
    float x = r.left + kPad, right = r.right - kPad, foot = r.bottom - kHead;
    fill(field, T.bg);
    outline(field, GetFocus() == edit ? T.strong : T.line);
    button({field.right + 8, field.top, right, field.bottom}, CastBtn, L"Cast", 12, Label, true);

    float y = field.bottom + kGap;
    line(r.left, r.right, y);
    if (!L.path.empty()) smallIcon(rc(r.left + kIconInset, y + 9, kIcon, kIcon), Up, 0, L"\xE74A");
    else text(L"\xE7F4", rc(r.left + kIconInset, y + 9, kIcon, kIcon), 14, T.muted, Icon | Center);
    text(L.path.empty() ? L"This PC" : L.path, {r.left + kTextX, y + 1, r.right - kIconInset - kIcon - 8, y + 1 + kHead}, 13, T.muted);
    smallIcon(rc(r.right - kIconInset - kIcon, y + 9, kIcon, kIcon), Refresh, 0, L"\xE72C");
    line(r.left, r.right, y + 1 + kHead);
    line(r.left, r.right, foot);
    text(L"Double-click to cast, or drop files here", {x, foot + 1, right, r.bottom}, 13, T.muted, Center);

    fileArea = {r.left + 1, y + 2 + kHead, r.right - 1, foot};
    if (fileArea.bottom <= fileArea.top) return;
    float h = fileArea.bottom - fileArea.top, total = L.rows.size() * kRowH;
    fileScroll = std::clamp(fileScroll, 0.f, std::max(0.f, total - h));
    if (loading || L.rows.empty()) {
        bool bad = !loading && !L.error.empty();
        text(loading ? L"Opening\x2026" : bad ? L.error : L"No media files or folders here", fileArea, 13, bad ? T.warnText : T.muted, Center);
        return;
    }
    bool bar = total > h;
    rt->PushAxisAlignedClip(fileArea, D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = (int)(fileScroll / kRowH); i < (int)L.rows.size(); i++) {
        float ry = fileArea.top + i * kRowH - fileScroll;
        if (ry >= fileArea.bottom) break;
        auto& f = L.rows[i];
        auto row = rc(fileArea.left, ry, fileArea.right - fileArea.left - (bar ? 10 : 0), kRowH);
        if (i == selected) fill(row, T.soft, .2f); else if (isHover(FileRow, i) || isHover(FileAdd, i)) fill(row, T.bg);
        line(row.left, row.right, ry + kRowH - 1);
        std::string kind = f.dir ? "" : std::string(mimeFor(f.name)).substr(0, 5);
        text(f.dir ? (L.path.empty() ? L"\xEDA2" : L"\xE8B7") : kind == "audio" ? L"\xE8D6" : kind == "image" ? L"\xEB9F" : L"\xE714",
             rc(r.left + kIconInset, ry, kIcon, kRowH), 16, f.dir ? 0xf97316 : 0x0ea5e9, Icon | Center);
        hot({row.left, std::max(ry, fileArea.top), row.right, std::min(ry + kRowH, fileArea.bottom)}, FileRow, i);
        float end = r.right - kPad;
        if (!f.dir) {
            auto add = rc(r.right - kIconInset - kIcon, ry + 4, kIcon, kIcon);
            if (ry + 20 > fileArea.top && ry + 20 < fileArea.bottom) smallIcon(add, FileAdd, i, L"\xE710");
            text(sizeText(f.size), rc(add.left - 8 - 64, ry, 64, kRowH), 12, T.muted, Right);
            end = add.left - 8 - 64 - 8;
        }
        text(f.name, {r.left + kTextX, ry, end, ry + kRowH}, 13, T.text, i == selected ? Bold : Left);
    }
    rt->PopAxisAlignedClip();
    if (bar) {
        thumbH = std::max(28.f, h * h / total);
        scrollTrack = rc(fileArea.right - 10, fileArea.top, 10, h);
        fill(scrollTrack, T.bg);
        float ty = fileArea.top + (h - thumbH) * fileScroll / (total - h);
        fill(rc(fileArea.right - 8, ty + 2, 6, thumbH - 4), hover.id == FileScroll || pressed.id == FileScroll ? T.muted : T.line);
        hot(scrollTrack, FileScroll);
    }
}

std::string remoteUrl() {
    return "http://" + localIpFor(S.host.empty() ? "192.168.1.1" : toUtf8(S.host)) + ":" + std::to_string(remote.port());
}
// Dims the window and draws an empty panel; nothing behind it reacts.
D2D1_RECT_F openPanel(float W, float H, float w, float h, const wchar_t* title) {
    fill(rc(0, 0, W, H), 0x000000, .5f);
    hots.clear();
    hot(rc(0, 0, W, H), PanelClose);
    auto r = rc(std::round((W - w) / 2), std::round(std::min(kBarH + kPad, (H - h) / 2)), w, h);
    card(r, title);
    hot(r, PanelBody);
    smallIcon(rc(r.right - kIconInset - kIcon, r.top + 8, kIcon, kIcon), PanelClose, 1, L"\xE711");
    return r;
}
Facts tvFacts() {
    Facts f{{L"Status", S.online ? L"Connected" : S.searching ? L"Searching\x2026" : L"Not reachable"}};
    f.insert(f.end(), S.about.begin(), S.about.end());
    if (showNerd) f.insert(f.end(), S.nerd.begin(), S.nerd.end());
    return f;
}
// Drops down from the TV's name.
void tvRow(D2D1_RECT_F a, int i, bool canForget) {   // one TV: its light, name, what it plays and its state
    auto& t = TVs[i];
    float mid = (a.top + a.bottom) / 2, x = a.left + 31;
    if (t.selected) fill(a, T.soft, .2f);
    else if (i == pickerRow || isHover(TvRow, i) || isHover(TvForget, i)) fill(a, T.bg);
    fill(rc(a.left + 11, mid - 4, 8, 8), t.online ? T.success : t.searching ? T.warning : T.danger);
    hot(a, TvRow, i);
    float end;
    if (canForget && !t.online && !t.selected && !t.id.empty()) {   // gone for good? then it can go from the list
        auto b = rc(a.right - 7 - kIcon, mid - kIcon / 2, kIcon, kIcon);
        smallIcon(b, TvForget, i, L"\xE711");
        end = b.left;
    } else end = stateBadge(a.right - 13, mid, t.online, t.searching, t.casting, t.state);
    text(t.name, {x, mid - 20, end - 10, mid}, 14, T.text, Bold);
    bool busy = !t.title.empty() && (t.state == "PLAYING" || t.state == "PAUSED_PLAYBACK");
    text(!t.online ? (t.searching ? L"Searching\x2026" : L"Not reachable") : busy ? clockText(t.pos) + L"  " + t.title : L"Nothing playing",
         {x, mid, end - 10, mid + 18}, 12, t.online || t.searching ? T.muted : T.dangerText);
    line(a.left, a.right, a.bottom - 1);
}
int firstTv(int shown) { return std::clamp(pickerRow - shown + 1, 0, std::max(0, (int)TVs.size() - shown)); }   // keeps pickerRow in view
// In place of the mini player's controls.
void paintMiniPicker(D2D1_RECT_F r) {
    constexpr float row = 54;
    int shown = (int)((r.bottom - r.top) / row), first = firstTv(shown);
    fill(r, T.card);
    outline(r, T.line);
    hots.erase(std::remove_if(hots.begin(), hots.end(), [&](auto& h) { return h.r.top >= r.top; }), hots.end());
    for (int i = first; i < std::min((int)TVs.size(), first + shown); i++) tvRow(rc(r.left + 1, r.top + 1 + (i - first) * row, r.right - r.left - 2, row - (i - first == shown - 1)), i, false);
    if (int n = (int)TVs.size(); n > shown) {   // there are more: a mark on the right shows where this part is
        float h = r.bottom - r.top - 2;
        fill(rc(r.right - 5, r.top + 1 + h * first / n, 4, h * shown / n), T.muted);
    }
}
void paintPicker(float W, float H) {
    constexpr float row = 56, width = 460;
    D2D1_RECT_F button{};
    for (auto& h : hots) if (h.id == PickerBtn) button = h.r;
    // Dim everything but the button the list hangs from, like the other panels do.
    fill({0, 0, W, button.top}, 0x000000, .5f);
    fill({0, button.top, button.left, button.bottom}, 0x000000, .5f);
    fill({button.right, button.top, W, button.bottom}, 0x000000, .5f);
    fill({0, button.bottom, W, H}, 0x000000, .5f);
    hots.clear();
    hot(rc(0, 0, W, H), PanelClose);
    float y = button.bottom - 1, room = H - y - kPad - kHead - 2;
    int shown = std::max(1, std::min((int)TVs.size(), (int)(room / row)));
    int first = firstTv(shown);
    auto r = rc(kPad, y, width, shown * row + kHead + 2);
    fill(r, T.card);
    outline(r, T.strong);
    hot(r, PanelBody);
    y += 1;
    for (int i = first; i < std::min((int)TVs.size(), first + shown); i++, y += row) {
        tvRow(rc(r.left + 1, y, width - 2, row), i, true);
    }
    auto a = rc(r.left + 1, y, width - 2, kHead);
    if (isHover(TvSearch)) fill(a, T.bg);
    text(L"\xE72C", rc(r.left + 8, y, 16, kHead), 14, T.muted, Icon | Center);
    bool looking = std::any_of(TVs.begin(), TVs.end(), [](auto& t) { return t.searching; });
    text(looking ? L"Searching for TVs\x2026" : L"Search again", {r.left + 32, y, a.right, y + kHead}, 13, T.text);
    hot(a, TvSearch);
}
void paintTvPanel(float W, float H) {
    constexpr float row = 26;
    Facts facts = tvFacts();
    auto r = openPanel(W, H, 520, kHead + 9 + facts.size() * row + 8 + kHead, S.device.c_str());
    float y = r.top + kHead + 9;
    for (int i = 0; i < (int)facts.size(); i++, y += row) {
        bool h = isHover(DetailRow, i);
        if (h) fill({r.left + 1, y, r.right - 1, y + row}, T.bg);
        text(facts[i].first, rc(r.left + kPad, y, 120, row), 13, T.muted);
        text(facts[i].second, {r.left + kPad + 128, y, r.right - kPad - 24, y + row}, 13, i == 0 && !S.online && !S.searching ? T.dangerText : T.text);
        if (h) text(L"\xE8C8", rc(r.right - kPad - 16, y, 16, row), 14, T.text, Icon | Center);
        hot({r.left, y, r.right, y + row}, DetailRow, i);
    }
    float foot = r.bottom - kHead;
    line(r.left, r.right, foot);
    text(L"Nerd details", {r.left + kPad, foot + 1, r.right - 80, r.bottom}, 13, T.text);
    toggleSwitch(rc(r.right - kPad - 36, foot + 14, 36, 20), showNerd, isHover(NerdSwitch));
    hot({r.left, foot + 1, r.right, r.bottom}, NerdSwitch);
}
void paintRemotePanel(float W, float H) {
    bool on = remote.running();
    auto r = openPanel(W, H, on ? 580.f : 420.f, on ? 345.f : 140.f, L"Phone remote");
    float x = r.left + kPad, y = r.top + kHead;
    text(L"Control MediaCast from a phone on this Wi-Fi", rc(x, y + 20, 340, 20), 13, T.text);
    toggleSwitch(rc(r.right - kPad - 36, y + 20, 36, 20), on, isHover(RemoteSwitch));
    hot({r.left, y + 10, r.right, y + 50}, RemoteSwitch);
    if (!on) {
        text(L"Off. Phones can't connect.", rc(x, y + 52, 356, 20), 13, T.muted);
        return;
    }
    std::string pin = remote.pin(), url = remoteUrl();

    // The PIN follows a #, which browsers keep to themselves, so it is never sent in an address.
    // Always black on white, in both themes, so every phone can read it.
    auto code = qrCode(url + "/#" + pin);
    float cell = std::floor(5 * scale) / scale, side = cell * (code.size() + 8);   // whole pixels, with the white margin scanners need
    float qx = std::round(x * scale) / scale, qy = std::round((y + 60) * scale) / scale;
    fill(rc(qx, qy, side, side), 0xffffff);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t cy = 0; cy < code.size(); cy++) for (size_t cx = 0; cx < code.size(); cx++)
        if (code[cy][cx]) fill(rc(qx + (cx + 4) * cell, qy + (cy + 4) * cell, cell, cell), 0x000000);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    outline(rc(qx, qy, side, side), T.line);
    text(L"Scan with the phone's camera", rc(qx, y + 257, side, 20), 13, T.text, Center);

    float tx = x + 185 + 24, tw = r.right - kPad - tx, copy = r.right - kPad - kCtl;
    label(L"Or open this address", rc(tx, y + 60, tw, 16), 11, T.muted);
    text(toWide(url), {tx, y + 80, copy - 8, y + 80 + kCtl}, 19, T.text, Bold);
    button(rc(copy, y + 80, kCtl, kCtl), CopyUrl, L"\xE8C8", 16, Icon);
    label(L"And enter this PIN", rc(tx, y + 128, tw, 16), 11, T.muted);
    text(toWide(pin.substr(0, 3) + " " + pin.substr(3)), {tx, y + 148, copy - 8, y + 148 + kCtl}, 32, T.text, Bold);
    button(rc(copy, y + 148, kCtl, kCtl), CopyPin, L"\xE8C8", 16, Icon);
    button(rc(tx, y + 205, 112, kCtl), RemoteNewPin, L"New PIN", 12, Label);   // ends level with the QR code
    text(L"Signs out every phone", rc(tx + 112 + kGap, y + 205, tw - 112 - kGap, kCtl), 13, T.muted);
}

void makeTarget(HWND h) {
    if (rt) return;
    if (h == hwnd) { logo.Reset(); splashLogo.Reset(); }   // they belong to the old target
    RECT c;
    GetClientRect(h, &c);
    float dpi = 96 * scale;
    d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi),
                                D2D1::HwndRenderTargetProperties(h, D2D1::SizeU(c.right, c.bottom)), &rt);
    if (rt) rt->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
}
void endDraw(HWND h) {
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) { brush.Reset(); rt.Reset(); InvalidateRect(h, nullptr, FALSE); }
}
void paintToast(D2D1_RECT_F t, float size = 13, int style = Center | Bold) {
    bool err = toastTone == Tone::Error, warn = toastTone == Tone::Warning;
    fill(t, err ? T.dangerSolid : warn ? T.warnSolid : T.strong);
    text(toast, {t.left + 12, t.top, t.right - 12, t.bottom}, size, err ? 0xffffff : warn ? 0x000000 : T.bg, style);
}
void paintMini() {
    PAINTSTRUCT ps;
    BeginPaint(miniWnd, &ps);
    swapMini();
    makeTarget(miniWnd);
    if (rt && brush) {
        rt->BeginDraw();
        hots.clear();
        auto size = rt->GetSize();
        paintPlayer({0, 0, size.width, size.height}, true);
        if (miniPicking) paintMiniPicker({0, kHead, size.width, size.height});
        if (!toast.empty()) paintToast(rc(0, 0, size.width, kHead), 12, Center | Bold | Wrap);
        endDraw(miniWnd);
    }
    swapMini();
    EndPaint(miniWnd, &ps);
}
void paintMain() {
    rt->Clear(D2D1::ColorF(T.bg));
    auto l = layout();
    float W = rt->GetSize().width, H = rt->GetSize().height - kTitle;
    paintTitle(W);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(0, kTitle));
    if (!splash || splashEnd) {
        paintBar(W);
        if (!update.empty()) paintBanner(W);
        paintPlayer(l.player);
        paintQueue(l.queue);
        paintCast(l.cast, l.field);
        if (panel == Panel::Remote) paintRemotePanel(W, H);
        if (panel == Panel::Tv) paintTvPanel(W, H);
        if (panel == Panel::Picker) paintPicker(W, H);
    }
    if (splash) {
        hots.clear();
        float a = splashEnd ? 1 - std::min(1.f, (GetTickCount64() - splashEnd) / (float)kSplashFade) : 1;
        rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_ALIASED, D2D1::IdentityMatrix(), a), nullptr);
        paintSplash(W, H);
        rt->PopLayer();
    } else splashLogo.Reset();
    if (!toast.empty()) {
        float w = std::min(W - 40, 40 + toast.size() * 7.4f);
        paintToast(rc(std::round((W - w) / 2), H - kPad - kCtl, w, kCtl));
    }
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
}
void paint() {
    PAINTSTRUCT ps;
    BeginPaint(hwnd, &ps);
    makeTarget(hwnd);
    if (rt && brush) {
        rt->BeginDraw();
        hots.clear();
        paintMain();
        endDraw(hwnd);
    }
    EndPaint(hwnd, &ps);
}
void redraw() { InvalidateRect(hwnd, nullptr, FALSE); if (miniWnd) InvalidateRect(miniWnd, nullptr, FALSE); }
void updateTray();
void updateThumbs();
void updateVolumeKeys();
void refresh() {
    S = engine.tv()->snapshot();
    TVs = engine.tvs();
    pickerRow = std::clamp(pickerRow, 0, std::max(0, (int)TVs.size() - 1));
    if (TVs.size() < 2) miniPicking = false;
    updateTray();
    updateThumbs();
    updateVolumeKeys();
}

// ---- theme -------------------------------------------------------------------
bool windowsIsDark(const wchar_t* part = L"AppsUseLightTheme") {   // or SystemUsesLightTheme, for the taskbar
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", part, RRF_RT_REG_DWORD, nullptr, &light, &n);
    return !light;
}
COLORREF gdi(UINT c) { return RGB(c >> 16, c >> 8 & 255, c & 255); }
void applyTheme() {   // the user's choice, else whatever Windows uses
    std::string t = engine.theme();
    dark = t == "dark" || (t != "light" && windowsIsDark());
    T = dark ? kDark : kLight;
    if (fieldBrush) DeleteObject(fieldBrush);
    fieldBrush = CreateSolidBrush(gdi(T.bg));
    BOOL d = dark;
    COLORREF bar = gdi(T.bg), txt = gdi(T.text);
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &d, sizeof d);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &bar, sizeof bar);
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &txt, sizeof txt);
    if (edit) InvalidateRect(edit, nullptr, TRUE);
    redraw();
}

// ---- the icon beside the clock, and buttons in the taskbar preview ------------
bool trayOk = false;
std::wstring trayTip;
NOTIFYICONDATAW trayData(UINT flags) {
    NOTIFYICONDATAW n{sizeof n};
    n.hWnd = miniWnd;
    n.uID = 1;
    n.uFlags = flags;
    n.uCallbackMessage = WM_TRAY;
    n.uVersion = NOTIFYICON_VERSION_4;
    return n;
}
void updateTray() {
    std::wstring name = testBox ? L"MediaCast (test)" : L"MediaCast", t = name;
    if (S.online && !S.title.empty() && (S.playing() || S.paused()))
        t = name + (S.paused() ? L" - paused on " : L" - playing on ") + S.device.substr(0, 40) + L"\n" + S.title;
    if (!trayOk || t == trayTip) return;
    trayTip = t;
    auto n = trayData(NIF_TIP | NIF_SHOWTIP);
    wcsncpy_s(n.szTip, t.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
void addTray() {
    auto n = trayData(NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP);
    LoadIconMetric(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), LIM_SMALL, &n.hIcon);
    wcscpy_s(n.szTip, L"MediaCast");
    trayOk = Shell_NotifyIconW(NIM_ADD, &n) && Shell_NotifyIconW(NIM_SETVERSION, &n);
    if (n.hIcon) DestroyIcon(n.hIcon);
    trayTip.clear();
    updateTray();
}
void trayNotice(const wchar_t* title, const std::wstring& s, DWORD kind) {
    auto n = trayData(NIF_INFO);
    wcscpy_s(n.szInfoTitle, title);
    wcsncpy_s(n.szInfo, s.c_str(), _TRUNCATE);
    n.dwInfoFlags = kind | NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

ComPtr<ITaskbarList3> taskbar;
HICON thumbIcons[4]{};                // back, play, pause, forward
int thumbState = -1;
HICON glyphIcon(wchar_t glyph, UINT rgb) {   // GDI draws no transparency, so draw white on black and use that as the alpha
    int n = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(hwnd));
    BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB}};
    UINT* px = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0), mask = CreateBitmap(n, n, 1, 1, nullptr);
    HICON icon = nullptr;
    if (bmp && mask) {
        HFONT font = CreateFontW(-n, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, iconFont);
        auto oldBmp = SelectObject(dc, bmp), oldFont = SelectObject(dc, font);
        RECT r{0, 0, n, n};
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        DrawTextW(dc, &glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP);
        GdiFlush();
        for (int i = 0; i < n * n; i++) px[i] = (px[i] & 255) << 24 | rgb;
        SelectObject(dc, oldBmp);
        SelectObject(dc, oldFont);
        DeleteObject(font);
        ICONINFO ii{TRUE, 0, 0, mask, bmp};
        icon = CreateIconIndirect(&ii);
    }
    if (bmp) DeleteObject(bmp);
    if (mask) DeleteObject(mask);
    DeleteDC(dc);
    return icon;
}
void setThumbs(bool add) {
    THUMBBUTTON b[3]{};
    const std::pair<Command, const wchar_t*> what[] = {{CmdBack, L"Back 15 seconds"}, {CmdPlay, S.playing() ? L"Pause" : L"Play"}, {CmdForward, L"Forward 15 seconds"}};
    HICON icons[] = {thumbIcons[0], thumbIcons[S.playing() ? 2 : 1], thumbIcons[3]};
    for (int i = 0; i < 3; i++) {
        b[i].dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        b[i].iId = what[i].first;
        b[i].hIcon = icons[i];
        wcscpy_s(b[i].szTip, what[i].second);
        b[i].dwFlags = S.online ? THBF_ENABLED : THBF_DISABLED;
    }
    if (add) taskbar->ThumbBarAddButtons(hwnd, 3, b); else taskbar->ThumbBarUpdateButtons(hwnd, 3, b);
    thumbState = S.online * 2 + S.playing();
}
void updateThumbs() { if (taskbar && thumbState != S.online * 2 + S.playing()) setThumbs(false); }
void makeThumbIcons() {
    const wchar_t glyphs[] = {0xEB9E, 0xE768, 0xE769, 0xEB9D};
    UINT c = windowsIsDark(L"SystemUsesLightTheme") ? 0xffffff : 0x151515;
    HICON old[4];
    for (int i = 0; i < 4; i++) { old[i] = thumbIcons[i]; thumbIcons[i] = glyphIcon(glyphs[i], c); }
    if (taskbar) setThumbs(false);
    for (HICON o : old) if (o) DestroyIcon(o);
}
void addThumbs() {   // each time Windows gives the window a taskbar button
    if (!taskbar && (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))) || FAILED(taskbar->HrInit()))) { taskbar.Reset(); return; }
    if (!thumbIcons[0]) makeThumbIcons();
    setThumbs(true);
}

// ---- actions -----------------------------------------------------------------
void showToast(const std::wstring& s, Tone t = Tone::Info) {   // problems stay up longer
    toast = s;
    toastTone = t;
    SetTimer(hwnd, kToastTimer, t == Tone::Info ? 3500 : 6000, nullptr);
    if (t != Tone::Info && trayOk && (!IsWindowVisible(hwnd) || IsIconic(hwnd)) && !IsWindowVisible(miniWnd))   // nowhere else to see it
        trayNotice(L"MediaCast", s, t == Tone::Error ? NIIF_ERROR : NIIF_WARNING);
    redraw();
}
void openDir(const std::wstring& p) { loading = true; browser.open(p); redraw(); }
void goUp() { if (!L.path.empty()) { selectAfter = L.path; openDir(parentDir(L.path)); } }
void castFile(const std::wstring& p) { S.casting = true; engine.tv()->cast(Item::from(p)); redraw(); }
void activate(int i) {
    if (loading || i < 0 || i >= (int)L.rows.size()) return;
    if (L.rows[i].dir) openDir(L.rows[i].path); else castFile(L.rows[i].path);
}
void castField() {
    std::wstring s(GetWindowTextLengthW(edit) + 1, 0);
    s.resize(GetWindowTextW(edit, s.data(), (int)s.size()));
    s = cleanTarget(s);
    if (s.empty()) return showToast(L"Paste a file path or link first", Tone::Warning);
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
int seekAt(float x, const D2D1_RECT_F& r = seekRect) { return (int)(std::clamp((x - r.left - 7) / (r.right - r.left - 14), 0.f, 1.f) * S.dur); }
int volumeAt(float x, const D2D1_RECT_F& r = volRect) { return (int)(std::clamp((x - r.left - 7) / (r.right - r.left - 14), 0.f, 1.f) * 100 + .5f); }
void setVolume(int v) { S.volume = std::clamp(v, 0, 100); engine.tv()->setVolume(S.volume); redraw(); }

void copyText(const std::string& utf8, bool secret, const wchar_t* done) {
    std::wstring t = toWide(utf8);
    auto put = [](UINT format, const void* p, size_t n) {
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
        if (!g) return false;
        memcpy(GlobalLock(g), p, n);
        GlobalUnlock(g);
        if (SetClipboardData(format, g)) return true;
        GlobalFree(g);
        return false;
    };
    bool ok = false;
    for (int i = 0; i < 5 && !ok; i++) {        // another program may hold it for a moment
        if (i) Sleep(20);
        if (!OpenClipboard(hwnd)) continue;
        EmptyClipboard();
        DWORD no = 0;
        if (secret) {                           // keep the PIN out of Win+V history and other devices
            put(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &no, sizeof no);
            put(RegisterClipboardFormatW(L"CanUploadToCloudClipboard"), &no, sizeof no);
        }
        ok = put(CF_UNICODETEXT, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
        CloseClipboard();
    }
    showToast(ok ? done : L"Could not copy. Try again.", ok ? Tone::Info : Tone::Error);
}
void showPanel(Panel p) {
    panel = p;
    ShowWindow(edit, p == Panel::None ? SW_SHOW : SW_HIDE);   // the native box would show through
    SetFocus(hwnd);
    redraw();
}
void toSelectedRow() {
    refresh();
    for (int i = 0; i < (int)TVs.size(); i++) if (TVs[i].selected) pickerRow = i;
}
void openPicker() {
    toSelectedRow();
    showPanel(Panel::Picker);
}
bool selectTv(int i) {
    if (i < 0 || i >= (int)TVs.size()) return false;
    engine.select(TVs[i].id);
    dragSeek = dragVolume = -1;
    queueScroll = 0;
    refresh();
    return true;
}
void pickTv(int i) { if (selectTv(i)) showPanel(Panel::None); }
void toggleRemote() {
    if (!remote.running()) {
        if (!remote.start(testBox)) showToast(L"Could not start the phone remote", Tone::Error);
    } else {
        remote.stop();
        auto c = engine.remote();
        c.on = false;
        engine.setRemote(c);
    }
    redraw();
}

// Asks on another thread; the answer comes back as WM_UPDATE.
void checkForUpdate() {
    std::thread([] { PostMessageW(hwnd, WM_UPDATE, 0, (LPARAM) new std::string(latestVersion(updateFrom))); }).detach();
}
void setUpdate(const std::string& v) {
    if (v == update) return;
    update = v;
    placeEdit();   // the banner moves what is below it
    redraw();
}
void gotUpdate(const std::string& latest) {
    // The app can stay beside the clock for weeks, so look again: daily, or in an hour if there was no answer.
    SetTimer(hwnd, kUpdateTimer, latest.empty() ? 3600'000 : 24 * 3600'000, nullptr);
    if (latest == update || !isNewer(latest, APP_VERSION) || latest == engine.skippedUpdate()) return;
    logLine("update: " + latest + " is available");
    setUpdate(latest);
}
void openDownload() {
    logLine("update: opening the download page");
    if (testBox) return;
    if ((INT_PTR)ShellExecuteW(hwnd, L"open", toWide(kLatestRelease).c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32) showToast(L"Could not open the browser", Tone::Error);
}

void hideMini() {
    if (GetCapture() == miniWnd) ReleaseCapture();
    ShowWindow(miniWnd, SW_HIDE);
    miniPicking = false;
}
void toggleMiniPicker() { toSelectedRow(); miniPicking = !miniPicking && TVs.size() > 1; redraw(); }
void pickMiniTv(int i) { if (selectTv(i)) miniPicking = false; redraw(); }
void showMain() {
    ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(GetLastActivePopup(hwnd));   // the "Close MediaCast?" question, if it is open
    hideMini();
}
void showMini() {   // beside its icon, on that screen
    NOTIFYICONIDENTIFIER id{sizeof id, miniWnd, 1, {}};
    RECT at;
    if (FAILED(Shell_NotifyIconGetRect(&id, &at))) { POINT p; GetCursorPos(&p); at = {p.x, p.y, p.x, p.y}; }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromRect(&at, MONITOR_DEFAULTTONEAREST), &mi);
    auto& a = mi.rcWork;
    SetWindowPos(miniWnd, HWND_TOPMOST, a.left, a.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);   // so it takes that screen's scale
    mini.scale = GetDpiForWindow(miniWnd) / 96.f;
    int w = (int)std::round(kMiniW * mini.scale), h = (int)std::round(kPlayerH * mini.scale), gap = (int)(12 * mini.scale);
    int x = std::clamp((int)(at.left + at.right - w) / 2, (int)a.left + gap, std::max((int)a.left + gap, (int)a.right - w - gap));
    int y = at.top > (a.top + a.bottom) / 2 ? at.top - h - gap : at.bottom + gap;
    y = std::clamp(y, (int)a.top + gap, std::max((int)a.top + gap, (int)a.bottom - h - gap));
    mini.brush.Reset();
    mini.rt.Reset();
    mini.hover = {{}, None, -1};
    refresh();
    SetWindowPos(miniWnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(miniWnd);
}
void quitApp() {
    static bool asking = false;
    if (asking) return showMain();
    refresh();
    std::wstring names;
    int n = 0;
    for (auto& t : TVs)
        if (t.online && t.servingFile && (t.state == "PLAYING" || t.state == "PAUSED_PLAYBACK" || t.state == "TRANSITIONING")) { names += (n++ ? L"\n" : L"") + t.name + L": " + t.title; }
    if (n) {
        std::wstring q = (n == 1 ? L"This TV is playing a file from this PC. Closing MediaCast will stop it.\n\n" : L"These TVs are playing files from this PC. Closing MediaCast will stop them.\n\n")
            + names + L"\n\nYour place will be remembered.";
        asking = true;
        int answer = MessageBoxW(hwnd, q.c_str(), L"Close MediaCast?", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
        asking = false;
        if (answer != IDOK) return;
    }
    DestroyWindow(hwnd);
}
void hideToTray() {
    auto n = trayData(0);
    trayOk = trayOk && Shell_NotifyIconW(NIM_MODIFY, &n);
    if (!trayOk) return quitApp();   // without the icon there would be no way back
    ShowWindow(hwnd, SW_HIDE);
    if (engine.trayHint()) return;
    engine.setTrayHint();
    trayNotice(L"MediaCast is still running", L"Click its icon beside the clock to control the TV. Right-click it to exit.", NIIF_INFO);
}

// While a film from this app is on the chosen TV, the PC's volume keys work the TV, whichever program is in front.
// Held with Ctrl or Shift they still change the PC. A key another program has claimed is left to it.
void updateVolumeKeys() {
    static bool held[3];
    bool want = S.online && S.ours && S.volume >= 0 && (S.casting || S.playing() || S.paused());
    for (int i = 0; i < 3; i++) {   // the ids are the key codes: mute, down, up
        UINT k = VK_VOLUME_MUTE + i;
        if (want && !held[i]) held[i] = RegisterHotKey(hwnd, k, k == VK_VOLUME_MUTE ? MOD_NOREPEAT : 0, k);
        else if (!want && held[i]) held[i] = !UnregisterHotKey(hwnd, k);
    }
}
void nudgeVolume(Id id) { if (S.volume >= 0) setVolume(S.volume + (id == VolumeUp ? 2 : -2)); }

// A slow TV can take half a minute, and commands wait their turn: say so, or the click seems lost.
void sayIfWaiting() {
    if (engine.tv()->snapshot().casting) showToast(L"Waiting for the TV to answer. Your click is next.");
}

Hot hitTest(float x, float y, const std::vector<Hot>& from = hots) {
    for (auto i = from.rbegin(); i != from.rend(); ++i) if (in(i->r, x, y)) return *i;
    return {{}, None, -1};
}
void click(const Hot& h) {
    if (h.id == Back || h.id == Forward || h.id == Play || h.id == Stop || h.id == Next) sayIfWaiting();
    SetTimer(hwnd, kBusyTimer, 800, nullptr);   // look again, in case the TV is slow to answer
    switch (h.id) {
        case ThemeBtn: engine.setTheme(dark ? "light" : "dark"); applyTheme(); break;
        case RemoteBtn: showPanel(Panel::Remote); break;
        case PickerBtn: openPicker(); break;
        case TvRow: pickTv(h.index); break;
        case TvForget: if (h.index < (int)TVs.size()) { engine.forget(TVs[h.index].id); refresh(); } break;
        case TvSearch: engine.search(); break;
        case InfoBtn: showPanel(Panel::Tv); break;
        case NerdSwitch: showNerd = !showNerd; engine.setShowNerd(showNerd); break;
        case DetailRow: { auto f = tvFacts(); if (h.index < (int)f.size()) copyText(toUtf8(f[h.index].second), false, (f[h.index].first + L" copied").c_str()); break; }
        case PanelClose: showPanel(Panel::None); break;
        case RemoteSwitch: toggleRemote(); break;
        case RemoteNewPin: remote.newPin(); showToast(L"New PIN set"); break;
        case CopyUrl: copyText(remoteUrl(), false, L"Address copied"); break;
        case CopyPin: copyText(remote.pin(), true, L"PIN copied"); break;
        case Reconnect: engine.search(); break;
        case Back: engine.tv()->seekBy(-15); break;
        case Forward: engine.tv()->seekBy(15); break;
        case Play: engine.tv()->playPause(); break;
        case Stop: engine.tv()->stopPlayback(); break;
        case Next: engine.tv()->next(); break;
        case TimeBtn: showRemaining = !showRemaining; engine.setShowRemaining(showRemaining); break;
        case Mute: engine.tv()->setMute(!S.mute); break;
        case CastBtn: castField(); break;
        case Up: goUp(); break;
        case Refresh: openDir(L.path); break;
        case FileRow: select(h.index); if (h.index < (int)L.rows.size() && L.rows[h.index].dir) activate(h.index); break;
        case FileAdd: if (h.index < (int)L.rows.size()) { engine.tv()->enqueue({Item::from(L.rows[h.index].path)}); showToast(L"Added to queue"); } break;
        case QueueRemove: engine.tv()->removeQueued(h.index); break;
        case QueueClear: engine.tv()->clearQueue(); break;
        case AutoNext: engine.tv()->setAutoNext(!S.autoNext); break;
        case OpenApp: showMain(); break;
        case UpdateGet: openDownload(); break;
        case UpdateSkip: engine.skipUpdate(update); setUpdate(""); break;
        default: break;
    }
}
void dragVolumeTo(int v) { if (v != dragVolume) { dragVolume = v; engine.tv()->setVolume(v); } }
void drag(float x, float y) {
    if (pressed.id == SeekBar) dragSeek = seekAt(x);
    else if (pressed.id == Volume) dragVolumeTo(volumeAt(x));
    else if (pressed.id == FileScroll) {
        float h = scrollTrack.bottom - scrollTrack.top, total = L.rows.size() * kRowH;
        fileScroll = (y - dragOffset - scrollTrack.top) / (h - thumbH) * (total - h);
    } else return;
    redraw();
}
bool playKey(WPARAM k) {   // the keys that work in the mini player too
    switch (k) {
        case VK_SPACE: engine.tv()->playPause(); return true;
        case VK_LEFT: engine.tv()->seekBy(-15); return true;
        case VK_RIGHT: engine.tv()->seekBy(15); return true;
        case VK_HOME: engine.tv()->seekTo(0); return true;
        case 'M': engine.tv()->setMute(!S.mute); return true;
        case 'N': engine.tv()->next(); return true;
        case VK_OEM_PLUS: case VK_ADD: nudgeVolume(VolumeUp); return true;
        case VK_OEM_MINUS: case VK_SUBTRACT: nudgeVolume(VolumeDown); return true;
    }
    return false;
}
void key(WPARAM k) {
    if (panel == Panel::Picker) {
        if (k == VK_UP || k == VK_DOWN) { pickerRow = std::clamp(pickerRow + (k == VK_UP ? -1 : 1), 0, (int)TVs.size() - 1); redraw(); }
        if (k == VK_RETURN) return pickTv(pickerRow);
    }
    if (panel != Panel::None) { if (k == VK_ESCAPE) showPanel(Panel::None); return; }
    int page = std::max(1, (int)((fileArea.bottom - fileArea.top) / kRowH) - 1);
    if (GetKeyState(VK_CONTROL) < 0) {
        if (k == 'V') { SetFocus(edit); SendMessageW(edit, EM_SETSEL, 0, -1); SendMessageW(edit, WM_PASTE, 0, 0); }
        return;
    }
    if (playKey(k)) return;
    switch (k) {
        case VK_UP: select(selected - 1); break;
        case VK_DOWN: select(selected + 1); break;
        case VK_PRIOR: select(selected - page); break;
        case VK_NEXT: select(selected + page); break;
        case VK_RETURN: activate(selected); break;
        case VK_BACK: goUp(); break;
        case VK_TAB: SetFocus(edit); break;
        case VK_F5: openDir(L.path); break;
        case 'T': openPicker(); break;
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

// The mini player, which also owns the icon beside the clock.
LRESULT CALLBACK miniProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    static ULONGLONG hiddenAt = 0;
    static bool wasOpen = false;
    float x = GET_X_LPARAM(l) / mini.scale, y = GET_Y_LPARAM(l) / mini.scale;
    if (m == taskbarCreated) {   // Explorer restarted, and forgot the icon
        addTray();
        if (!trayOk && !IsWindowVisible(hwnd)) showMain();
        return 0;
    }
    switch (m) {
    case WM_PAINT: paintMini(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED: return 0;   // showMini() sets the size
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && IsWindowVisible(h)) { hiddenAt = GetTickCount64(); hideMini(); }
        break;   // Windows then gives it the keyboard
    case WM_TRAY:
        switch (LOWORD(l)) {
        // Pressing the icon has already taken the focus, and so closed the player: then don't open it again.
        case WM_LBUTTONDOWN: wasOpen = IsWindowVisible(h) || GetTickCount64() - hiddenAt < 300; break;
        case NIN_SELECT: if (wasOpen) hideMini(); else showMini(); wasOpen = false; break;
        case NIN_KEYSELECT: showMini(); break;
        case NIN_BALLOONUSERCLICK: showMain(); break;
        case WM_CONTEXTMENU: {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, CmdOpen, L"Open MediaCast");
            AppendMenuW(menu, MF_STRING, CmdExit, L"Exit");
            SetMenuDefaultItem(menu, CmdOpen, FALSE);
            SetForegroundWindow(h);   // or the menu would not close on a click elsewhere
            int c = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, GET_X_LPARAM(w), GET_Y_LPARAM(w), 0, h, nullptr);
            DestroyMenu(menu);
            PostMessageW(h, WM_NULL, 0, 0);
            if (c) PostMessageW(hwnd, WM_COMMAND, c, 0);
        }
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (mini.pressed.id == SeekBar) { dragSeek = seekAt(x, mini.seek); redraw(); }
        if (mini.pressed.id == Volume) { dragVolumeTo(volumeAt(x, mini.vol)); redraw(); }
        Hot n = hitTest(x, y, mini.hots);
        if (n.id != mini.hover.id || n.index != mini.hover.index) { mini.hover = n; redraw(); }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: mini.hover = {{}, None, -1}; redraw(); return 0;
    case WM_LBUTTONDOWN:
        mini.pressed = mini.hover = hitTest(x, y, mini.hots);
        if (mini.pressed.id) SetCapture(h);
        if (mini.pressed.id == SeekBar) dragSeek = seekAt(x, mini.seek);
        if (mini.pressed.id == Volume) dragVolumeTo(volumeAt(x, mini.vol));
        if (mini.pressed.id == VolumeUp || mini.pressed.id == VolumeDown) { nudgeVolume(mini.pressed.id); SetTimer(h, kHoldTimer, 400, nullptr); }
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        Hot p = mini.pressed, n = hitTest(x, y, mini.hots);
        if (dragSeek >= 0) { sayIfWaiting(); S.pos = dragSeek; engine.tv()->seekTo(dragSeek); }
        if (dragVolume >= 0) S.volume = dragVolume;
        ReleaseCapture();
        if (p.id && p.id == n.id && p.index == n.index) {
            if (p.id == PickerBtn) toggleMiniPicker();
            else if (p.id == TvRow) pickMiniTv(p.index);
            else click(p);
        }
        redraw();
        return 0;
    }
    case WM_CAPTURECHANGED: KillTimer(h, kHoldTimer); mini.pressed = {{}, None, -1}; dragSeek = dragVolume = -1; redraw(); return 0;
    case WM_TIMER:
        if (mini.hover.id == mini.pressed.id) nudgeVolume(mini.pressed.id);
        SetTimer(h, kHoldTimer, 90, nullptr);
        return 0;
    case WM_MOUSEWHEEL:
        if (miniPicking) { pickerRow = std::clamp(pickerRow - GET_WHEEL_DELTA_WPARAM(w) / 120, 0, (int)TVs.size() - 1); redraw(); }
        else if (S.volume >= 0) setVolume(S.volume + GET_WHEEL_DELTA_WPARAM(w) / 60);
        return 0;
    case WM_KEYDOWN:
        if (w == 'T' || (miniPicking && w == VK_ESCAPE)) toggleMiniPicker();
        else if (w == VK_ESCAPE) hideMini();
        else if (!miniPicking) playKey(w);
        else if (w == VK_UP || w == VK_DOWN) { pickerRow = std::clamp(pickerRow + (w == VK_UP ? -1 : 1), 0, (int)TVs.size() - 1); redraw(); }
        else if (w == VK_RETURN) pickMiniTv(pickerRow);
        return 0;
    case WM_CLOSE: hideMini(); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static const UINT taskbarButtonCreated = RegisterWindowMessageW(L"TaskbarButtonCreated");
    if (m == taskbarButtonCreated) { addThumbs(); return 0; }
    float x = GET_X_LPARAM(l) / scale, y = GET_Y_LPARAM(l) / scale - kTitle;
    switch (m) {
    case WM_PAINT: paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCCALCSIZE: {
        if (!w) break;
        // Keep Windows' side and bottom borders, but take over the title bar.
        auto& r = ((NCCALCSIZE_PARAMS*)l)->rgrc[0];
        LONG top = r.top;
        LRESULT res = DefWindowProcW(h, m, w, l);
        UINT dpi = GetDpiForWindow(h);
        r.top = top + (IsZoomed(h) ? GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi) : 0);
        return res;
    }
    case WM_NCHITTEST: {
        LRESULT res = DefWindowProcW(h, m, w, l);
        return res == HTCLIENT ? titleHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}) : res;
    }
    case WM_NCACTIVATE: windowActive = w; redraw(); return DefWindowProcW(h, m, w, -1);
    case WM_NCMOUSEMOVE: {
        WPARAM n = isCaptionButton(w) ? w : 0;
        if (n != capHover) { capHover = n; redraw(); }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_NONCLIENT, h, 0};
        TrackMouseEvent(&t);
        break;
    }
    case WM_NCMOUSELEAVE: capHover = capPressed = 0; redraw(); return 0;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (!isCaptionButton(w)) break;
        capHover = capPressed = w;
        redraw();
        return 0;
    case WM_NCLBUTTONUP: {
        if (!isCaptionButton(w)) break;
        bool same = capPressed == w;
        capPressed = 0;
        redraw();
        if (same) PostMessageW(h, WM_SYSCOMMAND, w == HTCLOSE ? SC_CLOSE : w == HTMINBUTTON ? SC_MINIMIZE : IsZoomed(h) ? SC_RESTORE : SC_MAXIMIZE, 0);
        return 0;
    }
    case WM_SIZE:
        if (rt) rt->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
        if (edit && w != SIZE_MINIMIZED) placeEdit();
        redraw();
        return 0;
    case WM_DPICHANGED: {
        scale = LOWORD(w) / 96.f;
        if (rt) rt->SetDpi(96 * scale, 96 * scale);
        logo.Reset();                   // drawn again at the new size
        splashLogo.Reset();
        makeEditFont();
        auto* r = (RECT*)l;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        placeEdit();
        return 0;
    }
    case WM_SETTINGCHANGE: if (l && !wcscmp((wchar_t*)l, L"ImmersiveColorSet")) { applyTheme(); if (taskbar) makeThumbIcons(); } return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)l)->ptMinTrackSize = {(LONG)(780 * scale), (LONG)(640 * scale)};
        return 0;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)w, gdi(T.text));
        SetBkColor((HDC)w, gdi(T.bg));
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
        endSplash();
        pressed = hover = hitTest(x, y);
        if (pressed.id) SetCapture(h);
        if (pressed.id == FileScroll) {
            float vh = scrollTrack.bottom - scrollTrack.top, total = L.rows.size() * kRowH;
            float ty = scrollTrack.top + (vh - thumbH) * fileScroll / (total - vh);
            dragOffset = y >= ty && y < ty + thumbH ? y - ty : thumbH / 2;
        }
        if (pressed.id == VolumeUp || pressed.id == VolumeDown) {   // acts at once, then repeats while held
            nudgeVolume(pressed.id);
            SetTimer(h, kHoldTimer, 400, nullptr);
        }
        drag(x, y);
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        Hot p = pressed, n = hitTest(x, y);
        if (dragSeek >= 0) { sayIfWaiting(); S.pos = dragSeek; engine.tv()->seekTo(dragSeek); }
        if (dragVolume >= 0) S.volume = dragVolume;
        ReleaseCapture();   // WM_CAPTURECHANGED then clears the drag state
        if (p.id && p.id == n.id && p.index == n.index) click(p);
        redraw();
        return 0;
    }
    case WM_CAPTURECHANGED: KillTimer(h, kHoldTimer); pressed = {{}, None, -1}; dragSeek = dragVolume = -1; redraw(); return 0;
    case WM_LBUTTONDBLCLK: {
        Hot n = hitTest(x, y);
        if (n.id == FileRow && n.index < (int)L.rows.size()) {
            // The first click of a pair on a folder has already opened it.
            if (!L.rows[n.index].dir && n.index == selected) activate(n.index);
        } else if (n.id == QueueRow) engine.tv()->playQueued(n.index);
        else return wndProc(h, WM_LBUTTONDOWN, w, l);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &p);
        float px = p.x / scale, py = p.y / scale - kTitle, d = -GET_WHEEL_DELTA_WPARAM(w) / 120.f * 3;
        if (panel != Panel::None) return 0;
        if (in(fileArea, px, py)) fileScroll += d * kRowH;
        else if (in(queueArea, px, py)) queueScroll += d * kQueueRowH;
        else if (hover.id == Volume && S.volume >= 0) setVolume(S.volume - (int)(d / 3 * 2));
        redraw();
        return 0;
    }
    case WM_KEYDOWN: endSplash(); key(w); return 0;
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
        browser.expand(v, in(layout().queue, p.x / scale, p.y / scale - kTitle));   // dropped on "Up next" = queue
        return 0;
    }
    case WM_FILES: {
        std::unique_ptr<FilesMsg> f((FilesMsg*)l);
        std::vector<Item> items;
        for (auto& p : f->files) if (f->files.size() == 1 || isUrl(p) || mimeFor(p)) items.push_back(Item::from(p));
        if (items.empty()) showToast(L"No media files there", Tone::Warning);
        else if (f->queueOnly) { showToast(L"Added to queue"); engine.tv()->enqueue(items); }
        else { S.casting = true; engine.tv()->castAll(items); redraw(); }
        return 0;
    }
    case WM_ENGINE: refresh(); redraw(); return 0;
    case WM_HOTKEY:
        if (w == VK_VOLUME_MUTE) engine.tv()->setMute(!S.mute);
        else nudgeVolume(w == VK_VOLUME_UP ? VolumeUp : VolumeDown);
        return 0;
    case WM_TOAST: { std::unique_ptr<std::wstring> s((std::wstring*)l); showToast(*s, (Tone)w); return 0; }
    case WM_UPDATE: gotUpdate(*std::unique_ptr<std::string>((std::string*)l)); return 0;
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
    case WM_TIMER:
        if (w == kSplashTimer) splashTick();
        if (w == kUpdateTimer) { KillTimer(h, kUpdateTimer); checkForUpdate(); }
        if (w == kHoldTimer) {
            if (hover.id == pressed.id) nudgeVolume(pressed.id);   // pauses while the pointer is off the button
            SetTimer(h, kHoldTimer, 90, nullptr);
        }
        if (w == kBusyTimer) { KillTimer(h, kBusyTimer); refresh(); redraw(); }
        if (w == kToastTimer) { KillTimer(h, kToastTimer); toast.clear(); redraw(); } return 0;
    case WM_CLOSE: hideToTray(); return 0;   // Exit in the tray menu quits
    case WM_COMMAND:
        if (l) break;   // from the text box
        switch (LOWORD(w)) {
            case CmdOpen: showMain(); break;
            case CmdExit: quitApp(); break;
            case CmdBack: sayIfWaiting(); engine.tv()->seekBy(-15); break;
            case CmdPlay: sayIfWaiting(); engine.tv()->playPause(); break;
            case CmdForward: sayIfWaiting(); engine.tv()->seekBy(15); break;
        }
        return 0;
    case WM_SHOWME: showMain(); return 0;
    case WM_DESTROY: {
        auto n = trayData(0);
        Shell_NotifyIconW(NIM_DELETE, &n);
        trayOk = false;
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
    bool pretend = argc >= 5 && !box.empty() && !wcscmp(argv[3], L"--update-from");   // a test copy asks nobody else
    if (pretend) updateFrom = toUtf8(argv[4]);
    LocalFree(argv);
    testBox = !box.empty();   // may run beside the real app, and stays off the network
    CreateMutexW(nullptr, FALSE, L"MediaCastNative");
    if (!testBox && GetLastError() == ERROR_ALREADY_EXISTS) {   // launched twice: show the open window
        if (HWND w = FindWindowW(L"MediaCastWindow", L"MediaCast")) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(w, WM_SHOWME, 0, 0);
        }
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
    engine.onMessage = [](const std::wstring& s, Tone t) { PostMessageW(hwnd, WM_TOAST, (WPARAM)t, (LPARAM) new std::wstring(s)); };
    browser.onListing = [](Listing* n) { PostMessageW(hwnd, WM_LISTING, 0, (LPARAM)n); };
    browser.onFiles = [](std::vector<std::wstring> v, bool q) { PostMessageW(hwnd, WM_FILES, 0, (LPARAM) new FilesMsg{std::move(v), q}); };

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
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = miniProc;
    wc.lpszClassName = L"MediaCastMini";
    RegisterClassExW(&wc);
    miniWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"MediaCast mini player", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, inst, nullptr);
    if (!miniWnd) return 1;
    scale = GetDpiForWindow(hwnd) / 96.f;
    edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, nullptr, inst, nullptr);
    SendMessageW(edit, EM_LIMITTEXT, 32767, 0);
    SendMessageW(edit, EM_SETCUEBANNER, TRUE, (LPARAM)L"File path or https:// link");
    SetWindowSubclass(edit, editProc, 1, 0);
    makeEditFont();

    engine.start(exeDir() + L"\\mediacast.ini", box);
    refresh();
    showRemaining = engine.showRemaining();
    showNerd = engine.showNerd();
    applyTheme();
    int x, y, w, h;
    engine.windowRect(x, y, w, h);
    RECT want{x, y, x + w, y + h};
    if (w > 0 && h > 0 && MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER);
    else SetWindowPos(hwnd, nullptr, 0, 0, (int)(1000 * scale), (int)(680 * scale), SWP_NOZORDER | SWP_NOMOVE);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);   // apply our title bar
    placeEdit();
    addTray();
    startSplash();
    ShowWindow(hwnd, show);
    SetFocus(hwnd);
    if (engine.remote().on && !remote.start(testBox)) showToast(L"Could not start the phone remote", Tone::Error);
    if ((!testBox || pretend) && engine.checkUpdates()) SetTimer(hwnd, kUpdateTimer, 2000, nullptr);   // after the first rush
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

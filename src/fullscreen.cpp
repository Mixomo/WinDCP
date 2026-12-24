#include "fullscreen.h"
#include "dcp_player.h"
#include "util.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <algorithm>
#include <cmath>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "fluent.h"

#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace fullscreen {
namespace {
HWND g_wnd = nullptr;
std::vector<uint8_t> g_bgra;
int g_w = 0, g_h = 0;
std::vector<SubLine> g_lines;
bool g_playPause = false;
// controls that fade in when the mouse goes to the bottom of the screen
double g_position = 0.0, g_seek = -1.0;
bool g_playing = false, g_dragging = false, g_volumeDrag = false;
float g_volume = 1.0f, g_newVolume = -1.0f;
std::wstring g_time;
int g_step = 0;
int g_alpha = 0;                 // 0..235
ULONGLONG g_wake = 0;            // the controls stay until this tick
POINT g_mouse{-1, -1};

struct Layout { RECT bar, line, back, play, fwd, window, speaker, volume; int unit; };

Layout Controls(const RECT& rc) {
    Layout l;
    const int cw = rc.right, ch = rc.bottom, u = std::max(36, ch / 22);
    l.unit = u;
    l.bar = {0, ch - u * 5 / 2, cw, ch};
    l.line = {u, l.bar.top + u / 4, cw - u, l.bar.top + u * 3 / 4};
    const int y = l.bar.top + u, mid = cw / 2;
    l.back = {mid - u * 2, y, mid - u, y + u};
    l.play = {mid - u * 3 / 4, y, mid + u * 3 / 4, y + u};
    l.fwd = {mid + u, y, mid + u * 2, y + u};
    l.window = {cw - u * 2, y, cw - u, y + u};
    l.volume = {l.window.left - u * 5, y, l.window.left - u, y + u};
    l.speaker = {l.volume.left - u, y, l.volume.left - u / 6, y + u};
    return l;
}

void Wake(HWND hwnd) {
    g_wake = GetTickCount64() + 2500;
    if (g_alpha == 0) { g_alpha = 40; InvalidateRect(hwnd, nullptr, FALSE); }
}

void Glyph(HDC dc, const RECT& r, wchar_t c, HFONT font) {
    HGDIOBJ old = SelectObject(dc, font);
    RECT box = r;
    DrawTextW(dc, &c, 1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
}

COLORREF Ref(const ImVec4& c) { return RGB((int)(c.x * 255), (int)(c.y * 255), (int)(c.z * 255)); }
Gdiplus::Color Plus(const ImVec4& c, int alpha = 255) { return Gdiplus::Color((BYTE)alpha, (BYTE)(c.x * 255), (BYTE)(c.y * 255), (BYTE)(c.z * 255)); }

void Round(Gdiplus::Graphics& g, const Gdiplus::Color& c, float x, float y, float w, float h, float r) {
    if (w <= 0) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    Gdiplus::GraphicsPath path;
    path.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    path.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    path.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    path.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    path.CloseFigure();
    Gdiplus::SolidBrush b(c);
    g.FillPath(&b, &path);
}

// The thin line with a round knob of the window's own sliders
void Slider(Gdiplus::Graphics& g, const RECT& r, double at, int u) {
    const float mid = (r.top + r.bottom) * 0.5f, t = std::max(1.5f, u / 22.0f), w = (float)(r.right - r.left);
    const float x = r.left + w * (float)std::clamp(at, 0.0, 1.0), knob = u * 0.14f;
    const ImVec4 white(1, 1, 1, 1);
    Round(g, Plus(white, 56), (float)r.left, mid - t, w, 2 * t, t);
    Round(g, Plus(fl::T.accent), (float)r.left, mid - t, x - r.left, 2 * t, t);
    Gdiplus::SolidBrush b(Plus(fl::T.accent));
    g.FillEllipse(&b, x - knob, mid - knob, 2 * knob, 2 * knob);
}

void DrawControls(HDC dc, const RECT& rc) {
    if (g_alpha <= 0) return;
    static ULONG_PTR token = 0;
    if (!token) { Gdiplus::GdiplusStartupInput in; Gdiplus::GdiplusStartup(&token, &in, nullptr); }
    const Layout l = Controls(rc);
    const int w = l.bar.right, h = l.bar.bottom - l.bar.top, u = l.unit;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    SetViewportOrgEx(mem, 0, -l.bar.top, nullptr);
    const ImVec4 ground = fl::T.dark ? fl::T.solidBg : ImVec4(0.125f, 0.125f, 0.125f, 1);
    HBRUSH back = CreateSolidBrush(Ref(ground));
    FillRect(mem, &l.bar, back);
    DeleteObject(back);
    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Slider(g, l.line, g_position, u);
        Slider(g, l.volume, g_volume, u);
        Round(g, Plus(fl::T.accent), (float)l.play.left, (float)l.play.top, (float)(l.play.right - l.play.left), (float)(l.play.bottom - l.play.top), u * 0.14f);
    }
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));
    const bool fluentIcons = GetFileAttributesW(L"C:\\Windows\\Fonts\\SegoeIcons.ttf") != INVALID_FILE_ATTRIBUTES;
    HFONT icons = CreateFontW(-u * 5 / 10, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, fluentIcons ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    HFONT text = CreateFontW(-u * 4 / 10, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
    Glyph(mem, l.back, 0xE892, icons);
    Glyph(mem, l.fwd, 0xE893, icons);
    Glyph(mem, l.window, 0xE73F, icons);   // back to the window
    Glyph(mem, l.speaker, g_volume > 0 ? 0xE767 : 0xE74F, icons);
    SetTextColor(mem, fl::T.dark ? RGB(0, 0, 0) : RGB(255, 255, 255));
    Glyph(mem, l.play, g_playing ? 0xE769 : 0xE768, icons);
    SetTextColor(mem, RGB(255, 255, 255));
    HGDIOBJ of = SelectObject(mem, text);
    RECT tc{u, l.play.top, l.back.left - u / 2, l.play.bottom};
    DrawTextW(mem, g_time.c_str(), (int)g_time.size(), &tc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(mem, of);
    DeleteObject(icons);
    DeleteObject(text);
    SetViewportOrgEx(mem, 0, 0, nullptr);
    BLENDFUNCTION bf{AC_SRC_OVER, 0, (BYTE)g_alpha, 0};
    AlphaBlend(dc, 0, l.bar.top, w, h, mem, 0, 0, w, h, bf);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void SeekTo(HWND hwnd, int x) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const Layout l = Controls(rc);
    g_seek = std::clamp((double)(x - l.line.left) / std::max(1L, l.line.right - l.line.left), 0.0, 1.0);
    g_position = g_seek;
    Wake(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void SetVolumeAt(HWND hwnd, int x) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const Layout l = Controls(rc);
    g_volume = std::clamp((float)(x - l.volume.left) / (float)std::max(1L, l.volume.right - l.volume.left), 0.0f, 1.0f);
    g_newVolume = g_volume;
    Wake(hwnd);
    InvalidateRect(hwnd, &l.bar, FALSE);
}

void Click(HWND hwnd, POINT p) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const Layout l = Controls(rc);
    RECT grab = l.line;
    InflateRect(&grab, 0, l.unit / 4);
    RECT vol = l.volume;
    InflateRect(&vol, l.unit / 6, 0);
    if (PtInRect(&grab, p)) { g_dragging = true; SetCapture(hwnd); SeekTo(hwnd, p.x); }
    else if (PtInRect(&vol, p)) { g_volumeDrag = true; SetCapture(hwnd); SetVolumeAt(hwnd, p.x); }
    else if (PtInRect(&l.play, p)) g_playPause = true;
    else if (PtInRect(&l.back, p)) --g_step;
    else if (PtInRect(&l.fwd, p)) ++g_step;
    else if (PtInRect(&l.window, p)) { DestroyWindow(hwnd); return; }
    Wake(hwnd);
}

void Paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int cw = rc.right, ch = rc.bottom;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
    HGDIOBJ old = SelectObject(mem, bmp);
    FillRect(mem, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
    if (g_w > 0 && g_h > 0) {
        const double k = std::min((double)cw / g_w, (double)ch / g_h);
        const int w = (int)(g_w * k), h = (int)(g_h * k), x = (cw - w) / 2, y = (ch - h) / 2;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = g_w;
        bi.bmiHeader.biHeight = -g_h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(mem, HALFTONE);
        SetBrushOrgEx(mem, 0, 0, nullptr);
        StretchDIBits(mem, x, y, w, h, 0, 0, g_w, g_h, g_bgra.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(mem, TRANSPARENT);
        for (const SubLine& l : g_lines) {
            const int px = std::max(8, (int)(h * l.size / 792.0));   // points of an 11 inch high screen
            HFONT f = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Arial");
            HGDIOBJ of = SelectObject(mem, f);
            const std::wstring t = Utf8ToWide(l.text);
            SIZE sz{};
            GetTextExtentPoint32W(mem, t.c_str(), (int)t.size(), &sz);
            int tx = x + (w - sz.cx) / 2 + (int)(w * l.hpos / 100.0);
            if (l.halign == 0) tx = x + (int)(w * l.hpos / 100.0);
            if (l.halign == 2) tx = x + w - sz.cx - (int)(w * l.hpos / 100.0);
            int ty = y + h - (int)(h * l.vpos / 100.0) - sz.cy;
            if (l.valign == 1) ty = y + (int)(h * l.vpos / 100.0);
            if (l.valign == 2) ty = y + h / 2 - sz.cy / 2 + (int)(h * l.vpos / 100.0);
            const int o = std::max(1, px / 18);
            SetTextColor(mem, RGB((l.effectRgb >> 16) & 255, (l.effectRgb >> 8) & 255, l.effectRgb & 255));
            if (l.effect == 1)
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy) TextOutW(mem, tx + dx * o, ty + dy * o, t.c_str(), (int)t.size());
            else if (l.effect == 2) TextOutW(mem, tx + o, ty + o, t.c_str(), (int)t.size());
            SetTextColor(mem, RGB((l.rgb >> 16) & 255, (l.rgb >> 8) & 255, l.rgb & 255));
            TextOutW(mem, tx, ty, t.c_str(), (int)t.size());
            SelectObject(mem, of);
            DeleteObject(f);
        }
    }
    DrawControls(mem, rc);
    BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: Paint(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) DestroyWindow(hwnd);
        if (wp == VK_SPACE) g_playPause = true;
        if (wp == VK_LEFT) --g_step;
        if (wp == VK_RIGHT) ++g_step;
        if (wp == VK_LEFT || wp == VK_RIGHT) Wake(hwnd);
        return 0;
    case WM_MOUSEMOVE: {
        const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (p.x == g_mouse.x && p.y == g_mouse.y) return 0;
        const bool first = g_mouse.x < 0;
        g_mouse = p;
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (g_dragging) SeekTo(hwnd, p.x);
        else if (g_volumeDrag) SetVolumeAt(hwnd, p.x);
        else if (!first && p.y > rc.bottom * 3 / 4) Wake(hwnd);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (g_alpha > 0) Click(hwnd, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        else Wake(hwnd);
        return 0;
    case WM_LBUTTONUP:
        if (g_dragging || g_volumeDrag) { g_dragging = g_volumeDrag = false; ReleaseCapture(); }
        return 0;
    case WM_SETCURSOR:
        SetCursor(g_alpha > 0 ? LoadCursorW(nullptr, IDC_ARROW) : nullptr);
        return TRUE;
    case WM_LBUTTONDBLCLK: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (g_alpha > 0 && p.y >= Controls(rc).bar.top) Click(hwnd, p);   // quick clicks on the controls
        else DestroyWindow(hwnd);
        return 0;
    }
    case WM_TIMER: {   // Esc also leaves while another window of the app has the keyboard
        DWORD owner = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &owner);
        if (owner == GetCurrentProcessId() && (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) { DestroyWindow(hwnd); return 0; }
        RECT rc;
        GetClientRect(hwnd, &rc);
        const bool stay = g_dragging || g_volumeDrag || GetTickCount64() < g_wake || (g_alpha > 0 && g_mouse.y >= Controls(rc).bar.top);
        const int next = stay ? std::min(235, g_alpha > 0 ? g_alpha + 45 : 0) : std::max(0, g_alpha - 25);
        if (next != g_alpha) {   // fade in and out
            g_alpha = next;
            const RECT bar = Controls(rc).bar;
            InvalidateRect(hwnd, &bar, FALSE);
            if (g_alpha == 0) SetCursor(nullptr);
        }
        return 0;
    }
    case WM_ACTIVATEAPP:   // with one screen it must not stay over other programs
        if (!wp && GetSystemMetrics(SM_CMONITORS) == 1) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: g_wnd = nullptr; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL CALLBACK AddMonitor(HMONITOR mon, HDC, LPRECT, LPARAM p) {
    auto& out = *reinterpret_cast<std::vector<Monitor>*>(p);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        Monitor m;
        m.x = mi.rcMonitor.left;
        m.y = mi.rcMonitor.top;
        m.w = mi.rcMonitor.right - mi.rcMonitor.left;
        m.h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        m.name = std::to_string(out.size() + 1) + ": " + std::to_string(m.w) + "x" + std::to_string(m.h) + ((mi.dwFlags & MONITORINFOF_PRIMARY) ? " *" : "");
        out.push_back(m);
    }
    return TRUE;
}
}

std::vector<Monitor> Monitors() {
    std::vector<Monitor> m;
    EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(&m));
    return m;
}

int OtherMonitor(const std::vector<Monitor>& m, void* mainWindow) {
    MONITORINFO mi{sizeof(mi)};
    if (mainWindow && GetMonitorInfoW(MonitorFromWindow((HWND)mainWindow, MONITOR_DEFAULTTONEAREST), &mi))
        for (size_t i = 0; i < m.size(); ++i)
            if (m[i].x != mi.rcMonitor.left || m[i].y != mi.rcMonitor.top) return (int)i;
    return 0;
}

bool Open(const Monitor& m) {
    Close();
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = nullptr;   // no pointer over the picture
        wc.lpszClassName = L"WinDCPFullScreen";
        registered = RegisterClassExW(&wc) != 0;
    }
    g_lines.clear();
    g_playPause = false;
    g_step = 0; g_seek = -1.0; g_alpha = 0; g_wake = 0; g_dragging = false; g_volumeDrag = false; g_newVolume = -1.0f; g_mouse = {-1, -1};
    g_wnd = CreateWindowExW(WS_EX_TOPMOST, L"WinDCPFullScreen", L"WinDCP - player", WS_POPUP, m.x, m.y, m.w, m.h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_wnd) return false;
    ShowWindow(g_wnd, SW_SHOW);
    SetForegroundWindow(g_wnd);
    SetFocus(g_wnd);
    SetTimer(g_wnd, 1, 30, nullptr);
    return true;
}

void Close() { if (g_wnd) DestroyWindow(g_wnd); }
bool IsOpen() { return g_wnd != nullptr; }

void Show(const std::vector<uint8_t>& rgba, int w, int h, const std::vector<SubCue>* cues, int64_t frame) {
    if (!g_wnd) return;
    if (w > 0 && h > 0 && rgba.size() >= (size_t)w * h * 4) {
        g_w = w;
        g_h = h;
        g_bgra.resize((size_t)w * h * 4);
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            g_bgra[i * 4] = rgba[i * 4 + 2];
            g_bgra[i * 4 + 1] = rgba[i * 4 + 1];
            g_bgra[i * 4 + 2] = rgba[i * 4];
            g_bgra[i * 4 + 3] = 255;
        }
    }
    g_lines.clear();
    if (cues)
        for (const SubCue& c : *cues)
            if (frame >= c.in && frame < c.out) g_lines.insert(g_lines.end(), c.lines.begin(), c.lines.end());
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void Transport(double position, bool playing, const std::string& timecode, float volume) {
    if (!g_wnd || g_dragging) return;
    const std::wstring t = Utf8ToWide(timecode);
    const bool changed = volume != g_volume || playing != g_playing || t != g_time || std::fabs(position - g_position) > 1e-6;
    g_position = position;
    if (!g_volumeDrag) g_volume = volume;
    g_playing = playing;
    g_time = t;
    if (changed && g_alpha > 0) {
        RECT rc;
        GetClientRect(g_wnd, &rc);
        const RECT bar = Controls(rc).bar;
        InvalidateRect(g_wnd, &bar, FALSE);
    }
}

int TakeStep() {
    const int v = g_step;
    g_step = 0;
    return v;
}

double TakeSeek() {
    const double v = g_seek;
    g_seek = -1.0;
    return v;
}

float TakeVolume() {
    const float v = g_newVolume;
    g_newVolume = -1.0f;
    return v;
}

bool TakePlayPause() {
    const bool v = g_playPause;
    g_playPause = false;
    return v;
}
}

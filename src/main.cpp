// WinDCP host: Win32 window, Direct3D 11 device and Dear ImGui render loop.
#include <windows.h>
#include <filesystem>
#include <d3d11.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellscalingapi.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "conversion_job.h"
#include "fluent.h"
#include "audio_tools.h"
#include "crypto_dcp.h"
#include "dcp_tools.h"
#include "dcp_player.h"
#include "scope.h"
#include "live_preview.h"
#include <algorithm>
#include "preview.h"
#include "project.h"
#include "verify.h"
#include "settings.h"
#include "i18n.h"
#include "tips.h"
#include "layout_check.h"
#include "ui.h"
#include "util.h"

#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include <sstream>
#include <string>
#include <vector>
#include <shellapi.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "shcore.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_resizeW = 0, g_resizeH = 0;
bool g_pendingDpi = false;
int g_dpiPx = 96;

void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}

void CleanupRenderTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

bool CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1,
                                               D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1,
                                           D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
    }
    if (FAILED(hr)) return false;
    CreateRenderTarget();
    return true;
}

void CleanupDevice() {
    CleanupRenderTarget();
    if (g_swapChain) { g_swapChain->Release(); g_swapChain = nullptr; }
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

// Dark interface with a light-blue accent (Windows dark-mode accent #60CDFF).
void ApplyWinDcpTheme() {
    fl::Theme& T = fl::T;
    T.dark = true;
    T.mica = false;
    T.accent = ImVec4(0.376f, 0.804f, 1.000f, 1);
    T.accentHover = ImVec4(0.459f, 0.839f, 1.000f, 1);
    T.accentActive = ImVec4(0.290f, 0.745f, 0.960f, 1);
    T.accentText = ImVec4(0.000f, 0.000f, 0.000f, 0.90f);
    T.text = ImVec4(1, 1, 1, 1);
    T.textDim = ImVec4(1, 1, 1, 0.78f);
    T.textFaint = ImVec4(1, 1, 1, 0.55f);
    T.card = ImVec4(1, 1, 1, 0.055f);
    T.cardBorder = ImVec4(0, 0, 0, 0.25f);
    T.control = ImVec4(1, 1, 1, 0.065f);
    T.controlHover = ImVec4(1, 1, 1, 0.095f);
    T.controlActive = ImVec4(1, 1, 1, 0.045f);
    T.stroke = ImVec4(1, 1, 1, 0.09f);
    T.solidBg = ImVec4(0.125f, 0.125f, 0.130f, 1);
    T.danger = ImVec4(1.00f, 0.42f, 0.40f, 1);
    T.success = ImVec4(0.42f, 0.80f, 0.45f, 1);
    T.warning = ImVec4(0.99f, 0.78f, 0.30f, 1);
}

// Dark window frame and title bar (Windows 10/11 immersive dark mode).
void DarkWindowFrame(HWND hwnd) {
    const BOOL on = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof(on));
    const COLORREF caption = RGB(32, 32, 32);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    const COLORREF text = RGB(240, 240, 240);
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof(text));
    const COLORREF border = RGB(32, 32, 32);
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
    // Make DWM repaint the non-client area with the new colours.
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    switch (msg) {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            g_resizeW = LOWORD(lParam);
            g_resizeH = HIWORD(lParam);
        }
        return 0;
    case WM_DPICHANGED: {
        g_dpiPx = HIWORD(wParam);
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hWnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        g_pendingDpi = true;
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
#if defined(WINDCP_PLAYER) || defined(WINDCP_VERIFIER)
    case WM_DROPFILES: {   // a DCP folder (or a file inside it) dropped on the window
        wchar_t path[1024] = L"";
        if (DragQueryFileW((HDROP)wParam, 0, path, 1024)) {
            std::wstring f = path;
            if (!(GetFileAttributesW(f.c_str()) & FILE_ATTRIBUTE_DIRECTORY)) f = f.substr(0, f.find_last_of(L'\\'));
            ui::OpenDcpOnStart(WideToUtf8(f).c_str(), false, false);
        }
        DragFinish((HDROP)wParam);
        return 0;
    }
#else
    case WM_DROPFILES: {
        const HDROP drop = (HDROP)wParam;
        std::vector<std::string> paths;
        const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; ++i) {
            std::wstring p((size_t)DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
            p.resize(DragQueryFileW(drop, i, p.data(), (UINT)p.size()));
            if (!p.empty()) paths.push_back(WideToUtf8(p));
        }
        DragFinish(drop);
        ui::DropFiles(paths);
        return 0;
    }
#endif
    case WM_CLOSE:
        if (!LayoutCheckActive() && !ui::ConfirmClose()) {   // the layout check closes by itself
            if (IsIconic(hWnd)) ShowWindow(hWnd, SW_RESTORE);
            SetForegroundWindow(hWnd);
            return 0;
        }
        ui::Shutdown();
        DestroyWindow(hWnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

} // namespace

void* PreviewUpload(const uint8_t* rgba, int w, int h) {
    if (!g_device || !rgba || w <= 0 || h <= 0) return nullptr;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = rgba;
    sd.SysMemPitch = (UINT)(w * 4);
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_device->CreateTexture2D(&d, &sd, &tex))) return nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    g_device->CreateShaderResourceView(tex, nullptr, &srv);
    tex->Release();
    return srv;
}

void* PlayerTextureCreate(int w, int h) {
    if (!g_device || w <= 0 || h <= 0) return nullptr;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_device->CreateTexture2D(&d, nullptr, &tex))) return nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    g_device->CreateShaderResourceView(tex, nullptr, &srv);
    tex->Release();
    return srv;
}

void PlayerTextureUpdate(void* texture, const uint8_t* rgba, int w, int h) {
    if (!texture || !rgba || !g_context) return;
    ID3D11ShaderResourceView* srv = static_cast<ID3D11ShaderResourceView*>(texture);
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    if (res) {
        g_context->UpdateSubresource(res, 0, nullptr, rgba, (UINT)(w * 4), 0);
        res->Release();
    }
    (void)h;
}

void PreviewRelease(void* texture) {
    if (texture) static_cast<ID3D11ShaderResourceView*>(texture)->Release();
}

// ---- Command line (no window): conversion, projects, batches, verification, tools ----------------------
//   WinDCP.exe --convert <input> <output folder> <title> <fps> <2k|4k> <flat|scope|full> [start end reel srt] [options]
//   WinDCP.exe --project <file.wdcp> [options]      WinDCP.exe --batch <list.txt>
//   WinDCP.exe --verify <dcp folder>                WinDCP.exe --digest <file>
//   WinDCP.exe --audio-analyze <file> [target LUFS]
// Loudness levelling: --level gentle|medium|strong [--level-per-channel] [--level-target LUFS] [--level-ceiling dBFS]
// Options: --interop --kind <name> --issuer <t> --creator <t> --annotation <t> --version-label <t>
//   --rating-agency <uri> --rating <label> --name <template> --dcnc --gain <dB> --delay <ms> --map a,b,c,d,e,f
//   --source-channels a,b,c,d,e,f[,g,h] (sources with more than 8 channels; 1-based, 0 = silence)
//   --range limited|full --colour 709|601 --crop l,r,t,b --autocrop --match-speed --sub-offset <s> --sub-size <pt>
//   --sub-colour RRGGBB --sub-pos <%> --sub-top --sub-italic --sub-lang <tag> --sub-font <file> --no-verify
//   --save-project <file.wdcp> --cpu-j2k --gpu-workers <n> --visual-weighting
static bool ApplyCliOptions(JobSettings& js, int argc, wchar_t** argv, int from, std::wstring& saveProject) {
    bool bad = false;   // an option without its value, or a value that is not a number where one is needed
    for (int i = from; i < argc && !bad; ++i) {
        const std::wstring o = argv[i];
        auto next = [&]() -> std::wstring {
            if (i + 1 < argc) return argv[++i];
            fprintf(stderr, "%ls needs a value\n", o.c_str());
            bad = true;
            return {};
        };
        auto number = [&]() -> double {
            const std::wstring v = next();
            wchar_t* stop = nullptr;
            const double d = wcstod(v.c_str(), &stop);
            if (!bad && (v.empty() || *stop)) { fprintf(stderr, "%ls needs a number, not \"%ls\"\n", o.c_str(), v.c_str()); bad = true; }
            return d;
        };
        if (o == L"--interop") js.standard = 1;
        else if (o == L"--smpte") js.standard = 0;
        else if (o == L"--kind") {
            int n = 0;
            const ContentKindInfo* k = ContentKinds(n);
            const std::string v = WideToUtf8(next());
            bool found = false;
            for (int j = 0; j < n; ++j) if (v == k[j].name) { js.contentKind = j; found = true; }
            if (!found) { fprintf(stderr, "unknown content kind: %s\n", v.c_str()); return false; }
        }
        else if (o == L"--issuer") js.issuer = WideToUtf8(next());
        else if (o == L"--creator") js.creator = WideToUtf8(next());
        else if (o == L"--annotation") js.annotation = WideToUtf8(next());
        else if (o == L"--version-label") js.contentVersion = WideToUtf8(next());
        else if (o == L"--rating-agency") js.ratingAgency = WideToUtf8(next());
        else if (o == L"--rating") js.ratingLabel = WideToUtf8(next());
        else if (o == L"--name") js.nameTemplate = WideToUtf8(next());
        else if (o == L"--dcnc") js.dcncName = true;
        else if (o == L"--gain") js.audio.gainDb = number();
        else if (o == L"--delay") js.audio.delayMs = number();
        else if (o == L"--source-channels") {   // which channel (1-based, 0 = silence) of a source with more than 8 feeds each bus channel
            int m[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            const int n = swscanf(next().c_str(), L"%d,%d,%d,%d,%d,%d,%d,%d", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7]);
            if (n != 6 && n != 8) { fprintf(stderr, "--source-channels needs 6 or 8 values\n"); return false; }
            for (int j = 0; j < 8; ++j) js.audio.pick[j] = m[j] - 1;
        }
        else if (o == L"--map") {
            int m[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
            const int n = swscanf(next().c_str(), L"%d,%d,%d,%d,%d,%d,%d,%d", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7]);
            if (n != 6 && n != 8) { fprintf(stderr, "--map needs 6 or 8 values\n"); return false; }
            for (int j = 0; j < 8; ++j) js.audio.map[j] = m[j];
            if (n == 8) js.audio.outChannels = 8;
        }
        else if (o == L"--audio-rate") {
            const int n = (int)number();
            if (n != 48000 && n != 96000) { fprintf(stderr, "--audio-rate must be 48000 or 96000\n"); return false; }
            js.audio.rate = n;
        }
        else if (o == L"--channels") {
            const int n = (int)number();
            if (n != 6 && n != 8) { fprintf(stderr, "--channels must be 6 (5.1) or 8 (7.1)\n"); return false; }
            js.audio.outChannels = n;
            static const int k71[8] = {0, 1, 2, 3, 6, 7, 4, 5};   // L R C LFE Lss Rss Lrs Rrs from FFmpeg's 7.1 order
            static const int k51[8] = {0, 1, 2, 3, 4, 5, -1, -1};
            for (int j = 0; j < 8; ++j) js.audio.map[j] = n == 8 ? k71[j] : k51[j];
        }
        else if (o == L"--level") {   // gentle | medium | strong
            const std::wstring v = next();
            js.audio.level = v == L"gentle" ? 1 : (v == L"medium" ? 2 : (v == L"strong" ? 3 : 0));
            if (!js.audio.level) { fprintf(stderr, "--level: gentle, medium or strong\n"); return false; }
        }
        else if (o == L"--level-per-channel") js.audio.levelPerChannel = true;
        else if (o == L"--level-target") js.audio.levelTarget = number();
        else if (o == L"--level-ceiling") js.audio.levelCeiling = number();
        else if (o == L"--upmix") js.audio.upmix = 1;
        else if (o == L"--mid-side") js.audio.upmix = 2;
        else if (o == L"--upmix-bands") js.audio.upmix = 3;
        else if (o == L"--upmix-delay") js.audio.upmix = 4;
        else if (o == L"--upmix-ltrt") js.audio.upmix = 5;
        else if (o == L"--upmix-freesurround") js.audio.upmix = 6;
        else if (o == L"--matrix") {   // OUT:SOURCE:DB;...  (0 L, 1 R, 2 C, 3 LFE, 4 Ls, 5 Rs; 7.1: 6 Lrs, 7 Rrs)
            if (!ParseAudioMatrix(WideToUtf8(next()), js.audio)) { fprintf(stderr, "--matrix needs OUT:SOURCE:DB;...\n"); return false; }
        }
        else if (o == L"--clip-timing") {   // INDEX:blackBefore,blackAfter,fadeIn,fadeOut (seconds; 0 = the input, give it after the --clip options)
            const std::wstring v = next();
            int i = -1;
            ClipTiming t;
            if (swscanf(v.c_str(), L"%d:%lf,%lf,%lf,%lf", &i, &t.blackBefore, &t.blackAfter, &t.fadeIn, &t.fadeOut) != 5 || i < 0 || i > (int)js.extraClips.size()) { fprintf(stderr, "--clip-timing needs INDEX:before,after,fadein,fadeout\n"); return false; }
            ClipTiming& dst = i == 0 ? js.timing : js.extraClips[(size_t)i - 1].timing;
            t.noPicture = dst.noPicture;
            t.fps = dst.fps;
            dst = t;
        }
        else if (o == L"--source-fps") {   // INDEX:RATE, that clip runs at RATE whatever the file says (after the --clip options)
            int i = -1;
            double rate = 0;
            if (swscanf(next().c_str(), L"%d:%lf", &i, &rate) != 2 || i < 0 || i > (int)js.extraClips.size() || rate <= 1.0 || rate > 240.0) { fprintf(stderr, "--source-fps needs INDEX:RATE\n"); return false; }
            (i == 0 ? js.timing : js.extraClips[(size_t)i - 1].timing).fps = rate;
        }
        else if (o == L"--ignore-video") {   // INDEX: that clip gives only sound and subtitles (give it after the --clip options)
            const int i = (int)number();
            if (i < 0 || i > (int)js.extraClips.size()) { fprintf(stderr, "--ignore-video: that clip does not exist\n"); return false; }
            (i == 0 ? js.timing : js.extraClips[(size_t)i - 1].timing).noPicture = true;
        }
        else if (o == L"--eye") { const std::wstring v = next(); js.eyeOnly = v == L"left" ? 1 : (v == L"right" ? 2 : 0);
            if (!js.eyeOnly) { fprintf(stderr, "--eye: left or right\n"); return false; } }
        else if (o == L"--sign-video") js.signVideo = WideToUtf8(next());   // sign language video for channel 15
        else if (o == L"--sign-language") js.signLanguage = WideToUtf8(next());
        else if (o == L"--no-resume") js.resume = false;
        else if (o == L"--repeat") js.repeat = std::max(1, (int)number());
        else if (o == L"--clip-look") {   // INDEX:crop=l,r,t,b;grade=b,c,s,g;gain=dB;filter=CHAIN   (INDEX 0 = the input, 1.. = the extra clips, in order)
            const std::wstring v = next();
            const size_t colon = v.find(L':');
            if (colon == std::wstring::npos) { fprintf(stderr, "--clip-look needs INDEX:settings\n"); return false; }
            const int idx = _wtoi(v.substr(0, colon).c_str());
            ClipLook* lk = idx == 0 ? &js.look : (idx - 1 < (int)js.extraClips.size() ? &js.extraClips[(size_t)idx - 1].look : nullptr);
            if (!lk) { fprintf(stderr, "--clip-look: clip %d does not exist (give --clip first)\n", idx); return false; }
            lk->use = true;
            std::wstringstream ws(v.substr(colon + 1));
            for (std::wstring part; std::getline(ws, part, L';');) {
                const size_t eq = part.find(L'=');
                if (eq == std::wstring::npos) continue;
                const std::wstring k = part.substr(0, eq), val = part.substr(eq + 1);
                if (k == L"crop") swscanf(val.c_str(), L"%d,%d,%d,%d", &lk->crop[0], &lk->crop[1], &lk->crop[2], &lk->crop[3]);
                else if (k == L"grade") swscanf(val.c_str(), L"%f,%f,%f,%f", &lk->brightness, &lk->contrast, &lk->saturation, &lk->gamma);
                else if (k == L"gain") lk->gainDb = _wtof(val.c_str());
                else if (k == L"filter") lk->filter = WideToUtf8(val);
            }
        }
        else if (o == L"--fade-in") js.fadeInSec = number();
        else if (o == L"--fade-out") js.fadeOutSec = number();
        else if (o == L"--video-bit-rate") js.maxMbps = number();
        else if (o == L"--burn-subtitles") js.burnSubtitles = true;
        else if (o == L"--right-eye") { js.rightEyePath = WideToUtf8(next()); js.stereo = 3; }
        else if (o == L"--stem") {   // CHANNEL|FILE[|GAIN_DB]: an extra audio file mixed into one DCP channel (0 L, 1 R, 2 C, 3 LFE, 4 Ls, 5 Rs, 6 HI, 7 VI-N, 10 Lrs, 11 Rrs)
            std::wstringstream ws(next());
            std::vector<std::wstring> p;
            for (std::wstring part; std::getline(ws, part, L'|');) p.push_back(part);
            if (p.size() < 2) { fprintf(stderr, "--stem needs CHANNEL|FILE[|GAIN_DB]\n"); return false; }
            JobSettings::Stem st;
            st.channel = _wtoi(p[0].c_str());
            st.path = WideToUtf8(p[1]);
            if (p.size() > 2) st.gainDb = _wtof(p[2].c_str());
            js.stems.push_back(st);
        }
        else if (o == L"--sub-extra") {   // LANG|FILE: a further subtitle language, delivered as a version file (VF)
            const std::wstring v = next();
            const size_t bar = v.find(L'|');
            if (bar == std::wstring::npos) { fprintf(stderr, "--sub-extra needs LANG|FILE\n"); return false; }
            JobSettings::ExtraSubtitle x;
            x.language = WideToUtf8(v.substr(0, bar));
            x.path = WideToUtf8(v.substr(bar + 1));
            js.extraSubtitles.push_back(x);
        }
        else if (o == L"--extra-cc") {   // LANG|FILE: a further closed caption track of the same composition
            const std::wstring v = next();
            const size_t bar = v.find(L'|');
            if (bar == std::wstring::npos) { fprintf(stderr, "--extra-cc needs LANG|FILE\n"); return false; }
            JobSettings::ExtraSubtitle x;
            x.language = WideToUtf8(v.substr(0, bar));
            x.path = WideToUtf8(v.substr(bar + 1));
            js.extraCaptions.push_back(x);
        }
        else if (o == L"--cc") js.captionPath = WideToUtf8(next());
        else if (o == L"--full-title") js.meta.fullTitle = WideToUtf8(next());
        else if (o == L"--title-lang") js.meta.titleLanguage = WideToUtf8(next());
        else if (o == L"--audio-lang") js.meta.audioLanguage = WideToUtf8(next());
        else if (o == L"--territory") js.meta.releaseTerritory = WideToUtf8(next());
        else if (o == L"--version-number") js.meta.versionNumber = (int)number();
        else if (o == L"--version-status") { const std::wstring v = next(); js.meta.versionStatus = v == L"temp" ? 1 : (v == L"pre" ? 2 : 0); }
        else if (o == L"--chain") js.meta.chain = WideToUtf8(next());
        else if (o == L"--distributor") js.meta.distributor = WideToUtf8(next());
        else if (o == L"--facility") js.meta.facility = WideToUtf8(next());
        else if (o == L"--studio") js.meta.studio = WideToUtf8(next());
        else if (o == L"--luminance") {   // VALUE[,fl|cd]
            const std::wstring v = next();
            js.meta.luminance = _wtof(v.c_str());
            js.meta.luminanceUnit = v.find(L"cd") != std::wstring::npos ? 1 : 0;
        }
        else if (o == L"--add-rating") {   // AGENCY|LABEL
            const std::string v = WideToUtf8(next());
            const size_t bar = v.find('|');
            if (bar == std::string::npos) { fprintf(stderr, "--add-rating needs AGENCY|LABEL\n"); return false; }
            js.meta.ratings.push_back({v.substr(0, bar), v.substr(bar + 1)});
        }
        else if (o == L"--alt-version") js.meta.altVersions.push_back(WideToUtf8(next()));
        else if (o == L"--red-band") js.meta.redBand = true;
        else if (o == L"--ocap") js.meta.openCaptions = true;
        else if (o == L"--2d-of-3d") js.meta.twoDOfThreeD = true;
        else if (o == L"--isdcf") js.dcncName = true;
        else if (o == L"--cc-track") js.captionStream = (int)number();
        else if (o == L"--cc-lang") js.captionLanguage = WideToUtf8(next());
        else if (o == L"--3d") { const std::wstring v = next(); js.stereo = v == L"sbs" ? 1 : (v == L"tb" ? 2 : (v == L"alt" ? 4 : 0));
            if (!js.stereo) { fprintf(stderr, "--3d: sbs, tb or alt\n"); return false; } }
        else if (o == L"--swap-eyes") js.swapEyes = true;
        else if (o == L"--scale") {   // fit | fill | stretch | zoom:PERCENT[:XPCT:YPCT]
            const std::wstring v = next();
            if (v == L"fit") js.pic.scaleMode = 0;
            else if (v == L"fill") js.pic.scaleMode = 1;
            else if (v == L"stretch") js.pic.scaleMode = 2;
            else if (v.compare(0, 5, L"zoom:") == 0) {
                js.pic.scaleMode = 3;
                float z = 100, x = 0, y = 0;
                swscanf(v.c_str() + 5, L"%f:%f:%f", &z, &x, &y);
                js.pic.zoomPct = z; js.pic.offsetXPct = x; js.pic.offsetYPct = y;
            } else { fprintf(stderr, "--scale: fit, fill, stretch or zoom:PERCENT[:X:Y]\n"); return false; }
        }
        else if (o == L"--ratio") js.pic.ratio = (float)number();
        else if (o == L"--in-gamma") {
            const std::wstring v = next();
            js.pic.inGamma = v == L"srgb" ? 1 : v == L"2.2" ? 2 : v == L"2.4" ? 3 : v == L"2.6" ? 4 : v == L"linear" ? 5 : v == L"cineon" ? 6 : v == L"709" ? 0 : -1;
            if (js.pic.inGamma < 0) { fprintf(stderr, "--in-gamma: 709, srgb, 2.2, 2.4, 2.6, linear or cineon\n"); return false; }
        }
        else if (o == L"--gamut") {
            const std::wstring v = next();
            js.pic.gamut = v == L"2020" ? 1 : v == L"p3" ? 2 : v == L"dcip3" ? 3 : v == L"sgamut3" ? 5 : v == L"709" ? 0 : -1;
            float* c = js.pic.primaries;   // or "rx,ry,gx,gy,bx,by,wx,wy"
            if (swscanf(v.c_str(), L"%f,%f,%f,%f,%f,%f,%f,%f", c, c + 1, c + 2, c + 3, c + 4, c + 5, c + 6, c + 7) == 8) js.pic.gamut = 4;
            if (js.pic.gamut < 0) { fprintf(stderr, "--gamut: 709, 2020, p3, dcip3, sgamut3 or rx,ry,gx,gy,bx,by,wx,wy\n"); return false; }
        }
        else if (o == L"--grade") {   // brightness,contrast,saturation,gamma
            float b = 0, c = 1, sa = 1, g = 1;
            swscanf(next().c_str(), L"%f,%f,%f,%f", &b, &c, &sa, &g);
            js.pic.brightness = b; js.pic.contrast = c; js.pic.saturation = sa; js.pic.gamma = g;
        }
        else if (o == L"--lut") js.lutPath = WideToUtf8(next());
        else if (o == L"--filter") js.videoFilter = WideToUtf8(next());
        else if (o == L"--audio-track") js.audio.stream = (int)number();
        else if (o == L"--sub-track") js.subtitleStream = (int)number();
        else if (o == L"--reel-at") {
            std::wstringstream ws(next());
            for (std::wstring part; std::getline(ws, part, L',');) if (!part.empty()) js.reelCuts.push_back(_wtof(part.c_str()));
        }
        else if (o == L"--reel-at-clips") js.reelAtClips = true;
        else if (o == L"--reel-at-chapters") js.reelAtChapters = true;
        else if (o == L"--clip") {   // PATH[|START|END]: one more clip after the input
            std::wstringstream ws(next());
            std::vector<std::wstring> p;
            for (std::wstring part; std::getline(ws, part, L'|');) p.push_back(part);
            if (p.empty()) { fprintf(stderr, "--clip needs a path\n"); return false; }
            ClipSettings c;
            c.path = WideToUtf8(p[0]);
            if (p.size() > 1) c.startSec = _wtof(p[1].c_str());
            if (p.size() > 2) c.endSec = _wtof(p[2].c_str());
            if (p.size() > 3) c.repeat = std::max(1, _wtoi(p[3].c_str()));
            js.extraClips.push_back(c);
        }
        else if (o == L"--range") js.rangeMode = next() == L"full" ? 2 : 1;
        else if (o == L"--colour" || o == L"--color") js.colourMode = next() == L"601" ? 2 : 1;
        else if (o == L"--crop") {
            if (swscanf(next().c_str(), L"%d,%d,%d,%d", &js.crop[0], &js.crop[1], &js.crop[2], &js.crop[3]) != 4) { fprintf(stderr, "--crop needs 4 values\n"); return false; }
        }
        else if (o == L"--autocrop") js.autoCrop = true;
        else if (o == L"--match-speed") js.matchSpeed = true;
        else if (o == L"--sub-offset") js.subOffsetSec = number();
        else if (o == L"--sub-size") js.subStyle.size = (int)number();
        else if (o == L"--sub-colour" || o == L"--sub-color") js.subStyle.rgb = (uint32_t)wcstoul(next().c_str(), nullptr, 16) & 0xFFFFFF;
        else if (o == L"--sub-pos") js.subStyle.vPosition = number();
        else if (o == L"--sub-top") js.subStyle.valign = 1;
        else if (o == L"--sub-italic") js.subStyle.italic = true;
        else if (o == L"--sub-effect") js.subStyle.effect = (int)number();
        else if (o == L"--sub-effect-colour") js.subStyle.effectRgb = (uint32_t)wcstoul(next().c_str(), nullptr, 16) & 0xFFFFFF;
        else if (o == L"--sub-middle") js.subStyle.valign = 2;
        else if (o == L"--sub-align") { const std::wstring a = next(); js.subStyle.halign = a == L"left" ? 0 : (a == L"right" ? 2 : 1); }
        else if (o == L"--sub-hpos") js.subStyle.hPosition = number();
        else if (o == L"--sub-spacing") js.subStyle.lineSpacing = number();
        else if (o == L"--sub-stretch") js.subStyle.stretch = number() / 100.0;
        else if (o == L"--sub-fade") { const std::wstring v = next(); js.subStyle.fadeIn = _wtof(v.c_str()); const size_t c = v.find(L','); js.subStyle.fadeOut = c == std::wstring::npos ? js.subStyle.fadeIn : _wtof(v.c_str() + c + 1); }
        else if (o == L"--dcp-key") js.dcpKey = WideToUtf8(next());   // _KEYS.txt, KDM or 32 hex digits, for encrypted DCP clips
        else if (o == L"--dcp-ov") js.dcpOv = WideToUtf8(next());   // original of a version-file clip
        else if (o == L"--burned-lang") js.burnedLanguage = WideToUtf8(next());
        else if (o == L"--sub-lang") js.subStyle.language = WideToUtf8(next());
        else if (o == L"--sub-font") js.subStyle.fontPath = next();
        else if (o == L"--no-verify") js.verifyAfter = false;
        else if (o == L"--no-cover-sheet") js.coverSheet = false;
        else if (o == L"--marker") {   // NAME=seconds, e.g. FFEC=5400.5
            const std::string v = WideToUtf8(next());
            const size_t eq = v.find('=');
            if (eq == std::string::npos) { fprintf(stderr, "--marker needs NAME=seconds\n"); return false; }
            js.markers.push_back({v.substr(0, eq), atof(v.c_str() + eq + 1)});
        }
        else if (o == L"--marker-note") {   // NAME=text, the AnnotationText of that marker
            const std::string v = WideToUtf8(next());
            const size_t eq = v.find('=');
            if (eq == std::string::npos) { fprintf(stderr, "--marker-note needs NAME=text\n"); return false; }
            js.markerNotes[v.substr(0, eq)] = v.substr(eq + 1);
        }
        else if (o == L"--gpu-workers") js.gpuWorkers = (int)number();
        else if (o == L"--cpu-j2k") js.cpuJ2k = true;
        else if (o == L"--visual-weighting") js.visualWeighting = true;
        else if (o == L"--cpu-decode") js.cpuDecode = true;
        else if (o == L"--encrypt") js.encrypt = true;
        else if (o == L"--files-by-title") js.filesByTitle = true;
        else if (o == L"--no-mca") js.noMca = true;
        else if (o == L"--cover-template") js.coverTemplate = WideToUtf8(next());
        else if (o == L"--clear-tracks") {   // with --encrypt: a comma list of picture, sound, text left unencrypted
            const std::wstring v = next();
            js.clearTracks = (v.find(L"picture") != std::wstring::npos ? 1 : 0) | (v.find(L"sound") != std::wstring::npos ? 2 : 0) | (v.find(L"text") != std::wstring::npos ? 4 : 0);
        }
        else if (o == L"--sign") js.sign = true;
        else if (o == L"--save-project") saveProject = next();
        else if (o == L"--output") js.outputRoot = next();
        else { fprintf(stderr, "unknown option: %ls\n", o.c_str()); return false; }
    }
    return !bad;
}

static int RunJob(const JobSettings& js) {
    ConversionJob job;
    if (!job.Start(js)) return 1;
    size_t cursor = 0;
    while (job.State() == JobState::Running) {
        for (auto& l : TakeLogLines(cursor, cursor)) printf("%s\n", l.c_str());
        fflush(stdout);
        Sleep(200);
    }
    job.Join();
    for (auto& l : TakeLogLines(cursor, cursor)) printf("%s\n", l.c_str());
    printf("RESULT: %s\n", job.State() == JobState::Done ? "OK" : "FAILED");
    fflush(stdout);
    return job.State() == JobState::Done ? 0 : 1;
}

static int RunCli(int argc, wchar_t** argv) {
    if (argc < 8) {
        fprintf(stderr, "usage: WinDCP --convert <input> <output folder> <title> <fps> <2k|4k> <flat|scope|full> [start end reel srt] [options]\n");
        return 2;
    }
    JobSettings js;
    js.input = WideToUtf8(argv[2]);
    js.outputRoot = argv[3];
    js.title = WideToUtf8(argv[4]);
    js.frameRate = _wtoi(argv[5]);
    js.is4k = _wcsicmp(argv[6], L"4k") == 0;
    const std::wstring c = argv[7];
    if ((!js.is4k && _wcsicmp(argv[6], L"2k") != 0) || (c != L"flat" && c != L"scope" && c != L"full")) {
        fprintf(stderr, "the resolution is 2k or 4k and the container flat, scope or full\n");
        return 2;
    }
    js.container = c == L"scope" ? 1 : (c == L"full" ? 2 : 0);
    int i = 8;
    auto positional = [&]() { return i < argc && wcsncmp(argv[i], L"--", 2) != 0; };
    // start, end and reel length: something that is not a number here is a mistake, not a zero
    for (double* value : {&js.startSec, &js.endSec, &js.reelSeconds}) {
        if (!positional()) break;
        wchar_t* stop = nullptr;
        *value = wcstod(argv[i], &stop);
        if (stop == argv[i] || *stop) { fprintf(stderr, "not a number of seconds: %ls (the order is: start end reel-length subtitle)\n", argv[i]); return 2; }
        ++i;
    }
    if (positional()) js.subtitlePath = WideToUtf8(argv[i++]);
    std::wstring save;
    if (!ApplyCliOptions(js, argc, argv, i, save)) return 2;
    if (!save.empty()) { std::string e; if (!SaveProject(save, js, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; } }
    return RunJob(js);
}

static int RunProjectCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --project <file.wdcp> [options]\n"); return 2; }
    JobSettings js;
    std::string e;
    if (!LoadProject(argv[2], js, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    std::wstring save;
    if (!ApplyCliOptions(js, argc, argv, 3, save)) return 2;
    if (!save.empty() && !SaveProject(save, js, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return RunJob(js);
}

static int RunBatchCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --batch <list.txt>\n"); return 2; }
    std::vector<std::wstring> projects;
    std::string e;
    if (!LoadBatchList(argv[2], projects, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    int failed = 0;
    for (size_t k = 0; k < projects.size(); ++k) {
        printf("=== Batch %zu/%zu: %ls\n", k + 1, projects.size(), projects[k].c_str());
        JobSettings js;
        if (!LoadProject(projects[k], js, e)) { printf("RESULT: FAILED (%s)\n", e.c_str()); ++failed; continue; }
        if (RunJob(js) != 0) ++failed;
    }
    printf("BATCH: %zu job(s), %d failed\n", projects.size(), failed);
    fflush(stdout);
    return failed ? 1 : 0;
}

static int RunVerifyCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --verify <dcp folder> [--lang es|en]\n"); return 2; }
    if (argc > 4 && !_wcsicmp(argv[3], L"--lang")) SetLang(_wcsicmp(argv[4], L"es") ? Lang::En : Lang::Es);
    const VerifyResult r = VerifyDcp(argv[2], [](const std::string& l) { printf("%s\n", l.c_str()); fflush(stdout); });
    return r.Ok() ? 0 : 1;
}

// WinDCP.exe --kdm <dcp folder> <recipient certificate> <from> <to> [--out file] [--no-picture-mark] [--no-audio-mark]
static int RunKdmCli(int argc, wchar_t** argv) {
    if (argc < 6) {
        fprintf(stderr, "usage: WinDCP --kdm <dcp folder> <recipient certificate .pem/.cer> <from YYYY-MM-DD[THH:MM]> <to> [--out file] [--no-picture-mark] [--no-audio-mark]\n");
        return 2;
    }
    std::wstring out;
    bool pic = true, aud = true;
    int tz = 0;
    KdmOptions kopt;
    for (int i = 6; i < argc; ++i) {
        const std::wstring o = argv[i];
        if (o == L"--out" && i + 1 < argc) out = argv[++i];
        else if (o == L"--no-picture-mark") pic = false;
        else if (o == L"--no-audio-mark") aud = false;
        else if (o == L"--formulation" && i + 1 < argc) {
            const std::wstring f = argv[++i];
            kopt.formulation = f == L"modified-transitional-1" ? 0 : f == L"multiple-modified-transitional-1" ? 1 : f == L"dci-any" ? 2 : f == L"dci-specific" ? 3 : -1;
            if (kopt.formulation < 0) { fprintf(stderr, "bad --formulation\n"); return 2; }
        }
        else if (o == L"--trusted-device" && i + 1 < argc) kopt.trusted.push_back(argv[++i]);
        else if (o == L"--name" && i + 1 < argc) kopt.nameTemplate = WideToUtf8(argv[++i]);
        else if (o == L"--cinema" && i + 1 < argc) kopt.cinema = WideToUtf8(argv[++i]);
        else if (o == L"--screen" && i + 1 < argc) kopt.screen = WideToUtf8(argv[++i]);
        else if (o == L"--tz" && i + 1 < argc) { if (!ParseUtcOffset(WideToUtf8(argv[++i]), tz)) { fprintf(stderr, "bad --tz (use +02:00, -0330, UTC+5:45)\n"); return 2; } }
        else { fprintf(stderr, "unknown option: %ls\n", o.c_str()); return 2; }
    }
    SetKdmOptions(kopt);
    std::string info, err;
    if (!CreateKdmForDcp(argv[2], argv[3], WideToUtf8(argv[4]), WideToUtf8(argv[5]), pic, aud, out, info, err, tz)) {
        fprintf(stderr, "KDM failed: %s\n", err.c_str());
        return 1;
    }
    printf("%s\nKDM written: %ls\n", info.c_str(), out.c_str());
    return 0;
}

// WinDCP.exe --dkdm <dcp folder> [--out file]: a KDM addressed to WinDCP's own certificate (keys kept for later).
static int RunDkdmCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --dkdm <dcp folder> [--out file]\n"); return 2; }
    std::wstring out;
    for (int i = 3; i < argc; ++i) { if (std::wstring(argv[i]) == L"--out" && i + 1 < argc) out = argv[++i]; else { fprintf(stderr, "unknown option: %ls\n", argv[i]); return 2; } }
    std::string info, err;
    if (!CreateDkdmForDcp(argv[2], out, info, err)) { fprintf(stderr, "DKDM failed: %s\n", err.c_str()); return 1; }
    printf("%s\nDKDM written: %ls\n", info.c_str(), out.c_str());
    return 0;
}

// WinDCP.exe --kdm-from-dkdm <dkdm.xml> <recipient certificate> <from> <to> [--out file] [--tz +02:00] [--no-picture-mark] [--no-audio-mark]
static int RunKdmFromDkdmCli(int argc, wchar_t** argv) {
    if (argc < 6) { fprintf(stderr, "usage: WinDCP --kdm-from-dkdm <dkdm.xml> <recipient certificate> <from> <to> [--out file] [--tz +02:00] [--no-picture-mark] [--no-audio-mark]\n"); return 2; }
    std::wstring out;
    bool pic = true, aud = true;
    int tz = 0;
    for (int i = 6; i < argc; ++i) {
        const std::wstring o = argv[i];
        if (o == L"--out" && i + 1 < argc) out = argv[++i];
        else if (o == L"--no-picture-mark") pic = false;
        else if (o == L"--no-audio-mark") aud = false;
        else if (o == L"--tz" && i + 1 < argc) { if (!ParseUtcOffset(WideToUtf8(argv[++i]), tz)) { fprintf(stderr, "bad --tz\n"); return 2; } }
        else { fprintf(stderr, "unknown option: %ls\n", o.c_str()); return 2; }
    }
    std::string info, err;
    if (!CreateKdmFromDkdm(argv[2], argv[3], WideToUtf8(argv[4]), WideToUtf8(argv[5]), pic, aud, out, info, err, tz)) { fprintf(stderr, "KDM failed: %s\n", err.c_str()); return 1; }
    printf("%s\nKDM written: %ls\n", info.c_str(), out.c_str());
    return 0;
}

// WinDCP.exe --export-cert <out.pem>: the certificate others need to make a KDM for this WinDCP.
static int RunExportCertCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --export-cert <out.pem>\n"); return 2; }
    Signer s;
    std::string err;
    if (!LoadOrCreateSigner(s, false, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (!CopyFileW((SignerFolder() + L"\\leaf.pem").c_str(), argv[2], FALSE)) { fprintf(stderr, "cannot write the certificate\n"); return 1; }
    printf("Certificate of %s written to %ls\n", s.leaf.subject.c_str(), argv[2]);
    return 0;
}

// WinDCP.exe --report <dcp folder> <out.html>: verification report with the picture bit rate.
static int RunReportCli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --report <dcp folder> <out.html> [--lang es|en]\n"); return 2; }
    if (argc > 5 && !_wcsicmp(argv[4], L"--lang")) SetLang(_wcsicmp(argv[5], L"es") ? Lang::En : Lang::Es);
    std::string err;
    {   // a report written into the package would be a file its ASSETMAP does not list
        std::error_code ec;
        const std::filesystem::path dcp = std::filesystem::weakly_canonical(argv[2], ec), out = std::filesystem::weakly_canonical(argv[3], ec);
        if (out.parent_path() == dcp) { fprintf(stderr, "the report cannot be written inside the DCP\n"); return 2; }
    }
    if (!WriteVerifyReport(argv[2], argv[3], err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    printf("Report written: %ls\n", argv[3]);
    return 0;
}

// WinDCP.exe --make-certs [--renew]: shows (and when needed creates) the signer certificate chain.
static int RunCertsCli(int argc, wchar_t** argv) {
    Signer s;
    std::string err;
    const bool renew = argc > 2 && _wcsicmp(argv[2], L"--renew") == 0;
    if (!LoadOrCreateSigner(s, renew, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    printf("Signer certificates in %ls\nLeaf:         %s\nIntermediate: %s\nRoot:         %s\nThumbprint (leaf): %s\n",
           SignerFolder().c_str(), s.leaf.subject.c_str(), s.intermediate.subject.c_str(), s.root.subject.c_str(), s.leaf.thumbprint.c_str());
    return 0;
}

// WinDCP.exe --player-test <dcp folder> <frame> <reduce 0|1|2> <out.raw>: decodes one frame with the player (RGBA dump, "WDPV" header).
static int RunPlayerTestCli(int argc, wchar_t** argv) {
    if (argc < 6) { fprintf(stderr, "usage: WinDCP --player-test <dcp folder> <frame> <reduce> <out.raw>\n"); return 2; }
    DcpPlayer p;
    std::string err;
    const bool cpu = argc > 6 && _wcsicmp(argv[6], L"cpu") == 0;   // otherwise argument 6 is a KDM, 7 the OV folder
    if (!p.Open(argv[2], err, !cpu && argc > 6 ? argv[6] : L"", argc > 7 ? argv[7] : L"")) { fprintf(stderr, "open failed: %s\n", err.c_str()); return 1; }
    if (cpu) p.SetUseGpu(false);
    const PlayerInfo& in = p.Info();
    printf("[%s] %s | %s | %dx%d %d fps | %lld frames | %d reel(s) | sound %d ch | subtitles %s | encrypted %s\n", in.backend.c_str(), in.title.c_str(), in.standard.c_str(), in.width, in.height,
           in.fps, (long long)in.frames, in.reels, in.soundChannels, in.hasSubtitles ? "yes" : "no", in.encrypted ? "yes" : "no");
    PlayerFrame f;
    if (!p.DecodeFrame(_wtoi64(argv[3]), _wtoi(argv[4]), f, err)) { fprintf(stderr, "decode failed: %s\n", err.c_str()); return 1; }
    std::vector<int16_t> a;
    const bool haveAudio = p.ReadAudioFrame(_wtoi64(argv[3]), a);
    long long peak = 0;
    for (int16_t v : a) peak = std::max<long long>(peak, std::llabs(v));
    printf("decoded frame %lld: %dx%d, audio %s (peak %lld/32768), %zu subtitle cue(s)\n", (long long)f.frame, f.w, f.h, haveAudio ? "read" : "none", peak, p.Subtitles().size());
    for (const auto& t : p.Captions()) printf("closed captions %s: %zu cue(s)\n", t.language.c_str(), t.cues.size());
    FILE* o = _wfopen(argv[5], L"wb");
    if (!o) return 1;
    const uint32_t w = (uint32_t)f.w, h = (uint32_t)f.h;
    fwrite("WDPV", 1, 4, o);
    fwrite(&w, 4, 1, o);
    fwrite(&h, 4, 1, o);
    fwrite(f.rgba.data(), 1, f.rgba.size(), o);
    fclose(o);
    return 0;
}

// WinDCP.exe --scope-test <dcp folder> <timecode|frame> <0 waveform|1 parade|2 vectorscope> <out.raw>: "go to timecode" and the video scope of that frame ("WDPV" dump).
static int RunScopeTestCli(int argc, wchar_t** argv) {
    if (argc < 6) { fprintf(stderr, "usage: WinDCP --scope-test <dcp folder> <timecode|frame> <kind 0..2> <out.raw>\n"); return 2; }
    DcpPlayer p;
    std::string err;
    if (!p.Open(argv[2], err)) { fprintf(stderr, "open failed: %s\n", err.c_str()); return 1; }
    int64_t fr = 0;
    if (!ParseTimecode(WideToUtf8(argv[3]).c_str(), p.Info().fps, fr)) { fprintf(stderr, "bad timecode\n"); return 2; }
    fr = std::clamp<int64_t>(fr, 0, std::max<int64_t>(0, p.Info().frames - 1));
    PlayerFrame f;
    if (!p.DecodeFrame(fr, 2, f, err)) { fprintf(stderr, "decode failed: %s\n", err.c_str()); return 1; }
    ScopeImage img;
    const int k = _wtoi(argv[4]);
    MakeScope(k == 0 ? ScopeKind::Waveform : k == 1 ? ScopeKind::Parade : ScopeKind::Vectorscope, f.rgba.data(), f.w, f.h, img);
    printf("frame %lld (of %lld)\nscope %dx%d\n", (long long)fr, (long long)p.Info().frames, img.w, img.h);
    FILE* o = _wfopen(argv[5], L"wb");
    if (!o) return 1;
    const uint32_t w = (uint32_t)img.w, h = (uint32_t)img.h;
    fwrite("WDPV", 1, 4, o); fwrite(&w, 4, 1, o); fwrite(&h, 4, 1, o);
    fwrite(img.rgba.data(), 1, img.rgba.size(), o);
    fclose(o);
    return 0;
}

// WinDCP.exe --live-test <input> <seconds> <out.raw> [crop l,r,t,b] [grade b,c,s,g] [filter]: the monitor's programme picture
// ("WDPV" dump, full container size). Other positions are rendered first, so jumping back and forth is exercised too.
static int RunLiveTestCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --live-test <input> <seconds> <out.raw> [l,r,t,b] [b,c,s,g] [filter]\n"); return 2; }
    LiveSettings ls;
    ls.input = WideToUtf8(argv[2]);
    ls.picSerial = 1;
    if (argc > 5) swscanf(argv[5], L"%d,%d,%d,%d", &ls.crop[0], &ls.crop[1], &ls.crop[2], &ls.crop[3]);
    if (argc > 6) swscanf(argv[6], L"%f,%f,%f,%f", &ls.pic.brightness, &ls.pic.contrast, &ls.pic.saturation, &ls.pic.gamma);
    if (argc > 7) ls.filter = WideToUtf8(argv[7]);
    const double target = _wtof(argv[3]);
    LivePreview live;
    PreviewImage img;
    double t = 0.0;
    for (const double at : {target + 2.0, 0.0, target}) {   // ahead, back to the start, then the frame that is wanted
        live.Request(ls, at, 0);
        const DWORD t0 = GetTickCount();
        while (!live.Take(img, t)) {
            if (!live.Error().empty() || GetTickCount() - t0 > 30000) { fprintf(stderr, "live preview failed: %s\n", live.Error().c_str()); return 1; }
            Sleep(5);
        }
        printf("rendered %.3f s in %lu ms\n", t, GetTickCount() - t0);
    }
    FILE* o = _wfopen(argv[4], L"wb");
    if (!o) return 1;
    const uint32_t w = (uint32_t)img.w, h = (uint32_t)img.h;
    fwrite("WDPV", 1, 4, o); fwrite(&w, 4, 1, o); fwrite(&h, 4, 1, o);
    fwrite(img.rgba.data(), 1, img.rgba.size(), o);
    fclose(o);
    return 0;
}

// WinDCP.exe --player-bench <dcp folder> <seconds> <quality 0|1|2> [audio]: plays (muted unless "audio") and reports decoding speed and clock drift.
static int RunPlayerBenchCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --player-bench <dcp folder> <seconds> <quality> [audio]\n"); return 2; }
    DcpPlayer p;
    std::string err;
    if (!p.Open(argv[2], err)) { fprintf(stderr, "open failed: %s\n", err.c_str()); return 1; }
    bool audio = false, forceCpu = false;
    for (int i = 5; i < argc; ++i) { if (_wcsicmp(argv[i], L"audio") == 0) audio = true; if (_wcsicmp(argv[i], L"cpu") == 0) forceCpu = true; }
    p.SetVolume(audio ? 0.3f : 0.0f);
    p.SetQuality(_wtoi(argv[4]));
    if (forceCpu) p.SetUseGpu(false);
    printf("decoder: %s\n", p.Info().backend.c_str());
    const double secs = _wtof(argv[3]);
    p.Play();
    const DWORD t0 = GetTickCount();
    int shown = 0;
    int64_t lastPos = -1;
    PlayerFrame f;
    while ((GetTickCount() - t0) / 1000.0 < secs && p.Playing()) {
        const int64_t pos = p.Position();
        p.RequestFrame(pos);
        if (p.TakeFrame(f)) ++shown;
        lastPos = pos;
        Sleep(8);
    }
    const double wall = (GetTickCount() - t0) / 1000.0;
    printf("played %.2f s of wall clock; position advanced to frame %lld (%.2f s of programme); %d distinct frames shown (%.1f/s), decode %.1f ms/frame\n", wall,
           (long long)lastPos, (double)lastPos / p.Info().fps, shown, shown / wall, p.DecodeMs());
    return 0;
}

static int RunDigestCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --digest <file>\n"); return 2; }
    uint64_t size = 0;
    const std::string h = Sha1Base64File(argv[2], size);
    if (h.empty()) { fprintf(stderr, "cannot read %ls\n", argv[2]); return 1; }
    printf("%s  %llu  %ls\n", h.c_str(), (unsigned long long)size, argv[2]);
    return 0;
}

// ---- command-line mirrors of the integrated tools ----
static ToolContext CliCtx() {
    ToolContext c;
    c.log = [](const std::string& l) { printf("%s\n", l.c_str()); fflush(stdout); };
    return c;
}

static KeySource CliKey(int argc, wchar_t** argv, int from) {
    KeySource k;
    for (int i = from; i + 1 < argc; ++i) {
        if (wcscmp(argv[i], L"--key") == 0) k.hex = WideToUtf8(argv[i + 1]);
        else if (wcscmp(argv[i], L"--key-file") == 0) k.keyFile = argv[i + 1];
    }
    return k;
}

// WinDCP --mxf-info <file.mxf>
static int RunMxfInfoCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --mxf-info <file.mxf>\n"); return 2; }
    MxfSummary m;
    std::string e;
    if (!DescribeMxf(argv[2], m, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    printf("%s | %s | %s%s\n", m.kind.c_str(), m.assetId.c_str(), m.text.c_str(), m.encrypted ? (" | key " + m.keyId).c_str() : "");
    return 0;
}

// WinDCP --extract <file.mxf> <out folder, or out.wav for sound> [--key HEX | --key-file KEYS.txt]
static int RunExtractCli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --extract <file.mxf> <output> [--key HEX | --key-file KEYS.txt]\n"); return 2; }
    MxfSummary m;
    std::string e;
    if (!DescribeMxf(argv[2], m, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    const KeySource k = CliKey(argc, argv, 4);
    const ToolContext c = CliCtx();
    const bool ok = m.kind == "picture" ? ExtractPicture(argv[2], argv[3], k, c, e)
                    : m.kind == "sound" ? ExtractSound(argv[2], argv[3], k, c, e) : ExtractSubtitles(argv[2], argv[3], k, c, e);
    if (!ok) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --assemble <out root> <title> <pic.mxf> [snd.mxf|-] [sub.mxf|-] [--interop] [--kind NAME]  (one reel; repeat with --reel)
static int RunAssembleCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --assemble <out root> <title> <pic.mxf> [snd.mxf|-] [sub.mxf|-] [--reel <pic> <snd|-> <sub|->]... [--interop]\n"); return 2; }
    AssembleOptions o;
    o.settings.folder = std::wstring(argv[2]) + L"\\" + Utf8ToWide(SafeFileName(WideToUtf8(argv[3])));
    o.settings.title = WideToUtf8(argv[3]);
    auto opt = [](const wchar_t* p) { return std::wstring(wcscmp(p, L"-") == 0 ? L"" : p); };
    AssembleReel first;
    first.picture = argv[4];
    int i = 5;
    if (i < argc && wcsncmp(argv[i], L"--", 2) != 0) first.sound = opt(argv[i++]);
    if (i < argc && wcsncmp(argv[i], L"--", 2) != 0) first.subtitle = opt(argv[i++]);
    o.reels.push_back(first);
    for (; i < argc; ++i) {
        if (wcscmp(argv[i], L"--interop") == 0) o.settings.interop = true;
        else if (wcscmp(argv[i], L"--reel") == 0 && i + 3 < argc) { o.reels.push_back({argv[i + 1], opt(argv[i + 2]), opt(argv[i + 3])}); i += 3; }
        else if (wcscmp(argv[i], L"--kind") == 0 && i + 1 < argc) o.settings.contentKind = WideToUtf8(argv[++i]);
    }
    std::string e;
    if (!AssembleDcp(o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --from-j2k <j2k folder> <wav|-> <out root> <title> <fps> [--interop]
static int RunFromJ2kCli(int argc, wchar_t** argv) {
    if (argc < 7) { fprintf(stderr, "usage: WinDCP --from-j2k <j2k folder> <wav|-> <out root> <title> <fps> [--interop]\n"); return 2; }
    EssenceOptions o;
    o.j2kFolder = argv[2];
    o.wav = wcscmp(argv[3], L"-") == 0 ? L"" : argv[3];
    o.settings.folder = std::wstring(argv[4]) + L"\\" + Utf8ToWide(SafeFileName(WideToUtf8(argv[5])));
    o.settings.title = WideToUtf8(argv[5]);
    o.settings.frameRate = _wtoi(argv[6]);
    for (int i = 7; i < argc; ++i) if (wcscmp(argv[i], L"--interop") == 0) o.settings.interop = true;
    std::string e;
    if (!DcpFromEssence(o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --rewrap <dcp folder> <out root> <title> [--standard smpte|interop] [--encrypt] [--sign] [--key HEX | --key-file KEYS.txt] [--cpl N]
static int RunRewrapCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --rewrap <dcp folder> <out root> <title> [--standard smpte|interop] [--encrypt] [--sign] [--key HEX | --key-file KEYS.txt] [--cpl N]\n"); return 2; }
    RewrapOptions o;
    o.inFolder = argv[2];
    o.settings.title = WideToUtf8(argv[4]);
    o.settings.folder = std::wstring(argv[3]) + L"\\" + Utf8ToWide(SafeFileName(o.settings.title));
    o.key = CliKey(argc, argv, 5);
    DcpInfo probe;
    std::string e;
    bool std_set = false;
    for (int i = 5; i < argc; ++i) {
        if (wcscmp(argv[i], L"--standard") == 0 && i + 1 < argc) { o.settings.interop = _wcsicmp(argv[++i], L"interop") == 0; std_set = true; }
        else if (wcscmp(argv[i], L"--encrypt") == 0) o.settings.encrypt = true;
        else if (wcscmp(argv[i], L"--sign") == 0) o.settings.sign = true;
        else if (wcscmp(argv[i], L"--cpl") == 0 && i + 1 < argc) o.cplIndex = _wtoi(argv[++i]);
    }
    if (!ReadDcp(o.inFolder, o.cplIndex, probe, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    if (!std_set) o.settings.interop = probe.interop;
    if (!RewrapDcp(o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --combine <out root> <title> <dcp1> <dcp2> [dcp3 ...] [--standard smpte|interop] [--encrypt] [--key-file KEYS.txt]
static int RunCombineCli(int argc, wchar_t** argv) {
    if (argc < 6) { fprintf(stderr, "usage: WinDCP --combine <out root> <title> <dcp1> <dcp2> [dcp3 ...] [--standard smpte|interop] [--encrypt]\n"); return 2; }
    RewrapOptions o;
    o.settings.title = WideToUtf8(argv[3]);
    o.settings.folder = std::wstring(argv[2]) + L"\\" + Utf8ToWide(SafeFileName(o.settings.title));
    o.key = CliKey(argc, argv, 4);
    std::vector<std::wstring> dcps;
    bool stdSet = false;
    for (int i = 4; i < argc; ++i) {
        if (wcscmp(argv[i], L"--standard") == 0 && i + 1 < argc) { o.settings.interop = _wcsicmp(argv[++i], L"interop") == 0; stdSet = true; }
        else if (wcscmp(argv[i], L"--encrypt") == 0) o.settings.encrypt = true;
        else if (wcscmp(argv[i], L"--key") == 0 || wcscmp(argv[i], L"--key-file") == 0) ++i;
        else dcps.push_back(argv[i]);
    }
    if (dcps.size() < 2) { fprintf(stderr, "give at least two DCP folders\n"); return 2; }
    o.inFolder = dcps[0];
    o.moreFolders.assign(dcps.begin() + 1, dcps.end());
    std::string e;
    if (!stdSet) { DcpInfo di; if (ReadDcp(o.inFolder, 0, di, e)) o.settings.interop = di.interop; }
    if (!RewrapDcp(o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --bundle <new folder> <title> <dcp1> <dcp2> [dcp3 ...]: one package holding every composition untouched.
static int RunBundleCli(int argc, wchar_t** argv) {
    if (argc < 6) { fprintf(stderr, "usage: WinDCP --bundle <new folder> <title> <dcp1> <dcp2> [dcp3 ...]\n"); return 2; }
    std::string e;
    if (!BundleDcps(std::vector<std::wstring>(argv + 4, argv + argc), argv[2], WideToUtf8(argv[3]), CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --mpeg2 <dcp folder> <new folder> [title]: the same programme as an Interop MPEG-2 DCP.
static int RunMpeg2Cli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --mpeg2 <dcp folder> <new folder> [title]\n"); return 2; }
    std::string e;
    if (!MakeMpeg2Dcp(argv[2], argv[3], argc > 4 ? WideToUtf8(argv[4]) : std::string("MPEG2"), CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --wrap-m2v <in.m2v> <out.mxf> <24|25|30>: Interop picture MXF.
static int RunWrapM2vCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --wrap-m2v <in.m2v> <out.mxf> <24|25|30>\n"); return 2; }
    std::string e;
    if (!WrapMpeg2Mxf(argv[2], argv[3], _wtoi(argv[4]), CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --copy-dcp <dcp folder> <destination folder>: copy and verify against the PKL.
static int RunCopyCli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --copy-dcp <dcp folder> <destination folder>\n"); return 2; }
    std::string e;
    if (!CopyDcpVerified(argv[2], argv[3], CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --export-mp4 <dcp folder> <out.mp4> [width]
static int RunExportCli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --export-mp4 <dcp folder> <out.mp4> [width] [--ac3]\n"); return 2; }
    std::string e;
    int width = 1280, codec = 0;
    for (int i = 4; i < argc; ++i) { if (std::wstring(argv[i]) == L"--ac3") codec = 1; else width = _wtoi(argv[i]); }
    if (!ExportDcpToMp4(argv[2], argv[3], width, CliCtx(), e, codec)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --export <dcp folder> <out .mp4|.mov|.wav|.png|.tif|.dpx> [--width N] [--from F] [--to F] [--timecode] [--ac3] [--keys FILE] [--ov FOLDER]
static int RunExportAnyCli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --export <dcp folder> <out.mp4|.mov|.wav|.png|.tif|.dpx> [--width N] [--from F] [--to F] [--timecode] [--ac3] [--keys FILE] [--ov FOLDER]\n"); return 2; }
    ExportOptions o;
    for (int i = 4; i < argc; ++i) {
        const std::wstring a = argv[i];
        const wchar_t* v = i + 1 < argc ? argv[i + 1] : L"";
        if (a == L"--width") { o.width = _wtoi(v); ++i; }
        else if (a == L"--from") { o.from = _wtoi64(v); ++i; }
        else if (a == L"--to") { o.to = _wtoi64(v); ++i; }
        else if (a == L"--timecode") o.burnTimecode = true;
        else if (a == L"--ac3") o.audioCodec = 1;
        else if (a == L"--keys") { o.keys = v; ++i; }
        else if (a == L"--ov") { o.ov = v; ++i; }
        else { fprintf(stderr, "unknown option: %ls\n", a.c_str()); return 2; }
    }
    std::string e;
    if (!ExportDcp(argv[2], argv[3], o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --edit-dcp <dcp folder> <new folder> [--title T] [--annotation T] [--issuer T] [--creator T] [--kind NAME]
static int RunEditDcpCli(int argc, wchar_t** argv) {
    if (argc < 4) { fprintf(stderr, "usage: WinDCP --edit-dcp <dcp folder> <new folder> [--title T] [--annotation T] [--issuer T] [--creator T] [--kind NAME]\n"); return 2; }
    DcpEdit d;
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::wstring a = argv[i];
        std::string* v = a == L"--title" ? &d.title : a == L"--annotation" ? &d.annotation : a == L"--issuer" ? &d.issuer : a == L"--creator" ? &d.creator : a == L"--kind" ? &d.kind : nullptr;
        if (!v) { fprintf(stderr, "unknown option: %ls\n", a.c_str()); return 2; }
        *v = WideToUtf8(argv[i + 1]);
    }
    std::string e;
    if (!EditDcpMetadata(argv[2], argv[3], d, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --version-file <original dcp folder> <out root> <title> [--sound a.mxf[,b.mxf]] [--sub a.mxf|a.xml[,b]] [--cpl N]
static int RunVersionCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --version-file <original dcp folder> <out root> <title> [--sound a.mxf[,b.mxf]] [--sub a.mxf[,b]] [--cpl N]\n"); return 2; }
    VersionOptions o;
    o.ovFolder = argv[2];
    o.settings.title = WideToUtf8(argv[4]);
    o.settings.folder = std::wstring(argv[3]) + L"\\" + Utf8ToWide(SafeFileName(o.settings.title));
    auto split = [](const std::wstring& v) { std::vector<std::wstring> r; std::wstringstream ws(v); for (std::wstring p; std::getline(ws, p, L',');) r.push_back(p); return r; };
    for (int i = 5; i + 1 < argc; i += 2) {
        if (wcscmp(argv[i], L"--sound") == 0) o.sound = split(argv[i + 1]);
        else if (wcscmp(argv[i], L"--sub") == 0) o.subtitles = split(argv[i + 1]);
        else if (wcscmp(argv[i], L"--cpl") == 0) o.cplIndex = _wtoi(argv[i + 1]);
    }
    std::string e;
    if (!MakeVersionFile(o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --sub-convert <subtitle file> <out folder> <fps> [--interop] [--font FILE] [--title NAME]
static int RunSubConvertCli(int argc, wchar_t** argv) {
    if (argc < 5) { fprintf(stderr, "usage: WinDCP --sub-convert <subtitle file> <out folder> <fps> [--interop] [--font FILE] [--title NAME]\n"); return 2; }
    SubtitleToolOptions o;
    o.input = argv[2];
    o.outFolder = argv[3];
    o.frameRate = _wtoi(argv[4]);
    for (int i = 5; i < argc; ++i) {
        if (wcscmp(argv[i], L"--interop") == 0) o.interop = true;
        else if (wcscmp(argv[i], L"--font") == 0 && i + 1 < argc) o.style.fontPath = argv[++i];
        else if (wcscmp(argv[i], L"--title") == 0 && i + 1 < argc) o.title = WideToUtf8(argv[++i]);
    }
    std::string e;
    if (!ConvertSubtitles(o, CliCtx(), e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    return 0;
}

// WinDCP --waveform <file> [stream]: peak envelope of an audio track (summary).
static int RunWaveformCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --waveform <file> [stream]\n"); return 2; }
    std::vector<float> peaks;
    double dur = 0;
    std::atomic<int> pct{0};
    std::atomic<bool> cancel{false};
    std::string e;
    if (!ComputeWaveform(WideToUtf8(argv[2]), argc > 3 ? _wtoi(argv[3]) : -1, 100, peaks, dur, pct, cancel, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    float mx = 0;
    int active = 0;
    for (float p : peaks) { mx = std::max(mx, p); active += p > 0.001f; }
    printf("waveform: %zu buckets, %.2f s, peak %.3f, %d buckets with sound\n", peaks.size(), dur, mx, active);
    return 0;
}

// Lists the audio and subtitle tracks and the chapters of a file.
static int RunProbeCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --probe <file>\n"); return 2; }
    MediaInfo mi;
    std::string e;
    if (!ProbeMedia(WideToUtf8(argv[2]), mi, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    printf("duration %.3f s\n", mi.duration);
    if (mi.hasVideo) printf("video %dx%d %.3f fps %s\n", mi.width, mi.height, mi.fps, mi.videoCodec.c_str());
    for (const StreamInfo& a : mi.audio)
        printf("audio %d: %s, %d ch, %d Hz, lang '%s', title '%s'%s\n", a.index, a.codec.c_str(), a.channels, a.rate, a.language.c_str(), a.title.c_str(), a.isDefault ? ", default" : "");
    for (const StreamInfo& a : mi.subtitles)
        printf("subtitle %d: %s%s, lang '%s', title '%s'\n", a.index, a.codec.c_str(), a.bitmap ? " (bitmap)" : "", a.language.c_str(), a.title.c_str());
    for (const ChapterInfo& c : mi.chapters) printf("chapter %.3f s '%s'\n", c.start, c.title.c_str());
    return 0;
}

static int RunAudioCli(int argc, wchar_t** argv) {
    if (argc < 3) { fprintf(stderr, "usage: WinDCP --audio-analyze <file> [target LUFS]\n"); return 2; }
    std::string report, e;
    if (!AnalyzeAudio(WideToUtf8(argv[2]), argc > 3 ? _wtof(argv[3]) : -27.0, report, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    printf("%s\n", report.c_str());
    return 0;
}

// Writes one rendered preview frame as raw RGBA: "WDPV" + width + height (uint32 LE), then the pixels.
static int RunPreviewCli(int argc, wchar_t** argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: WinDCP --preview <input> <seconds> <2k|4k> <flat|scope|full> <out.raw>\n");
        return 2;
    }
    const bool is4k = _wcsicmp(argv[4], L"4k") == 0;
    const std::wstring c = argv[5];
    const int container = c == L"scope" ? 1 : (c == L"full" ? 2 : 0);
    PreviewImage img;
    double dur = 0;
    std::string err;
    if (!RenderPreview(WideToUtf8(argv[2]), _wtof(argv[3]), is4k, container, img, dur, err)) {
        fprintf(stderr, "preview failed: %s\n", err.c_str());
        return 1;
    }
    FILE* f = _wfopen(argv[6], L"wb");
    if (!f) return 1;
    const char magic[4] = {'W', 'D', 'P', 'V'};
    const uint32_t w = (uint32_t)img.w, h = (uint32_t)img.h;
    fwrite(magic, 1, 4, f);
    fwrite(&w, 4, 1, f);
    fwrite(&h, 4, 1, f);
    fwrite(img.rgba.data(), 1, img.rgba.size(), f);
    fclose(f);
    printf("preview %ux%u duration=%.2f s\n", w, h, dur);
    return 0;
}

#ifdef WINDCP_PLAYER
static const wchar_t* const kWindowTitle = L"WinDCP Player";
#elif defined(WINDCP_VERIFIER)
static const wchar_t* const kWindowTitle = L"WinDCP Verifier";
#else
static const wchar_t* const kWindowTitle = L"WinDCP";
#endif

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
#ifndef WINDCP_PLAYER   // the converter's command line
    if (argv && argc >= 2 && _wcsicmp(argv[1], L"--preview") == 0) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        int rc = RunPreviewCli(argc, argv);
        LocalFree(argv);
        CoUninitialize();
        return rc;
    }
    if (argv && argc >= 2) {
        using Fn = int (*)(int, wchar_t**);
        static const struct { const wchar_t* flag; Fn fn; } cmds[] = {
            {L"--convert", RunCli}, {L"--project", RunProjectCli}, {L"--batch", RunBatchCli},
            {L"--bundle", RunBundleCli}, {L"--mpeg2", RunMpeg2Cli}, {L"--wrap-m2v", RunWrapM2vCli}, {L"--kdm", RunKdmCli}, {L"--scope-test", RunScopeTestCli}, {L"--live-test", RunLiveTestCli}, {L"--dkdm", RunDkdmCli}, {L"--kdm-from-dkdm", RunKdmFromDkdmCli}, {L"--player-test", RunPlayerTestCli}, {L"--player-bench", RunPlayerBenchCli}, {L"--make-certs", RunCertsCli}, {L"--export-cert", RunExportCertCli}, {L"--report", RunReportCli}, {L"--verify", RunVerifyCli}, {L"--digest", RunDigestCli}, {L"--audio-analyze", RunAudioCli}, {L"--probe", RunProbeCli}, {L"--waveform", RunWaveformCli}, {L"--mxf-info", RunMxfInfoCli}, {L"--extract", RunExtractCli}, {L"--assemble", RunAssembleCli}, {L"--from-j2k", RunFromJ2kCli}, {L"--sub-convert", RunSubConvertCli}, {L"--rewrap", RunRewrapCli}, {L"--combine", RunCombineCli}, {L"--copy-dcp", RunCopyCli}, {L"--export-mp4", RunExportCli}, {L"--export", RunExportAnyCli}, {L"--edit-dcp", RunEditDcpCli}, {L"--version-file", RunVersionCli},
        };
        for (const auto& cmd : cmds) {
            if (_wcsicmp(argv[1], cmd.flag) != 0) continue;
#ifdef WINDCP_VERIFIER
            if (cmd.fn != &RunVerifyCli && cmd.fn != &RunReportCli) continue;   // this program only verifies
#endif
            AttachConsole(ATTACH_PARENT_PROCESS);
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            SetLang(Lang::En);
            const int rc = cmd.fn(argc, argv);
            LocalFree(argv);
            CoUninitialize();
            return rc;
        }
        // a mistyped command must not open the window and wait there, as if a script were still running it
        static const wchar_t* window[] = {L"--page", L"--tab", L"--gui-preview", L"--gui-convert", L"--open-dcp", L"--autoplay", L"--mute"};
        bool known = argv[1][0] != L'-' || argv[1][1] != L'-';
        for (const wchar_t* w : window) known |= _wcsicmp(argv[1], w) == 0;
        if (!known) {
            AttachConsole(ATTACH_PARENT_PROCESS);
            fwprintf(stderr, L"unknown command: %ls\n", argv[1]);
            LocalFree(argv);
            return 2;
        }
    }
#endif
    if (argv) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (_wcsicmp(argv[i], L"--page") == 0) ui::SetInitialPage(WideToUtf8(argv[i + 1]).c_str());
            if (_wcsicmp(argv[i], L"--tab") == 0) ui::SetInitialTab(_wtoi(argv[i + 1]));
            if (_wcsicmp(argv[i], L"--gui-preview") == 0 && i + 1 < argc) ui::PreviewOnLaunch(WideToUtf8(argv[i + 1]).c_str(), i + 2 < argc && argv[i + 2][0] != L'-' ? WideToUtf8(argv[i + 2]).c_str() : "");
            if (_wcsicmp(argv[i], L"--gui-convert") == 0 && i + 2 < argc) ui::StartConversionOnLaunch(WideToUtf8(argv[i + 1]).c_str(), WideToUtf8(argv[i + 2]).c_str());
        }
        bool autoplay = false, mute = false;
        std::string dcp;
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--open-dcp") == 0 && i + 1 < argc) dcp = WideToUtf8(argv[i + 1]);
            else if (_wcsicmp(argv[i], L"--autoplay") == 0) autoplay = true;
            else if (_wcsicmp(argv[i], L"--mute") == 0) mute = true;
        }
#if defined(WINDCP_PLAYER) || defined(WINDCP_VERIFIER)
        if (dcp.empty() && argc >= 2 && argv[1][0] != L'-') dcp = WideToUtf8(argv[1]);
#endif
        if (!dcp.empty()) ui::OpenDcpOnStart(dcp.c_str(), autoplay, mute);
        LocalFree(argv);
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"WinDCPWindow";
    // The icon of the title bar and of the taskbar (resource 1, windcp.rc), at the system's sizes.
    wc.hIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    RegisterClassExW(&wc);

    // Wide enough for the pages and the monitor beside them, never larger than the work area.
    int initX = CW_USEDEFAULT, initY = CW_USEDEFAULT, initW = 1600, initH = 950;
    RECT work{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        const int dpi = (int)GetDpiForSystem();
#ifdef WINDCP_VERIFIER
        initW = std::min(MulDiv(1500, dpi, 96), (int)(work.right - work.left));
#else
        initW = std::min(MulDiv(1680, dpi, 96), (int)(work.right - work.left));
#endif
        initH = std::min(MulDiv(980, dpi, 96), (int)(work.bottom - work.top));
        initX = work.left + (work.right - work.left - initW) / 2;
        initY = work.top + (work.bottom - work.top - initH) / 2;
    }
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, kWindowTitle, WS_OVERLAPPEDWINDOW,
                                initX, initY, initW, initH, nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) return 1;
    g_dpiPx = GetDpiForWindow(hwnd);

    if (!CreateDevice(hwnd)) {
        MessageBoxW(hwnd, SystemLang() == Lang::Es ? L"No se pudo crear el dispositivo Direct3D 11." : L"The Direct3D 11 device could not be created.", L"WinDCP", MB_ICONERROR);
        CleanupDevice();
        return 1;
    }
#if defined(WINDCP_PLAYER) || defined(WINDCP_VERIFIER)
    DragAcceptFiles(hwnd, TRUE);
#endif
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    tips::Enable();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    LoadSettings();
    DcpPlayer::SetOutputDevice(Settings().audioDevice);
    SetLang(Settings().language >= 0 ? (Settings().language == 1 ? Lang::Es : Lang::En) : SystemLang());
    fl::LoadSystemTheme(false);
    ApplyWinDcpTheme();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    fl::SetUiFontOverride(FontFileForFamily(Settings().fontFamily));
    fl::Setup(g_dpiPx / 96.0f * Settings().guiScalePct / 100.0f, false, Settings().fontScalePct / 100.0f);
    DarkWindowFrame(hwnd);
    LayoutCheckInit(hwnd);

    const ImVec4 clear = fl::T.solidBg;
    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        if (g_resizeW != 0 && g_resizeH != 0) {
            CleanupRenderTarget();
            g_swapChain->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            CreateRenderTarget();
        }
        if (g_pendingDpi) {
            g_pendingDpi = false;
            RequestApplyLook();
        }

        LayoutCheckBeforeFrame();
        if (done) break;
        if (TakeApplyLookRequest()) {
            ImGui_ImplDX11_InvalidateDeviceObjects();
            fl::SetUiFontOverride(FontFileForFamily(Settings().fontFamily));
            fl::Setup(g_dpiPx / 96.0f * Settings().guiScalePct / 100.0f, false, Settings().fontScalePct / 100.0f);
            ImGui_ImplDX11_CreateDeviceObjects();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui::Draw();
        if (ui::QuitApproved()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        ImGui::Render();

        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        const float c[4] = {clear.x, clear.y, clear.z, clear.w};
        g_context->ClearRenderTargetView(g_rtv, c);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (LayoutCheckActive()) {
            ID3D11Texture2D* back = nullptr;
            if (SUCCEEDED(g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back)))) {
                LayoutCheckAfterRender(g_context, back);
                back->Release();
            }
        }
        g_swapChain->Present(1, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    UnregisterClassW(wc.lpszClassName, hInstance);
    CoUninitialize();
    return 0;
}

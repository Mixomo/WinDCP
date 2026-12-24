#include "layout_check.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "i18n.h"
#include "imgui.h"
#include "settings.h"
#include "tips.h"
#include "ui.h"

using Microsoft::WRL::ComPtr;

namespace {

struct Combo { int scale, font, w, h; const char* family; Lang lang; };
const Combo kCombos[] = {
    {100, 100, 1600, 1000, "", Lang::Es},
    {75, 80, 1280, 800, "", Lang::Es},
    {100, 150, 1280, 800, "", Lang::Es},
    {150, 100, 1600, 1000, "", Lang::Es},
    {150, 150, 1600, 1000, "", Lang::Es},
    {200, 160, 1900, 1200, "", Lang::Es},
    {125, 120, 1366, 768, "Verdana", Lang::Es},
    {100, 130, 1280, 720, "Consolas", Lang::Es},
    {100, 100, 1280, 800, "", Lang::En},
    {150, 130, 1600, 1000, "Verdana", Lang::En},
};

struct State {
    bool active = false;
    HWND hwnd = nullptr;
    std::wstring dir;
    AppSettings saved;
    Lang lang = Lang::En;
    size_t combo = 0;
    int view = 0;
    bool rich = false;     // second pass: every optional field shown
    int wait = 90;         // frames to let a change settle
    int scrollStep = 0;
    float scroll = 0;
    int stage = 0;         // 0 apply combo, 1 view start, 2 scanning
    int findings = 0;
    std::string pending;
    std::vector<ImVec4> boxes;
} st;

void Log(const std::string& line) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, (st.dir + L"\\layout.txt").c_str(), L"ab") == 0 && f) {
        fwrite(line.data(), 1, line.size(), f);
        fclose(f);
    }
}

void AppendUtf8(std::string& out, unsigned c) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 63)); }
    else { out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 63)); out += static_cast<char>(0x80 | (c & 63)); }
}

uint64_t UvKey(const ImVec2& uv) {
    uint32_t a, b;
    std::memcpy(&a, &uv.x, 4);
    std::memcpy(&b, &uv.y, 4);
    return (static_cast<uint64_t>(a) << 32) | b;
}

struct Quad { float x0, y0, x1, y1; ImVec2 uv, uv1; };

// Glyph quads past their clip rectangle; each cut line is logged with the text drawn on it.
void Scan(const ImDrawData* dd) {
    const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
    const ImTextureID fontTex = ImGui::GetIO().Fonts->TexID;
    std::unordered_map<uint64_t, const ImFontGlyph*> glyphs;   // atlas position -> glyph
    for (ImFont* f : ImGui::GetIO().Fonts->Fonts)
        for (const ImFontGlyph& gl : f->Glyphs) glyphs[UvKey(ImVec2(gl.U0, gl.V0))] = &gl;
    for (int l = 0; l < dd->CmdListsCount; ++l) {
        const ImDrawList* list = dd->CmdLists[l];
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback || cmd.GetTexID() != fontTex) continue;
            const ImVec4 c = cmd.ClipRect;
            std::vector<Quad> quads;
            for (unsigned i = 0; i + 5 < cmd.ElemCount; i += 6) {   // glyphs are quads: 6 indices over 4 vertices
                const ImDrawVert& a = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i]];
                const ImDrawVert& b = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i + 2]];
                if ((a.uv.x == white.x && a.uv.y == white.y) || a.uv.x == b.uv.x || a.uv.y == b.uv.y) continue;
                quads.push_back({std::min(a.pos.x, b.pos.x), std::min(a.pos.y, b.pos.y), std::max(a.pos.x, b.pos.x),
                                 std::max(a.pos.y, b.pos.y), ImVec2(std::min(a.uv.x, b.uv.x), std::min(a.uv.y, b.uv.y)),
                                 ImVec2(std::max(a.uv.x, b.uv.x), std::max(a.uv.y, b.uv.y))});
            }
            for (const Quad& q : quads) {
                if (q.y1 <= c.y || q.y0 >= c.w) continue;   // scrolled out vertically: fine
                // Labels clipped on the CPU keep their quad inside but lose part of the glyph.
                bool trimmed = false;
                if (auto it = glyphs.find(UvKey(q.uv)); it != glyphs.end()) trimmed = q.uv1.x < it->second->U1 - 1e-6f;
                if (!trimmed && q.x1 <= c.z + 1.0f && q.x0 >= c.x - 1.0f) continue;   // inside
                if (q.y0 < c.y - 1.0f || q.y1 > c.w + 1.0f) continue;                 // only horizontal cuts
                const float cy = (q.y0 + q.y1) * 0.5f;
                bool seen = false;
                for (auto& bx : st.boxes)
                    if (cy > bx.y && cy < bx.w && q.x0 < bx.z + 40 && q.x1 > bx.x - 40) { bx.x = std::min(bx.x, q.x0); bx.z = std::max(bx.z, q.x1); seen = true; }
                if (seen) continue;
                std::vector<const Quad*> line;
                for (const Quad& o : quads)
                    if (o.y0 < cy && o.y1 > cy) line.push_back(&o);
                std::sort(line.begin(), line.end(), [](const Quad* x, const Quad* y) { return x->x0 < y->x0; });
                std::string text;
                float lastX = -1e9f, y0 = q.y0, y1 = q.y1;
                for (const Quad* o : line) {
                    if (o->x0 - lastX > (o->y1 - o->y0) * 0.25f && !text.empty()) text += ' ';
                    auto it = glyphs.find(UvKey(o->uv));
                    AppendUtf8(text, it != glyphs.end() ? it->second->Codepoint : '?');
                    lastX = o->x1;
                    y0 = std::min(y0, o->y0);
                    y1 = std::max(y1, o->y1);
                }
                st.boxes.push_back(ImVec4(q.x0, y0, q.x1, y1));
                char head[160];
                std::snprintf(head, sizeof(head), "  cut at x=%.0f y=%.0f (clip x %.0f..%.0f): ", q.x0, q.y0, c.x, c.z);
                st.pending += head + text.substr(text.size() > 160 ? text.size() - 160 : 0) + "\n";
            }
        }
    }
}

void SavePng(const std::wstring& path, UINT w, UINT h, const std::vector<uint8_t>& bgra) {
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) return;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(w, h))) return;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&format);
    frame->WritePixels(h, w * 4, static_cast<UINT>(bgra.size()), const_cast<BYTE*>(bgra.data()));
    frame->Commit();
    encoder->Commit();
}

// The back buffer as a PNG, with the cut text framed in red.
void SaveShot(ID3D11DeviceContext* ctx, ID3D11Texture2D* back, const std::wstring& path) {
    D3D11_TEXTURE2D_DESC td{};
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    ComPtr<ID3D11Device> dev;
    back->GetDevice(&dev);
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return;
    ctx->CopyResource(staging.Get(), back);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
    std::vector<uint8_t> px(static_cast<size_t>(td.Width) * td.Height * 4);
    const bool rgba = td.Format == DXGI_FORMAT_R8G8B8A8_UNORM || td.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    for (UINT y = 0; y < td.Height; ++y) {
        const uint8_t* src = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
        uint8_t* dst = px.data() + static_cast<size_t>(y) * td.Width * 4;
        std::memcpy(dst, src, static_cast<size_t>(td.Width) * 4);
        for (UINT x = 0; x < td.Width; ++x) {
            if (rgba) std::swap(dst[x * 4], dst[x * 4 + 2]);
            dst[x * 4 + 3] = 255;
        }
    }
    ctx->Unmap(staging.Get(), 0);
    auto red = [&](int x, int y) {
        x = std::clamp(x, 0, static_cast<int>(td.Width) - 1);
        y = std::clamp(y, 0, static_cast<int>(td.Height) - 1);
        uint8_t* p = px.data() + (static_cast<size_t>(y) * td.Width + x) * 4;
        p[0] = p[1] = 0;
        p[2] = 255;
    };
    for (const auto& b : st.boxes)
        for (int k = 0; k < 2; ++k) {
            for (int x = static_cast<int>(b.x) - 3; x <= static_cast<int>(b.z) + 3; ++x) { red(x, static_cast<int>(b.y) - 3 - k); red(x, static_cast<int>(b.w) + 3 + k); }
            for (int y = static_cast<int>(b.y) - 3; y <= static_cast<int>(b.w) + 3; ++y) { red(static_cast<int>(b.x) - 3 - k, y); red(static_cast<int>(b.z) + 3 + k, y); }
        }
    SavePng(path, td.Width, td.Height, px);
}

void Finish() {
    Log("\n-- controls without a text of their own --\n");
    for (const std::string& s : tips::AuditReport()) Log("  " + s + "\n");
    char line[64];
    std::snprintf(line, sizeof(line), "done: %d findings\n", st.findings);
    Log(line);
    st.active = false;
    ui::AuditScroll(-1, nullptr, nullptr);
    Settings() = st.saved;
    SetLang(st.lang);
    PostMessageW(st.hwnd, WM_CLOSE, 0, 0);   // the normal way out: it stops the worker threads
}

} // namespace

bool LayoutCheckActive() { return st.active; }

void LayoutCheckInit(HWND hwnd) {
    wchar_t dir[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"WINDCP_LAYOUT_CHECK", dir, MAX_PATH) || !dir[0]) return;
    st.active = true;
    st.hwnd = hwnd;
    st.dir = dir;
    st.saved = Settings();
    st.lang = CurrentLang();
    CreateDirectoryW(dir, nullptr);
    DeleteFileW((st.dir + L"\\layout.txt").c_str());
    tips::StartAudit();
}

void LayoutCheckBeforeFrame() {
    if (!st.active) return;
    if (st.wait > 0) { --st.wait; return; }
    if (st.stage == 0) {
        if (st.combo >= std::size(kCombos)) {
            if (st.rich) { Finish(); return; }
            st.rich = true;
            st.combo = 0;
            ui::AuditShowEverything();
        }
        const Combo& c = kCombos[st.combo];
        Settings().guiScalePct = c.scale;
        Settings().fontScalePct = c.font;
        Settings().fontFamily = c.family;
        SetLang(c.lang);
        RequestApplyLook();
        ShowWindow(st.hwnd, SW_RESTORE);
        SetWindowPos(st.hwnd, nullptr, 0, 0, c.w, c.h, SWP_NOZORDER | SWP_NOACTIVATE);
        st.view = 0;
        st.stage = 1;
        st.wait = 6;
        return;
    }
    if (st.stage == 1) {
        ui::AuditView(st.view);
        st.scroll = 0;
        st.scrollStep = 0;
        ui::AuditScroll(0, nullptr, nullptr);
        st.stage = 2;
        st.wait = 4;
    }
}

void LayoutCheckAfterRender(ID3D11DeviceContext* ctx, ID3D11Texture2D* back) {
    if (!st.active || st.wait > 0 || st.stage != 2) return;
    st.boxes.clear();
    st.pending.clear();
    Scan(ImGui::GetDrawData());
    for (const std::string& s : tips::TakeOverflow()) st.pending += "  outside: " + s + "\n";
    const Combo& c = kCombos[st.combo];
    wchar_t name[96];
    swprintf_s(name, L"%s%02d_v%02d_s%d.png", st.rich ? L"r" : L"c", static_cast<int>(st.combo), st.view, st.scrollStep);
    if (!st.pending.empty()) {
        ++st.findings;
        char head[240];
        std::snprintf(head, sizeof(head), "view=%s scale=%d font=%d %s window=%dx%d %s %s scroll=%.0f -> %ls\n", ui::AuditViewName(st.view), c.scale, c.font,
                      *c.family ? c.family : "Segoe", c.w, c.h, c.lang == Lang::Es ? "es" : "en", st.rich ? "all-options" : "defaults", st.scroll, name);
        Log(head + st.pending);
    }
    if (!st.pending.empty() || st.scrollStep == 0) SaveShot(ctx, back, st.dir + L"\\" + name);

    float scrollMax = 0, viewH = 0;
    ui::AuditScroll(st.scroll, &scrollMax, &viewH);
    if (st.scroll < scrollMax - 1) {
        st.scroll = std::min(scrollMax, st.scroll + std::max(100.0f, viewH * 0.7f));
        ++st.scrollStep;
        ui::AuditScroll(st.scroll, nullptr, nullptr);
        st.wait = 2;
    } else if (++st.view < ui::AuditViewCount()) {
        st.stage = 1;
    } else {
        ++st.combo;
        st.stage = 0;
    }
}

#include "fluent.h"

#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "imgui_internal.h"
#include "tips.h"

namespace fl {

Theme T;
ImFont* fontBody = nullptr;
ImFont* fontSmall = nullptr;
ImFont* fontSubtitle = nullptr;
ImFont* fontTitle = nullptr;
static ImFont* g_fontBrand = nullptr;   // the wordmark and the mark are always Segoe UI Bold
static ImFont* g_fontMark = nullptr;
ImFont* fontIconLarge = nullptr;

namespace {

float g_scale = 1.0f;
bool g_openRec = false;

DWORD ReadDword(HKEY root, const wchar_t* path, const wchar_t* name, DWORD def) {
    DWORD v = def, size = sizeof(v);
    if (RegGetValueW(root, path, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return def;
    return v;
}

ImVec4 Mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

bool FileExists(const char* path) { return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES; }

// Dear ImGui sizes a font by its full line height (ascender - descender), Windows by its em size:
// "14 px Segoe UI" in Windows is ~18.6 px for ImGui. Reads the font's head / hhea tables to convert.
float EmToImGui(const std::string& file) {
    float factor = 1.33f;   // Segoe UI family, if the file cannot be read
    FILE* f = nullptr;
    if (fopen_s(&f, file.c_str(), "rb") != 0 || !f) return factor;
    auto u16 = [](const unsigned char* p) { return static_cast<unsigned>((p[0] << 8) | p[1]); };
    auto u32 = [](const unsigned char* p) { return (static_cast<unsigned>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; };
    unsigned char hdr[12];
    unsigned upm = 0;
    int asc = 0, desc = 0;
    if (fread(hdr, 1, 12, f) == 12) {
        long base = 0;
        if (memcmp(hdr, "ttcf", 4) == 0) {   // collection: first font
            unsigned char off[4];
            fseek(f, 12, SEEK_SET);
            if (fread(off, 1, 4, f) == 4) base = static_cast<long>(u32(off));
            fseek(f, base, SEEK_SET);
            fread(hdr, 1, 12, f);
        }
        const unsigned tables = u16(hdr + 4);
        for (unsigned i = 0; i < tables && i < 64; ++i) {
            unsigned char rec[16];
            fseek(f, base + 12 + static_cast<long>(i) * 16, SEEK_SET);
            if (fread(rec, 1, 16, f) != 16) break;
            unsigned char data[8];
            if (memcmp(rec, "head", 4) == 0) {
                fseek(f, static_cast<long>(u32(rec + 8)) + 18, SEEK_SET);
                if (fread(data, 1, 2, f) == 2) upm = u16(data);
            } else if (memcmp(rec, "hhea", 4) == 0) {
                fseek(f, static_cast<long>(u32(rec + 8)) + 4, SEEK_SET);
                if (fread(data, 1, 4, f) == 4) {
                    asc = static_cast<int16_t>(u16(data));
                    desc = static_cast<int16_t>(u16(data + 2));
                }
            }
        }
    }
    fclose(f);
    if (upm > 0 && asc - desc > 0) factor = static_cast<float>(asc - desc) / static_cast<float>(upm);
    return std::clamp(factor, 1.0f, 1.6f);
}

std::string FontPath(const char* file) {
    char win[MAX_PATH];
    GetWindowsDirectoryA(win, MAX_PATH);
    return std::string(win) + "\\Fonts\\" + file;
}

} // namespace

ImU32 Col(const ImVec4& c, float alphaMul) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alphaMul)); }
float Scale() { return g_scale; }
bool OpenRecSkin() { return g_openRec; }

void LoadSystemTheme(bool openRecSkin) {
    g_openRec = openRecSkin;
    if (openRecSkin) {
        // Graphite + record red. Always dark; the window keeps a Mica backdrop tinted gray.
        T.dark = true;
        T.accent = ImVec4(0.898f, 0.282f, 0.302f, 1);          // #E5484D
        T.accentHover = ImVec4(0.945f, 0.365f, 0.380f, 1);
        T.accentActive = ImVec4(0.780f, 0.220f, 0.240f, 1);
        T.accentText = ImVec4(1, 1, 1, 1);
        T.text = ImVec4(0.953f, 0.953f, 0.961f, 1);
        // Secondary text stays readable on graphite/Mica: ~7:1 and ~4.5:1 contrast.
        T.textDim = ImVec4(0.953f, 0.953f, 0.961f, 0.80f);
        T.textFaint = ImVec4(0.953f, 0.953f, 0.961f, 0.60f);
        T.card = ImVec4(0.62f, 0.63f, 0.66f, 0.075f);
        T.cardBorder = ImVec4(1, 1, 1, 0.11f);
        T.control = ImVec4(0.70f, 0.71f, 0.74f, 0.085f);
        T.controlHover = ImVec4(0.70f, 0.71f, 0.74f, 0.13f);
        T.controlActive = ImVec4(0.70f, 0.71f, 0.74f, 0.06f);
        T.stroke = ImVec4(1, 1, 1, 0.085f);
        T.solidBg = ImVec4(0.118f, 0.118f, 0.128f, 1);
        T.danger = ImVec4(1.00f, 0.42f, 0.40f, 1);
        T.success = ImVec4(0.42f, 0.80f, 0.45f, 1);
        T.warning = ImVec4(0.99f, 0.78f, 0.30f, 1);
        return;
    }
    T.dark = true;   // WinDCP has one theme, the dark one, whatever Windows is set to
    // AccentColor is ABGR.
    const DWORD abgr = ReadDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFD47800);
    ImVec4 base((abgr & 0xFF) / 255.0f, ((abgr >> 8) & 0xFF) / 255.0f, ((abgr >> 16) & 0xFF) / 255.0f, 1.0f);
    const ImVec4 white(1, 1, 1, 1), black(0, 0, 0, 1);
    // Dark theme uses a light tint of the accent with dark text (like Windows 11 buttons).
    T.accent = Mix(base, white, 0.45f);
    T.accentHover = Mix(T.accent, black, 0.08f);
    T.accentActive = Mix(T.accent, black, 0.18f);
    T.accentText = ImVec4(0, 0, 0, 0.92f);
    T.text = ImVec4(1, 1, 1, 1);
    T.textDim = ImVec4(1, 1, 1, 0.80f);
    T.textFaint = ImVec4(1, 1, 1, 0.60f);
    T.card = ImVec4(1, 1, 1, 0.050f);
    T.cardBorder = ImVec4(1, 1, 1, 0.11f);
    T.control = ImVec4(1, 1, 1, 0.060f);
    T.controlHover = ImVec4(1, 1, 1, 0.090f);
    T.controlActive = ImVec4(1, 1, 1, 0.040f);
    T.stroke = ImVec4(1, 1, 1, 0.090f);
    T.solidBg = ImVec4(0.125f, 0.125f, 0.125f, 1);
    T.danger = ImVec4(1.00f, 0.42f, 0.40f, 1);
    T.success = ImVec4(0.42f, 0.80f, 0.45f, 1);
    T.warning = ImVec4(0.99f, 0.78f, 0.30f, 1);
}

static std::string g_uiFontOverride;
void SetUiFontOverride(const std::string& path) { g_uiFontOverride = path; }

void Setup(float dpi, bool mica, float fontScale) {
    g_scale = dpi;
    const float fs = std::clamp(fontScale, 0.7f, 1.6f);
    T.mica = mica;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    static const ImWchar textRanges[] = {0x0020, 0x017F, 0x2010, 0x205E, 0x2190, 0x2193, 0x2212, 0x2212, 0x2248, 0x2248, 0x25CF, 0x25CF, 0x266A, 0x266A, 0};
    static const ImWchar iconRanges[] = {0xE700, 0xE7FF, 0xE800, 0xE8FF, 0xE900, 0xE9FF, 0xEA18, 0xEA18, 0xED1A, 0xED1A, 0};
    const std::string var = FontPath("SegUIVar.ttf");
    const std::string ui = !g_uiFontOverride.empty() && FileExists(g_uiFontOverride.c_str()) ? g_uiFontOverride
                         : (FileExists(var.c_str()) ? var : FontPath("segoeui.ttf"));
    const std::string semibold = (g_uiFontOverride.empty() && FileExists(FontPath("seguisb.ttf").c_str())) ? FontPath("seguisb.ttf") : ui;
    std::string icons = FontPath("SegoeIcons.ttf");
    if (!FileExists(icons.c_str())) icons = FontPath("segmdl2.ttf");
    const bool haveUi = FileExists(ui.c_str()), haveIcons = FileExists(icons.c_str());

    // Sizes below are Windows em sizes (Fluent type ramp: body 14, caption 12, subtitle 20, title 28)
    // at the monitor's scale, converted to what Dear ImGui expects and rounded to whole pixels so text
    // stays sharp.
    const float textEm = haveUi ? EmToImGui(ui) : 1.0f;
    const float iconEm = haveIcons ? EmToImGui(icons) : 1.0f;
    auto add = [&](const std::string& file, float px, bool withIcons) -> ImFont* {
        ImFont* f = nullptr;
        ImFontConfig cfg;
        cfg.OversampleH = 3;
        cfg.OversampleV = 1;
        cfg.PixelSnapH = true;
        const float size = std::round(px * dpi * textEm);
        if (haveUi) f = io.Fonts->AddFontFromFileTTF(file.c_str(), size, &cfg, textRanges);
        if (!f) {
            ImFontConfig def;
            def.SizePixels = std::round(px * dpi * 1.25f);
            f = io.Fonts->AddFontDefault(&def);
        }
        if (withIcons && haveIcons) {
            ImFontConfig ic;
            ic.MergeMode = true;
            ic.PixelSnapH = true;
            const float isz = std::round(px * dpi * 1.05f * iconEm);
            // centre the icon on the text's x-height
            ic.GlyphOffset = ImVec2(0, std::round((size - isz) * 0.5f + px * dpi * 0.12f));
            ic.GlyphMinAdvanceX = std::round(px * dpi * 1.15f);
            io.Fonts->AddFontFromFileTTF(icons.c_str(), isz, &ic, iconRanges);
        }
        return f;
    };
    fontBody = add(ui, 14.0f * fs, true);
    fontSmall = add(ui, 12.0f * fs, true);
    fontSubtitle = add(semibold, 20.0f * fs, true);
    fontTitle = add(semibold, 28.0f * fs, false);
    {
        static const ImWchar brandRanges[] = {0x0020, 0x007E, 0};
        const std::string bold = FontPath("segoeuib.ttf");
        g_fontBrand = g_fontMark = nullptr;
        if (haveUi && FileExists(bold.c_str())) {
            const float em = EmToImGui(bold);
            g_fontBrand = io.Fonts->AddFontFromFileTTF(bold.c_str(), std::round(28.0f * fs * dpi * em), nullptr, brandRanges);
            g_fontMark = io.Fonts->AddFontFromFileTTF(bold.c_str(), std::round(11.0f * fs * dpi * em), nullptr, brandRanges);
        }
    }
    if (haveIcons) {
        ImFontConfig ic;
        fontIconLarge = io.Fonts->AddFontFromFileTTF(icons.c_str(), std::round(20.0f * dpi * iconEm), &ic, iconRanges);
    }
    if (!fontIconLarge) fontIconLarge = fontSubtitle;
    io.FontDefault = fontBody;

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(11, 7);
    st.ItemSpacing = ImVec2(10, 10);
    st.ItemInnerSpacing = ImVec2(8, 6);
    st.CellPadding = ImVec2(6, 6);
    st.WindowRounding = 8;
    st.ChildRounding = 6;
    st.FrameRounding = 4;
    st.PopupRounding = 8;
    st.ScrollbarRounding = 6;
    st.GrabRounding = 3;
    st.TabRounding = 4;
    st.ScrollbarSize = 10;
    st.GrabMinSize = 8;
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1;
    st.PopupBorderSize = 1;
    st.FrameBorderSize = 1;
    st.SeparatorTextBorderSize = 1;
    st.ScaleAllSizes(dpi);

    ImVec4* c = st.Colors;
    const ImVec4 clear(0, 0, 0, 0);
    c[ImGuiCol_Text] = T.text;
    c[ImGuiCol_TextDisabled] = T.textDim;
    c[ImGuiCol_WindowBg] = mica ? clear : T.solidBg;
    c[ImGuiCol_ChildBg] = clear;
    c[ImGuiCol_PopupBg] = T.dark ? ImVec4(0.17f, 0.17f, 0.17f, 1.0f) : ImVec4(0.98f, 0.98f, 0.98f, 1.0f);
    c[ImGuiCol_Border] = T.stroke;
    c[ImGuiCol_BorderShadow] = clear;
    c[ImGuiCol_FrameBg] = T.control;
    c[ImGuiCol_FrameBgHovered] = T.controlHover;
    c[ImGuiCol_FrameBgActive] = T.controlActive;
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = c[ImGuiCol_PopupBg];
    c[ImGuiCol_MenuBarBg] = clear;
    c[ImGuiCol_ScrollbarBg] = clear;
    auto alpha = [](ImVec4 v, float a) { v.w = a; return v; };   // scrollbar stays subtle
    c[ImGuiCol_ScrollbarGrab] = alpha(T.text, 0.30f);
    c[ImGuiCol_ScrollbarGrabHovered] = alpha(T.text, 0.50f);
    c[ImGuiCol_ScrollbarGrabActive] = alpha(T.text, 0.60f);
    c[ImGuiCol_CheckMark] = T.accentText;
    // Darker, narrower grab so the value printed on the slider stays readable.
    c[ImGuiCol_SliderGrab] = ImVec4(T.accent.x * 0.62f, T.accent.y * 0.62f, T.accent.z * 0.62f, 1.0f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(T.accent.x * 0.75f, T.accent.y * 0.75f, T.accent.z * 0.75f, 1.0f);
    c[ImGuiCol_Button] = T.control;
    c[ImGuiCol_ButtonHovered] = T.controlHover;
    c[ImGuiCol_ButtonActive] = T.controlActive;
    c[ImGuiCol_Header] = ImVec4(T.text.x, T.text.y, T.text.z, 0.06f);
    c[ImGuiCol_HeaderHovered] = ImVec4(T.text.x, T.text.y, T.text.z, 0.08f);
    c[ImGuiCol_HeaderActive] = ImVec4(T.text.x, T.text.y, T.text.z, 0.05f);
    c[ImGuiCol_Separator] = T.stroke;
    c[ImGuiCol_SeparatorHovered] = T.accent;
    c[ImGuiCol_SeparatorActive] = T.accent;
    c[ImGuiCol_ResizeGrip] = clear;
    c[ImGuiCol_ResizeGripHovered] = clear;
    c[ImGuiCol_ResizeGripActive] = clear;
    c[ImGuiCol_TableHeaderBg] = clear;
    c[ImGuiCol_TableBorderStrong] = T.stroke;
    c[ImGuiCol_TableBorderLight] = T.stroke;
    c[ImGuiCol_TableRowBg] = clear;
    c[ImGuiCol_TableRowBgAlt] = ImVec4(T.text.x, T.text.y, T.text.z, 0.03f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(T.accent.x, T.accent.y, T.accent.z, 0.35f);
    c[ImGuiCol_NavHighlight] = T.accent;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.35f);
    c[ImGuiCol_PlotHistogram] = T.accent;
    c[ImGuiCol_PlotLines] = T.accent;
}

std::string g_focusTitle;
int g_focusScroll = 0;
double g_focusUntil = 0.0;

void Focus(const std::string& title) {
    g_focusTitle = title;
    g_focusScroll = 3;   // the page may still be laying itself out
    g_focusUntil = -1.0;
}

// The page scrolls so that what was asked for sits at the top, and a fading frame goes around the whole of it (the row
// with all its lines, or the card under a section heading), not around the heading of the group it belongs to.
bool g_focusRow = false, g_focusCard = false, g_focusCardOpen = false;
float g_focusRowTop = 0.0f;

bool Focused(const char* title) {
    if (g_focusTitle.empty() || g_focusTitle != title) return false;
    if (g_focusUntil < 0) g_focusUntil = ImGui::GetTime() + 3.0;
    if (g_focusUntil <= ImGui::GetTime()) { g_focusTitle.clear(); return false; }
    return true;
}

void ScrollToTop(float screenY) {
    if (g_focusScroll <= 0) return;
    --g_focusScroll;
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    while (w->ParentWindow && (w->ChildFlags & ImGuiChildFlags_AutoResizeY)) w = w->ParentWindow;   // cards do not scroll
    ImGui::SetScrollY(w, std::max(0.0f, w->Scroll.y + screenY - w->InnerRect.Min.y - 12 * g_scale));
}

void FocusFrame(ImVec2 a, ImVec2 b, ImDrawList* dl) {
    ImVec4 c = T.accent;
    c.w = (float)std::clamp(g_focusUntil - ImGui::GetTime(), 0.0, 1.0);
    dl->AddRect(a, b, ImGui::ColorConvertFloat4ToU32(c), 10 * g_scale, 0, 2 * g_scale);
}

void Section(const char* text) {
    if (Focused(text)) {
        ScrollToTop(ImGui::GetCursorScreenPos().y);
        g_focusCard = true;
    }
    ImGui::Dummy(ImVec2(0, 10 * g_scale));
    ImGui::PushFont(fontBody);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

namespace {
struct CardError { std::string card, text; int seen; };   // `seen`: last frame its card was on screen
std::vector<CardError> g_errors;
std::string g_openCard, g_clickCard;
bool g_inCard = false;   // between BeginCard and EndCard
void ErrorText(const std::string& text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, T.danger);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}
}

void ErrorsNewFrame() {
    if (ImGui::IsMouseReleased(0)) g_clickCard.clear();   // the card under the pointer claims it while it is drawn
}

void ReportError(const std::string& text) {
    // raised while its card is being drawn, or afterwards by the click that was made on it
    const std::string card = g_inCard ? g_openCard : g_clickCard;
    for (const CardError& e : g_errors)
        if (e.card == card && e.text == text) return;
    g_errors.push_back({card, text, ImGui::GetFrameCount()});
    if (g_errors.size() > 4) g_errors.erase(g_errors.begin());
}

void LooseErrors() {
    for (const CardError& e : g_errors)
        if (e.card.empty() || ImGui::GetFrameCount() - e.seen > 1) ErrorText(e.text);
}

void ClearErrors() { g_errors.clear(); g_clickCard.clear(); }

void BeginCard(const char* id) {
    g_openCard = id;
    g_inCard = true;
    if (g_focusCard) { g_focusCard = false; g_focusCardOpen = true; }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, T.card);
    ImGui::PushStyleColor(ImGuiCol_Border, T.cardBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * g_scale, 16 * g_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10 * g_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, std::max(1.0f, std::round(g_scale)));
    // stands clear of the edges of the page and of its scroll bar, so the frame is never cut
    ImGui::Indent(3 * g_scale);
    ImGui::BeginChild(id, ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x - 12 * g_scale), 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushTextWrapPos(0.0f);   // plain text wraps at the card's edge instead of running under it
}

void EndCard() {
    for (CardError& e : g_errors)
        if (!e.card.empty() && e.card == g_openCard) { ErrorText(e.text); e.seen = ImGui::GetFrameCount(); }
    g_inCard = false;
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    if (ImGui::IsMouseReleased(0) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()))
        g_clickCard = g_openCard;
    if (g_focusCardOpen) {
        g_focusCardOpen = false;
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        FocusFrame(ImVec2(a.x + g_scale, a.y + g_scale), ImVec2(b.x - g_scale, b.y - g_scale), ImGui::GetWindowDrawList());
    }
    ImGui::Unindent(3 * g_scale);
    ImGui::Dummy(ImVec2(0, 2 * g_scale));
}

namespace {
struct RowState {
    float startY = 0, height = 0;
    float controlX = 0, controlW = 0;   // the control column, window coordinates
};
RowState g_row;
}

float RowControlWidth() { return g_row.controlW; }

void ControlNote(const ImVec4& color, const char* text) {
    ImGui::PushTextWrapPos(g_row.controlX + g_row.controlW);
    ImGui::PushFont(fontSmall);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
}

void RedClose() {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImRect t = w->TitleBarRect();
    const float sz = ImGui::GetFontSize();
    const ImVec2 a(t.Max.x - st.FramePadding.x - sz, t.Min.y + st.FramePadding.y), b(a.x + sz, a.y + sz);
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) || !ImGui::IsMouseHoveringRect(a, b, false)) return;
    const float g = 4 * g_scale, r = sz * 0.27f;
    const ImVec2 m((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    ImDrawList* dl = w->DrawList;
    dl->PushClipRect(t.Min, t.Max, false);
    dl->AddRectFilled(ImVec2(a.x - g, a.y - g), ImVec2(b.x + g, b.y + g), IM_COL32(196, 43, 28, 255), 4 * g_scale);
    dl->AddLine(ImVec2(m.x - r, m.y - r), ImVec2(m.x + r, m.y + r), IM_COL32_WHITE, 1.4f * g_scale);
    dl->AddLine(ImVec2(m.x - r, m.y + r), ImVec2(m.x + r, m.y - r), IM_COL32_WHITE, 1.4f * g_scale);
    dl->PopClipRect();
}

FloatLook::FloatLook(float padX, float padY) {
    ImGuiStyle& style = ImGui::GetStyle();
    pad = style.WindowPadding;
    line = style.Colors[ImGuiCol_Border];
    window = style.WindowBorderSize;
    popup = style.PopupBorderSize;
    style.WindowPadding = ImVec2(padX * g_scale, padY * g_scale);
    style.Colors[ImGuiCol_Border] = T.dark ? ImVec4(0.40f, 0.40f, 0.40f, 1.0f) : ImVec4(0.62f, 0.62f, 0.62f, 1.0f);
    style.WindowBorderSize = style.PopupBorderSize = std::max(2.0f, 2.0f * g_scale);
}

FloatLook::~FloatLook() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = pad;
    style.Colors[ImGuiCol_Border] = line;
    style.WindowBorderSize = window;
    style.PopupBorderSize = popup;
}

bool BeginPopup(const char* id) {
    const FloatLook look(18, 16);
    return ImGui::BeginPopup(id);
}

bool BeginDialog(const char* name) {
    ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 framePad = style.FramePadding;
    style.FramePadding = ImVec2(18 * g_scale, 13 * g_scale);   // a taller title bar and taller buttons
    bool open = false;
    {
        const FloatLook look(38, 32);
        open = ImGui::BeginPopupModal(name, nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    }
    style.FramePadding = framePad;
    return open;
}

void BeginRow(const char* icon, const char* title, const char* desc, float controlWidth) {
    const float s = g_scale;
    tips::BeginRow(title, desc);
    if (Focused(title)) {
        g_focusRow = true;
        g_focusRowTop = ImGui::GetCursorScreenPos().y;
        ScrollToTop(g_focusRowTop);
    }
    const float x0 = ImGui::GetCursorPosX();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float lineH = ImGui::GetTextLineHeight();
    const float smallH = fontSmall->FontSize;
    const float textH = lineH + (desc && *desc ? smallH + 2 * s : 0);
    const float rowH = std::max(textH, ImGui::GetFrameHeight()) + 12 * s;
    g_row.startY = ImGui::GetCursorPosY();
    g_row.height = rowH;
    float tx = x0;
    if (icon && *icon) {
        ImGui::SetCursorPos(ImVec2(x0, g_row.startY + (rowH - lineH) * 0.5f));
        ImGui::TextUnformatted(icon);
        tx = x0 + 30 * s;
    }
    // A control too wide to leave the text a fair share of the row goes under the text instead.
    if (controlWidth > avail * 0.58f) {
        const float textW = avail - (tx - x0);
        ImGui::SetCursorPos(ImVec2(tx, g_row.startY + 6 * s));
        ImGui::PushTextWrapPos(tx + textW);
        ImGui::TextUnformatted(title);
        if (desc && *desc) {
            ImGui::SetCursorPos(ImVec2(tx, ImGui::GetCursorPosY() - 2 * s));
            ImGui::PushFont(fontSmall);
            ImGui::PushStyleColor(ImGuiCol_Text, T.textDim);
            ImGui::TextUnformatted(desc);
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        ImGui::PopTextWrapPos();
        g_row.controlX = tx;
        g_row.controlW = std::min(controlWidth, textW);
        ImGui::SetCursorPos(ImVec2(tx, ImGui::GetCursorPosY() + 4 * s));
        g_row.height = 0;
        ImGui::SetNextItemWidth(g_row.controlW);
        ImGui::BeginGroup();
        return;
    }
    const float leftW = avail - controlWidth - (tx - x0) - 12 * s;
    ImGui::SetCursorPos(ImVec2(tx, g_row.startY + (rowH - textH) * 0.5f));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + leftW);
    ImGui::TextUnformatted(title);
    if (desc && *desc) {
        ImGui::SetCursorPos(ImVec2(tx, ImGui::GetCursorPosY() - 4 * s + 2 * s));
        ImGui::PushFont(fontSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, T.textDim);
        ImGui::TextUnformatted(desc);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    // A wrapped description may be taller than planned.
    g_row.height = std::max(g_row.height, ImGui::GetCursorPosY() - g_row.startY + 4 * s);
    g_row.controlX = x0 + avail - controlWidth;
    g_row.controlW = controlWidth;
    ImGui::SetCursorPos(ImVec2(g_row.controlX, g_row.startY + (g_row.height - ImGui::GetFrameHeight()) * 0.5f));
    ImGui::SetNextItemWidth(controlWidth);
    ImGui::BeginGroup();
}

void EndRow() {
    tips::EndRow();
    ImGui::EndGroup();
    const float endY = std::max(ImGui::GetCursorPosY(), g_row.startY + g_row.height);
    ImGui::SetCursorPosY(endY);
    if (g_focusRow) {
        g_focusRow = false;
        const ImVec2 q = ImGui::GetCursorScreenPos();
        FocusFrame(ImVec2(q.x - 8 * g_scale, g_focusRowTop - 3 * g_scale), ImVec2(q.x + ImGui::GetContentRegionAvail().x + 8 * g_scale, q.y + 3 * g_scale), ImGui::GetWindowDrawList());
    }
    ImGui::Dummy(ImVec2(0, 0));
}

void RowSeparator() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y), Col(T.stroke));
    ImGui::Dummy(ImVec2(0, 4 * g_scale));
}

bool Toggle(const char* id, bool* v) {
    const float s = g_scale;
    const ImVec2 size(40 * s, 20 * s);
    ImVec2 p = ImGui::GetCursorScreenPos();
    // align to frame height
    p.y += (ImGui::GetFrameHeight() - size.y) * 0.5f;
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(id, size);
    if (clicked) *v = !*v;
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = size.y * 0.5f;
    const ImVec2 b(p.x + size.x, p.y + size.y);
    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const float a = disabled ? 0.4f : 1.0f;
    if (*v) {
        dl->AddRectFilled(p, b, Col(hovered ? T.accentHover : T.accent, a), r);
        const float kr = (hovered ? 7.0f : 6.0f) * s;
        dl->AddCircleFilled(ImVec2(b.x - r, p.y + r), kr, Col(T.accentText, a));
    } else {
        dl->AddRectFilled(p, b, Col(hovered ? T.controlHover : T.control, a), r);
        dl->AddRect(p, b, Col(T.textDim, a), r, 0, 1.0f * s);
        const float kr = (hovered ? 6.0f : 5.0f) * s;
        dl->AddCircleFilled(ImVec2(p.x + r, p.y + r), kr, Col(T.textDim, a));
    }
    return clicked;
}

bool Check(const char* label, bool* v) {
    const float s = g_scale;
    const float box = std::round(18 * s);
    if (ImGui::GetCurrentWindow()->DC.IsSameLine && box + 10 * s + ImGui::CalcTextSize(label, nullptr, true).x > ImGui::GetContentRegionAvail().x)
        ImGui::NewLine();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float wrap = std::max(60 * s, ImGui::GetContentRegionAvail().x - box - 10 * s);
    const ImVec2 textSize = ImGui::CalcTextSize(label, nullptr, true, wrap);
    const float lineH = std::max(ImGui::GetFrameHeight(), textSize.y);
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("##chk", ImVec2(box + 10 * s + textSize.x, lineH));
    ImGui::PopID();
    tips::Offer(label);
    if (clicked) *v = !*v;
    const bool dis = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const bool hovered = ImGui::IsItemHovered() && !dis;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(p.x, p.y + (lineH - box) * 0.5f), b(a.x + box, a.y + box);
    const float r = 4 * s;
    if (*v) {
        dl->AddRectFilled(a, b, Col(hovered ? T.accentHover : T.accent, dis ? 0.45f : 1.0f), r);
        // small, thin check mark (about half the box), like Windows 11
        const ImVec2 pts[3] = {ImVec2(a.x + box * 0.28f, a.y + box * 0.52f), ImVec2(a.x + box * 0.44f, a.y + box * 0.67f),
                               ImVec2(a.x + box * 0.73f, a.y + box * 0.36f)};
        dl->AddPolyline(pts, 3, Col(T.accentText, dis ? 0.45f : 1.0f), ImDrawFlags_None, std::max(1.0f, 1.6f * s));
    } else {
        dl->AddRectFilled(a, b, Col(hovered ? T.controlHover : T.control), r);
        dl->AddRect(a, b, Col(T.textDim, dis ? 0.45f : 1.0f), r, 0, std::max(1.0f, 1.0f * s));
    }
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(b.x + 10 * s, p.y + (lineH - textSize.y) * 0.5f), Col(T.text, dis ? 0.45f : 1.0f), label,
                ImGui::FindRenderedTextEnd(label), wrap);
    return clicked;
}

// A fixed-size button grows when its label (larger text, another font or language) would not fit, and a label wider
// than the whole column breaks into lines. `text` receives the label to draw (same "##id" part).
static const char* FitLabel(const char* label, ImVec2& size, std::string& text) {
    const float pad = ImGui::GetStyle().FramePadding.x * 2, avail = ImGui::GetContentRegionAvail().x;
    const float need = ImGui::CalcTextSize(label, nullptr, true).x + pad;
    if (size.x > 0 && need > size.x) size.x = std::min(need, std::max(size.x, avail));
    if (size.x > avail && avail >= 90 * g_scale) size.x = avail;   // never wider than the column
    const float width = size.x > 0 ? std::min(size.x, avail) : need;
    if (need <= avail || avail < 90 * g_scale) return label;
    const char* id = strstr(label, "##");
    const std::string shown = id ? std::string(label, id) : std::string(label);
    std::string line;
    int lines = 1;
    for (size_t p = 0; p < shown.size();) {
        size_t e = shown.find(' ', p);
        if (e == std::string::npos) e = shown.size();
        const std::string word = shown.substr(p, e - p);
        const std::string next = line.empty() ? word : line + " " + word;
        if (!line.empty() && !word.empty() && ImGui::CalcTextSize(next.c_str()).x > avail - pad) { text += "\n"; line = word; ++lines; }
        else { if (!line.empty()) text += " "; line = next; }
        text += word;
        p = e + 1;
    }
    if (id) text += id;
    size.x = width > avail || size.x > 0 ? avail : 0;
    const float h = lines * ImGui::GetTextLineHeight() + ImGui::GetStyle().FramePadding.y * 2;
    if (size.y < h) size.y = h;
    return text.c_str();
}

// A text button that does not fit beside the previous one goes to the next line.
static void WrapButton(const char* label, const ImVec2& size) {
    const float w = size.x > 0 ? size.x : ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
    if (w > 60 * g_scale && ImGui::GetCurrentWindow()->DC.IsSameLine && w > ImGui::GetContentRegionAvail().x + 2.0f) ImGui::NewLine();   // 2 px: rounding of shared widths
}

bool AccentButton(const char* label, const ImVec2& size) {
    WrapButton(label, size);
    ImGui::PushStyleColor(ImGuiCol_Button, T.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, T.accentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, T.accentActive);
    ImGui::PushStyleColor(ImGuiCol_Text, T.accentText);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImVec2 sz = size;
    std::string wrapped;
    const char* shownLabel = FitLabel(label, sz, wrapped);
    const bool r = ImGui::Button(shownLabel, sz);
    ImGui::PopStyleColor(5);
    return r;
}

bool SubtleButton(const char* label, const ImVec2& size) {
    WrapButton(label, size);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImVec2 sz = size;
    std::string wrapped;
    const char* shownLabel = FitLabel(label, sz, wrapped);
    const bool r = ImGui::Button(shownLabel, sz);
    ImGui::PopStyleColor(2);
    return r;
}

bool Segmented(const char* id, int* value, const char* const* items, int count, float width) {
    ImGui::PushID(id);
    const float s = g_scale;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float total = width > 0 ? std::min(width, avail) : avail;
    // As many segments per line as their labels allow (all of them when they fit, else several lines).
    float widest = 0;
    for (int i = 0; i < count; ++i) widest = std::max(widest, ImGui::CalcTextSize(items[i], nullptr, true).x);
    const float need = widest + ImGui::GetStyle().FramePadding.x * 2 + 4 * s;
    const int perLine = std::clamp(static_cast<int>((total + 2 * s) / (need + 2 * s)), 1, count);
    const int lines = (count + perLine - 1) / perLine;
    const int cols = (count + lines - 1) / lines;   // balanced lines
    const float w = (total - (cols - 1) * 2 * s) / cols;
    bool changed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * s, 2 * s));
    for (int i = 0; i < count; ++i) {
        if (i % cols) ImGui::SameLine();
        const bool sel = *value == i;
        // the chosen one only changes colour: it must keep exactly the place and size it had
        if (sel) {
            ImGui::PushStyleColor(ImGuiCol_Button, T.accent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, T.accentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, T.accentActive);
            ImGui::PushStyleColor(ImGuiCol_Text, T.accentText);
        }
        if (ImGui::Button(items[i], ImVec2(w, 0))) {
            if (*value != i) changed = true;
            *value = i;
        }
        if (sel) ImGui::PopStyleColor(4);
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

bool Tabs(const char* id, int* value, const char* const* labels, int count) {
    const float s = g_scale;
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float avail = ImGui::GetContentRegionAvail().x;
    const float h = 34 * s;
    float textW = 0;   // tighten the padding before a row of tabs wraps
    for (int i = 0; i < count; ++i) textW += ImGui::CalcTextSize(labels[i], nullptr, true).x;
    const float fit = std::floor((avail - textW) / (2.0f * (float)count));
    const float pad = fit >= 14 * s || fit < 6 * s ? 14 * s : fit;
    bool changed = false;
    float x = 0;
    ImVec2 lineStart = ImGui::GetCursorScreenPos();
    float lineEndX = lineStart.x + avail;
    for (int i = 0; i < count; ++i) {
        const ImVec2 ts = ImGui::CalcTextSize(labels[i], nullptr, true);
        const float w = ts.x + pad * 2;
        if (i > 0 && x + w > avail) x = 0;   // next line
        else if (i > 0) ImGui::SameLine(0, 0);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("tab", ImVec2(w, h)) && *value != i) { *value = i; changed = true; }
        ImGui::PopID();
        tips::Offer(labels[i]);
        const bool hov = ImGui::IsItemHovered(), sel = *value == i;
        if (hov && !sel) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h - 3 * s), Col(ImVec4(T.text.x, T.text.y, T.text.z, 0.05f)), 5 * s);
        dl->AddText(ImVec2(p.x + pad, p.y + (h - ts.y) * 0.5f - 1 * s), Col(sel ? T.text : T.textDim), labels[i]);
        if (sel) dl->AddRectFilled(ImVec2(p.x + pad * 0.5f, p.y + h - 3 * s), ImVec2(p.x + w - pad * 0.5f, p.y + h), Col(T.accent), 2 * s);
        x += w;
    }
    const ImVec2 end = ImGui::GetCursorScreenPos();
    dl->AddLine(ImVec2(lineStart.x, end.y), ImVec2(lineEndX, end.y), Col(T.stroke), 1.0f);
    ImGui::Dummy(ImVec2(0, 10 * s));
    ImGui::PopID();
    return changed;
}

void ComboChevron() {
    const float s = g_scale;
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float cx = mx.x - 16 * s, cy = (mn.y + mx.y) * 0.5f, w = 4.5f * s;
    const ImU32 col = Col(T.textDim);
    const ImVec2 pts[3] = {ImVec2(cx - w, cy - w * 0.5f), ImVec2(cx, cy + w * 0.5f), ImVec2(cx + w, cy - w * 0.5f)};
    ImGui::GetWindowDrawList()->AddPolyline(pts, 3, col, ImDrawFlags_None, std::max(1.2f, 1.5f * s));
}

bool SeekBar(const char* id, float* v, float lo, float hi, float width) {
    const float s = g_scale, knob = 7 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = std::max(4 * knob, width > 0 ? width : ImGui::GetContentRegionAvail().x), h = 18 * s;
    ImGui::InvisibleButton(id, ImVec2(w, h));
    tips::Offer(id);
    const bool active = ImGui::IsItemActive(), hot = active || ImGui::IsItemHovered();
    const float x0 = p.x + knob, len = w - 2 * knob, mid = std::round(p.y + h * 0.5f);
    bool changed = false;
    if (active) {
        const float next = lo + (hi - lo) * std::clamp((ImGui::GetIO().MousePos.x - x0) / len, 0.0f, 1.0f);
        if (next != *v) { *v = next; changed = true; }
    }
    const float f = hi > lo ? std::clamp((*v - lo) / (hi - lo), 0.0f, 1.0f) : 0.0f, x = x0 + len * f;
    const float half = (hot ? 2.5f : 1.5f) * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x0, mid - half), ImVec2(x0 + len, mid + half), Col(ImVec4(T.text.x, T.text.y, T.text.z, 0.22f)), half);
    dl->AddRectFilled(ImVec2(x0, mid - half), ImVec2(x, mid + half), Col(T.accent), half);
    dl->AddCircleFilled(ImVec2(x, mid), (hot ? knob : 5.5f * s), Col(T.accent));
    return changed;
}

void Brand(float maxWidth, const char* suffix) {
    ImFont* big = g_fontBrand ? g_fontBrand : fontTitle;
    ImFont* small = g_fontMark ? g_fontMark : fontSmall;
    float size = big->FontSize, mark = std::round(size * 1.35f), gap = size * 0.3f;
    float winW = big->CalcTextSizeA(size, FLT_MAX, 0, "Win").x, dcpW = big->CalcTextSizeA(size, FLT_MAX, 0, "DCP").x;
    float sufW = suffix ? gap + big->CalcTextSizeA(size, FLT_MAX, 0, suffix).x : 0.0f;
    const float k = std::min(1.0f, maxWidth / (mark + gap + winW + dcpW + sufW));   // large text: shrink, never cut
    size *= k; mark *= k; gap *= k; winW *= k; dcpW *= k; sufW *= k;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // a film reel: a disc, four holes in a cross (clockwise from the top) with one letter in each, and the hub (the same shape as windcp.ico)
    const float half = mark * 0.5f, reach = half * 0.565f, hole = half * 0.365f;
    const ImVec2 c(p.x + half, p.y + half);
    const ImU32 blue = Col(T.accent), ink = IM_COL32(6, 19, 28, 255), white = IM_COL32(255, 255, 255, 255);
    dl->AddCircleFilled(c, half, blue, 48);
    dl->AddCircleFilled(c, half * 0.11f, ink, 16);
    static const char* letters[4] = {"W", "D", "C", "P"};
    const float markSize = std::min(small->FontSize * k, hole * 1.9f);
    for (int i = 0; i < 4; ++i) {
        static const float arms[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
        const ImVec2 h(c.x + arms[i][0] * reach, c.y + arms[i][1] * reach);
        dl->AddCircleFilled(h, hole, ink, 24);
        const ImVec2 ts = small->CalcTextSizeA(markSize, FLT_MAX, 0, letters[i]);
        dl->AddText(small, markSize, ImVec2(std::round(h.x - ts.x * 0.5f), std::round(h.y - ts.y * 0.5f)), white, letters[i]);
    }
    const float x = p.x + mark + gap, y = std::round(p.y + (mark - size) * 0.5f);
    dl->AddText(big, size, ImVec2(x, y), blue, "Win");
    dl->AddText(big, size, ImVec2(x + winW, y), Col(T.text), "DCP");
    if (suffix) dl->AddText(big, size, ImVec2(x + winW + dcpW + gap, y), Col(T.text), suffix);
    ImGui::Dummy(ImVec2(mark + gap + winW + dcpW + sufW, mark));
}

bool BeginCombo(const char* label, const char* preview) {
    const float s = g_scale;
    ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth(), fontSize = ImGui::GetFontSize(), padY = style.FramePadding.y;
    const float wrap = std::max(w - style.FramePadding.x - 28 * s, fontSize);
    const float textH = std::max(fontSize, ImGui::CalcTextSize(preview, nullptr, false, wrap).y);
    const bool tall = ImGui::CalcTextSize(preview).x > wrap;
    ImDrawList* dl = ImGui::GetWindowDrawList();   // of this window: once open, the popup is the current one
    if (tall) style.FramePadding.y = padY + (textH - fontSize) * 0.5f;
    const float h = fontSize + style.FramePadding.y * 2;
    bool open = false;
    {
        const FloatLook look(10, 10);
        open = ImGui::BeginCombo(label, tall ? "" : preview, ImGuiComboFlags_NoArrowButton);
    }
    style.FramePadding.y = padY;
    if (tall)
        dl->AddText(ImGui::GetFont(), fontSize, ImVec2(p.x + style.FramePadding.x, p.y + (h - textH) * 0.5f), Col(T.text), preview, nullptr, wrap);
    const float cx = p.x + w - 16 * s, cy = p.y + h * 0.5f, a = 4.5f * s;
    const ImVec2 pts[3] = {ImVec2(cx - a, cy - a * 0.5f), ImVec2(cx, cy + a * 0.5f), ImVec2(cx + a, cy - a * 0.5f)};
    dl->AddPolyline(pts, 3, Col(T.textDim), ImDrawFlags_None, std::max(1.2f, 1.5f * s));
    if (!open) tips::Offer(label);
    return open;
}

bool Combo(const char* label, int* current, const char* const* items, int count) {
    bool changed = false;
    const char* preview = *current >= 0 && *current < count ? items[*current] : "";
    const bool open = BeginCombo(label, preview);
    if (open) {
        for (int i = 0; i < count; ++i) {
            const bool on = *current == i;
            if (ImGui::Selectable(items[i], on) && !on) { *current = i; changed = true; }
            if (on) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool NavItem(const char* icon, const char* label, bool selected) {
    const float s = g_scale;
    const float w = ImGui::GetContentRegionAvail().x, h = 36 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("nav", ImVec2(w, h));
    ImGui::PopID();
    tips::Offer(label);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected || hovered)
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h),
                          Col(ImVec4(T.text.x, T.text.y, T.text.z, selected ? 0.07f : 0.045f)), 5 * s);
    if (selected)
        dl->AddRectFilled(ImVec2(p.x, p.y + h * 0.3f), ImVec2(p.x + 3 * s, p.y + h * 0.7f), Col(T.accent), 2 * s);
    const float ty = p.y + (h - ImGui::GetTextLineHeight()) * 0.5f;
    dl->AddText(ImVec2(p.x + 14 * s, ty), Col(T.text), icon);
    const ImVec2 lp(p.x + 46 * s, ty);
    if (ImGui::CalcTextSize(label).x > p.x + w - 8 * s - lp.x) {   // still too long: cut with "…", full name in the tooltip
        ImGui::PushStyleColor(ImGuiCol_Text, T.text);
        ImGui::RenderTextEllipsis(dl, lp, ImVec2(p.x + w - 8 * s, p.y + h), p.x + w - 8 * s, p.x + w - 8 * s, label, nullptr, nullptr);
        ImGui::PopStyleColor();
        if (hovered) ImGui::SetTooltip("%s", label);
    } else {
        dl->AddText(lp, Col(T.text), label);
    }
    return clicked;
}

void VuMeter(const char* id, const float* levels, int channels, const ImVec2& size, const char* const* labels) {
    const float s = g_scale;
    ImGui::PushID(id);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float labelH = labels ? fontSmall->FontSize + 2 * s : 0;
    const float barH = size.y - labelH;
    const float gap = 2 * s;
    const float bw = std::max(2.0f, (size.x - gap * (channels - 1)) / std::max(1, channels));
    auto yFor = [&](float db) { return p.y + barH * (1.0f - (std::clamp(db, -60.0f, 0.0f) + 60.0f) / 60.0f); };
    const ImU32 green = IM_COL32(64, 200, 96, 255), yellow = IM_COL32(240, 200, 50, 255), red = IM_COL32(240, 70, 60, 255);
    for (int c = 0; c < channels; ++c) {
        const float x0 = p.x + c * (bw + gap), x1 = x0 + bw;
        dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + barH), Col(T.control, 1.6f), 2 * s);
        const float lv = levels[c];
        const float db = lv > 1e-6f ? 20.0f * std::log10(lv) : -100.0f;
        if (db > -60) {
            const float yTop = yFor(db);
            // segments: <-12 green, -12..-3 yellow, >-3 red
            const float yG = yFor(-12), yY = yFor(-3);
            dl->AddRectFilled(ImVec2(x0, std::max(yTop, yG)), ImVec2(x1, p.y + barH), green);
            if (yTop < yG) dl->AddRectFilled(ImVec2(x0, std::max(yTop, yY)), ImVec2(x1, yG), yellow);
            if (yTop < yY) dl->AddRectFilled(ImVec2(x0, yTop), ImVec2(x1, yY), red);
        }
        if (labels && labels[c]) {
            ImGui::PushFont(fontSmall);
            const ImVec2 ts = ImGui::CalcTextSize(labels[c]);
            dl->AddText(ImVec2(x0 + (bw - ts.x) * 0.5f, p.y + barH + 1 * s), Col(T.textDim), labels[c]);
            ImGui::PopFont();
        }
    }
    // dB ticks
    for (float t : {-6.0f, -12.0f, -24.0f, -48.0f}) {
        const float y = yFor(t);
        dl->AddLine(ImVec2(p.x - 2 * s, y), ImVec2(p.x, y), Col(T.textFaint));
    }
    if (ImGui::IsMouseHoveringRect(p, ImVec2(p.x + size.x, p.y + size.y))) {
        ImGui::BeginTooltip();
        for (int c = 0; c < channels; ++c) {
            const float db = levels[c] > 1e-6f ? 20.0f * std::log10(levels[c]) : -100.0f;
            ImGui::Text("%s  %s", labels && labels[c] ? labels[c] : "", db > -100 ? (std::to_string((int)std::round(db)) + " dB").c_str() : "-inf");
        }
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

void Logo(float size, bool recording, bool paused) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size, size));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(p.x + size * 0.5f, p.y + size * 0.5f);
    const float r = size * 0.5f;
    dl->AddCircleFilled(c, r, IM_COL32(44, 45, 49, 255), 48);
    dl->AddCircle(c, r * 0.80f, IM_COL32(205, 207, 214, 235), 48, std::max(1.0f, size * 0.075f));
    const ImU32 dot = paused ? IM_COL32(250, 184, 38, 255) : IM_COL32(229, 72, 77, 255);
    float dr = r * 0.44f;
    if (recording && !paused) dr *= 0.92f + 0.08f * std::sin(static_cast<float>(ImGui::GetTime()) * 5.0f);
    dl->AddCircleFilled(c, dr, dot, 40);
}

void HelpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled(ICON_INFO);
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

} // namespace fl

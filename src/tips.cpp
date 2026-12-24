#include "tips.h"

#include <cstdio>
#include <cstring>
#include <set>

#include "i18n.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace tips {
namespace {

// key: "##id", a full label, or the button text in both languages as "Español|English".
struct Tip { const char* key; const char* es; const char* en; };

const Tip kTips[] = {
#include "tips_table.inc"
};

std::string g_rowTitle, g_rowDesc;
bool g_inRow = false;
std::string g_text, g_key;      // the candidate of this frame
int g_rank = 0;                 // 0 none, 1 row text, 2 own text
std::string g_shownKey;
double g_since = 0;
bool g_audit = false;
std::set<std::string> g_missing;
std::vector<std::string> g_over;   // this frame
ImGuiID g_overId = 0;

// The visible part of a label without its leading icon glyphs.
std::string Visible(const char* label) {
    const char* end = std::strstr(label, "##");
    const char* p = label;
    while (end ? p < end : *p != 0) {
        const unsigned char c = (unsigned char)*p;
        if (c == ' ') ++p;
        else if (c == 0xEE || c == 0xEF) p += 3;   // private use area: the icon font
        else break;
    }
    std::string v = end ? std::string(p, end) : std::string(p);
    for (char& c : v)
        if (c == '\n') c = ' ';   // a long button label is wrapped before it is drawn
    return v;
}

bool KeyHas(const char* key, const std::string& part) {
    const char* p = key;
    while (true) {
        const char* bar = std::strchr(p, '|');
        const size_t n = bar ? (size_t)(bar - p) : std::strlen(p);
        if (part.size() == n && part.compare(0, n, p, n) == 0) return true;
        if (!bar) return false;
        p = bar + 1;
    }
}

const Tip* Find(const char* label) {
    for (const Tip& t : kTips)
        if (std::strcmp(t.key, label) == 0) return &t;
    if (const char* hash = std::strstr(label, "##"))
        for (const Tip& t : kTips)
            if (std::strcmp(t.key, hash) == 0) return &t;
    const std::string v = Visible(label);
    if (v.empty()) return nullptr;
    for (const Tip& t : kTips)
        if (t.key[0] != '#' && KeyHas(t.key, v)) return &t;
    return nullptr;
}

} // namespace

void Offer(const char* label) {
    if (!label || !*label) return;
    ImGuiContext& g = *GImGui;
    const Tip* t = Find(label);
    const bool popup = (g.CurrentWindow->Flags & ImGuiWindowFlags_Popup) != 0;
    if (g_audit && !t && !popup && std::strcmp(label, "##chk") != 0 && std::strcmp(label, "nav") != 0 && std::strcmp(label, "tab") != 0)
        g_missing.insert(std::string(label) + (g_inRow ? "  [row: " + g_rowTitle + "]" : "  [no row]"));
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;
    if (t) {
        g_text = tr(t->es, t->en);
        g_key = label + std::to_string(g.LastItemData.ID);
        g_rank = 2;
    } else if (g_inRow && !popup && g_rank < 2 && !g_rowDesc.empty()) {
        g_text = g_rowTitle + ": " + g_rowDesc;
        g_key = label + std::to_string(g.LastItemData.ID);
        g_rank = 1;
    }
}

void BeginRow(const char* title, const char* desc) {
    g_inRow = true;
    g_rowTitle = title ? title : "";
    g_rowDesc = desc ? desc : "";
}

void EndRow() { g_inRow = false; }

void Show() {
    g_inRow = false;
    if (g_rank == 0 || ImGui::IsAnyItemActive()) { g_shownKey.clear(); g_rank = 0; return; }
    g_rank = 0;
    const double now = ImGui::GetTime();
    if (g_key != g_shownKey) { g_shownKey = g_key; g_since = now; }
    if (now - g_since < 0.45) return;
    const ImGuiWindow* other = ImGui::FindWindowByName("##Tooltip_00");
    if (other && other->Active) return;   // the control already has its own tooltip
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::TextUnformatted(g_text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

void Enable() { ImGui::GetCurrentContext()->TestEngineHookItems = true; }

void StartAudit() { g_audit = true; }

std::vector<std::string> AuditReport() { return std::vector<std::string>(g_missing.begin(), g_missing.end()); }

std::vector<std::string> TakeOverflow() {
    std::vector<std::string> out;
    out.swap(g_over);
    g_overId = 0;
    return out;
}

void CheckBounds(ImGuiID id, const ImRect& bb) {
    if (!g_audit || !id) return;
    ImGuiWindow* w = GImGui->CurrentWindow;
    if (w->ScrollMax.x > 0 || (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_HorizontalScrollbar))) return;
    const ImRect& clip = w->ClipRect;
    if (bb.Max.y <= clip.Min.y || bb.Min.y >= clip.Max.y) return;   // scrolled out of view
    if (bb.Max.x <= clip.Max.x + 3 && bb.Min.x >= clip.Min.x - 3) return;
    char b[256];
    std::snprintf(b, sizeof(b), "item x %.0f..%.0f y %.0f, area %.0f..%.0f", bb.Min.x, bb.Max.x, bb.Min.y, clip.Min.x, clip.Max.x);
    g_over.push_back(b);
    g_overId = id;
}

void NameOverflow(ImGuiID id, const char* label) {
    if (id == g_overId && label && !g_over.empty()) { g_over.back() += std::string("  ") + label; g_overId = 0; }
}

} // namespace tips

// The hooks Dear ImGui calls when IMGUI_ENABLE_TEST_ENGINE is defined.
void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& bb, const ImGuiLastItemData*) { tips::CheckBounds(id, bb); }
void ImGuiTestEngineHook_ItemInfo(ImGuiContext* ctx, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (ctx->CurrentWindow && id != ctx->CurrentWindow->ID) { tips::NameOverflow(id, label); tips::Offer(label); }
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return ""; }

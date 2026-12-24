// Audio meters shared by the monitor, the timeline, the mixer and the player: one bank that follows whatever is sounding.
// Green below -18 dBFS, yellow to -9, orange to -3, red above. A channel that reached full scale keeps its number in red
// until the meters are clicked. Included by ui.cpp inside its namespace.

struct MeterBank {
    float level[16] = {};     // what the bars show (linear, falling slowly)
    float hold[16] = {};      // highest of the last seconds
    float holdAge[16] = {};
    bool clipped[16] = {};
    int frame = -1;
    std::string source;
} g_meters;

const char* MeterName(int c, bool seven) {
    static const char* n51[16] = {"L", "R", "C", "LFE", "Ls", "Rs", "HI", "VI", "9", "10", "Lrs", "Rrs", "13", "14", "SL", "16"};
    if (seven && c == 4) return "Lss";
    if (seven && c == 5) return "Rss";
    return n51[c & 15];
}

void ResetClips() {
    for (int c = 0; c < 16; ++c) { g_meters.clipped[c] = false; g_meters.hold[c] = 0; }
}

// Once per frame: take the peaks of the DCP player or of the programme's sound.
void UpdateMeters() {
    if (g_meters.frame == ImGui::GetFrameCount()) return;
    g_meters.frame = ImGui::GetFrameCount();
    const std::string source = std::string(S.input) + "|" + S.playerDir;
    if (source != g_meters.source) { g_meters.source = source; ResetClips(); }
    const float dt = std::min(0.1f, ImGui::GetIO().DeltaTime);
    const bool dcp = S.monMode == 1;
    for (int c = 0; c < 16; ++c) {
        float v = 0.0f;
        if (dcp) v = S.player.Playing() ? S.player.ChannelPeak(c) : 0.0f;
        else v = S.monAudio.Running() ? S.monAudio.Peak(c) : 0.0f;
        g_meters.level[c] = std::max(v, g_meters.level[c] * std::pow(0.02f, dt));   // about -34 dB a second
        g_meters.holdAge[c] += dt;
        if (v >= g_meters.hold[c] || g_meters.holdAge[c] > 2.0f) { g_meters.hold[c] = v; g_meters.holdAge[c] = 0; }
        if (v >= 0.9999f) g_meters.clipped[c] = true;
    }
}

// The channels to show: the DCP positions in use.
std::vector<int> MeterChannels(bool seven) {
    std::vector<int> v = {0, 1, 2, 3, 4, 5, 6, 7};
    if (seven) { v.push_back(10); v.push_back(11); }
    return v;
}

float MeterDb(float v) { return v > 1e-6f ? 20.0f * std::log10(v) : -120.0f; }

// One vertical bar from -60 to 0 dBFS in the four colours.
void MeterBar(ImDrawList* dl, ImVec2 a, ImVec2 b, float value) {
    const float s = fl::Scale(), h = b.y - a.y;
    dl->AddRectFilled(a, b, IM_COL32(24, 24, 24, 255), 2 * s);
    const float db = MeterDb(value);
    const float bounds[] = {-60.0f, -18.0f, -9.0f, -3.0f, 0.0f};
    const ImU32 colour[] = {IM_COL32(64, 200, 96, 255), IM_COL32(236, 210, 60, 255), IM_COL32(245, 148, 40, 255), IM_COL32(240, 66, 60, 255)};
    for (int i = 0; i < 4; ++i) {
        const float top = std::min(db, bounds[i + 1]);
        if (top <= bounds[i]) break;
        dl->AddRectFilled(ImVec2(a.x, b.y - h * (top + 60.0f) / 60.0f), ImVec2(b.x, b.y - h * (bounds[i] + 60.0f) / 60.0f), colour[i]);
    }
}

// The channels and the master in the box p..p+size: peak number on top, bar, name. Returns true when clicked (the
// warnings are cleared then).
bool DrawMeterBank(ImDrawList* dl, ImVec2 p, ImVec2 size, bool seven, const char* id) {
    UpdateMeters();
    const float s = fl::Scale();
    const std::vector<int> ch = MeterChannels(seven);
    ImGui::PushFont(fl::fontSmall);
    const float line = ImGui::GetTextLineHeight();
    const float step = std::min(34.0f * s, size.x / ((float)ch.size() + 1.6f)), bw = step * 0.45f;
    const float top = p.y + line + 2 * s, bottom = p.y + size.y - line - 2 * s;
    auto column = [&](float x, const char* name, float level, float hold, bool clip) {
        MeterBar(dl, ImVec2(x + (step - bw) * 0.5f, top), ImVec2(x + (step + bw) * 0.5f, bottom), level);
        if (hold > 1e-3f) {
            const float y = bottom - (bottom - top) * std::clamp((MeterDb(hold) + 60.0f) / 60.0f, 0.0f, 1.0f);
            dl->AddLine(ImVec2(x + (step - bw) * 0.5f, y), ImVec2(x + (step + bw) * 0.5f, y), IM_COL32(235, 235, 235, 220), 1.5f * s);
        }
        char num[16];
        if (clip) std::snprintf(num, sizeof(num), "%+.0f", std::max(0.0f, MeterDb(hold)));
        else if (hold > 1e-3f) std::snprintf(num, sizeof(num), "%.0f", MeterDb(hold));
        else num[0] = 0;
        if (clip && !num[0]) std::snprintf(num, sizeof(num), "0");
        const ImVec2 n = ImGui::CalcTextSize(num), t = ImGui::CalcTextSize(name);
        dl->AddText(ImVec2(x + (step - n.x) * 0.5f, p.y), ImGui::ColorConvertFloat4ToU32(clip ? fl::T.danger : fl::T.textDim), num);
        dl->AddText(ImVec2(x + (step - t.x) * 0.5f, bottom + 2 * s), ImGui::ColorConvertFloat4ToU32(clip ? fl::T.danger : fl::T.textFaint), name);
    };
    float master = 0.0f, masterHold = 0.0f;
    bool masterClip = false;
    float x = p.x;
    for (int c : ch) {
        column(x, MeterName(c, seven), g_meters.level[c], g_meters.hold[c], g_meters.clipped[c]);
        x += step;
    }
    for (int c = 0; c < 16; ++c) {
        master = std::max(master, g_meters.level[c]);
        masterHold = std::max(masterHold, g_meters.hold[c]);
        masterClip = masterClip || g_meters.clipped[c];
    }
    column(x + step * 0.5f, "MST", master, masterHold, masterClip);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(p);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, size.x), std::max(1.0f, size.y)));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Pico por canal y maestro en dBFS. Rojo en el número: ese canal saturó. Clic: borrar los avisos.",
                                                         "Peak per channel and master in dBFS. A red number: that channel clipped. Click: clear the warnings."));
    if (clicked) ResetClips();
    return clicked;
}

// Text naming the channels that clipped, empty when none did.
std::string ClippedText(bool seven) {
    std::string list;
    for (int c = 0; c < 16; ++c)
        if (g_meters.clipped[c]) list += (list.empty() ? "" : ", ") + std::string(MeterName(c, seven));
    return list.empty() ? list : std::string(tr("Saturación en: ", "Clipping on: ")) + list;
}

// Mixer: one fader per channel of the DCP sound and a master. They change the sound of the DCP, after everything else.
bool g_mixerOpen = false;
namespace tl { bool ChannelMuted(int c); void ToggleMute(int c); }
const ImVec4 kSoloColour(0.98f, 0.80f, 0.25f, 1.0f);

void DrawMixer() {
    if (!g_mixerOpen) return;
    const float s = fl::Scale();
    const bool seven = S.soundLayout == 1;
    const std::vector<int> ch = MeterChannels(seven);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float colW = 52 * s, want = colW * ((float)ch.size() + 1.5f) + 36 * s;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 260 * s, vp->WorkPos.y + 80 * s), ImGuiCond_Appearing);
    ImVec4 back = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
    back.w = 1.0f;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, back);
    bool shown = false;
    {
        const fl::FloatLook look(28, 22);
        shown = ImGui::Begin(tr("Mezclador de audio###mixer", "Audio mixer###mixer"), &g_mixerOpen,
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    }
    if (shown) {
        fl::RedClose();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(want, 420 * s) - 36 * s);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Los faders cambian el sonido del DCP (post fader). Doble clic en uno: 0 dB. -60 silencia.",
                                                           "The faders change the sound of the DCP (post fader). Double click one: 0 dB. -60 is silence."));
        ImGui::PopTextWrapPos();
        UpdateMeters();
        const float x0 = ImGui::GetCursorPosX(), y0 = ImGui::GetCursorPosY(), faderH = 220 * s;
        ImGui::PushFont(fl::fontSmall);
        const float line = ImGui::GetTextLineHeight();
        auto strip = [&](float x, const char* name, float* db, float level, bool clip, const char* id) {
            ImGui::SetCursorPos(ImVec2(x, y0));
            ImGui::TextColored(clip ? fl::T.danger : fl::T.text, "%s", name);
            ImGui::SetCursorPos(ImVec2(x, y0 + line + 4 * s));
            ImGui::VSliderFloat(id, ImVec2(22 * s, faderH), db, -60.0f, 12.0f, "");
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) *db = 0.0f;
            const ImVec2 r = ImGui::GetItemRectMax();
            MeterBar(ImGui::GetWindowDrawList(), ImVec2(r.x + 5 * s, r.y - faderH), ImVec2(r.x + 13 * s, r.y), level);
            ImGui::SetCursorPos(ImVec2(x, y0 + line + faderH + 8 * s));
            char v[16];
            if (*db <= -60.0f) std::snprintf(v, sizeof(v), "-inf");
            else std::snprintf(v, sizeof(v), "%+.1f", *db);
            ImGui::TextColored(fl::T.textDim, "%s", v);
        };
        float x = x0, master = 0.0f;
        bool masterClip = false;
        for (int c : ch) {
            ImGui::PushID(c);
            strip(x, MeterName(c, seven), &S.chanDb[c], g_meters.level[c], g_meters.clipped[c], "##fader");
            ImGui::PopID();
            x += colW;
        }
        for (int c = 0; c < 16; ++c) { master = std::max(master, g_meters.level[c]); masterClip = masterClip || g_meters.clipped[c]; }
        strip(x + colW * 0.5f, "MST", &S.masterDb, master, masterClip, "##master");
        const float btn = 22 * s, btnY = y0 + line * 2 + faderH + 14 * s;
        float bx = x0;
        for (int c : ch) {
            ImGui::PushID(c);
            auto toggle = [&](float x, const char* id, bool on, const ImVec4& lit, const char* tip) {
                ImGui::SetCursorPos(ImVec2(x, btnY));
                if (on) {
                    ImGui::PushStyleColor(ImGuiCol_Button, lit);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lit);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.08f, 0.08f, 1.0f));
                }
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
                const bool clicked = ImGui::Button(id, ImVec2(btn, btn));
                ImGui::PopStyleVar();
                if (on) ImGui::PopStyleColor(3);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
                return clicked;
            };
            if (toggle(bx, "S##solo", (S.chanSolo >> c & 1) != 0, kSoloColour, tr("Solo: escuchar este canal. No cambia el DCP.", "Solo: hear this channel. The DCP is not changed.")))
                S.chanSolo ^= 1u << c;
            if (toggle(bx + btn + 3 * s, "M##mute", tl::ChannelMuted(c), fl::T.danger, tr("Silenciar este canal en el DCP", "Silence this channel in the DCP")))
                tl::ToggleMute(c);
            ImGui::PopID();
            bx += colW;
        }
        ImGui::PopFont();
        ImGui::SetCursorPos(ImVec2(x0, btnY + btn + 14 * s));
        if (fl::SubtleButton(tr("Todo a 0 dB##mixreset", "All to 0 dB##mixreset"))) { for (float& d : S.chanDb) d = 0.0f; S.masterDb = 0.0f; }
        ImGui::SameLine();
        if (fl::SubtleButton(tr("Borrar avisos##mixclip", "Clear warnings##mixclip"))) ResetClips();
        if (S.chanSolo) {
            ImGui::SameLine();
            if (fl::SubtleButton(tr("Quitar solos##mixsolo", "Clear solos##mixsolo"))) S.chanSolo = 0;
            ImGui::TextColored(kSoloColour, "%s", tr("Solo activo: es solo para escuchar; el DCP lleva todos los canales.", "Solo is on: it is for listening only; the DCP gets every channel."));
        }
        const std::string warn = ClippedText(seven);
        if (!warn.empty()) ImGui::TextColored(fl::T.danger, "%s", warn.c_str());
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

// Pop-up notices in the left frame of the window: errors, limitations, tips and process information.
// Included by ui.cpp inside its namespace.


struct Toast {
    Note kind;
    std::string text;
    int id = 0;
    int count = 1;          // the same text arriving again
    bool process = false;   // the one card that follows the running process
    bool openTips = false;  // a click opens the good practices page
    float age = 0.0f;       // seconds shown, drives the entry animation
    float left = 0.0f;      // seconds of life remaining
    float gone = -1.0f;     // >= 0 while leaving
    float y = -1.0f;        // animated position
};

std::deque<Toast> g_toasts;
int g_toastId = 0;
bool g_errorAgain = false;                  // the same error raised again: show it again
float g_navBottom = 0.0f;                  // where the sidebar items end: notices stay below
std::set<std::string> g_limitHints;        // which project hints are limitations rather than advice
std::map<std::string, std::pair<int, std::string>> g_hintWhere;   // where each one is answered: tab and row title

void Sound(Cue cue) {
    if (Settings().sounds) PlayCue(cue);
}

float ToastLife(Note k) { return k == Note::Info ? 5.0f : (k == Note::Error ? 14.0f : 10.0f); }

bool GoToNotice(Note kind, const std::string& text, bool openTips, bool go);   // a click on a card (ui_wizard.inc)

void Notify(Note kind, const std::string& text, bool process, bool openTips) {
    if (text.empty()) return;
    if (kind == Note::Error && text != S.playerErr && text != S.infoErr) fl::ReportError(text);   // those two are written where they happen
    for (Toast& t : g_toasts) {
        if (t.gone >= 0 || t.kind != kind) continue;
        if (process && t.process) { t.text = text; t.left = ToastLife(kind); return; }
        if (!process && !t.process && t.text == text) { ++t.count; t.left = ToastLife(kind); return; }
    }
    // a sound for a new card of its own, not for the running commentary; the small ones keep quiet over a playing monitor
    const bool listening = S.monPlaying || S.player.Playing();
    if (!process) {
        if (kind == Note::Error) Sound(Cue::Error);
        else if (kind == Note::Limit) Sound(Cue::Warning);
        else if (!listening) Sound(kind == Note::Tip ? Cue::Tip : Cue::Message);
    }
    Toast t;
    t.kind = kind;
    t.text = text;
    t.id = ++g_toastId;
    t.process = process;
    t.openTips = openTips;
    t.left = ToastLife(kind);
    g_toasts.push_back(t);
    while (g_toasts.size() > 12) g_toasts.pop_front();
}

// What a line of the log is about, told from its words. The log is written in the language of the GUI: both sets of words
// are looked for, so a change of language keeps the colours.
Note LogKind(const std::string& l) {
    std::string low = l;
    for (char& c : low) c = (char)std::tolower((unsigned char)c);
    auto has = [&](const char* w) { return low.find(w) != std::string::npos; };
    auto starts = [&](const char* w) { return low.rfind(w, 0) == 0; };
    if (starts("settings:") || starts("ajustes:")) return Note::Info;
    if (starts("verification:") || starts("verificaci\xC3\xB3n:")) return has("failed") || has("fallida") ? Note::Error : Note::Info;
    if (starts("warning") || starts("aviso")) return Note::Limit;
    if (starts("error") || has("error:") || has("failed") || has("fall\xC3\xB3")) return Note::Error;
    if (has("warning:") || has("aviso:") || has("not supported") || has("no admitid") || has("no se admite") || has("not allowed") || has("no permitid") ||
        has("changed to") || has("cambi\xC3\xB3 a") || has("falling back") || has("fallback") || has("ignored") || has("ignorado") ||
        has("not available") || has("no est\xC3\xA1 disponible")) return Note::Limit;
    return Note::Info;
}

// A line of the log: errors and warnings get their own card, the rest share the process card.
void NotifyLogLine(const std::string& stamped) {
    const std::string l = stamped.size() > 9 ? stamped.substr(9) : stamped;   // drop "hh:mm:ss "
    if (l.rfind("settings:", 0) == 0 || l.rfind("ajustes:", 0) == 0 || l.rfind("Settings:", 0) == 0 || l.rfind("Ajustes:", 0) == 0) return;   // start-up diagnostics stay in the log
    const Note kind = LogKind(l);
    if (kind != Note::Info) Notify(kind, l);
#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)   // the running commentary belongs to the converter
    else if (!l.empty() && l[0] != ' ') Notify(Note::Info, l, true);
#endif
}

// Turns changes of state anywhere in the program into notices. Called once per frame.
#ifndef WINDCP_PLAYER
void WatchVerifyNotices();   // ui_verifier.inc
#endif
void WatchNotices() {
    static bool named = false;   // the default titles, once the language is known
    if (!named) {
        named = true;
        if (CurrentLang() == Lang::Es) {
            auto rename = [](char* field, size_t size, const char* en, const char* es) { if (std::strcmp(field, en) == 0) strncpy_s(field, size, es, _TRUNCATE); };
            rename(S.tTitle, sizeof(S.tTitle), "My DCP", "Mi DCP");
            rename(S.tRwTitle, sizeof(S.tRwTitle), "My DCP", "Mi DCP");
            rename(S.tVfTitle, sizeof(S.tVfTitle), "My version", "Mi versión");
            rename(S.tCombTitle, sizeof(S.tCombTitle), "Combined", "Combinado");
        }
    }
    PullLog();
    static size_t seen = 0;   // lines of S.log already looked at (it is trimmed from the front)
    static std::string last;
    size_t from = std::min(seen, S.log.size());
    if (!(from > 0 && S.log[from - 1] == last)) {
        from = 0;
        for (size_t i = S.log.size(); i > 0; --i)
            if (S.log[i - 1] == last) { from = i; break; }
    }
    for (size_t i = from; i < S.log.size(); ++i) NotifyLogLine(S.log[i]);
    seen = S.log.size();
    if (seen) last = S.log.back();

    auto changed = [](std::string& was, const std::string& now) {
        if (now == was) return false;
        was = now;
        return !now.empty();
    };
    static std::string wasError, wasInfo, wasPlayer, wasKdm, wasTool;
    // another tab: the red messages under the components go, and so do the failures they came from
    static int wasView = -1;
    const int view = (int)S.page * 10000 + (S.page == Page::Convert ? S.convTab * 100 : S.page == Page::Tools ? S.toolsTab : 0);
    if (view != wasView) {
        wasView = view;
        fl::ClearErrors();
        if (S.lastError == wasError) S.lastError.clear();
        if (S.kdmResult == wasKdm && !S.kdmOk) S.kdmResult.clear();
        std::lock_guard<std::mutex> lock(S.toolMutex);
        if (S.toolDone && !S.toolOk && !S.toolBusy) S.toolDone = false;
    }
    if (g_errorAgain) wasError.clear();
    g_errorAgain = false;
    if (changed(wasError, S.lastError)) Notify(Note::Error, S.lastError);
    if (changed(wasInfo, S.infoErr)) Notify(Note::Error, S.infoErr);
    if (changed(wasPlayer, S.playerErr)) Notify(Note::Error, S.playerErr);
    if (changed(wasKdm, S.kdmResult)) {
        const bool warned = S.kdmResult.find("AVISO: ") != std::string::npos || S.kdmResult.find("WARNING: ") != std::string::npos;
        Notify(!S.kdmOk ? Note::Error : (warned ? Note::Limit : Note::Info), S.kdmResult);
    }
    std::string toolError, toolName;
    bool toolDone = false, toolOk = false;
    {
        std::lock_guard<std::mutex> lock(S.toolMutex);
        toolDone = S.toolDone;
        toolOk = S.toolOk;
        toolName = ToolLabel(S.toolName);
        toolError = ToolError(S.toolResult);
    }
    if (changed(wasTool, toolDone ? toolName + (toolOk ? std::string(": ") + tr("terminado", "finished") : ": " + toolError) : std::string()))
    {
        Notify(toolOk ? Note::Info : Note::Error, wasTool);
        Sound(toolOk ? Cue::Done : Cue::Failed);
    }

    static JobState wasJob = JobState::Idle;
    const JobState job = S.job.State();
    if (job != wasJob) {
        if (job == JobState::Running) Notify(Note::Info, tr("Conversión iniciada.", "Conversion started."));
        else if (job == JobState::Done) Notify(Note::Info, tr("DCP completado.", "DCP complete."));
        else if (job == JobState::Cancelled) Notify(Note::Limit, tr("Conversión abortada.", "Conversion aborted."));
        else if (job == JobState::Failed) Notify(Note::Error, S.job.Message());
        if (job == JobState::Done) Sound(Cue::Done);
        else if (job == JobState::Cancelled) Sound(Cue::Aborted);
        else if (job == JobState::Failed) Sound(Cue::Failed);
        wasJob = job;
    }

    static bool wasPaused = false;
    if (job != JobState::Running) wasPaused = false;
    else if (!S.abortAsk && S.job.Paused() != wasPaused) {   // the abort window pauses on its own: not a pause of the user's
        wasPaused = S.job.Paused();
        Sound(wasPaused ? Cue::Paused : Cue::Resumed);
    }

#ifndef WINDCP_PLAYER
    WatchVerifyNotices();
#endif
#if defined(WINDCP_PLAYER) || defined(WINDCP_VERIFIER)
    return;   // there is no project to give hints about
#endif

    // hints about the current project, looked at twice a second
    static double next = 0.0;
    if (ImGui::GetTime() < next) return;
    next = ImGui::GetTime() + 0.5;
    static std::set<std::string> shown;
    std::set<std::string> now;
    std::vector<std::string> tips, limits;
    for (const std::string& h : OpenHints()) {
        now.insert(h);
        if (!shown.count(h)) (g_limitHints.count(h) ? limits : tips).push_back(h);
    }
    for (Toast& t : g_toasts)   // solved meanwhile: its card goes, not to look as if it still stood
        if (t.gone < 0 && shown.count(t.text) && !now.count(t.text)) t.gone = 0;
    shown.swap(now);
    for (const std::string& t : limits) Notify(Note::Limit, t);
    if (tips.size() > 2)
        Notify(Note::Tip, std::to_string(tips.size()) + tr(" consejos para este proyecto. Pulse para verlos.", " tips for this project. Click to see them."), false, true);
    else
        for (const std::string& t : tips) Notify(Note::Tip, t);
}

void DrawToasts() {
    WatchNotices();
    if (g_toasts.empty()) return;
    const float s = fl::Scale();
    const float dt = std::min(0.05f, ImGui::GetIO().DeltaTime);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float w = 204 * s;
    const float bottom = vp->WorkPos.y + vp->WorkSize.y - 10 * s;
    // under the side bar; in a short window the side bar takes the whole height, so they move to the right corner
#if defined(WINDCP_PLAYER) || defined(WINDCP_VERIFIER)
    const bool right = true;   // no side bar: the usual corner
#else
    const bool right = bottom - (vp->WorkPos.y + g_navBottom + 10 * s) < 120 * s;
#endif
    const float x = right ? vp->WorkPos.x + vp->WorkSize.x - w - 6 * s : vp->WorkPos.x + 6 * s;
    const float top = right ? bottom - 220 * s : vp->WorkPos.y + g_navBottom + 10 * s;
    float y = bottom;
    int stacked = 0;
    for (size_t i = g_toasts.size(); i-- > 0;) {   // newest at the bottom
        Toast& t = g_toasts[i];
        const char* titleText = t.kind == Note::Info ? tr("Información", "Information")
                                : t.kind == Note::Tip ? tr("Consejo", "Tip")
                                : t.kind == Note::Limit ? tr("Advertencia", "Warning")
                                                        : "Error";
        const char* icon = t.kind == Note::Info ? ICON_INFO : t.kind == Note::Tip ? "\xEE\xA0\xAF" : t.kind == Note::Limit ? ICON_WARNING : "\xEE\x9E\x83";
        ImVec4 col = t.kind == Note::Info ? (fl::OpenRecSkin() ? ImVec4(0.38f, 0.80f, 1.0f, 1.0f) : fl::T.accent)
                     : t.kind == Note::Tip ? fl::T.success
                     : t.kind == Note::Limit ? fl::T.warning
                                             : fl::T.danger;
        const std::string title = t.count > 1 ? std::string(titleText) + "  ×" + std::to_string(t.count) : std::string(titleText);

        const float textW = w - 26 * s, fs = fl::fontSmall->FontSize;
        std::string body = t.text;
        bool cut = false;
        while (body.size() > 8 && fl::fontSmall->CalcTextSizeA(fs, FLT_MAX, textW, (body + (cut ? "…" : "")).c_str()).y > fs * 5.2f) {
            size_t n = body.size() - 8;
            while (n > 0 && ((unsigned char)body[n] & 0xC0) == 0x80) --n;   // not inside a UTF-8 character
            body.resize(n);
            cut = true;
        }
        if (cut) body += "…";
        const float bodyH = fl::fontSmall->CalcTextSizeA(fs, FLT_MAX, textW, body.c_str()).y;
        const float h = 40 * s + bodyH;

        if (y - h < top && stacked > 0) break;   // older ones wait until there is room
        y -= h;
        ++stacked;
        t.age += dt;
        t.y = t.y < 0 ? y : t.y + (y - t.y) * std::min(1.0f, dt * 14.0f);
        const float in = std::min(1.0f, t.age / 0.28f), ease = 1.0f - (1.0f - in) * (1.0f - in) * (1.0f - in);
        const float out = t.gone < 0 ? 0.0f : std::min(1.0f, t.gone / 0.22f);
        const float alpha = ease * (1.0f - out);
        const float slide = (right ? 1.0f : -1.0f) * ((w + 20 * s) * (1.0f - ease) + 70 * s * out * out);

        ImGui::SetNextWindowPos(ImVec2(x + slide, t.y));
        ImGui::SetNextWindowSize(ImVec2(w, h));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
        ImGui::Begin(("##toast" + std::to_string(t.id)).c_str(), nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        const ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + w, p.y + h);
        const bool clicked = ImGui::InvisibleButton("##hit", ImVec2(w, h));
        const bool hover = ImGui::IsItemHovered();
        const bool onClose = hover && ImGui::IsMouseHoveringRect(ImVec2(q.x - 32 * s, p.y), ImVec2(q.x, p.y + 30 * s), false);
        if (hover && !onClose) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (hover && !onClose && ImGui::BeginTooltip()) {   // wrapped: a long message would run off the window
            ImGui::PushTextWrapPos(420 * s);
            if (cut) ImGui::TextUnformatted(t.text.c_str());
            ImGui::TextColored(fl::T.textDim, "%s", GoToNotice(t.kind, t.text, t.openTips, false) ? tr("Clic para ir allí", "Click to go there") : tr("Clic para cerrar", "Click to close"));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        auto fade = [&](ImVec4 c, float a = 1.0f) { c.w *= alpha * a; return ImGui::ColorConvertFloat4ToU32(c); };
        ImVec4 base = fl::T.solidBg;
        base.w = 1.0f;
        dl->AddRectFilled(p, q, fade(base), 8 * s);
        dl->AddRectFilled(p, q, fade(col, hover ? 0.20f : 0.13f), 8 * s);
        dl->AddRect(p, q, fade(col, 0.55f), 8 * s);
        dl->AddRectFilled(ImVec2(p.x, p.y + 8 * s), ImVec2(p.x + 3 * s, q.y - 8 * s), fade(col), 2 * s);
        dl->AddText(ImVec2(p.x + 12 * s, p.y + 9 * s), fade(col), icon);
        dl->AddText(ImVec2(p.x + 36 * s, p.y + 8 * s), fade(fl::T.text), title.c_str());
        if (hover) {
            const bool onX = onClose;
            if (onX) dl->AddRectFilled(ImVec2(q.x - 30 * s, p.y + 5 * s), ImVec2(q.x - 8 * s, p.y + 27 * s), IM_COL32(196, 43, 28, 255), 4 * s);
            dl->AddText(ImVec2(q.x - 24 * s, p.y + 8 * s), fade(onX ? ImVec4(1, 1, 1, 1) : fl::T.textDim), "×");
        }
        dl->AddText(fl::fontSmall, fs, ImVec2(p.x + 13 * s, p.y + 31 * s), fade(fl::T.textDim), body.c_str(), nullptr, textW);
        const float life = std::clamp(t.left / ToastLife(t.kind), 0.0f, 1.0f);
        dl->AddRectFilled(ImVec2(p.x + 8 * s, q.y - 3 * s), ImVec2(p.x + 8 * s + (w - 16 * s) * life, q.y - 1 * s), fade(col, 0.8f), 1 * s);
        ImGui::End();
        ImGui::PopStyleVar(3);

        if (t.gone >= 0) t.gone += dt;
        else if (!hover) t.left -= dt;
        if (clicked && !onClose) GoToNotice(t.kind, t.text, t.openTips, true);   // the cross only dismisses
        if (t.gone < 0 && (clicked || t.left <= 0)) t.gone = 0;
        y -= 8 * s;
    }
    for (size_t i = g_toasts.size(); i-- > 0;)
        if (g_toasts[i].gone >= 0.22f) g_toasts.erase(g_toasts.begin() + (std::ptrdiff_t)i);
}

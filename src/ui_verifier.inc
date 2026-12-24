// The DCP check with its progress, verdict and findings: the window of WinDCP Verifier and the Verify tool of WinDCP.
// Included by ui.cpp (inside its anonymous namespace); not by the player.

struct VerifierState {
    struct Line { int level; std::string text; };   // 0 detail, 1 warning, 2 error
    std::thread thread;
    std::mutex mutex;
    VerifyControl control;
    std::atomic<bool> running{false};
    std::vector<Line> lines;
    VerifyResult result;
    bool finished = false;       // `result` belongs to `folder`
    std::wstring folder;
    std::string note;            // about the last report
    Lang lang = Lang::Es;        // language the lines were written in
    bool errors = true, warnings = true, details = true;
    bool about = false;
} g_ver;

bool VerifyRunning() { return g_ver.running; }
bool VerifyChecking() { return g_ver.running && !g_ver.finished; }   // not merely writing the report
bool VerifyShown() { return g_ver.running || g_ver.finished; }

// How far through the check, 0 to 1 (by the bytes read).
double VerifyFraction() {
    const uint64_t total = g_ver.control.total, done = g_ver.control.done;
    return total ? std::min(1.0, (double)done / (double)total) : 0.0;
}

void StopVerifier() {
    g_ver.control.cancel = true;
    if (g_ver.thread.joinable()) g_ver.thread.join();
}

std::string CleanDcpPath(std::string path) {
    while (path.size() > 3 && (path.back() == '\\' || path.back() == '/' || path.back() == '"')) path.pop_back();
    if (!path.empty() && path.front() == '"') path.erase(0, 1);   // "Copy as path" in Explorer quotes it
    return path;
}

void StartVerifier() {
    if (g_ver.running || !S.tVerify[0]) return;
    StopVerifier();
    const std::string path = CleanDcpPath(S.tVerify);
    CopyTo(S.tVerify, sizeof(S.tVerify), path);
    g_ver.folder = Utf8ToWide(path);
    {
        std::lock_guard<std::mutex> lock(g_ver.mutex);
        g_ver.lines.clear();
        g_ver.note.clear();
    }
    g_ver.finished = false;
    g_ver.lang = CurrentLang();
    g_ver.control.cancel = false;
    g_ver.control.pause = false;
    g_ver.control.keyPath = Utf8ToWide(S.playerKeys[0] ? S.playerKeys : S.dcpKey);
    g_ver.control.done = 0;
    g_ver.control.total = 0;
    g_ver.running = true;
    g_ver.thread = std::thread([] {
        const std::string prefix = tr("aviso: ", "warning: ");
        const VerifyResult r = VerifyDcp(g_ver.folder, [&](const std::string& l) {
            const int level = l.rfind("ERROR", 0) == 0 ? 2 : (l.rfind(prefix, 0) == 0 ? 1 : 0);
            std::lock_guard<std::mutex> lock(g_ver.mutex);
            g_ver.lines.push_back({level, l});
#ifndef WINDCP_VERIFIER
            // the log keeps only the verdict: the findings are on the panel, not on a floating card each
            if (l.rfind(tr("Verificaci\xC3\xB3n:", "Verification:"), 0) == 0) LogLine(l);
#endif
        }, &g_ver.control);
        g_ver.result = r;
        g_ver.finished = true;
        g_ver.running = false;
    });
}

// Asks where to save, then writes the HTML report of the verification on screen and opens it.
void SaveVerifierReport(HWND owner) {
    if (g_ver.running || !g_ver.finished) return;
    std::wstring name = g_ver.folder.substr(g_ver.folder.find_last_of(L"\\/") + 1) + L"_report.html";
    wchar_t file[MAX_PATH * 2] = {};
    wcsncpy_s(file, name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = trw(L"Informe HTML (*.html)\0*.html\0\0", L"HTML report (*.html)\0*.html\0\0");
    ofn.lpstrTitle = trw(L"Guardar informe", L"Save report");
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrDefExt = L"html";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;
    StopVerifier();
    g_ver.control.cancel = false;
    g_ver.running = true;
    g_ver.thread = std::thread([out = std::wstring(file)] {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(g_ver.mutex);
            for (const auto& l : g_ver.lines) lines.push_back(l.text);
        }
        std::string err;
        const bool ok = SaveVerifyReport(g_ver.folder, out, lines, g_ver.result, err, &g_ver.control);
        {
            std::lock_guard<std::mutex> lock(g_ver.mutex);
            g_ver.note = ok ? std::string(tr("Informe guardado: ", "Report saved: ")) + WideToUtf8(out) : std::string(tr("Error al guardar el informe: ", "Could not save the report: ")) + err;
        }
        if (ok) ShellExecuteW(nullptr, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        g_ver.running = false;
    });
}

// Status or verdict, filters and findings: what every verification looks like, wherever it was started. `part` below 0
// draws no bar (there is one above already).
void DrawVerifyBody(const std::vector<VerifierState::Line>& lines, bool running, bool paused, bool finished, const VerifyResult& r, float part,
                    const std::string& note, float minHeight, const VerifyControl* control) {
    const float s = fl::Scale();
    auto clock = [](double secs) {
        const long long t = (long long)(secs + 0.5);
        char b[32];
        if (t >= 3600) std::snprintf(b, sizeof(b), "%lld:%02lld:%02lld", t / 3600, t / 60 % 60, t % 60);
        else std::snprintf(b, sizeof(b), "%02lld:%02lld", t / 60, t % 60);
        return std::string(b);
    };
    int errors = 0, warnings = 0;
    for (const auto& l : lines) { errors += l.level == 2; warnings += l.level == 1; }
    if (running) {
        if (finished) ImGui::TextUnformatted(tr("Escribiendo el informe...", "Writing the report..."));
        else {
            ImGui::Text(paused ? tr("En pausa  ·  %d error(es), %d aviso(s)", "Paused  ·  %d error(s), %d warning(s)")
                               : tr("Verificando...  %d error(es), %d aviso(s)", "Verifying...  %d error(s), %d warning(s)"), errors, warnings);
            if (part >= 0) ImGui::ProgressBar(part, ImVec2(-1, 0));
            if (control) {
                const long long done = control->frames, all = control->framesTotal;
                const double took = control->Elapsed(), rest = control->Remaining();
                std::string line;
                if (all > 0) line = std::string(tr("Fotogramas verificados: ", "Frames verified: ")) + std::to_string(done) + " / " + std::to_string(all) + "   ·   ";
                line += std::string(tr("transcurrido ", "elapsed ")) + clock(took) + "   ·   " + tr("faltan ", "left ") +
                        (rest >= 0 ? clock(rest) : std::string(tr("calculando...", "working it out...")));
                ImGui::TextColored(fl::T.textDim, "%s", line.c_str());
            }
        }
    } else if (finished) {
        const ImVec4 colour = r.cancelled ? fl::T.textDim : (!r.Ok() ? ImVec4(0.98f, 0.45f, 0.50f, 1) : (r.warnings ? ImVec4(0.99f, 0.78f, 0.35f, 1) : fl::T.success));
        ImGui::PushFont(fl::fontSubtitle);
        ImGui::TextColored(colour, "%s", r.cancelled ? tr("CANCELADA", "CANCELLED") : (r.Ok() ? (r.warnings ? tr("SUPERADA CON AVISOS", "PASSED WITH WARNINGS") : tr("SUPERADA", "PASSED")) : tr("FALLIDA", "FAILED")));
        ImGui::PopFont();
        ImGui::Text(tr("%d comprobaciones  ·  %d error(es)  ·  %d aviso(s)", "%d checks  ·  %d error(s)  ·  %d warning(s)"), r.checks, r.errors, r.warnings);
        if (r.seconds > 0) ImGui::TextColored(fl::T.textDim, tr("%lld fotogramas verificados en %s", "%lld frames verified in %s"), r.frames, clock(r.seconds).c_str());
    }
    if (!note.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", note.c_str());
        ImGui::PopTextWrapPos();
    }

    if (running || finished) {
        ImGui::Dummy(ImVec2(0, 4 * s));
        fl::Check(tr("Errores###ferr", "Errors###ferr"), &g_ver.errors);
        ImGui::SameLine(0, 18 * s);
        fl::Check(tr("Avisos###fwarn", "Warnings###fwarn"), &g_ver.warnings);
        ImGui::SameLine(0, 18 * s);
        fl::Check(tr("Detalles###finfo", "Details###finfo"), &g_ver.details);
        if (g_ver.lang != CurrentLang()) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(fl::T.textDim, "%s", tr("Los resultados están en el idioma anterior: verifique de nuevo para traducirlos.", "The results are in the previous language: verify again to translate them."));
            ImGui::PopTextWrapPos();
        }
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * s, 8 * s));
    ImGui::BeginChild("vresults", ImVec2(0, std::max(minHeight * s, ImGui::GetContentRegionAvail().y)), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (!running && !finished) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(tr("Arrastre aquí una carpeta DCP o use «Examinar».", "Drop a DCP folder here or use Browse."));
        ImGui::Dummy(ImVec2(0, 6 * s));
        ImGui::TextColored(fl::T.textDim, "%s", tr("Se comprueban la estructura (ASSETMAP, PKL, CPL), los tamaños y hashes SHA-1, los MXF, el perfil y la tasa de bits JPEG 2000, el sonido, los subtítulos y closed captions, las firmas y las reglas SMPTE Bv2.1 / ISDCF.",
                                                   "It checks the structure (ASSETMAP, PKL, CPL), sizes and SHA-1 hashes, MXF files, the JPEG 2000 profile and bit rate, sound, subtitles and closed captions, signatures and the SMPTE Bv2.1 / ISDCF rules."));
        ImGui::Dummy(ImVec2(0, 6 * s));
        ImGui::TextColored(fl::T.textDim, "%s", tr("No sustituye a una prueba en la sala: no puede saber si la imagen o el sonido se interpretaron bien al crear el DCP.",
                                                   "It does not replace a test in the cinema: it cannot tell whether the picture or sound were read correctly when the DCP was made."));
        ImGui::PopTextWrapPos();
    } else {
        ImGui::PushTextWrapPos(0);
        for (const auto& l : lines) {
            if (l.level == 2 ? !g_ver.errors : (l.level == 1 ? !g_ver.warnings : !g_ver.details)) continue;
            const ImVec4 colour = l.level == 2 ? ImVec4(0.98f, 0.45f, 0.50f, 1) : (l.level == 1 ? ImVec4(0.99f, 0.78f, 0.35f, 1) : fl::T.text);
            ImGui::PushStyleColor(ImGuiCol_Text, colour);
            ImGui::TextUnformatted(l.text.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopTextWrapPos();
        if (running && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

// The second row of the card that picks the DCP.
void DrawVerifyKeyRow(float rowW) {
    fl::RowSeparator();
    fl::BeginRow(ICON_FOLDER, tr("Claves (solo DCP cifrados)", "Keys (encrypted DCPs only)"),
                 tr("Una KDM hecha para WinDCP o el archivo _KEYS.txt. El que está junto a la carpeta se encuentra solo.", "A KDM made for WinDCP or the _KEYS.txt file. The one next to the folder is found by itself."), rowW);
    ImGui::BeginDisabled(g_ver.running);
    PathField("vkeys", S.playerKeys, sizeof(S.playerKeys), rowW, [](std::string& p) { return BrowseAnyFile(p); });
    ImGui::EndDisabled();
    fl::EndRow();
}

// The sounds and cards of a check run by hand: paused, resumed, and how it ended. A conversion's own check has the job's.
void WatchVerifyNotices() {
    static bool wasRunning = false, wasPaused = false;
    const bool running = g_ver.running;
    const bool paused = running && g_ver.control.pause;
    if (running && paused != wasPaused) Sound(paused ? Cue::Paused : Cue::Resumed);
    wasPaused = paused;
    if (wasRunning && !running) {
#ifndef WINDCP_VERIFIER   // the app already has a card for the verdict, from the log: only the sound is missing
        Sound(g_ver.control.cancel ? Cue::Aborted : g_ver.result.errors > 0 ? Cue::Failed : g_ver.result.warnings > 0 ? Cue::Warning : Cue::Done);
#else
        if (g_ver.control.cancel) {
            Notify(Note::Limit, tr("Verificación cancelada.", "Verification cancelled."));
            Sound(Cue::Aborted);
        } else if (g_ver.result.errors > 0) {
            Notify(Note::Error, std::string(tr("Verificación: FALLIDA, errores: ", "Verification: FAILED, errors: ")) + std::to_string(g_ver.result.errors));
            Sound(Cue::Failed);
        } else if (g_ver.result.warnings > 0) {
            Notify(Note::Limit, std::string(tr("Verificación superada con avisos: ", "Verification passed with warnings: ")) + std::to_string(g_ver.result.warnings));
        } else {
            Notify(Note::Info, tr("Verificación superada.", "Verification passed."));
            Sound(Cue::Done);
        }
#endif
    }
    wasRunning = running;
}

// What the chosen DCP holds, shown as soon as its folder is given. Read away from the window: the disc may be slow.
void DrawDcpInfo(const std::string& folder) {
    static std::string key, shownKey;
    static std::future<std::vector<DcpInfoGroup>> reading;
    static std::vector<DcpInfoGroup> info;
    static double looked = -1.0;
    static bool isDcp = false;
    const std::string path = CleanDcpPath(folder);
    const std::string keyFile = CleanDcpPath(S.playerKeys[0] ? S.playerKeys : S.dcpKey);   // the same the check uses
    const std::string want = path + "|" + keyFile + "|" + std::to_string((int)CurrentLang());
    if (want != key || ImGui::GetTime() >= looked + 1.0) {   // the folder may only just have been written
        looked = ImGui::GetTime();
        const bool was = isDcp && want == key;
        isDcp = !path.empty() && IsDcpFolder(Utf8ToWide(path));
        if (want != key || was != isDcp) shownKey.clear(), info.clear();
        key = want;
    }
    if (reading.valid() && reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) info = reading.get();
    if (isDcp && !reading.valid() && shownKey != key) {
        shownKey = key;
        const std::wstring w = Utf8ToWide(path);
        const std::wstring k = Utf8ToWide(keyFile);
        reading = std::async(std::launch::async, [w, k] { return ReadDcpInfo(w, k); });
    }
    if (!isDcp || (info.empty() && !reading.valid())) return;

    const float s = fl::Scale();
    fl::Section(tr("Información del DCP", "DCP information"));
    fl::BeginCard("dcpinfo");
    if (reading.valid()) ImGui::TextColored(fl::T.textDim, "%s", tr("Leyendo...", "Reading..."));
    else {
        float labelW = 0.0f;
        for (const DcpInfoGroup& g : info)
            for (const auto& r : g.rows) labelW = std::max(labelW, ImGui::CalcTextSize(r.first.c_str()).x);
        for (size_t i = 0; i < info.size(); ++i) {
            if (i) fl::RowSeparator();
            ImGui::TextColored(fl::T.accent, "%s", info[i].title.c_str());
            for (const auto& r : info[i].rows) {
                const float x = ImGui::GetCursorPosX();
                ImGui::TextColored(fl::T.textDim, "%s", r.first.c_str());
                ImGui::SameLine();
                ImGui::SetCursorPosX(x + labelW + 18 * s);
                ImGui::TextWrapped("%s", r.second.c_str());
            }
        }
    }
    fl::EndCard();
}

// Buttons, progress or verdict, filters and findings. `minHeight` is the least height of the list of findings.
void DrawVerifyPanel(float minHeight) {
    const float s = fl::Scale();
    const bool running = g_ver.running;
    if (running && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) g_ver.control.cancel = true;
    auto buttonW = [&](const char* text) { return ImGui::CalcTextSize(text).x + 36 * s; };
    if (running) {
        const bool paused = g_ver.control.pause;
        const char* hold = paused ? tr("Reanudar", "Resume") : tr("Pausar", "Pause");
        ImGui::BeginDisabled(g_ver.finished);   // only the report is being written
        if (fl::AccentButton((std::string(hold) + "###vpause").c_str(), ImVec2(std::max(160 * s, buttonW(hold)), 0))) g_ver.control.pause = !paused;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (fl::SubtleButton(tr("Cancelar", "Cancel"), ImVec2(buttonW(tr("Cancelar", "Cancel")), 0))) g_ver.control.cancel = true;
    } else {
        ImGui::BeginDisabled(!S.tVerify[0]);
        if (fl::AccentButton(tr("Verificar", "Verify"), ImVec2(std::max(160 * s, buttonW(tr("Verificar", "Verify"))), 0))) StartVerifier();
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(running || !g_ver.finished || g_ver.result.cancelled);
    const char* save = tr("Guardar informe HTML", "Save HTML report");
    if (fl::SubtleButton(save, ImVec2(buttonW(save), 0))) SaveVerifierReport((HWND)ImGui::GetMainViewport()->PlatformHandleRaw);
    ImGui::SameLine();
    const char* copy = tr("Copiar resultado", "Copy result");
    if (fl::SubtleButton(copy, ImVec2(buttonW(copy), 0))) {
        std::string all = WideToUtf8(g_ver.folder) + "\r\n";
        std::lock_guard<std::mutex> lock(g_ver.mutex);
        for (const auto& l : g_ver.lines) all += l.text + "\r\n";
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0, 8 * s));

    std::vector<VerifierState::Line> lines;
    std::string note;
    {
        std::lock_guard<std::mutex> lock(g_ver.mutex);
        lines = g_ver.lines;
        note = g_ver.note;
    }
    DrawVerifyBody(lines, running, g_ver.control.pause, g_ver.finished, g_ver.result, running && !g_ver.finished ? (float)VerifyFraction() : -1.0f, note, minHeight, &g_ver.control);
}

#ifdef WINDCP_VERIFIER
void DrawVerifierHeader() {
    const float s = fl::Scale();
    const char* about = g_ver.about ? tr("Volver", "Back") : tr("Acerca de", "About");
    const float aboutW = ImGui::CalcTextSize(about).x + 28 * s, langW = ImGui::CalcTextSize(tr("Automático (Windows)", "Automatic (Windows)")).x + 56 * s;
    const float y = ImGui::GetCursorPosY();
    fl::Brand(std::max(120 * s, ImGui::GetContentRegionAvail().x - aboutW - langW - 40 * s), "Verifier");
    const float below = ImGui::GetCursorPosY();
    const float rowY = y + std::max(0.0f, (below - y - ImGui::GetStyle().ItemSpacing.y - ImGui::GetFrameHeight()) * 0.5f);
    ImGui::SameLine(std::max(0.0f, ImGui::GetWindowContentRegionMax().x - aboutW - langW - ImGui::GetStyle().ItemSpacing.x));
    ImGui::SetCursorPosY(rowY);
    if (fl::SubtleButton((std::string(about) + "##vabout").c_str(), ImVec2(aboutW, 0))) g_ver.about = !g_ver.about;
    ImGui::SameLine();
    ImGui::SetCursorPosY(rowY);
    LanguageSelector(langW);
    ImGui::SetCursorPosY(std::max(below, ImGui::GetCursorPosY()));
    ImGui::Dummy(ImVec2(0, 6 * s));
}

// The picture of the DCP: it runs through the frames as the check advances, and can be looked through afterwards.
void DrawVerifierMonitor() {
    static bool was = false;
    static std::string why;   // the reason there is no picture
    static double next = 0.0;
    const float s = fl::Scale();
    const bool checking = VerifyChecking();
    DcpPlayer& P = S.player;
    auto seek = [&](double part) {
        if (!P.IsOpen()) return;
        const int64_t last = std::max<int64_t>(0, P.Info().frames - 1);
        P.Seek(std::clamp<int64_t>((int64_t)(part * (double)last), 0, last));
        S.playerRequested = -1;
    };
    if (checking && !was) {
        CopyTo(S.playerDir, sizeof(S.playerDir), WideToUtf8(g_ver.folder));
        P.Close();
        OpenInPlayer();
        why = S.playerErr;
        S.playerErr.clear();
        next = 0.0;
    }
    if (checking && ImGui::GetTime() >= next) {   // ten times a second is enough to see it move
        next = ImGui::GetTime() + 0.1;
        seek(VerifyFraction());
    }
    if (!checking && was && VerifyFraction() >= 0.999) seek(1.0);
    was = checking;

    fl::Section(tr("Monitor", "Monitor"));
    if (!P.IsOpen()) {
        fl::BeginCard("vmoncard");
        ImGui::TextColored(fl::T.textDim, "%s", why.empty() ? tr("Aquí se ven los fotogramas del DCP al verificarlo.", "The frames of the DCP are shown here while it is verified.") : why.c_str());
        fl::EndCard();
        DrawDcpInfo(S.tVerify);
        return;
    }
    ImGui::BeginDisabled(checking);   // full screen stays usable: its button wakes itself up
    const bool drawn = DcpStage();
    ImGui::EndDisabled();
    if (drawn && P.IsOpen()) MonitorMeters(P.Info().soundChannels >= 12, "##vmeters");
    DrawDcpInfo(S.tVerify);
}

void DrawVerifierApp() {
    const float s = fl::Scale();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * s, 16 * s));
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();

    if (!g_startDcp.empty()) {   // dropped on the window, or given on the command line: chosen, not started
        if (!g_ver.running) {
            CopyTo(S.tVerify, sizeof(S.tVerify), g_startDcp);
            g_ver.about = false;
        }
        g_startDcp.clear();
    }

    DrawVerifierHeader();
    if (g_ver.about) {
        ImGui::BeginChild("vabout", ImVec2(0, 0), false);
        DrawAboutPage();
        ImGui::EndChild();
        DrawToasts();
        tips::Show();
        ImGui::End();
        return;
    }

    const float gap = 14 * s, monW = ImGui::GetContentRegionAvail().x * 0.44f;
    ImGui::BeginChild("vleft", ImVec2(ImGui::GetContentRegionAvail().x - monW - gap, 0), false);
    const bool running = g_ver.running;
    fl::Section(tr("Verificar un DCP", "Verify a DCP"));
    fl::BeginCard("vpick");
    {
        const float rowW = RowWidth();
        fl::BeginRow(ICON_SHIELD, tr("Carpeta del DCP", "DCP folder"), tr("Comprueba estructura, hashes, MXF, perfil JPEG 2000, sonido, subtítulos y firmas. También puede arrastrarla a la ventana.",
                                                                       "Checks structure, hashes, MXF, JPEG 2000 profile, sound, subtitles and signatures. It can also be dropped on the window."), rowW);
        ImGui::BeginDisabled(running);
        const float browseW = ImGui::CalcTextSize(tr("Examinar", "Browse")).x + 32 * s;
        ImGui::SetNextItemWidth(std::max(120 * s, rowW - browseW - ImGui::GetStyle().ItemSpacing.x));
        ImGui::InputText("##vfolder", S.tVerify, sizeof(S.tVerify));
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##vbrowse").c_str(), ImVec2(browseW, 0))) {
            std::string p = S.tVerify;   // the chooser opens there
            if (BrowseFolder(p)) CopyTo(S.tVerify, sizeof(S.tVerify), p);
        }
        ImGui::EndDisabled();
        fl::EndRow();
        DrawVerifyKeyRow(rowW);
    }
    fl::EndCard();
    // another DCP chosen: the verdict and the picture of the one before are not about it
    if (!g_ver.running && g_ver.finished && Utf8ToWide(CleanDcpPath(S.tVerify)) != g_ver.folder) {
        {
            std::lock_guard<std::mutex> lock(g_ver.mutex);
            g_ver.lines.clear();
            g_ver.note.clear();
        }
        g_ver.finished = false;
        S.player.Close();
    }
    ImGui::Dummy(ImVec2(0, 4 * s));

    DrawVerifyPanel(160);
    ImGui::EndChild();
    ImGui::SameLine(0, gap);
    ImGui::BeginChild("vmon", ImVec2(0, 0), false);
    DrawVerifierMonitor();
    ImGui::EndChild();
    DrawToasts();
    tips::Show();
    ImGui::End();
}
#endif

#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)
// The check at the end of a conversion, under its progress bar in Create DCP, with the same words and controls as the
// Verify tool. Once over it is handed to that tool, so that both show one and the same result.
void DrawJobVerification() {
    std::vector<std::string> text;
    VerifyResult r;
    bool finished = false;
    S.job.VerifyReportNow(text, r, finished);
    const bool running = S.job.State() == JobState::Running;
    const bool live = running && S.job.Stage() == 3;
    if (!live && (running || !finished)) return;
    const float s = fl::Scale();
    const std::wstring folder = S.job.OutputFolder();
    const std::string warning = tr("aviso: ", "warning: ");
    auto level = [&](const std::string& l) { return l.rfind("ERROR", 0) == 0 ? 2 : (l.rfind(warning, 0) == 0 ? 1 : 0); };
    static bool handed = false;   // this conversion's result is already in the tool
    if (running && S.job.Stage() < 3) handed = false;   // a new conversion: its check may be over before it is ever seen running
    if (live) handed = false;
    else if (!handed && !g_ver.running) {
        handed = true;
        {
            std::lock_guard<std::mutex> lock(g_ver.mutex);
            g_ver.lines.clear();
            for (const std::string& l : text) g_ver.lines.push_back({level(l), l});
            g_ver.note.clear();
        }
        g_ver.folder = folder;
        g_ver.result = r;
        g_ver.lang = CurrentLang();
        g_ver.finished = true;
        CopyTo(S.tVerify, sizeof(S.tVerify), WideToUtf8(folder));
    }
    if (!live && g_ver.folder != folder) return;   // the tool has since checked another DCP
    fl::Section(tr("Verificación del DCP", "DCP verification"));
    if (!live) {
        DrawDcpInfo(WideToUtf8(g_ver.folder));
        DrawVerifyPanel(160);
        return;
    }
    const bool paused = S.job.Paused();
    const char* hold = paused ? tr("Reanudar", "Resume") : tr("Pausar", "Pause");
    if (fl::AccentButton((std::string(hold) + "###jvpause").c_str(), ImVec2(160 * s, 0))) S.job.SetPaused(!paused);
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Cancelar", "Cancel")) + "###jvcancel").c_str(), ImVec2(130 * s, 0))) AskAbort();
    // the same buttons as the tool; these two wake up when the check is over
    ImGui::BeginDisabled();
    ImGui::SameLine();
    fl::SubtleButton((std::string(tr("Guardar informe HTML", "Save HTML report")) + "###jvreport").c_str(), ImVec2(220 * s, 0));
    ImGui::SameLine();
    fl::SubtleButton((std::string(tr("Copiar resultado", "Copy result")) + "###jvcopy").c_str(), ImVec2(180 * s, 0));
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0, 8 * s));
    std::vector<VerifierState::Line> lines;
    for (const std::string& l : text) lines.push_back({level(l), l});
    DrawVerifyBody(lines, true, paused, false, r, -1.0f, std::string(), 220, &S.job.Verification());   // the bar is the one of the conversion, above
}
#endif

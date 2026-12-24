// WinDCP Player: the DCP player on its own window. Included by ui.cpp after ui_monitor.inc (same State); only the
// WinDCPPlayer target compiles it.

bool g_playerAbout = false;

void DrawPlayerHeader() {
    const float s = fl::Scale();
    const char* about = g_playerAbout ? tr("Volver al reproductor", "Back to the player") : tr("Acerca de", "About");
    const float aboutW = ImGui::CalcTextSize(about).x + 28 * s;
    const float langW = ImGui::CalcTextSize(tr("Automático (Windows)", "Automatic (Windows)")).x + 56 * s;
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::Indent(8 * s);
    const float y = ImGui::GetCursorPosY();
    fl::Brand(std::max(120 * s, ImGui::GetContentRegionAvail().x - aboutW - langW - 40 * s), "Player");
    const float below = ImGui::GetCursorPosY();
    ImGui::SameLine(0, 16 * s);
    ImGui::SetCursorPosY(y + std::max(0.0f, (ImGui::GetItemRectSize().y - ImGui::GetFrameHeight()) * 0.5f));
    if (fl::SubtleButton((std::string(about) + "##pabout").c_str(), ImVec2(aboutW, 0))) g_playerAbout = !g_playerAbout;
    ImGui::SameLine();
    ImGui::SetCursorPosY(y + std::max(0.0f, (below - y - ImGui::GetStyle().ItemSpacing.y - ImGui::GetFrameHeight()) * 0.5f));
    LanguageSelector(langW);
    ImGui::SetCursorPosY(std::max(below, ImGui::GetCursorPosY()));
    ImGui::Unindent(8 * s);
}

void DrawPlayerApp() {
    const float s = fl::Scale();
    S.monMode = 1;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * s, 16 * s));   // the same margin as the Verifier
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    GlobalPlayKey();
    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput) {
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false)) {
            std::string p;
            if (BrowseFolder(p)) { CopyTo(S.playerDir, sizeof(S.playerDir), p); OpenInPlayer(); }
        } else if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false) && S.player.IsOpen()) {
            if (fullscreen::IsOpen()) fullscreen::Close();
            else {
                const std::vector<fullscreen::Monitor> mons = fullscreen::Monitors();
                const size_t m = (size_t)fullscreen::OtherMonitor(mons, vp->PlatformHandleRaw);
                if (m < mons.size() && fullscreen::Open(mons[m])) fullscreen::Show(S.lastRgba, S.lastW, S.lastH, ShownCues(S.player), S.player.Position());
            }
        }
    }

    const float area = ImGui::GetContentRegionAvail().x;
    const bool stacked = area < 820 * s;
    const float sideW = stacked ? area : std::clamp(area * 0.3f, 360 * s, 520 * s);
    const float stageW = stacked ? area : area - sideW - 16 * s;
    const float stageH = stacked ? ImGui::GetContentRegionAvail().y * 0.62f : 0.0f;

    ImGui::BeginChild("pstage", ImVec2(stageW, stageH), false);
    DrawPlayerHeader();
    if (g_playerAbout) {
        ImGui::BeginChild("pabout", ImVec2(0, 0), false);
        DrawAboutPage();
        ImGui::EndChild();
    } else {
        g_playerStage = true;
        if (S.player.IsOpen()) DcpStage();
        else { ImVec2 p0, p1; MonitorScreen(nullptr, 1998.0f / 1080.0f, p0, p1); }
        g_playerStage = false;
    }
    ImGui::EndChild();

    if (!stacked) ImGui::SameLine(0, 16 * s);
    ImGui::BeginChild("pside", ImVec2(sideW, 0), false);
    // the same cards and headings as the main window
    fl::Section("DCP");
    fl::BeginCard("popencard");
    DcpOpenSection();
    if (!S.player.IsOpen()) ImGui::TextColored(fl::T.textDim, "%s", tr("Abra una carpeta DCP o arrástrela a la ventana.", "Open a DCP folder or drop it on the window."));
    fl::EndCard();
    if (S.player.IsOpen()) {
        fl::Section(tr("Imagen y sonido", "Picture and sound"));
        fl::BeginCard("poptcard");
        DcpOptionsSection();
        fl::EndCard();
    }
    fl::Section(tr("Listas", "Playlists"));
    if (ImGui::CollapsingHeader(tr("Lista (SPL)###splh", "Playlist (SPL)###splh"))) DrawSplCard(ImGui::GetContentRegionAvail().x * 0.9f);
    ImGui::EndChild();
    DrawToasts();
    tips::Show();
    ImGui::End();
}

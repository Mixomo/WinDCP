// Projects, presets and the fixed header of every page. Included by ui.cpp inside its namespace.

// ---------------------------------------------------------------------------------------------------
// Files in %APPDATA%\WinDCP: recent projects and the user's presets
// ---------------------------------------------------------------------------------------------------
std::wstring AppDataDir() {
    PWSTR appdata = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) { dir = std::wstring(appdata) + L"\\WinDCP"; CoTaskMemFree(appdata); }
    if (!dir.empty()) CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring FileStem(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring n = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = n.find_last_of(L'.');
    return dot == std::wstring::npos ? n : n.substr(0, dot);
}

void SaveRecent() {
    std::ofstream f(AppDataDir() + L"\\recent.txt", std::ios::trunc | std::ios::binary);
    for (const std::wstring& p : S.recent) f << WideToUtf8(p) << "\n";
}

void LoadProjectLists() {
    S.listsLoaded = true;
    S.recent.clear();
    S.userPresets.clear();
    const std::wstring dir = AppDataDir();
    if (dir.empty()) return;
    std::ifstream f(dir + L"\\recent.txt", std::ios::binary);
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && GetFileAttributesW(Utf8ToWide(line).c_str()) != INVALID_FILE_ATTRIBUTES) S.recent.push_back(Utf8ToWide(line));
    }
    WIN32_FIND_DATAW fd{};
    const HANDLE h = FindFirstFileW((dir + L"\\presets\\*.wdcp").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { S.userPresets.push_back(FileStem(fd.cFileName)); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

void AddRecent(const std::wstring& path) {
    S.recent.erase(std::remove(S.recent.begin(), S.recent.end(), path), S.recent.end());
    S.recent.insert(S.recent.begin(), path);
    if (S.recent.size() > 10) S.recent.resize(10);
    SaveRecent();
}

// ---------------------------------------------------------------------------------------------------
// Project actions
// ---------------------------------------------------------------------------------------------------
void MarkProjectClean() { S.savedText = ProjectText(BuildJob()); }

bool ProjectDirty() {
    if (S.savedText.empty()) return S.input[0] != 0;
    return ProjectText(BuildJob()) != S.savedText;
}

void Sound(Cue cue);
// True when there are unsaved changes: the question about them goes on screen.
bool AskUnsavedBeforeQuit() {
#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)
    // a DCP only opened to be watched, never saved as a project, has nothing to lose
    if (!ProjectDirty() || (S.savedText.empty() && S.dcpReadOnly)) return false;
    if (S.pendingAction != kActionQuit) { S.pendingAction = kActionQuit; Sound(Cue::Warning); }
    return true;
#else
    return false;
#endif
}

bool SaveCurrentProject(bool saveAs) {
    std::wstring p = S.projectPath;
    if (p.empty() || saveAs) {
        if (!BrowseProject(p, true)) return false;
    }
    std::string e;
    if (!SaveProject(p, BuildJob(), e)) { S.lastError = e; return false; }
    S.lastError.clear();
    S.projectPath = p;
    AddRecent(p);
    MarkProjectClean();
    Notify(Note::Info, std::string(tr("Proyecto guardado: ", "Project saved: ")) + WideToUtf8(FileStem(p)));
    return true;
}

void OpenProjectFile(const std::wstring& p) {
    JobSettings js;
    std::string e;
    if (!LoadProject(p, js, e)) { S.lastError = e; return; }
    tl::ForgetHistory();
    ApplyJob(js);
    S.lastError.clear();
    S.projectPath = p;
    S.presetName.clear();   // no preset is chosen for what was just opened: saving must not write over one by surprise
    S.page = Page::Convert;
    S.monClip = 0;
    S.monMode = 0;
    AddRecent(p);
    MarkProjectClean();
    ResumableRun kept;   // an unfinished conversion of this project is shown at once
    if (FindResumableRun(BuildJob(), kept) && kept.frames > 0) S.convTab = 7;
}

void NewProject() {
    tl::ForgetHistory();
    JobSettings d;
    const std::string out = S.output;
    d.outputRoot = Utf8ToWide(out);
    ApplyJob(d);
    S.title[0] = 0;
    S.stems.clear();
    S.markers.clear();
    S.subExtra.clear();
    S.projectPath.clear();
    S.presetName.clear();
    S.savedText.clear();
    S.lastError.clear();
    S.page = Page::Convert;
    S.convTab = 0;
    S.monClip = 0;
    S.monMode = 0;
}

// An action that would throw the current work away: 1 new, 2 open a file, 3 open S.pendingPath.
void DoProjectAction(int action) {
    if (action == 1) NewProject();
    else if (action == 2) { std::wstring p; if (BrowseProject(p, false)) OpenProjectFile(p); }
    else if (action == 3) OpenProjectFile(S.pendingPath);
    else if (action == kActionQuit) S.quitApproved = true;
}

void RequestProjectAction(int action) {
    if (ProjectDirty()) S.pendingAction = action;
    else DoProjectAction(action);
}

void DrawDiscardPopup() {
    const float s = fl::Scale();
    if (S.pendingAction && !ImGui::IsPopupOpen("###discard")) ImGui::OpenPopup("###discard");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!fl::BeginDialog(tr("Cambios sin guardar###discard", "Unsaved changes###discard"))) return;
    const bool quitting = S.pendingAction == kActionQuit;
    ImGui::TextUnformatted(quitting ? tr("Hay cambios sin guardar. ¿Desea salir?", "There are unsaved changes. Do you want to quit?")
                                    : tr("El proyecto actual tiene cambios sin guardar.", "The current project has unsaved changes."));
    ImGui::Dummy(ImVec2(0, 8 * s));
    int go = 0;
    float bw = 0.0f;
    if (quitting) DialogRow({tr("Salir", "Quit"), tr("Guardar y salir", "Save and quit"), tr("Cancelar", "Cancel")}, bw);
    else DialogRow({tr("Guardar", "Save"), tr("Descartar", "Discard"), tr("Cancelar", "Cancel")}, bw);
    if (quitting) {
        if (fl::SubtleButton(tr("Salir##quit", "Quit##quit"), ImVec2(bw, 0))) { go = kActionQuit; S.pendingAction = 0; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (fl::AccentButton(tr("Guardar y salir##savequit", "Save and quit##savequit"), ImVec2(bw, 0))) {
            if (SaveCurrentProject(false)) go = kActionQuit;
            S.pendingAction = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (fl::SubtleButton(tr("Cancelar", "Cancel"), ImVec2(bw, 0))) { S.pendingAction = 0; ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
        if (go) DoProjectAction(go);
        return;
    }
    if (fl::AccentButton(tr("Guardar", "Save"), ImVec2(bw, 0))) {
        if (SaveCurrentProject(false)) go = S.pendingAction;
        S.pendingAction = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (fl::SubtleButton(tr("Descartar", "Discard"), ImVec2(bw, 0))) { go = S.pendingAction; S.pendingAction = 0; ImGui::CloseCurrentPopup(); }
    ImGui::SameLine();
    if (fl::SubtleButton(tr("Cancelar", "Cancel"), ImVec2(bw, 0))) { S.pendingAction = 0; ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
    if (go) DoProjectAction(go);
}

// ---------------------------------------------------------------------------------------------------
// Presets: one built-in starting point and the user's own. Technical settings only, never the content (files, titles, clips, subtitles)
// ---------------------------------------------------------------------------------------------------
const char* const kStartPreset = "\x01start";   // its name in S.presetName; shown translated
const char* StartPresetName() { return tr("Punto de partida (DCP estándar)", "Starting point (standard DCP)"); }

void ApplyPreset(JobSettings p) {
    const JobSettings cur = BuildJob();
    p.input = cur.input;
    p.outputRoot = cur.outputRoot;
    p.title = S.title;
    p.startSec = cur.startSec; p.endSec = cur.endSec;
    p.subtitlePath = cur.subtitlePath; p.subtitleStream = cur.subtitleStream; p.subOffsetSec = cur.subOffsetSec;
    p.captionPath = cur.captionPath; p.captionStream = cur.captionStream;
    p.extraClips = cur.extraClips;
    p.extraSubtitles = cur.extraSubtitles;
    p.markers = cur.markers;
    p.reelCuts = cur.reelCuts;
    p.audio.stream = cur.audio.stream;
    p.stems = cur.stems;
    p.rightEyePath = cur.rightEyePath;
    p.look = cur.look;
    // nothing a preset file may say about files or about this project's programme is taken: only its settings
    p.subStyle.fontPath = cur.subStyle.fontPath;
    p.lutPath = cur.lutPath;
    p.coverTemplate = cur.coverTemplate;
    p.signVideo = cur.signVideo;
    p.dcpKey = cur.dcpKey; p.dcpOv = cur.dcpOv;
    p.extraCaptions = cur.extraCaptions;
    p.freeTracks = cur.freeTracks; p.segments = cur.segments; p.seeded = cur.seeded;
    p.timing = cur.timing;
    p.repeat = cur.repeat;
    p.annotation = cur.annotation;
    p.contentVersion = cur.contentVersion;
    p.meta.fullTitle = cur.meta.fullTitle;
    ApplyJob(p);
    S.lastError.clear();
}

// The usual delivery to a cinema: SMPTE, 2K, 24 fps, up to 250 Mbit/s, 5.1 at 48 kHz, not encrypted, ISDCF name.
void ApplyStartPreset() {
    const JobSettings cur = BuildJob();
    JobSettings p;
    p.container = S.info.height > 0 && (double)S.info.width / S.info.height >= 2.2 ? 1 : 0;   // Scope for wide pictures, Flat otherwise
    p.matchSpeed = S.info.fps > 23.9 && S.info.fps < 23.99;   // 23.976 -> 24 without repeating pictures
    p.dcncName = true;
    p.contentKind = cur.contentKind;
    p.issuer = cur.issuer; p.creator = cur.creator;
    p.meta = cur.meta;
    p.ratingAgency = cur.ratingAgency; p.ratingLabel = cur.ratingLabel;
    ApplyPreset(p);
    S.presetName = kStartPreset;
}

void ApplyUserPreset(const std::wstring& name) {
    JobSettings p;
    std::string e;
    if (!LoadProject(AppDataDir() + L"\\presets\\" + name + L".wdcp", p, e)) { S.lastError = e; return; }
    ApplyPreset(p);
}

void SaveUserPreset(const std::string& name) {
    std::wstring w;
    for (wchar_t c : Utf8ToWide(name)) if (!wcschr(L"\\/:*?\"<>|", c)) w += c;
    if (w.empty()) return;
    JobSettings p = BuildJob();
    p.input.clear();
    p.outputRoot.clear();
    p.title.clear();
    p.startSec = p.endSec = 0;
    p.subtitlePath.clear(); p.subtitleStream = -1; p.subOffsetSec = 0;
    p.captionPath.clear(); p.captionStream = -1;
    p.extraClips.clear(); p.extraSubtitles.clear(); p.markers.clear(); p.reelCuts.clear(); p.stems.clear();
    p.audio.stream = -1;
    p.rightEyePath.clear();
    p.look = ClipLook{};
    p.subStyle.fontPath.clear(); p.lutPath.clear(); p.coverTemplate.clear(); p.signVideo.clear();
    p.dcpKey.clear(); p.dcpOv.clear(); p.extraCaptions.clear();
    p.freeTracks = false; p.segments.clear(); p.seeded.clear();
    p.timing = ClipTiming{}; p.repeat = 1;
    p.annotation.clear(); p.contentVersion.clear(); p.meta.fullTitle.clear();
    CreateDirectoryW((AppDataDir() + L"\\presets").c_str(), nullptr);
    std::string e;
    if (!SaveProject(AppDataDir() + L"\\presets\\" + w + L".wdcp", p, e)) { S.lastError = e; return; }
    LoadProjectLists();
    S.presetName = WideToUtf8(w);
}

// ---------------------------------------------------------------------------------------------------
// The fixed header of the project page: project, preset and tabs (they do not scroll)
// ---------------------------------------------------------------------------------------------------
void DrawProjectBar() {
    const float s = fl::Scale();
    if (!S.listsLoaded) LoadProjectLists();
    float labelW = std::max(ImGui::CalcTextSize(tr("Proyecto", "Project")).x, ImGui::CalcTextSize("Preset").x) + 14 * s;
    const float buttons = 3 * 44 * s + 3 * ImGui::GetStyle().ItemSpacing.x;
    const float left = ImGui::GetCursorPosX();
    const bool labels = ImGui::GetContentRegionAvail().x - labelW - buttons >= 220 * s;   // a narrow page drops them
    if (!labels) labelW = 0;
    float comboW = std::max(90 * s, std::min(460 * s, ImGui::GetContentRegionAvail().x - labelW - buttons - 8 * s));
    const std::string name = S.projectPath.empty() ? std::string(tr("Sin guardar", "Not saved")) : WideToUtf8(FileStem(S.projectPath));
    // too narrow for the name beside the buttons: the combo takes the whole line and the buttons go under it
    const bool stacked = comboW < ImGui::CalcTextSize(name.c_str()).x + ImGui::GetStyle().FramePadding.x + 30 * s;
    if (stacked) comboW = ImGui::GetContentRegionAvail().x - labelW - 8 * s;

    if (labels) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(fl::T.textDim, "%s", tr("Proyecto", "Project"));
        ImGui::SameLine(left + labelW);
    }
    ImGui::SetNextItemWidth(comboW);
    const bool open = fl::BeginCombo("##project", name.c_str());
    if (open) {
        if (S.recent.empty()) ImGui::TextColored(fl::T.textDim, "%s", tr("No hay proyectos recientes", "No recent projects"));
        for (size_t i = 0; i < S.recent.size(); ++i) {
            ImGui::PushID((int)i);
            if (ImGui::Selectable(WideToUtf8(FileStem(S.recent[i])).c_str(), S.recent[i] == S.projectPath)) { S.pendingPath = S.recent[i]; RequestProjectAction(3); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", WideToUtf8(S.recent[i]).c_str());
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable(tr("Guardar como...", "Save as..."))) SaveCurrentProject(true);
        ImGui::EndCombo();
    }
    auto iconButton = [&](const char* icon, const char* id, const char* tip) {
        if (!stacked || std::strcmp(id, "##pnew") != 0) ImGui::SameLine();
        const bool hit = fl::SubtleButton((std::string(icon) + id).c_str(), ImVec2(44 * s, 0));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        return hit;
    };
    if (iconButton(ICON_ADD, "##pnew", tr("Proyecto nuevo", "New project"))) RequestProjectAction(1);
    if (iconButton(ICON_OPEN, "##popen2", tr("Abrir proyecto", "Open project"))) RequestProjectAction(2);
    if (iconButton(ICON_SAVE, "##psave", tr("Guardar proyecto (Ctrl+S)", "Save project (Ctrl+S)"))) SaveCurrentProject(false);
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) SaveCurrentProject(false);

    if (labels) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(fl::T.textDim, "Preset");
        ImGui::SameLine(left + labelW);
    }
    ImGui::SetNextItemWidth(stacked ? comboW - 3 * (44 * s + ImGui::GetStyle().ItemSpacing.x) : comboW);   // its buttons stay beside it
    const bool popen = fl::BeginCombo("##preset", S.presetName == kStartPreset ? StartPresetName() : S.presetName.empty() ? (labels ? tr("Elegir un preset...", "Choose a preset...") : "Preset...") : S.presetName.c_str());
    if (popen) {
        if (ImGui::Selectable(StartPresetName(), S.presetName == kStartPreset)) ApplyStartPreset();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("SMPTE, 2K, 24 fps, Flat (Scope si la imagen es panorámica), 250 Mbit/s, 5.1 a 48 kHz, sin cifrar, nombre ISDCF. No toca archivos, títulos ni subtítulos.",
                                                            "SMPTE, 2K, 24 fps, Flat (Scope for wide pictures), 250 Mbit/s, 5.1 at 48 kHz, not encrypted, ISDCF name. Files, titles and subtitles are left alone."));
        if (!S.userPresets.empty()) ImGui::Separator();
        for (const std::wstring& u : S.userPresets) {
            const std::string n = WideToUtf8(u);
            if (ImGui::Selectable(n.c_str())) { ApplyUserPreset(u); S.presetName = n; }
        }
        ImGui::EndCombo();
    }
    bool isUser = false;
    for (const std::wstring& u : S.userPresets) isUser |= WideToUtf8(u) == S.presetName;
    if (iconButton(ICON_ADD, "##prnew", tr("Guardar los ajustes actuales como preset nuevo", "Save the current settings as a new preset"))) ImGui::OpenPopup("presetname");
    // with one of the user's presets chosen, saving writes over it; otherwise there is nothing to write over and it asks for a name
    const std::string saveTip = isUser ? std::string(tr("Guardar los ajustes actuales en el preset «", "Save the current settings into the preset “")) + S.presetName + tr("» (lo sobrescribe)", "” (overwrites it)")
                                       : std::string(tr("Guardar los ajustes actuales como preset", "Save the current settings as a preset"));
    if (iconButton(ICON_SAVE, "##prsave", saveTip.c_str())) {
        if (isUser) {
            const std::string chosen = S.presetName;
            S.lastError.clear();
            SaveUserPreset(chosen);
            if (S.lastError.empty()) Notify(Note::Info, std::string(tr("Preset guardado: ", "Preset saved: ")) + chosen);
        } else ImGui::OpenPopup("presetname");
    }
    if (isUser && iconButton(ICON_DELETE, "##prdel", tr("Borrar este preset", "Delete this preset"))) ImGui::OpenPopup("presetdelete");
    if (fl::BeginPopup("presetname")) {
        ImGui::TextUnformatted(tr("Nombre del preset", "Preset name"));
        ImGui::SetNextItemWidth(260 * s);
        const bool enter = ImGui::InputText("##pn", S.presetNew, sizeof(S.presetNew), ImGuiInputTextFlags_EnterReturnsTrue);
        if ((fl::AccentButton(tr("Guardar", "Save"), ImVec2(120 * s, 0)) || enter) && S.presetNew[0]) { SaveUserPreset(S.presetNew); S.presetNew[0] = 0; ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (fl::BeginPopup("presetdelete")) {
        ImGui::Text("%s «%s»?", tr("¿Borrar el preset", "Delete the preset"), S.presetName.c_str());
        if (fl::AccentButton(tr("Borrar", "Delete"), ImVec2(120 * s, 0))) {
            DeleteFileW((AppDataDir() + L"\\presets\\" + Utf8ToWide(S.presetName) + L".wdcp").c_str());
            S.presetName.clear();
            LoadProjectLists();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!S.lastError.empty() && S.convTab != 7) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.danger, "%s", S.lastError.c_str());
        ImGui::PopTextWrapPos();
    }
}

void DrawPageHeader() {
    const float s = fl::Scale();
    if (S.page == Page::Convert) {
        DrawProjectBar();
        static const char* tabsEs[] = {"Origen", "Imagen", "Sonido", "Subtítulos", "Paquete", "Bobinas", "Metadatos", "Crear DCP"};
        static const char* tabsEn[] = {"Source", "Picture", "Sound", "Subtitles", "Package", "Reels", "Metadata", "Create DCP"};
        ImGui::Dummy(ImVec2(0, 4 * s));
        fl::Tabs("convtabs", &S.convTab, CurrentLang() == Lang::Es ? tabsEs : tabsEn, 8);
        if (S.job.State() == JobState::Running && S.convTab != 7) {   // a thin reminder while converting
            const int64_t total = S.job.FramesTotal();
            const float f = total > 0 ? std::min(1.0f, (float)S.job.FramesDone() / (float)total) : 0.0f;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x - 24 * s;
            if (ImGui::InvisibleButton("##miniprog", ImVec2(w, 10 * s))) S.convTab = 7;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s %.0f %%", tr("Convirtiendo", "Converting"), f * 100.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(ImVec2(p.x, p.y + 2 * s), ImVec2(p.x + w, p.y + 8 * s), ImGui::ColorConvertFloat4ToU32(fl::T.control), 3 * s);
            dl->AddRectFilled(ImVec2(p.x, p.y + 2 * s), ImVec2(p.x + w * f, p.y + 8 * s), ImGui::ColorConvertFloat4ToU32(fl::T.accent), 3 * s);
        }
    } else if (S.page == Page::Tools) {
        DrawToolsTabs();
    }
}

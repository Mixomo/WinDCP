// The assistant: every error, limitation and tip about the project in one floating list that stays on screen while they are
// dealt with. Errors leave when they are fixed; the rest when they are fixed or set aside with "Dismiss". Included by ui.cpp
// inside its namespace.

struct Advice {
    std::string text;
    int severity;          // 2 error, 1 limitation, 0 tip
    int tab;               // tab of the project page that answers it
    std::string row;       // title of the row or section there
};

bool g_wizardOpen = false;
std::set<std::string> g_validated, g_wizardSeen;

void OpenWizard() {
    g_wizardOpen = true;
    g_wizardSeen.clear();
}

std::vector<Advice> CollectAdvice() {
    std::vector<Advice> out;
    auto error = [&](std::string text, int tab, const char* row) { out.push_back({std::move(text), 2, tab, row}); };
    auto there = [](const std::string& path) { return path.find('%') != std::string::npos || GetFileAttributesW(Utf8ToWide(path).c_str()) != INVALID_FILE_ATTRIBUTES; };
    if (!S.input[0]) error(tr("Falta el archivo de entrada.", "There is no input file."), 0, tr("Archivo de entrada", "Input file"));
    else if (!S.infoErr.empty()) error(S.infoErr, 0, tr("Archivo de entrada", "Input file"));
    if (!S.output[0]) error(tr("Falta la carpeta de salida.", "There is no output folder."), 0, tr("Carpeta de salida", "Output folder"));
    for (size_t i = 0; i < S.clips.size(); ++i)
        if (!S.clips[i].path.empty() && (!there(S.clips[i].path) || !S.clips[i].err.empty()))
            error(std::string(tr("No se puede leer el clip: ", "The clip cannot be read: ")) + S.clips[i].path, 0, tr("Programa: más clips", "Programme: more clips"));
    if (S.subMode == 1 && (!S.subtitle[0] || !there(S.subtitle)))
        error(tr("Ha pedido subtítulos de archivo y el archivo falta.", "Subtitles from a file were asked for and the file is missing."), 3, tr("Archivo", "File"));
    if (S.ccMode == 1 && (!S.cc[0] || !there(S.cc)))
        error(tr("Ha pedido closed captions de archivo y el archivo falta.", "Closed captions from a file were asked for and the file is missing."), 3,
              tr("Closed captions (subtítulos para personas sordas)", "Closed captions (for deaf and hard-of-hearing audiences)"));
    if (S.subFont[0] && !there(S.subFont)) error(tr("El archivo de fuente no existe.", "The font file does not exist."), 3, tr("Archivo de fuente propio", "Your own font file"));
    for (const State::StemUi& st : S.stems)
        if (st.path[0] && !there(st.path))
            error(std::string(tr("No existe el archivo de canal: ", "The channel file does not exist: ")) + st.path, 2, tr("Archivos de audio por canal (stems)", "Audio files per channel (stems)"));
    if (S.signVideo[0] && !there(S.signVideo)) error(tr("No existe el vídeo de lengua de signos.", "The sign language video does not exist."), 2, tr("Vídeo del intérprete", "Interpreter video"));
    if (S.job.State() == JobState::Failed) error(S.job.Message(), 7, "");
    if (S.input[0] && !S.title[0]) out.push_back({tr("Falta el título del contenido.", "The content has no title."), 0, 0, tr("Título", "Title")});

    for (const std::string& h : ProjectHints()) {
        auto at = g_hintWhere.find(h);
        const bool known = at != g_hintWhere.end();
        out.push_back({h, g_limitHints.count(h) ? 1 : 0, known ? at->second.first : 7, known ? at->second.second : std::string()});
    }
    std::stable_sort(out.begin(), out.end(), [](const Advice& a, const Advice& b) { return a.severity > b.severity; });
    return out;
}

void GoToAdvice(const Advice& a) {
    S.page = Page::Convert;
    S.convTab = a.tab;
    if (!a.row.empty()) {
        fl::Focus(a.row);
        g_padKey = (int)S.page * 100 + S.convTab;
    }
}

// Takes a click on a notice to where its matter is answered: the setting itself when it is known, the good practices
// page for the summary of tips, the verifier for its verdict, and otherwise the section its words are about or the log.
// Nothing gets here by itself, only a click. Says whether there is such a place; `go` also takes there.
bool GoToNotice(Note kind, const std::string& text, bool openTips, bool go) {
#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)
    if (openTips) { if (go) S.page = Page::Tips; return true; }
    if (text.rfind(tr("Verificaci\xC3\xB3n:", "Verification:"), 0) == 0) { if (go) { S.page = Page::Tools; S.toolsTab = 6; } return true; }
    for (const Advice& a : CollectAdvice())
        if (a.text == text) { if (go) GoToAdvice(a); return true; }
    const auto known = g_hintWhere.find(text);
    if (known != g_hintWhere.end()) { if (go) GoToAdvice({text, 0, known->second.first, known->second.second}); return true; }
    std::string low = text;
    for (char& c : low) c = (char)std::tolower((unsigned char)c);
    auto has = [&](std::initializer_list<const char*> words) {
        for (const char* w : words) if (low.find(w) != std::string::npos) return true;
        return false;
    };
    if (kind != Note::Info) {
        // a failed tool or KDM is answered on the Tools page, at the control it starts from
        auto tool = [&](int tab, const char* row) {
            if (!go) return true;
            S.page = Page::Tools;
            S.toolsTab = tab;
            fl::Focus(row);
            g_padKey = (int)S.page * 100 + S.convTab;
            return true;
        };
        std::string name;
        {
            std::lock_guard<std::mutex> lock(S.toolMutex);
            name = S.toolName;
        }
        if (!name.empty() && text.rfind(ToolLabel(name) + ": ", 0) == 0) {
            if (name == "J2K + WAV") return tool(0, tr("Carpeta de códigos J2K", "J2K codestream folder"));
            if (name == "Assemble") return tool(2, tr("Ensamblar un DCP con MXF existentes", "Assemble a DCP from existing MXF files"));
            if (name == "Subtitles") return tool(3, tr("Archivo de subtítulos", "Subtitle file"));
            if (name == "Copy") return tool(8, tr("Copiar un DCP a un disco y verificarlo", "Copy a DCP to a drive and verify it"));
            if (name == "Export") return tool(8, tr("Exportar un DCP a MP4", "Export a DCP to MP4"));
            if (name == "Edit DCP") return tool(7, tr("Editar los metadatos de un DCP", "Edit the metadata of a DCP"));
            if (name == "Rewrap") return tool(7, tr("DCP a DCP: reempaquetar", "DCP to DCP: rewrap"));
            if (name == "Version") return tool(7, tr("Versión (VF): referenciar un DCP existente", "Version file (VF): reference an existing DCP"));
            if (name == "Combine") return tool(7, tr("Combinar varios DCP en uno", "Combine several DCPs into one"));
            if (name.rfind("MPEG-2", 0) == 0) return tool(7, tr("DCP MPEG-2 (Interop, formato antiguo)", "MPEG-2 DCP (Interop, old format)"));
            return tool(1, tr("Archivo MXF", "MXF file"));   // the extractions, named after what they take out
        }
        if (text == S.kdmResult) {
            if (has({"certif"})) return tool(4, tr("Certificado de la sala", "Cinema certificate"));
            if (has({"huso", "offset", "valid"})) return tool(4, tr("Validez (hora de la sala)", "Validity (cinema's local time)"));
            return tool(4, tr("DCP cifrado", "Encrypted DCP"));
        }
        // anything else: the control of the project its words are about (the first that matches, so the narrow ones come first)
        struct About { std::initializer_list<const char*> words; int tab; const char* es; const char* en; };
        const About about[] = {
            {{"marker", "marca", "ffec", "ffmc", "ffoc", "lfoc"}, 5, "Marcadores del CPL", "CPL markers"},
            {{"bobina", "reel", "punto de corte", "cut point"}, 5, "Dividir en bobinas", "Split into reels"},
            {{"closed caption"}, 3, "Closed captions (subtítulos para personas sordas)", "Closed captions (for deaf and hard-of-hearing audiences)"},
            {{"font", "fuente propia", "fuente de letra", "tipograf"}, 3, "Archivo de fuente propio", "Your own font file"},
            {{"subtit", "subt\xC3\xADt"}, 3, "Subtítulos", "Subtitles"},
            {{"carátula", "cover sheet"}, 4, "Hoja de carátula", "Cover sheet"},
            {{"kdm", "certif", "firma", "signature"}, 4, "Firmar", "Sign"},
            {{"encrypt", "cifr"}, 4, "Cifrar", "Encrypt"},
            {{"stem"}, 2, "Archivos de audio por canal (stems)", "Audio files per channel (stems)"},
            {{"signos", "sign language"}, 2, "Vídeo del intérprete", "Interpreter video"},
            {{"channel", "canal"}, 2, "Canales", "Channels"},
            {{"audio", "sound", "sonido", "loudness", "sonoridad"}, 2, "Pista de audio", "Audio track"},
            {{"lut"}, 1, "LUT 3D (.cube, .3dl)", "3D LUT (.cube, .3dl)"},
            {{"3d", "estereosc", "stereosc"}, 1, "Origen 3D", "3D source"},
            {{"filtro", "filter"}, 1, "Filtro propio", "Custom filter"},
            {{"fundido", "fade"}, 1, "Fundidos", "Fades"},
            {{"mbit", "bit rate", "velocidad de bits"}, 1, "Velocidad de bits máxima", "Maximum bit rate"},
            {{"fps", "frame rate", "fotogramas por"}, 1, "Fotogramas por segundo", "Frame rate"},
            {{"resolu"}, 1, "Resolución", "Resolution"},
            {{"recort", "crop"}, 1, "Recorte de imagen (píxeles)", "Picture crop (pixels)"},
            {{"contenedor", "container"}, 1, "Contenedor", "Container"},
            {{"idioma", "language"}, 6, "Idioma del audio", "Audio language"},
            {{"anotaci", "annotation"}, 4, "Anotación y versión", "Annotation and version"},
            {{"metadat", "metadata"}, 6, "Título completo", "Full content title"},
            {{"salida", "output", "espacio en disco", "disk space"}, 0, "Carpeta de salida", "Output folder"},
            {{"entrada", "input", "vídeo", "video"}, 0, "Archivo de entrada", "Input file"},
            {{"imagen", "picture"}, 1, "Contenedor", "Container"},
        };
        for (const About& a : about)
            if (has(a.words)) {
                if (go) GoToAdvice({text, 0, a.tab, tr(a.es, a.en)});
                return true;
            }
        if (go) S.page = Page::Log;   // nothing on screen answers it
        return true;
    }
    // information: the running or finished conversion, else the log
    if (go) {
        if (S.job.State() != JobState::Idle) { S.page = Page::Convert; S.convTab = 7; }
        else S.page = Page::Log;
    }
    return true;
#else
    (void)kind; (void)text; (void)openTips; (void)go;
    return false;
#endif
}

namespace tl { void Reveal(double t); void Unfold(); }

// The blocks of one track, each with its own fix, and one button for all of them.
void DrawOverlapBlocks(const OverlapTrack& t) {
    const float s = fl::Scale();
    const int fps = kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)];
    const bool busy = S.job.State() == JobState::Running;
    ImGui::BeginDisabled(busy);
    if (fl::AccentButton((std::string(tr("Corregir todos", "Fix all")) + "##ovall").c_str(), ImVec2(190 * s, 0))) FixOverlaps(t, -1);
    for (size_t k = 0; k < t.bad.size() && k < 40; ++k) {
        const SrtCue& q = t.cues[t.bad[k]];
        ImGui::PushID((int)k);
        std::string text = PlainText(q.text);
        std::replace(text.begin(), text.end(), '\n', ' ');
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s  %s", Timecode((int64_t)std::llround(q.start * fps), fps).c_str(), text.c_str());
        ImGui::PopTextWrapPos();
        const auto at = g_overlapAt.find({t.path, q.start});
        // the timeline knows where a block falls once it has drawn it: unfold it first and go there when it has
        static std::pair<std::string, double> wanted;
        const std::pair<std::string, double> key{t.path, q.start};
        if (fl::SubtleButton(tr("Ver##ovsee", "Show##ovsee"), ImVec2(90 * s, 0))) { wanted = key; tl::Unfold(); }
        if (wanted == key && at != g_overlapAt.end()) { tl::Reveal(at->second); wanted = {}; }
        ImGui::SameLine();
        if (fl::SubtleButton(tr("Corregir##ovfix", "Fix##ovfix"), ImVec2(110 * s, 0))) FixOverlaps(t, (int)t.bad[k]);
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    if (!g_overlapError.empty()) ImGui::TextColored(fl::T.danger, "%s", g_overlapError.c_str());
}

void DrawWizard() {
    if (g_wizardAsk) { g_wizardAsk = false; OpenWizard(); }
    static std::string forInput;
    if (forInput != S.input) {   // accepted advice belongs to one project
        forInput = S.input;
        g_validated.clear();
        g_wizardSeen.clear();
    }
    if (!g_wizardOpen) return;
    const float s = fl::Scale();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 550 * s, vp->WorkPos.y + 60 * s), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(530 * s, std::min(600 * s, vp->WorkSize.y - 80 * s)), ImGuiCond_Appearing);
    ImVec4 back = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);   // the root window has no background of its own to lend
    back.w = 1.0f;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, back);
    bool shown = false;
    {
        const fl::FloatLook look(26, 22);
        shown = ImGui::Begin(tr("Asistente###wizard", "Assistant###wizard"), &g_wizardOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    }
    if (shown) {
        fl::RedClose();
        const std::vector<Advice> list = CollectAdvice();
        std::set<std::string> open;
        for (const Advice& a : list) {
            g_wizardSeen.insert(a.text);
            if (a.severity == 2 || !g_validated.count(a.text)) open.insert(a.text);
        }
        const int total = (int)g_wizardSeen.size(), done = total - (int)open.size();
        ImGui::PushFont(fl::fontSubtitle);
        ImGui::Text(tr("%d/%d completados", "%d/%d completed"), done, total);
        ImGui::PopFont();
        ImGui::ProgressBar(total ? (float)done / (float)total : 1.0f, ImVec2(-FLT_MIN, 0), "");
        if (open.empty()) ImGui::TextColored(fl::T.success, "%s  %s", ICON_CHECK, tr("Nada pendiente.", "Nothing left to do."));
        ImGui::BeginChild("advice", ImVec2(0, 0), false);
        int n = 0;
        for (const Advice& a : list) {
            if (!open.count(a.text)) continue;
            ImGui::PushID(n++);
            ImGui::Separator();
            const ImVec4 c = a.severity == 2 ? fl::T.danger : a.severity == 1 ? fl::T.warning : fl::T.success;
            ImGui::TextColored(c, "%s", a.severity == 2 ? tr("Error", "Error") : a.severity == 1 ? tr("Advertencia (no es obligatorio)", "Warning (not mandatory)")
                                                                                                  : tr("Consejo (no es obligatorio)", "Tip (not mandatory)"));
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(a.text.c_str());
            ImGui::PopTextWrapPos();
            if (fl::SubtleButton(tr("Ir al punto##wgo", "Take me there##wgo"), ImVec2(150 * s, 0))) GoToAdvice(a);
            const auto over = g_overlapHint.find(a.text);
            const std::vector<OverlapTrack> tracks = over == g_overlapHint.end() ? std::vector<OverlapTrack>() : Overlaps();
            const bool blocks = over != g_overlapHint.end() && over->second < tracks.size();
            if (a.severity < 2) {
                ImGui::SameLine();
                if (fl::SubtleButton(tr("Descartar##wok", "Dismiss##wok"), ImVec2(130 * s, 0))) g_validated.insert(a.text);
            }
            if (blocks) DrawOverlapBlocks(tracks[over->second]);
            ImGui::PopID();
        }
        if (!g_validated.empty()) {
            ImGui::Separator();
            if (fl::SubtleButton(tr("Volver a mostrar lo descartado##wreset", "Show dismissed items again##wreset"))) g_validated.clear();
        }
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

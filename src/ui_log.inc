// Log page: one card per problem, in plain words, with the technical text folded under it to copy. Plain activity is
// gathered into shared cards. Included by ui.cpp inside its namespace.

struct LogEntry {
    Note kind;
    std::string time, text;    // the first line, without its time
    std::string detail;        // every line of it, as written
    size_t first = 0;          // index in the log
};

// What the user can do about a problem, told from the words of the message.
const char* LogAdvice(const std::string& line) {
    std::string low = line;
    for (char& c : low) c = (char)std::tolower((unsigned char)c);
    auto any = [&](std::initializer_list<const char*> words) {
        for (const char* w : words) if (low.find(w) != std::string::npos) return true;
        return false;
    };
    if (any({"cuda", "nvjpeg", "gpu"}))
        return tr("Problema con la tarjeta gráfica. Actualice el controlador de NVIDIA y cierre otros programas que usen la GPU.",
                  "A problem with the graphics card. Update the NVIDIA driver and close other programs using the GPU.");
    if (any({"disk", "disco", "space", "espacio", "write", "escrib"}))
        return tr("No se pudo escribir. Compruebe que el disco tiene espacio libre y que puede guardar en esa carpeta.",
                  "Writing failed. Check that the disk has free space and that you can save in that folder.");
    if (any({"kdm", "certif", "key", "clave", "cipher", "cifr"}))
        return tr("Problema con claves o certificados. Revise sus fechas y que correspondan a este DCP y a ese equipo.",
                  "A problem with keys or certificates. Check their dates and that they belong to this DCP and that machine.");
    if (any({"subtit", "subtít", "srt", "font", "fuente tipogr"}))
        return tr("Revise el archivo de subtítulos y la fuente elegida.", "Check the subtitle file and the chosen font.");
    if (any({"audio", "sound", "sonido"}))
        return tr("Revise la pista de sonido del archivo y la pestaña Sonido.", "Check the sound track of the file and the Sound tab.");
    if (any({"open", "abrir", "read", "leer", "decod", "not found", "no se encuentra"}))
        return tr("No se pudo leer un archivo. Compruebe que sigue en su sitio, que no está dañado y que ningún programa lo tiene abierto.",
                  "A file could not be read. Check that it is still there, is not damaged and is not held by another program.");
    return tr("Abra el detalle técnico para ver qué ocurrió; puede copiarlo para pedir ayuda.",
              "Open the technical detail to see what happened; you can copy it to ask for help.");
}

std::vector<LogEntry> LogEntries() {
    std::vector<LogEntry> out;
    for (size_t i = 0; i < S.log.size(); ++i) {
        const std::string& l = S.log[i];
        const bool stamped = l.size() > 9 && l[2] == ':' && l[5] == ':';
        const std::string body = stamped ? l.substr(9) : l;
        if (!body.empty() && body[0] == ' ' && !out.empty()) { out.back().detail += l + "\n"; continue; }
        const Note kind = LogKind(body);
        if (kind == Note::Info && !out.empty() && out.back().kind == Note::Info) { out.back().detail += l + "\n"; out.back().text = body; continue; }
        LogEntry e{kind, stamped ? l.substr(0, 8) : std::string(), body, {}, i};
        if (kind != Note::Info)   // a few lines of what was going on just before
            for (size_t k = i > 6 ? i - 6 : 0; k < i; ++k) e.detail += S.log[k] + "\n";
        e.detail += l + "\n";
        out.push_back(std::move(e));
    }
    return out;
}

void DrawLogPage() {
    PullLog();
    const float s = fl::Scale();
    static int filter = 0;
    static const char* es[] = {"Todo", "Problemas"};
    static const char* en[] = {"Everything", "Problems"};
    fl::Segmented("logfilter", &filter, CurrentLang() == Lang::Es ? es : en, 2, 260 * s);
    ImGui::SameLine(0, 16 * s);
    auto report = [&](const std::string& lines) {
        ImGui::SetClipboardText(("WinDCP " + std::string(kVersion) + "\n" + lines).c_str());
    };
    if (fl::SubtleButton(tr("Copiar todo##logall", "Copy all##logall"))) {
        std::string all;
        for (const std::string& l : S.log) all += l + "\n";
        report(all);
    }
    ImGui::SameLine();
    if (fl::SubtleButton(tr("Limpiar##logclear", "Clear##logclear"))) S.log.clear();
    ImGui::Dummy(ImVec2(0, 6 * s));

    const std::vector<LogEntry> entries = LogEntries();
    int shown = 0;
    for (size_t n = entries.size(); n-- > 0 && shown < 100;) {   // the newest first
        const LogEntry& e = entries[n];
        const bool error = e.kind == Note::Error, warning = e.kind == Note::Limit;
        if (filter == 1 && !error && !warning) continue;
        ++shown;
        ImGui::PushID((int)e.first);
        fl::BeginCard("logentry");
        const ImVec4 colour = error ? fl::T.danger : (warning ? fl::T.warning : fl::T.accent);
        ImGui::TextColored(colour, "%s  %s", error || warning ? ICON_WARNING : ICON_INFO,
                           error ? tr("Error", "Error") : (warning ? tr("Aviso", "Warning") : tr("Actividad", "Activity")));
        ImGui::SameLine();
        ImGui::TextColored(fl::T.textFaint, "%s", e.time.c_str());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(e.text.c_str());
        if (error || warning) ImGui::TextColored(fl::T.textDim, "%s", LogAdvice(e.text));
        ImGui::PopTextWrapPos();
        if (error) {
            if (fl::SubtleButton((std::string(ICON_OPEN) + "  " + tr("Informar en GitHub", "Report on GitHub") + "##logissue").c_str()))
                ShellExecuteW(nullptr, L"open", L"https://github.com/Mixomo/WinDCP/issues", nullptr, nullptr, SW_SHOWNORMAL);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tr("Abre https://github.com/Mixomo/WinDCP/issues en su navegador. Copie el detalle técnico y péguelo allí; revise antes que no lleve rutas o nombres privados.",
                                           "Opens https://github.com/Mixomo/WinDCP/issues in your browser. Copy the technical detail and paste it there; check first that it holds no private paths or names."));
        }
        if (ImGui::TreeNode("detail", "%s", tr("Detalle técnico", "Technical detail"))) {
            std::vector<char> buf(e.detail.begin(), e.detail.end());
            buf.push_back(0);
            const int lines = (int)std::count(e.detail.begin(), e.detail.end(), '\n');
            const float h = ImGui::GetTextLineHeight() * (float)std::clamp(lines + 2, 4, 14);
            ImGui::InputTextMultiline("##text", buf.data(), buf.size(), ImVec2(-1, h), ImGuiInputTextFlags_ReadOnly);
            if (fl::SubtleButton(tr("Copiar##logcopy", "Copy##logcopy"))) report(e.detail);
            ImGui::TreePop();
        }
        fl::EndCard();
        ImGui::PopID();
    }
    if (!shown) ImGui::TextColored(fl::T.textDim, "%s", filter ? tr("Sin errores ni avisos.", "No errors or warnings.") : tr("Todavía no hay nada registrado.", "Nothing logged yet."));
}

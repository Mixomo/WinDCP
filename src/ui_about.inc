// "About" page: version, author, licences and links to the libraries WinDCP includes.
// Included from ui.cpp (inside its anonymous namespace).

// Text that opens a web page in the user's own browser.
void Link(const char* text, const char* url) {
    ImGui::PushStyleColor(ImGuiCol_Text, fl::T.accent);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    if (!ImGui::IsItemHovered()) return;
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(mn.x, mx.y), ImVec2(mx.x, mx.y), fl::Col(fl::T.accent));
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetTooltip("%s", url);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ShellExecuteW(nullptr, L"open", Utf8ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// A licence file shipped next to the program; the web copy when this build does not carry it.
void OpenShippedText(const wchar_t* name, const wchar_t* url) {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::filesystem::path file = std::filesystem::path(exe).parent_path() / name;
    std::error_code ec;
    if (std::filesystem::exists(file, ec))
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + file.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else if (url)
        ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

// Interface language: that of Windows, English or Spanish, saved for the converter, the player and the verifier alike.
void LanguageSelector(float width) {
    const char* items[] = {tr("Automático (Windows)", "Automatic (Windows)"), "English", "Español"};
    int idx = Settings().language < 0 ? 0 : (Settings().language == 1 ? 2 : 1);
    ImGui::SetNextItemWidth(width);
    if (fl::Combo("##applang", &idx, items, 3)) {
        Settings().language = idx - 1;   // -1 follows Windows
        SetLang(idx == 0 ? SystemLang() : (idx == 2 ? Lang::Es : Lang::En));
        S.langIndex = CurrentLang() == Lang::Es ? 1 : 0;
        SaveSettings();
    }
}

struct Credit {
    const char* name;
    const char* url;
    const char* es;
    const char* en;
    const char* licence;
};

void CreditTable(const char* id, const Credit* rows, int count) {
    if (!ImGui::BeginTable(id, 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupColumn("use", ImGuiTableColumnFlags_WidthStretch, 1.8f);
    ImGui::TableSetupColumn("licence", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    for (int i = 0; i < count; ++i) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        Link(rows[i].name, rows[i].url);
        ImGui::TableNextColumn();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(fl::T.textDim, "%s", tr(rows[i].es, rows[i].en));
        ImGui::PopTextWrapPos();
        {
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(fl::T.textDim, "%s", rows[i].licence);
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::EndTable();
}

void DrawAboutPage() {
    const float s = fl::Scale();

    fl::BeginCard("about-app");
    fl::Brand(ImGui::GetContentRegionAvail().x);
    ImGui::TextColored(fl::T.textDim, tr("Versión %s", "Version %s"), kVersion);
    ImGui::TextUnformatted(tr("Autor: Ezequiel Casas (Mixomo)", "Author: Ezequiel Casas (Mixomo)"));
    Link("https://github.com/Mixomo", "https://github.com/Mixomo");
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(tr("DCP son las siglas de Digital Cinema Package (paquete de cine digital): la carpeta de archivos normalizada (SMPTE o Interop) que reproducen los proyectores de las salas de cine. Lleva la imagen en JPEG 2000 y color XYZ, el sonido PCM sin compresión, los subtítulos y los archivos XML que lo describen y permiten comprobarlo, y puede ir cifrada.",
                              "DCP stands for Digital Cinema Package: the standard set of files (SMPTE or Interop) that cinema projectors play. It holds the picture as JPEG 2000 in XYZ colour, uncompressed PCM sound, the subtitles and the XML files that describe it and let it be checked, and it can be encrypted."));
    ImGui::TextUnformatted(tr("Se usa para estrenar largometrajes y cortometrajes, presentar obras a festivales y proyectar tráileres, publicidad y otros contenidos en salas.",
                              "It is used to release features and shorts, to submit works to festivals and to show trailers, advertising and other content in cinemas."));
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::TextColored(fl::T.textDim, "%s", tr("Convertidor a DCP, reproductor y herramientas de DCP, sin conexión, para proyectos personales, estudiantiles e independientes. Usa la GPU NVIDIA para el JPEG 2000 cuando la hay.",
                                               "Offline DCP converter, player and DCP tools for personal, student and independent projects. Uses an NVIDIA GPU for JPEG 2000 when there is one."));
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::TextUnformatted("Copyright (C) 2026 Ezequiel Casas (Mixomo)");
    ImGui::TextColored(fl::T.textDim, "%s", tr("Software libre bajo la licencia GNU GPL, versión 3 o posterior, con un permiso adicional (sección 7) para las bibliotecas de NVIDIA. Se distribuye SIN NINGUNA GARANTÍA.",
                                               "Free software under the GNU GPL, version 3 or later, with an additional permission (section 7) for the NVIDIA libraries. Distributed WITHOUT ANY WARRANTY."));
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (fl::SubtleButton((std::string(ICON_OPEN) + "  " + tr("Especificaciones DCP (ISDCF)", "DCP specifications (ISDCF)") + "##aboutisdcf").c_str()))
        ShellExecuteW(nullptr, L"open", L"https://isdcf.com/", nullptr, nullptr, SW_SHOWNORMAL);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "https://isdcf.com/");
    if (fl::SubtleButton((std::string(tr("Texto de la GPL v3", "GPL v3 text")) + "##aboutgpl").c_str()))
        OpenShippedText(L"LICENSE", L"https://www.gnu.org/licenses/gpl-3.0.html");
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Avisos de terceros", "Third-party notices")) + "##aboutnotice").c_str()))
        OpenShippedText(L"NOTICE.md", nullptr);
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Licencia de NVIDIA CUDA", "NVIDIA CUDA licence")) + "##abouteula").c_str()))
        OpenShippedText(L"CUDA-EULA.txt", L"https://docs.nvidia.com/cuda/eula/index.html");
    fl::EndCard();

    static const Credit libs[] = {
        {"FFmpeg", "https://ffmpeg.org", "Lectura, decodificación y filtros de vídeo y audio", "Reading, decoding and filtering video and audio", "LGPL-3.0"},
        {"FFmpeg-Builds", "https://github.com/FFmpeg-Builds/FFmpeg-Builds", "Las DLL de FFmpeg incluidas y su código fuente", "The included FFmpeg DLLs and their source", "LGPL-3.0"},
        {"asdcplib", "https://github.com/cinecert/asdcplib", "MXF y cifrado AES de las pistas (con cambios marcados «WinDCP»)", "MXF and AES track encryption (changes marked “WinDCP”)", "BSD-3-Clause"},
        {"OpenJPEG 2.5.3", "https://www.openjpeg.org", "JPEG 2000 en la CPU (con un cambio en t1.c)", "JPEG 2000 on the CPU (with a change to t1.c)", "BSD-2-Clause"},
        {"Expat", "https://libexpat.github.io", "Lectura de XML", "XML reading", "MIT"},
        {"Dear ImGui 1.91.9", "https://github.com/ocornut/imgui", "Interfaz gráfica", "Graphical interface", "MIT"},
        {"Liberation Sans", "https://github.com/liberationfonts/liberation-fonts", "Fuente de subtítulos incluida", "Included subtitle font", "SIL OFL 1.1"},
        {"LtRt Matrix Decoder v0.4", "https://github.com/MPdecode/LtRtMatrixDecoder", "Upmix opcional de estéreo LtRt (adaptado a C++)", "Optional upmix of LtRt stereo (ported to C++)", "GPL-3.0-or-later"},
        {"FreeSurround (Christian Kothe)", "https://github.com/codanric/RetroSurround", "Upmix opcional por frecuencias, tomado de RetroSurround", "Optional per-frequency upmix, taken from RetroSurround", "GPL-2.0-or-later"},
        {"KISS FFT", "https://github.com/mborgerding/kissfft", "Transformadas de Fourier para FreeSurround", "Fourier transforms for FreeSurround", "BSD-3-Clause"},
        {"NVIDIA nvJPEG2000", "https://developer.nvidia.com/nvjpeg", "JPEG 2000 en la GPU", "JPEG 2000 on the GPU", "NVIDIA EULA"},
        {"NVIDIA CUDA", "https://developer.nvidia.com/cuda-toolkit", "Procesado de imagen en la GPU", "Picture processing on the GPU", "NVIDIA EULA"},
    };
    fl::Section(tr("Bibliotecas incluidas", "Included libraries"));
    fl::BeginCard("about-libs");
    CreditTable("libs", libs, (int)std::size(libs));
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(fl::T.textFaint, "%s", tr("Los enlaces se abren en su navegador. WinDCP no se conecta a la red. Las marcas son de sus propietarios.",
                                                 "Links open in your browser. WinDCP itself does not use the network. Trademarks belong to their owners."));
    ImGui::PopTextWrapPos();
    fl::EndCard();

}

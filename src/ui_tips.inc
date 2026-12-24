// Good practices page. Included by ui.cpp inside its namespace.
// Every line notes, in a comment, the document it comes from (internal research notes, not shown); do not add advice
// that has no published source.

struct Tip {
    const char* es;
    const char* en;
};
struct TipGroup {
    const char* icon;
    const char* es;
    const char* en;
    std::vector<Tip> items;
};

void DrawTipLine(const char* icon, const ImVec4& color, const char* text) {
    ImGui::TextColored(color, "%s", icon);
    ImGui::SameLine(0, 8 * fl::Scale());
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
}

// What this project will write and what of it goes to the cinema: it follows the tracks and options chosen.
void DrawDeliveryCard() {
    const float s = fl::Scale();
    const bool interop = S.standard == 1;
    const bool subs = !S.burn && ((S.subMode == 1 && S.subtitle[0]) || S.subMode == 2);
    const bool captions = (S.ccMode == 1 && S.cc[0]) || S.ccMode == 2;
    const bool reels = S.reelMode != 0 || S.reelAtClips || S.reelAtChapters;
    std::vector<std::string> versions;
    for (const State::SubExtraUi& x : S.subExtra) if (x.path[0]) versions.push_back(x.lang[0] ? x.lang : "es");

    auto head = [](const char* icon, const ImVec4& col, const std::string& text) { DrawTipLine(icon, col, text.c_str()); };
    auto files = [s](const std::string& text) {
        ImGui::Indent(28 * s);
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Unindent(28 * s);
    };
    const std::string index = interop ? "ASSETMAP, VOLINDEX" : "ASSETMAP.xml, VOLINDEX.xml";
    const std::string subFiles = interop ? tr("SUB_….xml y FONT_….ttf (subtítulos y su fuente)", "SUB_….xml and FONT_….ttf (subtitles and their font)")
                                         : tr("SUB_….mxf (subtítulos, con la fuente dentro)", "SUB_….mxf (subtitles, font included)");

    fl::Section(tr("Carpetas y entrega de este proyecto", "Folders and delivery for this project"));
    fl::BeginCard("tipsdelivery");
    head(ICON_FOLDER, fl::T.success, tr("SE ENTREGA: la carpeta del DCP (versión original, OV), completa.", "DELIVER: the DCP folder (original version, OV), complete."));
    files(index + ", PKL_….xml, CPL_….xml");
    files(tr("PIC_….mxf (imagen) y SND_….mxf (sonido)", "PIC_….mxf (picture) and SND_….mxf (sound)"));
    if (subs) files(subFiles);
    if (S.burn && S.subMode != 0) files(tr("Los subtítulos van grabados en la imagen: no tienen archivo.", "The subtitles are burned into the picture: they have no file."));
    if (captions) files(interop ? tr("CC_….xml (subtítulos cerrados)", "CC_….xml (closed captions)") : tr("CC_….mxf (subtítulos cerrados)", "CC_….mxf (closed captions)"));
    if (reels) files(tr("Varias bobinas: un juego de PIC_, SND_ y texto por bobina (_1_, _2_…).", "Several reels: one set of PIC_, SND_ and text files per reel (_1_, _2_…)."));

    for (const std::string& lang : versions) {
        head(ICON_FOLDER, fl::T.success, std::string(tr("SE ENTREGA JUNTO A LA OV: carpeta VF de subtítulos «", "DELIVER TOGETHER WITH THE OV: VF folder for the “")) + lang + tr("», completa.", "” subtitles, complete."));
        files(index + ", PKL_….xml, CPL_….xml");
        files(subFiles);
    }
    if (!versions.empty()) files(tr("Una VF no lleva imagen ni sonido: sin la OV no se reproduce.", "A VF has no picture or sound: it does not play without the OV."));

    head(ICON_WARNING, fl::T.warning, tr("NO SE ENTREGA (queda junto a las carpetas, fuera de ellas):", "DO NOT DELIVER (kept beside the folders, outside them):"));
    files(S.coverSheet ? tr("<nombre>_SHEET.txt (ficha y verificación)", "<name>_SHEET.txt (cover sheet and verification)")
                       : tr("<nombre>_VERIFICATION.txt (resultado de la verificación)", "<name>_VERIFICATION.txt (verification result)"));
    if (!versions.empty()) files(tr("<nombre VF>_VERIFICATION.txt", "<VF name>_VERIFICATION.txt"));
    if (S.encrypt) files(tr("<nombre>_KEYS.txt: las claves. SECRETO.", "<name>_KEYS.txt: the keys. SECRET."));

    head("\xEE\xA0\xAF", fl::T.accent, tr("CÓMO: copie las carpetas enteras, sin renombrar ni modificar archivos, a un disco EXT2/EXT3 (MBR, una partición) o envíelas en ZIP.", "HOW: copy the whole folders, without renaming or editing any file, to an EXT2/EXT3 drive (MBR, one partition) or send them as a ZIP."));
    if (S.encrypt) head("\xEE\xA0\xAF", fl::T.accent, versions.empty() ? tr("Envíe además a cada sala su KDM, por separado.", "Also send each cinema its KDM, separately.")
                                                                   : tr("Envíe además a cada sala, por separado, una KDM por composición: la OV y cada VF.", "Also send each cinema, separately, one KDM per composition: the OV and each VF."));
    fl::EndCard();
}

void DrawTipsPage() {
    static const TipGroup groups[] = {
        {ICON_VIDEO, "Imagen", "Picture",
         {{"Para la máxima compatibilidad, use un vídeo de entrada exportado en SDR. Si no, deberá proporcionar un LUT a SDR, y no se garantiza que la imagen se visualice correctamente.", "For maximum compatibility, use an input video exported in SDR. Otherwise you will need to provide a LUT to SDR, and a correct-looking picture is not guaranteed."} /* asked for by the author */,
          {"Use un contenedor estándar: Flat 1998×1080, Scope 2048×858 o completo 2048×1080 (el doble en 4K). Otros pueden fallar en algunos proyectores.", "Use a standard container: Flat 1998×1080, Scope 2048×858 or Full 2048×1080 (twice that for 4K). Others may fail on some projectors."} /* easyDCP Creator · DCP-o-matic */,
          {"24 fps es lo más seguro. 25 fps pide SMPTE; 30, 48 o más no los admiten todos los proyectores.", "24 fps is the safest. 25 fps needs SMPTE; 30, 48 and above are not supported by every projector."} /* DCP-o-matic */,
          {"El máximo es 250 Mbit/s. Algunos proyectores fallan cerca de él: bajar a unos 200 no suele notarse.", "The maximum is 250 Mbit/s. A few projectors struggle close to it: about 200 is unlikely to be visible."} /* easyDCP Creator · DCP-o-matic */,
          {"Para ir sobre seguro, codifique por debajo de 245 Mbit/s: hay distribuidoras que lo piden, sobre todo en 4K y con cifrado.", "To be safe, encode below 245 Mbit/s: some distributors ask for it, above all with 4K and encryption."} /* ISDCF · actas de reuniones */,
          {"La base que funciona en todo el mundo es 2K con sonido 5.1. Hay equipos, sobre todo en Norteamérica, que no reproducen 25 fps.", "The baseline that plays worldwide is 2K with 5.1 sound. Some equipment, above all in North America, does not play 25 fps."} /* ISDCF · actas de reuniones */,
          {"Entregue en Flat o Scope; el contenedor completo se desaconseja.", "Deliver in Flat or Scope; the full container is discouraged."} /* ISDCF · perfil B2.1 */,
          {"El 3D en 4K lo reproducen muy pocos proyectores.", "Very few projectors play 4K 3D."} /* DCP-o-matic */,
          {"Una imagen 1.33 o 2.66 con barras dentro de Flat o Scope se anota en el nombre (F-133, S-266). No lo haga en tráilers.", "A 1.33 or 2.66 picture padded inside Flat or Scope is marked in the name (F-133, S-266). Never on trailers."} /* ISDCF · Digital Cinema Naming Convention */}},
        {ICON_VOLUME, "Sonido", "Sound",
         {{"Orden de canales: L, R, C, LFE, Ls, Rs, HI, VI-N; lengua de signos en el 15. Use siempre un número par.", "Channel order: L, R, C, LFE, Ls, Rs, HI, VI-N; sign language on 15. Always use an even number."} /* ISDCF Doc 4 */,
          {"En 7.1 (7.1 DS): L, R, C, LFE, Lss, Rss en los canales 1 a 6, HI y VI-N en el 7 y el 8, y los traseros Lrs y Rrs en el 11 y el 12.", "In 7.1 (7.1 DS): L, R, C, LFE, Lss, Rss on channels 1 to 6, HI and VI-N on 7 and 8, and the rear surrounds Lrs and Rrs on 11 and 12."} /* ISDCF Doc 4 */,
          {"El MXF de sonido lleva 8 o 16 canales. WinDCP usa 8 para 5.1 y 16 para 7.1.", "The sound MXF carries 8 or 16 channels. WinDCP writes 8 for 5.1 and 16 for 7.1."} /* ISDCF Doc 4 */,
          {"Con menos de 6 canales algunos proyectores dan problemas; algunas distribuidoras exigen 8 o 16.", "Fewer than 6 channels troubles some projectors; some distributors expect 8 or 16."} /* DCP-o-matic */,
          {"El DCP usa PCM de 24 bits a 48 o 96 kHz.", "DCP sound is 24-bit PCM at 48 or 96 kHz."} /* easyDCP Creator */,
          {"Si algún canal supera -3 dB de pico, el nivel está muy alto: baje la ganancia.", "If a channel peaks above -3 dB the level is very high: reduce the gain."} /* DCP-o-matic */}},
        {ICON_FONT, "Subtítulos en pantalla", "Subtitles",
         {{"Ponga el primero al menos 4 s después del inicio.", "Put the first one at least 4 s after the start."} /* DCP-o-matic · SMPTE RDD 52 (Bv2.1) */,
          {"Cada uno de 15 fotogramas o más, y con 2 o más de separación.", "Each at least 15 frames long, with a gap of 2 frames or more."} /* DCP-o-matic · Bv2.1 */,
          {"Hasta 3 líneas, de 52 caracteres como recomendación y 79 como máximo.", "Up to 3 lines, preferably of 52 characters and never more than 79."} /* DCP-o-matic · Bv2.1 */,
          {"La fuente no debe pasar de 640 KB en Interop ni de 10 MB en SMPTE.", "The font should not exceed 640 KB in Interop or 10 MB in SMPTE."} /* easyDCP Creator */,
          {"Deje el texto dentro del área segura de títulos.", "Keep text inside the title-safe area."} /* easyDCP Creator */}},
        {ICON_FONT, "Subtítulos cerrados", "Closed captions",
         {{"Hasta 3 líneas de 30 caracteres (32 es el límite de la norma).", "Up to 3 lines of 30 characters (the standard allows 32)."} /* ISDCF Doc 9 · Bv2.1 */,
          {"Uno cada vez, sin solaparse, y de al menos medio segundo.", "One at a time, without overlaps, at least half a second each."} /* ISDCF Doc 9 */,
          {"Los aparatos ignoran fundidos, fuente y cursiva, y solo aseguran los caracteres latinos (ISO 8859-1) y ♪.", "The devices ignore fades, fonts and italics, and only guarantee Latin characters (ISO 8859-1) and ♪."} /* ISDCF Doc 9 */,
          {"Lo marcado como subtítulo cerrado debe incluir las descripciones de sonido, aunque sirva de traducción.", "Text marked as closed caption should include sound descriptions, even when used as a translation."} /* ISDCF Doc 10 */}},
        {ICON_EDIT, "Paquete y nombre", "Package and name",
         {{"Haga SMPTE salvo que tenga una razón concreta para usar Interop.", "Make SMPTE unless you have a specific reason to use Interop."} /* easyDCP Creator · DCP-o-matic */,
          {"Siga la convención de nombres y numere la versión (FTR-1, FTR-2): algunos servidores cortan los títulos largos.", "Follow the naming convention and number the version (FTR-1, FTR-2): some servers cut long titles."} /* ISDCF · easyDCP Creator */,
          {"Indique el idioma del sonido.", "Set the language of the sound."} /* DCP-o-matic */,
          {"Un largometraje SMPTE debe marcar FFEC (inicio de créditos) y FFMC (créditos en movimiento) (si la sala exige cumplir SMPTE Bv2.1).", "A SMPTE feature should carry the FFEC (end credits) and FFMC (moving credits) markers (if the cinema requires SMPTE Bv2.1)."} /* DCP-o-matic · Bv2.1 */,
          {"Parta los largometrajes en rollos de 12 a 20 minutos en vez de uno muy largo.", "Split features into reels of 12 to 20 minutes rather than one long reel."} /* ISDCF · actas de reuniones */,
          {"En el nombre ningún campo queda vacío: lo que no aplique se escribe NULL.", "No field of the name is left out: what does not apply is written NULL."} /* ISDCF · Digital Cinema Naming Convention */,
          {"Un DCP por carpeta.", "One DCP per folder."} /* easyDCP Creator */}},
        {ICON_SAVE, "Disco y entrega", "Disk and delivery",
         {{"Cree el DCP en un disco rápido (SSD) con espacio libre de sobra para el paquete, los archivos temporales y las copias de seguridad: a 250 Mbit/s son casi 2 GB por minuto.", "Make the DCP on a fast disk (SSD) with plenty of free space for the package, temporary files and backups: at 250 Mbit/s it is nearly 2 GB a minute."} /* asked for by the author; size is arithmetic */,
          {"Disco con tabla MBR y una sola partición Linux (0x83), en EXT2 o EXT3 con inodos de 128 bytes; hasta 2 TB.", "MBR partition table with a single Linux partition (0x83), EXT2 or EXT3 with 128-byte inodes; 2 TB at most."} /* ISDCF Doc 3 */,
          {"Archivos y carpetas legibles por cualquier usuario.", "Files and folders readable by any user."} /* ISDCF Doc 3 */,
          {"No conecte el disco del DCP a un ordenador corriente y etiquételo avisando: algunos sistemas lo estropean.", "Do not plug the DCP drive into an ordinary computer, and label it: some systems damage it."} /* ISDCF Doc 3 */,
          {"Cuente con que la sala tiene USB 2.0 tipo A.", "Assume the cinema offers a USB 2.0 type A socket."} /* ISDCF Doc 3 */,
          {"No renombre ni abra y guarde los archivos: un carácter cambiado invalida las firmas.", "Do not rename, or open and save, any file: one changed character breaks the signatures."} /* easyDCP Creator */,
          {"Para enviarlo por FTP o correo, comprímalo en ZIP; el destinatario debe descomprimirlo sin cambios.", "To send it by FTP or e-mail, zip it; it must be unpacked unchanged."} /* easyDCP Creator */,
          {"Se aconseja cifrar al moverlo; cada sala necesitará entonces su KDM. En Interop los subtítulos no se cifran.", "Encryption is advised when moving a DCP; each cinema then needs its KDM. Interop subtitles cannot be encrypted."} /* ISDCF Doc 14 */,
          {"Un certificado de firma caducado ha hecho fallar DCP SMPTE cifrados en algunos servidores: vigile su fecha.", "An expired signing certificate has made encrypted SMPTE DCPs fail on some servers: watch its date."} /* ISDCF · certificate expiry FAQ */}},
        {ICON_CHECK, "Antes de entregar", "Before delivering",
         {{"Valide el DCP y revise los avisos.", "Validate the DCP and read the findings."} /* easyDCP Creator */,
          {"No reparta el archivo de claves (digest) ni nada que contenga las claves AES.", "Never hand out the key digest or anything holding the AES keys."} /* easyDCP Creator */}},
    };
    const float s = fl::Scale();
    fl::Section(tr("Para este proyecto (no es obligatorio)", "For this project (not mandatory)"));
    fl::BeginCard("tipsnow");
    const std::vector<std::string> hints = OpenHints();
    const bool hidden = hints.size() < ProjectHints().size();
    if (hints.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", hidden ? tr("Ha descartado las sugerencias de este proyecto.", "You have dismissed the suggestions for this project.")
                                                 : S.input[0] ? tr("Nada que señalar con los ajustes actuales.", "Nothing to point out with the current settings.")
                                                           : tr("Elija un archivo de entrada para ver consejos sobre él.", "Choose an input file to see advice about it."));
        ImGui::PopTextWrapPos();
    }
    for (const std::string& h : hints) {
        const bool limit = g_limitHints.count(h) != 0;
        DrawTipLine(limit ? ICON_WARNING : "\xEE\xA0\xAF", limit ? fl::T.warning : fl::T.success, h.c_str());
    }
    DrawHintButtons(hints, hidden);
    fl::EndCard();
    ImGui::BeginDisabled(!S.input[0]);   // nothing to go through before there is something loaded
    if (fl::AccentButton((std::string(ICON_CHECK) + "  " + tr("Asistente paso a paso", "Step-by-step assistant") + "##wizopen").c_str(), ImVec2(300 * s, 0))) OpenWizard();
    ImGui::EndDisabled();
    DrawDeliveryCard();
    bool ffec = false, ffmc = false;
    for (const State::MarkerUi& m : S.markers) { ffec |= m.kind == 4; ffmc |= m.kind == 6; }
    const bool marked = ffec && ffmc;
    int g = 0;
    for (const TipGroup& group : groups) {
        ImGui::Dummy(ImVec2(0, 4 * s));
        fl::Section(tr(group.es, group.en));
        fl::BeginCard(("tips" + std::to_string(g++)).c_str());
        for (const Tip& it : group.items)
            if (!(marked && std::strstr(it.en, "FFEC"))) DrawTipLine(group.icon, fl::T.accent, tr(it.es, it.en));   // nothing left to recommend once both are there
        fl::EndCard();
    }
}

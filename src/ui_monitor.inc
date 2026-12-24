// The global monitor: the panel fixed at the right of every page. Included by ui.cpp inside its namespace (it uses the
// shared State). Two modes: "Programme" renders the source with the current settings, directly (no DCP is written), and
// "DCP" is the player. While a conversion runs it shows the frames entering the DCP.

bool OutputDeviceRow();   // the sound output chooser, in both monitor modes

// What the player draws over the picture: the chosen closed caption track, else the subtitles when ticked.
const std::vector<SubCue>* ShownCues(const DcpPlayer& P) {
    if (S.playerCc > 0 && S.playerCc <= (int)P.Captions().size()) return &P.Captions()[(size_t)S.playerCc - 1].cues;
    return S.playerSubs && P.Info().hasSubtitles ? &P.Subtitles() : nullptr;
}

// Continues the line when a control of width `w` still fits, otherwise starts a new one.
void SameLineIfFits(float w, float gap) {
    ImGui::SameLine(0, gap);
    if (ImGui::GetContentRegionAvail().x < w) ImGui::NewLine();
}

// The FFmpeg filter chain of the programme, from the toggles of the Picture tab.
std::string VideoFilterChain() {
    std::string f;
    auto add = [&](const char* x) { if (!f.empty()) f += ","; f += x; };
    if (S.fDeint) add("yadif=mode=0");
    if (S.fDenoise) add("atadenoise");
    if (S.fSharpen) add("unsharp=luma_msize_x=5:luma_msize_y=5:luma_amount=0.8");
    if (S.fHflip) add("hflip");
    if (S.fVflip) add("vflip");
    if (S.fCustom[0]) add(S.fCustom);
    return f;
}

// ---- which clip of the programme the monitor looks at (0 = the input, k = S.clips[k - 1]) ----
std::string MonitorPath() {
    if (S.monClip > 0 && S.monClip <= (int)S.clips.size()) return S.clips[(size_t)S.monClip - 1].path;
    return S.input;
}

// Seconds of black before and after the clip the monitor shows.
void MonitorBlack(double& before, double& after) {
    const ClipTiming& t = S.monClip > 0 && S.monClip <= (int)S.clips.size() ? S.clips[(size_t)S.monClip - 1].timing : S.mainTiming;
    before = std::max(0.0, t.blackBefore);
    after = std::max(0.0, t.blackAfter);
}

void MonitorRange(double& a, double& b) {
    double in = S.trimIn, out = S.trimOut;
    if (S.monClip > 0 && S.monClip <= (int)S.clips.size()) {
        in = S.clips[(size_t)S.monClip - 1].start;
        out = S.clips[(size_t)S.monClip - 1].end;
    }
    double dur = (S.monClip > 0 && S.monClip <= (int)S.clips.size()) ? S.clips[(size_t)S.monClip - 1].info.duration : S.info.duration;
    if (dur <= 0) dur = S.live.Duration();
    a = std::max(0.0, in);
    b = out > 0 ? out : (dur > 0 ? dur : a + 5.0);   // a still image has no length of its own
    if (dur > 0) b = std::min(b, dur);
    if (b < a) b = a;
}

namespace tl { bool ClipSpan(int clip, double& at, double& total, double& content); }

// Brightness at source time t, as the conversion works it out: the fades of the programme times those of the clip.
float MonitorFade(double t) {
    double a, b;
    MonitorRange(a, b);
    double at = 0.0, total = 0.0, content = 0.0;
    if (!tl::ClipSpan(S.monClip, at, total, content)) return 1.0f;
    const ClipTiming& own = S.monClip > 0 && S.monClip <= (int)S.clips.size() ? S.clips[(size_t)S.monClip - 1].timing : S.mainTiming;
    if (own.noPicture) return 0.0f;
    const double in = t - a, pos = at + in;
    double f = 1.0, g = 1.0;
    if (S.fadeIn > 0) f = std::min(f, pos / S.fadeIn);
    if (S.fadeOut > 0) f = std::min(f, (total - pos) / S.fadeOut);
    if (own.fadeIn > 0) g = std::min(g, in / own.fadeIn);
    if (own.fadeOut > 0) g = std::min(g, (content - in) / own.fadeOut);
    return (float)(std::clamp(f, 0.0, 1.0) * std::clamp(g, 0.0, 1.0));
}

// The settings of the picture, read straight from the form (cheap: called every frame). Returns a text that changes when
// anything that affects the picture changes.
std::string BuildLive(LiveSettings& ls) {
    const bool extra = S.monClip > 0 && S.monClip <= (int)S.clips.size();
    const ClipLook& look = extra ? S.clips[(size_t)S.monClip - 1].look : S.mainLook;
    const char* lookFilter = extra ? S.clips[(size_t)S.monClip - 1].lookFilter : S.mainFilter;
    ls.input = MonitorPath();
    ls.filter = look.use && lookFilter[0] ? std::string(lookFilter) : VideoFilterChain();
    PictureOptions& p = ls.pic;
    p.scaleMode = S.scaleMode;
    p.zoomPct = S.zoom;
    p.offsetXPct = S.offX;
    p.offsetYPct = S.offY;
    p.ratio = S.ratio;
    p.inGamma = S.inGamma;
    p.gamut = S.gamut;
    std::memcpy(p.primaries, S.primaries, sizeof(p.primaries));
    p.brightness = look.use ? look.brightness : S.bright;
    p.contrast = look.use ? look.contrast : S.contrast;
    p.saturation = look.use ? look.saturation : S.satur;
    p.gamma = look.use ? look.gamma : S.gammaAdj;
    if (S.monLutPath != S.lut) {   // the .cube file is read once, when it changes
        S.monLutPath = S.lut;
        S.monLut.clear();
        S.monLutSize = 0;
        std::string e;
        if (S.lut[0] && !LoadCubeLut(Utf8ToWide(S.lut), S.monLut, S.monLutSize, e)) { S.monLut.clear(); S.monLutSize = 0; }
    }
    ls.is4k = S.resolution == 1;
    ls.container = S.container;
    for (int i = 0; i < 4; ++i) ls.crop[i] = look.use ? look.crop[i] : S.crop[i];
    ls.rangeMode = S.rangeMode;
    ls.colourMode = S.colourMode;

    char b[400];
    std::snprintf(b, sizeof(b), "%d|%g|%g|%g|%g|%d|%d|%g|%g|%g|%g|", p.scaleMode, p.zoomPct, p.offsetXPct, p.offsetYPct, p.ratio, p.inGamma, p.gamut,
                  p.brightness, p.contrast, p.saturation, p.gamma);
    std::string picKey = std::string(b) + S.lut;
    for (float v : p.primaries) picKey += "|" + std::to_string(v);
    if (picKey != S.monPicKey) {
        S.monPicKey = picKey;
        ++S.monPicSerial;
    }
    ls.picSerial = S.monPicSerial;
    std::snprintf(b, sizeof(b), "|%d|%d|%d,%d,%d,%d|%d|%d|", ls.is4k ? 1 : 0, ls.container, ls.crop[0], ls.crop[1], ls.crop[2], ls.crop[3], ls.rangeMode, ls.colourMode);
    return ls.input + "|" + ls.filter + b + picKey;
}

// A clip that reads a subtitle track other than the project's.
bool OwnSubtitles(int clip) {
    double shift = 0.0;
    const std::string source = ClipSource(clip, false, shift);
    return !source.empty() && source != MainSource(false);
}

// Text subtitles of what the monitor shows, read in the background (a track of a long film takes a while to demux).
void UpdateMonitorCues() {
    std::string file, video;
    int stream = -1;
    if (S.monClip == 0) {
        if (S.subMode == 1) file = S.subtitle;
        else if (S.subMode == 2 && S.subTrack >= 0 && S.subTrack < (int)S.info.subtitles.size()) { video = S.input; stream = S.info.subtitles[(size_t)S.subTrack].index; }
    } else if (S.monClip <= (int)S.clips.size()) {
        double shift = 0.0;
        const std::string source = ClipSource(S.monClip, false, shift);
        if (!SplitStreamSource(source, video, stream)) file = source;
    }
    if (S.freeTracks && S.subMode == 1 && !OwnSubtitles(S.monClip)) file = S.subtitle;   // the pieces say where it shows, whatever clip is up
    // picture subtitles are drawn into the picture, so only when they are burned in
    bool pictures = !file.empty() && IsBitmapSubtitleFile(file);
    if (file.empty() && stream >= 0) {
        const bool other = video != S.input && S.monClip > 0 && S.monClip <= (int)S.clips.size();
        for (const StreamInfo& i : other ? S.clips[(size_t)S.monClip - 1].info.subtitles : S.info.subtitles) pictures |= i.index == stream && i.bitmap;
    }
    if (pictures && !file.empty() && S.monClip == 0) stream = S.idxTrack;
    const std::string language = S.burnedLang[0] ? std::string(S.burnedLang) : BuildJob().subStyle.language;
    const std::string key = file + "|" + video + "|" + std::to_string(stream) + (pictures ? "|" + language + (S.burn ? "|burn" : "") : std::string());
    if (S.monCueJob.valid() && S.monCueJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) { auto read = S.monCueJob.get(); S.monSrt = std::move(read.first); S.monBitmaps = std::move(read.second); }
    if (key == S.monCueKey || S.monCueJob.valid()) return;
    S.monCueKey = key;
    S.monSrt.clear();
    S.monBitmaps.reset();
    if ((file.empty() && stream < 0) || (pictures && !S.burn)) return;
    S.monCueJob = std::async(std::launch::async, [file, video, stream, pictures, language]() {
        std::vector<SrtCue> v;
        std::string e;
        if (pictures) {
            auto bitmaps = std::make_shared<std::vector<BitmapCue>>();
            if (!LoadBitmapSubtitles(file.empty() ? video : file, stream, *bitmaps, e, language)) bitmaps.reset();
            return std::make_pair(v, std::shared_ptr<const std::vector<BitmapCue>>(bitmaps));
        }
        if (!file.empty()) ParseSubtitleFile(Utf8ToWide(file), v, e);
        else ExtractSubtitleStream(video, stream, v, e);
        std::sort(v.begin(), v.end(), [](const SrtCue& x, const SrtCue& y) { return x.start < y.start; });
        return std::make_pair(v, std::shared_ptr<const std::vector<BitmapCue>>());
    });
}

namespace tl { bool SubtitleShift(double sourceTime, double& shift); }

// The cues on screen at source time t, styled with the settings of the Subtitles tab. Times in milliseconds.
std::vector<SubCue> MonitorCuesAt(double t) {
    std::vector<SubCue> out;
    const SubtitleStyle st = BuildJob().subStyle;
    double shift = 0.0;
    ClipSource(S.monClip, false, shift);
    if (S.freeTracks && !OwnSubtitles(S.monClip) && !tl::SubtitleShift(t, shift)) return out;   // no piece of the subtitle track here
    for (const SrtCue& c : S.monSrt) {
        const double a = c.start + shift, b = c.end + shift;
        if (t < a || t >= b) continue;
        const std::vector<std::vector<TextRun>> lines = CueLines(c.text);
        SubCue q;
        q.in = (int64_t)(a * 1000.0);
        q.out = (int64_t)(b * 1000.0) + 1;
        q.fadeIn = (int64_t)(st.fadeIn * 1000.0);
        q.fadeOut = (int64_t)(st.fadeOut * 1000.0);
        const int n = (int)lines.size();
        for (int i = 0; i < n; ++i) {
            SubLine l;
            for (const TextRun& r : lines[(size_t)i]) l.text += r.text;
            l.valign = st.valign;
            l.halign = st.halign;
            l.hpos = st.hPosition;
            l.vpos = SubtitleLinePos(st, i, n);
            l.size = st.size;
            l.rgb = st.rgb;
            l.effect = st.effect;
            l.effectRgb = st.effectRgb;
            q.lines.push_back(l);
        }
        out.push_back(q);
    }
    return out;
}

void DrawGuides(ImDrawList* dl, ImVec2 p0, ImVec2 p1) {
    const float w = p1.x - p0.x, h = p1.y - p0.y;
    dl->AddRect(ImVec2(p0.x + w * 0.05f, p0.y + h * 0.05f), ImVec2(p1.x - w * 0.05f, p1.y - h * 0.05f), IM_COL32(255, 200, 0, 200));
    dl->AddRect(ImVec2(p0.x + w * 0.1f, p0.y + h * 0.1f), ImVec2(p1.x - w * 0.1f, p1.y - h * 0.1f), IM_COL32(0, 200, 255, 160));   // title safe (yellow: action safe)
    for (const float a : {1.85f, 2.39f}) {   // where a Flat or Scope picture ends inside this container
        const float aw = std::min(w, h * a), ah = std::min(h, w / a);
        if (std::fabs(aw - w) < 2.0f && std::fabs(ah - h) < 2.0f) continue;
        const ImVec2 q((p0.x + p1.x - aw) * 0.5f, (p0.y + p1.y - ah) * 0.5f);
        dl->AddRect(q, ImVec2(q.x + aw, q.y + ah), IM_COL32(255, 80, 160, 170));
        dl->AddText(ImVec2(q.x + 4, q.y + 2), IM_COL32(255, 80, 160, 200), a < 2.0f ? "Flat" : "Scope");
    }
    dl->AddLine(ImVec2((p0.x + p1.x) * 0.5f, p0.y), ImVec2((p0.x + p1.x) * 0.5f, p1.y), IM_COL32(255, 255, 255, 60));
}

// A black box of the given aspect as wide as the panel, with the picture in it. Returns its corners.
int g_fullMonitor = 0;         // monitor of the full screen window (0 = the other one)
bool g_playerStage = false;   // WinDCP Player is drawing its picture, which gets the whole height
float g_monFixed = 0.0f;      // height of the controls that do not scroll, as last drawn

void MonitorScreen(void* tex, float aspect, ImVec2& p0, ImVec2& p1) {
    const float s = fl::Scale();
    float w = ImGui::GetContentRegionAvail().x, h = w / std::max(0.5f, aspect);
    // leave room under the picture for the transport controls
    const float under = ImGui::GetWindowHeight() - ImGui::GetCursorPosY();
    const float maxH = std::max(110.0f * s, g_playerStage ? under - 120.0f * s : std::min(ImGui::GetWindowHeight() * 0.6f, under - (g_monFixed > 0 ? g_monFixed : 210.0f * s) - 70.0f * s));
    if (h > maxH) { h = maxH; w = h * aspect; }
    if (g_playerStage && under > h + 120.0f * s) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (under - h - 120.0f * s) * 0.5f);   // centred
    const float left = std::max(0.0f, (ImGui::GetContentRegionAvail().x - w) * 0.5f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left);
    p0 = ImGui::GetCursorScreenPos();
    p1 = ImVec2(p0.x + w, p0.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 255));
    if (tex) dl->AddImage((ImTextureID)(uintptr_t)tex, p0, p1);
    ImGui::Dummy(ImVec2(w, h));
}

void MonitorUpload(void*& tex, int& tw, int& th, const uint8_t* rgba, int w, int h) {
    if (!tex || w != tw || h != th) {
        PreviewRelease(tex);
        tex = PlayerTextureCreate(w, h);
        tw = w;
        th = h;
    }
    if (tex) PlayerTextureUpdate(tex, rgba, w, h);
}

// Video scope of the picture last shown.
void DrawMonitorScope() {
    static const char* scopesEs[] = {"Sin osciloscopio", "Forma de onda", "Parade RGB", "Vectorscopio"};
    static const char* scopesEn[] = {"No scope", "Waveform", "RGB parade", "Vectorscope"};
    const float s = fl::Scale();
    ImGui::SetNextItemWidth(180 * s);
    const bool changed = fl::Combo("##pscope", &S.playerScope, CurrentLang() == Lang::Es ? scopesEs : scopesEn, 4);
    if (changed) { S.playerRequested = -1; S.monSig.clear(); }   // ask for the picture again so the scope has one
    if (!S.playerScope || S.lastW <= 0) return;
    ScopeImage img;
    MakeScope(S.playerScope == 1 ? ScopeKind::Waveform : S.playerScope == 2 ? ScopeKind::Parade : ScopeKind::Vectorscope, S.lastRgba.data(), S.lastW, S.lastH, img);
    MonitorUpload(S.scopeTex, S.scopeTexW, S.scopeTexH, img.rgba.data(), img.w, img.h);
    const float w = std::min(ImGui::GetContentRegionAvail().x, (float)img.w * s);
    ImGui::Image((ImTextureID)(uintptr_t)S.scopeTex, ImVec2(w, w * (float)img.h / (float)img.w));
}

// ---------------------------------------------------------------------------------------------------
// Programme: the source with the current settings
// ---------------------------------------------------------------------------------------------------
void FollowDcp(const char* folder);
void PathField(const char* id, char* buf, size_t n, float w, const std::function<bool(std::string&)>& browse);
bool BrowseAnyFile(std::string& p);

// The programme picture kept for the full screen window.
std::vector<uint8_t> g_monRgba;
int g_monRgbaW = 0, g_monRgbaH = 0;
uint64_t g_monRgbaSerial = 0;
bool g_monFullFresh = false;

// The usual "expand" button: opens the full screen window on the chosen monitor (`choice` 0 = the other one), or closes it.
bool FullScreenButton(int choice = 0) {
    const float s = fl::Scale();
    const bool open = fullscreen::IsOpen();
    bool opened = false;
    const bool locked = MonitorLocked();   // the one control left to use then
    if (locked) {
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, false);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha / std::max(0.05f, ImGui::GetStyle().DisabledAlpha));
    }
    if (fl::SubtleButton(open ? "\xEE\x9C\xBF##monfull" : "\xEE\x9D\x80##monfull", ImVec2(44 * s, 0))) {
        if (open) fullscreen::Close();
        else {
            const std::vector<fullscreen::Monitor> mons = fullscreen::Monitors();
            if (choice <= 0 || choice > (int)mons.size()) choice = 1 + fullscreen::OtherMonitor(mons, ImGui::GetMainViewport()->PlatformHandleRaw);
            opened = choice <= (int)mons.size() && fullscreen::Open(mons[(size_t)choice - 1]);
        }
    }
    const bool over = ImGui::IsItemHovered();
    if (locked) {
        ImGui::PopStyleVar();
        ImGui::PopItemFlag();
    }
    if (over) ImGui::SetTooltip("%s", open ? tr("Salir de pantalla completa", "Leave full screen") : tr("Pantalla completa (Esc o doble clic para salir)", "Full screen (Esc or double click to leave)"));
    return opened;
}

// The listening volume, at the right end of the line of the transport buttons.
bool VolumeControl(const char* id, float* v) {
    const float s = fl::Scale(), icon = ImGui::CalcTextSize(ICON_VOLUME).x + 8 * s;
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < icon + 80 * s) ImGui::NewLine();
    const float avail = ImGui::GetContentRegionAvail().x, w = std::min(190.0f * s, avail - icon);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, avail - w - icon));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(ICON_VOLUME);
    ImGui::SameLine(0, 8 * s);
    return fl::SeekBar(id, v, 0.0f, 1.0f, w);
}

// Meters under the transport, with the warning of what clipped.
void MonitorMeters(bool seven, const char* id) {
    const float s = fl::Scale();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    DrawMeterBank(ImGui::GetWindowDrawList(), p, ImVec2(std::min(380.0f * s, ImGui::GetContentRegionAvail().x), 92.0f * s), seven, id);
    const std::string warn = ClippedText(seven);
    if (!warn.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.danger, "%s", warn.c_str());
        ImGui::PopTextWrapPos();
    }
}

// What is left of the panel: the only part that scrolls.
void BeginMonitorOptions() {
    ImGui::BeginChild("monctl", ImVec2(0, std::max(80.0f * fl::Scale(), ImGui::GetContentRegionAvail().y)), false);
}

// Wide enough for the hint of the "go to" field.
float GotoW() { return std::max(150 * fl::Scale(), ImGui::CalcTextSize(tr("ir a HH:MM:SS:FF", "go to HH:MM:SS:FF")).x + 26 * fl::Scale()); }

void DrawMonitorProgramme() {
    const float s = fl::Scale();
    const std::string path = MonitorPath();
    if (S.monClip > (int)S.clips.size()) S.monClip = 0;
    if (!S.clips.empty()) {
        std::vector<std::string> names;
        names.push_back(std::string(tr("Archivo principal", "Main file")));
        for (size_t i = 0; i < S.clips.size(); ++i) names.push_back(tr("Clip ", "Clip ") + std::to_string(i + 2) + ": " + S.clips[i].path.substr(S.clips[i].path.find_last_of("\\/") + 1));
        StringCombo("##monclip", &S.monClip, names, ImGui::GetContentRegionAvail().x);
    }
    if (path.empty()) {
        ImVec2 p0, p1;
        MonitorScreen(nullptr, 16.0f / 9.0f, p0, p1);
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Arrastre un vídeo a la ventana, o elíjalo en Proyecto › Origen, para verlo aquí con todos los ajustes.", "Drag a video onto the window, or choose it in Project › Source, to see it here with every setting."));
        ImGui::PopTextWrapPos();
        return;
    }
    if (IsDcpFolder(Utf8ToWide(path))) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Este clip es un DCP: se copia sin recodificar (salvo negro y fundidos). Se le aplican el volumen y los silencios, no los ajustes de imagen.", "This clip is a DCP: copied without re-encoding (except black and fades). Volume and mutes apply to it, picture settings do not."));
        ImGui::PopTextWrapPos();
        if (fl::SubtleButton((std::string(tr("Verlo en el monitor DCP", "Show it in the DCP monitor")) + "##mondcp").c_str(), ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
            S.followed.clear();
            FollowDcp(path.c_str());
        }
        return;
    }
    if (path != S.monPath) {
        S.monPath = path;
        S.monPlaying = false;
        S.monSig.clear();
        double a, b;
        MonitorRange(a, b);
        double before, after;
        MonitorBlack(before, after);
        S.monPos = a - before;
        S.monImgW = S.monImgH = 0;
    }
    double a, b;
    MonitorRange(a, b);
    double before, after;   // the black around the clip (a gap in the timeline): positions outside a..b show it
    MonitorBlack(before, after);
    const double fps = S.live.FrameRate() > 1.0 ? S.live.FrameRate() : (double)kFps[S.fpsIndex];
    if (S.monPlaying) {
        S.monPos = S.monFrom + std::chrono::duration<double>(std::chrono::steady_clock::now() - S.monClock).count();
        if (S.monPos >= b + after) {   // on into the next clip of the programme
            const int next = S.monClip + 1;
            if (next <= (int)S.clips.size() && !IsDcpFolder(Utf8ToWide(S.clips[(size_t)next - 1].path))) {
                S.monClip = next;
                S.monPath = MonitorPath();
                S.monImgW = S.monImgH = 0;
                MonitorRange(a, b);
                MonitorBlack(before, after);
                S.monPos = S.monFrom = a - before;
                S.monClock = std::chrono::steady_clock::now();
            } else { S.monPos = b + after; S.monPlaying = false; }
        }
    }
    const double lo = a - before, hi = b + after;
    S.monPos = std::clamp(S.monPos, lo, std::max(lo, hi - 0.5 / fps));
    const bool black = S.monPos < a - 0.25 / fps || S.monPos >= b;
    const double picturePos = std::clamp(S.monPos, a, std::max(a, b - 0.5 / fps));

    // ask for the picture when the position or a setting changed
    LiveSettings ls;
    std::string sig = BuildLive(ls);
    if (S.monSubs && S.burn && S.monBitmaps) {
        ls.bitmaps = S.monBitmaps;
        ClipSource(S.monClip, false, ls.bitmapShift);
        char drawn[64];
        std::snprintf(drawn, sizeof(drawn), "|%p|%.3f|%d", (const void*)S.monBitmaps.get(), ls.bitmapShift, S.monBitmaps ? 1 : 0);
        sig += drawn;
    }
    ls.fade = MonitorFade(picturePos);
    char tail[96];
    const int reduce = S.monPlaying ? 1 : 0;
    std::snprintf(tail, sizeof(tail), "|%.4f|%.3f|%d", picturePos, ls.fade, reduce);
    sig += tail;
    if (sig != S.monSig) {
        S.monSig = sig;
        S.live.Request(ls, picturePos, reduce);
    }
    PreviewImage img;
    double shownT = 0.0;
    if (S.live.Take(img, shownT)) {
        MonitorUpload(S.monTex, S.monTexW, S.monTexH, img.rgba.data(), img.w, img.h);
        S.monImgW = img.w;
        S.monImgH = img.h;
        if (S.playerScope) { S.lastW = img.w; S.lastH = img.h; S.lastRgba = img.rgba; }
        g_monRgba = std::move(img.rgba);
        g_monRgbaW = img.w; g_monRgbaH = img.h;
        ++g_monRgbaSerial;
    }
    UpdateMonitorCues();

    int cw = 0, ch = 0;
    ContainerCanvas(S.resolution == 1, S.container, cw, ch);
    ImVec2 p0, p1;
    MonitorScreen(S.monImgW && !black ? S.monTex : nullptr, (float)cw / (float)std::max(1, ch), p0, p1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const std::vector<SubCue> cues = S.monSubs && (!black || S.freeTracks) ? MonitorCuesAt(S.monPos) : std::vector<SubCue>();
    static SubPicture monitorSubs;
    if (!cues.empty()) DrawFontCues(monitorSubs, dl, p0, p1, (int64_t)(S.monPos * 1000.0), cues);
    if (fullscreen::IsOpen()) {   // repaint only when the picture or the subtitles change
        static uint64_t shownSerial = 0;
        static size_t shownCues = 0;
        static bool shownBlack = false;
        static int64_t shownIn = -1;
        const int64_t in = cues.empty() ? -1 : cues.front().in;
        if (shownSerial != g_monRgbaSerial || shownCues != cues.size() || shownIn != in || shownBlack != black || g_monFullFresh) {
            static const std::vector<uint8_t> none(4 * 4 * 4, 0);
            fullscreen::Show(black ? none : g_monRgba, black ? 4 : g_monRgbaW, black ? 4 : g_monRgbaH, &cues, (int64_t)(S.monPos * 1000.0));
            shownSerial = g_monRgbaSerial; shownCues = cues.size(); shownIn = in; shownBlack = black; g_monFullFresh = false;
        }
    }
    if (fullscreen::TakePlayPause()) { S.monPlaying = !S.monPlaying; S.monFrom = S.monPos; S.monClock = std::chrono::steady_clock::now(); }
    if (S.monGuides) DrawGuides(dl, p0, p1);
    const std::string err = S.live.Error();
    if (!err.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.danger, "%s", err.c_str());
        ImGui::PopTextWrapPos();
    }

    auto seek = [&](double t) {
        S.monPos = std::clamp(t, lo, hi);
        S.monFrom = S.monPos;
        S.monClock = std::chrono::steady_clock::now();
    };
    if (fullscreen::IsOpen()) {
        const int ifr = std::max(1, (int)std::lround(fps));
        fullscreen::Transport(hi > lo ? (S.monPos - lo) / (hi - lo) : 0.0, S.monPlaying,
                              Timecode((int64_t)std::llround((S.monPos + before) * fps), ifr) + " / " + Timecode((int64_t)std::llround((hi + before) * fps), ifr), S.monVolume);
        const float vol = fullscreen::TakeVolume();
        if (vol >= 0) S.monVolume = vol;
        if (const int step = fullscreen::TakeStep()) { S.monPlaying = false; seek(S.monPos + step / fps); }
        const double to = fullscreen::TakeSeek();
        if (to >= 0) seek(lo + to * (hi - lo));
    }
    const float fixedFrom = ImGui::GetCursorPosY();   // position, transport, volume and meters never scroll
    if (!MonitorLocked() && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::GetIO().WantTextInput) {
        const double step = ImGui::GetIO().KeyShift ? 1.0 : 1.0 / fps;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) seek(S.monPos - step);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) seek(S.monPos + step);
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) seek(lo);
    }
    float pos = (float)S.monPos;
    if (fl::SeekBar("##monpos", &pos, (float)lo, (float)std::max(lo + 0.04, hi))) seek(pos);
    if (fl::SubtleButton((std::string(ICON_REFRESH) + "##monstart").c_str(), ImVec2(44 * s, 0))) seek(lo);
    ImGui::SameLine();
    if (fl::SubtleButton("-1##monback", ImVec2(44 * s, 0))) seek(S.monPos - 1.0 / fps);
    ImGui::SameLine();
    if (fl::AccentButton((std::string(S.monPlaying ? ICON_PAUSE : ICON_PLAY) + "##monplay").c_str(), ImVec2(56 * s, 0))) {
        if (!S.monPlaying && S.monPos >= hi - 1.0 / fps) S.monPos = lo;
        S.monPlaying = !S.monPlaying;
        seek(S.monPos);
    }
    ImGui::SameLine();
    if (fl::SubtleButton("+1##monfwd", ImVec2(44 * s, 0))) seek(S.monPos + 1.0 / fps);
    SameLineIfFits(44 * s, ImGui::GetStyle().ItemSpacing.x);
    if (FullScreenButton()) g_monFullFresh = true;
    VolumeControl("##monvol", &S.monVolume);
    const int ifps = std::max(1, (int)std::lround(fps));
    ImGui::TextColored(fl::T.text, "%s / %s", Timecode((int64_t)std::llround((S.monPos + before) * fps), ifps).c_str(), Timecode((int64_t)std::llround((hi + before) * fps), ifps).c_str());
    SameLineIfFits(GotoW(), 14 * s);
    ImGui::SetNextItemWidth(std::min(GotoW(), ImGui::GetContentRegionAvail().x));
    if (ImGui::InputTextWithHint("##mongoto", tr("ir a HH:MM:SS:FF", "go to HH:MM:SS:FF"), S.monGoto, sizeof(S.monGoto), ImGuiInputTextFlags_EnterReturnsTrue)) {
        int64_t fr = 0;
        if (ParseTimecode(S.monGoto, ifps, fr)) { seek((double)fr / fps - before); S.monGoto[0] = 0; }
    }
    MonitorMeters(S.soundLayout == 1, "##monmeters");
    g_monFixed = ImGui::GetCursorPosY() - fixedFrom;
    BeginMonitorOptions();
    fl::Check(tr("Subtítulos", "Subtitles"), &S.monSubs);
    ImGui::SameLine(0, 14 * s);
    fl::Check(tr("Guías", "Guides"), &S.monGuides);
    SameLineIfFits(180 * s, 14 * s);
    DrawMonitorScope();
    OutputDeviceRow();
    ImGui::PushFont(fl::fontSmall);
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textFaint, "%s  ·  %s", (std::string(S.resolution == 1 ? "4K" : "2K") + " " + std::to_string(cw) + "x" + std::to_string(ch)).c_str(),
                       tr("Imagen y sonido en directo. Los subtítulos usan la fuente que irá en el DCP. El recorte automático solo se calcula al convertir.",
                          "Live picture and sound. Subtitles use the font that goes into the DCP. Auto crop is only measured when converting."));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------
// DCP: the player
// ---------------------------------------------------------------------------------------------------
// The DCP player in three parts: the monitor stacks them, WinDCP Player puts the picture beside the other two.
void DcpOpenSection() {
    const float s = fl::Scale();

    // the folder button and Open sit beside the field, or under it when there is no room
    const float openW = std::max(110 * s, ImGui::CalcTextSize(tr("Abrir", "Open")).x + 40 * s);
    const float pdirW = ImGui::GetContentRegionAvail().x - 44 * s - openW - 2 * ImGui::GetStyle().ItemSpacing.x - 4 * s;
    ImGui::SetNextItemWidth(pdirW >= 180 * s ? pdirW : -FLT_MIN);
    if (ImGui::InputTextWithHint("##pdir", tr("carpeta del DCP", "DCP folder"), S.playerDir, sizeof(S.playerDir), ImGuiInputTextFlags_EnterReturnsTrue)) OpenDcpByUser();
    if (pdirW >= 180 * s) ImGui::SameLine();
    if (fl::SubtleButton((std::string(ICON_FOLDER) + "##pdirb").c_str(), ImVec2(44 * s, 0))) {
        std::string p;
        if (BrowseFolder(p)) { CopyTo(S.playerDir, sizeof(S.playerDir), p); OpenDcpByUser(); }
    }
    ImGui::SameLine();
    if (fl::AccentButton((std::string(tr("Abrir", "Open")) + "##popen").c_str(), ImVec2(openW, 0))) OpenDcpByUser();
    if (ImGui::TreeNode(tr("KDM y OV", "KDM and OV"))) {
        ImGui::TextColored(fl::T.textDim, "KDM / _KEYS.txt");
        PathField("pkeys", S.playerKeys, sizeof(S.playerKeys), ImGui::GetContentRegionAvail().x, [](std::string& p) { return BrowseAnyFile(p); });
        ImGui::TextColored(fl::T.textDim, "%s", tr("Carpeta del original (OV)", "Folder of the original (OV)"));
        PathField("pov", S.playerOv, sizeof(S.playerOv), ImGui::GetContentRegionAvail().x, [](std::string& p) { return BrowseFolder(p); });
        ImGui::TreePop();
    }
    if (!S.playerErr.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.danger, "%s", S.playerErr.c_str());
        ImGui::PopTextWrapPos();
    }

}

// Picture, position and transport. False: the playlist moved on to the next DCP, draw nothing more of it this frame.
bool DcpStage(bool ownScroll = false) {
    const float s = fl::Scale();
    DcpPlayer& P = S.player;
    const PlayerInfo& in = P.Info();
    const bool playing = P.Playing();
    int64_t pos = P.Position();
    if ((g_playerStage || ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) && !ImGui::GetIO().WantTextInput) {
        const int64_t big = ImGui::GetIO().KeyShift ? in.fps : 1;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) { P.Seek(pos - big); pos = P.Position(); }
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) { P.Seek(pos + big); pos = P.Position(); }
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) { P.Seek(0); pos = 0; }
    }
    // the list moves on to the next DCP when this one has ended
    if (S.splPlaying && !playing && in.frames > 0 && pos >= in.frames - 1 && S.splCur >= 0) {
        if (S.splCur + 1 < (int)S.spl.size()) {
            ++S.splCur;
            CopyTo(S.playerDir, sizeof(S.playerDir), S.spl[(size_t)S.splCur]);
            OpenInPlayer();
            if (S.player.IsOpen()) S.player.Play();
            return false;
        }
        S.splPlaying = false;
    }
    if (P.Playing() || pos != S.playerRequested) {
        P.RequestFrame(pos);
        S.playerRequested = pos;
    }
    PlayerFrame f;
    if (P.TakeFrame(f)) {
        MonitorUpload(S.playerTex, S.playerTexW, S.playerTexH, f.rgba.data(), f.w, f.h);
        S.playerShown = f.frame;
        S.lastRgba = f.rgba; S.lastW = f.w; S.lastH = f.h;
        fullscreen::Show(f.rgba, f.w, f.h, ShownCues(P), f.frame);
    }

    ImVec2 p0, p1;
    MonitorScreen(S.playerTex, in.height > 0 ? (float)in.width / (float)in.height : 1.85f, p0, p1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (const std::vector<SubCue>* cues = ShownCues(P)) DrawCueOverlay(dl, p0, p1, pos, *cues);
    if (S.playerGuides) DrawGuides(dl, p0, p1);
    if (fullscreen::IsOpen()) {
        const int64_t last = std::max<int64_t>(1, in.frames - 1);
        fullscreen::Transport((double)pos / (double)last, playing, Timecode(pos, in.fps) + " / " + Timecode(in.frames, in.fps), S.playerVolume);
        const float vol = fullscreen::TakeVolume();
        const bool play = fullscreen::TakePlayPause();
        const int step = fullscreen::TakeStep();
        const double to = fullscreen::TakeSeek();
        if (!MonitorLocked()) {   // taken either way, so that nothing is left to happen later
            if (vol >= 0) { S.playerVolume = vol; P.SetVolume(vol); }
            if (play) { if (playing) P.Pause(); else P.Play(); }
            if (step) { P.Pause(); P.Seek(std::clamp<int64_t>(P.Position() + step, 0, last)); }
            if (to >= 0) P.Seek((int64_t)std::llround(to * (double)last));
        }
    }
    const float fixedFrom = ImGui::GetCursorPosY();
    float seekAt = (float)pos;
    if (fl::SeekBar("##pseek", &seekAt, 0.0f, (float)std::max<int64_t>(0, in.frames - 1))) {
        const int seek = (int)seekAt;
        P.Seek(seek);
        P.RequestFrame(seek);
        S.playerRequested = seek;
    }
    if (fl::SubtleButton((std::string(ICON_REFRESH) + "##prestart").c_str(), ImVec2(44 * s, 0))) P.Seek(0);
    ImGui::SameLine();
    if (fl::SubtleButton("-1##pback", ImVec2(44 * s, 0))) P.Seek(pos - 1);
    ImGui::SameLine();
    if (fl::AccentButton((std::string(playing ? ICON_PAUSE : ICON_PLAY) + "##pplay").c_str(), ImVec2(56 * s, 0))) {
        if (playing) P.Pause(); else P.Play();
    }
    ImGui::SameLine();
    if (fl::SubtleButton("+1##pfwd", ImVec2(44 * s, 0))) P.Seek(pos + 1);
    ImGui::SameLine();
    if (FullScreenButton(g_fullMonitor)) fullscreen::Show(S.lastRgba, S.lastW, S.lastH, ShownCues(P), pos);   // the picture already on screen
    if (VolumeControl("##pvol", &S.playerVolume)) P.SetVolume(S.playerVolume);
    ImGui::TextColored(fl::T.text, "%s / %s", Timecode(pos, in.fps).c_str(), Timecode(in.frames, in.fps).c_str());
    SameLineIfFits(GotoW(), 14 * s);
    ImGui::SetNextItemWidth(std::min(GotoW(), ImGui::GetContentRegionAvail().x));
    if (ImGui::InputTextWithHint("##pgoto", tr("ir a HH:MM:SS:FF", "go to HH:MM:SS:FF"), S.playerGoto, sizeof(S.playerGoto), ImGuiInputTextFlags_EnterReturnsTrue)) {
        int64_t fr = 0;
        if (ParseTimecode(S.playerGoto, in.fps, fr)) {
            fr = std::clamp<int64_t>(fr, 0, std::max<int64_t>(0, in.frames - 1));
            P.Seek(fr);
            P.RequestFrame(fr);
            S.playerRequested = fr;
            S.playerGoto[0] = 0;
            S.playerErr.clear();
        } else S.playerErr = tr("Código de tiempo no válido (HH:MM:SS:FF, SS:FF, número de fotograma o 12.5s)", "Invalid timecode (HH:MM:SS:FF, SS:FF, frame number or 12.5s)");
    }
    if (ownScroll) {
        MonitorMeters(in.soundChannels >= 12, "##dcpmeters");
        g_monFixed = ImGui::GetCursorPosY() - fixedFrom;
        BeginMonitorOptions();
    }

    return true;
}

// What reaches the speakers: asked to Windows every couple of seconds
int SpeakersNow() {
    static int speakers = 2;
    static double next = 0.0;
    static std::string device = "?";
    if (ImGui::GetTime() >= next || device != Settings().audioDevice) {
        device = Settings().audioDevice;
        next = ImGui::GetTime() + 2.0;
        speakers = OutputSpeakers(DcpPlayer::OutputDeviceId());
    }
    return speakers;
}

// Sound output device and how it is heard; true when another one has just been chosen
bool OutputDeviceRow() {
    if (S.audioDevs.empty()) {
        S.audioDevs.push_back(tr("Predeterminado de Windows", "Windows default"));
        for (const std::string& d : DcpPlayer::OutputDevices()) S.audioDevs.push_back(d);
        S.audioDevSel = 0;
        for (size_t i = 1; i < S.audioDevs.size(); ++i) if (S.audioDevs[i] == Settings().audioDevice) S.audioDevSel = (int)i;
    }
    S.audioDevs[0] = tr("Predeterminado de Windows", "Windows default");   // the language can change
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(fl::T.textDim, "%s", tr("Salida de sonido", "Sound output"));
    ImGui::SameLine();
    const int before = S.audioDevSel;
    StringCombo("##pdev", &S.audioDevSel, S.audioDevs, ImGui::GetContentRegionAvail().x);
    const bool changed = S.audioDevSel != before;
    if (changed) {
        Settings().audioDevice = S.audioDevSel > 0 ? S.audioDevs[(size_t)S.audioDevSel] : std::string();
        SaveSettings();
        DcpPlayer::SetOutputDevice(Settings().audioDevice);
    }
    const int speakers = SpeakersNow();
    ImGui::PushFont(fl::fontSmall);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(speakers > 2 ? fl::T.success : fl::T.textFaint, "%s",
                       speakers == 8 ? tr("Salida 7.1: cada canal en su altavoz.", "7.1 output: each channel on its own speaker.")
                       : speakers == 6 ? tr("Salida 5.1: cada canal en su altavoz. Los traseros de un 7.1 se suman a los surround.", "5.1 output: each channel on its own speaker. The rears of a 7.1 are added to the surrounds.")
                                       : tr("Salida estéreo: los canales se mezclan en L y R. Para oír 5.1, elija un dispositivo configurado como 5.1 en Windows.",
                                            "Stereo output: the channels are mixed into L and R. To hear 5.1, choose a device set up as 5.1 in Windows."));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    return changed;
}

void DcpOptionsSection(bool meters = true) {
    const float s = fl::Scale();
    DcpPlayer& P = S.player;
    const PlayerInfo& in = P.Info();
    const int64_t pos = P.Position();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* quals[] = {tr("Automática", "Automatic"), tr("Media resolución", "Half resolution"), tr("Resolución completa", "Full resolution")};
    ImGui::TextColored(fl::T.textDim, "%s", tr("Calidad de imagen", "Picture quality"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (fl::Combo("##pqual", &S.playerQuality, quals, 3)) P.SetQuality(S.playerQuality);
    if (P.Info().stereo) {
        static int view = 0;
        const char* views[] = {tr("Ojo izquierdo", "Left eye"), tr("Ojo derecho", "Right eye"), tr("Lado a lado", "Side by side"), tr("Arriba / abajo", "Top / bottom"), tr("Anaglifo rojo / cian", "Red / cyan anaglyph")};
        ImGui::SetNextItemWidth(180 * fl::Scale());
        fl::Combo("##p3dview", &view, views, 5);
        P.SetEyeView(view);
    }
    if (ImGui::TreeNode(tr("Lista de subtítulos", "Subtitle list"))) {
        static char ext[1024] = "";
        PathField("pextsub", ext, sizeof(ext), ImGui::GetContentRegionAvail().x, [](std::string& p) { return BrowseAnyFile(p); });
        const bool tryIt = fl::SubtleButton((std::string(tr("Probar este archivo sobre el DCP", "Try this file over the DCP")) + "##pextload").c_str(), ImVec2(300 * s, 0));
        if (tryIt && !ext[0]) Notify(Note::Error, tr("Elija un archivo de subtítulos.", "Choose a subtitle file."));
        if (tryIt && ext[0]) {
            std::vector<SrtCue> srt;
            std::string e;
            if (ParseSubtitleFile(Utf8ToWide(ext), srt, e)) {
                std::vector<SubCue> cues;
                for (const SrtCue& c : srt) {
                    SubCue q;
                    q.in = (int64_t)std::llround(c.start * in.fps);
                    q.out = (int64_t)std::llround(c.end * in.fps);
                    std::vector<std::string> lines;
                    std::stringstream ss(c.text);
                    for (std::string l; std::getline(ss, l);) lines.push_back(l);
                    for (size_t i = 0; i < lines.size(); ++i) { SubLine sl; sl.text = lines[i]; sl.vpos = 8.0 + 6.0 * (double)(lines.size() - 1 - i); q.lines.push_back(sl); }
                    cues.push_back(q);
                }
                P.SetSubtitles(std::move(cues));
                S.playerErr.clear();
            } else S.playerErr = e;
        }
        ImGui::BeginChild("##psublist", ImVec2(0, 150 * s), true);
        const std::vector<SubCue>& subs = P.Subtitles();
        for (size_t i = 0; i < subs.size(); ++i) {
            std::string label = Timecode(subs[i].in, in.fps) + "  ";
            for (const SubLine& l : subs[i].lines) label += l.text + " ";
            if (ImGui::Selectable((label + "##cue" + std::to_string(i)).c_str(), pos >= subs[i].in && pos < subs[i].out)) {
                P.Seek(subs[i].in);
                P.RequestFrame(subs[i].in);
                S.playerRequested = subs[i].in;
            }
        }
        ImGui::EndChild();
        ImGui::TreePop();
    }
    fl::Check(tr("Subtítulos", "Subtitles"), &S.playerSubs);
    if (!P.Captions().empty()) {
        const auto& cc = P.Captions();
        if (S.playerCc > (int)cc.size()) S.playerCc = 0;
        const std::string off = tr("Sin CC", "No CC");
        auto name = [&](int i) { return i == 0 ? off : "CC " + std::to_string(i) + (cc[(size_t)i - 1].language.empty() ? std::string() : " · " + cc[(size_t)i - 1].language); };
        ImGui::SameLine(0, 14 * s);
        ImGui::SetNextItemWidth(150 * s);
        if (fl::BeginCombo("##pcc", name(S.playerCc).c_str())) {
            for (int i = 0; i <= (int)cc.size(); ++i)
                if (ImGui::Selectable((name(i) + "##cc" + std::to_string(i)).c_str(), S.playerCc == i)) S.playerCc = i;
            ImGui::EndCombo();
        }
    }
    ImGui::SameLine(0, 14 * s);
    fl::Check(tr("Guías", "Guides"), &S.playerGuides);
    ImGui::SameLine(0, 14 * s);
    if (fl::Check(tr("GPU", "GPU"), &S.playerGpu)) P.SetUseGpu(S.playerGpu);
    if (OutputDeviceRow()) {   // the player is opened again on the new device
        const bool wasPlaying = P.Playing();
        const int64_t keep = P.Position();
        OpenInPlayer();
        if (P.IsOpen()) { P.Seek(keep); S.playerRequested = -1; if (wasPlaying) P.Play(); }
        return;
    }
    if (ImGui::TreeNode(tr("Bitrate de imagen", "Picture bit rate"))) {
        static std::vector<float> rates;
        static std::string ratesOf, ratesError;
        const std::string key = std::string(S.playerDir) + "|" + std::to_string((long long)in.frames);
        if (ratesOf != key) {
            ratesOf = key;
            ratesError.clear();
            if (!PictureBitrates(Utf8ToWide(S.playerDir), rates, ratesError)) rates.clear();
        }
        if (rates.empty()) ImGui::TextColored(fl::T.textDim, "%s", ratesError.c_str());
        else {
            // one column per pixel, each showing the highest frame it covers
            const int cols = std::clamp((int)ImGui::GetContentRegionAvail().x, 1, (int)rates.size());
            std::vector<float> column((size_t)cols, 0.0f);
            float peak = 0.0f;
            double sum = 0.0;
            for (size_t i = 0; i < rates.size(); ++i) {
                float& c = column[i * (size_t)cols / rates.size()];
                c = std::max(c, rates[i]);
                peak = std::max(peak, rates[i]);
                sum += rates[i];
            }
            ImGui::TextColored(fl::T.textDim, tr("máximo %.0f, media %.0f Mbit/s (límite 250)", "peak %.0f, average %.0f Mbit/s (limit 250)"), peak, sum / (double)rates.size());
            ImGui::PlotLines("##rates", column.data(), cols, 0, nullptr, 0.0f, std::max(260.0f, peak), ImVec2(ImGui::GetContentRegionAvail().x, 90 * s));
            if (ImGui::IsItemClicked()) {
                const float x = (ImGui::GetMousePos().x - ImGui::GetItemRectMin().x) / std::max(1.0f, ImGui::GetItemRectSize().x);
                P.Seek((int64_t)(std::clamp(x, 0.0f, 1.0f) * (float)(rates.size() - 1)));
                S.playerRequested = -1;
            }
        }
        ImGui::TreePop();
    }
    {
        const char* profiles[] = {tr("Señal Rec.709 (sin cambios)", "Rec.709 signal (unchanged)"), tr("Monitor sRGB", "sRGB monitor"), tr("Monitor de gama amplia (P3)", "Wide-gamut monitor (P3)")};
        ImGui::TextColored(fl::T.textDim, "%s", tr("Perfil del monitor", "Monitor profile"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        const bool picked = fl::Combo("##pprof", &Settings().monitorProfile, profiles, 3);
        P.SetMonitorProfile(Settings().monitorProfile);
        if (picked) {
            SaveSettings();
        }
    }
    {   // lip sync of the monitoring chain
        ImGui::TextColored(fl::T.textDim, "%s", tr("Retardo del sonido", "Sound delay"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::SliderInt("##pdelay", &Settings().audioDelayMs, -500, 500, "%d ms");
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveSettings();
    }
    if (meters) MonitorMeters(in.soundChannels >= 12, "##playermeters");
    {   // which monitor the full screen button uses
        static std::vector<fullscreen::Monitor> mons;
        if (mons.empty()) mons = fullscreen::Monitors();
        if (mons.size() > 1 && !fullscreen::IsOpen()) {
            std::vector<std::string> items = {tr("Otro monitor", "The other monitor")};
            for (const fullscreen::Monitor& m : mons) items.push_back(m.name);
            ImGui::TextColored(fl::T.textDim, "%s", tr("Pantalla completa en", "Full screen on"));
            ImGui::SameLine();
            StringCombo("##pmon", &g_fullMonitor, items, ImGui::GetContentRegionAvail().x);
        }
    }
    DrawMonitorScope();
    ImGui::PushFont(fl::fontSmall);
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s  ·  %s  ·  %dx%d  ·  %d fps  ·  %d %s  ·  %s%s%s", in.title.c_str(), in.standard.c_str(), in.width, in.height, in.fps, in.reels,
                       tr("bobina(s)", "reel(s)"), in.soundChannels ? (std::to_string(in.soundChannels) + " ch").c_str() : tr("sin sonido", "no sound"),
                       in.hasSubtitles ? tr("  ·  subtítulos", "  ·  subtitles") : "", in.encrypted ? tr("  ·  cifrado", "  ·  encrypted") : "");
    ImGui::TextColored(fl::T.textFaint, "%s %s  ·  %.0f ms/%s", tr("Decodificación:", "Decoding:"), in.backend.c_str(), P.DecodeMs(), tr("fotograma", "frame"));
    ImGui::TextColored(fl::T.textFaint, "%s", tr("Espacio: reproducir/pausar · ←/→: ±1 fotograma (Mayús: ±1 s) · Inicio: al principio", "Space: play/pause · ←/→: ±1 frame (Shift: ±1 s) · Home: start"));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

void DcpEmpty() {
    const float s = fl::Scale();
    (void)s;
    ImVec2 p0, p1;
    MonitorScreen(nullptr, 1998.0f / 1080.0f, p0, p1);
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Abra una carpeta DCP (SMPTE o Interop; los cifrados, su _KEYS.txt al lado o una KDM en «KDM y OV»).", "Open a DCP folder (SMPTE or Interop; encrypted ones need their _KEYS.txt file next to them)."));
    ImGui::PopTextWrapPos();
}

void DrawMonitorDcp() {
    DcpOpenSection();
    const bool open = S.player.IsOpen();
    if (open) {
        if (!DcpStage(true)) return;
        DcpOptionsSection(false);
    } else {
        DcpEmpty();
        BeginMonitorOptions();
    }
    if (ImGui::CollapsingHeader(tr("Lista (SPL)###splh", "Playlist (SPL)###splh"))) DrawSplCard(ImGui::GetContentRegionAvail().x * 0.9f);
    ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------
// The panel
// ---------------------------------------------------------------------------------------------------
void DrawMonitorConverting() {
    PreviewImage pi;
    int64_t fr = 0;
    int seq = S.liveSeq;
    if (S.job.TakeLivePreview(pi, fr, seq)) {
        MonitorUpload(S.liveTex, S.liveW, S.liveH, pi.rgba.data(), pi.w, pi.h);
        S.liveSeq = seq;
        S.liveFrame = fr;
    }
    ImVec2 p0, p1;
    MonitorScreen(S.liveW ? S.liveTex : nullptr, S.liveH > 0 ? (float)S.liveW / (float)S.liveH : 1998.0f / 1080.0f, p0, p1);
    ImGui::TextColored(fl::T.textDim, "%s  ·  %s", tr("Convirtiendo: fotograma", "Converting: frame"), Timecode(S.liveFrame, JobFps()).c_str());
}

// Space plays or pauses whatever the monitor shows, wherever the mouse is (not while typing).
void GlobalPlayKey() {
    if (MonitorLocked()) return;
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || io.KeyCtrl || io.KeyAlt || S.job.State() == JobState::Running || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
    if (!ImGui::IsKeyDown(ImGuiKey_Space)) return;
    ImGuiContext& g = *ImGui::GetCurrentContext();   // so Space does not also press the control that has the keyboard focus
    g.NavActivateId = g.NavActivateDownId = g.NavActivatePressedId = 0;
    if (!ImGui::IsKeyPressed(ImGuiKey_Space, false)) return;
    if (S.monMode == 1) {
        if (S.player.IsOpen()) { if (S.player.Playing()) S.player.Pause(); else S.player.Play(); }
        return;
    }
    if (MonitorPath().empty()) return;
    if (!S.monPlaying) {
        double a, b, before, after;
        MonitorRange(a, b);
        MonitorBlack(before, after);
        if (S.monPos >= b + after - 0.1 && S.monClip >= (int)S.clips.size()) {   // at the end: from the beginning
            S.monClip = 0;
            S.monPath = MonitorPath();
            MonitorRange(a, b);
            MonitorBlack(before, after);
            S.monPos = a - before;
        }
    }
    S.monPlaying = !S.monPlaying;
    S.monFrom = S.monPos;
    S.monClock = std::chrono::steady_clock::now();
}

// The channels not to be heard now: the muted ones and, with a solo on, every other one.
unsigned SilentChannels(bool muteApplies) {
    unsigned m = muteApplies ? S.chanMute : 0u;
    if (S.chanSolo) m |= ~S.chanSolo;
    return m & 0xFFFFu;
}

// Faders, mutes and solos of the mixer reach both monitors while they play. A DCP is heard as it is, but for the solos
// and mutes used to listen to its channels one by one.
void ApplyListening() {
    double db[16];
    for (int c = 0; c < 16; ++c) db[c] = S.chanDb[c];
    const bool copied = S.input[0] && IsDcpFolder(Utf8ToWide(S.input));
    S.monAudio.SetFaders(db, S.masterDb, SilentChannels(!copied));
    S.player.SetSilent(SilentChannels(false));
}

// What the monitor's sound depends on, besides where it starts.
std::string MonitorSoundSignature(const JobSettings& js, const std::vector<TrackSeg>& pieces) {
    std::string sig;
    char b[256];
    std::snprintf(b, sizeof(b), "%.2f|%.1f|%d|%d|%d|%d|%d|%.1f|%.1f|%d|", js.audio.gainDb, js.audio.delayMs, js.audio.outChannels, js.audio.upmix,
                  js.audio.level, (int)js.audio.levelPerChannel, (int)js.audio.useMatrix, js.audio.levelTarget, js.audio.levelCeiling, js.audio.rate);
    sig = b + Settings().audioDevice + "|";
    for (int m : js.audio.map) sig += std::to_string(m) + ",";
    for (int m : js.audio.pick) sig += std::to_string(m) + ",";
    if (js.audio.useMatrix) sig.append((const char*)js.audio.matrix, sizeof(js.audio.matrix));
    for (const TrackSeg& g : pieces) {
        std::snprintf(b, sizeof(b), "|%d:%d:%d:%.3f:%.3f:%.3f:%.1f:", g.kind, g.channel, g.stream, g.at, g.in, g.len, g.gainDb);
        sig += b + g.path;
    }
    for (const JobSettings::Stem& st : js.stems) sig += std::to_string(st.gainDb) + ";";
    return sig;
}

// Keeps the programme monitor's sound with its picture: starts it on play, again after a jump or a change in the sound
// settings, and stops it otherwise. While paused it is left ready at the playhead, so that play sounds at once.
void SyncMonitorSound() {
    auto drop = [] {
        if (S.monAudio.Busy()) S.monAudio.Cancel();   // never wait here for a long measurement
        else if (S.monAudio.Running()) S.monAudio.Stop();
        S.monAudioSig.clear();
    };
    if (S.monMode != 0 || !S.input[0] || S.job.State() == JobState::Running) {
        if (S.monAudio.Running()) drop();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!S.monPlaying) {
        if (S.monAudio.Sounding()) drop();   // just paused
        static std::chrono::steady_clock::time_point looked;
        static std::string seenSig;
        static double seenHead = -1.0;
        if (now - looked < std::chrono::milliseconds(200)) return;
        looked = now;
        const JobSettings js = BuildJob();
        const std::vector<TrackSeg> pieces = tl::SoundPieces();
        const std::string sig = MonitorSoundSignature(js, pieces);
        const double head = tl::HeadTime();
        const bool settled = sig == seenSig && std::fabs(head - seenHead) < 0.001;   // not while scrubbing or dragging
        seenSig = sig;
        seenHead = head;
        if (sig == S.monAudioSig && std::fabs(head - S.monAudioAt) < 0.001) return;   // already prepared (or no device)
        if (!settled || S.monAudio.Busy()) return;
        S.monAudioSig = sig;
        S.monAudioAt = head;
        S.monAudio.Prepare(js, pieces, head, S.monVolume);
        return;
    }
    S.monAudio.SetVolume(S.monVolume);
    const JobSettings js = BuildJob();
    const std::vector<TrackSeg> pieces = tl::SoundPieces();
    const std::string sig = MonitorSoundSignature(js, pieces);
    const double head = tl::HeadTime();
    if (S.monAudio.Held() && sig == S.monAudioSig && std::fabs(head - S.monAudioAt) < 0.1) {
        S.monAudio.Go();
        S.monAudioAt = head;
        S.monAudioClock = now;
        return;
    }
    const double expected = S.monAudioAt + std::chrono::duration<double>(now - S.monAudioClock).count();
    if (!S.monAudio.Held() && sig == S.monAudioSig && std::fabs(head - expected) < 0.3) return;
    if (S.monAudio.Busy()) return;   // started again once it has finished opening
    S.monAudioSig = sig;
    S.monAudioAt = head;
    S.monAudioClock = now;
    S.monAudio.Start(js, pieces, head, S.monVolume);
}

void DrawMonitorPanel(float width) {
    const float s = fl::Scale();
    ImGui::BeginChild("monitor", ImVec2(width, 0), false);
    ImGui::Dummy(ImVec2(0, 14 * s));
    ImGui::Indent(8 * s);
    ImGui::BeginChild("monitorbody", ImVec2(ImGui::GetContentRegionAvail().x - 14 * s, 0), false);   // scrolls only when a tall timeline leaves no room
    ImGui::PushFont(fl::fontSubtitle);
    ImGui::TextColored(fl::T.text, "%s", tr("Monitor", "Monitor"));
    ImGui::PopFont();
    static const char* modesEs[] = {"Programa", "DCP"};
    static const char* modesEn[] = {"Programme", "DCP"};
    const bool locked = MonitorLocked();   // while a DCP is verified everything here waits, but for full screen
    ImGui::BeginDisabled(locked);
    fl::Segmented("monmode", &S.monMode, CurrentLang() == Lang::Es ? modesEs : modesEn, 2, ImGui::GetContentRegionAvail().x);
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (S.monMode != 1 && S.player.Playing()) S.player.Pause();
    if (S.monMode != 0) S.monPlaying = false;
    if (S.job.State() == JobState::Running && !(S.job.Stage() == 3 && S.player.IsOpen() && S.monMode == 1)) {   // the GPU is busy converting: show what goes into the DCP
        S.monPlaying = false;
        if (S.player.Playing()) S.player.Pause();
        DrawMonitorConverting();
    } else if (S.monMode == 0) {
        DrawMonitorProgramme();
    } else {
        DrawMonitorDcp();
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::Unindent(8 * s);
    ImGui::EndChild();
}

// Loads a DCP chosen in a tool into the monitor (once per folder).
void FollowDcp(const char* folder) {
    if (!folder || !folder[0] || S.followed == folder) return;
    const std::wstring w = Utf8ToWide(folder);
    if (GetFileAttributesW((w + L"\\ASSETMAP.xml").c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW((w + L"\\ASSETMAP").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    S.followed = folder;
    CopyTo(S.playerDir, sizeof(S.playerDir), folder);
    OpenInPlayer();
    S.monMode = 1;
}

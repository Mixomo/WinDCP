// Subtitle and caption blocks that overlap, or start less than 2 frames after the one before (SMPTE RDD 52): which they
// are, and fixing one or all of them. The fix is written to a new .srt beside the original, which is never changed, and
// the project points at the new file, so Undo goes back to the old one. Included by ui.cpp inside its namespace.

struct OverlapTrack {
    int kind = kSegSub;          // kSegSub, kSegCc, kSegSubExtra or kSegCcExtra
    std::string path;            // the source: a file, or a text track inside a video
    std::string name;
    std::vector<SrtCue> cues;    // sorted by start
    std::vector<size_t> bad;     // indices into cues
};

std::map<std::string, size_t> g_overlapHint;                        // hint text -> its track in Overlaps()
std::map<std::pair<std::string, double>, double> g_overlapAt;       // (file, cue start) -> programme seconds, as drawn
std::string g_overlapError;

std::vector<size_t> OverlappingCues(const std::vector<SrtCue>& c, double fps) {
    std::vector<size_t> bad;
    double end = -1e9;
    for (size_t i = 0; i < c.size(); ++i) {
        if ((c[i].start - end) * fps < 1.95) bad.push_back(i);
        end = std::max(end, c[i].end);
    }
    return bad;
}

// Cue i gives way to what is before it: the earlier blocks are shortened (never below 15 frames), and only when that
// is not enough does this one start later. Two blocks that start together become one.
void FixCue(std::vector<SrtCue>& c, size_t i, double fps) {
    if (i == 0 || i >= c.size()) return;
    const double gap = 2.0 / fps, shortest = 15.0 / fps;
    auto down = [](double t) { return std::floor(t * 1000.0 + 1e-6) / 1000.0; };   // SubRip keeps milliseconds
    auto up = [](double t) { return std::ceil(t * 1000.0 - 1e-6) / 1000.0; };
    if (c[i].start - c[i - 1].start < 1.0 / fps) {
        c[i - 1].text += "\n" + c[i].text;
        c[i - 1].end = std::max(c[i - 1].end, c[i].end);
        c.erase(c.begin() + (std::ptrdiff_t)i);
        return;
    }
    double free = 0.0;
    for (size_t k = 0; k < i; ++k) {
        if (c[k].end > c[i].start - gap) c[k].end = std::min(c[k].end, down(std::max(c[i].start - gap, c[k].start + shortest)));
        free = std::max(free, c[k].end + gap);
    }
    if (c[i].start < free - 1e-6) {
        c[i].start = up(free);
        c[i].end = std::max(c[i].end, up(c[i].start + shortest));
    }
    if (i + 1 < c.size() && c[i].end > c[i + 1].start - gap) c[i].end = std::min(c[i].end, down(std::max(c[i + 1].start - gap, c[i].start + shortest)));
}

// A source of subtitle text: a file, or "stream:<index>:<video>" for a text track inside a video.
bool SplitStreamSource(const std::string& source, std::string& video, int& stream) {
    if (source.rfind("stream:", 0) != 0) return false;
    const size_t at = source.find(':', 7);
    if (at == std::string::npos) return false;
    stream = std::atoi(source.c_str() + 7);
    video = source.substr(at + 1);
    return true;
}
std::string StreamSource(const std::string& video, const MediaInfo& info, int stream) {
    for (const StreamInfo& st : info.subtitles)
        if (st.index == stream && !st.bitmap) return "stream:" + std::to_string(stream) + ":" + video;
    return {};
}
// What the project's own subtitle (or caption) track reads; empty: none.
std::string MainSource(bool captions) {
    const int mode = captions ? S.ccMode : S.subMode, track = captions ? S.ccTrack : S.subTrack;
    if (mode == 1) return captions ? S.cc : S.subtitle;
    if (mode == 2 && track >= 0 && track < (int)S.info.subtitles.size()) return StreamSource(S.input, S.info, S.info.subtitles[(size_t)track].index);
    return {};
}
// What a clip of the programme reads (0: the main file) and its offset.
std::string ClipSource(int index, bool captions, double& shift) {
    shift = S.subOffset;
    if (index <= 0 || index > (int)S.clips.size()) return MainSource(captions);
    const State::ClipUi& c = S.clips[(size_t)index - 1];
    if (c.joined && c.path == std::string(S.input)) return MainSource(captions);
    shift = c.subOffset;
    const std::string& file = captions ? c.capFile : c.subFile;
    if (!file.empty()) return file;
    const int stream = captions ? c.capStream : (c.subTrack > 0 && c.subTrack <= (int)c.info.subtitles.size() ? c.info.subtitles[(size_t)c.subTrack - 1].index : -1);
    return stream < 0 ? std::string() : StreamSource(c.path, c.info, stream);
}

// The cues of a source, sorted; a track inside a video is read in the background and is empty until then.
const std::vector<SrtCue>& OverlapCues(const std::string& source) {
    struct Entry { unsigned long long stamp = ~0ull; std::vector<SrtCue> cues; std::future<std::vector<SrtCue>> job; };
    static std::map<std::string, Entry> cache;
    std::string video;
    int stream = -1;
    const bool inside = SplitStreamSource(source, video, stream);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    unsigned long long stamp = 0;
    if (GetFileAttributesExW(Utf8ToWide(inside ? video : source).c_str(), GetFileExInfoStandard, &fa))
        stamp = ((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32 | fa.ftLastWriteTime.dwLowDateTime) ^ fa.nFileSizeLow;
    Entry& e = cache[source];
    if (e.job.valid() && e.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) e.cues = e.job.get();
    if (e.stamp != stamp && !e.job.valid()) {
        e.stamp = stamp;
        auto read = [source, video, stream, inside]() {
            std::vector<SrtCue> v;
            std::string err;
            if (!(inside ? ExtractSubtitleStream(video, stream, v, err) : ParseSubtitleFile(Utf8ToWide(source), v, err))) v.clear();
            std::stable_sort(v.begin(), v.end(), [](const SrtCue& a, const SrtCue& b) { return a.start < b.start; });
            return v;
        };
        if (inside) e.job = std::async(std::launch::async, read);
        else e.cues = read();
    }
    return e.cues;
}

// The subtitle and caption tracks of the project, and of each clip that brings its own, that have something to fix.
std::vector<OverlapTrack> Overlaps() {
    std::vector<OverlapTrack> out;
    std::vector<std::string> seen;
    const double fps = (double)kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)];
    auto add = [&](int kind, const std::string& source, std::string name) {
        if (source.empty()) return;
        const std::string key = std::to_string(kind) + source;
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) return;
        seen.push_back(key);
        const std::vector<SrtCue>& cues = OverlapCues(source);
        OverlapTrack t;
        t.bad = OverlappingCues(cues, fps);
        if (t.bad.empty()) return;
        t.kind = kind; t.path = source; t.name = std::move(name); t.cues = cues;
        out.push_back(std::move(t));
    };
    const std::string subs = tr("Subtítulos", "Subtitles");
    add(kSegSub, MainSource(false), subs);
    add(kSegCc, MainSource(true), "CC");
    for (const State::SubExtraUi& x : S.subExtra) if (x.path[0]) add(kSegSubExtra, x.path, std::string("VF ") + x.lang);
    for (const State::SubExtraUi& x : S.ccExtra) if (x.path[0]) add(kSegCcExtra, x.path, std::string("CC ") + x.lang);
    for (int i = 1; i <= (int)S.clips.size(); ++i) {
        double shift = 0.0;
        const std::string clip = " (clip " + std::to_string(i + 1) + ")";
        add(kSegSub, ClipSource(i, false, shift), subs + clip);
        add(kSegCc, ClipSource(i, true, shift), "CC" + clip);
    }
    return out;
}

// name.srt -> name.fixed1.srt, name.fixed2.srt...: the first that does not exist, so no file is ever overwritten.
std::wstring FixedName(const std::wstring& folder, std::wstring stem) {
    const size_t at = stem.rfind(L".fixed");
    if (at != std::wstring::npos && stem.find_first_not_of(L"0123456789", at + 6) == std::wstring::npos) stem.resize(at);
    for (int n = 1;; ++n) {
        const std::wstring p = folder + L"\\" + stem + L".fixed" + std::to_wstring(n) + L".srt";
        if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) return p;
    }
}

bool WriteSrt(const std::wstring& path, const std::vector<SrtCue>& cues) {
    std::ofstream f(path.c_str(), std::ios::binary);
    if (!f) return false;
    auto stamp = [](double sec) {
        const long long ms = (long long)std::llround(std::max(0.0, sec) * 1000.0);
        char b[40];
        std::snprintf(b, sizeof(b), "%02lld:%02lld:%02lld,%03lld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
        return std::string(b);
    };
    f << "\xEF\xBB\xBF";
    for (size_t i = 0; i < cues.size(); ++i) {
        std::string text;
        for (char ch : cues[i].text) if (ch == '\n') text += "\r\n"; else if (ch != '\r') text += ch;
        f << i + 1 << "\r\n" << stamp(cues[i].start) << " --> " << stamp(cues[i].end) << "\r\n" << text << "\r\n\r\n";
    }
    f.close();
    return !f.fail();
}

// The project takes the new file wherever it read the old source; a track inside a video becomes a file.
void UseSubtitleFile(int kind, const std::string& from, const std::string& to) {
    tl::Remember();
    if (kind == kSegSubExtra || kind == kSegCcExtra) {
        for (State::SubExtraUi& x : kind == kSegSubExtra ? S.subExtra : S.ccExtra) if (from == x.path) CopyTo(x.path, sizeof(x.path), to);
    } else {
        const bool captions = kind == kSegCc;
        std::vector<int> users;   // clips with a track of their own that reads it: decided before anything changes
        for (int i = 1; i <= (int)S.clips.size(); ++i) {
            const State::ClipUi& c = S.clips[(size_t)i - 1];
            double shift = 0.0;
            if ((captions ? c.capFile : c.subFile) == from || (!(c.joined && c.path == std::string(S.input)) && ClipSource(i, captions, shift) == from)) users.push_back(i);
        }
        if (MainSource(captions) == from) {
            (captions ? S.ccMode : S.subMode) = 1;
            if (captions) CopyTo(S.cc, sizeof(S.cc), to);
            else CopyTo(S.subtitle, sizeof(S.subtitle), to);
        }
        for (int i : users) {
            State::ClipUi& c = S.clips[(size_t)i - 1];
            if (captions) { c.capFile = to; c.capStream = -1; }
            else { c.subFile = to; c.subTrack = 0; }
        }
    }
    for (TrackSeg& g : S.segs) if (g.kind == kind && g.path == from) g.path = to;
    for (auto& k : S.seeded) if (k.first == kind && k.second == from) k.second = to;
}

// cue < 0: every overlap of the track; otherwise only the block that starts there.
void FixOverlaps(const OverlapTrack& t, int cue) {
    const double fps = (double)kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)];
    std::vector<SrtCue> c = t.cues;
    if (cue >= 0) FixCue(c, (size_t)cue, fps);
    else
        for (size_t i = 1; i < c.size(); ++i) {
            const std::vector<size_t> bad = OverlappingCues(c, fps);
            if (std::find(bad.begin(), bad.end(), i) == bad.end()) continue;
            const size_t n = c.size();
            FixCue(c, i, fps);
            if (c.size() < n) --i;   // merged: the next one moved up
        }
    std::string video;
    int stream = -1;
    const std::wstring source = Utf8ToWide(SplitStreamSource(t.path, video, stream) ? video : t.path);
    const size_t slash = source.find_last_of(L"\\/");
    std::wstring stem = slash == std::wstring::npos ? source : source.substr(slash + 1);
    if (stem.rfind(L'.') != std::wstring::npos) stem.resize(stem.rfind(L'.'));
    std::wstring to = FixedName(slash == std::wstring::npos ? L"." : source.substr(0, slash), stem);
    if (!WriteSrt(to, c)) {   // a read-only folder: the output folder instead
        to = FixedName(Utf8ToWide(S.output), stem);
        if (!WriteSrt(to, c)) { g_overlapError = tr("No se pudo escribir el archivo corregido.", "The fixed file could not be written."); return; }
    }
    g_overlapError.clear();
    UseSubtitleFile(t.kind, t.path, WideToUtf8(to));
}

// The timeline dock of the project page (included by ui.cpp): tracks of the programme — picture clips, one lane per DCP
// sound channel with its waveform and peak, subtitles, captions, markers and reel cuts — edited by dragging. Picture clips
// show a filmstrip of their source; every track can be made taller or shorter.

namespace tl {

constexpr double kRate = 50.0;   // waveform buckets per second

struct Peaks {
    std::vector<std::vector<float>> ch;
    std::atomic<bool> ready{false};
    std::string err;
};

struct Snapshot {   // what the timeline can change (for undo)
    float trimIn, trimOut, subOffset;
    ClipTiming mainTiming;
    ClipLook mainLook;
    std::string mainFilter;
    std::vector<State::ClipUi> clips;
    std::vector<State::MarkerUi> markers;
    std::vector<State::SubExtraUi> subExtra, ccExtra;
    std::string reelCuts;
    int reelMode;
    int audioMap[8];
    unsigned chanMute;
    std::vector<State::StemUi> stems;
    std::string subtitle, cc, signVideo;
    int subMode, ccMode;
    bool freeTracks;
    std::vector<TrackSeg> segs;
    std::vector<std::pair<int, std::string>> seeded;
};

constexpr int kThumbs = 48;      // pictures taken along each source file
constexpr int kThumbH = 96;

struct Thumbs {
    struct One { std::vector<uint8_t> rgba; void* tex = nullptr; };
    std::vector<One> items = std::vector<One>(kThumbs);
    std::atomic<int> count{0};     // pictures the worker has finished
    int total = kThumbs, w = 0, h = kThumbH;
    double duration = 0.0;
};

enum class Drag { None, Scrub, TrimIn, TrimOut, BlackBefore, BlackAfter, FadeIn, FadeOut, Move, SubMain, SubExtra, CcExtra, Marker, Reel, Pan,
                  Mute, Solo, LaneSize, HScroll, Split, Add, SegMove, SegIn, SegOut };

struct Hit { ImVec2 a, b; Drag kind; int index; std::string key; };

struct Data {
    bool open = false;              // starts folded: the chevron opens it
    bool loaded = false;            // settings read
    float height = 530.0f;          // unscaled
    float trackScale = 1.0f;
    std::map<std::string, float> laneSize;   // tracks resized by hand (unscaled)
    std::string dragKey;
    float dragStartY = 0.0f;
    double dragStartScrollY = 0.0;
    std::map<std::string, std::shared_ptr<Thumbs>> thumbs;
    std::deque<std::string> thumbQueue;
    std::thread thumbWorker;
    std::atomic<bool> thumbBusy{false};
    struct BadHit { ImVec2 a, b; std::string path; int kind, cue; };
    std::vector<BadHit> badHits;    // overlapping subtitle blocks as drawn, and the one a menu was opened on
    int menuBad = -1, menuKind = 0, menuCue = 0;
    std::string menuPath;
    double reveal = -1.0;           // bring this moment into view on the next frame
    double headAtDrag = 0.0;
    bool toTop = false;             // show the video track again on the next frame
    double pps = 0.0;               // pixels per second; 0 = fit
    double scroll = 0.0;            // seconds at the left edge
    Drag drag = Drag::None;
    int dragIndex = 0;
    double dragStartValue = 0.0, dragStartScroll = 0.0;
    float dragStartX = 0.0f;
    int selClip = -1, selMarker = -1, selReel = -1;
    int selSeg = -1;                // piece of an independent track
    TrackSeg segStart;              // as it was when the drag began
    double segLo = 0.0, segHi = 0.0, segSource = 0.0;   // neighbours on its track, length of its file
    bool magnet = true;             // clips stay together
    bool locked = false;            // the padlock: nothing on the tracks can be changed
    bool meters = false;            // the meter column at the right of the tracks
    double black0 = 0.0, nextBlack0 = 0.0;   // gaps when a drag began, without the magnet
    int nextClip = -1;
    double menuTime = 0.0;
    int menuClip = -1, menuMarker = -1, menuReel = -1;
    std::string add;               // empty track clicked: what to browse for
    std::vector<Snapshot> undo;
    Snapshot last;                  // the state the next change is measured against
    std::string lastKey, owner;
    bool touched = false;           // the user did something since
    std::map<std::string, std::shared_ptr<Peaks>> peaks;
    std::deque<std::pair<std::string, std::pair<std::string, int>>> pending;   // key -> (path, stream)
    std::thread worker;
    std::atomic<bool> busy{false}, cancel{false};
    std::map<std::string, std::vector<SrtCue>> cues;
} T;

struct Clip {   // one block of the picture track
    int index = 0;            // 0 the input, 1.. S.clips
    bool ghost = false;       // a repetition
    bool stems = false;       // the extra sound files play over it (the input, and the pieces cut off it)
    std::string path;
    double start = 0.0;       // composition seconds, black included
    double in = 0.0, len = 0.0, source = 0.0;
    ClipTiming timing;
    double ContentStart() const { return start + timing.blackBefore; }
    double End() const { return start + timing.blackBefore + len + timing.blackAfter; }
};

std::vector<Clip> Layout(double& total) {
    std::vector<Clip> out;
    total = 0.0;
    auto add = [&](int index, const std::string& path, double trimIn, double trimOut, double source, const ClipTiming& t, int repeat) {
        if (path.empty()) return;
        const double end = trimOut > 0 ? (source > 0 ? std::min(trimOut, source) : trimOut) : (source > 0 ? source : trimIn + 5.0);
        for (int r = 0; r < std::clamp(repeat, 1, 99); ++r) {
            Clip c;
            c.index = index; c.ghost = r > 0; c.path = path; c.start = total; c.in = trimIn; c.len = std::max(0.0, end - trimIn); c.source = source; c.timing = t;
            total = c.End();
            out.push_back(c);
        }
    };
    add(0, S.input, S.trimIn, S.trimOut, S.info.duration, S.mainTiming, S.repeat);
    for (size_t i = 0; i < S.clips.size(); ++i)
        add((int)i + 1, S.clips[i].path, S.clips[i].start, S.clips[i].end, S.clips[i].info.duration, S.clips[i].timing, S.clips[i].repeat);
    for (size_t i = 0; i < out.size(); ++i)
        out[i].stems = i == 0 ? out[i].index == 0 : out[i - 1].stems && out[i].path == out[i - 1].path;
    return out;
}

Snapshot Take() {
    Snapshot s;
    s.trimIn = S.trimIn; s.trimOut = S.trimOut; s.subOffset = S.subOffset; s.mainTiming = S.mainTiming; s.clips = S.clips;
    s.mainLook = S.mainLook; s.mainFilter = S.mainFilter;
    s.markers = S.markers; s.subExtra = S.subExtra; s.ccExtra = S.ccExtra; s.reelCuts = S.reelCuts; s.reelMode = S.reelMode;
    std::memcpy(s.audioMap, S.audioMap, sizeof(s.audioMap));
    s.stems = S.stems; s.subtitle = S.subtitle; s.cc = S.cc; s.signVideo = S.signVideo; s.subMode = S.subMode; s.ccMode = S.ccMode;
    s.freeTracks = S.freeTracks; s.segs = S.segs; s.seeded = S.seeded;
    s.chanMute = S.chanMute;
    return s;
}
// Where a clip falls on the programme: the start of its content, the length of the programme and of the content.
bool ClipSpan(int clip, double& at, double& total, double& content) {
    for (const Clip& c : Layout(total))
        if (!c.ghost && c.index == clip) { at = c.ContentStart(); content = c.len; return true; }
    return false;
}

// Everything a snapshot holds, as one text: two equal texts, nothing to undo.
std::string StateKey(const Snapshot& s) {
    std::ostringstream k;
    auto timing = [&](const ClipTiming& t) { k << t.blackBefore << ',' << t.blackAfter << ',' << t.fadeIn << ',' << t.fadeOut << ',' << t.noPicture << ',' << t.fps << ';'; };
    auto look = [&](const ClipLook& l, const char* f) {
        k << l.use << ',' << l.crop[0] << ',' << l.crop[1] << ',' << l.crop[2] << ',' << l.crop[3] << ',' << l.brightness << ',' << l.contrast << ','
          << l.saturation << ',' << l.gamma << ',' << l.gainDb << ',' << l.filter << ',' << f << ';';
    };
    k << s.trimIn << ',' << s.trimOut << ',' << s.subOffset << ';';
    timing(s.mainTiming); look(s.mainLook, s.mainFilter.c_str());
    for (const State::ClipUi& c : s.clips) {
        k << c.path << ',' << c.start << ',' << c.end << ',' << c.audioTrack << ',' << c.subTrack << ',' << c.repeat << ',' << c.joined << ',' << c.subFile << ','
          << c.capFile << ',' << c.subOffset << ',' << c.capStream << ';';
        look(c.look, c.lookFilter); timing(c.timing);
    }
    k << '|';
    for (const State::MarkerUi& m : s.markers) k << m.kind << ',' << m.sec << ',' << m.note << ';';
    k << '|';
    for (const State::SubExtraUi& x : s.subExtra) k << x.path << ',' << x.lang << ',' << x.offset << ';';
    k << '|';
    for (const State::SubExtraUi& x : s.ccExtra) k << x.path << ',' << x.lang << ',' << x.offset << ';';
    k << '|' << s.reelCuts << ',' << s.reelMode << ',' << s.chanMute << ',';
    for (int m : s.audioMap) k << m << ' ';
    for (const State::StemUi& x : s.stems) k << x.path << ',' << x.ch << ',' << x.gain << ';';
    k << '|' << s.subtitle << ',' << s.cc << ',' << s.signVideo << ',' << s.subMode << ',' << s.ccMode << ',' << s.freeTracks << '|';
    for (const TrackSeg& g : s.segs) k << g.kind << ',' << g.channel << ',' << g.stream << ',' << g.at << ',' << g.in << ',' << g.len << ',' << g.gainDb << ',' << g.path << ';';
    return k.str();
}

// Called once per frame, after every control. A change the user made becomes one step of undo, whichever part of the window
// it was made in, once the mouse is released; what the program adjusts on its own afterwards is taken in silently.
void TrackHistory(bool now = false) {
    const ImGuiIO& io = ImGui::GetIO();
    for (int b = 0; b < 3; ++b) if (ImGui::IsMouseClicked(b)) T.touched = true;
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
        if (ImGui::IsKeyPressed((ImGuiKey)k, false)) { T.touched = true; break; }
    if (io.InputQueueCharacters.Size) T.touched = true;
    if (!now && (ImGui::IsAnyItemActive() || ImGui::IsMouseDown(0))) return;
    const Snapshot s = Take();
    const std::string key = StateKey(s);
    if (T.owner != S.input) {   // another main file: nothing before it can be undone
        T.owner = S.input;
        T.undo.clear();
    } else if (key == T.lastKey) {
        if (!now) T.touched = false;
        return;
    } else if (T.touched) {
        T.undo.push_back(T.last);
        if (T.undo.size() > 60) T.undo.erase(T.undo.begin());
    }
    T.last = s;
    T.lastKey = key;
    T.touched = false;
}
void ForgetHistory() { T.owner.clear(); T.undo.clear(); T.lastKey.clear(); }
void Remember() { T.touched = true; }   // a change about to be made on purpose
// M of a channel, in the timeline and the mixer. A channel a routing preset left without source gets it back.
int RouteOf(int c) {   // the routing entry that feeds DCP channel `c`, -1 for HI, VI-N and the like
    if (c < 6) return c;
    return S.soundLayout == 1 && (c == kDcpLrs || c == kDcpRrs) ? 6 + c - kDcpLrs : -1;
}
bool ChannelMuted(int c) {
    const int map = RouteOf(c);
    return (S.chanMute >> c & 1) || (map >= 0 && !S.matrix.useMatrix && S.audioMap[map] < 0);
}
void ToggleMute(int c) {
    Remember();
    if (!ChannelMuted(c)) { S.chanMute |= 1u << c; return; }
    S.chanMute &= ~(1u << c);
    const int map = RouteOf(c);
    if (map >= 0 && !S.matrix.useMatrix && S.audioMap[map] < 0) S.audioMap[map] = map;
}
void Undo() {
    TrackHistory(true);   // a change not yet recorded is the one to undo
    if (T.undo.empty()) return;
    const Snapshot s = T.undo.back();
    T.undo.pop_back();
    S.trimIn = s.trimIn; S.trimOut = s.trimOut; S.subOffset = s.subOffset; S.mainTiming = s.mainTiming; S.clips = s.clips;
    S.mainLook = s.mainLook; CopyTo(S.mainFilter, sizeof(S.mainFilter), s.mainFilter);
    S.markers = s.markers; S.subExtra = s.subExtra; S.ccExtra = s.ccExtra; CopyTo(S.reelCuts, sizeof(S.reelCuts), s.reelCuts); S.reelMode = s.reelMode;
    std::memcpy(S.audioMap, s.audioMap, sizeof(s.audioMap));
    S.chanMute = s.chanMute;
    S.stems = s.stems; S.subMode = s.subMode; S.ccMode = s.ccMode;
    CopyTo(S.subtitle, sizeof(S.subtitle), s.subtitle); CopyTo(S.cc, sizeof(S.cc), s.cc); CopyTo(S.signVideo, sizeof(S.signVideo), s.signVideo);
    S.freeTracks = s.freeTracks; S.segs = s.segs; S.seeded = s.seeded;
    T.selClip = T.selMarker = T.selReel = T.selSeg = -1;
    T.last = Take();
    T.lastKey = StateKey(T.last);
    T.touched = false;
}

// ---- sound peaks, one source at a time on a worker thread ----
// The key file that serves a DCP on the tracks (Source > DCP keys, or the monitor's for the DCP it shows).
std::string KeysFor(const std::string& path) {
    if (S.dcpKey[0]) return S.dcpKey;
    return path == std::string(S.playerDir) ? std::string(S.playerKeys) : std::string();
}

// 0: not encrypted (or not readable for another reason), 1: encrypted and the key is at hand, 2: encrypted and no usable key.
int DcpLock(const std::string& path) {
    static std::map<std::string, int> known;
    if (!IsDcpFolder(Utf8ToWide(path))) return 0;
    const std::string keys = KeysFor(path), id = path + "|" + keys + "|" + S.dcpOv;
    const auto it = known.find(id);
    if (it != known.end()) return it->second;
    int state = 0;
    DcpClip clip;
    KeySource source;
    if (!keys.empty()) {
        const std::wstring w = Utf8ToWide(keys);
        if (GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES) source.keyFile = w; else source.hex = keys;
    }
    std::string err;
    if (clip.Open(Utf8ToWide(path), source, err, Utf8ToWide(S.dcpOv))) {
        if (clip.Info().encrypted) state = clip.CheckKeys(err) ? 1 : 2;
    } else if (!keys.empty()) {   // the key file itself was refused: see what the DCP is without it
        DcpClip bare;
        std::string e;
        if (bare.Open(Utf8ToWide(path), KeySource(), e, Utf8ToWide(S.dcpOv)) && bare.Info().encrypted) state = 2;
    }
    return known[id] = state;
}

std::shared_ptr<Peaks> PeaksOf(const std::string& path, int stream) {
    const std::string key = path + "|" + std::to_string(stream) + "|" + std::to_string(S.soundLayout) + "|" + KeysFor(path);
    auto it = T.peaks.find(key);
    if (it != T.peaks.end()) return it->second;
    auto p = std::make_shared<Peaks>();
    T.peaks[key] = p;
    T.pending.push_back({key, {path, stream}});
    return p;
}

void Pump() {
    if (T.busy || T.pending.empty()) return;
    if (T.worker.joinable()) T.worker.join();
    const auto job = T.pending.front();
    T.pending.pop_front();
    std::shared_ptr<Peaks> p = T.peaks[job.first];
    const std::string path = job.second.first;
    const int stream = job.second.second, bus = S.soundLayout == 1 ? 8 : 6;
    const std::string keyText = KeysFor(path);
    T.busy = true;
    T.worker = std::thread([p, path, stream, bus, keyText] {
        std::string err;
        std::vector<std::vector<float>> ch;
        if (IsDcpFolder(Utf8ToWide(path))) {
            DcpClip clip;
            KeySource key;
            if (!keyText.empty()) {
                const std::wstring w = Utf8ToWide(keyText);
                if (GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES) key.keyFile = w; else key.hex = keyText;
            }
            if (clip.Open(Utf8ToWide(path), key, err) && clip.CheckKeys(err)) {
                const int fps = std::max(1, clip.Info().frameRate), n = 16;
                const double seconds = (double)clip.Info().frames / fps;
                ch.assign(n, std::vector<float>((size_t)(seconds * kRate) + 1, 0.0f));
                std::vector<int32_t> pcm;
                for (int64_t f = 0; f < clip.Info().frames && !T.cancel; ++f) {
                    if (!clip.ReadSound(f, n, pcm, err)) break;
                    const size_t samples = pcm.size() / n;
                    for (size_t k = 0; k < samples; ++k) {
                        const size_t b = std::min(ch[0].size() - 1, (size_t)((f + (double)k / samples) / fps * kRate));
                        for (int c = 0; c < n; ++c) ch[(size_t)c][b] = std::max(ch[(size_t)c][b], (float)(std::llabs((int64_t)pcm[k * n + c]) / 2147483648.0));
                    }
                }
            }
        } else {
            ComputeChannelPeaks(path, stream, bus, kRate, ch, T.cancel, err);
        }
        p->ch = std::move(ch);
        p->err = err;
        p->ready = true;
        T.busy = false;
    });
}

// ---- filmstrips, on their own thread so the waveforms do not wait for them ----
void ThumbPixels(const DecodedPicture& p, int w, int h, std::vector<uint8_t>& out) {
    out.resize((size_t)w * h * 4);
    const int shift = std::max(0, p.bitDepth - 8);
    auto at = [&](int plane, int x, int y) {
        const uint8_t* row = p.data.data() + p.offset[plane] + (size_t)y * p.stride[plane];
        return p.bitDepth > 8 ? (int)((row[2 * x] | (row[2 * x + 1] << 8)) >> shift) : (int)row[x];
    };
    const float kr = p.bt709 ? 1.5748f : 1.402f, kb = p.bt709 ? 1.8556f : 1.772f;
    const float kgu = p.bt709 ? 0.1873f : 0.3441f, kgv = p.bt709 ? 0.4681f : 0.7141f;
    for (int y = 0; y < h; ++y) {
        const int sy = std::min(p.height - 1, (int)((y + 0.5f) * p.height / h));
        for (int x = 0; x < w; ++x) {
            const int sx = std::min(p.width - 1, (int)((x + 0.5f) * p.width / w));
            float l = (float)at(0, sx, sy);
            const int cx = std::min(p.chromaWidth - 1, sx >> p.chromaShiftX), cy = std::min(p.chromaHeight - 1, sy >> p.chromaShiftY);
            float u = (float)at(1, cx, cy) - 128.0f, v = (float)at(2, cx, cy) - 128.0f;
            if (!p.fullRange) { l = (l - 16.0f) * (255.0f / 219.0f); u *= 255.0f / 224.0f; v *= 255.0f / 224.0f; }
            uint8_t* o = &out[((size_t)y * w + x) * 4];
            o[0] = (uint8_t)std::clamp(l + kr * v, 0.0f, 255.0f);
            o[1] = (uint8_t)std::clamp(l - kgu * u - kgv * v, 0.0f, 255.0f);
            o[2] = (uint8_t)std::clamp(l + kb * u, 0.0f, 255.0f);
            o[3] = 255;
        }
    }
}

std::shared_ptr<Thumbs> ThumbsOf(const std::string& path) {
    const std::string key = IsDcpFolder(Utf8ToWide(path)) ? path + "\n" + KeysFor(path) : path;   // another key: read again
    auto it = T.thumbs.find(key);
    if (it != T.thumbs.end()) return it->second;
    auto p = std::make_shared<Thumbs>();
    T.thumbs[key] = p;
    T.thumbQueue.push_back(key);
    return p;
}

void PumpThumbs() {
    if (T.thumbBusy || T.thumbQueue.empty()) return;
    if (T.thumbWorker.joinable()) T.thumbWorker.join();
    const std::string key = T.thumbQueue.front(), path = key.substr(0, key.find('\n'));
    T.thumbQueue.pop_front();
    std::shared_ptr<Thumbs> p = T.thumbs[key];
    T.thumbBusy = true;
    const std::wstring dcpKeys = Utf8ToWide(KeysFor(path)), dcpOv = Utf8ToWide(S.dcpOv[0] ? S.dcpOv : S.playerOv);   // read here: the worker must not
    T.thumbWorker = std::thread([p, path, dcpKeys, dcpOv] {
        if (IsDcpFolder(Utf8ToWide(path))) {   // a DCP: its own frames, decoded small and on the CPU so the GPU is left alone
            DcpPlayer dcp;
            std::string derr;
            dcp.SetUseGpu(false);
            if (dcp.Open(Utf8ToWide(path), derr, dcpKeys, dcpOv) && dcp.Info().frames > 0) {
                const int64_t frames = dcp.Info().frames;
                p->duration = (double)frames / std::max(1, (int)dcp.Info().fps);
                p->total = kThumbs;
                PlayerFrame f;
                for (int i = 0; i < kThumbs && !T.cancel; ++i) {
                    if (!dcp.DecodeFrame((int64_t)((i + 0.5) * (double)frames / kThumbs), 3, f, derr) || f.w <= 0 || f.h <= 0) break;
                    if (i == 0) p->w = std::clamp(f.w * kThumbH / f.h, 24, 320);
                    std::vector<uint8_t>& out = p->items[(size_t)i].rgba;
                    out.resize((size_t)p->w * p->h * 4);
                    for (int y = 0; y < p->h; ++y)
                        for (int x = 0; x < p->w; ++x)
                            std::memcpy(&out[((size_t)y * p->w + x) * 4], &f.rgba[((size_t)(y * f.h / p->h) * f.w + x * f.w / p->w) * 4], 4);
                    p->count.store(i + 1, std::memory_order_release);
                }
            }
            T.thumbBusy = false;
            return;
        }
        MediaSource src;
        std::string err;
        if (src.Open(path, err) && src.HasVideo()) {
            src.DropSound();
            const double duration = src.IsStillImage() ? 0.0 : src.DurationSeconds();
            const int n = duration > 0 ? kThumbs : 1;
            p->duration = duration;
            p->total = n;
            double last = 0.0;
            for (int i = 0; i < n && !T.cancel; ++i) {
                const double t = duration * (i + 0.5) / n;
                if (t - last > 4.0) src.SeekTo(t);
                std::shared_ptr<const DecodedPicture> pic;
                if (!src.PictureAt(t, pic) || !pic || pic->width <= 0 || pic->height <= 0) break;
                last = t;
                if (i == 0) p->w = std::clamp(pic->width * kThumbH / pic->height, 24, 320);
                ThumbPixels(*pic, p->w, p->h, p->items[(size_t)i].rgba);
                p->count.store(i + 1, std::memory_order_release);
            }
        }
        T.thumbBusy = false;
    });
}

// The texture of the picture closest to `seconds` of the source, or null while there is none.
void* ThumbAt(Thumbs& p, double seconds) {
    const int n = p.count.load(std::memory_order_acquire);
    if (n <= 0) return nullptr;
    const int i = std::clamp(p.duration > 0 ? (int)(seconds / p.duration * p.total) : 0, 0, n - 1);
    Thumbs::One& one = p.items[(size_t)i];
    if (!one.tex && !one.rgba.empty()) one.tex = PreviewUpload(one.rgba.data(), p.w, p.h);
    return one.tex;
}

void LoadLook() {
    if (T.loaded) return;
    T.loaded = true;
    T.height = 160.0f;   // opens at its lowest; dragging the splitter makes it taller
    T.magnet = Settings().timelineMagnet;
    T.trackScale = Settings().timelineScalePct / 100.0f;
    std::istringstream in(Settings().timelineLanes);
    std::string part;
    while (std::getline(in, part, ';')) {
        const size_t eq = part.find('=');
        if (eq != std::string::npos) T.laneSize[part.substr(0, eq)] = std::clamp((float)std::atof(part.c_str() + eq + 1), 18.0f, 240.0f);
    }
}
void SaveLook() {
    Settings().timelineHeight = (int)T.height;
    Settings().timelineScalePct = (int)std::lround(T.trackScale * 100);
    std::string v;
    for (const auto& kv : T.laneSize) v += kv.first + "=" + std::to_string((int)kv.second) + ";";
    Settings().timelineLanes = v;
    SaveSettings();
}
void ScaleTracks(float factor) {
    const float next = std::clamp(T.trackScale * factor, 0.6f, 2.5f), real = next / T.trackScale;
    for (auto& kv : T.laneSize) kv.second = std::clamp(kv.second * real, 18.0f, 240.0f);
    T.trackScale = next;
    SaveLook();
}

void Shutdown() {
    T.cancel = true;
    if (T.worker.joinable()) T.worker.join();
    if (T.thumbWorker.joinable()) T.thumbWorker.join();
    for (auto& kv : T.thumbs)
        for (Thumbs::One& one : kv.second->items)
            if (one.tex) { PreviewRelease(one.tex); one.tex = nullptr; }
}

const std::vector<SrtCue>& Cues(const std::string& path) {
    auto it = T.cues.find(path);
    if (it != T.cues.end()) return it->second;
    std::vector<SrtCue> c;
    std::string err;
    if (!ParseSubtitleFile(Utf8ToWide(path), c, err)) c.clear();
    return T.cues[path] = std::move(c);
}

std::vector<double> ReelCutList() {
    std::vector<double> v;
    const char* p = S.reelCuts;
    while (*p) {
        char* e = nullptr;
        const double x = std::strtod(p, &e);
        if (e == p) { ++p; continue; }
        v.push_back(x);
        p = e;
    }
    return v;
}
void SetReelCuts(const std::vector<double>& v) {
    std::string s;
    for (double x : v) { char b[32]; std::snprintf(b, sizeof(b), "%s%.3f", s.empty() ? "" : ",", x); s += b; }
    CopyTo(S.reelCuts, sizeof(S.reelCuts), s);
}

// The DCP monitor shows the input itself: the timeline then moves the player, not the programme.
bool OnDcpPlayer() {
    return S.input[0] && S.player.IsOpen() && std::string(S.input) == S.playerDir && (S.monMode == 1 || S.dcpReadOnly);
}

// where the monitor is, in composition seconds
double Playhead(const std::vector<Clip>& clips) {
    if (OnDcpPlayer()) {
        const double t = (double)S.player.Position() / std::max(1, S.player.Info().fps);
        for (const Clip& c : clips)
            if (!c.ghost && c.index == 0) return c.ContentStart() + std::clamp(t - c.in, 0.0, (double)c.len);
    }
    for (const Clip& c : clips)
        if (!c.ghost && c.index == S.monClip) return c.ContentStart() + std::clamp(S.monPos - c.in, -c.timing.blackBefore, c.len + c.timing.blackAfter);
    return 0.0;
}
void Scrub(const std::vector<Clip>& clips, double t) {
    for (const Clip& c : clips)
        if (!c.ghost && t < c.End()) {
            if (c.index == 0 && OnDcpPlayer()) {
                const int rate = std::max(1, S.player.Info().fps);
                const double src = c.in + std::clamp(t - c.ContentStart(), 0.0, (double)c.len);
                S.monMode = 1;
                S.player.Seek(std::clamp<int64_t>((int64_t)std::llround(src * rate), 0, std::max<int64_t>(0, S.player.Info().frames - 1)));
                S.playerRequested = -1;
                return;
            }
            S.monMode = 0;
            S.monClip = c.index;
            const double src = c.in + std::clamp(t - c.ContentStart(), -c.timing.blackBefore, c.len + c.timing.blackAfter);
            if (MonitorPath() != S.monPath) { S.monPath = MonitorPath(); S.monSig.clear(); S.monImgW = S.monImgH = 0; }
            S.monPos = S.monFrom = src;
            S.monClock = std::chrono::steady_clock::now();
            return;
        }
}

ClipTiming& TimingOf(int index) { return index == 0 ? S.mainTiming : S.clips[(size_t)index - 1].timing; }
float& InOf(int index) { return index == 0 ? S.trimIn : S.clips[(size_t)index - 1].start; }
float& OutOf(int index) { return index == 0 ? S.trimOut : S.clips[(size_t)index - 1].end; }

// ---- independent tracks ----
int StreamOf(int index) {
    const MediaInfo& mi = index == 0 ? S.info : S.clips[(size_t)index - 1].info;
    const int track = index == 0 ? S.audioTrack : S.clips[(size_t)index - 1].audioTrack;
    return track > 0 && track <= (int)mi.audio.size() ? mi.audio[(size_t)track - 1].index : -1;
}
bool Seeded(int kind, const std::string& path) {
    for (const auto& k : S.seeded) if (k.first == kind && k.second == path) return S.freeTracks;
    return false;
}
void SeedSound(const std::vector<Clip>& clips, int index) {
    const ClipLook* look = index == 0 ? &S.mainLook : &S.clips[(size_t)index - 1].look;
    for (const Clip& c : clips)
        if (c.index == index && c.len > 0) {
            TrackSeg g;
            g.kind = kSegSound; g.path = c.path; g.stream = StreamOf(index);
            g.at = c.ContentStart(); g.in = c.in; g.len = c.len;
            g.gainDb = look->use ? look->gainDb - S.gain : 0.0;
            S.segs.push_back(g);
        }
}
// The pieces of a subtitle or caption file, as it shows while linked: offset folded into the start inside the file.
void SeedCues(const std::vector<Clip>& clips, int kind, const std::string& path, double offset, bool everyInput) {
    if (path.empty() || Seeded(kind, path)) return;
    for (const Clip& c : clips) {
        double shift = offset;
        if (everyInput) { if (c.path != std::string(S.input)) continue; }
        else if (c.index != 0) {
            const State::ClipUi& u = S.clips[(size_t)c.index - 1];
            if (!(u.joined && u.path == std::string(S.input))) {
                if ((kind == kSegCc ? u.capFile : u.subFile) != path) continue;
                shift = u.subOffset;
            }
        }
        TrackSeg g;
        g.kind = kind; g.path = path; g.at = c.ContentStart(); g.in = c.in - shift; g.len = c.len;
        if (g.in < 0) { g.at -= g.in; g.len += g.in; g.in = 0; }
        if (g.len > 0) S.segs.push_back(g);
    }
    S.seeded.push_back({kind, path});
}
// Is this piece's file still the one of its track?
bool StillUsed(int kind, const std::string& path) {
    if (kind == kSegSound) return true;
    if (kind == kSegStem) { for (const State::StemUi& st : S.stems) if (path == st.path) return true; return false; }
    if (kind == kSegSub) return S.subMode == 1 && path == S.subtitle;
    if (kind == kSegCc) return S.ccMode == 1 && path == S.cc;
    for (const State::SubExtraUi& x : kind == kSegSubExtra ? S.subExtra : S.ccExtra) if (path == x.path) return true;
    return false;
}
void Relink() {
    S.freeTracks = false;
    S.segs.clear();
    S.seeded.clear();
    for (State::ClipUi& c : S.clips) c.seeded = false;
    T.selSeg = -1;
}
// Keeps the independent tracks in step with the rest of the project: a file added later gets its pieces, a removed one
// loses them, and another main file starts over, linked.
void SyncTracks() {
    if (!S.freeTracks) return;
    if (!Seeded(kSegSound, S.input)) { Relink(); return; }
    double total = 0.0;
    const std::vector<Clip> clips = Layout(total);
    for (size_t i = 0; i < S.clips.size(); ++i)
        if (!S.clips[i].seeded) { SeedSound(clips, (int)i + 1); S.clips[i].seeded = true; }
    for (size_t i = S.segs.size(); i-- > 0;)
        if (!StillUsed(S.segs[i].kind, S.segs[i].path)) { S.segs.erase(S.segs.begin() + (std::ptrdiff_t)i); T.selSeg = -1; }
    for (size_t i = S.seeded.size(); i-- > 0;)
        if (!StillUsed(S.seeded[i].first, S.seeded[i].second)) S.seeded.erase(S.seeded.begin() + (std::ptrdiff_t)i);
    for (const State::StemUi& st : S.stems) {
        if (!st.path[0]) continue;
        if (!Seeded(kSegStem, st.path)) {
            for (const Clip& c : clips)
                if (c.stems && c.len > 0) {
                    TrackSeg g;
                    g.kind = kSegStem; g.channel = st.ch; g.path = st.path; g.at = c.ContentStart(); g.in = c.in; g.len = c.len;
                    S.segs.push_back(g);
                }
            S.seeded.push_back({kSegStem, st.path});
        }
        bool there = false;   // the file moved to another channel: its pieces follow
        for (const State::StemUi& o : S.stems) for (const TrackSeg& g : S.segs) there = there || (g.kind == kSegStem && g.path == st.path && &o == &st && g.channel == st.ch);
        if (!there) {
            for (TrackSeg& g : S.segs) {
                if (g.kind != kSegStem || g.path != st.path) continue;
                bool owned = false;
                for (const State::StemUi& o : S.stems) owned = owned || (g.path == o.path && g.channel == o.ch);
                if (!owned) g.channel = st.ch;
            }
        }
    }
    if (S.subMode == 1 && !S.burn) SeedCues(clips, kSegSub, S.subtitle, S.subOffset, false);
    if (S.ccMode == 1) SeedCues(clips, kSegCc, S.cc, S.subOffset, false);
    for (const State::SubExtraUi& x : S.subExtra) SeedCues(clips, kSegSubExtra, x.path, x.offset, true);
    for (const State::SubExtraUi& x : S.ccExtra) SeedCues(clips, kSegCcExtra, x.path, x.offset, true);
}
void Unlink() {
    double total = 0.0;
    const std::vector<Clip> clips = Layout(total);
    S.freeTracks = true;
    S.segs.clear();
    S.seeded.assign(1, {kSegSound, std::string(S.input)});
    SeedSound(clips, 0);
    for (size_t i = 0; i < S.clips.size(); ++i) { SeedSound(clips, (int)i + 1); S.clips[i].seeded = true; }
    SyncTracks();
}
bool SameTrack(const TrackSeg& a, const TrackSeg& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == kSegSound) return true;
    if (a.kind == kSegStem) return a.channel == b.channel;
    return a.path == b.path;
}
bool CanSplitSeg(double t) {
    return T.selSeg >= 0 && T.selSeg < (int)S.segs.size() && t >= S.segs[(size_t)T.selSeg].at + 0.1 && t <= S.segs[(size_t)T.selSeg].at + S.segs[(size_t)T.selSeg].len - 0.1;
}
void SplitSeg(double t) {
    if (!CanSplitSeg(t)) return;
    Remember();
    TrackSeg second = S.segs[(size_t)T.selSeg];
    const double off = t - second.at;
    second.at = t; second.in += off; second.len -= off;
    S.segs[(size_t)T.selSeg].len = off;
    S.segs.push_back(second);
    T.selSeg = (int)S.segs.size() - 1;
}
// The offset of the main subtitle file over the monitor's clip at that source time; false: no piece shows there.
bool SubtitleShift(double sourceTime, double& shift) {
    if (!Seeded(kSegSub, S.subtitle)) return true;
    double total = 0.0;
    for (const Clip& c : Layout(total)) {
        if (c.ghost || c.index != S.monClip) continue;
        const double programme = c.ContentStart() + (sourceTime - c.in);
        for (const TrackSeg& g : S.segs)
            if (g.kind == kSegSub && programme >= g.at && programme < g.at + g.len) { shift = g.at - g.in - c.ContentStart() + c.in; return true; }
    }
    return false;
}

// The clip under composition time t where it can be cut or trimmed, with the source time of the cut.
const Clip* CutAt(const std::vector<Clip>& clips, double t, double& source) {
    for (const Clip& c : clips)
        if (!c.ghost && t >= c.ContentStart() + 0.1 && t <= c.ContentStart() + c.len - 0.1) {
            const int repeat = c.index == 0 ? S.repeat : S.clips[(size_t)c.index - 1].repeat;
            if (repeat > 1) return nullptr;
            source = c.in + (t - c.ContentStart());
            return &c;
        }
    return nullptr;
}

// Cuts the clip in two at composition time t: the second piece becomes a clip of its own right after it.
void SplitAt(const std::vector<Clip>& clips, double t) {
    double src = 0.0;
    const Clip* c = CutAt(clips, t, src);
    if (!c) return;
    Remember();
    State::ClipUi second;
    if (c->index == 0) {
        second.path = S.input;
        second.info = S.info;
        second.audioTrack = S.audioTrack;
        second.look = S.mainLook;
        CopyTo(second.lookFilter, sizeof(second.lookFilter), std::string(S.mainFilter));
        second.timing = S.mainTiming;
        second.joined = true;
        second.seeded = S.freeTracks;
    } else second = S.clips[(size_t)c->index - 1];
    second.end = OutOf(c->index);
    second.start = (float)src;
    second.timing.fadeIn = second.timing.blackBefore = 0;
    second.repeat = 1;
    OutOf(c->index) = (float)src;
    TimingOf(c->index).fadeOut = TimingOf(c->index).blackAfter = 0;
    S.clips.insert(S.clips.begin() + c->index, second);
    T.selClip = c->index + 1;
    if (S.monClip > c->index) ++S.monClip;
}

// An empty track was clicked: ask for its file.
void AddToTrack(const std::string& what) {
    std::string p;
    const bool sound = what == "hi" || what == "vi" || what == "sign";
    if (!(sound ? BrowseInputFile(p) : BrowseSubtitle(p))) return;
    Remember();
    if (what == "hi" || what == "vi") {
        State::StemUi st{};
        CopyTo(st.path, sizeof(st.path), p);
        st.ch = what == "hi" ? kDcpHi : kDcpVi;
        S.stems.push_back(st);
    } else if (what == "sign") CopyTo(S.signVideo, sizeof(S.signVideo), p);
    else if (what == "sub") { CopyTo(S.subtitle, sizeof(S.subtitle), p); S.subMode = 1; }
    else if (what == "cc") { CopyTo(S.cc, sizeof(S.cc), p); S.ccMode = 1; }
    else {
        State::SubExtraUi x{};
        CopyTo(x.lang, sizeof(x.lang), std::string("en"));
        CopyTo(x.path, sizeof(x.path), p);
        (what == "vf" ? S.subExtra : S.ccExtra).push_back(x);
    }
}

} // namespace tl

namespace tl {
// The sound of the programme as pieces placed on it: the free tracks, or what follows each clip and the stems.
std::vector<TrackSeg> SoundPieces() {
    std::vector<TrackSeg> out;
    if (S.freeTracks) {
        for (const TrackSeg& g : S.segs) if (g.kind == kSegSound || g.kind == kSegStem) out.push_back(g);
        return out;
    }
    double total = 0.0;
    const std::vector<Clip> clips = Layout(total);
    for (const Clip& c : clips) {
        if (c.len <= 0) continue;
        const ClipLook& look = c.index == 0 ? S.mainLook : S.clips[(size_t)c.index - 1].look;
        TrackSeg g;
        g.kind = kSegSound; g.path = c.path; g.stream = StreamOf(c.index);
        g.at = c.ContentStart(); g.in = c.in; g.len = c.len;
        g.gainDb = look.use ? look.gainDb - S.gain : 0.0;
        out.push_back(g);
        if (c.stems)
            for (const State::StemUi& st : S.stems) {
                if (!st.path[0]) continue;
                TrackSeg h;
                h.kind = kSegStem; h.channel = st.ch; h.path = st.path; h.at = g.at; h.in = g.in; h.len = g.len;
                out.push_back(h);
            }
    }
    return out;
}

void Unfold() { T.open = true; }

// Takes the playhead to a moment of the programme and brings it into view.
void Reveal(double t) {
    double total = 0.0;
    Scrub(Layout(total), t);
    T.reveal = t;
    T.open = true;
}

// Programme (DCP) seconds under the playhead, for the fields that can take it.
double HeadTime() {
    if (!S.input[0]) return 0.0;
    double total = 0.0;
    const std::vector<Clip> clips = Layout(total);
    return std::max(0.0, Playhead(clips));
}
}

void DrawTimelineDock(float height) {
    using namespace tl;
    const float s = fl::Scale();
    const bool running = S.job.State() == JobState::Running;
#ifndef WINDCP_PLAYER
    const bool verifying = VerifyChecking();
#else
    const bool verifying = false;
#endif
    const bool busy = running || verifying || T.locked || S.dcpReadOnly;   // nothing on the tracks can be changed
    const double fps = (double)kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)];
    auto snap = [fps](double t) { return std::round(t * fps) / fps; };
    auto col = [](ImVec4 c, float a = 1.0f) { c.w *= a; return ImGui::ColorConvertFloat4ToU32(c); };
    auto rgb = [](ImVec4 c, float a = 1.0f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, a)); };
    auto code = [fps](double t) { return Timecode((int64_t)std::llround(std::max(0.0, t) * fps), (int)fps); };
    // the panel is dark in both themes, so what is written on it does not follow the theme's text colours
    const ImU32 ink = IM_COL32(242, 242, 246, 255), inkDim = IM_COL32(190, 190, 200, 255), inkFaint = IM_COL32(138, 138, 150, 255);
    LoadLook();
    double total = 0.0;
    SyncTracks();
    std::vector<Clip> clips = Layout(total);
    if (T.drag == Drag::TrimIn && T.magnet) {
        const double shift = InOf(T.dragIndex) - T.dragStartValue;
        for (Clip& c : clips)
            if (c.index >= T.dragIndex) c.start += shift;
    }
    // A conversion starts from the top of the tracks and from zero, and the playhead then follows the frames written.
    static bool wasRunning = false;
    if (running && !wasRunning) {
        Scrub(clips, 0.0);
        T.open = true;
        T.scroll = 0.0;
        T.toTop = true;
    }
    wasRunning = running;
#ifndef WINDCP_PLAYER
    // verifying a DCP that is not the one on the tracks: the playhead crosses them as the check advances
    const double swept = verifying && !OnDcpPlayer() ? total * VerifyFraction() : -1.0;
#else
    const double swept = -1.0;
#endif
    const double head = swept >= 0 ? swept : !running ? Playhead(clips)
                      : S.job.Stage() == 3 ? total * S.job.VerifyFraction()   // the check of the DCP goes over it once more
                      : S.job.FramesTotal() > 0 ? total * std::clamp((double)S.job.FramesDone() / (double)S.job.FramesTotal(), 0.0, 1.0) : 0.0;

    ImGui::BeginChild("timelinedock", ImVec2(0, height), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::Indent(12 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6 * s);

    // ---- toolbar ----
    const float btn = ImGui::GetFrameHeight() + 2 * s;
    auto tool = [&](const char* icon, const char* id, const char* tip, bool enabled = true) {
        ImGui::BeginDisabled(!enabled);
        const bool hit = fl::SubtleButton((std::string(icon) + "##" + id).c_str(), ImVec2(btn, btn));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
        return hit;
    };
    const float rowY = ImGui::GetCursorPosY();
    if (tool(T.open ? "\xEE\x9C\x8D" : "\xEE\x9D\xAC", "tltoggle", tr("Plegar o desplegar", "Collapse or expand"))) T.open = !T.open;
    ImGui::SameLine(0, 4 * s);
    ImGui::AlignTextToFramePadding();
    if (ImGui::GetWindowWidth() >= ImGui::CalcTextSize(tr("Línea de tiempo", "Timeline")).x + 700 * s)   // the chevron is enough when narrow
        ImGui::TextColored(fl::T.text, "%s", tr("Línea de tiempo", "Timeline"));
    else
        ImGui::Dummy(ImVec2(0, 0));
    if (T.open && total > 0) {
        ImGui::SameLine(0, 14 * s);
        if (tool("\xEE\x9E\xA7", "tlundo", tr("Deshacer (Ctrl+Z)", "Undo (Ctrl+Z)"), !T.undo.empty() && !busy)) Undo();
        ImGui::SameLine(0, 2 * s);
        if (tool("\xEE\x9F\x81", "tlmark", tr("Marca en el cursor (FFOC, se cambia con clic derecho)", "Marker at the playhead (FFOC, right click to change)"), !busy)) {
            Remember();
            S.markers.push_back({8, (float)head});
        }
        ImGui::SameLine(0, 2 * s);
        if (tool("\xEE\xA2\xB2", "tlcut", tr("Cortar bobina en el cursor", "Cut a reel at the playhead"), !busy && head > 0.5 && head < total - 0.5)) {
            Remember();
            std::vector<double> v = S.reelMode == 2 ? ReelCutList() : std::vector<double>();
            v.push_back(head);
            std::sort(v.begin(), v.end());
            SetReelCuts(v);
            S.reelMode = 2;
        }

        ImGui::SameLine(0, 2 * s);
        {
            const bool on = T.locked || S.dcpReadOnly;
            if (on) ImGui::PushStyleColor(ImGuiCol_Text, fl::T.warning);
            if (tool(on ? "\xEE\x9C\xAE" : "\xEE\x9E\x85", "tllock",
                     S.dcpReadOnly ? tr("Solo modo lectura: el DCP se abrió desde el monitor. Para editar, impórtelo desde Archivo de entrada (Origen).",
                                        "Read only: the DCP was opened from the monitor. To edit, import it from Input file (Source).")
                     : T.locked ? tr("Línea de tiempo bloqueada. Clic: desbloquear", "Timeline locked. Click: unlock")
                                : tr("Bloquear la línea de tiempo: evita mover o cortar sin querer", "Lock the timeline: nothing moves or gets cut by accident"),
                     !S.dcpReadOnly))
                T.locked = !T.locked;
            if (on) ImGui::PopStyleColor();
        }
        ImGui::SameLine(0, 2 * s);
        {
            const bool on = T.meters;
            if (tool(" ", "tlmeters", tr("Vúmetros a la derecha de las pistas", "Meters at the right of the tracks"))) T.meters = !T.meters;
            // a digital level meter: columns of lit segments
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(), m((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const ImU32 ink = ImGui::ColorConvertFloat4ToU32(on ? fl::T.accent : fl::T.text);
            const int lit[3] = {4, 6, 3};
            for (int col = 0; col < 3; ++col)
                for (int seg = 0; seg < 6; ++seg) {
                    const float x = m.x + (col - 1) * 6 * s - 2 * s, y = m.y + 9 * s - (seg + 1) * 3 * s;
                    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, y + 1 * s), ImVec2(x + 4 * s, y + 3 * s), seg < lit[col] ? ink : (ink & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 60));
                }
        }
        ImGui::SameLine(0, 2 * s);
        {
            const bool on = g_mixerOpen;
            if (tool(" ", "tlmixer", tr("Mezclador de audio: un fader por canal y maestro", "Audio mixer: a fader per channel and a master"))) g_mixerOpen = !g_mixerOpen;
            // upright faders, as on a mixing desk
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(), m((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const ImU32 ink = ImGui::ColorConvertFloat4ToU32(on ? fl::T.accent : fl::T.text);
            const float knob[3] = {-4.0f, 3.0f, -1.0f};
            for (int col = 0; col < 3; ++col) {
                const float x = m.x + (col - 1) * 7 * s, y = m.y + knob[col] * s;
                ImGui::GetWindowDrawList()->AddLine(ImVec2(x, m.y - 9 * s), ImVec2(x, m.y + 9 * s), ink, 1.3f * s);
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x - 3 * s, y - 2 * s), ImVec2(x + 3 * s, y + 2 * s), ink, 1 * s);
            }
        }

        // magnet and linking
        auto chip = [&](const char* label, bool on, bool enabled, const char* tip) {
            ImGui::SameLine(0, 6 * s);
            ImGui::BeginDisabled(!enabled);
            if (on) ImGui::PushStyleColor(ImGuiCol_Text, fl::T.accent);
            const bool hit = fl::SubtleButton(label, ImVec2(ImGui::CalcTextSize(label, nullptr, true).x + 16 * s, btn));
            if (on) ImGui::PopStyleColor();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
            return hit;
        };
        auto magnetButton = [&](const char* tip) {
            ImGui::SameLine(0, 6 * s);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool hit = fl::SubtleButton("##tlmagnet", ImVec2(btn, btn));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            ImDrawList* d = ImGui::GetWindowDrawList();
            const ImU32 ink2 = col(T.magnet ? fl::T.accent : fl::T.textDim);
            if (T.magnet) d->AddRectFilled(p, ImVec2(p.x + btn, p.y + btn), col(fl::T.accent, 0.18f), 6 * s);
            const ImVec2 c(p.x + btn * 0.5f, p.y + btn * 0.52f);
            const float r = 5.5f * s, thick = 3.4f * s, up = c.y - 7.0f * s;
            d->PathLineTo(ImVec2(c.x - r, up));
            d->PathArcTo(c, r, 3.14159265f, 0.0f, 16);
            d->PathLineTo(ImVec2(c.x + r, up));
            d->PathStroke(ink2, 0, thick);
            for (float side : {-r, r})   // the two poles
                d->AddLine(ImVec2(c.x + side - thick * 0.7f, up + 3.2f * s), ImVec2(c.x + side + thick * 0.7f, up + 3.2f * s), IM_COL32(32, 32, 32, 255), 1.3f * s);
            return hit;
        };
        if (magnetButton(T.magnet ? tr("Imán activado: los clips van siempre juntos.\nClic: permitir huecos (negro y silencio en el DCP)", "Magnet on: clips always stay together.\nClick: allow gaps (black and silence in the DCP)")
                          : tr("Imán desactivado: recortar o mover deja huecos (negro y silencio en el DCP).\nClic: volver a juntar los cambios siguientes (para reordenar clips)", "Magnet off: trimming or moving leaves gaps (black and silence in the DCP).\nClick: keep later edits together again (to reorder clips)")) && !busy) {
            T.magnet = !T.magnet;
            Settings().timelineMagnet = T.magnet;
            SaveSettings();
        }
        bool hasDcp = IsDcpFolder(Utf8ToWide(S.input));
        for (const State::ClipUi& c : S.clips) hasDcp = hasDcp || IsDcpFolder(Utf8ToWide(c.path));
        if (chip(S.freeTracks ? tr("Pistas sueltas##tllink", "Unlinked##tllink") : tr("Enlazadas##tllink", "Linked##tllink"), S.freeTracks, !busy && !hasDcp,
                 hasDcp ? tr("Con un DCP como contenido, su sonido sigue a la imagen", "With a DCP as content, its sound follows the picture")
                        : S.freeTracks ? tr("Sonido y subtítulos se cortan y mueven por separado.\nClic: volver a enlazarlos a la imagen (se pierden sus cortes)", "Sound and subtitles are cut and moved on their own.\nClick: link them to the picture again (their cuts are lost)")
                                       : tr("Sonido y subtítulos siguen a la imagen.\nClic: desenlazarlos para cortarlos y moverlos por separado", "Sound and subtitles follow the picture.\nClick: unlink them to cut and move them on their own"))) {
            Remember();
            if (S.freeTracks) Relink(); else Unlink();
        }

        // timecode, in a pill in the middle
        const std::string now = code(head), all = "/  " + code(total);
        ImGui::PushFont(fl::fontSubtitle);
        const ImVec2 nowSize = ImGui::CalcTextSize(now.c_str());
        ImGui::PopFont();
        const ImVec2 allSize = ImGui::CalcTextSize(all.c_str());
        float pill = nowSize.x + allSize.x + 36 * s, rightW = btn * 6 + 150 * s;
        const float fullRow = ImGui::GetWindowWidth() - 24 * s;
        ImGui::SameLine();
        const float minX = ImGui::GetCursorPosX() + 8 * s;
        // a narrow window drops, in this order: the total, the zoom slider, the height and zoom buttons (the wheel does
        // the same) and at last the timecode
        const float fullPill = pill;
        bool showTotal = true, showSlider = true, showHeights = true, showZoom = true, showPill = true;
        auto rightNeed = [&] { return btn * 2 + 8 * s + (showHeights ? btn * 2 + 14 * s : 0.0f) + (showZoom ? btn * 2 + 4 * s : 0.0f) + (showSlider ? 106 * s : 0.0f); };
        auto need = [&] { pill = !showPill ? 0.0f : showTotal ? fullPill : nowSize.x + 28 * s; return pill + rightNeed() + 8 * s; };
        for (bool* drop : {&showTotal, &showSlider, &showHeights, &showZoom, &showPill}) {
            if (minX + need() <= fullRow) break;
            *drop = false;
        }
        need();
        rightW = rightNeed();
        const float pillX = std::max(minX, std::min(12 * s + (fullRow - pill) * 0.5f, fullRow - rightW - pill));
        ImGui::SetCursorPos(ImVec2(pillX, rowY));
        if (showPill) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImDrawList* d = ImGui::GetWindowDrawList();
            d->AddRectFilled(p, ImVec2(p.x + pill, p.y + btn), IM_COL32(26, 26, 26, 255), btn * 0.5f);
            d->AddRect(p, ImVec2(p.x + pill, p.y + btn), col(fl::T.stroke), btn * 0.5f);
            ImGui::PushFont(fl::fontSubtitle);
            d->AddText(ImVec2(p.x + 14 * s, p.y + (btn - nowSize.y) * 0.5f), col(fl::T.accent), now.c_str());
            ImGui::PopFont();
            if (showTotal) d->AddText(ImVec2(p.x + 22 * s + nowSize.x, p.y + (btn - allSize.y) * 0.5f), inkFaint, all.c_str());
            ImGui::Dummy(ImVec2(pill, btn));
        }

        // right side: track height and zoom
        ImGui::SameLine();
        ImGui::SetCursorPos(ImVec2(std::max(ImGui::GetCursorPosX() + 8 * s, 12 * s + fullRow - rightW), rowY));
        if (showHeights) {
            if (tool("\xEE\x9C\xB8", "tlshort", tr("Pistas más bajas (Alt+rueda)", "Shorter tracks (Alt+wheel)"), T.trackScale > 0.61f)) ScaleTracks(1.0f / 1.2f);
            ImGui::SameLine(0, 2 * s);
            if (tool("\xEE\x9C\x90", "tltall", tr("Pistas más altas (Alt+rueda)", "Taller tracks (Alt+wheel)"), T.trackScale < 2.49f)) ScaleTracks(1.2f);
            ImGui::SameLine(0, 12 * s);
        }
        const double viewW = std::max(100.0f, ImGui::GetWindowWidth() - 24 * s - 172 * s - (T.meters ? (float)(MeterChannels(S.soundLayout == 1).size() + 2) * 28.0f * s : 0.0f));
        const double fit = viewW / std::max(total, 0.001) * 0.98, maxPps = std::max(fit * 1.01, 1200.0 * s);
        const double current = T.pps > 0 ? T.pps : fit;
        float z = (float)(std::log(current / fit) / std::log(maxPps / fit));
        auto zoomTo = [&](float v) {
            v = std::clamp(v, 0.0f, 1.0f);
            const double next = fit * std::pow(maxPps / fit, (double)v);
            const double centre = T.scroll + viewW * 0.5 / current;
            T.pps = v <= 0.001f ? 0 : next;
            T.scroll = std::max(0.0, std::min(centre - viewW * 0.5 / next, total - viewW / next));
        };
        if (showZoom && tool("\xEE\x9C\x9F", "tlzout", tr("Alejar", "Zoom out"), z > 0.001f)) zoomTo(z - 0.12f);
        if (showZoom) ImGui::SameLine(0, 2 * s);
        if (showSlider) {   // a thin slider with a round grab
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = 100 * s, mid = p.y + btn * 0.5f;
            ImGui::InvisibleButton("##tlzoom", ImVec2(w, btn));
            if (ImGui::IsItemActive()) { zoomTo((ImGui::GetIO().MousePos.x - p.x) / w); z = std::clamp((ImGui::GetIO().MousePos.x - p.x) / w, 0.0f, 1.0f); }
            ImDrawList* d = ImGui::GetWindowDrawList();
            d->AddRectFilled(ImVec2(p.x, mid - 2 * s), ImVec2(p.x + w, mid + 2 * s), fl::T.dark ? IM_COL32(255, 255, 255, 34) : IM_COL32(0, 0, 0, 40), 2 * s);
            d->AddRectFilled(ImVec2(p.x, mid - 2 * s), ImVec2(p.x + w * z, mid + 2 * s), col(fl::T.accent), 2 * s);
            d->AddCircleFilled(ImVec2(p.x + w * z, mid), (ImGui::IsItemHovered() || ImGui::IsItemActive() ? 7.0f : 6.0f) * s, fl::T.dark ? IM_COL32(245, 245, 248, 255) : col(fl::T.accent));
        }
        if (showSlider) ImGui::SameLine(0, 2 * s);
        if (showZoom) {
            if (tool("\xEE\xA2\xA3", "tlzin", tr("Acercar", "Zoom in"), z < 0.999f)) zoomTo(z + 0.12f);
            ImGui::SameLine(0, 2 * s);
        }
        if (ImGui::GetContentRegionAvail().x >= btn) {   // very large text on a narrow window: it goes too
            if (tool("\xEE\xA6\xA6", "tlfit", tr("Ver todo", "Fit all"))) { T.pps = 0; T.scroll = 0; }
            ImGui::SameLine(0, 2 * s);
        }
        if (ImGui::GetContentRegionAvail().x >= btn)   // the last thing to go when the text is very large
            tool(ICON_INFO, "tlhelp", tr("Arrastre los bordes de un clip: recorte (con Ctrl: negro antes / después)\nPuntos blancos de arriba: fundidos\nArrastre un clip añadido: cambiar el orden\nArrastre subtítulos, marcas y cortes de bobina\nBorde inferior del nombre de una pista: su altura (doble clic: la de siempre)\nCtrl+rueda: zoom · Alt+rueda: altura · Mayús+rueda o botón central: desplazar\nClic derecho: marcas, bobinas y acciones del clip · Ctrl+Z: deshacer\nEspacio: reproducir / pausa · S: cortar · flechas: fotograma (Mayús: segundo) · arriba/abajo: corte anterior/siguiente",
                                     "Drag the edges of a clip: trim (with Ctrl: black before / after)\nWhite dots on top: fades\nDrag an added clip: change the order\nDrag subtitles, markers and reel cuts\nBottom edge of a track name: its height (double click: default)\nCtrl+wheel: zoom · Alt+wheel: height · Shift+wheel or middle button: pan\nRight click: markers, reels and clip actions · Ctrl+Z: undo\nSpace: play / pause · S: cut · arrows: frame (Shift: second) · up/down: previous / next cut"));
        else ImGui::NewLine();
    }
    ImGui::PopStyleVar();
    if (!T.open) { ImGui::Unindent(12 * s); ImGui::EndChild(); return; }
    if (total <= 0) {
        const ImVec2 p = ImGui::GetCursorScreenPos(), size(ImGui::GetContentRegionAvail().x - 12 * s, std::max(60.0f * s, ImGui::GetContentRegionAvail().y - 8 * s));
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), IM_COL32(26, 26, 26, 255), 10 * s);
        const char* msg = tr("Elija un archivo de entrada para ver sus pistas aquí", "Choose an input file to see its tracks here");
        const ImVec2 m = ImGui::CalcTextSize(msg);
        d->AddText(ImVec2(p.x + (size.x - m.x) * 0.5f, p.y + (size.y - m.y) * 0.5f), inkDim, msg);
        ImGui::Unindent(12 * s);
        ImGui::EndChild();
        return;
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(IM_COL32(26, 26, 26, 255)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10 * s);
    const bool sevenTracks = S.soundLayout == 1;
    const float meterW = T.meters ? std::min((float)(MeterChannels(sevenTracks).size() + 2) * 28.0f * s, ImGui::GetContentRegionAvail().x * 0.3f) : 0.0f;
    const ImVec2 meterAt(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - 12 * s - meterW, ImGui::GetCursorScreenPos().y);
    const float meterH = ImGui::GetContentRegionAvail().y - 4 * s;
    const ImVec2 bodyAt = ImGui::GetCursorScreenPos();
    if (T.meters) {
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(meterAt, ImVec2(meterAt.x + meterW, meterAt.y + meterH), IM_COL32(38, 38, 38, 255), 10 * s);
        ImGui::SetCursorScreenPos(ImVec2(meterAt.x + 6 * s, meterAt.y + 8 * s));
        DrawMeterBank(d, ImGui::GetCursorScreenPos(), ImVec2(meterW - 12 * s, meterH - 16 * s), sevenTracks, "##tlmeterbank");
        ImGui::SetCursorScreenPos(bodyAt);
    }
    ImGui::BeginChild("tlbody", ImVec2(ImGui::GetContentRegionAvail().x - 12 * s - (T.meters ? meterW + 6 * s : 0.0f), meterH), false, ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float headW = std::max(172 * s, ImGui::CalcTextSize("VI-N  \xC2\xB7 STEM").x + ImGui::CalcTextSize("-00.0 dB").x + 124 * s), rulerH = 50 * s, gap = 4 * s, round = 7 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float viewTop = ImGui::GetWindowPos().y, viewBottom = viewTop + ImGui::GetWindowHeight();
    const float fullW = ImGui::GetContentRegionAvail().x, x0 = o.x + headW + 6 * s, w = std::max(50.0f, fullW - headW - 12 * s);
    const double fitPps = w / std::max(total, 0.001) * 0.98;
    double pps = T.pps > 0 ? T.pps : fitPps;
    if (T.pps <= 0) T.scroll = 0;
    else if (T.reveal >= 0 && (T.reveal < T.scroll || T.reveal > T.scroll + w / pps * 0.9)) T.scroll = std::max(0.0, T.reveal - w / pps * 0.2);
    T.reveal = -1.0;
    if (T.toTop) { ImGui::SetScrollY(0.0f); T.toTop = false; }
    T.scroll = std::clamp(T.scroll, 0.0, std::max(0.0, total - w / pps * 0.5));
    if ((running || verifying || S.monPlaying || (OnDcpPlayer() && S.player.Playing())) && T.pps > 0 && (head < T.scroll || head > T.scroll + w / pps * 0.97)) T.scroll = std::max(0.0, head - w / pps * 0.08);   // follow the playhead
    auto X = [&](double t) { return x0 + (float)((t - T.scroll) * pps); };
    auto Tm = [&](float x) { return T.scroll + (x - x0) / pps; };
    std::vector<Hit> hits;
    float y = o.y + rulerH + gap;

    // height of a track: the one dragged by hand, else the default for its kind
    auto tall = [&](const std::string& key, float normal) {
        auto it = T.laneSize.find(key);
        return (it != T.laneSize.end() ? it->second : normal * T.trackScale) * s;
    };
    struct Row { float y, h; };
    // background of a track and its header card
    float headRoom = 30 * s;   // left free at the right of a track head, for its buttons
    auto lane = [&](const std::string& key, const char* icon, const std::string& name, const std::string& detail, ImU32 detailColour, ImVec4 tint, float h) {
        const Row r{y, h};
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + w, y + h), IM_COL32(34, 34, 34, 255), round);
        const ImVec2 a(o.x + 4 * s, y), b(x0 - 12 * s, y + h);
        dl->AddRectFilled(a, b, IM_COL32(44, 44, 44, 255), round);
        dl->AddRectFilled(a, ImVec2(a.x + 4 * s, b.y), rgb(tint), round, ImDrawFlags_RoundCornersLeft);
        const float line = ImGui::GetTextLineHeight();
        const bool two = !detail.empty() && h >= line * 2 + 6 * s;
        const float ty = y + (h - (two ? line * 2 + 2 * s : line)) * 0.5f;
        dl->PushClipRect(a, ImVec2(b.x - headRoom, b.y), true);
        dl->AddText(ImVec2(a.x + 12 * s, ty), rgb(tint), icon);
        dl->AddText(ImVec2(a.x + 34 * s, ty), ink, name.c_str());
        if (two) dl->AddText(ImVec2(a.x + 34 * s, ty + line + 2 * s), detailColour, detail.c_str());
        else if (!detail.empty()) dl->AddText(ImVec2(std::max(a.x + 74 * s, a.x + 42 * s + ImGui::CalcTextSize(name.c_str()).x), ty), detailColour, detail.c_str());
        dl->PopClipRect();
        hits.push_back({ImVec2(a.x, b.y - 4 * s), ImVec2(b.x, b.y + gap), Drag::LaneSize, (int)(h / s), key});
        y += h + gap;
        return r;
    };

    ImGui::PushFont(fl::fontSmall);

    // ---- picture ----
    {
        const Row r = lane("video", ICON_VIDEO, tr("Vídeo", "Video"), std::to_string(S.info.width) + "x" + std::to_string(S.info.height), inkFaint, fl::T.accent, tall("video", 68));
        const float top = r.y, bottom = r.y + r.h, bar = std::min(20 * s, r.h * 0.4f);
        dl->PushClipRect(ImVec2(x0, top), ImVec2(x0 + w, bottom), true);
        for (const Clip& c : clips) {
            const float a = X(c.start), ca = X(c.ContentStart()), cb = X(c.ContentStart() + c.len), b = X(c.End());
            if (b < x0 || a > x0 + w) continue;
            const bool selected = c.index == T.selClip && !c.ghost;
            const float alpha = c.ghost ? 0.4f : 1.0f;
            // black before and after, hatched
            const float spans[2][2] = {{a, ca}, {cb, b}};
            for (const auto& span : spans) {
                if (span[1] - span[0] < 1) continue;
                dl->AddRectFilled(ImVec2(span[0], top), ImVec2(span[1], bottom), IM_COL32(0, 0, 0, 255), round);
                dl->PushClipRect(ImVec2(std::max(span[0], x0), top), ImVec2(std::min(span[1], x0 + w), bottom), true);
                for (float x = std::max(span[0], x0 - r.h) - r.h; x < std::min(span[1], x0 + w); x += 10 * s)
                    dl->AddLine(ImVec2(x, bottom), ImVec2(x + r.h, top), IM_COL32(255, 255, 255, 28), 1.5f);
                dl->PopClipRect();
            }
            const float right = std::max(ca + 3, cb - 1);
            dl->AddRectFilled(ImVec2(ca, top), ImVec2(right, bottom), c.timing.noPicture ? IM_COL32(60, 60, 60, (int)(255 * alpha)) : col(fl::T.accent, 0.35f * alpha), round);
            // filmstrip
            if (!c.timing.noPicture) {
                std::shared_ptr<Thumbs> th = ThumbsOf(c.path);
                if (th->count.load(std::memory_order_acquire) > 0 && th->w > 0) {
                    const float tileW = std::max(16.0f, r.h * th->w / th->h);
                    const float first = ca + std::max(0.0f, std::floor((x0 - ca) / tileW)) * tileW;
                    for (float x = first; x < std::min(right, x0 + w); x += tileW) {
                        const float e = std::min(x + tileW, right);
                        void* tex = ThumbAt(*th, c.in + Tm(x + tileW * 0.5f) - c.ContentStart());
                        if (!tex) continue;
                        ImDrawFlags flags = ImDrawFlags_RoundCornersNone;
                        if (x <= ca + 0.5f) flags = ImDrawFlags_RoundCornersLeft;
                        if (e >= right - 0.5f) flags = x <= ca + 0.5f ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersRight;
                        dl->AddImageRounded((ImTextureID)(uintptr_t)tex, ImVec2(x, top), ImVec2(e, bottom), ImVec2(0, 0), ImVec2((e - x) / tileW, 1),
                                            IM_COL32(255, 255, 255, (int)(255 * alpha)), flags == ImDrawFlags_RoundCornersNone ? 0.0f : std::min(round, (e - x) * 0.5f), flags);
                    }
                }
            }
            // title strip
            dl->PushClipRect(ImVec2(std::max(ca, x0), top), ImVec2(std::min(right, x0 + w), bottom), true);
            dl->AddRectFilled(ImVec2(ca, top), ImVec2(right, top + bar), IM_COL32(10, 10, 10, 185), round, ImDrawFlags_RoundCornersTop);
            char len[32];
            std::snprintf(len, sizeof(len), "  ·  %.2f s", c.len);
            const std::string name = std::to_string(c.index + 1) + "  " + c.path.substr(c.path.find_last_of("\\/") + 1) + len + (c.timing.noPicture ? tr("  (sin imagen)", "  (no picture)") : "") +
                                     (DcpLock(c.path) == 2 ? tr("  \xC2\xB7  CIFRADO: falta una clave válida (ver Monitor > DCP)", "  \xC2\xB7  ENCRYPTED: no valid key (see Monitor > DCP)")
                                      : DcpLock(c.path) == 1 ? tr("  \xC2\xB7  cifrado, clave correcta", "  \xC2\xB7  encrypted, key accepted") : "");
            dl->AddText(ImVec2(std::max(ca, x0) + 26 * s, top + (bar - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(255, 255, 255, (int)(235 * std::max(alpha, 0.6f))), name.c_str());
            // fades
            const float fi = (float)(std::min(c.timing.fadeIn, c.len) * pps), fo = (float)(std::min(c.timing.fadeOut, c.len) * pps);
            if (fi > 0) {
                dl->AddTriangleFilled(ImVec2(ca, top), ImVec2(ca + fi, top), ImVec2(ca, bottom), IM_COL32(0, 0, 0, 170));
                dl->AddLine(ImVec2(ca, bottom), ImVec2(ca + fi, top), IM_COL32(255, 255, 255, 210), 1.5f * s);
            }
            if (fo > 0) {
                dl->AddTriangleFilled(ImVec2(cb, top), ImVec2(cb - fo, top), ImVec2(cb, bottom), IM_COL32(0, 0, 0, 170));
                dl->AddLine(ImVec2(cb - fo, top), ImVec2(cb, bottom), IM_COL32(255, 255, 255, 210), 1.5f * s);
            }
            dl->PopClipRect();
            dl->AddRect(ImVec2(ca, top), ImVec2(right, bottom), selected ? IM_COL32(255, 255, 255, 255) : col(fl::T.accent, 0.9f * alpha), round, 0, (selected ? 2.0f : 1.0f) * s);
            if (!c.ghost) {
                const float e = 9 * s;
                hits.push_back({ImVec2(a, top), ImVec2(b, bottom), Drag::Move, c.index});
                hits.push_back({ImVec2(ca - 3 * s, top), ImVec2(ca + e, bottom), Drag::TrimIn, c.index});
                hits.push_back({ImVec2(cb - e, top), ImVec2(cb + 3 * s, bottom), Drag::TrimOut, c.index});
                if (selected || (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(ca, top), ImVec2(right, bottom)))) {
                    // trim handles with grip lines
                    for (int side = 0; side < 2; ++side) {
                        const float hx = side ? right - 8 * s : ca;
                        dl->AddRectFilled(ImVec2(hx, top), ImVec2(hx + 8 * s, bottom), IM_COL32(255, 255, 255, 235), round, side ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersLeft);
                        const float my = (top + bottom) * 0.5f;
                        dl->AddLine(ImVec2(hx + 4 * s, my - 8 * s), ImVec2(hx + 4 * s, my + 8 * s), IM_COL32(44, 44, 44, 255), 1.5f * s);
                    }
                }
                const ImVec2 h1(std::max(ca + fi, ca + 14 * s), top + 6 * s), h2(std::min(cb - fo, cb - 14 * s), top + 6 * s);
                if (cb - ca > 48 * s) {
                    for (const ImVec2& h : {h1, h2}) {
                        dl->AddCircleFilled(h, 5 * s, IM_COL32(255, 255, 255, 240));
                        dl->AddCircle(h, 5 * s, IM_COL32(0, 0, 0, 160));
                    }
                    hits.push_back({ImVec2(h1.x - 7 * s, top), ImVec2(h1.x + 7 * s, top + 14 * s), Drag::FadeIn, c.index});
                    hits.push_back({ImVec2(h2.x - 7 * s, top), ImVec2(h2.x + 7 * s, top + 14 * s), Drag::FadeOut, c.index});
                }
            }
        }
        dl->PopClipRect();
    }

    // an empty track: its invitation, and the whole lane adds a file when clicked
    auto addHint = [&](const Row& r, const char* what, const char* text) {
        const ImVec2 a(x0, r.y), b(x0 + w, r.y + r.h);
        const bool hot = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, b) && T.drag == Drag::None;
        dl->AddRect(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1), IM_COL32(255, 255, 255, hot ? 80 : 26), round);
        dl->AddText(ImVec2(a.x + 12 * s, r.y + (r.h - ImGui::GetTextLineHeight()) * 0.5f), hot ? ink : inkFaint, (std::string("+  ") + text).c_str());
        Hit h{a, b, Drag::Add, 0};
        h.key = what;
        if (!busy) hits.push_back(h);
    };

    auto segHits = [&](int index, float left, float right, float top, float bottom) {
        hits.push_back({ImVec2(left, top), ImVec2(right, bottom), Drag::SegMove, index});
        hits.push_back({ImVec2(left - 3 * s, top), ImVec2(left + 9 * s, bottom), Drag::SegIn, index});
        hits.push_back({ImVec2(right - 9 * s, top), ImVec2(right + 3 * s, bottom), Drag::SegOut, index});
    };
    auto segFrame = [&](int index, float left, float right, float top, float bottom, ImVec4 tint) {
        const bool selected = index == T.selSeg;
        dl->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), rgb(tint, selected ? 0.30f : 0.16f), round);
        dl->AddRect(ImVec2(left, top), ImVec2(right, bottom), selected ? IM_COL32(255, 255, 255, 255) : rgb(tint, 0.6f), round, 0, (selected ? 2.0f : 1.0f) * s);
    };

    // ---- sound: one lane per DCP channel, the source channels after routing and gain ----
    {
        // a DCP as the input shows what it has: the 7.1 rears too, whatever the project's layout says
        std::shared_ptr<Peaks> dcpSound;
        if (S.input[0] && IsDcpFolder(Utf8ToWide(S.input))) dcpSound = PeaksOf(S.input, -1);
        auto dcpHas = [&](int ch) {
            if (!dcpSound || !dcpSound->ready || ch >= (int)dcpSound->ch.size()) return false;
            for (float v : dcpSound->ch[(size_t)ch]) if (v > 0) return true;
            return false;
        };
        const bool seven = S.soundLayout == 1 || dcpHas(kDcpLrs) || dcpHas(kDcpLrs + 1);
        static const char* n51[] = {"L", "R", "C", "LFE", "Ls", "Rs"};
        static const char* n71[] = {"L", "R", "C", "LFE", "Lss", "Rss", "Lrs", "Rrs"};
        struct Lane { std::string name; int dcp; int map; };
        std::vector<Lane> lanes;
        for (int c = 0; c < (seven ? 8 : 6); ++c) lanes.push_back({seven ? n71[c] : n51[c], c >= 6 ? kDcpLrs + c - 6 : c, c});   // the 7.1 rears sit on DCP channels 11 and 12
        lanes.push_back({"HI", kDcpHi, -1});
        lanes.push_back({"VI-N", kDcpVi, -1});
        const bool routable = true;   // gain, faders and mutes apply to every clip, a DCP used as content included
        for (const Lane& ln : lanes) {
            // what feeds this channel: the sound of each clip, or each piece of the independent tracks
            struct Feed { std::shared_ptr<Peaks> p; int ch; double gain; };   // ch < 0: every channel of the source
            struct Block { double at, in, len; int clip, seg; float alpha; std::vector<Feed> feeds; };
            std::vector<Block> blocks;
            bool loading = false;
            auto videoFeed = [&](Block& b, const std::string& path, int stream) {
                const bool isDcp = IsDcpFolder(Utf8ToWide(path));
                std::shared_ptr<Peaks> p = PeaksOf(path, isDcp ? -1 : stream);
                if (!p->ready) loading = true;
                else if (!p->ch.empty()) {
                    const float gain = std::pow(10.0f, S.gain / 20.0f);
                    if (isDcp) { if (ln.dcp < (int)p->ch.size()) b.feeds.push_back({p, ln.dcp, 1.0}); }
                    else if (ln.map >= 0 && S.matrix.useMatrix) {
                        for (int k = 0; k < (int)p->ch.size() && k < 8; ++k)
                            if (S.matrix.matrix[ln.map][k] > -99.0f) b.feeds.push_back({p, k, gain * std::pow(10.0, S.matrix.matrix[ln.map][k] / 20.0)});
                    } else if (ln.map >= 0 && S.audioMap[ln.map] >= 0 && S.audioMap[ln.map] < (int)p->ch.size()) b.feeds.push_back({p, S.audioMap[ln.map], gain});
                }
            };
            auto stemFeed = [&](Block& b, const State::StemUi& st) {
                std::shared_ptr<Peaks> sp = PeaksOf(st.path, -1);
                if (!sp->ready) loading = true;
                else b.feeds.push_back({sp, -1, std::pow(10.0, st.gain / 20.0)});   // a mono file: the loudest of what the reader made of it
            };
            if (!S.freeTracks)
                for (const Clip& c : clips) {
                    Block b{c.ContentStart(), c.in, c.len, c.ghost ? -1 : c.index, -1, c.ghost ? 0.45f : 1.0f, {}};
                    videoFeed(b, c.path, StreamOf(c.index));
                    if (c.stems)
                        for (const State::StemUi& st : S.stems)
                            if (st.path[0] && st.ch == ln.dcp) stemFeed(b, st);
                    blocks.push_back(b);
                }
            else
                for (size_t k = 0; k < S.segs.size(); ++k) {
                    const TrackSeg& g = S.segs[k];
                    Block b{g.at, g.in, g.len, -1, (int)k, 1.0f, {}};
                    if (g.kind == kSegSound) {
                        if (ln.map < 0) continue;
                        videoFeed(b, g.path, g.stream);
                    } else if (g.kind == kSegStem && g.channel == ln.dcp) {
                        for (const State::StemUi& st : S.stems)
                            if (g.path == st.path && st.ch == g.channel) { stemFeed(b, st); break; }
                    } else continue;
                    blocks.push_back(b);
                }
            auto level = [&](const std::vector<Feed>& list, double t0, double t1) {
                float v = 0.0f;
                for (const Feed& f : list)
                    for (int k = f.ch < 0 ? 0 : f.ch; k < (f.ch < 0 ? (int)f.p->ch.size() : f.ch + 1); ++k) {
                        const std::vector<float>& d = f.p->ch[(size_t)k];
                        const size_t i0 = (size_t)std::max(0.0, t0 * kRate), i1 = std::min(d.size(), (size_t)std::max(0.0, t1 * kRate) + 1);
                        for (size_t i = i0; i < i1; ++i) v = std::max(v, (float)(d[i] * f.gain));
                    }
                return v;
            };
            const float fader = routable && (S.chanDb[ln.dcp] != 0.0f || S.masterDb != 0.0f)
                                    ? (S.chanDb[ln.dcp] <= -60.0f || S.masterDb <= -60.0f ? 0.0f : std::pow(10.0f, (S.chanDb[ln.dcp] + S.masterDb) / 20.0f))
                                    : 1.0f;
            // peak of what is in view, for the header
            float peak = 0.0f;
            for (const Block& k : blocks) {
                const double a = std::max(k.at, T.scroll), b = std::min(k.at + k.len, T.scroll + w / pps);
                if (b > a && !k.feeds.empty()) peak = std::max(peak, fader * level(k.feeds, k.in + a - k.at, k.in + b - k.at));
            }
            char db[32];
            const bool locked = DcpLock(S.input) == 2;
            if (locked) std::snprintf(db, sizeof(db), "%s", tr("cifrado", "locked"));
            else if (loading) std::snprintf(db, sizeof(db), "%s", tr("leyendo...", "reading..."));
            else if (peak > 0) std::snprintf(db, sizeof(db), "%.1f dB", 20.0 * std::log10(peak));
            else std::snprintf(db, sizeof(db), "-inf");
            const bool muted = routable && ((S.chanMute >> ln.dcp & 1) || (ln.map >= 0 && !S.matrix.useMatrix && S.audioMap[ln.map] < 0));
            const bool soloed = (S.chanSolo >> ln.dcp & 1) != 0, unheard = S.chanSolo != 0 && !soloed;
            bool hasStem = false;
            for (const State::StemUi& st : S.stems) hasStem = hasStem || (st.path[0] && st.ch == ln.dcp);
            // a channel fed by a file of its own (stem) has its own shade of the sound colour
            const ImVec4 tint = muted || unheard ? fl::T.textFaint : hasStem ? ImVec4(0.66f, 0.86f, 0.34f, 1.0f) : ImVec4(0.24f, 0.80f, 0.66f, 1.0f);
            const bool empty = ln.map < 0 && !hasStem && peak <= 0 && !locked;   // an extra track nobody has filled
            if (empty) std::snprintf(db, sizeof(db), "%s", "");
            headRoom = 58 * s;
            const Row r = lane("a" + std::to_string(ln.dcp), muted ? ICON_MUTE : ICON_VOLUME, hasStem ? std::string(ln.name) + "  \xC2\xB7 STEM" : std::string(ln.name), db, peak >= 0.989f ? col(fl::T.danger) : inkFaint, tint, tall("a" + std::to_string(ln.dcp), empty ? 26.0f : 36.0f));
            headRoom = 30 * s;
            if (empty) {
                addHint(r, ln.dcp == kDcpHi ? "hi" : "vi", ln.dcp == kDcpHi ? tr("Añadir sonido para personas con dificultades de audición", "Add hearing-impaired sound")
                                                                          : tr("Añadir audiodescripción", "Add audio description"));
                continue;
            }
            const float mid = r.y + r.h * 0.5f, stepX = 3 * s;
            dl->PushClipRect(ImVec2(x0, r.y), ImVec2(x0 + w, r.y + r.h), true);
            for (const Block& k : blocks) {
                const float left = X(k.at), right = X(k.at + k.len) - 1;
                if (right < x0 || left > x0 + w || (k.seg < 0 && k.feeds.empty())) continue;
                const float alpha = k.alpha;
                if (k.seg >= 0) {
                    segFrame(k.seg, left, right, r.y + 1, r.y + r.h - 1, tint);
                    segHits(k.seg, left, right, r.y, r.y + r.h);
                } else {
                    dl->AddRectFilled(ImVec2(left, r.y + 1), ImVec2(right, r.y + r.h - 1), rgb(tint, 0.16f * alpha), round);
                    dl->AddRect(ImVec2(left, r.y + 1), ImVec2(right, r.y + r.h - 1), rgb(tint, 0.45f * alpha), round);
                    if (k.clip >= 0) {
                        hits.push_back({ImVec2(left - 3 * s, r.y), ImVec2(left + 9 * s, r.y + r.h), Drag::TrimIn, k.clip});
                        hits.push_back({ImVec2(right - 9 * s, r.y), ImVec2(right + 3 * s, r.y + r.h), Drag::TrimOut, k.clip});
                    }
                }
                for (float x = left + std::max(0.0f, std::floor((x0 - left) / stepX)) * stepX + 2 * s; x < std::min(right - 2 * s, x0 + w); x += stepX) {
                    const double t0 = k.in + Tm(x) - k.at;
                    const float v = fader * level(k.feeds, t0, t0 + stepX / pps);
                    const float h = std::max(0.6f * s, std::sqrt(std::min(1.0f, v)) * (r.h * 0.5f - 4 * s));   // square root: quiet sound still shows
                    dl->AddRectFilled(ImVec2(x, mid - h), ImVec2(x + 2 * s, mid + h), v >= 0.989f ? rgb(fl::T.danger, alpha) : rgb(tint, (v > 0 ? 0.95f : 0.35f) * alpha), s);
                }
            }
            dl->PopClipRect();
            const float size = std::min(24 * s, r.h - 4 * s);
            auto button = [&](float right, const char* letter, bool on, const ImVec4& lit, Drag kind, const char* tip) {
                const ImVec2 ma(right - size, mid - size * 0.5f), mb(right, ma.y + size);
                const bool hot = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ma, mb);
                dl->AddRectFilled(ma, mb, on ? col(lit) : IM_COL32(255, 255, 255, hot ? 40 : 18), 6 * s);
                const ImVec2 gs = ImGui::CalcTextSize(letter);
                dl->AddText(ImVec2(ma.x + (size - gs.x) * 0.5f, ma.y + (size - gs.y) * 0.5f), on ? IM_COL32(20, 20, 20, 255) : inkDim, letter);
                if (hot) ImGui::SetTooltip("%s", tip);
                hits.push_back({ma, mb, kind, ln.dcp});
            };
            const float mRight = x0 - 18 * s;
            if (routable && !busy)
                button(mRight, "M", muted, fl::T.danger, Drag::Mute, muted ? tr("Silenciado en el DCP. Clic: devolver su canal.", "Silent in the DCP. Click: give it its channel back.")
                                                                           : tr("Silenciar este canal en el DCP", "Silence this channel in the DCP"));
            button(mRight - size - 4 * s, "S", soloed, kSoloColour, Drag::Solo,
                   tr("Solo: escuchar este canal (y los demás en solo). No cambia el DCP.", "Solo: hear this channel (and the other soloed ones). The DCP is not changed."));
        }
        const ImVec4 signTint(0.66f, 0.52f, 0.95f, 1.0f);
        const Row signRow = lane("sign", "\xEE\x9D\xBB", tr("Signos", "Sign"), "SL 15", inkFaint, signTint, tall("sign", S.signVideo[0] ? 30.0f : 26.0f));
        if (!S.signVideo[0] && dcpHas(14)) {   // channel 15 of the sound carries the sign language video (ISDCF Doc 13)
            dl->PushClipRect(ImVec2(x0, signRow.y), ImVec2(x0 + w, signRow.y + signRow.h), true);
            dl->AddRectFilled(ImVec2(X(0), signRow.y + 2), ImVec2(X(total), signRow.y + signRow.h - 2), rgb(signTint, 0.85f), round);
            dl->AddText(ImVec2(std::max(X(0), x0) + 8 * s, signRow.y + (signRow.h - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(20, 14, 30, 255),
                        tr("Vídeo de lengua de signos incluido en el DCP (canal 15)", "Sign language video included in the DCP (channel 15)"));
            dl->PopClipRect();
        }
        else if (!S.signVideo[0]) addHint(signRow, "sign", tr("Añadir vídeo de lengua de signos", "Add sign language video"));
        else {
            const ImVec4 tint = signTint;
            const Row r = signRow;
            dl->PushClipRect(ImVec2(x0, r.y), ImVec2(x0 + w, r.y + r.h), true);
            dl->AddRectFilled(ImVec2(X(0), r.y + 2), ImVec2(X(total), r.y + r.h - 2), rgb(tint, 0.85f), round);
            const std::string n = std::string(S.signVideo).substr(std::string(S.signVideo).find_last_of("\\/") + 1) + "  [" + S.signLang + "]";
            dl->AddText(ImVec2(std::max(X(0), x0) + 8 * s, r.y + (r.h - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(20, 14, 30, 255), n.c_str());
            dl->PopClipRect();
        }
    }

    // ---- subtitle and caption tracks ----
    T.badHits.clear();
    g_overlapAt.clear();
    auto cueLane = [&](const std::string& key, const std::string& name, const std::string& detail, const std::string& path, double offset, bool everyInput, Drag kind, int index, ImVec4 tint) {
        const Row r = lane(key, "\xEE\x9F\xB0", name, detail, inkFaint, tint, tall(key, 32));
        dl->PushClipRect(ImVec2(x0, r.y), ImVec2(x0 + w, r.y + r.h), true);
        const int segKind = key == "sub" ? kSegSub : (key == "cc" ? kSegCc : (kind == Drag::SubExtra ? kSegSubExtra : kSegCcExtra));
        const bool pieces = Seeded(segKind, path);
        // the cues between `in` and `in + len` of a source, from `at` on
        auto cueBlock = [&](const std::string& source, double at, double in, double len) {
            const std::vector<SrtCue>& cues = OverlapCues(source);
            const std::vector<size_t> bad = OverlappingCues(cues, fps);
            for (size_t n = 0; n < cues.size(); ++n) {
                const SrtCue& q = cues[n];
                const double a = std::max(q.start - in, 0.0), b = std::min(q.end - in, len);
                if (b <= a) continue;
                const ImVec2 pa(X(at + a), r.y + 2), pb(std::max(X(at + b) - 1, X(at + a) + 3), r.y + r.h - 2);
                const bool over = std::binary_search(bad.begin(), bad.end(), n);
                if (over) g_overlapAt[{source, q.start}] = at + a;   // also when out of view: that is what Show is for
                if (pb.x < x0 || pa.x > x0 + w) continue;
                dl->AddRectFilled(pa, pb, rgb(tint, 0.92f), 6 * s);
                if (pb.x - pa.x > 24 * s) {
                    dl->PushClipRect(pa, ImVec2(pb.x - 3 * s, pb.y), true);
                    std::string text = q.text;
                    std::replace(text.begin(), text.end(), '\n', ' ');
                    dl->AddText(ImVec2(std::max(pa.x, x0) + 6 * s, (pa.y + pb.y - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(18, 18, 22, 255), text.c_str());
                    dl->PopClipRect();
                }
                if (over) {
                    dl->AddRect(pa, pb, col(fl::T.danger), 6 * s, 0, 3 * s);
                    T.badHits.push_back({pa, pb, source, segKind, (int)n});
                }
                if (ImGui::IsMouseHoveringRect(pa, pb) && ImGui::IsWindowHovered() && T.drag == Drag::None) {
                    if (over) ImGui::SetTooltip("%s\n\n%s", q.text.c_str(), tr("Solapado con el anterior. Clic derecho para corregirlo.", "Overlaps the previous one. Right click to fix it."));
                    else ImGui::SetTooltip("%s", q.text.c_str());
                }
            }
        };
        if (pieces)
            for (size_t k = 0; k < S.segs.size(); ++k) {
                const TrackSeg& g = S.segs[k];
                if (g.kind != segKind || g.path != path) continue;
                const float left = X(g.at), right = X(g.at + g.len) - 1;
                if (right < x0 || left > x0 + w) continue;
                segFrame((int)k, left, right, r.y + 1, r.y + r.h - 1, tint);
                cueBlock(path, g.at, g.in, g.len);
                segHits((int)k, left, right, r.y, r.y + r.h);
            }
        for (const Clip& c : clips) {
            double shift = offset;
            std::string source = path;
            if (everyInput) { if (pieces || c.path != std::string(S.input)) continue; }
            else source = ClipSource(c.index, key == "cc", shift);
            if (source.empty() || (pieces && source == path)) continue;   // that one is drawn by its pieces
            cueBlock(source, c.ContentStart(), c.in - shift, c.len);
        }
        dl->PopClipRect();
        if (!pieces) hits.push_back({ImVec2(x0, r.y), ImVec2(x0 + w, r.y + r.h), kind, index});
    };
    const ImVec4 amber(1.0f, 0.79f, 0.30f, 1.0f), sky(0.42f, 0.78f, 0.95f, 1.0f);
    auto emptyLane = [&](const std::string& key, const std::string& name, ImVec4 tint, const char* what, const char* text) {
        const Row r = lane(key, "\xEE\x9F\xB0", name, "", inkFaint, tint, tall(key, 26));
        addHint(r, what, text);
    };
    auto anySource = [&](bool captions) {
        double shift = 0.0;
        for (int i = 0; i <= (int)S.clips.size(); ++i) if (!ClipSource(i, captions, shift).empty()) return true;
        return false;
    };
    // A DCP as the input carries its own subtitles and captions, inside the package: there is no file for them, so they
    // are drawn from what the player read of it, to be looked at.
    const bool ownDcp = S.input[0] && S.mounted == S.input && S.player.IsOpen() && S.playerDir == std::string(S.input);
    const bool lockedInput = S.input[0] && DcpLock(S.input) == 2;
    auto dcpLane = [&](const std::string& key, const std::string& name, const std::vector<SubCue>& cues, ImVec4 tint) {
        const Row r = lane(key, "\xEE\x9F\xB0", name, "", inkFaint, tint, tall(key, 32));
        const double rate = (double)std::max(1, (int)S.player.Info().fps);
        dl->PushClipRect(ImVec2(x0, r.y), ImVec2(x0 + w, r.y + r.h), true);
        for (const Clip& c : clips) {
            if (c.ghost || c.index != 0) continue;
            for (const SubCue& q : cues) {
                const double a = std::max((double)q.in / rate - c.in, 0.0), b = std::min((double)q.out / rate - c.in, (double)c.len);
                if (b <= a) continue;
                const double at = c.ContentStart();
                const ImVec2 pa(X(at + a), r.y + 2), pb(std::max(X(at + b) - 1, X(at + a) + 3), r.y + r.h - 2);
                if (pb.x < x0 || pa.x > x0 + w) continue;
                dl->AddRectFilled(pa, pb, rgb(tint, 0.92f), 6 * s);
                std::string text;
                for (const SubLine& l : q.lines) text += (text.empty() ? "" : " ") + l.text;
                if (pb.x - pa.x > 24 * s) {
                    dl->PushClipRect(pa, ImVec2(pb.x - 3 * s, pb.y), true);
                    dl->AddText(ImVec2(std::max(pa.x, x0) + 6 * s, (pa.y + pb.y - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(18, 18, 22, 255), text.c_str());
                    dl->PopClipRect();
                }
                if (!text.empty() && ImGui::IsMouseHoveringRect(pa, pb) && ImGui::IsWindowHovered() && T.drag == Drag::None) ImGui::SetTooltip("%s", text.c_str());
            }
        }
        dl->PopClipRect();
    };
    if (lockedInput && !anySource(false)) {
        const Row r = lane("sub", "\xEE\x9F\xB0", tr("Subtítulos", "Subtitles"), "", inkFaint, amber, tall("sub", 26));
        dl->AddText(ImVec2(x0 + 12 * s, r.y + (r.h - ImGui::GetTextLineHeight()) * 0.5f), col(fl::T.danger),
                    tr("DCP cifrado: sin la clave no se pueden leer sus subtítulos ni su imagen ni su sonido", "Encrypted DCP: without the key its subtitles, picture and sound cannot be read"));
    }
    else if (ownDcp && !anySource(false) && !S.player.Subtitles().empty()) dcpLane("sub", tr("Subtítulos", "Subtitles"), S.player.Subtitles(), amber);
    else if (anySource(false)) cueLane("sub", tr("Subtítulos", "Subtitles"), "", MainSource(false), S.subOffset, false, Drag::SubMain, 0, amber);
    else if (S.subMode == 2) {
        const Row r = lane("sub", "\xEE\x9F\xB0", tr("Subtítulos", "Subtitles"), "", inkFaint, amber, tall("sub", 26));
        dl->AddText(ImVec2(x0 + 12 * s, r.y + (r.h - ImGui::GetTextLineHeight()) * 0.5f), inkFaint, tr("Pista de imagen del propio vídeo", "Picture-based track of the video itself"));
    } else emptyLane("sub", tr("Subtítulos", "Subtitles"), amber, "sub", tr("Añadir subtítulos", "Add subtitles"));
    for (size_t i = 0; i < S.subExtra.size(); ++i)
        if (S.subExtra[i].path[0]) cueLane("vf" + std::to_string(i), std::string("VF ") + S.subExtra[i].lang, "", S.subExtra[i].path, S.subExtra[i].offset, true, Drag::SubExtra, (int)i, ImVec4(0.93f, 0.66f, 0.36f, 1.0f));
    emptyLane("vfnew", "VF", ImVec4(0.93f, 0.66f, 0.36f, 1.0f), "vf", tr("Añadir otro idioma de subtítulos (versión VF)", "Add another subtitle language (version file)"));
    if (ownDcp && !anySource(true) && !S.player.Captions().empty()) {
        for (size_t i = 0; i < S.player.Captions().size(); ++i)
            dcpLane(i ? "dcpcc" + std::to_string(i) : std::string("cc"), "CC " + S.player.Captions()[i].language, S.player.Captions()[i].cues, sky);
    }
    else if (anySource(true)) cueLane("cc", "CC", "", MainSource(true), S.subOffset, false, Drag::SubMain, 0, sky);
    else if (S.ccMode == 0) emptyLane("cc", "CC", sky, "cc", tr("Añadir closed captions", "Add closed captions"));
    for (size_t i = 0; i < S.ccExtra.size(); ++i)
        if (S.ccExtra[i].path[0]) cueLane("ccx" + std::to_string(i), std::string("CC ") + S.ccExtra[i].lang, "", S.ccExtra[i].path, S.ccExtra[i].offset, true, Drag::CcExtra, (int)i, sky);

    emptyLane("ccnew", "CC +", sky, "ccx", tr("Añadir otra pista de closed captions", "Add another closed caption track"));

    // ---- markers ----
    static const char* mk[] = {"FFTC", "LFTC", "FFOI", "LFOI", "FFEC", "LFEC", "FFMC", "LFMC", "FFOC", "LFOC"};
    const ImVec4 rose(0.98f, 0.45f, 0.50f, 1.0f);
    const Row markRow = lane("marks", "\xEE\x9F\x81", tr("Marcas", "Markers"), "", 0, rose, tall("marks", 28));
    dl->PushClipRect(ImVec2(x0, markRow.y), ImVec2(x0 + w, markRow.y + markRow.h), true);
    for (size_t i = 0; i < S.markers.size(); ++i) {
        const float x = X(S.markers[i].sec), mid = markRow.y + markRow.h * 0.5f;
        const char* label = mk[std::clamp(S.markers[i].kind, 0, 9)];
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const bool selected = (int)i == T.selMarker;
        dl->AddLine(ImVec2(x, markRow.y + 2), ImVec2(x, markRow.y + markRow.h - 2), rgb(rose), 2 * s);
        dl->AddRectFilled(ImVec2(x, mid - ts.y * 0.5f - 2 * s), ImVec2(x + ts.x + 12 * s, mid + ts.y * 0.5f + 2 * s), selected ? IM_COL32(255, 255, 255, 255) : rgb(rose), 6 * s, ImDrawFlags_RoundCornersRight);
        dl->AddText(ImVec2(x + 6 * s, mid - ts.y * 0.5f), IM_COL32(20, 14, 16, 255), label);
        hits.push_back({ImVec2(x - 5 * s, markRow.y), ImVec2(x + ts.x + 12 * s, markRow.y + markRow.h), Drag::Marker, (int)i});
    }
    dl->PopClipRect();

    // ---- reels ----
    const ImVec4 orange(0.98f, 0.62f, 0.25f, 1.0f);
    const Row reelRow = lane("reels", "\xEE\xA2\xB2", tr("Bobinas", "Reels"), "", 0, orange, tall("reels", 28));
    {
        std::vector<double> cuts;
        const bool editable = S.reelMode == 2;
        if (S.reelMode == 2) cuts = ReelCutList();
        else if (S.reelMode == 1 && S.reelSec > 1) for (double t = S.reelSec; t < total; t += S.reelSec) cuts.push_back(t);
        // the reels of a DCP used as the input, when the project does not set its own
        if (S.reelMode == 0 && ownDcp)
            for (const Clip& c : clips) {
                if (c.ghost || c.index != 0) continue;
                for (int64_t f : S.player.ReelStarts()) {
                    const double t = (double)f / (double)std::max(1, (int)S.player.Info().fps) - c.in;
                    if (t > 0 && t < c.len) cuts.push_back(c.ContentStart() + t);
                }
            }
        std::vector<double> all = cuts;
        if (S.reelAtClips) for (size_t i = 0; i + 1 < clips.size(); ++i) all.push_back(clips[i].End());
        std::sort(all.begin(), all.end());
        const float y0 = reelRow.y, y1 = reelRow.y + reelRow.h;
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x0 + w, y1), true);
        double from = 0.0;
        int number = 1;
        all.push_back(total);
        for (double t : all) {
            if (t <= from || t > total) continue;
            const ImVec2 a(X(from) + 1, y0 + 2), b(X(t) - 1, y1 - 2);
            dl->AddRectFilled(a, b, rgb(orange, number % 2 ? 0.28f : 0.18f), 6 * s);
            const std::string label = std::string(tr("Bobina ", "Reel ")) + std::to_string(number++);
            if (b.x - a.x > ImGui::CalcTextSize(label.c_str()).x + 16 * s)
                dl->AddText(ImVec2(std::max(a.x, x0) + 8 * s, (a.y + b.y - ImGui::GetTextLineHeight()) * 0.5f), inkDim, label.c_str());
            from = t;
        }
        for (size_t i = 0; editable && i < cuts.size(); ++i) {
            const float x = X(cuts[i]);
            dl->AddRectFilled(ImVec2(x - 3 * s, y0 + 1), ImVec2(x + 3 * s, y1 - 1), (int)i == T.selReel ? IM_COL32(255, 255, 255, 255) : rgb(orange), 3 * s);
            hits.push_back({ImVec2(x - 7 * s, y0), ImVec2(x + 7 * s, y1), Drag::Reel, (int)i});
        }
        dl->PopClipRect();
    }
    const float tracksEnd = y;
    const float markY = markRow.y, markH = markRow.h, reelY = reelRow.y, reelH = reelRow.h;

    // ---- ruler, kept at the top while the tracks scroll ----
    const float ry = viewTop;
    dl->AddRectFilled(ImVec2(o.x, ry), ImVec2(x0 + w + 6 * s, ry + rulerH), IM_COL32(32, 32, 32, 255));
    dl->AddText(ImVec2(o.x + 14 * s, ry + 6 * s), inkFaint, tr("Pistas", "Tracks"));
    {
        const double steps[] = {1.0 / 24, 0.25, 1, 2, 5, 10, 30, 60, 120, 300, 600, 1800, 3600};
        double step = 3600;
        for (double v : steps) if (v * pps >= 90 * s) { step = v; break; }
        dl->PushClipRect(ImVec2(x0, ry), ImVec2(x0 + w, ry + rulerH), true);
        for (double t = std::floor(T.scroll / step) * step; X(t) < x0 + w; t += step) {
            dl->AddLine(ImVec2(X(t), ry + 6 * s), ImVec2(X(t), ry + 20 * s), IM_COL32(255, 255, 255, 110));
            for (int k = 1; k < 5; ++k)
                dl->AddLine(ImVec2(X(t + step * k / 5), ry + 22 * s), ImVec2(X(t + step * k / 5), ry + 26 * s), IM_COL32(255, 255, 255, 45));
            dl->AddText(ImVec2(X(t) + 9 * s, ry + 4 * s), inkDim, code(t).c_str());
        }
        dl->PopClipRect();
        hits.push_back({ImVec2(x0, ry), ImVec2(x0 + w, ry + rulerH), Drag::Scrub, 0});
    }

    // ---- hover line and playhead ----
    const ImU32 red = IM_COL32(255, 84, 92, 255);
    if (ImGui::IsWindowHovered() && io.MousePos.x > x0 && io.MousePos.x < x0 + w && T.drag == Drag::None)
        dl->AddLine(ImVec2(io.MousePos.x, ry + rulerH), ImVec2(io.MousePos.x, std::min(tracksEnd, viewBottom)), IM_COL32(255, 255, 255, 45));
    if (X(head) >= x0 && X(head) <= x0 + w) {
        const float x = X(head), bottom = std::min(tracksEnd, viewBottom);
        dl->AddLine(ImVec2(x, ry + 8 * s), ImVec2(x, bottom), red, 2 * s);
        dl->AddRectFilled(ImVec2(x - 8 * s, ry + 3 * s), ImVec2(x + 8 * s, ry + 16 * s), red, 4 * s);
        dl->AddTriangleFilled(ImVec2(x - 8 * s, ry + 15 * s), ImVec2(x + 8 * s, ry + 15 * s), ImVec2(x, ry + 23 * s), red);
        // grab the head to move it (the line over the tracks lets the clip edges under it be dragged)
        hits.push_back({ImVec2(x - 10 * s, ry), ImVec2(x + 10 * s, ry + 24 * s), Drag::Scrub, 0});
        // scissors on the playhead: cut here
        double source = 0.0;
        const bool onPiece = T.selSeg >= 0 && T.selSeg < (int)S.segs.size();
        const bool can = !busy && (onPiece ? CanSplitSeg(head) : CutAt(clips, head, source) != nullptr);
        const float radius = 12 * s;
        const ImVec2 c(std::clamp(x, x0 + radius, x0 + w - radius), ry + 36 * s), a(c.x - radius, c.y - radius), b(c.x + radius, c.y + radius);
        const bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, b);
        dl->AddCircleFilled(c, radius + (can && over ? 1.5f * s : 0.0f), can ? red : IM_COL32(60, 60, 60, 255));
        const ImVec2 g = ImGui::CalcTextSize(ICON_CUT);
        dl->AddText(ImVec2(c.x - g.x * 0.5f, c.y - g.y * 0.5f), can ? IM_COL32(255, 255, 255, 255) : inkFaint, ICON_CUT);
        hits.push_back({a, b, Drag::Split, 0});
        if (over && T.drag == Drag::None)
            ImGui::SetTooltip("%s", can ? (onPiece ? tr("Cortar aquí el trozo seleccionado (S)", "Cut the selected piece here (S)") : tr("Cortar el clip de imagen aquí (S)", "Cut the picture clip here (S)"))
                                        : tr("Lleve el cabezal dentro del clip o trozo seleccionado para cortar", "Move the playhead inside the selected clip or piece to cut"));
    }

    // ---- horizontal scroll bar, at the bottom of the view ----
    const bool scrolls = T.pps > 0 && total > w / pps;
    const double span = std::max(total, T.scroll + w / pps);
    if (scrolls) {
        const float by = viewBottom - 11 * s;
        dl->AddRectFilled(ImVec2(x0, by), ImVec2(x0 + w, by + 8 * s), IM_COL32(0, 0, 0, 190), 4 * s);
        const float a = x0 + (float)(T.scroll / span * w), b = x0 + (float)((T.scroll + w / pps) / span * w);
        dl->AddRectFilled(ImVec2(a, by), ImVec2(std::max(b, a + 24 * s), by + 8 * s), col(fl::T.accent, T.drag == Drag::HScroll ? 1.0f : 0.75f), 4 * s);
        hits.push_back({ImVec2(x0, by - 4 * s), ImVec2(x0 + w, viewBottom), Drag::HScroll, 0});
    }
    ImGui::PopFont();

    // ---- input ----
    ImGui::SetCursorScreenPos(o);
    ImGui::InvisibleButton("##tlarea", ImVec2(fullW, std::max(1.0f, std::max(tracksEnd + (scrolls ? 14 * s : 0.0f), viewTop + 1) - o.y)), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    auto under = [&]() -> const Hit* {   // the last one added is on top
        for (size_t i = hits.size(); i-- > 0;)
            if (io.MousePos.x >= hits[i].a.x && io.MousePos.x < hits[i].b.x && io.MousePos.y >= hits[i].a.y && io.MousePos.y < hits[i].b.y) return &hits[i];
        return nullptr;
    };
    if (hovered && T.drag == Drag::None) {
        if (const Hit* h = under()) {
            if (h->kind == Drag::LaneSize) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            else if (h->kind == Drag::Mute || h->kind == Drag::Solo || h->kind == Drag::HScroll || h->kind == Drag::Add || h->kind == Drag::Split)
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            else if (h->kind == Drag::TrimIn || h->kind == Drag::TrimOut || h->kind == Drag::FadeIn || h->kind == Drag::FadeOut || h->kind == Drag::Marker || h->kind == Drag::Reel ||
                h->kind == Drag::SubMain || h->kind == Drag::SubExtra || h->kind == Drag::CcExtra || h->kind == Drag::SegIn || h->kind == Drag::SegOut)
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            else if (h->kind == Drag::SegMove || (h->kind == Drag::Move && (!T.magnet || (!S.clips.empty() && h->index > 0)))) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    }
    if (hovered && io.MouseWheel != 0) {
        if (io.KeyAlt) ScaleTracks(io.MouseWheel > 0 ? 1.1f : 1.0f / 1.1f);
        else if (io.KeyCtrl) {   // zoom around the mouse
            const double at = Tm(io.MousePos.x);
            pps = std::clamp(pps * std::pow(1.25, (double)io.MouseWheel), fitPps, 2000.0);
            T.pps = pps <= fitPps * 1.001 ? 0 : pps;
            T.scroll = std::max(0.0, at - (io.MousePos.x - x0) / pps);
        } else if (io.KeyShift || ImGui::GetScrollMaxY() <= 0 || io.MousePos.y < viewTop + rulerH) {
            T.scroll = std::clamp(T.scroll - io.MouseWheel * 80.0 / pps, 0.0, std::max(0.0, total - w / pps));
        } else ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseWheel * 40 * s);
    }
    if (ImGui::IsItemActivated()) {
        const Hit* h = under();
        T.dragStartX = io.MousePos.x;
        T.dragStartScroll = T.scroll;
        T.headAtDrag = head;   // the pieces stick to where the playhead was, not to where the drag takes it
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) T.drag = Drag::Pan;
        else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            T.drag = h ? h->kind : (io.MousePos.x >= x0 ? Drag::Scrub : Drag::None);
            T.dragIndex = h ? h->index : 0;
            if (T.drag == Drag::Move || T.drag == Drag::TrimIn || T.drag == Drag::TrimOut || T.drag == Drag::FadeIn || T.drag == Drag::FadeOut) T.selClip = T.dragIndex;
            if (T.drag == Drag::SegMove || T.drag == Drag::SegIn || T.drag == Drag::SegOut) { T.selSeg = T.dragIndex; T.selClip = -1; }
            else if (T.drag == Drag::Move || T.drag == Drag::TrimIn || T.drag == Drag::TrimOut || T.drag == Drag::FadeIn || T.drag == Drag::FadeOut) T.selSeg = -1;
            T.selMarker = T.drag == Drag::Marker ? T.dragIndex : -1;
            T.selReel = T.drag == Drag::Reel ? T.dragIndex : -1;
            T.dragStartY = io.MousePos.y;
            if (T.drag == Drag::LaneSize) {
                T.dragKey = h->key;
                T.dragStartValue = h->index;   // height when the drag began
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { T.laneSize.erase(T.dragKey); SaveLook(); T.drag = Drag::None; }
            }
            if (T.drag == Drag::Mute) {
                if (!busy) ToggleMute(h->index);
                T.drag = Drag::None;
            }
            if (T.drag == Drag::Solo) {
                S.chanSolo ^= 1u << h->index;
                T.drag = Drag::None;
            }
            if (T.drag == Drag::Split) {
                if (!busy) { if (T.selSeg >= 0) SplitSeg(head); else SplitAt(clips, head); }
                T.drag = Drag::None;
            }
            if (T.drag == Drag::Add) { T.add = h->key; T.drag = Drag::None; }
            const bool view = T.drag == Drag::Scrub || T.drag == Drag::LaneSize || T.drag == Drag::HScroll || T.drag == Drag::None;
            if (!view && T.drag != Drag::Move && busy) T.drag = Drag::None;
            if (io.KeyCtrl && T.drag == Drag::TrimIn) T.drag = Drag::BlackBefore;
            if (io.KeyCtrl && T.drag == Drag::TrimOut) T.drag = Drag::BlackAfter;
            if (!view && T.drag != Drag::None) Remember();
            if (T.drag == Drag::TrimIn || T.drag == Drag::TrimOut || T.drag == Drag::BlackBefore || T.drag == Drag::BlackAfter) T.pps = pps;
            const int i = T.dragIndex;
            T.nextClip = -1;
            if (T.drag == Drag::Move || T.drag == Drag::TrimIn || T.drag == Drag::TrimOut) {   // the gaps as they are now
                T.black0 = TimingOf(i).blackBefore;
                if (i < (int)S.clips.size() && !S.clips[(size_t)i].path.empty()) { T.nextClip = i + 1; T.nextBlack0 = TimingOf(i + 1).blackBefore; }
            }
            if ((T.drag == Drag::SegMove || T.drag == Drag::SegIn || T.drag == Drag::SegOut) && i < (int)S.segs.size()) {
                T.segStart = S.segs[(size_t)i];
                T.segLo = 0.0; T.segHi = 1e9; T.segSource = 1e9;
                for (size_t k = 0; k < S.segs.size(); ++k) {   // pieces of one track do not overlap
                    const TrackSeg& o = S.segs[k];
                    if ((int)k == i || !SameTrack(o, T.segStart)) continue;
                    if (o.at + o.len <= T.segStart.at + 0.001) T.segLo = std::max(T.segLo, o.at + o.len);
                    if (o.at >= T.segStart.at + T.segStart.len - 0.001) T.segHi = std::min(T.segHi, o.at);
                }
                if (T.segStart.kind == kSegSound) {
                    if (T.segStart.path == S.input && S.info.duration > 0) T.segSource = S.info.duration;
                    for (const State::ClipUi& c : S.clips) if (T.segStart.path == c.path && c.info.duration > 0) T.segSource = c.info.duration;
                } else if (T.segStart.kind == kSegStem) {
                    std::shared_ptr<Peaks> sp = PeaksOf(T.segStart.path, -1);
                    if (sp->ready && !sp->ch.empty()) T.segSource = sp->ch[0].size() / (double)kRate;
                }
            }
            switch (T.drag) {
            case Drag::TrimIn: T.dragStartValue = InOf(i); break;
            case Drag::TrimOut: for (const Clip& c : clips) if (!c.ghost && c.index == i) T.dragStartValue = c.in + c.len; break;
            case Drag::BlackBefore: T.dragStartValue = TimingOf(i).blackBefore; break;
            case Drag::BlackAfter: T.dragStartValue = TimingOf(i).blackAfter; break;
            case Drag::FadeIn: T.dragStartValue = TimingOf(i).fadeIn; break;
            case Drag::FadeOut: T.dragStartValue = TimingOf(i).fadeOut; break;
            case Drag::SubMain: T.dragStartValue = S.subOffset; break;
            case Drag::SubExtra: T.dragStartValue = S.subExtra[(size_t)i].offset; break;
            case Drag::CcExtra: T.dragStartValue = S.ccExtra[(size_t)i].offset; break;
            case Drag::Marker: T.dragStartValue = S.markers[(size_t)i].sec; break;
            case Drag::Reel: T.dragStartValue = ReelCutList()[(size_t)i]; break;
            default: break;
            }
        }
    }
    if (ImGui::IsItemActivated() && T.drag == Drag::Pan) T.dragStartScrollY = ImGui::GetScrollY();
    if (ImGui::IsItemActive() && T.drag != Drag::None) {
        const double d = (io.MousePos.x - T.dragStartX) / pps;
        const int i = T.dragIndex;
        const Clip* c = nullptr;
        for (const Clip& k : clips) if (!k.ghost && k.index == i) c = &k;
        const bool moved = std::fabs(io.MousePos.x - T.dragStartX) > 3 * s;
        switch (T.drag) {
        case Drag::Scrub: Scrub(clips, std::clamp(snap(Tm(io.MousePos.x)), 0.0, total)); break;
        case Drag::Pan:
            T.scroll = std::clamp(T.dragStartScroll - d, 0.0, std::max(0.0, total - w / pps));
            ImGui::SetScrollY((float)(T.dragStartScrollY - (io.MousePos.y - T.dragStartY)));
            break;
        case Drag::HScroll: T.scroll = std::clamp((io.MousePos.x - x0) / w * span - w / pps * 0.5, 0.0, std::max(0.0, total - w / pps)); break;
        case Drag::LaneSize:
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (std::fabs(io.MousePos.y - T.dragStartY) > 2 * s)
                T.laneSize[T.dragKey] = std::clamp((float)T.dragStartValue + (io.MousePos.y - T.dragStartY) / s, 18.0f, 240.0f);
            break;
        case Drag::TrimIn:
            if (c && moved) {
                InOf(i) = (float)std::clamp(snap(T.dragStartValue + d), 0.0, std::max(0.0, c->in + c->len - 1.0 / fps));
                if (!T.magnet) TimingOf(i).blackBefore = std::max(0.0, T.black0 + (InOf(i) - T.dragStartValue));
                ImGui::SetTooltip("%s %.3f s", tr("Inicio", "Start"), InOf(i));
            }
            break;
        case Drag::TrimOut:
            if (c && moved) {
                double v = std::max(snap(T.dragStartValue + d), c->in + 1.0 / fps);
                if (c->source > 0) v = std::min(v, c->source);
                OutOf(i) = c->source > 0 && v >= c->source - 0.5 / fps ? 0.0f : (float)v;   // 0 = to the end
                if (!T.magnet && T.nextClip >= 0) TimingOf(T.nextClip).blackBefore = std::max(0.0, T.nextBlack0 - (v - T.dragStartValue));
                ImGui::SetTooltip("%s %.3f s", tr("Fin", "End"), v);
            }
            break;
        case Drag::BlackBefore: TimingOf(i).blackBefore = std::clamp(snap(T.dragStartValue - d), 0.0, 3600.0); ImGui::SetTooltip("%s %.2f s", tr("Negro antes", "Black before"), TimingOf(i).blackBefore); break;
        case Drag::BlackAfter: TimingOf(i).blackAfter = std::clamp(snap(T.dragStartValue + d), 0.0, 3600.0); ImGui::SetTooltip("%s %.2f s", tr("Negro después", "Black after"), TimingOf(i).blackAfter); break;
        case Drag::FadeIn: if (c) { TimingOf(i).fadeIn = std::clamp(snap(T.dragStartValue + d), 0.0, c->len); ImGui::SetTooltip("%s %.2f s", tr("Fundido de entrada", "Fade in"), TimingOf(i).fadeIn); } break;
        case Drag::FadeOut: if (c) { TimingOf(i).fadeOut = std::clamp(snap(T.dragStartValue - d), 0.0, c->len); ImGui::SetTooltip("%s %.2f s", tr("Fundido de salida", "Fade out"), TimingOf(i).fadeOut); } break;
        case Drag::SubMain: if (moved) { S.subOffset = (float)snap(T.dragStartValue + d); ImGui::SetTooltip("%+.2f s", S.subOffset); } break;
        case Drag::SubExtra: if (moved) { S.subExtra[(size_t)i].offset = (float)snap(T.dragStartValue + d); ImGui::SetTooltip("%+.2f s", S.subExtra[(size_t)i].offset); } break;
        case Drag::CcExtra: if (moved) { S.ccExtra[(size_t)i].offset = (float)snap(T.dragStartValue + d); ImGui::SetTooltip("%+.2f s", S.ccExtra[(size_t)i].offset); } break;
        case Drag::Marker: if (moved) { S.markers[(size_t)i].sec = (float)std::clamp(snap(T.dragStartValue + d), 0.0, total); ImGui::SetTooltip("%s", Timecode((int64_t)std::llround(S.markers[(size_t)i].sec * fps), (int)fps).c_str()); } break;
        case Drag::Reel: if (moved) {
                std::vector<double> v = ReelCutList();
                if (i < (int)v.size()) {
                    const double lo = i > 0 ? v[(size_t)i - 1] + 1.0 : 1.0, hi = i + 1 < (int)v.size() ? v[(size_t)i + 1] - 1.0 : total - 1.0;
                    v[(size_t)i] = std::clamp(snap(T.dragStartValue + d), lo, std::max(lo, hi));
                    SetReelCuts(v);
                    ImGui::SetTooltip("%s", Timecode((int64_t)std::llround(v[(size_t)i] * fps), (int)fps).c_str());
                }
            }
            break;
        case Drag::SegMove:
        case Drag::SegIn:
        case Drag::SegOut:
            if (moved && !busy && i < (int)S.segs.size()) {
                const TrackSeg& was = T.segStart;
                auto stick = [&](double t) {   // to the cuts of the picture and to the playhead
                    double best = snap(t), reach = 8 * s / pps;
                    auto at = [&](double v) { if (std::fabs(t - v) < reach) { reach = std::fabs(t - v); best = v; } };
                    at(0.0); at(T.headAtDrag);
                    for (const Clip& k : clips) { at(k.ContentStart()); at(k.ContentStart() + k.len); }
                    return best;
                };
                TrackSeg g = was;
                if (T.drag == Drag::SegMove) {
                    double to = stick(was.at + d);
                    if (to == snap(was.at + d)) { const double end = stick(was.at + was.len + d) - was.len; if (std::fabs(end - to) > 1e-6 && end != snap(was.at + d + was.len) - was.len) to = end; }
                    g.at = std::clamp(to, T.segLo, std::max(T.segLo, T.segHi - was.len));
                } else if (T.drag == Drag::SegIn) {
                    const double lo = std::max({T.segLo - was.at, -was.in, -was.at}), hi = was.len - 1.0 / fps;
                    const double delta = std::clamp(stick(was.at + d) - was.at, std::min(lo, hi), hi);
                    g.at = was.at + delta; g.in = was.in + delta; g.len = was.len - delta;
                } else {
                    const double longest = std::max(1.0 / fps, std::min(T.segHi - was.at, T.segSource - was.in));
                    g.len = std::clamp(stick(was.at + was.len + d) - was.at, 1.0 / fps, longest);
                }
                S.segs[(size_t)i] = g;
                ImGui::SetTooltip("%s  ·  %.2f s", Timecode((int64_t)std::llround(g.at * fps), (int)fps).c_str(), g.len);
            }
            break;
        case Drag::Move:
            if (moved && !T.magnet && !busy && c && (i == 0 ? S.repeat : S.clips[(size_t)i - 1].repeat) <= 1) {   // free position, gaps and all
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                double black = std::max(0.0, snap(T.black0 + d));
                if (T.nextClip >= 0) black = std::min(black, T.black0 + T.nextBlack0);
                if (black < 6 * s / pps) black = 0.0;
                TimingOf(i).blackBefore = black;
                if (T.nextClip >= 0) TimingOf(T.nextClip).blackBefore = std::max(0.0, T.nextBlack0 - (black - T.black0));
                ImGui::SetTooltip("%s %.2f s", tr("Hueco antes", "Gap before"), black);
            }
            if (moved && T.magnet && i > 0 && !busy) {   // swap with the neighbour once the mouse passes its middle
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                const double at = Tm(io.MousePos.x);
                for (const Clip& k : clips) {
                    if (k.ghost || k.index == 0 || k.index == i || !c) continue;
                    const double middle = (k.start + k.End()) * 0.5;
                    if ((k.index == i - 1 && at < middle) || (k.index == i + 1 && at > middle)) {
                        std::swap(S.clips[(size_t)i - 1], S.clips[(size_t)k.index - 1]);
                        T.dragIndex = T.selClip = k.index;
                        break;
                    }
                }
            }
            break;
        default: break;
        }
        // Whatever is being dragged, the monitor runs through the frames with it, as it does with the playhead.
        if (moved && !busy) {
            double peek = -1.0;
            switch (T.drag) {
            case Drag::TrimIn: if (c) peek = c->ContentStart(); break;
            case Drag::TrimOut: if (c) peek = c->ContentStart() + c->len - 1.0 / fps; break;
            case Drag::FadeIn: if (c) peek = c->ContentStart() + TimingOf(i).fadeIn * 0.5; break;   // half way, where it shows
            case Drag::FadeOut: if (c) peek = c->ContentStart() + c->len - TimingOf(i).fadeOut * 0.5; break;
            case Drag::Marker: peek = S.markers[(size_t)i].sec; break;
            case Drag::Reel: { const std::vector<double> v = ReelCutList(); if (i < (int)v.size()) peek = v[(size_t)i]; } break;
            case Drag::SegMove: case Drag::SegIn: if (i < (int)S.segs.size()) peek = S.segs[(size_t)i].at; break;
            case Drag::SegOut: if (i < (int)S.segs.size()) peek = S.segs[(size_t)i].at + S.segs[(size_t)i].len - 1.0 / fps; break;
            case Drag::Move: case Drag::BlackBefore: case Drag::BlackAfter: case Drag::SubMain: case Drag::SubExtra: case Drag::CcExtra:
                peek = snap(Tm(io.MousePos.x));
                break;
            default: break;
            }
            if (peek >= 0.0) Scrub(clips, std::clamp(peek, 0.0, std::max(0.0, total - 1.0 / fps)));
        }
    }
    if (ImGui::IsItemDeactivated()) {
        const bool still = std::fabs(io.MousePos.x - T.dragStartX) <= 3 * s;   // a click, not a drag: jump there
        if (still && (T.drag == Drag::Move || T.drag == Drag::SubMain || T.drag == Drag::SubExtra || T.drag == Drag::CcExtra || T.drag == Drag::SegMove)) Scrub(clips, std::clamp(snap(Tm(io.MousePos.x)), 0.0, total));
        // a click that changed nothing is not worth an undo step
        if (T.drag == Drag::LaneSize) SaveLook();
        T.drag = Drag::None;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !busy) {
        const Hit* h = under();
        T.menuTime = std::clamp(snap(Tm(io.MousePos.x)), 0.0, total);
        T.menuClip = T.menuMarker = T.menuReel = T.menuBad = -1;
        for (size_t i = 0; i < T.badHits.size(); ++i)
            if (ImGui::IsMouseHoveringRect(T.badHits[i].a, T.badHits[i].b)) { T.menuBad = (int)i; T.menuKind = T.badHits[i].kind; T.menuPath = T.badHits[i].path; T.menuCue = T.badHits[i].cue; }
        if (T.menuBad >= 0) {}
        else if (h && h->kind == Drag::Marker) T.menuMarker = h->index;
        else if (h && h->kind == Drag::Reel) T.menuReel = h->index;
        else if (io.MousePos.y >= markY && io.MousePos.y < markY + markH) T.menuMarker = -2;
        else if (io.MousePos.y >= reelY && io.MousePos.y < reelY + reelH) T.menuReel = -2;
        else if (h && (h->kind == Drag::SegMove || h->kind == Drag::SegIn || h->kind == Drag::SegOut)) { T.selSeg = h->index; T.selClip = -1; }
        else for (const Clip& c : clips) if (!c.ghost && T.menuTime >= c.start && T.menuTime < c.End()) { T.menuClip = T.selClip = c.index; T.selSeg = -1; }
        ImGui::OpenPopup("##tlmenu");
    }
    if (fl::BeginPopup("##tlmenu")) {
        if (T.menuBad >= 0) {
            for (const OverlapTrack& o : Overlaps()) {
                if (o.kind != T.menuKind || o.path != T.menuPath) continue;
                if (ImGui::MenuItem(tr("Corregir este solapamiento", "Fix this overlap"))) { FixOverlaps(o, T.menuCue); T.menuBad = -1; }
                if (ImGui::MenuItem((std::string(tr("Corregir todos los de esta pista (", "Fix all on this track (")) + std::to_string(o.bad.size()) + ")").c_str())) { FixOverlaps(o, -1); T.menuBad = -1; }
            }
        } else if (T.menuClip < 0 && T.menuMarker == -1 && T.menuReel == -1 && T.selSeg >= 0 && T.selSeg < (int)S.segs.size()) {
            if (ImGui::MenuItem(tr("Cortar en el cabezal", "Cut at the playhead"), "S", false, CanSplitSeg(head))) SplitSeg(head);
            if (ImGui::MenuItem(tr("Eliminar este trozo", "Delete this piece"), tr("Supr", "Del"))) { Remember(); S.segs.erase(S.segs.begin() + T.selSeg); T.selSeg = -1; }
        } else if (T.menuMarker >= 0 && T.menuMarker < (int)S.markers.size()) {
            for (int k = 0; k < 10; ++k)
                if (ImGui::MenuItem(mk[k], nullptr, S.markers[(size_t)T.menuMarker].kind == k)) { Remember(); S.markers[(size_t)T.menuMarker].kind = k; }
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Borrar marca", "Delete marker"))) { Remember(); S.markers.erase(S.markers.begin() + T.menuMarker); T.selMarker = -1; }
        } else if (T.menuMarker == -2) {
            for (int k = 0; k < 10; ++k)
                if (ImGui::MenuItem((std::string(tr("Poner ", "Add ")) + mk[k]).c_str())) { Remember(); S.markers.push_back({k, (float)T.menuTime}); }
        } else if (T.menuReel >= 0) {
            if (ImGui::MenuItem(tr("Borrar corte de bobina", "Delete reel cut"))) {
                Remember();
                std::vector<double> v = ReelCutList();
                if (T.menuReel < (int)v.size()) v.erase(v.begin() + T.menuReel);
                SetReelCuts(v);
                if (v.empty()) S.reelMode = 0;
            }
        } else if (T.menuReel == -2) {
            if (ImGui::MenuItem(tr("Cortar bobina aquí", "Cut a reel here"))) {
                Remember();
                std::vector<double> v = S.reelMode == 2 ? ReelCutList() : std::vector<double>();
                v.push_back(T.menuTime);
                std::sort(v.begin(), v.end());
                SetReelCuts(v);
                S.reelMode = 2;
            }
        } else if (T.menuClip >= 0 && T.menuClip <= (int)S.clips.size()) {   // the clip may be gone while the menu is open
            ClipTiming& t = TimingOf(T.menuClip);
            if (ImGui::MenuItem(tr("Recortar inicio hasta aquí", "Trim start to here")))
                for (const Clip& c : clips) if (!c.ghost && c.index == T.menuClip && T.menuTime > c.ContentStart() && T.menuTime < c.ContentStart() + c.len) { Remember(); InOf(c.index) = (float)(c.in + T.menuTime - c.ContentStart()); }
            if (ImGui::MenuItem(tr("Recortar final hasta aquí", "Trim end to here")))
                for (const Clip& c : clips) if (!c.ghost && c.index == T.menuClip && T.menuTime > c.ContentStart() && T.menuTime < c.ContentStart() + c.len) { Remember(); OutOf(c.index) = (float)(c.in + T.menuTime - c.ContentStart()); }
            if (t.blackBefore > 0 && ImGui::MenuItem(tr("Cerrar el hueco (negro) de antes", "Close the gap (black) before"))) { Remember(); t.blackBefore = 0; }
            if (ImGui::MenuItem(tr("2 s de negro antes", "2 s of black before"))) { Remember(); t.blackBefore += 2.0; }
            if (ImGui::MenuItem(tr("2 s de negro después", "2 s of black after"))) { Remember(); t.blackAfter += 2.0; }
            if (ImGui::MenuItem(tr("Fundido de entrada de 1 s", "1 s fade in"))) { Remember(); t.fadeIn = 1.0; }
            if (ImGui::MenuItem(tr("Fundido de salida de 1 s", "1 s fade out"))) { Remember(); t.fadeOut = 1.0; }
            if (ImGui::MenuItem(tr("Ignorar el vídeo", "Ignore the video"), nullptr, t.noPicture)) { Remember(); t.noPicture = !t.noPicture; }
            static struct { bool has = false; ClipLook look; char filter[256] = ""; ClipTiming timing; } copied;
            ClipLook& look = T.menuClip == 0 ? S.mainLook : S.clips[(size_t)T.menuClip - 1].look;
            char* filter = T.menuClip == 0 ? S.mainFilter : S.clips[(size_t)T.menuClip - 1].lookFilter;
            if (ImGui::MenuItem(tr("Copiar ajustes del clip", "Copy the clip's settings"))) { copied.has = true; copied.look = look; std::memcpy(copied.filter, filter, sizeof(copied.filter)); copied.timing = t; }
            if (ImGui::MenuItem(tr("Pegar ajustes", "Paste settings"), nullptr, false, copied.has)) {
                Remember();
                look = copied.look;
                std::memcpy(filter, copied.filter, sizeof(copied.filter));
                t.fadeIn = copied.timing.fadeIn; t.fadeOut = copied.timing.fadeOut; t.noPicture = copied.timing.noPicture; t.fps = copied.timing.fps;
            }
            if (ImGui::MenuItem(tr("Quitar negro, fundidos y recorte", "Remove black, fades and trim"))) { Remember(); t = ClipTiming(); InOf(T.menuClip) = 0; OutOf(T.menuClip) = 0; }
            if (T.menuClip > 0 && ImGui::MenuItem(tr("Quitar este clip", "Remove this clip"))) { Remember(); S.clips.erase(S.clips.begin() + (T.menuClip - 1)); T.selClip = -1; }
        }
        ImGui::EndPopup();
    }
    // keys, with the mouse over the timeline
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !io.WantTextInput && !running) {
        if (!busy && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
            if (T.selSeg >= 0 && T.selSeg < (int)S.segs.size()) { Remember(); S.segs.erase(S.segs.begin() + T.selSeg); T.selSeg = -1; }
            else if (T.selMarker >= 0 && T.selMarker < (int)S.markers.size()) { Remember(); S.markers.erase(S.markers.begin() + T.selMarker); T.selMarker = -1; }
        }
        const double step = io.KeyShift ? 1.0 : 1.0 / fps;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) Scrub(clips, std::max(0.0, head - step));
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) Scrub(clips, std::min(total, head + step));
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) Scrub(clips, 0.0);
        if (ImGui::IsKeyPressed(ImGuiKey_End, false)) Scrub(clips, std::max(0.0, total - 1.0 / fps));
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, false) || ImGui::IsKeyPressed(ImGuiKey_DownArrow, false)) {   // previous / next cut
            const bool forward = ImGui::IsKeyPressed(ImGuiKey_DownArrow, false);
            double best = forward ? total - 1.0 / fps : 0.0;
            for (const Clip& c : clips) {
                const double t = c.ContentStart();
                if (forward ? (t > head + 1.0 / fps && t < best) : (t < head - 1.0 / fps && t > best)) best = t;
            }
            Scrub(clips, best);
        }
        if (!busy && ImGui::IsKeyPressed(ImGuiKey_S, false) && !io.KeyCtrl) { if (T.selSeg >= 0) SplitSeg(head); else SplitAt(clips, head); }
    }
    if (S.dcpReadOnly) {   // washed out, and it says why
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        ImDrawList* top = ImGui::GetWindowDrawList();
        top->AddRectFilled(ImVec2(wp.x, wp.y + rulerH), ImVec2(wp.x + ws.x, wp.y + ws.y), IM_COL32(128, 128, 134, 78), 10 * s);
        const char* note = tr("Solo modo lectura \xC2\xB7 para editar, importe el DCP desde Archivo de entrada", "Read only \xC2\xB7 to edit, import the DCP from Input file");
        const ImVec2 ts = ImGui::CalcTextSize(note);
        const ImVec2 a(wp.x + ws.x - ts.x - 34 * s, wp.y + ws.y - ts.y - 24 * s), b(a.x + ts.x + 20 * s, a.y + ts.y + 10 * s);
        top->AddRectFilled(a, b, IM_COL32(32, 32, 32, 235), 8 * s);
        top->AddRect(a, b, col(fl::T.warning), 8 * s);
        top->AddText(ImVec2(a.x + 10 * s, a.y + 5 * s), col(fl::T.warning), note);
    }
    ImGui::EndChild();
    ImGui::Unindent(12 * s);
    ImGui::EndChild();
    if (!T.add.empty() && busy) T.add.clear();
    if (!T.add.empty()) { const std::string what = T.add; T.add.clear(); AddToTrack(what); }
    Pump();
    PumpThumbs();
}

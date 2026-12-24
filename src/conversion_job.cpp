#include "i18n.h"
#include "conversion_job.h"
#include "sign_language.h"
#include "dcp_tools.h"
#include "dcp_player.h"

#include "dcp_package.h"
#include "encode_pool.h"
#include "read_ahead.h"
#include "stage_clock.h"
#include "gpu_convert.h"
#include "color_lut.h"
#include "gpu_j2k.h"
#include "project.h"
#include "j2k_encoder.h"
#include "media_source.h"
#include "subtitles.h"
#include "util.h"
#include "verify.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <cstring>
#include <cwctype>
#include <set>
#include <cwchar>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <memory>
#include <shlobj.h>
#include <windows.h>

namespace {

// Stored picture size of each DCI container (2K and 4K).
void ContainerSize(bool is4k, int container, int& w, int& h) {
    if (is4k) {
        static const int dims[3][2] = {{3996, 2160}, {4096, 1716}, {4096, 2160}};
        w = dims[container][0];
        h = dims[container][1];
    } else {
        static const int dims[3][2] = {{1998, 1080}, {2048, 858}, {2048, 1080}};
        w = dims[container][0];
        h = dims[container][1];
    }
}

const char* ContainerName(int c) { return c == 1 ? "SCOPE" : (c == 2 ? "FULL" : "FLAT"); }

} // namespace

ConversionJob::~ConversionJob() { Join(); }

void ConversionJob::Join() {
    if (m_thread.joinable()) m_thread.join();
}

bool ConversionJob::Start(const JobSettings& s) {
    if (State() == JobState::Running) return false;
    Join();
    m_cancel = false;
    m_discard = false;
    m_pause = false;
    m_canKeep = !s.encrypt;
    m_resumed = 0;
    m_verify.cancel = false;
    m_verify.pause = false;
    m_verify.done = 0;
    m_verify.total = 0;
    { std::lock_guard<std::mutex> l(m_mutex); m_pausedSeconds = 0.0; m_report.clear(); m_reportResult = VerifyResult(); m_reportDone = false; }
    m_done = 0;
    m_stage = 0;
    m_total = 0;
    m_state = (int)JobState::Running;
    m_thread = std::thread([this, s] { Run(s); });
    return true;
}

std::string ConversionJob::Message() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_message;
}

std::wstring ConversionJob::OutputFolder() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_outputFolder;
}

void ConversionJob::SetMessage(const std::string& m) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_message = m;
    }
    LogLine(m);
}

void ConversionJob::SetOutputFolder(const std::wstring& f) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_outputFolder = f;
}

const char* const kDcncTemplate = "%t_%K-1_%a_%l_51_%r_%d_WIN_%s_OV";

// ISDCF naming convention (Digital Cinema Naming Convention): fields separated by underscores, subfields by hyphens.
namespace {
#include "isdcf_langs.inc"
// The code a language tag takes in the naming convention: its own one when the registry gives it (es-419 = LAS), else the primary subtag.
std::string IsdcfLanguage(const std::string& tag) {
    for (const auto& e : kIsdcfLanguageCodes)
        if (_stricmp(tag.c_str(), e[0]) == 0) return e[1];
    std::string l = tag.substr(0, tag.find('-'));
    for (char& c : l) c = (char)std::toupper((unsigned char)c);
    return l.empty() ? std::string("XX") : l;
}
}   // namespace

std::string IsdcfName(const JobSettings& s) {
    int nKinds = 0;
    const ContentKindInfo* kinds = ContentKinds(nKinds);
    const ContentKindInfo& kind = kinds[std::clamp(s.contentKind, 0, nKinds - 1)];
    auto alnum = [](const std::string& in, size_t max) {
        std::string o;
        bool up = true;
        for (unsigned char c : in) {
            if (std::isalnum(c)) { o += up ? (char)std::toupper(c) : (char)c; up = false; } else up = true;
            if (o.size() >= max) break;
        }
        return o;
    };
    const DcpMetadata& m = s.meta;
    std::string n = alnum(s.title.empty() ? "DCP" : s.title, 14);
    if (n.empty()) n = "DCP";
    n += std::string("_") + kind.dcnc + "-" + std::to_string(std::max(1, m.versionNumber));
    if (m.versionStatus == 1) n += "-Temp";
    if (m.versionStatus == 2) n += "-Pre";
    if (m.redBand) n += "-RedBand";
    if (!m.chain.empty()) n += "-" + alnum(m.chain, 8);
    if (s.Out3d()) n += "-3D";
    else if (m.twoDOfThreeD) n += "-2D";
    // the name gives the luminance in foot-lamberts (1 fl = 3.426 cd/m2)
    if (m.luminance > 0.0) { char b[24]; std::snprintf(b, sizeof(b), "-%.0ffl", m.luminanceUnit == 1 ? m.luminance / 3.426 : m.luminance); n += b; }
    if (s.frameRate != 24) n += "-" + std::to_string(s.frameRate);
    n += std::string("_") + (s.container == 1 ? "S" : (s.container == 2 ? "C" : "F"));
    {   // F-133 / S-266: the picture ratio when it is pillar or letter boxed inside the container; never on trailers
        const int* crop = s.look.use ? s.look.crop : s.crop;
        const int w = s.sourceW - crop[0] - crop[1], h = s.sourceH - crop[2] - crop[3];
        const std::string code = kind.dcnc;
        if (s.pic.scaleMode == 0 && w > 0 && h > 0 && code != "TLR" && code != "TSR") {
            const double pictureRatio = s.pic.ratio > 0.1f ? (double)s.pic.ratio : (double)w / h;
            int cw = 0, ch = 0;
            ContainerSize(s.is4k, s.container, cw, ch);
            if (ch > 0 && std::fabs(pictureRatio / ((double)cw / ch) - 1.0) > 0.02) n += "-" + std::to_string((int)std::lround(pictureRatio * 100.0));
        }
    }
    {   // audio and subtitle languages
        const std::string a = IsdcfLanguage(m.audioLanguage);
        const bool hasSubs = !s.subtitlePath.empty() || s.subtitleStream >= 0;
        const bool hasCc = !s.captionPath.empty() || s.captionStream >= 0 || !s.extraCaptions.empty();
        const std::string textLang = hasSubs ? s.subStyle.language : (hasCc ? s.captionLanguage : std::string());
        // one code per subtitle language (bilingual tracks: GSW-FR-IT); the naming convention writes burned-in subtitles in lower case
        std::string sl;
        for (const std::string& l : SplitLanguages(s.burnedLanguage.empty() ? textLang : s.burnedLanguage)) sl += (sl.empty() ? "" : "-") + IsdcfLanguage(l);
        if (sl.empty()) sl = "XX";
        if (!s.burnedLanguage.empty() || (s.burnSubtitles && hasSubs))
            for (char& ch : sl) ch = (char)std::tolower((unsigned char)ch);
        n += "_" + a + "-" + sl + (hasCc ? "-CCAP" : (m.openCaptions ? "-OCAP" : ""));   // captions are marked at the end of the language field
    }
    {   // territory and rating
        std::string label = !m.ratings.empty() ? m.ratings[0].second : s.ratingLabel;
        std::string terr = m.releaseTerritory;
        for (char& c : terr) c = (char)std::toupper((unsigned char)c);
        // every field of the convention must be there: NULL when it does not apply
        n += "_" + (terr.empty() ? std::string("NULL") : terr) + (label.empty() ? "" : "-" + alnum(label, 4));
    }
    n += std::string("_") + (s.audio.outChannels >= 8 ? "71" : "51");
    {   // accessibility tracks are listed with the sound configuration
        bool hi = false, vi = false;
        for (const JobSettings::Stem& st : s.stems) { hi |= st.channel == kDcpHi; vi |= st.channel == kDcpVi; }
        if (hi) n += "-HI";
        if (vi) n += "-VI";
        if (!s.signVideo.empty()) n += "-SL";
    }
    n += s.is4k ? "_4K" : "_2K";
    n += "_" + (m.studio.empty() ? std::string("NULL") : alnum(m.studio, 4));
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        char date[16];
        std::snprintf(date, sizeof(date), "_%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
        n += date;
    }
    n += "_" + (m.facility.empty() ? std::string("NULL") : alnum(m.facility, 4));
    n += std::string("_") + (s.standard == 1 ? "IOP" : "SMPTE") + (s.Out3d() ? "-3D" : "");
    n += "_OV";
    return SafeFileName(n);
}

std::string ExpandName(const std::string& tmpl, const JobSettings& s) {
    int nKinds = 0;
    const ContentKindInfo* kinds = ContentKinds(nKinds);
    const ContentKindInfo& kind = kinds[std::clamp(s.contentKind, 0, nKinds - 1)];
    std::string lang = s.subStyle.language.empty() ? "en" : PrimaryLanguage(s.subStyle.language);
    for (char& c : lang) c = (char)toupper((unsigned char)c);
    if (lang.size() > 2 && lang.find('-') != std::string::npos) lang = lang.substr(0, lang.find('-'));
    char date[16];
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        std::snprintf(date, sizeof(date), "%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
    }
    std::string out;
    for (size_t i = 0; i < tmpl.size(); ++i) {
        if (tmpl[i] != '%' || i + 1 >= tmpl.size()) { out += tmpl[i]; continue; }
        switch (tmpl[++i]) {
        case 't': out += s.title.empty() ? "DCP" : s.title; break;
        case 'k': out += kind.name; break;
        case 'K': out += kind.dcnc; break;
        case 'r': out += s.is4k ? "4K" : "2K"; break;
        case 'c': out += ContainerName(s.container); break;
        case 'a': out += s.container == 1 ? "S" : (s.container == 2 ? "C" : "F"); break;
        case 'f': out += std::to_string(s.frameRate); break;
        case 's': out += s.standard == 1 ? "INTEROP" : "SMPTE"; break;
        case 'd': out += date; break;
        case 'l': out += lang + "-XX"; break;
        case '%': out += '%'; break;
        default: out += '%'; out += tmpl[i];
        }
    }
    return SafeFileName(out);
}

namespace {

// Black bars of one picture, in source pixels (luma only).
void MeasureBars(const DecodedPicture& p, int out[4]) {
    const int bps = p.bitDepth > 8 ? 2 : 1;
    const uint8_t* base = p.data.data() + p.offset[0];
    auto at = [&](int x, int y) -> int {
        const uint8_t* q = base + (size_t)y * p.stride[0] + (size_t)x * bps;
        return bps == 2 ? ((q[0] | (q[1] << 8)) >> 2) : q[0];
    };
    const int black = p.fullRange ? 0 : 16;
    const int lit = black + 24;
    auto rowBlack = [&](int y, int x0, int x1) {
        int n = 0, tot = 0;
        for (int x = x0; x < x1; x += 4, ++tot) n += at(x, y) > lit;
        return n * 200 <= tot;   // under 0.5 % lit samples
    };
    auto colBlack = [&](int x, int y0, int y1) {
        int n = 0, tot = 0;
        for (int y = y0; y < y1; y += 4, ++tot) n += at(x, y) > lit;
        return n * 200 <= tot;
    };
    int t = 0, b = 0, l = 0, r = 0;
    const int maxV = p.height * 2 / 5, maxH = p.width * 2 / 5;
    while (t < maxV && rowBlack(t, 0, p.width)) ++t;
    while (b < maxV && rowBlack(p.height - 1 - b, 0, p.width)) ++b;
    while (l < maxH && colBlack(l, t, p.height - b)) ++l;
    while (r < maxH && colBlack(p.width - 1 - r, t, p.height - b)) ++r;
    out[0] = l; out[1] = r; out[2] = t; out[3] = b;
}

// Takes a few pictures from the first seconds and keeps the bars that all of them share.
bool GuessCrop(const std::string& path, double start, int out[4]) {
    MediaSource ms;
    std::string e;
    if (!ms.Open(path, e) || !ms.HasVideo() || ms.IsBlank()) return false;
    ms.DropSound();
    int common[4] = {1 << 20, 1 << 20, 1 << 20, 1 << 20};
    int seen = 0;
    std::shared_ptr<const DecodedPicture> pic;
    for (int k = 0; k < 5; ++k) {
        if (!ms.PictureAt(start + 1.0 + k * 2.0, pic)) break;
        int m[4];
        MeasureBars(*pic, m);
        for (int i = 0; i < 4; ++i) common[i] = std::min(common[i], m[i]);
        ++seen;
    }
    if (!seen) return false;
    for (int i = 0; i < 4; ++i) out[i] = common[i] >= 4 ? (common[i] & ~1) : 0;
    return true;
}

} // namespace

namespace {

// Small RGBA picture of what goes into the DCP container: the (cropped) source fitted inside the canvas with black bars.
// Nearest-neighbour sampling is enough for a monitor and costs next to nothing.
void MakeLivePreview(const YuvPicture& yp, int canvasW, int canvasH, PreviewImage& out) {
    const int W = 560;
    const int H = std::max(2, (int)std::lround((double)W * canvasH / canvasW) & ~1);
    out.w = W;
    out.h = H;
    out.rgba.assign((size_t)W * H * 4, 0);
    for (size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255;
    const double sa = (double)yp.width / yp.height, ca = (double)canvasW / canvasH;
    int fw = W, fh = H;
    if (sa > ca) fh = std::max(2, (int)std::lround(W / sa)); else fw = std::max(2, (int)std::lround(H * sa));
    const int ox = (W - fw) / 2, oy = (H - fh) / 2;
    const int bps = yp.bitDepth > 8 ? 2 : 1;
    const float s = (float)(1 << (yp.bitDepth - 8));
    const float yoff = yp.fullRange ? 0.0f : 16.0f * s, yrng = yp.fullRange ? 255.0f * s : 219.0f * s;
    const float crng = yp.fullRange ? 255.0f * s : 224.0f * s, cen = 128.0f * s;
    auto sample = [&](int p, int x, int y) -> float {
        const uint8_t* q = yp.plane[p] + (size_t)y * yp.stride[p] + (size_t)x * bps;
        return bps == 1 ? (float)q[0] : (float)(q[0] | (q[1] << 8));
    };
    auto clamp8 = [](float v) { return (uint8_t)(v < 0 ? 0 : (v > 1 ? 255 : (int)(v * 255.0f + 0.5f))); };
    for (int y = 0; y < fh; ++y) {
        const int sy = std::min(yp.height - 1, (int)((int64_t)y * yp.height / fh));
        for (int x = 0; x < fw; ++x) {
            const int sx = std::min(yp.width - 1, (int)((int64_t)x * yp.width / fw));
            const int cx = std::min(yp.chromaWidth - 1, sx >> yp.chromaShiftX), cy = std::min(yp.chromaHeight - 1, sy >> yp.chromaShiftY);
            const float Y = (sample(0, sx, sy) - yoff) / yrng, U = (sample(1, cx, cy) - cen) / crng, V = (sample(2, cx, cy) - cen) / crng;
            float R, G, B;
            if (yp.bt709) { R = Y + 1.5748f * V; G = Y - 0.1873f * U - 0.4681f * V; B = Y + 1.8556f * U; }
            else { R = Y + 1.4020f * V; G = Y - 0.3441f * U - 0.7141f * V; B = Y + 1.7720f * U; }
            uint8_t* d = &out.rgba[((size_t)(y + oy) * W + (x + ox)) * 4];
            d[0] = clamp8(R); d[1] = clamp8(G); d[2] = clamp8(B);
        }
    }
}

} // namespace

bool ConversionJob::TakeLivePreview(PreviewImage& out, int64_t& frame, int& seq) {
    std::lock_guard<std::mutex> lock(m_prevMutex);
    if (m_prevSeq == seq || m_prev.w == 0) return false;
    out = m_prev;
    frame = m_prevFrame;
    seq = m_prevSeq;
    return true;
}

void ConversionJob::PublishPreview(const PreviewImage& p, int64_t frame) {
    std::lock_guard<std::mutex> lock(m_prevMutex);
    m_prev = p;
    m_prevFrame = frame;
    ++m_prevSeq;
}

// Sound made of independent pieces: each one reads its own file from its own place, and they are mixed.
class SoundBed {
public:
    struct Piece { TrackSeg seg; int64_t first = 0, last = 0; double pace = 24.0; std::unique_ptr<MediaSource> src; std::unique_ptr<AudioFeeder> feeder; };
    std::vector<Piece> pieces;
    LoudnessMeter meter;

    bool NextFrame(const JobSettings& s, const AudioOptions& base, int64_t frame, int fps, int samplesPerFrame, int channels, std::vector<int32_t>& out, std::string& err) {
        out.assign((size_t)samplesPerFrame * (size_t)channels, 0);
        std::vector<int32_t> blk;
        for (Piece& p : pieces) {
            if (frame < p.first || frame >= p.last) continue;
            if (!p.feeder) {
                const bool stem = p.seg.kind == kSegStem;
                p.src.reset(new MediaSource);
                p.src->SetAudioOnly(true);
                p.src->SetAudioRate(base.rate);
                p.src->SetAudioBus(stem ? 6 : base.outChannels);
                if (!stem) p.src->SetAudioStream(p.seg.stream);
                if (!p.src->Open(p.seg.path, err)) { err = p.seg.path + ": " + err; return false; }
                if (!p.src->HasAudio()) continue;   // a video without sound
                AudioOptions ao = base;
                ao.ratio = p.pace == fps ? 1.0 : (double)fps / p.pace;
                // the programme delay moves the place read in the file, so that two pieces that touch stay seamless
                double start = p.seg.in + (double)(frame - p.first) / p.pace - base.delayMs / 1000.0;
                ao.delayMs = start < 0 ? -start * 1000.0 : 0.0;
                start = std::max(0.0, start);
                if (stem) { for (int& m : ao.map) m = -1; ao.useMatrix = false; ao.upmix = 0; }
                else ao.gainDb = base.gainDb + p.seg.gainDb;
                p.feeder.reset(new AudioFeeder(*p.src, samplesPerFrame, start, ao));
                if (stem) {
                    double gain = 0.0;
                    for (const JobSettings::Stem& st : s.stems) if (st.path == p.seg.path && st.channel == p.seg.channel) gain = st.gainDb;
                    if (!p.feeder->AddStem(p.seg.path, p.seg.channel, gain, start, err)) return false;
                }
            }
            p.feeder->NextFrame(blk);
            for (size_t i = 0; i < out.size() && i < blk.size(); ++i)
                out[i] = (int32_t)std::clamp<int64_t>((int64_t)out[i] + blk[i], INT32_MIN, INT32_MAX);
            if (frame + 1 >= p.last) { p.feeder.reset(); p.src.reset(); }
        }
        std::vector<int32_t> six((size_t)samplesPerFrame * 6);
        for (int i = 0; i < samplesPerFrame; ++i) for (int c = 0; c < 6 && c < channels; ++c) six[(size_t)i * 6 + c] = out[(size_t)i * channels + c];
        meter.Add(six.data(), (size_t)samplesPerFrame);
        return true;
    }
};

namespace {
// What the command line or a hand-edited project can carry and the form cannot. Empty = fine.
std::string BadSetting(const JobSettings& s) {
    static const int rates[] = {24, 25, 30, 48, 50, 60, 96, 100, 120, 16, 20};
    if (std::find(std::begin(rates), std::end(rates), s.frameRate) == std::end(rates))
        return tr("cadencia no admitida: use 16, 20, 24, 25, 30, 48, 50, 60, 96, 100 o 120", "unsupported frame rate: use 16, 20, 24, 25, 30, 48, 50, 60, 96, 100 or 120");
    if (s.container < 0 || s.container > 2) return tr("contenedor no admitido", "unsupported container");
    if (!(s.maxMbps > 0.0)) return tr("el bitrate máximo de vídeo debe ser mayor que cero", "the maximum video bit rate must be above zero");
    if (s.subStyle.size <= 0) return tr("el tamaño de los subtítulos debe ser mayor que cero", "the subtitle size must be above zero");
    if (s.reelSeconds < 0.0 || s.fadeInSec < 0.0 || s.fadeOutSec < 0.0) return tr("las bobinas y los fundidos no pueden durar menos que cero", "reels and fades cannot last less than zero");
    for (int m : s.audio.pick)
        if (m < -1 || m > 63) return tr("los canales de origen van del 1 al 64", "source channels go from 1 to 64");
    for (int m : s.audio.map)
        if (m < -1 || m > 7) return tr("la asignación de canales solo admite los valores -1 (silencio) a 7", "the channel map takes only -1 (silence) to 7");
    if (!std::isfinite(s.startSec) || !std::isfinite(s.endSec) || !std::isfinite(s.audio.gainDb) || !std::isfinite(s.audio.delayMs))
        return tr("un valor numérico no es válido", "a numeric value is not valid");
    for (int c : s.crop)
        if (c < 0) return tr("el recorte no puede ser negativo", "the crop cannot be negative");
    if (s.pic.scaleMode == 3 && !(s.pic.zoomPct >= 1.0f && s.pic.zoomPct <= 1000.0f && std::fabs(s.pic.offsetXPct) <= 100.0f && std::fabs(s.pic.offsetYPct) <= 100.0f))
        return tr("zoom entre 1 y 1000 %, desplazamiento entre -100 y 100 %", "zoom from 1 to 1000 %, offset from -100 to 100 %");
    // choices kept as numbers: a hand-edited or newer project must not be taken for something else
    const struct { int v, lo, hi; const char* name; } choices[] = {
        {s.standard, 0, 1, "standard"}, {s.stereo, 0, 4, "stereo"}, {s.eyeOnly, 0, 2, "eyeOnly"}, {s.rangeMode, 0, 2, "range"},
        {s.colourMode, 0, 2, "colour"}, {s.pic.scaleMode, 0, 3, "scaleMode"}, {s.pic.gamut, 0, 5, "gamut"}, {s.pic.inGamma, 0, 6, "inGamma"},
        {s.audio.upmix, 0, 6, "upmix"}, {s.audio.level, 0, 3, "level"}, {s.repeat, 1, 99, "repeat"}};
    for (const auto& c : choices)
        if (c.v < c.lo || c.v > c.hi) return tr("valor fuera de rango en «", "value out of range in \"") + std::string(c.name) + tr("»: ", "\": ") + std::to_string(c.v);
}
}   // namespace

namespace {

std::string TextHash(const std::string& text) {
    uint32_t h1 = 2166136261u, h2 = 5381u;
    for (unsigned char ch : text) { h1 = (h1 ^ ch) * 16777619u; h2 = h2 * 33u + ch; }
    char b[40];
    std::snprintf(b, sizeof(b), "%08x%08x", h1, h2);
    return b;
}

// Names a conversion by what changes the DCP: not where it goes, nor what is done once it is written.
std::string ResumeKey(JobSettings s) {
    s.resume = s.verifyAfter = s.coverSheet = false;
    s.coverTemplate.clear();
    s.outputRoot.clear();
    if (!s.audio.level) {   // without levelling its other settings do nothing
        const AudioOptions d;
        s.audio.levelTarget = d.levelTarget; s.audio.levelCeiling = d.levelCeiling; s.audio.levelPerChannel = d.levelPerChannel;
    }
    return TextHash(ProjectText(s));
}

}

bool FindResumableRun(const JobSettings& s, ResumableRun& out) {
    out = ResumableRun();
    if (!s.resume || s.encrypt || s.outputRoot.empty()) return false;
    const std::string key = ResumeKey(s);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((s.outputRoot + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        const std::wstring folder = s.outputRoot + L"\\" + fd.cFileName;
        std::ifstream jf(folder + L"\\_windcp_resume.txt");
        bool match = false;
        int64_t reels = 0, part = 0, total = 0;
        for (std::string line; std::getline(jf, line);) {
            if (line.compare(0, 4, "job=") == 0) {
                const size_t bar = line.find('|');
                match = line.substr(4, bar == std::string::npos ? bar : bar - 4) == key;
                if (bar != std::string::npos) total = std::atoll(line.c_str() + bar + 1);
            } else if (line.compare(0, 5, "part=") == 0) {
                part = std::atoll(line.c_str() + 5);
            } else if (line.compare(0, 5, "reel=") == 0) {
                const size_t a = line.find('|'), b = a == std::string::npos ? a : line.find('|', a + 1);
                if (b == std::string::npos) continue;
                if (GetFileAttributesW((folder + L"\\" + Utf8ToWide(line.substr(5, a - 5))).c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                reels += std::atoll(line.c_str() + b + 1);
                part = 0;
            }
        }
        if (part && GetFileAttributesW((folder + L"\\_windcp_partial_pic.mxf").c_str()) == INVALID_FILE_ATTRIBUTES) part = 0;
        if (match && (!found || reels + part > out.frames)) { out = {folder, reels + part, total}; found = true; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

void ConversionJob::Run(JobSettings s) {
    const JobSettings asAsked = s;   // before anything measured is written into it: this is what a later run compares
    if (const std::string bad = BadSetting(s); !bad.empty()) {
        SetMessage("Error: " + bad);
        m_state = (int)JobState::Failed;
        return;
    }
    const int fps = s.frameRate;
    const int soundRate = s.audio.rate == 96000 ? 96000 : 48000;
    const int samplesPerFrame = soundRate / fps;
    int layoutChannels = s.audio.outChannels >= 8 ? 8 : 6;
    bool hasHi = false, hasVi = false;
    for (const JobSettings::Stem& st : s.stems) { hasHi |= st.channel == kDcpHi; hasVi |= st.channel == kDcpVi; }
    int soundChannels = 0;   // set once the clips are known (a DCP used as content may need more)

    MediaSource::SetHardwareDecode(!s.cpuDecode);
    std::string err;

    // The programme is a list of clips: the input plus the extra clips.
    struct Clip { std::string path; double startSec, endSec; int audioStream; std::string subPath; int subStream; double subOffset; std::string ccPath; int ccStream; ClipLook look; ClipTiming timing; };
    std::vector<Clip> clips;
    for (int rep = 0; rep < std::clamp(s.repeat, 1, 99); ++rep)
        clips.push_back({s.input, s.startSec, s.endSec, s.audio.stream, s.subtitlePath, s.subtitleStream, s.subOffsetSec, s.captionPath, s.captionStream, s.look, s.timing});
    for (const ClipSettings& c : s.extraClips)
        if (!c.path.empty())
            for (int rep = 0; rep < std::clamp(c.repeat, 1, 99); ++rep)
                clips.push_back({c.path, c.startSec, c.endSec, c.audioStream, c.subtitlePath, c.subtitleStream, c.subOffsetSec, c.captionPath, c.captionStream, c.look, c.timing});

    // frames = head (black) + content + tail (black); firstFrame is where the clip, black included, starts
    struct Plan { double start = 0.0, pace = 24.0; int64_t frames = 0; int64_t firstFrame = 0; int64_t head = 0, content = 0; };
    std::vector<Plan> plans(clips.size());
    std::vector<std::vector<BitmapCue>> bitmapSubs(clips.size());   // PGS / DVD subtitles, drawn into the picture

    // Clips that are DCP folders: their picture and sound are copied as they are.
    std::vector<std::shared_ptr<DcpClip>> dcps(clips.size());
    {
        KeySource key;
        if (!s.dcpKey.empty()) {
            const std::wstring w = Utf8ToWide(s.dcpKey);
            if (GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES) key.keyFile = w;
            else key.hex = s.dcpKey;
        }
        for (size_t i = 0; i < clips.size(); ++i) {
            if (!IsDcpFolder(Utf8ToWide(clips[i].path))) continue;
            auto d = std::make_shared<DcpClip>();
            if (!d->Open(Utf8ToWide(clips[i].path), key, err, Utf8ToWide(s.dcpOv)) || !d->CheckKeys(err)) { SetMessage(tr("Error (DCP ", "Error (DCP ") + clips[i].path + "): " + err); m_state = (int)JobState::Failed; return; }
            dcps[i] = d;
            if (d->Info().seven) layoutChannels = 8;
            hasHi |= d->Info().hi;
            hasVi |= d->Info().vi;
        }
        if (layoutChannels == 8) s.audio.outChannels = 8;
        soundChannels = SoundFileChannels(layoutChannels, hasHi || hasVi);
        if (!s.signVideo.empty()) soundChannels = 16;   // channel 15
    }

    // The text of further languages and closed captions is read before anything is encoded: a wrong file must not be
    // found out after the main composition has been written.
    {
        auto readable = [&](const std::string& path, const std::string& what) {
            if (path.empty()) return true;
            std::vector<SrtCue> cues;
            std::string e;
            if (ParseSubtitleFile(Utf8ToWide(path), cues, e)) return true;
            SetMessage("Error (" + what + "): " + e);
            m_state = (int)JobState::Failed;
            return false;
        };
        const std::string subs = tr("subtítulos ", "subtitles "), cc = "closed captions ";
        for (const JobSettings::ExtraSubtitle& x : s.extraSubtitles) if (!readable(x.path, subs + x.language)) return;
        for (const JobSettings::ExtraSubtitle& x : s.extraCaptions) if (!readable(x.path, cc + x.language)) return;
        for (const Clip& c : clips) if (!readable(c.ccPath, "closed captions")) return;
    }
    if (!s.subStyle.fontPath.empty()) {   // any file at all was embedded as the subtitle font
        char magic[4] = {};
        std::ifstream f(s.subStyle.fontPath, std::ios::binary);
        f.read(magic, 4);
        if (!f || !(std::memcmp(magic, "\0\1\0\0", 4) == 0 || std::memcmp(magic, "OTTO", 4) == 0 || std::memcmp(magic, "true", 4) == 0 || std::memcmp(magic, "ttcf", 4) == 0)) {
            SetMessage(tr("Error: el archivo de fuente de subtítulos no es TrueType ni OpenType: ", "Error: the subtitle font file is not TrueType or OpenType: ") + WideToUtf8(s.subStyle.fontPath));
            m_state = (int)JobState::Failed;
            return;
        }
    }

    // Opens clip i and works out its trim, pace (speed change) and length in DCP frames.
    auto openClip = [&](size_t i, MediaSource& src, Plan& pl, bool announce) -> bool {
        const Clip& c = clips[i];
        const std::string label = clips.size() > 1 ? tr("Clip ", "Clip ") + std::to_string(i + 1) + ": " : std::string();
        if (dcps[i]) {
            const DcpClipInfo& di = dcps[i]->Info();
            int cw = 0, ch = 0;
            ContainerSize(s.is4k, s.container, cw, ch);
            const std::string what = std::to_string(di.width) + "x" + std::to_string(di.height) + tr(" a ", " at ") + std::to_string(di.frameRate) + " fps" + (di.stereo ? ", 3D" : "");
            if (di.width != cw || di.height != ch || di.frameRate != fps || di.stereo != s.Out3d()) {
                err = label + tr("el DCP es ", "the DCP is ") + what + tr("; se copia sin recodificar, así que el proyecto debe usar el mismo contenedor, resolución, fotogramas por segundo y 2D / 3D", "; it is copied without re-encoding, so the project must use the same container, resolution, frame rate and 2D / 3D");
                return false;
            }
            if (di.channels > 0 && di.soundRate != soundRate) {
                err = label + tr("el sonido del DCP es de ", "the DCP sound is at ") + std::to_string(di.soundRate / 1000) + tr(" kHz; se copia tal cual, así que elija la misma frecuencia de muestreo en el proyecto", " kHz; it is copied as it is, so choose the same sample rate in the project");
                return false;
            }
            if (s.burnSubtitles && (!c.subPath.empty() || c.subStream >= 0)) { err = label + tr("no se pueden grabar subtítulos sobre la imagen copiada de un DCP", "subtitles cannot be burned into the copied picture of a DCP"); return false; }
            const double start = std::max(0.0, c.startSec), length = (double)di.frames / fps;
            const double stop = c.endSec > 0.0 ? std::min(c.endSec, length) : length;
            pl.start = start;
            pl.pace = fps;
            pl.frames = stop > start ? (int64_t)std::llround((stop - start) * fps) : 0;
            pl.frames = std::max<int64_t>(0, std::min(pl.frames, di.frames - (int64_t)std::llround(start * fps)));
            if (announce) SetMessage(label + tr("Fuente: DCP ", "Source: DCP ") + what + ", " + std::to_string(di.channels) + tr(" canal(es) de audio; copiado sin recodificar", " audio channel(s); copied without re-encoding") + (di.encrypted ? " (decrypted)" : ""));
            return true;
        }
        src.SetAudioStream(c.audioStream);
        src.SetAudioBus(layoutChannels);
        src.SetSourcePick(s.audio.pick);
        src.SetAudioRate(soundRate);
        {
            std::string vf = c.look.use && !c.look.filter.empty() ? c.look.filter : s.videoFilter;
            bool bitmap = !c.subPath.empty() && IsBitmapSubtitleFile(c.subPath);
            if (!bitmap && c.subPath.empty() && c.subStream >= 0) {
                MediaInfo mi;
                std::string pe;
                if (ProbeMedia(c.path, mi, pe))
                    for (const StreamInfo& st : mi.subtitles) if (st.index == c.subStream) bitmap = st.bitmap;
            }
            if (bitmap) {
                if (!s.burnSubtitles) { err = label + tr("los subtítulos de imagen (PGS / DVD) solo pueden usarse grabados en la imagen: active esa opción", "picture subtitles (PGS / DVD) can only be used burned into the picture: turn that on"); return false; }
                if (s.stereo == 1 || s.stereo == 2) { err = label + tr("los subtítulos de imagen no se pueden grabar sobre una fuente 3D lado a lado o arriba / abajo", "picture subtitles cannot be burned into a side by side or top / bottom 3D source"); return false; }
                if (bitmapSubs[i].empty()) {
                    const std::string wanted = s.burnedLanguage.empty() ? s.subStyle.language : s.burnedLanguage;
                    std::string chosen;
                    if (!LoadBitmapSubtitles(c.subPath.empty() ? c.path : c.subPath, c.subStream, bitmapSubs[i], err, wanted, &chosen)) { err = label + tr("subtítulos: ", "subtitles: ") + err; return false; }
                    if (announce) SetMessage(label + tr("Subtítulos de imagen", "Picture subtitles") + (chosen.empty() ? std::string() : " (" + chosen + ")") + ": " + std::to_string(bitmapSubs[i].size()));
                }
            }
            if (!bitmap && s.burnSubtitles && (!c.subPath.empty() || c.subStream >= 0)) {
                // libass draws the text into the picture. A script with the chosen style and sync offset is written for it;
                // an ASS / SSA file without offset is used as it is, to keep its own styles.
                std::string file = c.subPath, extra;
                std::string ext = file.size() >= 4 ? file.substr(file.size() - 4) : std::string();
                for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
                auto escape = [](const std::string& p) {   // two levels of escaping: the graph parser, then the filter's own option parser
                    std::string e;
                    for (char ch : p) {
                        if (ch == '\\') e += '/';
                        else if (std::strchr(":,'[];=", ch)) { e += "\\\\"; e += ch; }
                        else e += ch;
                    }
                    return e;
                };
                if (file.empty() || (ext != ".ass" && ext != ".ssa") || c.subOffset != 0.0) {
                    std::vector<SrtCue> cues;
                    std::string pe;
                    const bool read = file.empty() ? ExtractSubtitleStream(c.path, c.subStream, cues, pe) : ParseSubtitleFile(Utf8ToWide(file), cues, pe);
                    if (!read) { err = label + tr("subtítulos: ", "subtitles: ") + pe; return false; }
                    MediaInfo mi;
                    int w = 1920, h = 1080, cw = 0, ch = 0;
                    if (ProbeMedia(c.path, mi, pe) && mi.width > 0 && mi.height > 0) { w = mi.width; h = mi.height; }
                    ContainerCanvas(s.is4k, s.container, cw, ch);
                    const double fill = h * std::min((double)cw / w, (double)ch / h);   // height the picture takes in the container
                    const std::wstring font = s.subStyle.fontPath;
                    wchar_t tmp[MAX_PATH] = {};
                    GetTempPathW(MAX_PATH, tmp);
                    const std::wstring script = std::wstring(tmp) + L"windcp_burn_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(i) + L".ass";
                    std::ofstream out(script, std::ios::binary);
                    out << AssScript(cues, s.subStyle, w, h, c.subOffset, fill > 1.0 ? ch / fill : 1.0, font.empty() ? std::string() : FontFamilyOfFile(font));
                    if (!out) { err = label + tr("no se puede escribir el guion de subtítulos temporal", "cannot write the temporary subtitle script"); return false; }
                    file = WideToUtf8(script);
                    if (!font.empty()) extra = ":fontsdir=" + escape(WideToUtf8(font.substr(0, font.find_last_of(L"\\/"))));
                }
                const std::string esc = escape(file);
                vf += std::string(vf.empty() ? "" : ",") + "subtitles=filename=" + esc + extra;
            }
            src.SetVideoFilter(vf);
        }
        if (!src.Open(c.path, err, s.frameRate)) { err = label + err; return false; }
        src.SetStartTime(std::max(0.0, c.startSec));   // after Open, which resets it
        if (!src.HasVideo()) { err = label + tr("la fuente no tiene pista de vídeo", "no video stream in the source"); return false; }
        if (src.IsBlank() && s.burnSubtitles && (!c.subPath.empty() || c.subStream >= 0)) { err = label + tr("la fuente solo tiene sonido: no hay imagen sobre la que grabar los subtítulos; desactive esa opción para que vayan como pista", "the source has sound only: there is no picture to burn the subtitles into; turn that option off so they travel as a track"); return false; }
        if (announce && src.IsBlank()) SetMessage(label + tr("La fuente solo tiene sonido: la imagen será negra", "The source has sound only: the picture will be black"));
        if (announce && src.HasAudio() && src.AudioChannels() > 8)
            SetMessage(label + tr("La fuente tiene ", "The source has ") + std::to_string(src.AudioChannels()) + tr(" canales de audio: no se mezclan; cada canal del bus toma el canal de origen elegido (por defecto, el del mismo número)",
                                                                                                                " audio channels: they are not downmixed; each bus channel takes the chosen source channel (by default, the one with the same number)"));
        {   // a crop that leaves no picture was silently ignored
            const int* cr = c.look.use ? c.look.crop : s.crop;
            if (!src.IsBlank() && src.Width() > 0 && (cr[0] < 0 || cr[1] < 0 || cr[2] < 0 || cr[3] < 0 || src.Width() - cr[0] - cr[1] < 16 || src.Height() - cr[2] - cr[3] < 16)) {
                err = label + tr("el recorte no deja imagen: la fuente mide ", "the crop leaves no picture: the source is ") + std::to_string(src.Width()) + "x" + std::to_string(src.Height());
                return false;
            }
        }
        if (announce)
            SetMessage(label + tr("Fuente: ", "Source: ") + std::to_string(src.Width()) + "x" + std::to_string(src.Height()) + " " +
                       std::to_string(src.FrameRate()).substr(0, 6) + " fps, " + src.VideoCodecName() +
                       (src.HasAudio() ? ", audio " + src.AudioCodecName() : std::string(tr(", sin audio", ", no audio"))));
        MediaInfo seen;
        std::string probeErr;
        if (announce && !src.IsImageSequence() && !src.IsStillImage() && ProbeMedia(c.path, seen, probeErr)) {
            if (seen.hdr && s.lutPath.empty()) {
                err = label + tr("la fuente es HDR (PQ o HLG) y un DCP normal es SDR: se vería lavada y oscura. Cargue una LUT de HDR a Rec.709 (Imagen > LUT)", "the source is HDR (PQ or HLG) and a normal DCP is SDR: it would look washed out and dark. Load an HDR to Rec.709 LUT (Picture > LUT)");
                return false;
            }
            if (seen.interlaced) SetMessage(label + tr("Fuente entrelazada: se desentrelaza (bwdif)", "Interlaced source: deinterlaced (bwdif)"));
        }
        double pace = fps;   // output frames per source second
        if (s.matchSpeed || c.timing.fps > 0.0) {
            const double sf = c.timing.fps > 0.0 ? c.timing.fps : src.FrameRate();
            if (sf > 1.0 && (c.timing.fps > 0.0 || std::fabs(sf - fps) / fps <= 0.10)) {
                pace = sf;
                if (announce) SetMessage(label + tr("Cambio de velocidad: ", "Speed change: ") + std::to_string(sf).substr(0, 7) + " -> " + std::to_string(fps) +
                                         tr(" fps (el sonido sigue a la imagen)", " fps (sound follows the picture)"));
            } else if (announce) {
                SetMessage(label + tr("Cambio de velocidad ignorado: la cadencia de la fuente difiere más de un 10 % de la del DCP", "Speed change ignored: the source rate differs more than 10 % from the DCP rate"));
            }
        }
        if (announce && pace == fps && !src.IsStillImage() && !src.IsImageSequence() && std::fabs(src.FrameRate() - fps) > 0.005)
            SetMessage(label + tr("Aviso: la fuente va a ", "Warning: the source runs at ") + std::to_string(src.FrameRate()).substr(0, 6) + tr(" fps y el DCP a ", " fps and the DCP at ") + std::to_string(fps) +
                       tr("; se repetirán u omitirán fotogramas (tirones en la sala). Use el cambio de velocidad o la misma cadencia", "; pictures will be repeated or dropped (judder on screen). Use the speed change or the same frame rate"));
        const double srcDur = src.DurationSeconds();
        const double start = std::max(0.0, c.startSec);
        double stop = c.endSec > 0.0 ? c.endSec : srcDur;
        if (src.IsStillImage()) {   // a still has no length: it is held for the requested time (default 5 s)
            if (c.endSec <= 0.0) { stop = start + 5.0; if (announce) SetMessage(label + tr("Imagen fija: se mantiene 5 s (cambie el final del recorte para variarlo)", "Still image: held for 5 s (set the trim end to change it)")); }
        } else if (srcDur > 0.0) {
            stop = std::min(stop, srcDur);
        }
        if (announce && src.IsImageSequence()) SetMessage(label + tr("Secuencia de imágenes a ", "Image sequence at ") + std::to_string(s.frameRate) + " fps");
        pl.start = start;
        pl.pace = pace;
        pl.frames = stop > start ? (int64_t)std::llround((stop - start) * pace) : 0;
        return true;
    };

    int64_t totalFrames = 0;
    for (size_t i = 0; i < clips.size(); ++i) {
        MediaSource probe;
        if (!openClip(i, probe, plans[i], true)) { SetMessage(tr("Error: ", "Error: ") + err); m_state = (int)JobState::Failed; return; }
        Plan& p = plans[i];
        const ClipTiming& t = clips[i].timing;
        if (dcps[i] && t.fps > 0) { SetMessage(tr("Error: no se puede cambiar la velocidad de un clip DCP, que se copia fotograma a fotograma", "Error: the speed of a DCP clip cannot be changed, it is copied frame by frame")); m_state = (int)JobState::Failed; return; }
        if (p.frames <= 0) {   // a clip trimmed to nothing used to vanish from the programme without a word
            SetMessage(tr("Error: el recorte del clip ", "Error: the trim of clip ") + std::to_string(i + 1) + tr(" no deja nada: revise el inicio y el fin", " leaves nothing: check its start and end"));
            m_state = (int)JobState::Failed;
            return;
        }
        p.content = p.frames;
        p.head = (int64_t)std::llround(std::clamp(t.blackBefore, 0.0, 3600.0) * fps);
        p.frames = p.head + p.content + (int64_t)std::llround(std::clamp(t.blackAfter, 0.0, 3600.0) * fps);
        p.firstFrame = totalFrames;
        totalFrames += p.frames;
    }
    for (size_t i = 0; i < clips.size(); ++i) {   // what needs new pixels or new sound cannot touch a copied clip
        if (!dcps[i]) continue;
        if (i == 0 && !s.stems.empty()) { SetMessage(tr("Error: no se pueden mezclar archivos de audio adicionales en un clip DCP", "Error: extra audio files cannot be mixed into a DCP clip")); m_state = (int)JobState::Failed; return; }
    }
    if (totalFrames < fps) { SetMessage(tr("Error: el programa dura menos de 1 segundo, el mínimo de una bobina (SMPTE ST 429-7)", "Error: the programme is shorter than 1 second, the minimum length of a reel (SMPTE ST 429-7)")); m_state = (int)JobState::Failed; return; }
    m_total = totalFrames;
    {   // a marker with an unknown name or outside the programme would be written wrong or not at all
        static const char* const names[] = {"FFTC", "LFTC", "FFOI", "LFOI", "FFEC", "LFEC", "FFMC", "LFMC", "FFOC", "LFOC"};
        for (const auto& mk : s.markers) {
            const bool known = std::any_of(std::begin(names), std::end(names), [&](const char* n) { return mk.first == n; });
            const int64_t at = (int64_t)std::llround(mk.second * fps);
            if (!known || at < 0 || at >= totalFrames) {
                SetMessage(tr("Error: el marcador ", "Error: marker ") + mk.first + (known ? tr(" cae fuera del programa", " falls outside the programme") : tr(" no es un marcador SMPTE", " is not an SMPTE marker")));
                m_state = (int)JobState::Failed;
                return;
            }
        }
    }
    // Timeline seconds (source time, black included, as the clips follow each other) -> frame of the programme.
    auto toFrame = [&](double t) -> int64_t {
        double from = 0.0;
        for (const Plan& p : plans) {
            const double head = (double)p.head / fps, tail = (double)(p.frames - p.head - p.content) / fps;
            const double body = p.pace > 0 ? (double)p.content / p.pace : 0.0, end = from + head + body + tail;
            if (t < end) {
                const double u = t - from;
                if (u < head) return p.firstFrame + (int64_t)std::llround(u * fps);
                if (u < head + body) return p.firstFrame + p.head + (int64_t)std::llround((u - head) * p.pace);
                return p.firstFrame + p.head + p.content + (int64_t)std::llround((u - head - body) * fps);
            }
            from = end;
        }
        return totalFrames + (int64_t)std::llround((t - from) * fps);
    };
    SoundBed bed;
    if (s.freeTracks) {
        for (size_t i = 0; i < clips.size(); ++i)
            if (dcps[i]) { SetMessage(tr("Error: no se pueden usar pistas independientes de sonido y subtítulos con un clip DCP, que se copia tal cual", "Error: independent sound and subtitle tracks cannot be used with a DCP clip, which is copied as it is")); m_state = (int)JobState::Failed; return; }
        for (const TrackSeg& g : s.segments) {
            if (g.kind != kSegSound && g.kind != kSegStem) continue;
            SoundBed::Piece p;
            p.seg = g;
            p.first = std::max<int64_t>(0, toFrame(g.at));
            p.last = std::min<int64_t>(totalFrames, toFrame(g.at + g.len));
            for (const Plan& pl : plans) if (p.first >= pl.firstFrame && p.first < pl.firstFrame + pl.frames) p.pace = pl.pace;
            if (p.last > p.first) bed.pieces.push_back(std::move(p));
        }
    }
    // The cues of an independent track, placed as its pieces say.
    auto placedCues = [&](int kind, const std::string& path, std::vector<SubtitleCue>& out) -> bool {
        std::vector<SrtCue> srt;
        if (!ParseSubtitleFile(Utf8ToWide(path), srt, err)) return false;
        for (const TrackSeg& g : s.segments) {
            if (g.kind != kind || g.path != path) continue;
            for (const SrtCue& cue : srt) {
                const double a = std::max(cue.start, g.in), b = std::min(cue.end, g.in + g.len);
                if (b <= a) continue;
                const int64_t fa = std::max<int64_t>(0, toFrame(g.at + a - g.in)), fb = std::min<int64_t>(totalFrames, toFrame(g.at + b - g.in));
                if (fb > fa) out.push_back({fa, fb, cue.text});
            }
        }
        std::sort(out.begin(), out.end(), [](const SubtitleCue& x, const SubtitleCue& y) { return x.startFrame < y.startFrame; });
        return true;
    };
    if (clips.size() > 1) SetMessage(tr("Lista de reproducción: ", "Playlist: ") + std::to_string(clips.size()) + " clips, " + std::to_string(totalFrames) + tr(" fotogramas", " frames"));

    int canvasW = 0, canvasH = 0;
    ContainerSize(s.is4k, s.container, canvasW, canvasH);

    GpuConverter gpu;
    if (!gpu.Init(err)) { SetMessage(tr("Error (CUDA): ", "Error (CUDA): ") + err); m_state = (int)JobState::Failed; return; }
    SetMessage("GPU: " + gpu.DeviceName());
    PictureOptions basePo;
    {
        PictureOptions po = s.pic;
        if (!s.lutPath.empty()) {
            if (!LoadCubeLut(Utf8ToWide(s.lutPath), po.lut, po.lutSize, err)) { SetMessage(tr("Error (LUT): ", "Error (LUT): ") + err); m_state = (int)JobState::Failed; return; }
            SetMessage("LUT: " + std::to_string(po.lutSize) + tr("^3 puntos", "^3 points"));
        }
        basePo = po;
        if (!gpu.SetOptions(po, err)) { SetMessage(tr("Error (CUDA): ", "Error (CUDA): ") + err); m_state = (int)JobState::Failed; return; }
        if (!s.videoFilter.empty()) SetMessage(tr("Filtros de vídeo: ", "Video filters: ") + s.videoFilter);
    }

    J2kEncoder enc;
    const int codedRate = fps * (s.Out3d() ? 2 : 1);   // codestreams per second: the 250 Mbit/s cover both eyes of 3D
    if (!enc.Open(canvasW, canvasH, s.is4k, codedRate, err, s.maxMbps)) { SetMessage(tr("Error: ", "Error: ") + err); m_state = (int)JobState::Failed; return; }
    // JPEG 2000 on the GPU (nvJPEG2000) when available: the XYZ planes never leave GPU memory. Several frames are
    // converted and encoded at once, as many as the free graphics memory and the processor allow.
    EncodePool pool;
    bool useGpuJ2k = false;
    enc.SetVisualWeighting(s.visualWeighting);
    if (!s.cpuJ2k && !s.visualWeighting) {
        std::string why;
        EncodePoolSettings ps;
        ps.canvasW = canvasW;
        ps.canvasH = canvasH;
        ps.is4k = s.is4k;
        ps.codedRate = codedRate;
        ps.maxMbps = s.maxMbps;
        ps.workers = s.gpuWorkers;
        useGpuJ2k = pool.Open(ps, why);
        if (!useGpuJ2k) SetMessage(tr("JPEG 2000 en la CPU (", "JPEG 2000 on the CPU (") + why + ")");
    }
    SetMessage(useGpuJ2k ? tr("Codificador JPEG 2000: GPU (CUDA, nvJPEG2000; ", "JPEG 2000 encoder: GPU (CUDA, nvJPEG2000; ") + pool.Note() + ")" : tr("Codificador JPEG 2000: CPU (OpenJPEG)", "JPEG 2000 encoder: CPU (OpenJPEG)"));
    if (useGpuJ2k) SetMessage(tr("Fotogramas en paralelo en la GPU: ", "Frames encoded at once on the GPU: ") + std::to_string(pool.Workers()) + " (" + std::to_string(pool.FreeVramMb()) + tr(" MB de VRAM libre)", " MB of graphics memory free)"));

    {   // SHCreateDirectoryEx needs an absolute path
        wchar_t full[MAX_PATH * 4];
        const DWORD n = GetFullPathNameW(s.outputRoot.c_str(), (DWORD)(sizeof(full) / sizeof(full[0])), full, nullptr);
        if (n > 0 && n < sizeof(full) / sizeof(full[0])) s.outputRoot = full;
    }
    SHCreateDirectoryExW(nullptr, s.outputRoot.c_str(), nullptr);
    // The J2K stream never exceeds 250 Mbit/s: that bounds the size of the package.
    {
        ULARGE_INTEGER freeBytes{};
        ResumableRun kept;
        const int64_t toWrite = FindResumableRun(asAsked, kept) ? std::max<int64_t>(0, totalFrames - kept.frames) : totalFrames;
        const double need = (double)toWrite * (250e6 / 8.0 / fps) * 0.8 + (double)toWrite * samplesPerFrame * 18.0;
        if (GetDiskFreeSpaceExW(s.outputRoot.c_str(), &freeBytes, nullptr, nullptr) && (double)freeBytes.QuadPart < need) {
            char b[200];
            std::snprintf(b, sizeof(b), tr("Error: no hay espacio suficiente en la carpeta de salida: se necesitan unos %.1f GB y hay %.1f GB libres", "Error: not enough disk space in the output folder: about %.1f GB needed, %.1f GB free"),
                          need / 1e9, (double)freeBytes.QuadPart / 1e9);
            SetMessage(b);
            m_state = (int)JobState::Failed;
            return;
        }
    }
    const std::string defaultName = SafeFileName(s.title) + "_" + (s.is4k ? "4K" : "2K") + "_" +
                                    ContainerName(s.container) + "_" + std::to_string(fps) + "fps";
    if (s.dcncName && s.sourceW <= 0) {
        MediaInfo mi;
        std::string pe;
        if (ProbeMedia(s.input, mi, pe)) { s.sourceW = mi.width; s.sourceH = mi.height; }
    }
    std::string folderName = s.dcncName ? IsdcfName(s)
                                   : (!s.nameTemplate.empty() ? ExpandName(s.nameTemplate, s) : defaultName);
    // an interrupted run of this same conversion keeps its folder, even if the name would be another one today
    ResumableRun earlier;
    if (FindResumableRun(asAsked, earlier)) folderName = WideToUtf8(earlier.folder.substr(earlier.folder.find_last_of(L'\\') + 1));
    DcpSettings ds;
    ds.folder = s.outputRoot + L"\\" + Utf8ToWide(folderName);
    const bool blankTitle = s.title.find_first_not_of(" \t\r\n") == std::string::npos;
    ds.title = blankTitle ? folderName : s.title;
    if (s.dcncName) {   // ContentTitleText and the AnnotationTexts carry the naming convention string (DCNC, RDD 52 8.1)
        ds.title = folderName;
        ds.fullTitle = s.title;
    }
    ds.interop = s.standard == 1;
    {
        int nKinds = 0;
        const ContentKindInfo* kinds = ContentKinds(nKinds);
        ds.contentKind = kinds[std::clamp(s.contentKind, 0, nKinds - 1)].name;
    }
    ds.issuer = s.issuer;
    ds.creator = s.creator;
    ds.annotation = s.annotation;
    ds.contentVersion = s.contentVersion;
    ds.meta = s.meta;
    ds.ratingAgency = s.ratingAgency;
    ds.ratingLabel = s.ratingLabel;
    ds.subStyle = s.subStyle;
    ds.filesByTitle = s.filesByTitle;
    ds.noMca = s.noMca;
    ds.markerNotes = s.markerNotes;
    for (const auto& mk : s.markers) ds.markers.push_back({mk.first, (int64_t)std::llround(mk.second * fps)});
    if (s.encrypt || s.sign) {
        auto signer = std::make_shared<Signer>();
        if (!LoadOrCreateSigner(*signer, false, err)) { SetMessage(tr("Error (certificados): ", "Error (certificates): ") + err); m_state = (int)JobState::Failed; return; }
        ds.signer = signer;
        ds.encrypt = s.encrypt;
        ds.clearTracks = s.clearTracks;
        ds.sign = true;
        SetMessage(tr("Firmando como ", "Signing as ") + signer->leaf.subjectCommonName + (s.encrypt ? tr(", imagen, sonido y subtítulos cifrados (AES-128, HMAC)", ", picture, sound and subtitles encrypted (AES-128, HMAC)") : ""));
    }
    ds.frameRate = fps;
    ds.canvasWidth = canvasW;
    ds.canvasHeight = canvasH;
    ds.is4k = s.is4k;
    ds.stereo = s.Out3d();
    if (ds.stereo && ds.interop) { SetMessage(tr("Error: los DCP 3D se escriben como SMPTE; cambie el estándar", "Error: 3D DCPs are written as SMPTE; switch the standard")); m_state = (int)JobState::Failed; return; }
    ds.totalFrames = totalFrames;
    ds.soundChannels = soundChannels;
    ds.soundRate = soundRate;
    ds.sevenOne = layoutChannels == 8;
    SignLanguageEncoder sign;
    const bool signing = !s.signVideo.empty();
    if (signing && soundRate != 48000) { SetMessage(tr("Error: el vídeo en lengua de signos necesita sonido a 48 kHz", "Error: sign language video needs 48 kHz sound")); m_state = (int)JobState::Failed; return; }
    if (signing) {
        if (ds.interop) { SetMessage(tr("Error: el vídeo en lengua de signos requiere un DCP SMPTE", "Error: sign language video needs a SMPTE DCP")); m_state = (int)JobState::Failed; return; }
        for (const JobSettings::Stem& st : s.stems)
            if (st.channel == kDcpSign) { SetMessage(tr("Error: el canal 15 está ocupado por el vídeo en lengua de signos; quite el archivo de audio asignado a él", "Error: channel 15 is taken by the sign language video; remove the audio file routed to it")); m_state = (int)JobState::Failed; return; }
        if (s.signLanguage.empty()) { SetMessage(tr("Error: indique la lengua de signos del vídeo (por ejemplo, ssp)", "Error: give the sign language of the video (for example ssp)")); m_state = (int)JobState::Failed; return; }
        if (!sign.Open(s.signVideo, err)) { SetMessage(tr("Error (vídeo en lengua de signos): ", "Error (sign language video): ") + err); m_state = (int)JobState::Failed; return; }
        ds.signLanguage = s.signLanguage;
        SetMessage(tr("Vídeo en lengua de signos (", "Sign language video (") + s.signLanguage + tr("): canal 15, VP9 480x640", "): channel 15, VP9 480x640"));
    }
    // puts the block stream in channel 15 of one frame of sound, over whatever was there
    auto addSign = [&](std::vector<int32_t>& sound, int64_t timelineFrame, int perFrame) -> bool {
        if (!signing) return true;
        std::vector<int32_t> ch;
        if (!sign.Read(timelineFrame * perFrame, (size_t)perFrame, ch, err)) { SetMessage(tr("Error (vídeo en lengua de signos): ", "Error (sign language video): ") + err); return false; }
        for (int i = 0; i < perFrame && (size_t)(i + 1) * soundChannels <= sound.size(); ++i) sound[(size_t)i * soundChannels + kDcpSign] = ch[(size_t)i];
        return true;
    };
    ds.soundHi = hasHi;
    ds.soundVi = hasVi;
    {   // reels: fixed length, or at the given cut points / clip boundaries / chapters
        std::vector<int64_t> cuts;
        for (double c : s.reelCuts) cuts.push_back((int64_t)std::llround(c * fps));
        if (s.reelAtClips) for (size_t i = 1; i < clips.size(); ++i) cuts.push_back(plans[i].firstFrame);
        if (s.reelAtChapters) {
            MediaInfo mi;
            std::string pe;
            if (ProbeMedia(clips[0].path, mi, pe))
                for (const ChapterInfo& ch : mi.chapters) cuts.push_back(plans[0].head + (int64_t)std::llround((ch.start - plans[0].start) * plans[0].pace));
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::remove_if(cuts.begin(), cuts.end(), [&](int64_t c) { return c <= 0 || c >= totalFrames; }), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
        const int64_t fixedLength = s.reelSeconds > 0 ? std::max<int64_t>(fps, (int64_t)std::llround(s.reelSeconds * fps)) : 0;
        const bool shortTail = cuts.empty() && fixedLength > 0 && totalFrames % fixedLength > 0 && totalFrames % fixedLength < fps;
        if (shortTail)   // the last reel would be too short: it joins the one before it
            for (int64_t at = fixedLength; at + fps <= totalFrames; at += fixedLength) cuts.push_back(at);
        {   // no reel may be shorter than 1 second (SMPTE ST 429-7)
            std::vector<int64_t> kept;
            for (const int64_t c : cuts)
                if (c - (kept.empty() ? 0 : kept.back()) >= fps && totalFrames - c >= fps) kept.push_back(c);
            if (kept.size() != cuts.size() || shortTail)
                SetMessage(tr("Aviso: se omiten los cortes que dejarían una bobina de menos de 1 segundo (SMPTE ST 429-7)", "Warning: cuts that would leave a reel shorter than 1 second are dropped (SMPTE ST 429-7)"));
            cuts.swap(kept);
        }
        if (!cuts.empty()) {
            ds.reelStarts = cuts;
            SetMessage(tr("Bobinas: ", "Reels: ") + std::to_string(cuts.size() + 1) + tr(" (en los puntos de corte elegidos)", " (at the chosen cut points)"));
        } else {
            ds.reelFrames = shortTail ? 0 : fixedLength;
        }
    }
    // Subtitles of every clip, moved to the DCP timeline. Source seconds -> frames of the clip -> programme frames.
    for (size_t ci = 0; ci < clips.size(); ++ci) {
        const Clip& c = clips[ci];
        std::vector<SrtCue> srt;
        if (dcps[ci] && c.subPath.empty() && c.subStream < 0) {   // the DCP's own subtitles stay a subtitle track
            std::vector<SubtitleCue> cues;
            if (!dcps[ci]->TimedText(false, cues, err)) { SetMessage(tr("Error (subtítulos del DCP): ", "Error (DCP subtitles): ") + err); m_state = (int)JobState::Failed; return; }
            const Plan& pl = plans[ci];
            const int64_t from = (int64_t)std::llround(pl.start * fps);
            size_t added = 0;
            for (const SubtitleCue& cue : cues) {
                const int64_t a = std::max<int64_t>(cue.startFrame - from, 0), b = std::min<int64_t>(cue.endFrame - from, pl.content);
                if (b > a) { ds.subtitles.push_back({pl.firstFrame + pl.head + a, pl.firstFrame + pl.head + b, cue.text}); ++added; }
            }
            if (added) SetMessage(tr("Subtítulos del clip DCP: ", "Subtitles of the DCP clip: ") + std::to_string(added) + tr(" líneas (escritas con el estilo del proyecto)", " cues (written with the project's style)"));
            continue;
        }
        if (s.burnSubtitles) continue;   // already in the picture
        if (!c.subPath.empty() && s.Seeded(kSegSub, c.subPath)) continue;   // placed by its own pieces, below
        if (!c.subPath.empty()) {
            if (!ParseSubtitleFile(Utf8ToWide(c.subPath), srt, err)) { SetMessage(tr("Error (subtítulos): ", "Error (subtitles): ") + err); m_state = (int)JobState::Failed; return; }
        } else if (c.subStream >= 0) {
            if (!ExtractSubtitleStream(c.path, c.subStream, srt, err)) { SetMessage(tr("Error (pista de subtítulos): ", "Error (subtitle track): ") + err); m_state = (int)JobState::Failed; return; }
        } else continue;
        const Plan& pl = plans[ci];
        size_t before = ds.subtitles.size();
        for (const SrtCue& cue : srt) {
            int64_t a = (int64_t)std::llround((cue.start + c.subOffset - pl.start) * pl.pace);
            int64_t b = (int64_t)std::llround((cue.end + c.subOffset - pl.start) * pl.pace);
            if (b <= 0 || a >= pl.content) continue;
            a = std::max<int64_t>(a, 0);
            b = std::min<int64_t>(b, pl.content);
            if (b > a) ds.subtitles.push_back({pl.firstFrame + pl.head + a, pl.firstFrame + pl.head + b, cue.text});
        }
        SetMessage("Subtitles" + (clips.size() > 1 ? " (clip " + std::to_string(ci + 1) + ")" : std::string()) + ": " +
                   std::to_string(ds.subtitles.size() - before) + tr(" líneas", " cues"));
        const size_t outside = srt.size() - (ds.subtitles.size() - before);
        if (outside > 0)   // a wrong offset or the wrong file shows here; with a trimmed clip it is expected
            SetMessage(tr("Aviso: ", "Warning: ") + std::to_string(outside) + tr(" línea(s) de subtítulos caen fuera del tramo usado y no se incluyen", " subtitle cue(s) fall outside the part used and are not included"));
    }
    if (s.freeTracks && !s.burnSubtitles && s.Seeded(kSegSub, s.subtitlePath)) {
        if (!placedCues(kSegSub, s.subtitlePath, ds.subtitles)) { SetMessage(tr("Error (subtítulos): ", "Error (subtitles): ") + err); m_state = (int)JobState::Failed; return; }
        std::stable_sort(ds.subtitles.begin(), ds.subtitles.end(), [](const SubtitleCue& x, const SubtitleCue& y) { return x.startFrame < y.startFrame; });
        SetMessage(tr("Subtítulos (pista independiente): ", "Subtitles (independent track): ") + std::to_string(ds.subtitles.size()) + tr(" líneas", " cues"));
    }
    // Closed captions: the same conversion into their own track.
    ds.captionLanguage = s.captionLanguage;
    for (size_t ci = 0; ci < clips.size(); ++ci) {
        const Clip& c = clips[ci];
        std::vector<SrtCue> srt;
        if (dcps[ci] && c.ccPath.empty() && c.ccStream < 0) {
            std::vector<SubtitleCue> cues;
            if (!dcps[ci]->TimedText(true, cues, err)) { SetMessage(tr("Error (captions del DCP): ", "Error (DCP captions): ") + err); m_state = (int)JobState::Failed; return; }
            const Plan& pl = plans[ci];
            const int64_t from = (int64_t)std::llround(pl.start * fps);
            for (const SubtitleCue& cue : cues) {
                const int64_t a = std::max<int64_t>(cue.startFrame - from, 0), b = std::min<int64_t>(cue.endFrame - from, pl.content);
                if (b > a) ds.captions.push_back({pl.firstFrame + pl.head + a, pl.firstFrame + pl.head + b, cue.text});
            }
            continue;
        }
        if (!c.ccPath.empty()) {
            if (s.Seeded(kSegCc, c.ccPath)) continue;
            if (!ParseSubtitleFile(Utf8ToWide(c.ccPath), srt, err)) { SetMessage(tr("Error (closed captions): ", "Error (closed captions): ") + err); m_state = (int)JobState::Failed; return; }
        } else if (c.ccStream >= 0) {
            if (!ExtractSubtitleStream(c.path, c.ccStream, srt, err)) { SetMessage(tr("Error (pista de closed captions): ", "Error (closed caption track): ") + err); m_state = (int)JobState::Failed; return; }
        } else continue;
        const Plan& pl = plans[ci];
        size_t before = ds.captions.size();
        for (const SrtCue& cue : srt) {
            int64_t a = (int64_t)std::llround((cue.start + c.subOffset - pl.start) * pl.pace);
            int64_t b = (int64_t)std::llround((cue.end + c.subOffset - pl.start) * pl.pace);
            if (b <= 0 || a >= pl.content) continue;
            a = std::max<int64_t>(a, 0);
            b = std::min<int64_t>(b, pl.content);
            if (b > a) ds.captions.push_back({pl.firstFrame + pl.head + a, pl.firstFrame + pl.head + b, cue.text});
        }
        SetMessage("Closed captions" + (clips.size() > 1 ? " (clip " + std::to_string(ci + 1) + ")" : std::string()) + ": " + std::to_string(ds.captions.size() - before) + tr(" líneas", " cues"));
    }
    if (s.Seeded(kSegCc, s.captionPath)) {
        if (!placedCues(kSegCc, s.captionPath, ds.captions)) { SetMessage(tr("Error (closed captions): ", "Error (closed captions): ") + err); m_state = (int)JobState::Failed; return; }
        std::stable_sort(ds.captions.begin(), ds.captions.end(), [](const SubtitleCue& x, const SubtitleCue& y) { return x.startFrame < y.startFrame; });
        SetMessage(tr("Closed captions (pista independiente): ", "Closed captions (independent track): ") + std::to_string(ds.captions.size()) + tr(" líneas", " cues"));
    }
    for (const JobSettings::ExtraSubtitle& x : s.extraCaptions) {   // timed on the input file, wherever it plays
        if (x.path.empty()) continue;
        std::vector<SrtCue> srt;
        if (!ParseSubtitleFile(Utf8ToWide(x.path), srt, err)) { SetMessage(tr("Error (closed captions ", "Error (closed captions ") + x.language + "): " + err); m_state = (int)JobState::Failed; return; }
        CaptionTrack track;
        track.language = x.language;
        const bool placed = s.Seeded(kSegCcExtra, x.path);
        if (placed && !placedCues(kSegCcExtra, x.path, track.cues)) { SetMessage(tr("Error (closed captions ", "Error (closed captions ") + x.language + "): " + err); m_state = (int)JobState::Failed; return; }
        for (size_t ci = 0; ci < clips.size() && !placed; ++ci) {
            if (clips[ci].path != s.input) continue;
            const Plan& pl = plans[ci];
            for (const SrtCue& cue : srt) {
                const int64_t a = std::max<int64_t>(0, (int64_t)std::llround((cue.start + x.offsetSec - pl.start) * pl.pace));
                const int64_t b = std::min<int64_t>(pl.content, (int64_t)std::llround((cue.end + x.offsetSec - pl.start) * pl.pace));
                if (b > a) track.cues.push_back({pl.firstFrame + pl.head + a, pl.firstFrame + pl.head + b, cue.text});
            }
        }
        SetMessage(tr("Closed captions ", "Closed captions ") + x.language + ": " + std::to_string(track.cues.size()) + tr(" líneas", " cues"));
        if (!track.cues.empty()) ds.extraCaptions.push_back(std::move(track));
    }
    if ((!ds.subtitles.empty() || !ds.captions.empty() || !ds.extraCaptions.empty()) && ds.subStyle.fontPath.empty()) {
        // A SMPTE subtitle with text must load a font: the included one unless the user chose another.
        ds.subStyle.fontPath = DefaultSubtitleFont();
        if (ds.subStyle.fontPath.empty()) SetMessage(tr("Aviso: no se incrusta ninguna fuente de subtítulos; los reproductores usarán la suya", "Warning: no subtitle font is embedded; players will use their own"));
        else SetMessage(tr("No se eligió fuente de subtítulos: se incrusta ", "No subtitle font chosen: embedding ") + WideToUtf8(ds.subStyle.fontPath) + tr(" (compruebe que su licencia permite distribuirla en un DCP)", " (check that its licence lets you distribute it in a DCP)"));
    }
    SetOutputFolder(ds.folder);
    // What is in the folder before this run: aborting with "delete" leaves it alone.
    auto listFolder = [&]() {
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((ds.folder + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return names;
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName); } while (FindNextFileW(h, &fd));
        FindClose(h);
        return names;
    };
    const std::vector<std::wstring> before = listFolder();
    const std::wstring partialPic = L"_windcp_partial_pic.mxf", partialSnd = L"_windcp_partial_snd.mxf";
    std::vector<std::wstring> ours = {L"_windcp_resume.txt", partialPic, partialSnd};   // plus finished reels of an earlier run
    std::vector<std::wstring> beside;   // files written next to the folder
    auto discardAll = [&]() {
        for (const std::wstring& name : listFolder())
            if (std::find(before.begin(), before.end(), name) == before.end() || std::find(ours.begin(), ours.end(), name) != ours.end())
                DeleteFileW((ds.folder + L"\\" + name).c_str());
        for (const std::wstring& f : beside) DeleteFileW(f.c_str());
        RemoveDirectoryW(ds.folder.c_str());   // only if nothing else is in it
        SetMessage(tr("Conversión abortada: se han eliminado sus archivos", "Conversion aborted: its files have been deleted"));
    };

    // the files of a package are written by code that stops at the Windows path limit (260): say so before working
    {
        wchar_t full[4096] = {};
        const DWORD n = GetFullPathNameW(ds.folder.c_str(), 4096, full, nullptr);
        if (n + 48 >= MAX_PATH) {
            SetMessage(tr("Error: la ruta de salida es demasiado larga para los archivos del DCP; elija una carpeta más corta o un título más breve",
                          "Error: the output path is too long for the files of the DCP; choose a shorter folder or title"));
            m_state = (int)JobState::Failed;
            return;
        }
    }
    // two conversions into one folder would mix their files and their journal: the first one holds a lock beside it
    SHCreateDirectoryExW(nullptr, s.outputRoot.c_str(), nullptr);
    struct FolderLock {
        HANDLE h;
        ~FolderLock() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    } folderLock{CreateFileW((ds.folder + L".lock").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr)};
    if (folderLock.h == INVALID_HANDLE_VALUE && (GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_ACCESS_DENIED)) {
        SetMessage(tr("Error: otra conversión de WinDCP está escribiendo en esa carpeta", "Error: another WinDCP conversion is writing into that folder"));
        m_state = (int)JobState::Failed;
        return;
    }
    DcpPackage pkg;
    if (!pkg.Begin(ds, err)) { SetMessage(tr("Error: ", "Error: ") + err); m_state = (int)JobState::Failed; return; }

    // ---- resume journal: one line per finished reel, keyed by a fingerprint of the settings ----
    const std::wstring journalPath = ds.folder + L"\\_windcp_resume.txt";
    const std::string jobKey = ResumeKey(asAsked);
    const std::string shape = "|" + std::to_string(totalFrames) + "|" + std::to_string(ds.reelFrames);
    const std::string fingerprint = TextHash(jobKey + shape);
    JobSettings older = s;   // journals written by earlier builds were keyed on the whole project text
    older.resume = false;
    const std::string olderFingerprint = TextHash(ProjectText(older) + shape);
    const bool canResume = !s.encrypt;
    const bool inReels = ds.reelFrames > 0 || !ds.reelStarts.empty();
    const bool hadJournal = GetFileAttributesW(journalPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    int64_t skipFrames = 0, partialFrames = 0;
    bool partialSound = false;
    {
        std::vector<std::pair<std::string, std::string>> done;   // picture, sound files of finished reels
        std::vector<int64_t> doneFrames;
        if (canResume && s.resume) {
            std::ifstream jf(journalPath);
            std::string line;
            bool match = false;
            while (std::getline(jf, line)) {
                if (line.compare(0, 4, "fp1=") == 0) match = line.substr(4) == fingerprint || line.substr(4) == olderFingerprint;
                else if (match && line.compare(0, 5, "part=") == 0) {   // the unfinished reel of an aborted run
                    const size_t bar = line.find('|');
                    partialFrames = std::atoll(line.c_str() + 5);
                    partialSound = bar != std::string::npos && line.substr(bar + 1) == "1";
                }
                else if (match && line.compare(0, 5, "reel=") == 0) {
                    partialFrames = 0;   // that reel was finished later
                    std::stringstream ls(line.substr(5));
                    std::string pic, snd, fr;
                    std::getline(ls, pic, '|'); std::getline(ls, snd, '|'); std::getline(ls, fr, '|');
                    done.push_back({pic, snd});
                    doneFrames.push_back(std::atoll(fr.c_str()));
                }
            }
            // each finished reel must still be on disk, in order, and cover whole reels
            size_t good = 0;
            for (; good < done.size(); ++good) {
                const std::wstring pp = ds.folder + L"\\" + Utf8ToWide(done[good].first);
                if (GetFileAttributesW(pp.c_str()) == INVALID_FILE_ATTRIBUTES) break;
                if (!done[good].second.empty() && GetFileAttributesW((ds.folder + L"\\" + Utf8ToWide(done[good].second)).c_str()) == INVALID_FILE_ATTRIBUTES) break;
            }
            if (good < done.size()) partialFrames = 0;
            done.resize(good);
            if (GetFileAttributesW((ds.folder + L"\\" + partialPic).c_str()) == INVALID_FILE_ATTRIBUTES ||
                (partialSound && GetFileAttributesW((ds.folder + L"\\" + partialSnd).c_str()) == INVALID_FILE_ATTRIBUTES)) partialFrames = 0;
        }
        if (!partialFrames) {
            DeleteFileW((ds.folder + L"\\" + partialPic).c_str());
            DeleteFileW((ds.folder + L"\\" + partialSnd).c_str());
        }
        for (const auto& d : done) { ours.push_back(Utf8ToWide(d.first)); ours.push_back(Utf8ToWide(d.second)); }
        // start the journal again (finished reels first), then drop leftovers of the interrupted reel
        {
            std::ofstream jf(journalPath, std::ios::trunc);
            jf << "fp1=" << fingerprint << "\n";
            jf << "job=" << jobKey << "|" << totalFrames << "\n";
            for (size_t i = 0; i < done.size(); ++i) jf << "reel=" << done[i].first << "|" << done[i].second << "|" << doneFrames[i] << "\n";
            if (partialFrames) jf << "part=" << partialFrames << "|" << (partialSound ? 1 : 0) << "\n";
        }
        if ((canResume && inReels) || hadJournal) {
            WIN32_FIND_DATAW fd;
            for (const wchar_t* pat : {L"\\PIC_*.mxf", L"\\SND_*.mxf", L"\\SUB_*", L"\\FONT_*", L"\\CPL_*.xml", L"\\PKL_*.xml", L"\\ASSETMAP*", L"\\VOLINDEX*"}) {
                HANDLE h = FindFirstFileW((ds.folder + pat).c_str(), &fd);
                if (h == INVALID_HANDLE_VALUE) continue;
                do {
                    const std::string name = WideToUtf8(fd.cFileName);
                    bool keep = false;
                    for (const auto& d : done) keep |= name == d.first || name == d.second;
                    if (!keep) DeleteFileW((ds.folder + L"\\" + fd.cFileName).c_str());
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
        }
        for (size_t i = 0; i < done.size(); ++i) {
            if (!pkg.AddExistingReel(ds.folder + L"\\" + Utf8ToWide(done[i].first), done[i].second.empty() ? L"" : ds.folder + L"\\" + Utf8ToWide(done[i].second), L"", err, 8)) {
                SetMessage(tr("Error (reanudar): ", "Error (resume): ") + err);
                m_state = (int)JobState::Failed;
                return;
            }
            skipFrames += doneFrames[i];
        }
        if (partialFrames) {
            // the unfinished reel goes on in its own files: nothing is copied or encoded again
            SetMessage(tr("Recuperando los fotogramas ya hechos...", "Recovering the frames already done..."));
            const int64_t before = skipFrames;
            const auto carryOn = [&](int64_t i) { m_done = before + i; return !m_cancel.load(); };
            if (!pkg.Resume(ds.folder + L"\\" + partialPic, partialSound ? ds.folder + L"\\" + partialSnd : std::wstring(), partialFrames, err, carryOn)) {
                if (m_cancel) {   // nothing has been written yet
                    if (m_discard) discardAll();
                    else SetMessage(tr("Conversión abortada: el progreso se conserva.", "Conversion aborted: the progress is kept."));
                    m_state = (int)JobState::Cancelled;
                    return;
                }
                SetMessage(tr("Error (reanudar): ", "Error (resume): ") + err);
                m_state = (int)JobState::Failed;
                return;
            }
            skipFrames += partialFrames;
            SetMessage(tr("Reanudando: recuperados ", "Resuming: recovered ") + std::to_string(partialFrames) + tr(" fotogramas de la bobina a medias", " frames of the unfinished reel"));
        }
        if (!done.empty()) SetMessage(tr("Reanudando una ejecución interrumpida: ", "Resuming an interrupted run: ") + std::to_string(done.size()) + tr(" bobina(s), ", " reel(s), ") + std::to_string(skipFrames) + tr(" fotogramas ya están hechos", " frames are already done"));
        else if (s.resume && !canResume && inReels) SetMessage(tr("La reanudación no está disponible para paquetes cifrados", "Resume is not available for encrypted packages"));
        if (canResume) {
            pkg.SetReelClosedCallback([journalPath](int index, const std::string& pic, const std::string& snd, int64_t frames) {
                std::ofstream jf(journalPath, std::ios::app);
                jf << "reel=" << pic << "|" << snd << "|" << frames << "\n";
            });
        }
    }
    m_done = skipFrames;
    m_resumed = skipFrames;
    SetMessage(std::string(tr("Salida: ", "Output: ")) + WideToUtf8(ds.folder) + " (" + std::to_string(canvasW) + "x" +
               std::to_string(canvasH) + ", " + (s.is4k ? "4K" : "2K") + ", " + (ds.interop ? "Interop" : "SMPTE") + ")");

    std::vector<uint8_t> codestream;
    std::vector<int32_t> audio;
    std::shared_ptr<const DecodedPicture> pic;
    XyzPlanes planes{enc.PlaneX(), enc.PlaneY(), enc.PlaneZ()};

    m_stage = 1;
    int64_t frame = skipFrames;   // programme frames written
    std::shared_ptr<const PictureOptions> poolOptions = std::make_shared<const PictureOptions>(basePo);
    // Writes the oldest encoded frame: its picture and then its sound, as the reels expect.
    auto writeOldest = [&]() -> bool {
        std::shared_ptr<EncodeFrame> f;
        { stage::Timer tm(stage::Wait); f = pool.Take(); }
        if (!f) return true;
        if (!f->ok) { SetMessage(tr("Error (J2K en GPU, fotograma ", "Error (GPU J2K, frame ") + std::to_string(f->number) + "): " + f->err); return false; }
        std::string werr;
        stage::Timer tm(stage::WriteMxf);
        for (const EncodeView& v : f->views)
            if (!pkg.WritePicture(v.codestream, werr)) { SetMessage(tr("Error (MXF de imagen): ", "Error (MXF picture): ") + werr); return false; }
        if (!pkg.WriteSound(f->audio.data(), 1, werr)) { SetMessage(tr("Error (MXF de sonido): ", "Error (MXF sound): ") + werr); return false; }
        m_done = f->number + 1;
        return true;
    };
    auto writeAll = [&]() -> bool {
        while (pool.Pending()) if (!writeOldest()) return false;
        return true;
    };
    auto pauseHere = [&]() -> bool {
        if (!m_pause || m_cancel) return true;
        if (!writeAll()) return false;   // nothing left in flight while paused
        while (m_pause && !m_cancel) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return true;
    };
    // Ends an aborted job: either deletes what it made or leaves it ready to be continued.
    auto abortNow = [&]() {
        if (m_discard) {
            while (pool.Pending()) pool.Take();
            std::string pic, snd, ignored;
            int64_t n = 0;
            pkg.Suspend(pic, snd, n, ignored);   // closes the files so that they can be deleted
            discardAll();
        } else if (writeAll()) {
            std::string pic, snd, werr;
            int64_t n = 0;
            bool kept = canResume && pkg.Suspend(pic, snd, n, werr);
            if (kept && n > 0) {
                const auto keepAs = [&](const std::string& name, const std::wstring& as) {   // a resumed reel already has that name
                    return Utf8ToWide(name) == as || MoveFileExW((ds.folder + L"\\" + Utf8ToWide(name)).c_str(), (ds.folder + L"\\" + as).c_str(), MOVEFILE_REPLACE_EXISTING);
                };
                kept = keepAs(pic, partialPic) && (snd.empty() || keepAs(snd, partialSnd));
                if (kept) std::ofstream(journalPath, std::ios::app) << "part=" << n << "|" << (snd.empty() ? 0 : 1) << "\n";
            }
            SetMessage(kept ? tr("Conversión abortada: el progreso se conserva. Vuelva a convertir con los mismos ajustes para continuar.",
                                 "Conversion aborted: the progress is kept. Convert again with the same settings to continue.")
                            : tr("Conversión abortada. No se ha podido conservar el progreso.", "Conversion aborted. The progress could not be kept."));
        }
        m_state = (int)JobState::Cancelled;
    };
    for (size_t ci = 0; ci < clips.size(); ++ci) {
        if (plans[ci].firstFrame + plans[ci].frames <= skipFrames) continue;   // finished in an earlier run
        MediaSource src;
        Plan pl;
        if (!openClip(ci, src, pl, false)) { SetMessage(tr("Error: ", "Error: ") + err); m_state = (int)JobState::Failed; return; }
        pl.head = plans[ci].head; pl.content = plans[ci].content; pl.frames = plans[ci].frames; pl.firstFrame = plans[ci].firstFrame;
        const double start = pl.start, pace = pl.pace;
        if (dcps[ci]) {   // copy the codestreams and the sound of the DCP; only black and faded frames are made anew
            const int64_t from = (int64_t)std::llround(pl.start * fps);
            int64_t clipFrame = std::max<int64_t>(0, skipFrames - plans[ci].firstFrame);
            frame = plans[ci].firstFrame + clipFrame;
            if (!writeAll()) { m_state = (int)JobState::Failed; return; }
            const ClipTiming& t = clips[ci].timing;
            const ClipLook& own = clips[ci].look;
            // Level: programme (or clip) gain, mixer faders, master and mutes. At 0 dB the samples are copied bit for bit.
            std::vector<double> level((size_t)soundChannels, 1.0);
            const double gainDb = own.use ? own.gainDb : s.audio.gainDb;
            for (int c = 0; c < soundChannels && c < 16; ++c) {
                const bool off = (s.audio.muteMask >> c & 1) != 0 || s.audio.chanDb[c] <= -60.0 || s.audio.masterDb <= -60.0;
                level[(size_t)c] = off ? 0.0 : std::pow(10.0, (gainDb + s.audio.chanDb[c] + s.audio.masterDb) / 20.0);
            }
            if (s.audio.delayMs != 0.0 || s.audio.level > 0 || s.audio.upmix != 0)
                SetMessage(tr("Aviso: el retardo, la normalización y el upmix no se aplican al sonido de un clip DCP", "Warning: delay, levelling and upmix are not applied to the sound of a DCP clip"));
            if (own.use && (own.brightness != 0.0f || own.contrast != 1.0f || own.saturation != 1.0f || own.gamma != 1.0f || !own.filter.empty() || own.crop[0] || own.crop[1] || own.crop[2] || own.crop[3]))
                SetMessage(tr("Aviso: color, recorte y filtros no se aplican a la imagen copiada de un DCP", "Warning: colour, crop and filters are not applied to the copied picture of a DCP"));
            auto fadeAt = [&](double pos) {   // programme fades x the clip's own; `pos` in frames of the programme
                double f = 1.0;
                const double in = pos - (double)(pl.firstFrame + pl.head);
                if (s.fadeInSec > 0) f = std::min(f, pos / (s.fadeInSec * fps));
                if (s.fadeOutSec > 0) f = std::min(f, ((double)totalFrames - pos) / (s.fadeOutSec * fps));
                double g = 1.0;
                if (t.fadeIn > 0) g = std::min(g, in / (t.fadeIn * fps));
                if (t.fadeOut > 0) g = std::min(g, ((double)pl.content - in) / (t.fadeOut * fps));
                return std::clamp(f, 0.0, 1.0) * std::clamp(g, 0.0, 1.0);
            };
            std::vector<uint8_t> blackStream;
            std::vector<int32_t> xyz[3];
            int64_t remade = 0;
            const size_t pixels = (size_t)canvasW * (size_t)canvasH;
            // One eye of the frame at `source`, faded as the picture looks: the code values are light^(1/2.6), so they take `fade` as it is.
            auto writeEye = [&](int64_t source, int eye, double fade) -> bool {
                int32_t* dst[3] = {enc.PlaneX(), enc.PlaneY(), enc.PlaneZ()};
                if (fade <= 0.0) {
                    if (blackStream.empty()) {
                        for (int32_t* p : dst) std::fill(p, p + pixels, 0);
                        if (!enc.Encode(blackStream, err)) return false;
                    }
                    ++remade;
                    return pkg.WritePicture(blackStream, err);
                }
                if (!dcps[ci]->ReadPicture(source, eye, codestream, err)) return false;
                if (fade >= 1.0) return pkg.WritePicture(codestream, err);
                int w = 0, h = 0;
                if (!DecodeXyz(codestream.data(), codestream.size(), xyz, w, h, err)) return false;
                if (w != canvasW || h != canvasH) { err = tr("la imagen del DCP no tiene el tamaño del contenedor", "the DCP picture does not have the container size"); return false; }
                const double k = fade;
                for (int p = 0; p < 3; ++p) for (size_t n = 0; n < pixels; ++n) dst[p][n] = (int32_t)(xyz[p][n] * k + 0.5);
                if (!enc.Encode(codestream, err)) return false;
                ++remade;
                return pkg.WritePicture(codestream, err);
            };
            for (; clipFrame < pl.frames; ++clipFrame, ++frame) {
                if (!pauseHere()) { m_state = (int)JobState::Failed; return; }
                if (m_cancel) { abortNow(); return; }
                const int64_t inClip = clipFrame - pl.head;
                const bool black = inClip < 0 || inClip >= pl.content;
                const int64_t source = from + inClip;
                const double fade = black || t.noPicture ? 0.0 : fadeAt((double)frame + 0.5);
                bool ok = writeEye(source, 0, fade);
                if (ok && s.Out3d()) ok = writeEye(source, 1, fade);
                if (ok && black) audio.assign((size_t)samplesPerFrame * (size_t)soundChannels, 0);
                else if (ok) ok = dcps[ci]->ReadSound(source, soundChannels, audio, err);
                if (ok && !black) {
                    const double g0 = fadeAt((double)frame), g1 = fadeAt((double)frame + 1.0);
                    for (size_t c = 0; c < (size_t)soundChannels; ++c) {
                        if (level[c] == 1.0 && g0 >= 1.0 && g1 >= 1.0) continue;
                        for (int i = 0; i < samplesPerFrame; ++i) {
                            const double v = audio[(size_t)i * soundChannels + c] * level[c] * (g0 + (g1 - g0) * (double)i / samplesPerFrame);
                            audio[(size_t)i * soundChannels + c] = (int32_t)std::clamp(v, -2147483648.0, 2147483392.0);
                        }
                    }
                }
                if (ok) ok = addSign(audio, frame, samplesPerFrame) && pkg.WriteSound(audio.data(), 1, err);
                if (!ok) { SetMessage(tr("Error (clip DCP): ", "Error (DCP clip): ") + err); m_state = (int)JobState::Failed; return; }
                m_done = frame + 1;
            }
            if (remade) SetMessage(tr("Clip DCP: ", "DCP clip: ") + std::to_string(remade) + tr(" imágenes nuevas (negro y fundidos); el resto se copió sin recodificar", " new pictures (black and fades); the rest was copied without re-encoding"));
            continue;
        }

        // Crop: fixed values and/or bars detected in the first seconds.
        const ClipLook& look = clips[ci].look;
        {   // clip's own colour (or the programme's)
            PictureOptions po = basePo;
            if (look.use) { po.brightness = look.brightness; po.contrast = look.contrast; po.saturation = look.saturation; po.gamma = look.gamma; }
            MediaInfo seen;
            std::string probeErr;
            bool wide = false;
            if (po.gamut == 0 && s.lutPath.empty() && ProbeMedia(clips[ci].path, seen, probeErr) && seen.primaries) {
                po.gamut = seen.primaries;
                wide = true;
                SetMessage(tr("La fuente declara primarias de gama amplia: se convierten desde ", "The source is tagged with wide gamut primaries: converted from ") +
                           std::string(seen.primaries == 1 ? "Rec.2020" : (seen.primaries == 2 ? "Display P3" : "DCI-P3")));
            }
            if (look.use || ci > 0 || wide) {
                if (!gpu.SetOptions(po, err)) { SetMessage(tr("Error (CUDA): ", "Error (CUDA): ") + err); m_state = (int)JobState::Failed; return; }
                poolOptions = std::make_shared<const PictureOptions>(po);
            }
        }
        int crop[4] = {look.use ? look.crop[0] : s.crop[0], look.use ? look.crop[1] : s.crop[1], look.use ? look.crop[2] : s.crop[2], look.use ? look.crop[3] : s.crop[3]};
        if (s.autoCrop && !look.use) {
            int g[4] = {};
            if (GuessCrop(clips[ci].path, start, g)) {
                for (int i = 0; i < 4; ++i) crop[i] = std::max(crop[i], g[i]);
                SetMessage(tr("Recorte automático: izquierda ", "Auto crop: left ") + std::to_string(g[0]) + tr(", derecha ", ", right ") + std::to_string(g[1]) + tr(", arriba ", ", top ") +
                           std::to_string(g[2]) + tr(", abajo ", ", bottom ") + std::to_string(g[3]) + " px");
            }
        }
        // Sound: routing, gain, delay and speed change; skips the audio before the trim point.
        AudioOptions ao = s.audio;
        if (look.use) ao.gainDb = look.gainDb;
        ao.ratio = pace == fps ? 1.0 : (double)fps / pace;
        const int64_t clip0 = std::max<int64_t>(0, skipFrames - plans[ci].firstFrame);   // frames of this clip done in an earlier run
        ao.fileChannels = soundChannels;
        AudioOptions ao0 = s.audio;   // for the independent pieces
        ao0.fileChannels = soundChannels;
        const int64_t done0 = std::max<int64_t>(0, clip0 - pl.head);   // content frames already written
        // a trimmed or resumed clip: jump there instead of decoding the file up to that point
        if (!src.StartAt(start + (double)done0 / pace, err)) { SetMessage(tr("Error: ", "Error: ") + err); m_state = (int)JobState::Failed; return; }
        if (s.freeTracks) src.DropSound();   // the sound comes from the tracks of the timeline
        MediaSource soundOnly;   // after a jump the sound comes from its own reader, from the beginning of the file
        const bool ownSound = src.Jumped() && src.HasAudio();
        if (ownSound) {
            soundOnly.SetAudioOnly(true);
            soundOnly.SetAudioStream(src.AudioStreamIndex());
            soundOnly.SetAudioBus(src.AudioBus());
            soundOnly.SetSourcePick(s.audio.pick);
            soundOnly.SetAudioRate(src.AudioRate());
            if (!soundOnly.Open(clips[ci].path, err)) { SetMessage(tr("Error (sonido): ", "Error (sound): ") + err); m_state = (int)JobState::Failed; return; }
        }
        AudioFeeder audioFeeder(ownSound ? soundOnly : src, samplesPerFrame, start + (double)done0 / pace, ao);
        const ClipTiming& timing = clips[ci].timing;

        auto buildYuv = [&](const std::shared_ptr<const DecodedPicture>& pc) -> YuvPicture {
            const DecodedPicture* pic = pc.get();
            YuvPicture yp;
            yp.width = pic->width;
            yp.height = pic->height;
            yp.chromaWidth = pic->chromaWidth;
            yp.chromaHeight = pic->chromaHeight;
            yp.chromaShiftX = pic->chromaShiftX;
            yp.chromaShiftY = pic->chromaShiftY;
            yp.bitDepth = pic->bitDepth;
            yp.fullRange = s.rangeMode == 1 ? false : (s.rangeMode == 2 ? true : pic->fullRange);
            yp.bt709 = s.colourMode == 1 ? true : (s.colourMode == 2 ? false : pic->bt709);
            yp.bt2020 = s.colourMode == 0 && pic->bt2020;
            for (int p = 0; p < 3; ++p) {
                yp.plane[p] = pic->data.data() + pic->offset[p];
                yp.stride[p] = pic->stride[p];
            }
            if (crop[0] || crop[1] || crop[2] || crop[3]) {
                const int bps = pic->bitDepth > 8 ? 2 : 1;
                const int sx = pic->chromaShiftX, sy = pic->chromaShiftY;
                const int mx = (1 << sx) - 1, my = (1 << sy) - 1;
                const int l = crop[0] & ~mx, r = crop[1] & ~mx, tp = crop[2] & ~my, bt = crop[3] & ~my;
                const int w = pic->width - l - r, h = pic->height - tp - bt;
                if (w >= 16 && h >= 16) {
                    yp.width = w;
                    yp.height = h;
                    yp.chromaWidth = (w + mx) >> sx;
                    yp.chromaHeight = (h + my) >> sy;
                    yp.plane[0] += (size_t)tp * yp.stride[0] + (size_t)l * bps;
                    for (int p = 1; p < 3; ++p) yp.plane[p] += (size_t)(tp >> sy) * yp.stride[p] + (size_t)(l >> sx) * bps;
                }
            }
            return yp;
        };

        // extra sound files (stems) go into the first clip, and on into the pieces cut off it (the same file right after,
        // trimmed or not: the extra sound stays in step with the source time)
        bool firstPiece = true;
        for (size_t k = 1; k <= ci && firstPiece; ++k) firstPiece = clips[k].path == clips[k - 1].path;
        if (firstPiece && !s.freeTracks) for (const JobSettings::Stem& st : s.stems) if (!audioFeeder.AddStem(st.path, st.channel, st.gainDb, start + (double)done0 / pace, err)) { SetMessage(tr("Error (archivo de audio): ", "Error (audio file): ") + err); m_state = (int)JobState::Failed; return; }
        // 3D from two files: the right eye
        MediaSource srcR;
        std::shared_ptr<const DecodedPicture> picR;
        if (s.stereo == 3 && ci == 0) {
            srcR.SetVideoFilter(s.videoFilter);
            if (!srcR.Open(s.rightEyePath, err, s.frameRate) || !srcR.HasVideo() || srcR.IsBlank() || !srcR.StartAt(start + (double)done0 / pace, err)) { SetMessage(tr("Error (ojo derecho): ", "Error (right eye): ") + (err.empty() ? std::string(tr("sin vídeo", "no video")) : err)); m_state = (int)JobState::Failed; return; }
            srcR.DropSound();
        }
        int64_t clipFrame = clip0;
        frame = plans[ci].firstFrame + clip0;
        // Pictures and sound are decoded on a thread of their own, a few frames ahead of the rest of the work.
        struct SourceFrame {
            std::shared_ptr<const DecodedPicture> pic, right;
            std::vector<int32_t> sound;
            std::string error;
        };
        ReadAhead<SourceFrame> reader(pl.frames - clip0, 8, [&](int64_t i, SourceFrame& out) {
            const int64_t at = clip0 + i - pl.head;
            const bool blank = at < 0 || at >= pl.content;
            const double when = start + (double)std::clamp<int64_t>(at, 0, std::max<int64_t>(0, pl.content - 1)) / pace;
            stage::Timer tm(stage::Decode);
            // A source at another rate: a picture that falls just after the DCP instant (NTSC rates run 0.1 % slow) belongs to
            // it, or the whole picture trails the sound by a frame. Half a DCP frame is allowed for.
            const double lean = s.stereo != 4 && std::fabs(src.FrameRate() - pace) > 0.005 ? std::max(0.0, 0.5 / pace - 0.002) : 0.0;
            if (!src.PictureAt(when + lean, out.pic)) return false;   // no more pictures
            if (!src.FilterError().empty()) { out.error = src.FilterError(); return true; }
            if (s.stereo == 3 && !srcR.PictureAt(when + lean, out.right)) return false;
            if (s.stereo == 4 && !src.PictureAt(when + 0.5 / pace, out.right)) return false;
            if (!s.freeTracks && !blank) audioFeeder.NextFrame(out.sound);
            return true;
        });
        for (; clipFrame < pl.frames; ++clipFrame, ++frame) {
            {   // test hooks: abort ("N" keeps the progress, "N,discard" deletes it) or pause for two seconds at frame N
                static const char* abortAt = getenv("WINDCP_TEST_ABORT_AT");
                static const int pauseAt = getenv("WINDCP_TEST_PAUSE_AT") ? std::atoi(getenv("WINDCP_TEST_PAUSE_AT")) : -1;
                if (abortAt && frame == std::atoi(abortAt)) Cancel(std::strstr(abortAt, "discard") != nullptr);
                if (pauseAt >= 0 && frame == pauseAt) {
                    SetPaused(true);
                    std::thread([this] { std::this_thread::sleep_for(std::chrono::seconds(2)); SetPaused(false); }).detach();
                }
            }
            if (!pauseHere()) { m_state = (int)JobState::Failed; return; }
            if (m_cancel) { abortNow(); return; }
            {   // test hook: simulate a crash after N programme frames (used by tools\selftest.ps1 to test resuming)
                static const int failAt = getenv("WINDCP_TEST_FAIL_AT") ? std::atoi(getenv("WINDCP_TEST_FAIL_AT")) : -1;
                if (failAt >= 0 && frame == failAt) { writeAll(); SetMessage(tr("Error: fallo simulado (WINDCP_TEST_FAIL_AT)", "Error: simulated failure (WINDCP_TEST_FAIL_AT)")); m_state = (int)JobState::Failed; return; }
            }

            // Output frame n shows the source picture at time n / pace; sound is taken at the same time base.
            const int64_t inClip = clipFrame - pl.head;
            const bool black = inClip < 0 || inClip >= pl.content;   // the black around the clip
            const int64_t shown = std::clamp<int64_t>(inClip, 0, std::max<int64_t>(0, pl.content - 1));
            const double t = start + (double)shown / pace;
            SourceFrame in;
            if (!reader.Next(in)) break;   // no more pictures
            if (!in.error.empty()) { SetMessage(tr("Error: ", "Error: ") + in.error); m_state = (int)JobState::Failed; return; }
            pic = in.pic;
            picR = in.right;
            // picture subtitles showing now, drawn on a copy (the reader keeps its own)
            auto withSubs = [&](std::shared_ptr<const DecodedPicture> p, double at) {
                std::shared_ptr<DecodedPicture> copy;
                for (const BitmapCue& cue : bitmapSubs[ci]) {
                    if (at < cue.start + clips[ci].subOffset || at >= cue.end + clips[ci].subOffset) continue;
                    if (!copy) copy = std::make_shared<DecodedPicture>(*p);
                    DrawBitmapCue(*copy, cue, s.colourMode == 1 ? true : (s.colourMode == 2 ? false : p->bt709),
                                  s.rangeMode == 1 ? false : (s.rangeMode == 2 ? true : p->fullRange));
                }
                return copy ? std::shared_ptr<const DecodedPicture>(copy) : p;
            };
            const std::shared_ptr<const DecodedPicture> shownPic = withSubs(pic, t);

            YuvPicture yp = buildYuv(shownPic);
            {   // live monitor: a small copy of the frame, at most about ten times a second
                static thread_local std::chrono::steady_clock::time_point lastPrev;
                const auto now = std::chrono::steady_clock::now();
                if (frame == 0 || now - lastPrev > std::chrono::milliseconds(100)) {
                    lastPrev = now;
                    PreviewImage pi;
                    MakeLivePreview(yp, canvasW, canvasH, pi);
                    PublishPreview(pi, frame);
                }
            }
            // fades: a ramp over the first / last seconds of the whole DCP (sound gain; brightness as seen for the picture)
            auto fadeAt = [&](double posFrames) {
                double f = 1.0;
                if (s.fadeInSec > 0) f = std::min(f, posFrames / (s.fadeInSec * fps));
                if (s.fadeOutSec > 0) f = std::min(f, ((double)totalFrames - posFrames) / (s.fadeOutSec * fps));
                return (float)std::clamp(f, 0.0, 1.0);
            };
            auto clipGain = [&](double pos) {   // the clip's own fades; position in frames of its content
                double f = 1.0;
                if (timing.fadeIn > 0) f = std::min(f, pos / (timing.fadeIn * fps));
                if (timing.fadeOut > 0) f = std::min(f, ((double)pl.content - pos) / (timing.fadeOut * fps));
                return std::clamp(f, 0.0, 1.0);
            };
            const float fadeNow = black || timing.noPicture ? 0.0f : fadeAt((double)frame + 0.5) * (float)clipGain((double)inClip + 0.5);
            gpu.SetFade(fadeNow);
            std::shared_ptr<EncodeFrame> job;   // filled by encodeAndWrite when the GPU pool does the work
            float eyeRatio = 0.0f;
            std::shared_ptr<const void> keepRight;
            if (useGpuJ2k) {
                job = std::make_shared<EncodeFrame>();
                job->options = poolOptions;
                job->fade = fadeNow;
                job->number = frame;
            }
            // picture -> XYZ -> JPEG 2000 -> MXF for one eye (or the only picture)
            auto encodeAndWrite = [&](const YuvPicture& y) -> bool {
                if (job) {
                    EncodeView v;
                    v.yuv = y;
                    v.eyeRatio = eyeRatio;
                    v.keep = keepRight ? std::make_shared<std::pair<std::shared_ptr<const void>, std::shared_ptr<const void>>>(shownPic, keepRight)
                                       : std::shared_ptr<const void>(shownPic);
                    job->views.push_back(std::move(v));
                    return true;
                }
                if (!gpu.Convert(y, canvasW, canvasH, planes, err)) {
                    SetMessage(tr("Error (CUDA, fotograma ", "Error (CUDA, frame ") + std::to_string(frame) + "): " + err);
                    return false;
                }
                if (!enc.Encode(codestream, err)) {
                    SetMessage(tr("Error (J2K, fotograma ", "Error (J2K, frame ") + std::to_string(frame) + "): " + err);
                    return false;
                }
                if (!pkg.WritePicture(codestream, err)) {
                    SetMessage(tr("Error (MXF de imagen): ", "Error (MXF picture): ") + err);
                    return false;
                }
                return true;
            };
            // both eyes of a 3D picture, or the one asked for as a 2D picture
            auto encodeEyes = [&](const YuvPicture& left, const YuvPicture& right) -> bool {
                const YuvPicture& first = s.swapEyes ? right : left;
                const YuvPicture& second = s.swapEyes ? left : right;
                if (s.eyeOnly) return encodeAndWrite(s.eyeOnly == 1 ? first : second);
                return encodeAndWrite(first) && encodeAndWrite(second);
            };
            if (s.stereo == 3) {
                gpu.SetEyeRatio(0.0f);
                const std::shared_ptr<const DecodedPicture> right = withSubs(picR, t);
                keepRight = right;
                YuvPicture yr = buildYuv(right);
                if (!encodeEyes(yp, yr)) { m_state = (int)JobState::Failed; return; }
            } else if (s.stereo == 4) {
                // the source alternates the eyes: the frame after the left one is the right one
                const std::shared_ptr<const DecodedPicture> right = withSubs(picR, t);
                keepRight = right;
                YuvPicture yr = buildYuv(right);
                if (!encodeEyes(yp, yr)) { m_state = (int)JobState::Failed; return; }
            } else if (s.stereo) {
                // one source frame holds both eyes, squeezed: split it, and show each half at the aspect of the whole frame
                YuvPicture a = yp, b = yp;
                const int bps = yp.bitDepth > 8 ? 2 : 1;
                if (s.stereo == 1) {
                    const int half = (yp.width / 2) & ~((1 << yp.chromaShiftX) - 1);
                    a.width = b.width = half;
                    a.chromaWidth = b.chromaWidth = half >> yp.chromaShiftX;
                    b.plane[0] += (size_t)half * bps;
                    for (int p = 1; p < 3; ++p) b.plane[p] += (size_t)(half >> yp.chromaShiftX) * bps;
                } else {
                    const int half = (yp.height / 2) & ~((1 << yp.chromaShiftY) - 1);
                    a.height = b.height = half;
                    a.chromaHeight = b.chromaHeight = half >> yp.chromaShiftY;
                    b.plane[0] += (size_t)half * yp.stride[0];
                    for (int p = 1; p < 3; ++p) b.plane[p] += (size_t)(half >> yp.chromaShiftY) * yp.stride[p];
                }
                eyeRatio = (float)yp.width / (float)yp.height;
                gpu.SetEyeRatio(eyeRatio);
                if (!encodeEyes(a, b)) { m_state = (int)JobState::Failed; return; }
            } else if (!encodeAndWrite(yp)) {
                m_state = (int)JobState::Failed;
                return;
            }
            if (s.freeTracks) {   // independent sound: it plays where its pieces are, black or not
                if (!bed.NextFrame(s, ao0, frame, fps, samplesPerFrame, soundChannels, audio, err)) { SetMessage(tr("Error (sonido): ", "Error (sound): ") + err); m_state = (int)JobState::Failed; return; }
            } else if (black) audio.assign((size_t)samplesPerFrame * (size_t)soundChannels, 0);
            else audio = std::move(in.sound);
            // sound follows the same fade, as a ramp inside the frame; independent sound only follows the programme's fades
            if ((!black || s.freeTracks) && (s.fadeInSec > 0 || s.fadeOutSec > 0 || (!s.freeTracks && (timing.fadeIn > 0 || timing.fadeOut > 0)))) {
                const double g0 = fadeAt((double)frame) * (s.freeTracks ? 1.0 : clipGain((double)inClip)),
                             g1 = fadeAt((double)frame + 1.0) * (s.freeTracks ? 1.0 : clipGain((double)inClip + 1.0));
                if (g0 < 1.0 || g1 < 1.0) {
                    const size_t oc = (size_t)soundChannels;
                    for (int i = 0; i < samplesPerFrame; ++i) {
                        const double g = g0 + (g1 - g0) * (double)i / (double)samplesPerFrame;
                        for (size_t c = 0; c < oc; ++c) audio[(size_t)i * oc + c] = (int32_t)((double)audio[(size_t)i * oc + c] * g);
                    }
                }
            }
            if (!addSign(audio, frame, samplesPerFrame)) { m_state = (int)JobState::Failed; return; }
            if (job) {
                job->audio = audio;
                pool.Submit(std::move(job));
                if (std::getenv("WINDCP_PROFILE") && (frame + 1) % 1440 == 0) {   // one line per minute of programme
                    static long long last[stage::Count];
                    static auto lastAt = std::chrono::steady_clock::now();
                    const auto now = std::chrono::steady_clock::now();
                    const double wall = std::chrono::duration<double>(now - lastAt).count();
                    lastAt = now;
                    double d[stage::Count];
                    for (int i = 0; i < stage::Count; ++i) { const long long v = stage::nanos[i]; d[i] = (double)(v - last[i]) * 1e-9; last[i] = v; }
                    char b[260];
                    std::snprintf(b, sizeof(b), "PROFILE minute %lld: %.1f s (%.1f fps) | main: decode %.1f wait %.1f write %.1f | workers: convert %.1f encode %.1f split %.1f cpu %.1f | passes %lld",
                                  (long long)((frame + 1) / 1440), wall, 1440.0 / wall, d[stage::Decode], d[stage::Wait], d[stage::WriteMxf], d[stage::Convert], d[stage::Encode], d[stage::Split], d[stage::CpuRedo], (long long)pool.Attempts());
                    SetMessage(b);
                }
                // two frames per worker in the queue keeps them busy without holding much memory
                while (pool.Pending() >= (size_t)pool.Workers() * 2) if (!writeOldest()) { m_state = (int)JobState::Failed; return; }
            } else {
                if (!pkg.WriteSound(audio.data(), 1, err)) {
                    SetMessage(tr("Error (MXF de sonido): ", "Error (MXF sound): ") + err);
                    m_state = (int)JobState::Failed;
                    return;
                }
                m_done = frame + 1;
            }
        }
        reader.Stop();   // the loudness meter is read below
        if (!writeAll()) { m_state = (int)JobState::Failed; return; }
        if (!s.freeTracks || ci + 1 == clips.size()) {
            char b[200];
            const LoudnessMeter& lm = s.freeTracks ? bed.meter : audioFeeder.Meter();
            std::snprintf(b, sizeof(b), tr("%sSonido: pico de muestra %.1f dBFS, sonoridad integrada %.1f LUFS", "%sSound: sample peak %.1f dBFS, integrated loudness %.1f LUFS"),
                          clips.size() > 1 && !s.freeTracks ? (tr("Clip ", "Clip ") + std::to_string(ci + 1) + " - ").c_str() : "", lm.PeakDb(), lm.IntegratedLufs());
            SetMessage(b);
        }
        if (clipFrame < pl.frames) {   // the clip ended early: the DCP is shorter than planned, which the headers must match
            SetMessage("Error: clip " + std::to_string(ci + 1) + tr(" terminó tras ", " ended after ") + std::to_string(clipFrame) + tr(" de ", " of ") + std::to_string(pl.frames) + tr(" fotogramas", " frames"));
            if (clips.size() > 1 || clipFrame == 0) { m_state = (int)JobState::Failed; return; }
        }
    }

    if (useGpuJ2k && pool.Attempts() > 0 && m_done > skipFrames) {
        char b[160];
        std::snprintf(b, sizeof(b), tr("Ajuste de bits en la GPU: %.1f pasadas por fotograma", "GPU rate control: %.1f passes per picture"),
                      (double)pool.Attempts() / ((double)(m_done - skipFrames) * (s.Out3d() ? 2 : 1)));
        SetMessage(b);
    }
    if (useGpuJ2k && pool.GuardFrames() > 0) SetMessage(tr("Nota: ", "Note: ") + std::to_string(pool.GuardFrames()) + tr(" fotograma(s) codificados en la CPU para mantener el único bit de guarda de 2K (SMPTE RDD 52)", " frame(s) encoded on the CPU to keep the single guard bit of 2K (SMPTE RDD 52)"));
    if (useGpuJ2k && pool.Note().find(tr("un solo tile-part", "single tile-part")) != std::string::npos) SetMessage(tr("Nota: ", "Note: ") + pool.Note());
    if (frame == 0) { SetMessage(tr("Error: no se pudo decodificar ninguna imagen", "Error: no picture could be decoded")); m_state = (int)JobState::Failed; return; }
    m_stage = 2;
    // MainPictureActiveArea: the picture without the black bars added around it (copied DCP reels keep the container)
    if (std::none_of(dcps.begin(), dcps.end(), [](const std::shared_ptr<DcpClip>& d) { return d != nullptr; })) {
        ds.activeWidth = useGpuJ2k ? pool.ActiveWidth() : gpu.ActiveWidth();
        ds.activeHeight = useGpuJ2k ? pool.ActiveHeight() : gpu.ActiveHeight();
        pkg.SetActiveArea(ds.activeWidth, ds.activeHeight);
    }
    if (!pkg.Finish(err)) { SetMessage(tr("Error (DCP): ", "Error (DCP): ") + err); m_state = (int)JobState::Failed; return; }
    SetMessage(tr("DCP escrito: ", "DCP written: ") + std::to_string(pkg.FramesWritten()) + tr(" fotogramas", " frames"));
    DeleteFileW(journalPath.c_str());   // the package is complete: nothing left to resume
    // Converted again into the folder of an earlier package: its files are no part of this one. Only now, so that an
    // aborted or failed run leaves the earlier package as it was; and only what the new ASSETMAP does not name.
    if (std::any_of(before.begin(), before.end(), [](const std::wstring& n) { return _wcsnicmp(n.c_str(), L"ASSETMAP", 8) == 0; })) {
        const wchar_t* mapName = s.standard == 1 ? L"ASSETMAP" : L"ASSETMAP.xml";
        std::ifstream am(ds.folder + L"\\" + mapName, std::ios::binary);
        const std::string listed((std::istreambuf_iterator<char>(am)), std::istreambuf_iterator<char>());
        if (listed.find("<PackingList") != std::string::npos) {
            for (const std::wstring& name : before) {
                bool stale = false;
                for (const wchar_t* prefix : {L"PIC_", L"SND_", L"SUB_", L"CC_", L"FONT_", L"CPL_", L"PKL_"})
                    stale |= _wcsnicmp(name.c_str(), prefix, std::wcslen(prefix)) == 0;
                if (stale) stale = listed.find(WideToUtf8(name)) == std::string::npos;
                if (_wcsnicmp(name.c_str(), L"ASSETMAP", 8) == 0 || _wcsnicmp(name.c_str(), L"VOLINDEX", 8) == 0)
                    stale = (s.standard == 1) == (name.find(L".xml") != std::wstring::npos);   // the other standard's copy
                if (stale) DeleteFileW((ds.folder + L"\\" + name).c_str());
            }
        }
    }
    DeleteFileW((ds.folder + L"\\" + partialPic).c_str());
    DeleteFileW((ds.folder + L"\\" + partialSnd).c_str());
    if (s.encrypt) {
        const std::wstring keyFile = KeyFilePathFor(ds.folder);
        if (!WriteKeyFile(keyFile, pkg.CplId(), ds.title, pkg.Keys(), err)) { SetMessage(tr("Error (claves): ", "Error (keys): ") + err); m_state = (int)JobState::Failed; return; }
        beside.push_back(keyFile);
        SetMessage(tr("Claves de contenido guardadas en ", "Content keys saved to ") + WideToUtf8(keyFile) + tr(" (secreto; necesario para hacer KDM)", " (secret; needed to make KDMs)"));
    }

    std::string sheetText;   // kept to add the state of the verification to it
    if (s.coverSheet) {
        uint64_t bytes = 0;
        std::string files;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((ds.folder + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                const uint64_t n = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                bytes += n;
                files += "  " + WideToUtf8(fd.cFileName) + "  " + std::to_string(n) + "\r\n";
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        const int rate = std::max(1, ds.frameRate);
        auto tc = [rate](int64_t f) {
            char b[32];
            std::snprintf(b, sizeof(b), "%02d:%02d:%02d:%02d", (int)(f / rate / 3600), (int)(f / rate / 60 % 60), (int)(f / rate % 60), (int)(f % rate));
            return std::string(b);
        };
        const int width = ds.canvasWidth, height = ds.canvasHeight;
        const char* shape = width * 1000 / height > 2000 ? tr("Scope (2.39:1)", "Scope (2.39:1)") : (width * 1000 / height < 1870 ? tr("Flat (1.85:1)", "Flat (1.85:1)") : tr("Contenedor completo", "Full container"));
        char size[32];
        std::snprintf(size, sizeof(size), "%.2f GB", bytes / 1e9);
        std::string text = ds.title + tr("\r\n\r\nTipo: ", "\r\n\r\nType: ") + ds.contentKind + tr("\r\nEstándar: ", "\r\nStandard: ") + (ds.interop ? "Interop" : "SMPTE") +
                           tr("\r\nFormato: ", "\r\nFormat: ") + std::to_string(width) + "x" + std::to_string(height) + ", " + shape + (ds.stereo ? ", 3D" : "") +
                           tr("\r\nFotogramas por segundo: ", "\r\nFrame rate: ") + std::to_string(rate) + " fps\r\nAudio: " + std::to_string(ds.soundChannels) + tr(" canales", " channels") +
                           tr("\r\nIdioma del audio: ", "\r\nAudio language: ") + (ds.meta.audioLanguage.empty() ? std::string(tr("no indicado", "not stated")) : ds.meta.audioLanguage) +
                           tr("\r\nIdioma de los subtítulos: ", "\r\nSubtitle language: ") + (ds.subtitles.empty() ? std::string(tr("sin subtítulos", "no subtitles")) : ds.subStyle.language) +
                           tr("\r\nDuración: ", "\r\nLength: ") + tc(pkg.FramesWritten()) + tr("\r\nTamaño: ", "\r\nSize: ") + size + tr("\r\nCifrado: ", "\r\nEncrypted: ") + (s.encrypt ? tr("sí", "yes") : "no") + "\r\n";
        for (const auto& mk : ds.markers) text += mk.first + ": " + tc(mk.second) + "\r\n";
        text += tr("\r\nArchivos (bytes):\r\n", "\r\nFiles (bytes):\r\n") + files;
        if (!s.coverTemplate.empty()) {
            std::ifstream in(Utf8ToWide(s.coverTemplate), std::ios::binary);
            std::string own((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!in) SetMessage(tr("Aviso: no se puede leer la plantilla de carátula; se usa la propia", "Warning: the cover sheet template cannot be read; the built-in one is used"));
            else {
                // longer markers first, so $AUDIO does not eat $AUDIO_LANGUAGE
                const std::pair<const char*, std::string> marks[] = {
                    {"$CPL_NAME", ds.title}, {"$TYPE", ds.contentKind}, {"$STANDARD", ds.interop ? "Interop" : "SMPTE"},
                    {"$CONTAINER", std::to_string(width) + "x" + std::to_string(height) + ", " + shape},
                    {"$FRAME_RATE", std::to_string(rate)},
                    {"$AUDIO_LANGUAGE", ds.meta.audioLanguage.empty() ? std::string(tr("no indicado", "not stated")) : ds.meta.audioLanguage},
                    {"$AUDIO", std::to_string(ds.soundChannels) + tr(" canales", " channels")},
                    {"$SUBTITLE_LANGUAGE", ds.subtitles.empty() ? std::string(tr("sin subtítulos", "no subtitles")) : ds.subStyle.language},
                    {"$LENGTH", tc(pkg.FramesWritten())}, {"$SIZE", size}, {"$FILES", files}, {"$ENCRYPTED", s.encrypt ? tr("sí", "yes") : "no"}};
                for (const auto& m : marks)
                    for (size_t p = 0; (p = own.find(m.first, p)) != std::string::npos; p += m.second.size()) own.replace(p, std::strlen(m.first), m.second);
                text = own;
            }
        }
        beside.push_back(ds.folder + L"_SHEET.txt");
        std::ofstream f(ds.folder + L"_SHEET.txt", std::ios::binary);
        f << text;
        sheetText = text;
        if (!f) SetMessage(tr("Aviso: no se pudo escribir la hoja de carátula", "Warning: the cover sheet could not be written"));
    }

    // What is known about the verification of a package is left in writing: at the end of its cover sheet, or in a file of
    // its own when it has no sheet (sheet switched off, version files). "In progress" stays if the run never finishes.
    auto record = [&](const std::wstring& folder, const std::string& sheet, const std::string& state, const std::vector<std::string>& report) {
        const std::wstring path = folder + (sheet.empty() ? L"_VERIFICATION.txt" : L"_SHEET.txt");
        SYSTEMTIME t;
        GetLocalTime(&t);
        char when[24];
        std::snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
        std::string text = sheet.empty() ? WideToUtf8(folder.substr(folder.find_last_of(L"\\/") + 1)) + "\r\n" : sheet;
        text += tr("\r\nVerificación: ", "\r\nVerification: ") + state + " (" + when + ")\r\n";
        for (const std::string& line : report) text += "  " + line + "\r\n";
        if (std::find(beside.begin(), beside.end(), path) == beside.end()) beside.push_back(path);
        std::ofstream f(path, std::ios::binary);
        f << text;
        if (!f) SetMessage(tr("Aviso: no se pudo anotar el estado de la verificación", "Warning: the state of the verification could not be written down"));
    };
    // Verifies one package and records how it went. False when the job was aborted meanwhile.
    auto verifyAndRecord = [&](const std::wstring& folder, const std::string& sheet, VerifyResult& result) {
        std::vector<std::string> report;
        if (!s.verifyAfter) { record(folder, sheet, tr("SIN VERIFICAR (la opción está desactivada)", "NOT VERIFIED (the option is off)"), report); return true; }
        record(folder, sheet, tr("EN CURSO (si esto sigue aquí, no llegó a terminar)", "IN PROGRESS (if this is still here, it did not finish)"), report);
        const bool main = folder == ds.folder;   // not one of the version files
        result = VerifyDcp(folder, [this, &report, main](const std::string& line) {
            report.push_back(line);
            if (main) { std::lock_guard<std::mutex> l(m_mutex); m_report.push_back(line); }
            SetMessage(line);
        }, &m_verify);
        if (main && !m_cancel) { std::lock_guard<std::mutex> l(m_mutex); m_reportResult = result; m_reportDone = true; }
        if (m_cancel) {
            if (!m_discard) record(folder, sheet, tr("INCOMPLETA (abortada)", "INCOMPLETE (aborted)"), report);
            return false;
        }
        record(folder, sheet, std::string(result.Ok() ? tr("SUPERADA", "PASSED") : tr("NO SUPERADA", "FAILED")) + " - " + std::to_string(result.checks) + tr(" comprobaciones, ", " checks, ") +
                              std::to_string(result.errors) + tr(" error(es), ", " error(s), ") + std::to_string(result.warnings) + tr(" aviso(s)", " warning(s)"), report);
        return true;
    };

    // The DCP is complete from here on: aborting either deletes it or skips what is left.
    auto aborted = [&]() {
        if (!m_cancel) return false;
        if (m_discard) discardAll();
        else SetMessage(tr("Abortado: el DCP ya estaba escrito y se conserva, sin terminar de verificarlo", "Aborted: the DCP was already written and is kept, without finishing its verification"));
        m_state = (int)JobState::Cancelled;
        return true;
    };
    if (m_cancel && !m_discard) record(ds.folder, sheetText, tr("SIN VERIFICAR (conversión abortada)", "NOT VERIFIED (conversion aborted)"), {});
    if (aborted()) return;
    if (!s.verifyAfter) { VerifyResult none; verifyAndRecord(ds.folder, sheetText, none); }
    else {
        m_stage = 3;
        SetMessage(tr("Verificando el DCP...", "Verifying the DCP..."));
        VerifyResult vr;
        verifyAndRecord(ds.folder, sheetText, vr);
        if (aborted()) return;
        if (!vr.Ok()) {
            SetMessage(tr("Error: el DCP se escribió pero no superó la verificación (", "Error: the DCP was written but did not pass verification (") + std::to_string(vr.errors) + tr(" error(es))", " error(s))"));
            m_state = (int)JobState::Failed;
            return;
        }
    }
    // One version file per additional subtitle language: it reuses the picture and sound of the package just written.
    // There is no limit on their number; two entries with the same tag get numbered folders instead of overwriting each other.
    std::set<std::wstring> usedFolders;
    auto folderKey = [](std::wstring f) { for (wchar_t& c : f) c = (wchar_t)towlower(c); return f; };
    usedFolders.insert(folderKey(ds.folder));
    for (const JobSettings::ExtraSubtitle& x : s.extraSubtitles) {
        if (x.path.empty()) continue;
        std::vector<SrtCue> srt;
        if (!ParseSubtitleFile(Utf8ToWide(x.path), srt, err)) { SetMessage(tr("Error (subtítulos ", "Error (subtitles ") + x.language + "): " + err); m_state = (int)JobState::Failed; return; }
        VersionOptions vo;
        const bool placed = s.Seeded(kSegSubExtra, x.path);
        if (placed && !placedCues(kSegSubExtra, x.path, vo.cues)) { SetMessage(tr("Error (subtítulos ", "Error (subtitles ") + x.language + "): " + err); m_state = (int)JobState::Failed; return; }
        for (size_t ci = 0; ci < clips.size() && !placed; ++ci) {   // the times are those of the main file, wherever it plays
            if (clips[ci].path != s.input) continue;
            const Plan& pl = plans[ci];
            for (const SrtCue& cue : srt) {
                const int64_t a2 = std::max<int64_t>(0, (int64_t)std::llround((cue.start + x.offsetSec - pl.start) * pl.pace));
                const int64_t b2 = std::min<int64_t>(pl.content, (int64_t)std::llround((cue.end + x.offsetSec - pl.start) * pl.pace));
                if (b2 > a2) vo.cues.push_back({pl.firstFrame + pl.head + a2, pl.firstFrame + pl.head + b2, cue.text});
            }
        }
        if (vo.cues.empty()) { SetMessage(tr("Aviso: ningún subtítulo de ", "Warning: no subtitle of ") + x.path + tr(" cae dentro del programa; no hay versión para ", " falls inside the programme; no version for ") + x.language); continue; }
        std::string name, upper;
        for (const std::string& l : SplitLanguages(x.language)) upper += (upper.empty() ? "" : "-") + l;
        for (char& ch : upper) ch = (char)std::toupper((unsigned char)ch);
        if (s.dcncName) {
            JobSettings named = s;
            named.subStyle.language = x.language;
            named.subtitlePath = x.path;
            name = IsdcfName(named);
            if (name.size() > 3 && name.compare(name.size() - 3, 3, "_OV") == 0) name.replace(name.size() - 2, 2, "VF");
        } else name = ds.title + "_" + upper + "_VF";
        const std::string base = name;
        for (int n = 2; !usedFolders.insert(folderKey(s.outputRoot + L"\\" + Utf8ToWide(SafeFileName(name)))).second; ++n) name = base + "_" + std::to_string(n);
        vo.ovFolder = ds.folder;
        vo.settings = ds;
        vo.settings.subtitles.clear();
        vo.settings.title = name;
        vo.settings.annotation.clear();
        vo.settings.contentVersion.clear();
        vo.settings.fullTitle = ds.fullTitle;
        vo.settings.reelFrames = 0;
        if (s.encrypt) vo.settings.contentKey = pkg.ContentKeyValue();
        vo.settings.folder = s.outputRoot + L"\\" + Utf8ToWide(SafeFileName(name));
        vo.settings.subStyle.language = x.language;
        if (vo.settings.subStyle.fontPath.empty()) vo.settings.subStyle.fontPath = DefaultSubtitleFont();
        ToolContext ctx;
        ctx.log = [this](const std::string& l) { SetMessage(l); };
        ctx.cancel = &m_cancel;
        if (!MakeVersionFile(vo, ctx, err)) {
            if (aborted()) return; SetMessage(tr("Error (archivo de versión ", "Error (version file ") + x.language + "): " + err); m_state = (int)JobState::Failed; return; }
        VerifyResult vf;   // its own files only: picture and sound were verified with the main package
        verifyAndRecord(vo.settings.folder, std::string(), vf);
        if (s.verifyAfter) {
            if (aborted()) return;
            if (!vf.Ok()) { SetMessage(tr("Error: la versión ", "Error: version ") + x.language + tr(" se escribió pero no superó la verificación", " was written but did not pass verification")); m_state = (int)JobState::Failed; return; }
        }
    }
    m_stage = 4;
    m_state = (int)JobState::Done;
}

void ConversionJob::VerifyReportNow(std::vector<std::string>& lines, VerifyResult& result, bool& finished) {
    std::lock_guard<std::mutex> l(m_mutex);
    lines = m_report;
    result = m_reportResult;
    finished = m_reportDone;
}

void ConversionJob::SetPaused(bool on) {
    m_verify.pause = on;
    std::lock_guard<std::mutex> l(m_mutex);
    if (on == m_pause) return;
    if (on) m_pauseStart = std::chrono::steady_clock::now();
    else m_pausedSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - m_pauseStart).count();
    m_pause = on;
}

double ConversionJob::PausedSeconds() {
    std::lock_guard<std::mutex> l(m_mutex);
    return m_pausedSeconds + (m_pause ? std::chrono::duration<double>(std::chrono::steady_clock::now() - m_pauseStart).count() : 0.0);
}

void ContainerCanvas(bool is4k, int container, int& w, int& h) { ContainerSize(is4k, container, w, h); }

const char* ConversionJob::StageLabel(int i) {
    switch (i) {
    case 0: return tr("Preparación", "Preparation");
    case 1: return tr("Fotogramas: GPU, JPEG 2000 y MXF", "Frames: GPU, JPEG 2000 and MXF");
    case 2: return tr("Empaquetado DCP: subtítulos, CPL, PKL", "DCP packaging: subtitles, CPL, PKL");
    case 3: return tr("Verificación del DCP", "DCP verification");
    default: return tr("Completado", "Completed");
    }
}

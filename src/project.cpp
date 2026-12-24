#include "i18n.h"
#include "project.h"
#include <windows.h>

#include "util.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace {

std::string Esc(const std::string& v) {   // keep a value on one line
    std::string o;
    for (char c : v) {
        if (c == '\n') o += "\\n";
        else if (c == '\\') o += "\\\\";
        else if (c != '\r') o += c;
    }
    return o;
}

std::string Unesc(const std::string& v) {
    std::string o;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '\\' && i + 1 < v.size()) { ++i; o += v[i] == 'n' ? '\n' : v[i]; }
        else o += v[i];
    }
    return o;
}

std::string Num(double v) {
    char b[64];
    std::snprintf(b, sizeof(b), "%.6g", v);
    return b;
}

std::string LookText(const ClipLook& l) {
    char b[256];
    std::snprintf(b, sizeof(b), "%d~%d,%d,%d,%d~%g~%g~%g~%g~%g~", l.use ? 1 : 0, l.crop[0], l.crop[1], l.crop[2], l.crop[3], l.brightness, l.contrast, l.saturation, l.gamma, l.gainDb);
    return std::string(b) + l.filter;
}

void ParseLook(const std::string& t, ClipLook& l) {
    std::vector<std::string> p;
    size_t a = 0;
    while (p.size() < 9) {
        const size_t b = t.find('~', a);
        if (b == std::string::npos) break;
        p.push_back(t.substr(a, b - a));
        a = b + 1;
    }
    if (p.size() < 7) return;
    l.use = p[0] == "1";
    std::sscanf(p[1].c_str(), "%d,%d,%d,%d", &l.crop[0], &l.crop[1], &l.crop[2], &l.crop[3]);
    l.brightness = (float)std::atof(p[2].c_str());
    l.contrast = (float)std::atof(p[3].c_str());
    l.saturation = (float)std::atof(p[4].c_str());
    l.gamma = (float)std::atof(p[5].c_str());
    l.gainDb = std::atof(p[6].c_str());
    l.filter = a <= t.size() ? t.substr(a) : std::string();
}

} // namespace

static void WriteProject(std::ostream& f, const JobSettings& s) {
    auto put = [&](const char* k, const std::string& v) { f << k << '=' << Esc(v) << "\n"; };
    f << "# WinDCP project\n";
    put("version", "2");
    put("input", s.input);
    put("output", WideToUtf8(s.outputRoot));
    put("title", s.title);
    put("fps", std::to_string(s.frameRate));
    put("is4k", s.is4k ? "1" : "0");
    put("container", std::to_string(s.container));
    put("start", Num(s.startSec));
    put("end", Num(s.endSec));
    put("reel", Num(s.reelSeconds));
    put("subtitle", s.subtitlePath);
    put("standard", std::to_string(s.standard));
    put("contentKind", std::to_string(s.contentKind));
    put("issuer", s.issuer);
    put("creator", s.creator);
    put("annotation", s.annotation);
    put("contentVersion", s.contentVersion);
    put("ratingAgency", s.ratingAgency);
    put("ratingLabel", s.ratingLabel);
    put("nameTemplate", s.nameTemplate);
    put("dcncName", s.dcncName ? "1" : "0");
    put("verify", s.verifyAfter ? "1" : "0");
    put("coverSheet", s.coverSheet ? "1" : "0");
    put("encrypt", s.encrypt ? "1" : "0");
    put("clearTracks", std::to_string(s.clearTracks));
    put("filesByTitle", s.filesByTitle ? "1" : "0");
    put("noMca", s.noMca ? "1" : "0");
    put("coverTemplate", s.coverTemplate);
    put("sign", s.sign ? "1" : "0");
    put("cpuJ2k", s.cpuJ2k ? "1" : "0");
    put("visualWeighting", s.visualWeighting ? "1" : "0");
    { std::string m; for (const auto& mk : s.markers) m += (m.empty() ? "" : ",") + mk.first + ":" + Num(mk.second); put("markers", m); }
    for (const auto& n : s.markerNotes) put(("markerNote_" + n.first).c_str(), n.second);
    put("subSize", std::to_string(s.subStyle.size));
    put("subColour", std::to_string(s.subStyle.rgb));
    put("subItalic", s.subStyle.italic ? "1" : "0");
    put("subEffect", std::to_string(s.subStyle.effect));
    put("subValign", std::to_string(s.subStyle.valign));
    put("subHalign", std::to_string(s.subStyle.halign));
    put("subVpos", Num(s.subStyle.vPosition));
    put("subLanguage", s.subStyle.language);
    put("subFont", WideToUtf8(s.subStyle.fontPath));
    put("subOffset", Num(s.subOffsetSec));
    put("subEffectColour", std::to_string(s.subStyle.effectRgb));
    put("subHpos", Num(s.subStyle.hPosition));
    put("subSpacing", Num(s.subStyle.lineSpacing));
    put("subStretch", Num(s.subStyle.stretch));
    put("subFadeIn", Num(s.subStyle.fadeIn));
    put("subFadeOut", Num(s.subStyle.fadeOut));
    put("burnedLanguage", s.burnedLanguage);
    put("dcpOv", s.dcpOv);
    // only a path is kept: a typed key is a secret and stays out of project files
    put("dcpKey", GetFileAttributesW(Utf8ToWide(s.dcpKey).c_str()) != INVALID_FILE_ATTRIBUTES ? s.dcpKey : std::string());
    put("gain", Num(s.audio.gainDb));
    {
        std::string v;
        for (double d : s.audio.chanDb) v += Num(d) + ",";
        put("faders", v);
        put("masterFader", Num(s.audio.masterDb));
        put("mute", std::to_string(s.audio.muteMask));
    }
    put("delay", Num(s.audio.delayMs));
    put("level", std::to_string(s.audio.level));
    put("levelPerChannel", s.audio.levelPerChannel ? "1" : "0");
    put("levelTarget", Num(s.audio.levelTarget));
    put("levelCeiling", Num(s.audio.levelCeiling));
    std::string map;
    for (int i = 0; i < 8; ++i) map += (i ? "," : "") + std::to_string(s.audio.map[i]);
    put("audioMap", map);
    {
        std::string pick;
        for (int i = 0; i < 8; ++i) pick += (i ? "," : "") + std::to_string(s.audio.pick[i]);
        put("audioPick", pick);
    }
    if (s.audio.useMatrix) {   // the cells in use, as out:source:dB
        std::string m;
        for (int c = 0; c < 8; ++c)
            for (int k = 0; k < 8; ++k)
                if (s.audio.matrix[c][k] > -99.0f) m += std::to_string(c) + ":" + std::to_string(k) + ":" + Num(s.audio.matrix[c][k]) + ";";
        put("audioMatrix", m);
    }
    put("audioChannels", std::to_string(s.audio.outChannels));
    put("audioRate", std::to_string(s.audio.rate));
    put("audioStream", std::to_string(s.audio.stream));
    put("subtitleStream", std::to_string(s.subtitleStream));
    { std::string c; for (double v : s.reelCuts) c += (c.empty() ? "" : ",") + Num(v); put("reelCuts", c); }
    put("reelAtClips", s.reelAtClips ? "1" : "0");
    put("reelAtChapters", s.reelAtChapters ? "1" : "0");
    for (size_t i = 0; i < s.extraClips.size(); ++i) {
        const ClipSettings& c = s.extraClips[i];
        put(("clip" + std::to_string(i)).c_str(), c.path + "|" + Num(c.startSec) + "|" + Num(c.endSec) + "|" + std::to_string(c.audioStream) + "|" +
                                                     c.subtitlePath + "|" + std::to_string(c.subtitleStream) + "|" + Num(c.subOffsetSec));
    }
    if (s.freeTracks) {
        put("freeTracks", "1");
        for (size_t i = 0; i < s.segments.size(); ++i) {
            const TrackSeg& g = s.segments[i];
            put(("seg" + std::to_string(i)).c_str(), std::to_string(g.kind) + "|" + std::to_string(g.channel) + "|" + std::to_string(g.stream) + "|" + Num(g.at) + "|" +
                                                        Num(g.in) + "|" + Num(g.len) + "|" + Num(g.gainDb) + "|" + g.path);
        }
        for (size_t i = 0; i < s.seeded.size(); ++i) put(("seed" + std::to_string(i)).c_str(), std::to_string(s.seeded[i].first) + "|" + s.seeded[i].second);
    }
    put("range", std::to_string(s.rangeMode));
    put("colour", std::to_string(s.colourMode));
    put("crop", std::to_string(s.crop[0]) + "," + std::to_string(s.crop[1]) + "," + std::to_string(s.crop[2]) + "," + std::to_string(s.crop[3]));
    put("autoCrop", s.autoCrop ? "1" : "0");
    put("matchSpeed", s.matchSpeed ? "1" : "0");
    put("scaleMode", std::to_string(s.pic.scaleMode));
    put("zoom", Num(s.pic.zoomPct));
    put("offsetX", Num(s.pic.offsetXPct));
    put("offsetY", Num(s.pic.offsetYPct));
    put("ratio", Num(s.pic.ratio));
    put("inGamma", std::to_string(s.pic.inGamma));
    put("gamut", std::to_string(s.pic.gamut));
    for (int i = 0; i < 8; ++i) put(("primary" + std::to_string(i)).c_str(), Num(s.pic.primaries[i]));
    put("brightness", Num(s.pic.brightness));
    put("contrast", Num(s.pic.contrast));
    put("saturation", Num(s.pic.saturation));
    put("gamma", Num(s.pic.gamma));
    put("lut", s.lutPath);
    put("filter", s.videoFilter);
    put("upmix", std::to_string(s.audio.upmix));
    put("resume", s.resume ? "1" : "0");
    put("stereo", std::to_string(s.stereo));
    put("repeat", std::to_string(s.repeat));
    put("lookMain", LookText(s.look));
    auto timingText = [](const ClipTiming& t) { return Num(t.blackBefore) + "," + Num(t.blackAfter) + "," + Num(t.fadeIn) + "," + Num(t.fadeOut) + (t.noPicture ? ",1" : ",0") + "," + Num(t.fps); };
    if (s.timing.Any()) put("timingMain", timingText(s.timing));
    put("eyeOnly", std::to_string(s.eyeOnly));
    put("signVideo", s.signVideo);
    put("signLanguage", s.signLanguage);
    for (size_t i = 0; i < s.extraClips.size(); ++i)
        if (s.extraClips[i].timing.Any()) put(("clipTiming" + std::to_string(i)).c_str(), timingText(s.extraClips[i].timing));
    for (size_t i = 0; i < s.extraClips.size(); ++i) {
        put(("clipRepeat" + std::to_string(i)).c_str(), std::to_string(s.extraClips[i].repeat));
        put(("clipLook" + std::to_string(i)).c_str(), LookText(s.extraClips[i].look));
    }
    put("fadeIn", Num(s.fadeInSec)); put("fadeOut", Num(s.fadeOutSec)); put("maxMbps", Num(s.maxMbps));
    put("burnSubtitles", s.burnSubtitles ? "1" : "0"); put("rightEye", s.rightEyePath);
    for (size_t i = 0; i < s.stems.size(); ++i) put(("stem" + std::to_string(i)).c_str(), s.stems[i].path + "|" + std::to_string(s.stems[i].channel) + "|" + Num(s.stems[i].gainDb));
    put("captions", s.captionPath);
    put("stemLayout", "dcp");
    for (size_t i = 0; i < s.extraCaptions.size(); ++i)
        put(("ccExtra" + std::to_string(i)).c_str(), s.extraCaptions[i].language + "|" + Num(s.extraCaptions[i].offsetSec) + "|" + s.extraCaptions[i].path);
    for (size_t i = 0; i < s.extraSubtitles.size(); ++i)
        put(("subExtra" + std::to_string(i)).c_str(), s.extraSubtitles[i].language + "|" + Num(s.extraSubtitles[i].offsetSec) + "|" + s.extraSubtitles[i].path);
    for (size_t i = 0; i < s.extraClips.size(); ++i) {
        const ClipSettings& c = s.extraClips[i];
        if (!c.captionPath.empty() || c.captionStream >= 0) put(("clipCc" + std::to_string(i)).c_str(), std::to_string(c.captionStream) + "|" + c.captionPath);
    }
    {
        const DcpMetadata& m = s.meta;
        put("metaFullTitle", m.fullTitle); put("metaTitleLang", m.titleLanguage); put("metaAudioLang", m.audioLanguage);
        put("metaTerritory", m.releaseTerritory); put("metaVersion", std::to_string(m.versionNumber)); put("metaStatus", std::to_string(m.versionStatus));
        put("metaChain", m.chain); put("metaDistributor", m.distributor); put("metaFacility", m.facility); put("metaStudio", m.studio);
        put("metaLuminance", Num(m.luminance)); put("metaLuminanceUnit", std::to_string(m.luminanceUnit));
        put("metaRedBand", m.redBand ? "1" : "0"); put("meta2dOf3d", m.twoDOfThreeD ? "1" : "0");
        put("metaOcap", m.openCaptions ? "1" : "0");
        for (size_t i = 0; i < m.ratings.size(); ++i) put(("metaRating" + std::to_string(i)).c_str(), m.ratings[i].first + "|" + m.ratings[i].second);
        for (size_t i = 0; i < m.altVersions.size(); ++i) put(("metaAlt" + std::to_string(i)).c_str(), m.altVersions[i]);
    }
    put("captionStream", std::to_string(s.captionStream));
    put("captionLanguage", s.captionLanguage);
    put("swapEyes", s.swapEyes ? "1" : "0");
}

std::string ProjectText(const JobSettings& s) {
    std::ostringstream o;
    WriteProject(o, s);
    return o.str();
}

bool SaveProject(const std::wstring& path, const JobSettings& s, std::string& err) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(path); return false; }
    WriteProject(f, s);
    if (!f.good()) { err = tr("error de escritura", "write error"); return false; }
    return true;
}

bool LoadProject(const std::wstring& path, JobSettings& s, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = tr("no se puede abrir ", "cannot open ") + WideToUtf8(path); return false; }
    std::map<std::string, std::string> kv;
    std::string line;
    bool first = true;
    while (std::getline(f, line)) {
        if (first && line.size() >= 3 && (unsigned char)line[0] == 0xEF) line.erase(0, 3);
        first = false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[line.substr(0, eq)] = Unesc(line.substr(eq + 1));
    }
    if (kv.find("input") == kv.end()) { err = tr("no es un proyecto de WinDCP (sin entrada)", "not a WinDCP project (no input)"); return false; }
    auto str = [&](const char* k, std::string& dst) { auto it = kv.find(k); if (it != kv.end()) dst = it->second; };
    auto num = [&](const char* k, double& dst) { auto it = kv.find(k); if (it != kv.end()) dst = std::atof(it->second.c_str()); };
    auto integer = [&](const char* k, int& dst) { auto it = kv.find(k); if (it != kv.end()) dst = std::atoi(it->second.c_str()); };
    auto flag = [&](const char* k, bool& dst) { auto it = kv.find(k); if (it != kv.end()) dst = it->second == "1"; };
    JobSettings d;   // defaults for keys that are missing
    s = d;
    str("input", s.input);
    { std::string o; str("output", o); s.outputRoot = Utf8ToWide(o); }
    str("title", s.title);
    integer("fps", s.frameRate);
    flag("is4k", s.is4k);
    integer("container", s.container);
    num("start", s.startSec);
    num("end", s.endSec);
    num("reel", s.reelSeconds);
    str("subtitle", s.subtitlePath);
    integer("standard", s.standard);
    integer("contentKind", s.contentKind);
    str("issuer", s.issuer);
    str("creator", s.creator);
    str("annotation", s.annotation);
    str("contentVersion", s.contentVersion);
    str("ratingAgency", s.ratingAgency);
    str("ratingLabel", s.ratingLabel);
    str("nameTemplate", s.nameTemplate);
    flag("dcncName", s.dcncName);
    flag("verify", s.verifyAfter);
    flag("coverSheet", s.coverSheet);
    flag("encrypt", s.encrypt);
    integer("clearTracks", s.clearTracks);
    flag("filesByTitle", s.filesByTitle);
    flag("noMca", s.noMca);
    str("coverTemplate", s.coverTemplate);
    flag("sign", s.sign);
    flag("cpuJ2k", s.cpuJ2k);
    flag("visualWeighting", s.visualWeighting);
    {
        s.markerNotes.clear();
        for (const auto& item : kv)
            if (item.first.compare(0, 11, "markerNote_") == 0) s.markerNotes[item.first.substr(11)] = item.second;
        auto it = kv.find("markers");
        if (it != kv.end()) {
            std::stringstream ms(it->second);
            for (std::string part; std::getline(ms, part, ',');) {
                const size_t c = part.find(':');
                if (c != std::string::npos) s.markers.push_back({part.substr(0, c), std::atof(part.c_str() + c + 1)});
            }
        }
    }
    integer("subSize", s.subStyle.size);
    { auto it = kv.find("subColour"); if (it != kv.end()) s.subStyle.rgb = (uint32_t)std::strtoul(it->second.c_str(), nullptr, 10) & 0xFFFFFF; }
    flag("subItalic", s.subStyle.italic);
    integer("subEffect", s.subStyle.effect);
    integer("subValign", s.subStyle.valign);
    integer("subHalign", s.subStyle.halign);
    num("subVpos", s.subStyle.vPosition);
    str("subLanguage", s.subStyle.language);
    { std::string o; str("subFont", o); s.subStyle.fontPath = Utf8ToWide(o); }
    num("subOffset", s.subOffsetSec);
    { auto it = kv.find("subEffectColour"); if (it != kv.end()) s.subStyle.effectRgb = (uint32_t)std::strtoul(it->second.c_str(), nullptr, 10) & 0xFFFFFF; }
    num("subHpos", s.subStyle.hPosition);
    num("subSpacing", s.subStyle.lineSpacing);
    num("subStretch", s.subStyle.stretch);
    num("subFadeIn", s.subStyle.fadeIn);
    num("subFadeOut", s.subStyle.fadeOut);
    str("burnedLanguage", s.burnedLanguage);
    str("dcpKey", s.dcpKey);
    str("dcpOv", s.dcpOv);
    num("gain", s.audio.gainDb);
    {
        std::string v;
        str("faders", v);
        std::stringstream in(v);
        std::string part;
        for (int i = 0; i < 16 && std::getline(in, part, ','); ++i) s.audio.chanDb[i] = std::clamp(std::atof(part.c_str()), -60.0, 12.0);
        num("masterFader", s.audio.masterDb);
        {
            double mute = 0;
            num("mute", mute);
            s.audio.muteMask = (unsigned)std::clamp(mute, 0.0, 65535.0);
        }
    }
    num("delay", s.audio.delayMs);
    integer("level", s.audio.level);
    flag("levelPerChannel", s.audio.levelPerChannel);
    num("levelTarget", s.audio.levelTarget);
    num("levelCeiling", s.audio.levelCeiling);
    if (auto it = kv.find("audioMatrix"); it != kv.end()) ParseAudioMatrix(it->second, s.audio);
    { auto it = kv.find("audioPick"); if (it != kv.end()) std::sscanf(it->second.c_str(), "%d,%d,%d,%d,%d,%d,%d,%d", &s.audio.pick[0], &s.audio.pick[1], &s.audio.pick[2], &s.audio.pick[3], &s.audio.pick[4], &s.audio.pick[5], &s.audio.pick[6], &s.audio.pick[7]); }
    { auto it = kv.find("audioMap"); if (it != kv.end()) std::sscanf(it->second.c_str(), "%d,%d,%d,%d,%d,%d,%d,%d", &s.audio.map[0], &s.audio.map[1], &s.audio.map[2], &s.audio.map[3], &s.audio.map[4], &s.audio.map[5], &s.audio.map[6], &s.audio.map[7]); }
    integer("audioChannels", s.audio.outChannels);
    if (s.audio.outChannels != 8) s.audio.outChannels = 6;
    integer("audioRate", s.audio.rate);
    if (s.audio.rate != 96000) s.audio.rate = 48000;
    integer("audioStream", s.audio.stream);
    integer("subtitleStream", s.subtitleStream);
    {
        auto it = kv.find("reelCuts");
        if (it != kv.end()) { std::stringstream rs(it->second); for (std::string part; std::getline(rs, part, ',');) if (!part.empty()) s.reelCuts.push_back(std::atof(part.c_str())); }
    }
    flag("reelAtClips", s.reelAtClips);
    flag("reelAtChapters", s.reelAtChapters);
    for (int i = 0;; ++i) {
        auto it = kv.find("clip" + std::to_string(i));
        if (it == kv.end()) break;
        std::vector<std::string> p;
        { std::stringstream cs(it->second); for (std::string part; std::getline(cs, part, '|');) p.push_back(part); }
        while (p.size() < 7) p.push_back("");
        ClipSettings c;
        c.path = p[0];
        c.startSec = std::atof(p[1].c_str());
        c.endSec = std::atof(p[2].c_str());
        c.audioStream = p[3].empty() ? -1 : std::atoi(p[3].c_str());
        c.subtitlePath = p[4];
        c.subtitleStream = p[5].empty() ? -1 : std::atoi(p[5].c_str());
        c.subOffsetSec = std::atof(p[6].c_str());
        if (!c.path.empty()) s.extraClips.push_back(c);
    }
    flag("freeTracks", s.freeTracks);
    s.segments.clear();
    s.seeded.clear();
    for (int i = 0;; ++i) {
        auto it = kv.find("seg" + std::to_string(i));
        if (it == kv.end()) break;
        std::vector<std::string> p;
        { std::stringstream ss(it->second); for (std::string part; std::getline(ss, part, '|');) p.push_back(part); }
        if (p.size() < 8) continue;
        TrackSeg g;
        g.kind = std::atoi(p[0].c_str()); g.channel = std::atoi(p[1].c_str()); g.stream = std::atoi(p[2].c_str());
        g.at = std::atof(p[3].c_str()); g.in = std::atof(p[4].c_str()); g.len = std::atof(p[5].c_str()); g.gainDb = std::atof(p[6].c_str());
        g.path = p[7];
        s.segments.push_back(g);
    }
    for (int i = 0;; ++i) {
        auto it = kv.find("seed" + std::to_string(i));
        if (it == kv.end()) break;
        const size_t bar = it->second.find('|');
        if (bar != std::string::npos) s.seeded.push_back({std::atoi(it->second.c_str()), it->second.substr(bar + 1)});
    }
    integer("range", s.rangeMode);
    integer("colour", s.colourMode);
    { auto it = kv.find("crop"); if (it != kv.end()) std::sscanf(it->second.c_str(), "%d,%d,%d,%d", &s.crop[0], &s.crop[1], &s.crop[2], &s.crop[3]); }
    flag("autoCrop", s.autoCrop);
    flag("matchSpeed", s.matchSpeed);
    integer("scaleMode", s.pic.scaleMode);
    { double v = s.pic.zoomPct; num("zoom", v); s.pic.zoomPct = (float)v; }
    { double v = s.pic.offsetXPct; num("offsetX", v); s.pic.offsetXPct = (float)v; }
    { double v = s.pic.offsetYPct; num("offsetY", v); s.pic.offsetYPct = (float)v; }
    { double v = s.pic.ratio; num("ratio", v); s.pic.ratio = (float)v; }
    integer("inGamma", s.pic.inGamma);
    integer("gamut", s.pic.gamut);
    for (int i = 0; i < 8; ++i) { double v = s.pic.primaries[i]; num(("primary" + std::to_string(i)).c_str(), v); s.pic.primaries[i] = (float)v; }
    { double v = s.pic.brightness; num("brightness", v); s.pic.brightness = (float)v; }
    { double v = s.pic.contrast; num("contrast", v); s.pic.contrast = (float)v; }
    { double v = s.pic.saturation; num("saturation", v); s.pic.saturation = (float)v; }
    { double v = s.pic.gamma; num("gamma", v); s.pic.gamma = (float)v; }
    str("lut", s.lutPath);
    str("filter", s.videoFilter);
    integer("upmix", s.audio.upmix);
    flag("resume", s.resume);
    integer("stereo", s.stereo);
    integer("eyeOnly", s.eyeOnly);
    integer("repeat", s.repeat);
    auto parseTiming = [&](const std::string& key, ClipTiming& t) {
        auto it = kv.find(key);
        int noPic = 0;
        if (it != kv.end()) std::sscanf(it->second.c_str(), "%lf,%lf,%lf,%lf,%d,%lf", &t.blackBefore, &t.blackAfter, &t.fadeIn, &t.fadeOut, &noPic, &t.fps);
        t.noPicture = noPic != 0;
    };
    parseTiming("timingMain", s.timing);
    for (size_t i = 0; i < s.extraClips.size(); ++i) parseTiming("clipTiming" + std::to_string(i), s.extraClips[i].timing);
    { auto it = kv.find("lookMain"); if (it != kv.end()) ParseLook(it->second, s.look); }
    for (size_t i = 0; i < s.extraClips.size(); ++i) {
        auto r = kv.find("clipRepeat" + std::to_string(i));
        if (r != kv.end()) s.extraClips[i].repeat = std::max(1, std::atoi(r->second.c_str()));
        auto l = kv.find("clipLook" + std::to_string(i));
        if (l != kv.end()) ParseLook(l->second, s.extraClips[i].look);
    }
    num("fadeIn", s.fadeInSec); num("fadeOut", s.fadeOutSec); num("maxMbps", s.maxMbps);
    flag("burnSubtitles", s.burnSubtitles); str("rightEye", s.rightEyePath);
    for (int i = 0;; ++i) {
        auto it = kv.find("stem" + std::to_string(i));
        if (it == kv.end()) break;
        std::vector<std::string> p;
        { std::stringstream ss(it->second); for (std::string part; std::getline(ss, part, '|');) p.push_back(part); }
        while (p.size() < 3) p.push_back("0");
        JobSettings::Stem st;
        st.path = p[0]; st.channel = std::atoi(p[1].c_str()); st.gainDb = std::atof(p[2].c_str());
        if (!st.path.empty()) s.stems.push_back(st);
    }
    str("captions", s.captionPath);
    if (kv.find("stemLayout") == kv.end() && s.audio.outChannels >= 8)   // older projects numbered the rear surrounds 6 and 7
        for (JobSettings::Stem& st : s.stems) if (st.channel == 6 || st.channel == 7) st.channel += 4;
    for (int i = 0;; ++i) {
        auto it = kv.find("subExtra" + std::to_string(i));
        if (it == kv.end()) break;
        const size_t a = it->second.find('|'), b = a == std::string::npos ? a : it->second.find('|', a + 1);
        if (b == std::string::npos) continue;
        JobSettings::ExtraSubtitle x;
        x.language = it->second.substr(0, a);
        x.offsetSec = std::atof(it->second.substr(a + 1, b - a - 1).c_str());
        x.path = it->second.substr(b + 1);
        if (!x.path.empty()) s.extraSubtitles.push_back(x);
    }
    for (int i = 0;; ++i) {
        auto it = kv.find("ccExtra" + std::to_string(i));
        if (it == kv.end()) break;
        const size_t a = it->second.find('|'), b = a == std::string::npos ? a : it->second.find('|', a + 1);
        if (b == std::string::npos) continue;
        JobSettings::ExtraSubtitle x;
        x.language = it->second.substr(0, a);
        x.offsetSec = std::atof(it->second.substr(a + 1, b - a - 1).c_str());
        x.path = it->second.substr(b + 1);
        if (!x.path.empty()) s.extraCaptions.push_back(x);
    }
    for (size_t i = 0; i < s.extraClips.size(); ++i) {
        auto it = kv.find("clipCc" + std::to_string(i));
        const size_t bar = it == kv.end() ? std::string::npos : it->second.find('|');
        if (bar == std::string::npos) continue;
        s.extraClips[i].captionStream = std::atoi(it->second.c_str());
        s.extraClips[i].captionPath = it->second.substr(bar + 1);
    }
    {
        DcpMetadata& m = s.meta;
        str("metaFullTitle", m.fullTitle); str("metaTitleLang", m.titleLanguage); str("metaAudioLang", m.audioLanguage);
        str("metaTerritory", m.releaseTerritory); integer("metaVersion", m.versionNumber); integer("metaStatus", m.versionStatus);
        str("metaChain", m.chain); str("metaDistributor", m.distributor); str("metaFacility", m.facility); str("metaStudio", m.studio);
        num("metaLuminance", m.luminance); integer("metaLuminanceUnit", m.luminanceUnit);
        flag("metaRedBand", m.redBand); flag("meta2dOf3d", m.twoDOfThreeD); flag("metaOcap", m.openCaptions);
        for (int i = 0;; ++i) {
            auto it = kv.find("metaRating" + std::to_string(i));
            if (it == kv.end()) break;
            const size_t bar = it->second.find('|');
            if (bar != std::string::npos) m.ratings.push_back({it->second.substr(0, bar), it->second.substr(bar + 1)});
        }
        for (int i = 0;; ++i) {
            auto it = kv.find("metaAlt" + std::to_string(i));
            if (it == kv.end()) break;
            m.altVersions.push_back(it->second);
        }
    }
    integer("captionStream", s.captionStream);
    str("captionLanguage", s.captionLanguage);
    str("signVideo", s.signVideo);
    str("signLanguage", s.signLanguage);
    flag("swapEyes", s.swapEyes);
    static const int okFps[] = {24, 25, 30, 48, 50, 60, 96, 100, 120, 16, 20};
    bool fpsOk = false;
    for (int r : okFps) fpsOk |= r == s.frameRate;
    if (!fpsOk) { err = tr("cadencia no admitida en el proyecto", "unsupported frame rate in the project"); return false; }
    if (s.is4k && s.frameRate >= 48) s.frameRate = 24;
    return true;
}

bool LoadBatchList(const std::wstring& path, std::vector<std::wstring>& out, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = tr("no se puede abrir ", "cannot open ") + WideToUtf8(path); return false; }
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() >= 3 && (unsigned char)line[0] == 0xEF) line.erase(0, 3);
        if (line.size() > 1 && line.front() == '"' && line.back() == '"') line = line.substr(1, line.size() - 2);   // "Copy as path"
        if (line.empty() || line[0] == '#') continue;
        out.push_back(Utf8ToWide(line));
    }
    if (out.empty()) { err = tr("la lista de lotes está vacía", "the batch list is empty"); return false; }
    return true;
}

#include "i18n.h"
#include <iterator>
#include <cstring>
#include <cmath>
#include <cctype>
#include "subtitles.h"
#include "media_source.h"

#include "util.h"
#include "xml_tree.h"
#include "AS_DCP.h"
#undef snprintf   // asdcplib's platform header redefines it

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <sstream>

namespace {

// "00:01:02,500" (SubRip) -> seconds
bool ParseSrtTime(const std::string& s, double& seconds) {
    int h = 0, m = 0, sec = 0, ms = 0;
    if (std::sscanf(s.c_str(), "%d:%d:%d,%d", &h, &m, &sec, &ms) != 4 &&
        std::sscanf(s.c_str(), "%d:%d:%d.%d", &h, &m, &sec, &ms) != 4) {
        h = 0;
        if (std::sscanf(s.c_str(), "%d:%d.%d", &m, &sec, &ms) != 3) return false;   // WebVTT without hours
    }
    seconds = h * 3600.0 + m * 60.0 + sec + ms / 1000.0;
    return true;
}

// A subtitle file as UTF-8, whatever it was saved in: UTF-8 (with or without BOM), UTF-16 with BOM, or the Windows code
// page (what an old editor on a Western system writes: read as UTF-8 it would lose every accent).
bool ReadSubtitleText(const std::wstring& path, std::string& text) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    text = ss.str();
    const auto byte = [&](size_t i) { return (unsigned char)text[i]; };
    if (text.size() >= 3 && byte(0) == 0xEF && byte(1) == 0xBB && byte(2) == 0xBF) { text.erase(0, 3); return true; }
    if (text.size() >= 2 && ((byte(0) == 0xFF && byte(1) == 0xFE) || (byte(0) == 0xFE && byte(1) == 0xFF))) {
        const bool big = byte(0) == 0xFE;
        std::wstring w;
        for (size_t i = 2; i + 1 < text.size(); i += 2) w += (wchar_t)(big ? (byte(i) << 8) | byte(i + 1) : byte(i) | (byte(i + 1) << 8));
        text = WideToUtf8(w);
        return true;
    }
    if (!text.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), (int)text.size(), nullptr, 0)) {
        const UINT page = GetACP() == CP_UTF8 ? 1252 : GetACP();
        const int n = MultiByteToWideChar(page, 0, text.data(), (int)text.size(), nullptr, 0);
        if (n > 0) {
            std::wstring w((size_t)n, L'\0');
            MultiByteToWideChar(page, 0, text.data(), (int)text.size(), &w[0], n);
            text = WideToUtf8(w);
        }
    }
    return true;
}

std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string Xml(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        case '\r': break;
        default: if ((unsigned char)c >= 0x20 || c == '\n' || c == '\t') o += c;   // XML 1.0 admits no other control character
        }
    }
    return o;
}

// HH:MM:SS:FF timecode for a frame count at the given rate.
std::string Timecode(int64_t frame, int fps) {
    const int64_t ff = frame % fps;
    const int64_t total = frame / fps;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld:%02lld", (long long)(total / 3600),
                  (long long)((total / 60) % 60), (long long)(total % 60), (long long)ff);
    return buf;
}

std::string Hex2(unsigned v) {
    char b[8];
    std::snprintf(b, sizeof(b), "%02X", v & 255);
    return b;
}

// "FF" + RRGGBB as ARGB text.
std::string Argb(uint32_t rgb) { return "FF" + Hex2(rgb >> 16) + Hex2(rgb >> 8) + Hex2(rgb); }

std::vector<std::string> SplitLines(const std::string& s) {
    std::vector<std::string> v;
    std::string cur;
    for (char c : s) {
        if (c == '\n') { v.push_back(cur); cur.clear(); }
        else cur += c;
    }
    v.push_back(cur);
    return v;
}

const char* EffectName(int e) { return e == 1 ? "border" : (e == 2 ? "shadow" : "none"); }

// Advance between two lines of one cue, as a percentage of the picture height (1.2 x the em size of an 11 in screen).
double LineStep(int size) { return size / 792.0 * 100.0 * 1.2; }

// The content of a <Text> element. A line with italic parts is written as a sequence of <Font> runs, so that their order survives.
std::string LineXml(const std::vector<TextRun>& runs, bool baseItalic) {
    bool differs = false;
    for (const TextRun& r : runs) differs |= r.italic;
    std::string o;
    for (const TextRun& r : runs) {
        if (!differs) o += Xml(r.text);
        else o += std::string("<Font Italic=\"") + (r.italic || baseItalic ? "yes" : "no") + "\">" + Xml(r.text) + "</Font>";
    }
    return o;
}

const char* HName(int h) { return h == 0 ? "left" : (h == 2 ? "right" : "center"); }
const char* VName(int v) { return v == 1 ? "top" : (v == 2 ? "center" : "bottom"); }

// Fade length in frames: never more than half of the cue.
int64_t FadeFrames(double sec, int fps, int64_t cueFrames) {
    return std::clamp<int64_t>((int64_t)std::llround(sec * fps), 0, cueFrames / 2);
}

} // namespace

std::string CleanCueText(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '{' && i + 1 < s.size() && s[i + 1] == '\\') {   // {\an8}, {\i1}
            const size_t e = s.find('}', i);
            if (e != std::string::npos) {
                const std::string b = s.substr(i, e - i);
                if (b.find("\\i1") != std::string::npos) o += "<i>";
                else if (b.find("\\i0") != std::string::npos) o += "</i>";
                i = e;
                continue;
            }
        }
        if (c == '<' && i + 1 < s.size() && (std::isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/' || std::isdigit((unsigned char)s[i + 1]))) {
            const size_t e = s.find('>', i);
            if (e != std::string::npos && s.find('\n', i) > e) {
                const std::string tag = s.substr(i + 1, e - i - 1);
                if (tag == "i" || tag == "I") o += "<i>";
                else if (tag == "/i" || tag == "/I") o += "</i>";
                i = e;
                continue;
            }
        }
        if (c == '&') {
            static const std::pair<const char*, const char*> ent[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "}, {"&lrm;", ""}, {"&rlm;", ""}};
            bool done = false;
            for (const auto& x : ent) {
                const size_t n = std::strlen(x.first);
                if (s.compare(i, n, x.first) == 0) { o += x.second; i += n - 1; done = true; break; }
            }
            if (done) continue;
        }
        o += c;
    }
    return o;
}

// Timed text goes out in Unicode normalization form C (ISDCF): an accent typed on a Mac arrives decomposed.
static std::string Nfc(const std::string& utf8) {
    const std::wstring w = Utf8ToWide(utf8);
    if (w.empty()) return utf8;
    const int need = NormalizeString(NormalizationC, w.data(), (int)w.size(), nullptr, 0);
    if (need <= 0) return utf8;
    std::wstring out((size_t)need, L'\0');
    const int got = NormalizeString(NormalizationC, w.data(), (int)w.size(), out.data(), need);
    if (got <= 0) return utf8;
    out.resize((size_t)got);
    return WideToUtf8(out);
}

std::vector<std::vector<TextRun>> CueLines(const std::string& raw) {
    const std::string s = Nfc(raw);
    std::vector<std::vector<TextRun>> lines(1);
    bool italic = false;
    std::string cur;
    auto flush = [&] { if (!cur.empty()) lines.back().push_back({cur, italic}); cur.clear(); };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s.compare(i, 3, "<i>") == 0) { flush(); italic = true; i += 2; }
        else if (s.compare(i, 4, "</i>") == 0) { flush(); italic = false; i += 3; }
        else if (s[i] == '\n') { flush(); lines.emplace_back(); }
        else if (s[i] != '\r') cur += s[i];
    }
    flush();
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const std::vector<TextRun>& l) { return l.empty(); }), lines.end());
    return lines;
}

std::string PlainText(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s.compare(i, 3, "<i>") == 0) i += 2;
        else if (s.compare(i, 4, "</i>") == 0) i += 3;
        else o += s[i];
    }
    return o;
}

double SubtitleLinePos(const SubtitleStyle& st, int i, int n) {
    const double step = LineStep(st.size) * st.lineSpacing / 100.0;
    if (st.valign == 1) return st.vPosition + i * step;
    if (st.valign == 2) return st.vPosition + (i - (n - 1) / 2.0) * step;   // positive is downwards from the middle
    return st.vPosition + (n - 1 - i) * step;
}

std::string FontFamilyOfFile(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::string d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto u16 = [&](size_t o) -> uint32_t { return o + 2 <= d.size() ? ((uint32_t)(uint8_t)d[o] << 8) | (uint8_t)d[o + 1] : 0; };
    auto u32 = [&](size_t o) -> uint32_t { return (u16(o) << 16) | u16(o + 2); };
    size_t base = d.compare(0, 4, "ttcf") == 0 ? u32(12) : 0;
    for (uint32_t i = 0; i < u16(base + 4); ++i) {
        const size_t rec = base + 12 + i * 16;
        if (rec + 16 > d.size() || d.compare(rec, 4, "name") != 0) continue;
        const size_t t = u32(rec + 8), strings = t + u16(t + 4);
        for (uint32_t k = 0; k < u16(t + 2); ++k) {
            const size_t r = t + 6 + k * 12;
            if (u16(r) != 3 || u16(r + 6) != 1) continue;   // Windows platform, family name (UTF-16BE)
            std::wstring w;
            for (size_t p = strings + u16(r + 10), end = p + u16(r + 8); p + 1 < end && p + 1 < d.size(); p += 2) w += (wchar_t)u16(p);
            return WideToUtf8(w);
        }
    }
    return {};
}

std::string AssScript(const std::vector<SrtCue>& cues, const SubtitleStyle& st, int width, int height, double offsetSec,
                      double fontScale, const std::string& fontName) {
    const int ry = 1080, rx = width > 0 && height > 0 ? (int)std::llround(1080.0 * width / height) : 1920;
    const double fs = st.size / 792.0 * ry * 1.117 * fontScale;   // ASS sizes are cell heights, DCP sizes are em squares
    auto colour = [](uint32_t c) { return "&H00" + Hex2(c) + Hex2(c >> 8) + Hex2(c >> 16); };
    auto stamp = [](double t) {
        const long long cs = (long long)std::llround(std::max(0.0, t) * 100.0);
        char b[32];
        std::snprintf(b, sizeof(b), "%lld:%02lld:%02lld.%02lld", cs / 360000, (cs / 6000) % 60, (cs / 100) % 60, cs % 100);
        return std::string(b);
    };
    std::ostringstream x;
    x << "[Script Info]\nScriptType: v4.00+\nPlayResX: " << rx << "\nPlayResY: " << ry << "\nWrapStyle: 2\nScaledBorderAndShadow: yes\n\n"
      << "[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, "
         "ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
      << "Style: D," << (fontName.empty() ? "Arial" : fontName) << "," << (int)std::llround(fs) << "," << colour(st.rgb) << "," << colour(st.rgb) << ","
      << colour(st.effectRgb) << "," << colour(st.effectRgb) << ",0," << (st.italic ? -1 : 0) << ",0,0," << st.stretch * 100.0 << ",100,0,0,1,"
      << (st.effect == 1 ? fs * 0.05 : 0.0) << "," << (st.effect == 2 ? fs * 0.06 : 0.0) << ",2,0,0,0,1\n\n"
      << "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    const int an = (st.valign == 1 ? 7 : (st.valign == 2 ? 4 : 1)) + st.halign;
    const double px = st.halign == 0 ? rx * st.hPosition / 100.0 : (st.halign == 2 ? rx * (1.0 - st.hPosition / 100.0) : rx * (0.5 + st.hPosition / 100.0));
    for (const SrtCue& c : cues) {
        const double a = c.start + offsetSec, b = c.end + offsetSec;
        if (b <= 0.0 || b <= a) continue;
        const std::vector<std::vector<TextRun>> lines = CueLines(c.text);
        const int n = (int)lines.size();
        for (int i = 0; i < n; ++i) {
            const double v = SubtitleLinePos(st, i, n) / 100.0 * ry;
            const double py = st.valign == 1 ? v : (st.valign == 2 ? ry * 0.5 + v : ry - v);
            x << "Dialogue: 0," << stamp(a) << "," << stamp(b) << ",D,,0,0,0,,{\\an" << an << "\\pos(" << (int)std::llround(px) << "," << (int)std::llround(py) << ")";
            if (st.fadeIn > 0.0 || st.fadeOut > 0.0) x << "\\fad(" << (int)std::llround(st.fadeIn * 1000) << "," << (int)std::llround(st.fadeOut * 1000) << ")";
            x << "}";
            for (const TextRun& r : lines[(size_t)i]) {
                std::string t;
                for (char ch : r.text) t += ch == '{' ? '(' : (ch == '}' ? ')' : ch);
                if (r.italic && !st.italic) x << "{\\i1}" << t << "{\\i0}";
                else x << t;
            }
            x << "\n";
        }
    }
    return x.str();
}

bool ParseSrt(const std::wstring& path, std::vector<SrtCue>& out, std::string& err) {
    std::string text;
    if (!ReadSubtitleText(path, text)) { err = tr("no se puede abrir el archivo de subtítulos ", "cannot open subtitle file ") + WideToUtf8(path); return false; }

    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    // Blocks: optional index line, "start --> end" line, then text lines until a blank line.
    for (size_t i = 0; i < lines.size(); ++i) {
        const size_t arrow = lines[i].find("-->");
        if (arrow == std::string::npos) continue;
        SrtCue cue;
        if (!ParseSrtTime(Trim(lines[i].substr(0, arrow)), cue.start) ||
            !ParseSrtTime(Trim(lines[i].substr(arrow + 3)), cue.end)) {
            err = tr("línea de tiempo incorrecta en el archivo de subtítulos: ", "bad time line in subtitle file: ") + lines[i];
            return false;
        }
        std::string body;
        for (size_t j = i + 1; j < lines.size() && !Trim(lines[j]).empty(); ++j) {
            // a file without the blank line between cues: the next one starts with its time line, maybe after its number
            if (lines[j].find("-->") != std::string::npos) break;
            const std::string t = Trim(lines[j]);
            if (j + 1 < lines.size() && lines[j + 1].find("-->") != std::string::npos && t.find_first_not_of("0123456789") == std::string::npos) break;
            if (!body.empty()) body += "\n";
            body += Trim(lines[j]);
        }
        cue.text = Trim(CleanCueText(body));
        if (!PlainText(cue.text).empty() && cue.end > cue.start) out.push_back(cue);
        i += 1;
    }
    if (out.empty()) { err = tr("no se encontraron líneas de subtítulos", "no subtitle cues found"); return false; }
    return true;
}

bool ParseAss(const std::wstring& path, std::vector<SrtCue>& out, std::string& err) {
    std::string text;
    if (!ReadSubtitleText(path, text)) { err = tr("no se puede abrir el archivo de subtítulos ", "cannot open subtitle file ") + WideToUtf8(path); return false; }
    std::istringstream in(text);
    int startCol = 1, endCol = 2, textCol = 9, nCols = 10;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("Format:", 0) == 0 && line.find("Start") != std::string::npos) {
            std::vector<std::string> cols;
            std::istringstream cs(line.substr(7));
            for (std::string c; std::getline(cs, c, ',');) cols.push_back(Trim(c));
            nCols = (int)cols.size();
            for (int i = 0; i < nCols; ++i) {
                if (cols[(size_t)i] == "Start") startCol = i;
                else if (cols[(size_t)i] == "End") endCol = i;
                else if (cols[(size_t)i] == "Text") textCol = i;
            }
            continue;
        }
        if (line.rfind("Dialogue:", 0) != 0) continue;
        std::vector<std::string> fld;
        std::string rest = line.substr(9);
        for (int i = 0; i < nCols - 1; ++i) {
            const size_t c = rest.find(',');
            if (c == std::string::npos) break;
            fld.push_back(rest.substr(0, c));
            rest.erase(0, c + 1);
        }
        fld.push_back(rest);
        if ((int)fld.size() <= std::max({startCol, endCol, textCol})) continue;
        SrtCue cue;
        if (!ParseSrtTime(Trim(fld[(size_t)startCol]), cue.start) || !ParseSrtTime(Trim(fld[(size_t)endCol]), cue.end)) continue;
        std::string body;
        const std::string& raw = fld[(size_t)textCol];
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '{') {                       // override block {\i1} ...
                const size_t e = raw.find('}', i);
                if (e == std::string::npos) break;
                const std::string blk = raw.substr(i, e - i);
                if (blk.find("\\i1") != std::string::npos) body += "<i>";
                else if (blk.find("\\i0") != std::string::npos) body += "</i>";
                i = e;
            } else if (raw[i] == '\\' && i + 1 < raw.size() && (raw[i + 1] == 'N' || raw[i + 1] == 'n')) {
                body += '\n';
                ++i;
            } else {
                body += raw[i];
            }
        }
        cue.text = Trim(body);
        if (!cue.text.empty() && cue.end > cue.start) out.push_back(cue);
    }
    if (out.empty()) { err = tr("no se encontraron líneas de subtítulos", "no subtitle cues found"); return false; }
    std::sort(out.begin(), out.end(), [](const SrtCue& a, const SrtCue& b) { return a.start < b.start; });
    return true;
}

// A DCP subtitle document (Interop or SMPTE XML, or an unencrypted SMPTE MXF), times turned into seconds.
static bool ParseDcpSubtitleFile(const std::wstring& path, std::vector<SrtCue>& out, std::string& err) {
    std::string xml;
    if (path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".mxf") == 0) {
        ASDCP::TimedText::MXFReader rd;
        ASDCP::WriterInfo wi;
        if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(path))) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) { err = tr("no es un MXF de texto temporizado", "not a timed text MXF"); return false; }
        if (wi.EncryptedEssence) { err = tr("el MXF de subtítulos está cifrado: añada su DCP como contenido", "the subtitle MXF is encrypted: add its DCP as content instead"); return false; }
        if (ASDCP_FAILURE(rd.ReadTimedTextResource(xml))) { err = tr("no se pueden leer los subtítulos del MXF", "cannot read the subtitles of the MXF"); return false; }
    } else {
        std::ifstream f(path, std::ios::binary);
        if (!f) { err = tr("no se puede abrir el archivo de subtítulos", "cannot open the subtitle file"); return false; }
        xml.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    std::vector<SubtitleCue> cues;
    SubtitleStyle st;
    std::string font;
    if (!ParseDcpSubtitleXml(xml, 1000, cues, st, font, err)) return false;
    for (const SubtitleCue& c : cues) out.push_back({c.startFrame / 1000.0, c.endFrame / 1000.0, c.text});
    if (out.empty()) { err = tr("no hay subtítulos en el archivo", "no subtitle in the file"); return false; }
    return true;
}

std::vector<std::string> SplitLanguages(const std::string& tags) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : tags + " ") {
        if (c != ' ' && c != ',' && c != ';' && c != '+' && c != '\t') { cur += c; continue; }
        if (!cur.empty() && std::find(out.begin(), out.end(), cur) == out.end()) out.push_back(cur);
        cur.clear();
    }
    return out;
}

std::string PrimaryLanguage(const std::string& tags) {
    const std::vector<std::string> all = SplitLanguages(tags);
    return all.empty() ? std::string() : all.front();
}

bool ParseSubtitleFile(const std::wstring& path, std::vector<SrtCue>& out, std::string& err) {
    std::wstring ext = path.size() >= 4 ? path.substr(path.size() - 4) : L"";
    for (auto& c : ext) c = (wchar_t)towlower(c);
    if (IsBitmapSubtitleFile(WideToUtf8(path))) {   // pictures, not text: nothing to read here
        err = tr("son subtítulos de imagen (PGS / DVD): solo se pueden grabar en la imagen como pista principal; aquí hace falta texto (SRT, VTT, ASS o DCP)",
                 "these are picture subtitles (PGS / DVD): they can only be burned into the picture as the main track; text is needed here (SRT, VTT, ASS or DCP)");
        return false;
    }
    if (ext == L".ass" || ext == L".ssa") return ParseAss(path, out, err);
    if (ext == L".xml" || ext == L".mxf") return ParseDcpSubtitleFile(path, out, err);
    return ParseSrt(path, out, err);   // .srt and .vtt
}

std::string SmpteSubtitleXml(const std::vector<SubtitleCue>& cues, int fps, const std::string& subtitleId,
                             const std::string& title, int reelNumber, int64_t reelFrames, const SubtitleStyle& st,
                             const std::string& fontUrn, const std::string& issueDate) {
    std::ostringstream x;
    x << "<SubtitleReel xmlns=\"http://www.smpte-ra.org/schemas/428-7/2010/DCST\">\n"
      << "  <Id>" << subtitleId << "</Id>\n"
      << "  <ContentTitleText>" << Xml(title) << "</ContentTitleText>\n"
      << "  <AnnotationText>" << Xml(title) << "</AnnotationText>\n"
      << "  <IssueDate>" << issueDate << "</IssueDate>\n"
      << "  <ReelNumber>" << reelNumber << "</ReelNumber>\n"
      << "  <Language>" << Xml(st.language) << "</Language>\n"
      << "  <EditRate>" << fps << " 1</EditRate>\n"
      << "  <TimeCodeRate>" << fps << "</TimeCodeRate>\n"
      << "  <StartTime>00:00:00:00</StartTime>\n";
    if (!fontUrn.empty()) x << "  <LoadFont ID=\"theFontId\">" << fontUrn << "</LoadFont>\n";
    bool anyCue = false;
    for (const SubtitleCue& c : cues) {
        const int64_t in = c.startFrame < 0 ? 0 : c.startFrame;
        if ((reelFrames > 0 && c.endFrame > reelFrames ? reelFrames : c.endFrame) > in) anyCue = true;
    }
    if (!anyCue) {
        // SMPTE RP 428-22: a reel without lines carries one empty cue of 15 frames, at 4 s in the first reel and at 1 s in
        // the others, inside a Font without attributes.
        int64_t in = (reelNumber <= 1 ? 4 : 1) * (int64_t)fps;
        if (reelFrames > 0 && in + 15 > reelFrames) in = reelFrames > 15 ? reelFrames - 15 : 0;
        const int64_t out = reelFrames > 0 && in + 15 > reelFrames ? reelFrames : in + 15;
        x << "  <SubtitleList>\n    <Font>\n"
          << "      <Subtitle TimeIn=\"" << Timecode(in, fps) << "\" TimeOut=\"" << Timecode(out, fps) << "\">\n"
          << "        <Text></Text>\n      </Subtitle>\n    </Font>\n  </SubtitleList>\n</SubtitleReel>\n";
        return x.str();
    }
    x << "  <SubtitleList>\n"
      << "    <Font ID=\"theFontId\" Italic=\"" << (st.italic ? "yes" : "no") << "\" Underline=\"no\" Weight=\"normal\""
      << " Color=\"" << Argb(st.rgb) << "\" Size=\"" << st.size << "\" Effect=\"" << EffectName(st.effect)
      << "\" EffectColor=\"" << Argb(st.effectRgb) << "\"";
    if (std::fabs(st.stretch - 1.0) > 0.001) x << " AspectAdjust=\"" << st.stretch << "\"";
    x << ">\n";
    int spot = 1;
    char vp[32];
    for (const SubtitleCue& c : cues) {
        const int64_t in = c.startFrame < 0 ? 0 : c.startFrame;
        const int64_t out = reelFrames > 0 && c.endFrame > reelFrames ? reelFrames : c.endFrame;
        if (out <= in) continue;
        const std::vector<std::vector<TextRun>> lines = CueLines(c.text);
        const int64_t up = FadeFrames(st.fadeIn, fps, out - in), down = FadeFrames(st.fadeOut, fps, out - in);
        x << "      <Subtitle SpotNumber=\"" << spot++ << "\" TimeIn=\"" << Timecode(in, fps) << "\" TimeOut=\""
          << Timecode(out, fps) << "\" FadeUpTime=\"" << Timecode(up, fps) << "\" FadeDownTime=\"" << Timecode(down, fps) << "\">\n";
        const int n = (int)lines.size();
        for (int i = 0; i < n; ++i) {
            const double pos = SubtitleLinePos(st, i, n);
            std::snprintf(vp, sizeof(vp), "%.1f", pos);
            x << "        <Text Halign=\"" << HName(st.halign) << "\"";
            if (std::fabs(st.hPosition) > 0.001) x << " Hposition=\"" << st.hPosition << "\"";
            x << " Valign=\"" << VName(st.valign) << "\" Vposition=\"" << vp << "\">" << LineXml(lines[(size_t)i], st.italic) << "</Text>\n";
        }
        x << "      </Subtitle>\n";
    }
    x << "    </Font>\n  </SubtitleList>\n</SubtitleReel>\n";
    return x.str();
}

// Interop DCSubtitle times are HH:MM:SS:TTT where TTT counts 1/250 s (not frames).
static std::string InteropTime(int64_t frame, int fps) {
    if (fps <= 0) fps = 24;
    const int64_t sec = frame / fps;
    const int ticks = (int)((frame % fps) * 250 / fps);
    char b[40];
    std::snprintf(b, sizeof(b), "%02d:%02d:%02d:%03d", (int)(sec / 3600), (int)((sec / 60) % 60), (int)(sec % 60), ticks);
    return b;
}

// The font carried inside the program (resource 101), written once next to the settings because a DCP embeds a file.
static std::wstring IncludedSubtitleFont() {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    const HMODULE self = GetModuleHandleW(nullptr);
    const HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));   // 10: RT_RCDATA
    wchar_t appData[MAX_PATH] = {};
    if (!res || !GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH)) return L"";
    const HGLOBAL loaded = LoadResource(self, res);
    const void* data = loaded ? LockResource(loaded) : nullptr;
    const DWORD size = SizeofResource(self, res);
    if (!data || !size) return L"";
    const std::wstring dir = std::wstring(appData) + L"\\WinDCP";
    const std::wstring fonts = dir + L"\\fonts";
    const std::wstring path = fonts + L"\\LiberationSans-Regular.ttf";
    WIN32_FILE_ATTRIBUTE_DATA had{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &had) && had.nFileSizeLow == size) return path;
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW(fonts.c_str(), nullptr);
    {   // written in place: a rename of a file just created can be refused while an antivirus reads it
        std::ofstream f(path.c_str(), std::ios::binary);
        f.write(static_cast<const char*>(data), size);
        f.close();
        if (!f) return L"";
    }
    return path;
}

std::wstring DefaultSubtitleFont() {
    const std::wstring included = IncludedSubtitleFont();
    if (!included.empty()) return included;
    wchar_t win[MAX_PATH] = {};
    if (!GetWindowsDirectoryW(win, MAX_PATH)) return L"";
    for (const wchar_t* f : {L"\\Fonts\\arial.ttf", L"\\Fonts\\segoeui.ttf", L"\\Fonts\\calibri.ttf"}) {
        const std::wstring p = std::wstring(win) + f;
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
    }
    return L"";
}

std::string InteropSubtitleXml(const std::vector<SubtitleCue>& cues, int fps, const std::string& subtitleId,
                               const std::string& title, int reelNumber, int64_t reelFrames, const SubtitleStyle& st,
                               const std::string& fontFile) {
    std::ostringstream x;
    x << "<DCSubtitle Version=\"1.0\">\n"
      << "  <SubtitleID>" << subtitleId.substr(subtitleId.find_last_of(':') + 1) << "</SubtitleID>\n"
      << "  <MovieTitle>" << Xml(title) << "</MovieTitle>\n"
      << "  <ReelNumber>" << reelNumber << "</ReelNumber>\n"
      << "  <Language>" << Xml(st.language) << "</Language>\n";
    if (!fontFile.empty()) x << "  <LoadFont Id=\"theFontId\" URI=\"" << Xml(fontFile) << "\"/>\n";
    x << "  <Font Id=\"theFontId\" Italic=\"" << (st.italic ? "yes" : "no") << "\" Weight=\"normal\""
      << " Color=\"" << Argb(st.rgb) << "\" Size=\"" << st.size << "\" Effect=\"" << EffectName(st.effect)
      << "\" EffectColor=\"" << Argb(st.effectRgb) << "\"";
    if (std::fabs(st.stretch - 1.0) > 0.001) x << " AspectAdjust=\"" << st.stretch << "\"";
    x << ">\n";
    int spot = 1;
    char vp[32];
    for (const SubtitleCue& c : cues) {
        const int64_t in = c.startFrame < 0 ? 0 : c.startFrame;
        const int64_t out = reelFrames > 0 && c.endFrame > reelFrames ? reelFrames : c.endFrame;
        if (out <= in) continue;
        const std::vector<std::vector<TextRun>> lines = CueLines(c.text);
        const int64_t up = FadeFrames(st.fadeIn, fps, out - in), down = FadeFrames(st.fadeOut, fps, out - in);
        x << "    <Subtitle SpotNumber=\"" << spot++ << "\" TimeIn=\"" << InteropTime(in, fps) << "\" TimeOut=\""
          << InteropTime(out, fps) << "\" FadeUpTime=\"" << InteropTime(up, fps) << "\" FadeDownTime=\"" << InteropTime(down, fps) << "\">\n";
        const int n = (int)lines.size();
        for (int i = 0; i < n; ++i) {
            const double pos = SubtitleLinePos(st, i, n);
            std::snprintf(vp, sizeof(vp), "%.1f", pos);
            x << "      <Text HAlign=\"" << HName(st.halign) << "\"";
            if (std::fabs(st.hPosition) > 0.001) x << " HPosition=\"" << st.hPosition << "\"";
            x << " VAlign=\"" << VName(st.valign) << "\" VPosition=\"" << vp << "\">" << LineXml(lines[(size_t)i], st.italic) << "</Text>\n";
        }
        x << "    </Subtitle>\n";
    }
    x << "  </Font>\n</DCSubtitle>\n";
    return x.str();
}


// ---- reading a DCP subtitle document back ----
namespace {

void CollectNodes(const XNode& n, const char* name, std::vector<const XNode*>& out) {
    if (n.name == name) out.push_back(&n);
    for (const XNode& k : n.kids) CollectNodes(k, name, out);
}

// Text of an element including nested <Font>/<Text> children, in document order.
void NodeText(const XNode& n, std::string& out) {
    if (!n.text.empty()) { if (!out.empty() && out.back() != '\n') out += ' '; out += n.text; }
    for (const XNode& k : n.kids) {
        const bool it = k.name == "Font" && k.Attr("Italic") == "yes";
        const size_t at = out.size();
        NodeText(k, out);
        if (it && out.size() > at) { out.insert(at + (out[at] == ' ' ? 1 : 0), "<i>"); out += "</i>"; }
    }
}

// "HH:MM:SS:FF" (SMPTE, frames) or "HH:MM:SS:TTT" / "HH:MM:SS.mmm" (Interop, 1/250 s) -> frame number at `fps`.
int64_t TimeToFrame(const std::string& t, int fps, bool interop) {
    int h = 0, m = 0, sec = 0, x = 0;
    const size_t dot = t.find('.');
    if (dot != std::string::npos) {
        std::sscanf(t.c_str(), "%d:%d:%d", &h, &m, &sec);
        const double ms = std::atof(t.c_str() + dot) ;   // ".123"
        return ((int64_t)h * 3600 + m * 60 + sec) * fps + (int64_t)std::llround(ms * fps);
    }
    std::sscanf(t.c_str(), "%d:%d:%d:%d", &h, &m, &sec, &x);
    const int64_t base = ((int64_t)h * 3600 + m * 60 + sec) * fps;
    return base + (interop ? (int64_t)std::llround(x * (double)fps / 250.0) : x);
}

} // namespace

bool ParseDcpSubtitleXml(const std::string& xml, int fps, std::vector<SubtitleCue>& cues, SubtitleStyle& style, std::string& fontUri, std::string& err) {
    XNode root;
    if (!ParseXml(xml, root, err)) return false;
    const bool interop = root.name == "DCSubtitle";
    if (!interop && root.name != "SubtitleReel") { err = tr("no es un documento de subtítulos DCP", "not a DCP subtitle document"); return false; }
    int rate = fps;
    if (!interop) {   // the timecode rate of an SMPTE document
        const std::string tcr = root.Text("TimeCodeRate");
        if (!tcr.empty() && std::atoi(tcr.c_str()) > 0) rate = std::atoi(tcr.c_str());
    }
    style.language = root.Text("Language").empty() ? style.language : root.Text("Language");
    std::vector<const XNode*> fonts, subs;
    CollectNodes(root, "Font", fonts);
    CollectNodes(root, "Subtitle", subs);
    if (const XNode* lf = root.Find("LoadFont")) fontUri = lf->attrs.count("URI") ? lf->Attr("URI") : std::string();
    if (!fonts.empty()) {
        const XNode& f = *fonts.front();
        if (!f.Attr("Size").empty()) style.size = std::atoi(f.Attr("Size").c_str());
        if (f.Attr("Italic") == "yes") style.italic = true;
        const std::string col = f.Attr("Color");
        if (col.size() == 8) style.rgb = (uint32_t)std::strtoul(col.c_str() + 2, nullptr, 16) & 0xFFFFFF;
        const std::string eff = f.Attr("Effect");
        style.effect = eff == "border" ? 1 : (eff == "shadow" ? 2 : (eff.empty() ? style.effect : 0));
        const std::string ec = f.Attr("EffectColor");
        if (ec.size() == 8) style.effectRgb = (uint32_t)std::strtoul(ec.c_str() + 2, nullptr, 16) & 0xFFFFFF;
        if (!f.Attr("AspectAdjust").empty()) style.stretch = std::atof(f.Attr("AspectAdjust").c_str());
    }
    bool first = true;
    for (const XNode* sn : subs) {
        SubtitleCue c;
        c.startFrame = TimeToFrame(sn->Attr("TimeIn"), rate, interop);
        c.endFrame = TimeToFrame(sn->Attr("TimeOut"), rate, interop);
        if (rate != fps && rate > 0) { c.startFrame = c.startFrame * fps / rate; c.endFrame = c.endFrame * fps / rate; }
        std::vector<const XNode*> texts;
        CollectNodes(*sn, "Text", texts);
        bool written = false;   // the empty cue of RP 428-22 says nothing about the style
        for (const XNode* t : texts) { std::string line; NodeText(*t, line); written = written || !line.empty(); }
        if (first && written) {   // the block position and line distance of the first cue
            std::vector<double> v;
            for (const XNode* t : texts) {
                const std::string p = t->Attr("VPosition").empty() ? t->Attr("Vposition") : t->Attr("VPosition");
                if (!p.empty()) v.push_back(std::atof(p.c_str()));
            }
            const std::string va = texts[0]->Attr("VAlign").empty() ? texts[0]->Attr("Valign") : texts[0]->Attr("VAlign");
            const std::string ha = texts[0]->Attr("HAlign").empty() ? texts[0]->Attr("Halign") : texts[0]->Attr("HAlign");
            const std::string hp = texts[0]->Attr("HPosition").empty() ? texts[0]->Attr("Hposition") : texts[0]->Attr("HPosition");
            style.halign = ha == "left" ? 0 : (ha == "right" ? 2 : 1);
            style.valign = va == "top" ? 1 : (va == "center" ? 2 : 0);
            if (!hp.empty()) style.hPosition = std::atof(hp.c_str());
            if (!v.empty()) {
                const auto mm = std::minmax_element(v.begin(), v.end());
                style.vPosition = style.valign == 2 ? (*mm.first + *mm.second) / 2.0 : *mm.first;
                if (v.size() > 1 && style.size > 0) style.lineSpacing = std::clamp((*mm.second - *mm.first) / (v.size() - 1) / LineStep(style.size) * 100.0, 50.0, 300.0);
            }
            auto fade = [&](const char* a) {
                const std::string t = sn->Attr(a);
                return t.empty() ? 0.0 : (double)TimeToFrame(t, rate, interop) / rate;
            };
            style.fadeIn = fade("FadeUpTime");
            style.fadeOut = fade("FadeDownTime");
            first = false;
        }
        for (const XNode* t : texts) {
            std::string line;
            NodeText(*t, line);
            if (line.empty()) continue;
            if (!c.text.empty()) c.text += "\n";
            c.text += line;
        }
        if (!c.text.empty() && c.endFrame > c.startFrame) cues.push_back(c);
    }
    if (cues.empty() && subs.empty()) { err = tr("el documento no tiene subtítulos", "the document has no subtitle"); return false; }
    return true;
}

// Subtitles: SubRip / WebVTT / ASS input and SMPTE 428-7 or Interop subtitle XML output (timed text in the DCP).
#pragma once

#include "dcp_package.h"

#include <cstdint>
#include <string>
#include <vector>

struct SrtCue {
    double start = 0.0;   // seconds
    double end = 0.0;     // seconds
    std::string text;
};

// Cue text is plain text with newlines; the only markup kept is <i>...</i>.
struct TextRun { std::string text; bool italic = false; };
std::string CleanCueText(const std::string& s);                         // drops every other tag and {\...} block, decodes the VTT entities
std::vector<std::vector<TextRun>> CueLines(const std::string& s);       // lines of a cue split into italic and upright runs
std::string PlainText(const std::string& s);                            // without the <i> marks

// Vertical position (percent) of line i of n, measured from the reference edge of the style.
double SubtitleLinePos(const SubtitleStyle& st, int i, int n);

// An ASS script that draws the cues with the style, for burning into a source picture of width x height.
// `fontScale` enlarges the text when the picture does not fill the DCP container.
std::string AssScript(const std::vector<SrtCue>& cues, const SubtitleStyle& st, int width, int height, double offsetSec,
                      double fontScale, const std::string& fontName);
// Family name stored in a TrueType / OpenType file, or empty.
std::string FontFamilyOfFile(const std::wstring& path);

// Reads a SubRip file (UTF-8, a UTF-8 BOM is accepted).
bool ParseSrt(const std::wstring& path, std::vector<SrtCue>& out, std::string& err);

// Reads SubRip (.srt), WebVTT (.vtt) or Advanced SubStation (.ass/.ssa) by file extension.
// A language field may list several tags ("fr it", "fr, it") for one bilingual track, the primary one first.
std::vector<std::string> SplitLanguages(const std::string& tags);
std::string PrimaryLanguage(const std::string& tags);
bool ParseSubtitleFile(const std::wstring& path, std::vector<SrtCue>& out, std::string& err);
bool ParseAss(const std::wstring& path, std::vector<SrtCue>& out, std::string& err);

// Reads a DCP subtitle / closed caption document (SMPTE SubtitleReel or Interop DCSubtitle) back into cues and a style, so it can be
// written again in the other standard. Times become frames of `fps`. `fontUri` receives the Interop LoadFont URI, if any.
bool ParseDcpSubtitleXml(const std::string& xml, int fps, std::vector<SubtitleCue>& cues, SubtitleStyle& style, std::string& fontUri, std::string& err);

// Liberation Sans, included in the program (SIL OFL 1.1); a Windows font only if it cannot be written to disk, or empty.
// Used when no font was chosen, because an SMPTE subtitle with text needs an embedded font.
std::wstring DefaultSubtitleFont();

// SMPTE 428-7 (2010) SubtitleReel document for the cues of one reel. Cue frames are relative to the reel start.
// `fontUrn` (empty = none) is the id of the font resource embedded in the same MXF.
std::string SmpteSubtitleXml(const std::vector<SubtitleCue>& cues, int fps, const std::string& subtitleId,
                             const std::string& title, int reelNumber, int64_t reelFrames, const SubtitleStyle& style,
                             const std::string& fontUrn, const std::string& issueDate);
// Interop DCSubtitle document (a plain XML asset next to its font file `fontFile`, empty = none).
std::string InteropSubtitleXml(const std::vector<SubtitleCue>& cues, int fps, const std::string& subtitleId,
                               const std::string& title, int reelNumber, int64_t reelFrames, const SubtitleStyle& style,
                               const std::string& fontFile);

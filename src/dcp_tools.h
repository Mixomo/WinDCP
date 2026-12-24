// The OpenDCP-style tools, integrated: take a DCP apart (picture frames, sound WAV, subtitles), put one together from
// existing MXF files, build a DCP from JPEG 2000 codestreams + a WAV, and convert subtitle files to DCP subtitles.
// Everything is local; no network.
#pragma once

#include "dcp_package.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

using ToolLog = std::function<void(const std::string&)>;
using ToolProgress = std::function<void(double)>;   // 0..1

struct ToolContext {
    ToolLog log;
    ToolProgress progress;
    std::atomic<bool>* cancel = nullptr;
    bool Cancelled() const { return cancel && cancel->load(); }
    void Log(const std::string& s) const { if (log) log(s); }
    void Progress(double p) const { if (progress) progress(p); }
};

// What an MXF file is and holds (read without decoding the essence).
struct MxfSummary {
    std::string kind;            // "picture", "sound", "subtitles"
    std::string assetId;         // urn:uuid:...
    bool encrypted = false;
    std::string keyId;
    int64_t frames = 0;
    int rate = 0;
    int width = 0, height = 0;   // picture
    int channels = 0;            // sound
    bool stereo = false;         // picture: stereoscopic 3D
    bool smpte = true;
    std::string text;            // one-line description
};
bool DescribeMxf(const std::wstring& path, MxfSummary& out, std::string& err);

// Key for encrypted essence: 32 hex digits, or a "_KEYS.txt" file written by WinDCP (matched by the key id of the MXF).
struct KeySource {
    std::string hex;
    std::wstring keyFile;
};

// Picture MXF -> one .j2c codestream per frame (frame_000001.j2c ...).
bool ExtractPicture(const std::wstring& mxf, const std::wstring& outDir, const KeySource& key, const ToolContext& ctx, std::string& err);
// Sound MXF -> 24-bit PCM WAV (WAVE_FORMAT_EXTENSIBLE with the channel mask of 5.1 / 7.1).
bool ExtractSound(const std::wstring& mxf, const std::wstring& outWav, const KeySource& key, const ToolContext& ctx, std::string& err);
// Subtitle MXF -> the XML and its fonts / images.
bool ExtractSubtitles(const std::wstring& mxf, const std::wstring& outDir, const KeySource& key, const ToolContext& ctx, std::string& err);

struct AssembleReel { std::wstring picture, sound, subtitle; };   // sound / subtitle may be empty
struct AssembleOptions {
    DcpSettings settings;                // folder, title, standard, kind, issuer ... (frame rate, canvas and channels come from the MXF)
    std::vector<AssembleReel> reels;
};
// Copies the MXF files into a new DCP folder and writes CPL, PKL, ASSETMAP and VOLINDEX (the OpenDCP "xml" step).
bool AssembleDcp(AssembleOptions o, const ToolContext& ctx, std::string& err);

struct EssenceOptions {
    DcpSettings settings;                // folder, title, standard ... ; frameRate must be set
    std::wstring j2kFolder;              // .j2c / .j2k / .jp2 files, one codestream per frame, sorted by name
    std::wstring wav;                    // optional 24/16/32-bit PCM WAV, 48 kHz
};
// J2K codestreams + WAV -> picture and sound MXF -> DCP (the OpenDCP "j2k -> mxf -> xml" chain).
bool DcpFromEssence(EssenceOptions o, const ToolContext& ctx, std::string& err);

struct SubtitleToolOptions {
    std::wstring input;                  // .srt .vtt .ass .ssa
    std::wstring outFolder;
    int frameRate = 24;
    bool interop = false;
    SubtitleStyle style;
    double offsetSec = 0.0;
    std::string title = "Subtitles";
};
// Subtitle file -> SMPTE (XML + MXF with the font) or Interop (DCSubtitle XML + font file).
bool ConvertSubtitles(const SubtitleToolOptions& o, const ToolContext& ctx, std::string& err);

// ---- Existing DCPs as a source ----
struct DcpReelInfo {
    std::wstring picture, sound, subtitle, caption;   // full paths of the MXF / XML files ("" when the reel has none)
    int64_t pictureEntry = 0, soundEntry = 0, duration = 0;
    bool interop = false;                    // standard of the package this reel comes from
};
struct DcpInfo {
    std::wstring folder;
    std::wstring cplFile;
    bool interop = false;
    std::string title;
    std::vector<DcpReelInfo> reels;
};
// Reads the `cplIndex`-th composition playlist of a DCP folder (0 = the first one) and resolves its assets through the ASSETMAP.
// `ovFolder`: the original of a version file; folders next to `folder` are searched too.
bool ReadDcp(const std::wstring& folder, int cplIndex, DcpInfo& out, std::string& err, const std::wstring& ovFolder = std::wstring());
// Adds to `paths` (asset id without urn:uuid:, lower case) the files of the OV that are not there yet.
void AddOvAssets(const std::wstring& folder, const std::wstring& ovFolder, std::map<std::string, std::wstring>& paths);
// Number of CPL files in the folder.
int CountCpls(const std::wstring& folder);

// True when the folder holds an ASSETMAP.
bool IsDcpFolder(const std::wstring& path);

struct DcpClipInfo {
    int frameRate = 24, width = 0, height = 0, channels = 0;   // channels 0 = no sound
    int soundRate = 48000;
    bool stereo = false, encrypted = false, seven = false, hi = false, vi = false, subtitles = false, captions = false;
    int64_t frames = 0;
    std::string title;
};
// A DCP used as programme content: its JPEG 2000 codestreams and PCM sound are read as they are (nothing is re-encoded).
// The first composition playlist is used. A version file (VF) needs its assets in the same folder.
class DcpClip {
public:
    DcpClip();
    ~DcpClip();
    bool Open(const std::wstring& folder, const KeySource& key, std::string& err, const std::wstring& ovFolder = std::wstring());   // headers only
    const DcpClipInfo& Info() const { return m_info; }
    bool CheckKeys(std::string& err);                                                // every encrypted file has its key
    // Frame `frame` of the composition; `eye` 0 left (or the only picture), 1 right.
    bool ReadPicture(int64_t frame, int eye, std::vector<uint8_t>& codestream, std::string& err);
    // One frame of sound as interleaved 32-bit samples (24 significant bits, left aligned), channel positions kept.
    bool ReadSound(int64_t frame, int outChannels, std::vector<int32_t>& out, std::string& err);
    // Subtitles (or closed captions) with their times in frames of the composition.
    bool TimedText(bool captions, std::vector<SubtitleCue>& cues, std::string& err);

private:
    struct Impl;
    bool OpenReel(size_t reel, std::string& err);
    std::unique_ptr<Impl> m;
    DcpClipInfo m_info;
};

struct RewrapOptions {
    std::wstring inFolder;
    int cplIndex = 0;
    DcpSettings settings;                    // folder, title, standard, kind, encryption ... (frame rate, canvas, sound come from the source)
    KeySource key;                           // for an encrypted source
    std::vector<std::wstring> moreFolders;   // more DCPs whose reels follow the first one (combine); same frame rate, picture size and sound layout
};
// DCP -> DCP: the JPEG 2000 codestreams and PCM sound are read from the source and written again without re-encoding, so the picture is
// not touched. Use it to change Interop <-> SMPTE, add encryption or a signature, rename or re-reel a package.
bool RewrapDcp(RewrapOptions o, const ToolContext& ctx, std::string& err);

// Several DCPs into ONE package that keeps every composition as it is (what DCP-o-matic calls "combine"): one ASSETMAP
// and one packing list for all the CPLs. Files are copied untouched, so signatures and KDMs stay valid. All the sources
// must use the same standard; assets they share (an original and its version file) are written once.
bool BundleDcps(const std::vector<std::wstring>& folders, const std::wstring& outFolder, const std::string& title, const ToolContext& ctx, std::string& err);

// Picture bit rate of every frame of the first composition in Mbit/s, taken from the MXF index tables (no essence is read).
// For 3D each value holds both eyes.
bool PictureBitrates(const std::wstring& folder, std::vector<float>& mbit, std::string& err);

// The pre-DCI format: an Interop DCP with 1920x1080 MPEG-2 picture (80 Mbit/s at most) made from a finished DCP, with its
// sound. 24, 25 or 30 fps; no subtitles; the source may be encrypted (its _KEYS.txt next to it) but the result is not.
bool MakeMpeg2Dcp(const std::wstring& dcpFolder, const std::wstring& outFolder, const std::string& title, const ToolContext& ctx, std::string& err);

// A raw MPEG-2 video elementary stream (.m2v) into an Interop picture MXF, without re-encoding.
bool WrapMpeg2Mxf(const std::wstring& m2v, const std::wstring& mxf, int fps, const ToolContext& ctx, std::string& err);

// Copies a DCP folder to another place (a drive, a server share) and checks every file against the hashes of its PKL.
bool CopyDcpVerified(const std::wstring& dcpFolder, const std::wstring& destRoot, const ToolContext& ctx, std::string& err);

// DCP -> MP4 (H.264 + AAC) for review: picture is decoded like the player does (GPU when available), subtitles are not drawn.
// An encrypted DCP needs its _KEYS.txt next to the folder. `width` is the output width (the height keeps the aspect, both even).
// audioCodec: 0 = AAC stereo, 1 = Dolby Digital (AC-3, keeps 5.1 when the DCP has it)
// Copies a DCP and changes its CPL metadata (empty = keep), with a new CPL and PKL id, new hash and sizes. The MXF files are
// copied untouched. Signed and encrypted DCPs are refused: their signature and KDMs are tied to the CPL.
struct DcpEdit { std::string title, annotation, issuer, creator, kind; };
bool EditDcpMetadata(const std::wstring& folder, const std::wstring& outFolder, const DcpEdit& e, const ToolContext& ctx, std::string& err);

bool ExportDcpToMp4(const std::wstring& dcpFolder, const std::wstring& outFile, int width, const ToolContext& ctx, std::string& err, int audioCodec = 0);

// Exports from a DCP; the extension of `outFile` chooses what: .mp4 (review copy), .mov (ProRes), .wav (every channel,
// 24-bit 48 kHz), .png / .tif / .dpx (one file per frame: name_000000.ext, 16-bit RGB as shown on screen).
struct ExportOptions {
    int width = 1280;               // video only; stills keep the DCP size
    int audioCodec = 0;             // .mp4: 0 AAC, 1 AC-3
    int64_t from = 0, to = 0;       // frames [from, to); to = 0: to the end
    bool burnTimecode = false;      // video and stills
    std::wstring keys, ov;          // KDM or _KEYS.txt; folder of the original of a version file
};
bool ExportDcp(const std::wstring& dcpFolder, const std::wstring& outFile, const ExportOptions& o, const ToolContext& ctx, std::string& err);

struct VersionOptions {
    std::wstring ovFolder;                   // the original package, which must travel with the version file
    int cplIndex = 0;
    DcpSettings settings;                    // folder, title, kind ... (standard follows the original)
    std::vector<std::wstring> sound;         // optional replacement sound MXF per reel (copied into the new package)
    std::vector<std::wstring> subtitles;     // optional subtitle MXF / XML per reel (copied into the new package)
    std::vector<SubtitleCue> cues;           // or timed text on the programme timeline: written as new subtitle files per reel
};
// Version file (supplemental package): a new CPL that references the original picture (and sound) and adds new sound or subtitles.
// The new folder holds only the new assets, the CPL, the PKL and the ASSETMAP.
bool MakeVersionFile(VersionOptions o, const ToolContext& ctx, std::string& err);

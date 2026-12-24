// One source file -> one DCP, run on a worker thread with progress and cancellation.
#pragma once

#include "audio_tools.h"
#include "dcp_package.h"
#include "gpu_convert.h"
#include "preview.h"

#include <atomic>
#include <chrono>
#include "verify.h"
#include <cstdint>
#include <mutex>
#include <map>
#include <string>
#include <vector>
#include <utility>
#include <thread>

// Colour, crop, sound level and filter of one clip. When `use` is on they replace the settings of the whole programme for this clip.
struct ClipLook {
    bool use = false;
    int crop[4] = {0, 0, 0, 0};       // left, right, top, bottom, source pixels
    float brightness = 0.0f, contrast = 1.0f, saturation = 1.0f, gamma = 1.0f;
    double gainDb = 0.0;
    std::string filter;               // FFmpeg filter chain; empty = the programme's
};

// Black around a clip and its own fades (seconds). On a DCP used as content only the black and faded pictures are re-encoded.
struct ClipTiming {
    double blackBefore = 0.0, blackAfter = 0.0, fadeIn = 0.0, fadeOut = 0.0;
    bool noPicture = false;   // only the sound and subtitles of the clip are used: its picture is black
    double fps = 0.0;         // the clip is taken to run at this rate, whatever the file says (0 = from the file)
    bool Any() const { return fps > 0 || noPicture || blackBefore > 0 || blackAfter > 0 || fadeIn > 0 || fadeOut > 0; }
};

// One more piece of the programme: clips play one after the other (a playlist). Picture and sound are conformed to
// the DCP; each clip has its own trim, audio track and subtitles.
struct ClipSettings {
    std::string path;             // UTF-8
    double startSec = 0.0;
    double endSec = 0.0;          // 0 = to the end of the clip
    int audioStream = -1;         // FFmpeg audio stream (-1 = best)
    std::string subtitlePath;     // external subtitle file for this clip
    ClipLook look;                // its own colour, crop, level and filter
    int repeat = 1;               // plays this many times in a row
    std::string captionPath;      // closed captions (a timed text file) of this clip
    int captionStream = -1;       // or an embedded text track
    int subtitleStream = -1;      // or an embedded text track (-1 = none)
    double subOffsetSec = 0.0;
    ClipTiming timing;
};

enum { kSegSound = 0, kSegStem, kSegSub, kSegSubExtra, kSegCc, kSegCcExtra };
struct TrackSeg {
    int kind = kSegSound;
    int channel = 0;              // stems: the DCP channel
    int stream = -1;              // sound of a video: FFmpeg stream
    double at = 0.0, in = 0.0, len = 0.0;   // place on the programme (timeline seconds), start inside the file, length
    double gainDb = 0.0;          // sound of a video: added to the programme gain
    std::string path;             // the video, extra sound file or subtitle file
};

struct JobSettings {
    std::string input;            // source file (UTF-8)
    std::wstring outputRoot;      // folder that receives the DCP folder
    std::string title;            // content title
    int frameRate = 24;           // 24, 25, 30, 48, 50 or 60
    bool is4k = false;            // 4K instead of 2K
    int container = 0;            // 0 = Flat 1.85, 1 = Scope 2.39, 2 = Full 1.90
    double startSec = 0.0;        // trim: first source second to use
    double endSec = 0.0;          // trim: end second (0 = to the end of the source)
    double reelSeconds = 0.0;     // split into reels of this many seconds (0 = one reel)
    std::string subtitlePath;     // optional subtitle file (.srt, .vtt, .ass, .ssa), UTF-8 path
    int subtitleStream = -1;      // or an embedded text subtitle track of the input (FFmpeg stream index), -1 = none
    ClipLook look;                // own settings for the input clip
    int repeat = 1;               // the input clip plays this many times in a row
    std::string captionPath;      // closed captions of the input (SRT, VTT, ASS): a separate track that the projector shows on a personal device
    int captionStream = -1;       // or an embedded text track
    std::string captionLanguage = "en";
    ClipTiming timing;            // of the input clip
    std::vector<ClipSettings> extraClips;   // clips played after the input (the first clip uses the fields above)
    std::vector<double> reelCuts; // extra reel boundaries, in seconds of the DCP timeline (overrides reelSeconds)
    bool reelAtClips = false;     // every clip of the playlist starts a new reel
    bool reelAtChapters = false;  // chapters of the first clip start a new reel

    // ---- Package ----
    int standard = 0;             // 0 = SMPTE, 1 = Interop
    int contentKind = 0;          // index into ContentKinds()
    std::string issuer = "WinDCP";
    std::string creator = "WinDCP";
    std::string annotation;       // CPL AnnotationText (empty = title)
    std::string contentVersion;   // empty = title
    DcpMetadata meta;             // complete metadata (languages, territory, version, ratings ...)
    std::string ratingAgency;     // e.g. http://www.mpaa.org/2003-ratings
    std::string ratingLabel;      // e.g. PG-13
    std::string nameTemplate;     // DCP folder name; tokens in ExpandName(); empty = default
    bool dcncName = false;        // Digital Cinema Naming Convention name instead of the template
    std::vector<std::pair<std::string, double>> markers;   // markers (FFEC, FFMC, LFEC, ...) at seconds of the DCP
    std::map<std::string, std::string> markerNotes;        // annotation text of a marker, by its label
    bool verifyAfter = true;      // run the DCP verifier when the package is written
    bool coverSheet = true;       // write <folder>_SHEET.txt next to the DCP
    bool cpuDecode = false;       // force the software video decoder instead of NVDEC (GPU)
    int gpuWorkers = 0;           // pictures encoded at once on the GPU; 0 = from the free graphics memory and the processor
    bool cpuJ2k = false;          // force the CPU JPEG 2000 encoder (OpenJPEG) instead of the GPU one (nvJPEG2000)
    bool visualWeighting = false; // visual frequency weighting; only the CPU encoder can, so it implies cpuJ2k
    bool encrypt = false;         // AES-128 encryption of picture, sound and subtitles (SMPTE only)
    bool filesByTitle = false;    // CPL, PKL and MXF file names carry the title
    bool noMca = false;           // no MCA channel labels in the sound (old servers)
    std::string coverTemplate;    // text file for the cover sheet (UTF-8 path; empty = the built-in one)
    int clearTracks = 0;          // with encrypt: tracks left unencrypted (1 picture, 2 sound, 4 timed text)
    bool sign = false;            // signed CPL and PKL (encryption implies it)

    // ---- Subtitles ----
    SubtitleStyle subStyle;
    double subOffsetSec = 0.0;    // shifts every cue (sync correction)

    // ---- Sound ----
    AudioOptions audio;

    // ---- Picture ----
    int rangeMode = 0;            // 0 automatic, 1 limited (16-235), 2 full (0-255)
    int colourMode = 0;           // 0 automatic, 1 BT.709, 2 BT.601
    int crop[4] = {0, 0, 0, 0};   // left, right, top, bottom, source pixels
    bool autoCrop = false;        // detect black bars from the first seconds
    int sourceW = 0, sourceH = 0; // size of the input picture, for the aspect in the ISDCF name (0 = not known)
    bool matchSpeed = false;      // show every source frame once at the DCP rate (23.976 -> 24, 25 -> 24 ...)
    PictureOptions pic;           // scaling, source gamma / gamut, grade (the LUT itself is loaded from lutPath)
    std::string lutPath;          // optional 3D LUT (.cube)
    std::string videoFilter;      // FFmpeg filter graph, e.g. "yadif=0,hqdn3d"
    int stereo = 0;               // 3D: 0 off, 1 side by side (left | right), 2 top / bottom (left over right), 3 two files (input = left eye, rightEyePath), 4 alternate frames (L, R, L, R)
    bool swapEyes = false;
    std::string signVideo;        // UTF-8: sign language video for channel 15 (ISDCF Doc 13), timed from the start of the DCP
    std::string signLanguage = "ssp";   // RFC 5646 sign language tag (ssp Spanish, ase American, aed Argentine, bzs Brazilian...)
    int eyeOnly = 0;              // with a 3D source: 0 write 3D, 1 a 2D DCP of the left eye, 2 of the right eye
    bool Out3d() const { return stereo != 0 && eyeOnly == 0; }
    double fadeInSec = 0.0;       // fade up from black at the start of the DCP (picture and sound)
    double fadeOutSec = 0.0;      // fade down to black at its end
    double maxMbps = 250.0;       // largest JPEG 2000 bit rate (the DCI limit is 250 Mbit/s)
    std::string dcpKey;           // for encrypted DCPs used as content: a _KEYS.txt file or a KDM addressed to WinDCP (or 32 hex digits)
    std::string dcpOv;            // folder of the original, when a DCP used as content is a version file
    std::string burnedLanguage;   // the source picture already carries subtitles in this language (for the DCNC name)
    bool burnSubtitles = false;   // draw the subtitles (file or track) into the picture instead of writing a subtitle asset
    std::string rightEyePath;     // 3D from two files: the right eye (the input is the left eye; stereo = 3)
    struct Stem { std::string path; int channel = 0; double gainDb = 0.0; };
    // Further subtitle languages of the programme: each one becomes a version file (VF) that reuses the picture and sound
    // of the main DCP, because a composition carries a single subtitle track.
    struct ExtraSubtitle { std::string path; std::string language = "es"; double offsetSec = 0.0; };
    std::vector<ExtraSubtitle> extraSubtitles;
    std::vector<ExtraSubtitle> extraCaptions;   // further closed caption tracks of the input clip, inside the same composition
    std::vector<Stem> stems;      // extra audio files, each one mixed into one DCP channel (0 L, 1 R, 2 C, 3 LFE, 4 Ls/Lss, 5 Rs/Rss, 6 Lrs, 7 Rrs)
    // Independent tracks (the timeline with sound and subtitles unlinked from the picture): pieces placed on the programme,
    // each with its own trim. `seeded` names the tracks that are made of pieces; any other follows the picture as usual.
    bool freeTracks = false;
    std::vector<TrackSeg> segments;
    std::vector<std::pair<int, std::string>> seeded;
    bool Seeded(int kind, const std::string& path) const {
        for (const auto& k : seeded) if (k.first == kind && k.second == path) return freeTracks;
        return false;
    }
    bool resume = true;           // carry on from the reels already written by an interrupted run with the same settings (needs reels)
};

// DCP folder / title text from a template. Tokens: %t title, %k content kind, %K DCNC kind code, %r 2K|4K,
// %c FLAT|SCOPE|FULL, %a F|S|C, %f frame rate, %s SMPTE|INTEROP, %d date (YYYYMMDD), %l language.
std::string ExpandName(const std::string& tmpl, const JobSettings& s);
// DCNC pattern: Title_FTR-1_F_EN-XX_51_2K_YYYYMMDD_WIN_SMPTE_OV
extern const char* const kDcncTemplate;
// The full ISDCF digital cinema name built from the metadata: Title_FTR-1_F_EN-XX_US-13_51_2K_STU_20260101_FAC_SMPTE_OV.
std::string IsdcfName(const JobSettings& s);

// The progress an interrupted run of these same settings left in the output folder. The folder is found by what its
// journal says, not by its name, which carries the date it was started.
struct ResumableRun {
    std::wstring folder;
    int64_t frames = 0, total = 0;   // frames already written, of the whole programme
};
bool FindResumableRun(const JobSettings& s, ResumableRun& out);   // false when resume is off, or for encrypted packages

enum class JobState { Idle, Running, Done, Failed, Cancelled };

class ConversionJob {
public:
    ConversionJob() = default;
    ~ConversionJob();
    ConversionJob(const ConversionJob&) = delete;
    ConversionJob& operator=(const ConversionJob&) = delete;

    bool Start(const JobSettings& s);   // false if a job is already running
    // Stops the job. Unless `discard`, what has been converted stays on disk and the same conversion carries on from there
    // next time; with `discard` the files of this conversion are deleted.
    void Cancel(bool discard = false) { m_discard = discard; m_verify.cancel = true; m_cancel = true; }
    bool CanKeepProgress() const { return m_canKeep.load(); }   // false for encrypted packages
    void SetPaused(bool on);                                    // takes effect while frames are being converted
    bool Paused() const { return m_pause.load(); }
    // How far the verification of the written DCP has got (0 to 1), and what it found in the main package.
    double VerifyFraction() const {
        const uint64_t total = m_verify.total, done = m_verify.done;
        return total ? (done < total ? (double)done / (double)total : 1.0) : 0.0;
    }
    const VerifyControl& Verification() const { return m_verify; }
    void VerifyReportNow(std::vector<std::string>& lines, VerifyResult& result, bool& finished);
    double PausedSeconds();                                     // total of this job, the current pause included
    int64_t FramesResumed() const { return m_resumed.load(); }  // taken from an earlier run
    void Join();

    JobState State() const { return (JobState)m_state.load(); }
    int64_t FramesDone() const { return m_done.load(); }
    int64_t FramesTotal() const { return m_total.load(); }
    // Pipeline stage: 0 preparing, 1 frames (GPU + JPEG 2000 + MXF), 2 DCP packaging, 3 verification, 4 complete.
    static constexpr int kStages = 5;
    int Stage() const { return m_stage.load(); }
    static const char* StageLabel(int i);
    std::string Message();              // last status / error text
    std::wstring OutputFolder();        // folder that holds the DCP once it has been started
    // The latest frame of the DCP container as the encoder sees it (small RGBA). True when it is newer than `seq`.
    bool TakeLivePreview(PreviewImage& out, int64_t& frame, int& seq);

private:
    void Run(JobSettings s);
    void SetMessage(const std::string& m);
    void SetOutputFolder(const std::wstring& f);

    std::thread m_thread;
    std::atomic<bool> m_cancel{false}, m_discard{false}, m_pause{false}, m_canKeep{true};
    std::atomic<int64_t> m_resumed{0};
    VerifyControl m_verify;
    std::chrono::steady_clock::time_point m_pauseStart;
    double m_pausedSeconds = 0.0;
    std::atomic<int> m_state{(int)JobState::Idle};
    std::atomic<int64_t> m_done{0};
    std::atomic<int64_t> m_total{0};
    std::atomic<int> m_stage{0};
    std::mutex m_mutex;
    std::string m_message;
    std::vector<std::string> m_report;   // of the main package, under m_mutex
    VerifyResult m_reportResult;
    bool m_reportDone = false;
    std::wstring m_outputFolder;
    std::mutex m_prevMutex;
    PreviewImage m_prev;
    int64_t m_prevFrame = 0;
    int m_prevSeq = 0;
    void PublishPreview(const PreviewImage& p, int64_t frame);
};

// Stored picture size of a DCI container (Flat 1.85, Scope 2.39, Full 1.90) for 2K or 4K.
void ContainerCanvas(bool is4k, int container, int& w, int& h);

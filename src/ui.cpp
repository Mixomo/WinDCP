#include "ui.h"

#include "conversion_job.h"
#include "fluent.h"
#include "audio_tools.h"
#include "audio_level.h"
#include "monitor_sound.h"
#include "sub_raster.h"
#include "speakers.h"
#include "sounds.h"
#include "crypto_dcp.h"
#include "dcp_player.h"
#include "fullscreen.h"
#include "dcp_tools.h"
#include "media_source.h"
#include "gpu_j2k.h"
#include "preview.h"
#include "project.h"
#include "verify.h"
#include "dcp_info.h"
#include "sign_language.h"
#include "settings.h"
#include "scope.h"
#include "live_preview.h"
#include "color_lut.h"
#include <filesystem>
#include <future>
#include "i18n.h"
#include "tips.h"
#include "util.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>

#include <algorithm>
#include <map>
#include <set>
#include <deque>
#include <atomic>
#include <sstream>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

namespace ui {
namespace {

std::string g_startDcp;
std::string g_launchIn, g_launchOut;   // --gui-convert
std::string g_pvIn, g_pvSub;           // --gui-preview
std::vector<std::string> g_drop;       // files dropped on the window, taken at the next frame
bool g_startPlay = false, g_startMute = false;

constexpr const char* kVersion = "1.0.0";
float g_auditScroll = -1, g_auditScrollMax = 0, g_auditViewH = 0;   // layout check
// The first six are the usual ones; then high frame rate and archive rates that divide 48000 Hz exactly.
constexpr int kFpsCount = 11;
constexpr int kFps[kFpsCount] = {24, 25, 30, 48, 50, 60, 96, 100, 120, 16, 20};

enum class Page { Convert, Queue, Tools, Log, Settings, Tips, About };

constexpr int kActionQuit = 4;   // pendingAction: close the program

struct State {
    Page page = Page::Convert;
    char input[1024] = "";
    char output[1024] = "";
    char title[256] = "";
    char subtitle[1024] = "";  // optional SubRip (.srt) file
    int resolution = 0;      // 0 = 2K, 1 = 4K
    int container = 0;       // 0 Flat, 1 Scope, 2 Full
    float trimIn = 0.0f;     // trim start, seconds
    float trimOut = 0.0f;    // trim end, seconds (0 = end of source)
    int fpsIndex = 0;
    int langIndex = 0;
    ConversionJob job;
    std::chrono::steady_clock::time_point started;
    size_t logCursor = 0;
    std::vector<std::string> log;
    bool outputInitialised = false;
    std::string lastError;

    // Package / metadata
    int standard = 0;                 // 0 SMPTE, 1 Interop
    int kind = 0;
    bool dcnc = false;
    char nameTpl[256] = "";
    char issuer[128] = "WinDCP";
    char creator[128] = "WinDCP";
    char annotation[256] = "";
    char version[128] = "";
    char ratingAgency[256] = "";
    char ratingLabel[32] = "";
    bool verifyAfter = true;
    bool coverSheet = true;
    bool encrypt = false;
    bool sign = false;
    bool gpuJ2k = true;      // JPEG 2000 on the GPU (nvJPEG2000) when available
    bool visualWeighting = false;
    bool playerGpu = true;
    char kdmDcp[1024] = "";
    char kdmCert[1024] = "";
    char kdmTz[16] = "+00:00";
    char kdmDkdm[1024] = "";
    int kdmTzSel = 0;
    char kdmFrom[32] = "";
    char kdmTo[32] = "";
    bool kdmPicMark = true;
    bool kdmAudMark = true;
    std::string kdmResult;
    bool kdmOk = false;
    float reelSec = 0.0f;
    int reelMode = 0;                 // 0 one reel, 1 every N seconds, 2 at cut points
    char reelCuts[256] = "";          // seconds, comma separated
    bool reelAtClips = false, reelAtChapters = false;
    struct MarkerUi { int kind = 0; float sec = 0.0f; char note[96] = ""; bool fromDcp = false; };
    std::string markersFrom;      // the input DCP whose markers were taken (or a project's own, which are not to be touched)
    std::vector<MarkerUi> markers;
    // Tools: DCP to DCP and version files
    char tRwIn[512] = "", tRwOut[512] = "", tRwTitle[128] = "My DCP";
    int tRwStd = 2, tRwCpl = 0;             // standard: 0 SMPTE, 1 Interop, 2 same as the source
    bool tRwEncrypt = false, tRwSign = false;
    char tVfOv[512] = "", tVfSound[512] = "", tVfSub[512] = "", tVfTitle[128] = "My version";
    // Show playlist (SPL) of the player
    std::vector<std::string> spl;
    int splCur = -1;
    bool splPlaying = false;
    // Waveform of the chosen audio track
    std::vector<float> wavePeaks;
    std::string waveFor;
    double waveDur = 0.0;
    std::atomic<bool> waveBusy{false};
    std::atomic<int> wavePct{0};
    std::thread waveThread;
    std::mutex waveMutex;
    // Copy / export
    char tCopySrc[512] = "", tCopyDst[512] = "", tExpSrc[512] = "", tExpOut[512] = "";
    int tExpWidth = 1280;
    int tExpAudio = 0;               // 0 AAC stereo, 1 Dolby Digital (AC-3)
    // Fades, bit rate, burned subtitles, stems, right eye
    float fadeIn = 0.0f, fadeOut = 0.0f, maxMbps = 250.0f;
    bool burn = false;
    char rightEye[512] = "";
    struct StemUi { char path[512] = ""; int ch = 0; float gain = 0.0f; };
    std::vector<StemUi> stems;
    // Combine DCPs and KDM recipients
    std::vector<std::string> combine;
    char tCombOut[512] = "", tCombTitle[128] = "Combined";
    struct RecUi { std::string name, cert; bool on = true; char tz[16] = "+00:00"; char place[64] = ""; char cinema[64] = ""; std::string trusted; };   // trusted: certificate paths, separated by ;
    std::vector<RecUi> recipients;
    bool recipientsLoaded = false;
    // Scaling, colour and filters
    int scaleMode = 0;
    float zoom = 100.0f, offX = 0.0f, offY = 0.0f, ratio = 0.0f;
    int inGamma = 2, gamut = 0;
    float primaries[8] = {0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f};
    int clearTracks = 0;
    bool filesByTitle = false;
    bool noMca = false;
    char coverTemplate[512] = "";
    float bright = 0.0f, contrast = 1.0f, satur = 1.0f, gammaAdj = 1.0f;
    char lut[512] = "";
    bool fDeint = false, fDenoise = false, fSharpen = false, fHflip = false, fVflip = false;
    char fCustom[256] = "";
    int upmix = 0;   // 0 none, 1 matrix, 2 mid-side, 3 bands, 4 delayed surround, 5 LtRt logic, 6 FreeSurround
    ClipTiming mainTiming;
    float faderWant = 7.0f, faderGood = 7.0f;
    bool resume = true;
    bool abortAsk = false, abortWasPaused = false;   // the "abort the conversion" window
    int stereo = 0;
    int eyeOnly = 0;
    char signVideo[1024] = "";
    char signLang[32] = "ssp";
    bool swapEyes = false;
    // Global monitor (right side of every page): 0 programme (the source with the settings), 1 DCP player
    int monMode = 0;
    float monRatio = 0.42f;
    LivePreview live;
    int monClip = 0;
    std::string monPath, monSig, monPicKey;
    uint64_t monPicSerial = 1;
    double monPos = 0.0, monFrom = 0.0;
    bool monPlaying = false;
    std::chrono::steady_clock::time_point monClock;
    void* monTex = nullptr;
    int monTexW = 0, monTexH = 0, monImgW = 0, monImgH = 0;
    bool monSubs = true, monGuides = false;
    char monGoto[32] = "";
    std::string monLutPath;
    std::vector<float> monLut;
    int monLutSize = 0;
    std::vector<SrtCue> monSrt;
    std::shared_ptr<const std::vector<BitmapCue>> monBitmaps;   // picture subtitles of what the monitor shows
    std::string monCueKey;
    std::future<std::pair<std::vector<SrtCue>, std::shared_ptr<const std::vector<BitmapCue>>>> monCueJob;
    std::string followed;            // last DCP folder a tool sent to the monitor
    // Live monitor of a running conversion
    void* liveTex = nullptr;
    int liveW = 0, liveH = 0, liveSeq = 0;
    int64_t liveFrame = 0;
    // Source
    int convTab = 0;
    // project and presets
    bool listsLoaded = false;
    std::vector<std::wstring> recent, userPresets;
    std::wstring projectPath, pendingPath;
    std::string savedText, presetName;
    char presetNew[64] = "";
    int pendingAction = 0, profile = 0;
    bool quitApproved = false;
    bool quitBusyAsk = false;      // closing while something runs
    bool quitAfterAbort = false;   // leave as soon as the aborted conversion has stopped
    struct SubExtraUi { char path[512] = ""; char lang[64] = "es"; float offset = 0.0f; };
    std::vector<SubExtraUi> subExtra, ccExtra;   // more subtitle languages (VF) / closed caption tracks
    MediaInfo info;
    std::string infoFor, infoErr;
    struct ClipUi { std::string path; float start = 0.0f, end = 0.0f; MediaInfo info; std::string err; int audioTrack = 0; int subTrack = 0; int repeat = 1; ClipLook look; char lookFilter[256] = ""; ClipTiming timing;
                    bool joined = false;                  // a piece cut off the main file: sound track, subtitles and captions follow the main ones
                    std::string subFile, capFile; float subOffset = 0.0f; int capStream = -1;
                    bool seeded = false; };               // its sound already is an independent piece   // its own, when a project brought them
    int repeat = 1;
    ClipLook mainLook;
    char mainFilter[256] = "";
    std::vector<ClipUi> clips;        // clips played after the input
    int subMode = 0;                  // 0 none, 1 file, 2 track of the video
    int ccMode = 0, ccTrack = 0;      // closed captions: same modes
    // Metadata
    char mFull[256] = "", mTitleLang[16] = "en", mAudioLang[16] = "", mTerritory[16] = "";
    int mVersion = 1, mStatus = 0, mLumUnit = 0;
    char mChain[64] = "", mDistributor[64] = "", mFacility[64] = "", mStudio[64] = "";
    float mLum = 0.0f;
    bool mRedBand = false, m2dOf3d = false, mOcap = false;
    struct RatingUi { char agency[256] = ""; char label[32] = ""; };
    std::vector<RatingUi> mRatings;
    struct AltUi { char v[128] = ""; };
    std::vector<AltUi> mAlt;
    char cc[1024] = "";
    char ccLang[16] = "en";
    int subTrack = 0;                 // index into info.subtitles
    int idxTrack = -1;                // track of a DVD .idx with several languages; -1 = by the subtitle language
    std::string idxTrackOf;           // the file that track belongs to
    // Picture
    int crop[4] = {0, 0, 0, 0};
    bool autoCrop = false;
    int rangeMode = 0;
    int colourMode = 0;
    bool matchSpeed = false;
    // Sound
    float gain = 0.0f;
    float delay = 0.0f;
    int audioPreset = 0;
    int soundRate96 = 0;          // DCP sound at 96 kHz instead of 48
    int soundLayout = 0;              // 0 = 5.1, 1 = 7.1
    int audioMap[8] = {0, 1, 2, 3, 4, 5, -1, -1};
    int audioPick[8] = {0, 1, 2, 3, 4, 5, 6, 7};   // sources with more than 8 channels: which one feeds each bus channel
    float chanDb[16] = {};        // mixer faders
    float masterDb = 0.0f;
    unsigned chanMute = 0;        // M: silent in the DCP, a bit per DCP channel
    unsigned chanSolo = 0;        // S: only these are heard in the monitor; the DCP is not touched
    AudioOptions matrix;   // only useMatrix and matrix are used
    int audioTrack = 0;               // 0 = automatic, k = info.audio[k - 1]
    float target = -27.0f;
    // Subtitles
    char subFont[1024] = "";
    char subLang[64] = "en";
    char subLangMore[64] = "";         // further languages inside the same subtitle track (bilingual)
    float subOffset = 0.0f;
    bool freeTracks = false;                                 // timeline: sound and subtitles unlinked from the picture
    std::vector<TrackSeg> segs;
    std::vector<std::pair<int, std::string>> seeded;         // which tracks are made of pieces
    int subSize = 42;
    float subColor[3] = {1.0f, 1.0f, 1.0f};
    float subPos = 8.0f;
    int subValign = 0;
    int subHalign = 1;
    bool subItalic = false;
    int subEffect = 1;
    float subEffectColor[3] = {0.0f, 0.0f, 0.0f};
    float subHPos = 0.0f, subSpacing = 100.0f, subStretch = 100.0f, subFadeIn = 0.0f, subFadeOut = 0.0f;
    char dcpKey[1024] = "";            // keys of encrypted DCPs used as content
    char burnedLang[16] = "";          // language of subtitles that are already part of the video
    // Player
    DcpPlayer player;
    char playerDir[1024] = "";
    char playerKeys[1024] = "", playerOv[1024] = "";   // KDM / key file and original of a version file
    char dcpOv[1024] = "";
    std::string playerErr;
    void* playerTex = nullptr;
    int playerTexW = 0, playerTexH = 0;
    int playerQuality = 0;
    float playerVolume = 0.8f;
    bool playerSubs = true;
    int playerCc = 0;   // closed caption track shown over the picture (0 = none)
    bool playerGuides = false;
    char playerGoto[32] = "";
    int playerScope = 0;                 // 0 none, 1 waveform, 2 parade, 3 vectorscope
    void* scopeTex = nullptr;
    int scopeTexW = 0, scopeTexH = 0;
    std::vector<uint8_t> lastRgba;       // last picture shown (scope, full screen)
    int lastW = 0, lastH = 0;
    int audioDevSel = 0;
    std::vector<std::string> audioDevs;
    int64_t playerShown = -1;
    int64_t playerRequested = -1;
    float meter[16] = {};
    // Queue
    struct QItem { JobSettings js; std::string label; int state = 0; };   // 0 waiting, 1 running, 2 done, 3 failed, 4 cancelled
    std::vector<QItem> queue;
    bool queueRun = false;
    bool queueActive = false;
    int queueCur = -1;
    // Background tools
    std::thread toolThread;
    std::atomic<bool> toolBusy{false};
    std::mutex toolMutex;
    std::string analysisText;
    std::vector<float> levelPeak, levelRms;
    std::atomic<bool> toolCancel{false};
    std::atomic<int> toolPct{0};
    int toolKind = 0;             // what the background tool is doing: 1 measuring sound, 2 previewing the levelling
    // Loudness levelling
    int level = 0;                // 0 off, 1 gentle, 2 medium, 3 strong
    int levelPerChannel = 0;
    float levelCeiling = -3.0f;
    std::string levelText;
    bool ownFullTitle = false;    // the full content title is written apart from the title
    // A DCP and a video file are never mounted at the same time
    std::string mounted;          // folder of the DCP that is the input
    bool dcpReadOnly = false;     // it was opened from the monitor: the timeline cannot be edited
    std::string askDcp, askVideo; // waiting for the user's yes: the DCP or the video that would replace the other
    bool askReadOnly = false;
    MonitorSound monAudio;
    std::string monAudioSig;       // what the playing sound was started with
    double monAudioAt = 0.0;       // programme seconds it started from
    std::chrono::steady_clock::time_point monAudioClock;
    float monVolume = 0.8f;
    std::vector<std::string> toolLines;
    std::string toolName, toolResult;
    bool toolDone = false, toolOk = false;
    // Tools page
    int toolsTab = 0;
    char tJ2k[512] = "", tWav[512] = "", tOut[512] = "", tTitle[128] = "My DCP";
    int tFps = 0, tStd = 0, tKind = 0;
    char tMxf[512] = "", tExOut[512] = "", tKeyHex[64] = "", tKeyFile[512] = "";
    std::string tMxfInfo, tMxfInfoFor;
    struct AsmReel { char pic[512] = "", snd[512] = "", sub[512] = ""; };
    std::vector<AsmReel> tReels;
    char tSubIn[512] = "", tSubOut[512] = "", tSubTitle[128] = "Subtitles";
    int tSubFps = 0, tSubStd = 0;
    std::string tCertInfo;
    char tVerify[512] = "", tHashFile[512] = "";
    std::string tHashResult;
};

State S;

// What a CPL content kind is called on screen; the CPL itself keeps the identifier.
const char* KindLabel(const char* id) {
    static const struct { const char* id; const char* es; const char* en; } labels[] = {
        {"feature", "Largometraje", "Feature"}, {"short", "Cortometraje", "Short"}, {"trailer", "Tráiler", "Trailer"}, {"test", "Prueba", "Test"},
        {"transitional", "Transición", "Transitional"}, {"rating", "Calificación por edades", "Rating"}, {"teaser", "Avance", "Teaser"},
        {"policy", "Normas de sala", "Policy"}, {"psa", "Anuncio de servicio público", "Public service announcement"},
        {"advertisement", "Publicidad", "Advertisement"}, {"clip", "Clip", "Clip"}, {"promo", "Promoción", "Promo"},
        {"stereocard", "Cartela 3D", "Stereo card"}, {"episode", "Episodio", "Episode"}, {"highlights", "Resumen", "Highlights"}, {"event", "Evento", "Event"}};
    for (const auto& l : labels)
        if (std::strcmp(l.id, id) == 0) return tr(l.es, l.en);
    return id;
}

// The name of a tool job on screen; S.toolName keeps the identifier.
std::string ToolLabel(const std::string& id) {
    static const struct { const char* id; const char* es; const char* en; } labels[] = {
        {"picture", "Extraer imagen", "Extract picture"}, {"sound", "Extraer sonido", "Extract sound"}, {"subtitles", "Extraer subtítulos", "Extract subtitles"},
        {"Assemble", "Ensamblar DCP", "Assemble DCP"}, {"Subtitles", "Subtítulos a DCP", "Subtitles to DCP"}, {"Copy", "Copiar DCP", "Copy DCP"},
        {"Export", "Exportar", "Export"}, {"Edit DCP", "Editar DCP", "Edit DCP"}, {"Rewrap", "Reempaquetar", "Rewrap"},
        {"Version", "Archivo de versión (VF)", "Version file (VF)"}, {"Combine", "Combinar DCP", "Combine DCPs"}};
    for (const auto& l : labels)
        if (id == l.id) return tr(l.es, l.en);
    return id;
}

// The tools end with "cancelled" when the user stops them.
std::string ToolError(const std::string& e) { return e == "cancelled" ? std::string(tr("cancelado", "cancelled")) : e; }

// Common-item dialogs (Win32). Paths are kept as UTF-8 in the form fields.
bool BrowseInputFile(std::string& path) {
    wchar_t file[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = trw(L"Vídeo y audio\0*.mp4;*.mov;*.mxf;*.mkv;*.avi;*.m4v;*.mpg;*.mpeg;*.vob;*.ts;*.m2ts;*.wav;*.mp3;*.flac;*.aac;*.m4a;*.webm\0Todos los archivos\0*.*\0", L"Video and audio\0*.mp4;*.mov;*.mxf;*.mkv;*.avi;*.m4v;*.mpg;*.mpeg;*.vob;*.ts;*.m2ts;*.wav;*.mp3;*.flac;*.aac;*.m4a;*.webm\0All files\0*.*\0");
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)std::size(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    path = WideToUtf8(file);
    return true;
}

bool BrowseWith(std::string& path, const wchar_t* filter) {
    wchar_t file[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)std::size(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    path = WideToUtf8(file);
    return true;
}

bool BrowseSubtitle(std::string& path) {
    return BrowseWith(path, trw(L"Subtítulos (SRT, VTT, ASS, SSA, DCP XML/MXF, SUP, IDX/SUB)\0*.srt;*.vtt;*.ass;*.ssa;*.xml;*.mxf;*.sup;*.idx;*.sub\0Todos los archivos\0*.*\0\0", L"Subtitles (SRT, VTT, ASS, SSA, DCP XML/MXF, SUP, IDX/SUB)\0*.srt;*.vtt;*.ass;*.ssa;*.xml;*.mxf;*.sup;*.idx;*.sub\0All files\0*.*\0\0"));
}

bool BrowseCertificate(std::string& path) {
    return BrowseWith(path, trw(L"Certificados (PEM, CER, CRT)\0*.pem;*.cer;*.crt;*.der\0Todos los archivos\0*.*\0\0", L"Certificates (PEM, CER, CRT)\0*.pem;*.cer;*.crt;*.der\0All files\0*.*\0\0"));
}

bool BrowseFont(std::string& path) {
    return BrowseWith(path, trw(L"Fuentes (TTF, OTF)\0*.ttf;*.otf\0Todos los archivos\0*.*\0\0", L"Fonts (TTF, OTF)\0*.ttf;*.otf\0All files\0*.*\0\0"));
}

bool BrowseProject(std::wstring& path, bool save) {
    wchar_t file[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = trw(L"Proyecto WinDCP (*.wdcp)\0*.wdcp\0Todos los archivos\0*.*\0\0", L"WinDCP project (*.wdcp)\0*.wdcp\0All files\0*.*\0\0");
    ofn.lpstrDefExt = L"wdcp";
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)std::size(file);
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return false;
    path = file;
    return true;
}

bool BrowseFolder(std::string& path) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
        DWORD opts = 0;
        d->GetOptions(&opts);
        d->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        d->SetTitle(trw(L"Elegir carpeta", L"Choose a folder"));
        IShellItem* item = nullptr;
        if (!path.empty() && SUCCEEDED(SHCreateItemFromParsingName(Utf8ToWide(path).c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            d->SetFolder(item);
            item->Release();
            item = nullptr;
        }
        if (SUCCEEDED(d->Show(GetActiveWindow())) && SUCCEEDED(d->GetResult(&item))) {
            PWSTR chosen = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &chosen))) {
                path = WideToUtf8(chosen);
                CoTaskMemFree(chosen);
                ok = true;
            }
            item->Release();
        }
        d->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}

std::string DefaultOutputFolder() {
    PWSTR docs = nullptr;
    std::string base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) {
        base = WideToUtf8(docs);
        CoTaskMemFree(docs);
    }
    return base.empty() ? std::string("C:\\DCP") : base + "\\WinDCP";
}

void CopyTo(char* dst, size_t n, const std::string& src) {
    std::snprintf(dst, n, "%s", src.c_str());
}

void PullLog() {
    std::vector<std::string> fresh = TakeLogLines(S.logCursor, S.logCursor);
    for (auto& l : fresh) S.log.push_back(std::move(l));
    if (S.log.size() > 3000) S.log.erase(S.log.begin(), S.log.begin() + (std::ptrdiff_t)(S.log.size() - 3000));
}

const int kAudioPresets[2][5][8] = {
    {   // 5.1: the decoded bus is L R C LFE Ls Rs
        {0, 1, 2, 3, 4, 5, -1, -1},        // as decoded
        {0, 1, -1, -1, -1, -1, -1, -1},    // front left/right only
        {-1, -1, 2, -1, -1, -1, -1, -1},   // centre only
        {1, 0, 2, 3, 4, 5, -1, -1},        // swap left/right
        {0, 1, -1, -1, 0, 1, -1, -1},      // stereo copied to the surrounds
    },
    {   // 7.1: the decoded bus is L R C LFE Lrs Rrs Lss Rss; the DCP order is L R C LFE Lss Rss Lrs Rrs
        {0, 1, 2, 3, 6, 7, 4, 5},
        {0, 1, -1, -1, -1, -1, -1, -1},
        {-1, -1, 2, -1, -1, -1, -1, -1},
        {1, 0, 2, 3, 6, 7, 4, 5},
        {0, 1, -1, -1, 0, 1, 0, 1},
    },
};

// Reads the tracks of the input file (fast: no decoding) so the track menus can list them.
void RefreshInfo() {
    S.infoFor = S.input;
    S.info = MediaInfo();
    S.infoErr.clear();
    S.audioTrack = 0;
    S.subTrack = 0;
    if (!S.input[0]) return;
    std::string e;
    if (!ProbeMedia(S.input, S.info, e)) S.infoErr = e;
    if (S.subMode == 2 && S.info.subtitles.empty()) S.subMode = 0;
}

void ProbeClip(State::ClipUi& c) {
    c.info = MediaInfo();
    c.err.clear();
    std::string e;
    if (!ProbeMedia(c.path, c.info, e)) c.err = e;
}

std::string ChannelText(int ch) {
    return ch == 1 ? "mono" : ch == 2 ? tr("estéreo", "stereo") : ch == 6 ? "surround 5.1" : ch == 8 ? "surround 7.1" : std::to_string(ch) + " ch";
}
// The count with its layout and the order of the channels as they are decoded.
std::string ChannelDetail(int ch) {
    const std::string n = std::to_string(ch) + (ch == 1 ? tr(" canal", " channel") : tr(" canales", " channels"));
    const char* order = ch == 2 ? "L R" : ch == 6 ? "L R C LFE Ls Rs" : ch == 8 ? "L R C LFE Lrs Rrs Lss Rss" : "";
    return ChannelText(ch) + " (" + n + (*order ? std::string(": ") + order : std::string()) + ")";
}

std::string TrackLabel(const StreamInfo& a, bool audio) {
    std::string t = "#" + std::to_string(a.index) + "  " + a.codec;
    if (audio) t += "  " + ChannelText(a.channels);
    if (!a.language.empty()) t += "  [" + a.language + "]";
    if (!a.title.empty()) t += "  " + a.title;
    if (a.bitmap) t += tr("  (imagen)", "  (picture)");
    return t;
}

std::string DurationText(double sec) {
    char b[32];
    const int t = (int)std::llround(sec);
    std::snprintf(b, sizeof(b), "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    return b;
}

std::string VideoFilterChain();
void SameLineIfFits(float w, float gap = -1.0f);
namespace tl { void SyncTracks(); void Remember(); void ForgetHistory(); }

JobSettings BuildJob() {
    JobSettings js;
    js.input = S.input;
    const std::string outDir = S.output[0] ? std::string(S.output) : DefaultOutputFolder();
    js.outputRoot = Utf8ToWide(outDir);
    js.title = S.title[0] ? S.title : "DCP";
    js.frameRate = kFps[S.fpsIndex];
    js.is4k = S.resolution == 1;
    js.container = S.container;
    js.startSec = S.trimIn;
    js.endSec = S.trimOut;
    js.reelSeconds = S.reelMode == 1 ? S.reelSec : 0.0;
    if (S.reelMode == 2) {
        const char* p = S.reelCuts;
        while (*p) {
            char* end = nullptr;
            const double v = std::strtod(p, &end);
            if (end == p) { ++p; continue; }
            if (v > 0) js.reelCuts.push_back(v);
            p = end;
        }
    }
    js.reelAtClips = S.reelAtClips;
    js.reelAtChapters = S.reelAtChapters;
    js.subtitlePath = S.subMode == 1 ? S.subtitle : "";
    if (S.subMode == 2 && S.subTrack >= 0 && S.subTrack < (int)S.info.subtitles.size()) js.subtitleStream = S.info.subtitles[(size_t)S.subTrack].index;
    if (S.subMode == 1 && S.idxTrack >= 0 && IsBitmapSubtitleFile(js.subtitlePath)) js.subtitleStream = S.idxTrack;
    {
        DcpMetadata& m = js.meta;
        m.fullTitle = S.mFull; m.titleLanguage = S.mTitleLang[0] ? S.mTitleLang : "en"; m.audioLanguage = S.mAudioLang; m.releaseTerritory = S.mTerritory;
        m.versionNumber = S.mVersion; m.versionStatus = S.mStatus; m.chain = S.mChain; m.distributor = S.mDistributor; m.facility = S.mFacility; m.studio = S.mStudio;
        m.luminance = S.mLum; m.luminanceUnit = S.mLumUnit; m.redBand = S.mRedBand; m.twoDOfThreeD = S.m2dOf3d; m.openCaptions = S.mOcap;
        for (const State::RatingUi& r : S.mRatings) if (r.agency[0] && r.label[0]) m.ratings.push_back({r.agency, r.label});
        for (const State::AltUi& a : S.mAlt) if (a.v[0]) m.altVersions.push_back(a.v);
    }
    js.captionPath = S.ccMode == 1 ? S.cc : "";
    if (S.ccMode == 2 && S.ccTrack >= 0 && S.ccTrack < (int)S.info.subtitles.size()) js.captionStream = S.info.subtitles[(size_t)S.ccTrack].index;
    js.captionLanguage = S.ccLang[0] ? S.ccLang : "en";
    js.sourceW = S.info.width;
    js.sourceH = S.info.height;
    js.standard = S.standard;
    js.contentKind = S.kind;
    js.issuer = S.issuer;
    js.creator = S.creator;
    js.annotation = S.annotation;
    js.contentVersion = S.version;
    js.ratingAgency = S.ratingAgency;
    js.ratingLabel = S.ratingLabel;
    js.nameTemplate = S.nameTpl;
    js.dcncName = S.dcnc;
    js.verifyAfter = S.verifyAfter;
    js.coverSheet = S.coverSheet;
    js.cpuJ2k = !S.gpuJ2k;
    js.visualWeighting = S.visualWeighting;
    js.encrypt = S.encrypt;
    js.clearTracks = S.clearTracks;
    js.filesByTitle = S.filesByTitle;
    js.noMca = S.noMca;
    js.coverTemplate = S.coverTemplate;
    js.sign = S.sign;
    js.subStyle.size = S.subSize;
    js.subStyle.rgb = ((uint32_t)std::lround(S.subColor[0] * 255) << 16) | ((uint32_t)std::lround(S.subColor[1] * 255) << 8) |
                      (uint32_t)std::lround(S.subColor[2] * 255);
    js.subStyle.italic = S.subItalic;
    js.subStyle.effect = S.subEffect;
    js.subStyle.valign = S.subValign;
    js.subStyle.halign = S.subHalign;
    js.subStyle.vPosition = S.subPos;
    js.subStyle.language = S.subLang[0] ? S.subLang : "en";
    if (S.subLangMore[0]) js.subStyle.language += std::string(" ") + S.subLangMore;
    js.subStyle.fontPath = Utf8ToWide(S.subFont);
    js.subStyle.effectRgb = ((uint32_t)std::lround(S.subEffectColor[0] * 255) << 16) | ((uint32_t)std::lround(S.subEffectColor[1] * 255) << 8) |
                            (uint32_t)std::lround(S.subEffectColor[2] * 255);
    js.subStyle.hPosition = S.subHPos;
    js.subStyle.lineSpacing = S.subSpacing;
    js.subStyle.stretch = S.subStretch / 100.0;
    js.subStyle.fadeIn = S.subFadeIn;
    js.subStyle.fadeOut = S.subFadeOut;
    js.burnedLanguage = S.burnedLang;
    js.dcpKey = S.dcpKey[0] ? S.dcpKey : (std::string(S.playerDir) == S.input ? S.playerKeys : "");   // a key given to the monitor serves too
    js.dcpOv = S.dcpOv;
    js.subOffsetSec = S.subOffset;
    tl::SyncTracks();
    js.freeTracks = S.freeTracks;
    js.segments = S.segs;
    js.seeded = S.seeded;
    js.audio.gainDb = S.gain;
    for (int i = 0; i < 16; ++i) js.audio.chanDb[i] = S.chanDb[i];
    js.audio.masterDb = S.masterDb;
    js.audio.muteMask = S.chanMute;
    js.audio.delayMs = S.delay;
    js.audio.level = S.level;
    js.audio.levelPerChannel = S.levelPerChannel != 0;
    js.audio.levelTarget = S.target;
    js.audio.levelCeiling = S.levelCeiling;
    js.audio.outChannels = S.soundLayout == 1 ? 8 : 6;
    js.audio.rate = S.soundRate96 ? 96000 : 48000;
    for (int i = 0; i < 8; ++i) js.audio.map[i] = S.audioMap[i];
    for (int i = 0; i < 8; ++i) js.audio.pick[i] = S.audioPick[i];
    js.audio.useMatrix = S.matrix.useMatrix;
    std::memcpy(js.audio.matrix, S.matrix.matrix, sizeof(js.audio.matrix));
    if (S.audioTrack > 0 && S.audioTrack <= (int)S.info.audio.size()) js.audio.stream = S.info.audio[(size_t)S.audioTrack - 1].index;
    for (const State::ClipUi& c : S.clips) {
        ClipSettings cs;
        cs.path = c.path;
        cs.startSec = c.start;
        cs.endSec = c.end;
        cs.repeat = c.repeat;
        cs.look = c.look;
        cs.look.filter = c.lookFilter;
        if (c.audioTrack > 0 && c.audioTrack <= (int)c.info.audio.size()) cs.audioStream = c.info.audio[(size_t)c.audioTrack - 1].index;
        if (c.subTrack > 0 && c.subTrack <= (int)c.info.subtitles.size()) cs.subtitleStream = c.info.subtitles[(size_t)c.subTrack - 1].index;
        cs.timing = c.timing;
        cs.subtitlePath = c.subFile;
        cs.captionPath = c.capFile;
        cs.captionStream = c.capStream;
        cs.subOffsetSec = c.subOffset;
        if (c.joined && c.path == js.input) {
            cs.audioStream = js.audio.stream;
            cs.subtitlePath = js.subtitlePath;
            cs.subtitleStream = js.subtitleStream;
            cs.captionPath = js.captionPath;
            cs.captionStream = js.captionStream;
            cs.subOffsetSec = js.subOffsetSec;
        }
        js.extraClips.push_back(cs);
    }
    {
        static const char* kMarkerNames[] = {"FFTC", "LFTC", "FFOI", "LFOI", "FFEC", "LFEC", "FFMC", "LFMC", "FFOC", "LFOC"};
        for (const State::MarkerUi& m : S.markers) {
            const char* name = kMarkerNames[std::clamp(m.kind, 0, 9)];
            js.markers.push_back({name, (double)m.sec});
            if (m.note[0]) js.markerNotes[name] = m.note;
        }
    }
    js.rangeMode = S.rangeMode;
    js.colourMode = S.colourMode;
    for (int i = 0; i < 4; ++i) js.crop[i] = S.crop[i];
    js.autoCrop = S.autoCrop;
    js.matchSpeed = S.matchSpeed;
    js.pic.scaleMode = S.scaleMode;
    js.pic.zoomPct = S.zoom;
    js.pic.offsetXPct = S.offX;
    js.pic.offsetYPct = S.offY;
    js.pic.ratio = S.ratio;
    js.pic.inGamma = S.inGamma;
    js.pic.gamut = S.gamut;
    std::memcpy(js.pic.primaries, S.primaries, sizeof(S.primaries));
    js.pic.brightness = S.bright;
    js.pic.contrast = S.contrast;
    js.pic.saturation = S.satur;
    js.pic.gamma = S.gammaAdj;
    js.lutPath = S.lut;
    js.videoFilter = VideoFilterChain();
    js.audio.upmix = S.upmix;
    js.timing = S.mainTiming;
    js.repeat = S.repeat;
    js.look = S.mainLook;
    js.look.filter = S.mainFilter;
    js.fadeInSec = S.fadeIn; js.fadeOutSec = S.fadeOut; js.maxMbps = S.maxMbps;
    js.burnSubtitles = S.burn;
    js.rightEyePath = S.stereo == 3 ? S.rightEye : "";
    for (const State::StemUi& st : S.stems) if (st.path[0]) { JobSettings::Stem x; x.path = st.path; x.channel = st.ch; x.gainDb = st.gain; js.stems.push_back(x); }
    js.resume = S.resume;
    for (const State::SubExtraUi& x : S.ccExtra) if (x.path[0]) js.extraCaptions.push_back({x.path, x.lang[0] ? x.lang : "es", (double)x.offset});
    for (const State::SubExtraUi& x : S.subExtra) if (x.path[0]) js.extraSubtitles.push_back({x.path, x.lang[0] ? x.lang : "es", (double)x.offset});
    js.stereo = S.stereo;
    js.eyeOnly = S.stereo ? S.eyeOnly : 0;
    js.signVideo = S.signVideo;
    js.signLanguage = S.signLang;
    js.swapEyes = S.swapEyes;
    if (js.is4k && js.frameRate >= 48) {
        js.frameRate = 24;
        LogLine(tr("4K: la cadencia cambió a 24 fps", "4K: frame rate changed to 24 fps"));
    }
    return js;
}

void ApplyJob(const JobSettings& js) {
    CopyTo(S.input, sizeof(S.input), js.input);
    S.mounted.clear();   // a project brings its own content
    S.dcpReadOnly = false;
    S.askDcp.clear(); S.askVideo.clear();
    CopyTo(S.output, sizeof(S.output), WideToUtf8(js.outputRoot));
    CopyTo(S.title, sizeof(S.title), js.title);
    for (int i = 0; i < kFpsCount; ++i) if (kFps[i] == js.frameRate) S.fpsIndex = i;
    S.resolution = js.is4k ? 1 : 0;
    S.container = js.container;
    S.trimIn = (float)js.startSec;
    S.trimOut = (float)js.endSec;
    S.reelSec = (float)js.reelSeconds;
    S.reelMode = !js.reelCuts.empty() ? 2 : (js.reelSeconds > 0 ? 1 : 0);
    {
        std::string t;
        for (double c : js.reelCuts) { char b[32]; std::snprintf(b, sizeof(b), "%s%g", t.empty() ? "" : ", ", c); t += b; }
        CopyTo(S.reelCuts, sizeof(S.reelCuts), t);
    }
    S.reelAtClips = js.reelAtClips;
    S.reelAtChapters = js.reelAtChapters;
    S.markers.clear();
    for (const auto& m : js.markers) {
        static const char* names[] = {"FFTC", "LFTC", "FFOI", "LFOI", "FFEC", "LFEC", "FFMC", "LFMC", "FFOC", "LFOC"};
        State::MarkerUi mu;
        for (int k = 0; k < 10; ++k) if (m.first == names[k]) mu.kind = k;
        mu.sec = (float)m.second;
        { const auto note = js.markerNotes.find(m.first); if (note != js.markerNotes.end()) CopyTo(mu.note, sizeof(mu.note), note->second); }
        S.markers.push_back(mu);
    }
    S.markersFrom = js.input;   // a project brings its own markers
    CopyTo(S.subtitle, sizeof(S.subtitle), js.subtitlePath);
    S.subMode = js.subtitleStream >= 0 ? 2 : (js.subtitlePath.empty() ? 0 : 1);
    S.ccMode = js.captionStream >= 0 ? 2 : (js.captionPath.empty() ? 0 : 1);
    {
        const DcpMetadata& m = js.meta;
        S.ownFullTitle = !m.fullTitle.empty();
        CopyTo(S.mFull, sizeof(S.mFull), m.fullTitle); CopyTo(S.mTitleLang, sizeof(S.mTitleLang), m.titleLanguage); CopyTo(S.mAudioLang, sizeof(S.mAudioLang), m.audioLanguage);
        CopyTo(S.mTerritory, sizeof(S.mTerritory), m.releaseTerritory); S.mVersion = m.versionNumber; S.mStatus = m.versionStatus;
        CopyTo(S.mChain, sizeof(S.mChain), m.chain); CopyTo(S.mDistributor, sizeof(S.mDistributor), m.distributor);
        CopyTo(S.mFacility, sizeof(S.mFacility), m.facility); CopyTo(S.mStudio, sizeof(S.mStudio), m.studio);
        S.mLum = (float)m.luminance; S.mLumUnit = m.luminanceUnit; S.mRedBand = m.redBand; S.m2dOf3d = m.twoDOfThreeD; S.mOcap = m.openCaptions;
        S.mRatings.clear();
        for (const auto& r : m.ratings) { State::RatingUi ru; CopyTo(ru.agency, sizeof(ru.agency), r.first); CopyTo(ru.label, sizeof(ru.label), r.second); S.mRatings.push_back(ru); }
        S.mAlt.clear();
        for (const std::string& v : m.altVersions) { State::AltUi au; CopyTo(au.v, sizeof(au.v), v); S.mAlt.push_back(au); }
    }
    CopyTo(S.cc, sizeof(S.cc), js.captionPath);
    CopyTo(S.ccLang, sizeof(S.ccLang), js.captionLanguage);
    S.standard = js.standard;
    S.kind = js.contentKind;
    CopyTo(S.issuer, sizeof(S.issuer), js.issuer);
    CopyTo(S.creator, sizeof(S.creator), js.creator);
    CopyTo(S.annotation, sizeof(S.annotation), js.annotation);
    CopyTo(S.version, sizeof(S.version), js.contentVersion);
    CopyTo(S.ratingAgency, sizeof(S.ratingAgency), js.ratingAgency);
    CopyTo(S.ratingLabel, sizeof(S.ratingLabel), js.ratingLabel);
    if (!js.ratingAgency.empty() && !js.ratingLabel.empty()) { State::RatingUi ru; CopyTo(ru.agency, sizeof(ru.agency), js.ratingAgency); CopyTo(ru.label, sizeof(ru.label), js.ratingLabel); S.mRatings.insert(S.mRatings.begin(), ru); }
    S.ratingAgency[0] = 0; S.ratingLabel[0] = 0;
    CopyTo(S.nameTpl, sizeof(S.nameTpl), js.nameTemplate);
    S.dcnc = js.dcncName;
    S.verifyAfter = js.verifyAfter;
    S.coverSheet = js.coverSheet;
    S.encrypt = js.encrypt;
    S.clearTracks = js.clearTracks;
    S.filesByTitle = js.filesByTitle;
    S.noMca = js.noMca;
    CopyTo(S.coverTemplate, sizeof(S.coverTemplate), js.coverTemplate);
    S.sign = js.sign;
    S.gpuJ2k = !js.cpuJ2k;
    S.visualWeighting = js.visualWeighting;
    S.subSize = js.subStyle.size;
    S.subColor[0] = ((js.subStyle.rgb >> 16) & 255) / 255.0f;
    S.subColor[1] = ((js.subStyle.rgb >> 8) & 255) / 255.0f;
    S.subColor[2] = (js.subStyle.rgb & 255) / 255.0f;
    S.subItalic = js.subStyle.italic;
    S.subEffect = js.subStyle.effect;
    S.subValign = js.subStyle.valign;
    S.subHalign = js.subStyle.halign;
    S.subPos = (float)js.subStyle.vPosition;
    {
        const std::vector<std::string> langs = SplitLanguages(js.subStyle.language);
        std::string more;
        for (size_t i = 1; i < langs.size(); ++i) more += (more.empty() ? "" : " ") + langs[i];
        CopyTo(S.subLang, sizeof(S.subLang), langs.empty() ? std::string() : langs[0]);
        CopyTo(S.subLangMore, sizeof(S.subLangMore), more);
    }
    CopyTo(S.subFont, sizeof(S.subFont), WideToUtf8(js.subStyle.fontPath));
    S.subEffectColor[0] = ((js.subStyle.effectRgb >> 16) & 255) / 255.0f;
    S.subEffectColor[1] = ((js.subStyle.effectRgb >> 8) & 255) / 255.0f;
    S.subEffectColor[2] = (js.subStyle.effectRgb & 255) / 255.0f;
    S.subHPos = (float)js.subStyle.hPosition;
    S.subSpacing = (float)js.subStyle.lineSpacing;
    S.subStretch = (float)(js.subStyle.stretch * 100.0);
    S.subFadeIn = (float)js.subStyle.fadeIn;
    S.subFadeOut = (float)js.subStyle.fadeOut;
    CopyTo(S.burnedLang, sizeof(S.burnedLang), js.burnedLanguage);
    CopyTo(S.dcpKey, sizeof(S.dcpKey), js.dcpKey);
    CopyTo(S.dcpOv, sizeof(S.dcpOv), js.dcpOv);
    S.subOffset = (float)js.subOffsetSec;
    S.freeTracks = js.freeTracks;
    S.segs = js.segments;
    S.seeded = js.seeded;
    S.gain = (float)js.audio.gainDb;
    for (int i = 0; i < 16; ++i) S.chanDb[i] = (float)js.audio.chanDb[i];
    S.masterDb = (float)js.audio.masterDb;
    S.chanMute = js.audio.muteMask;
    S.chanSolo = 0;
    S.delay = (float)js.audio.delayMs;
    S.level = std::clamp(js.audio.level, 0, 3);
    S.levelPerChannel = js.audio.levelPerChannel ? 1 : 0;
    S.levelCeiling = (float)js.audio.levelCeiling;
    if (js.audio.level) S.target = (float)js.audio.levelTarget;
    S.soundLayout = js.audio.outChannels >= 8 ? 1 : 0;
    S.soundRate96 = js.audio.rate == 96000 ? 1 : 0;
    S.audioPreset = 5;   // custom
    for (int p = 0; p < 5; ++p) {
        bool same = true;
        for (int i = 0; i < 8; ++i) same &= kAudioPresets[S.soundLayout][p][i] == js.audio.map[i];
        if (same) S.audioPreset = p;
    }
    for (int i = 0; i < 8; ++i) S.audioMap[i] = js.audio.map[i];
    for (int i = 0; i < 8; ++i) S.audioPick[i] = js.audio.pick[i];
    S.matrix = js.audio;
    RefreshInfo();
    S.audioTrack = 0;
    for (size_t k = 0; k < S.info.audio.size(); ++k) if (S.info.audio[k].index == js.audio.stream) S.audioTrack = (int)k + 1;
    S.subTrack = 0;
    for (size_t k = 0; k < S.info.subtitles.size(); ++k) if (S.info.subtitles[k].index == js.subtitleStream) S.subTrack = (int)k;
    S.idxTrack = !js.subtitlePath.empty() ? js.subtitleStream : -1;
    S.idxTrackOf = js.subtitlePath;
    S.ccTrack = 0;
    for (size_t k = 0; k < S.info.subtitles.size(); ++k) if (S.info.subtitles[k].index == js.captionStream) S.ccTrack = (int)k;
    S.clips.clear();
    for (const ClipSettings& c : js.extraClips) {
        State::ClipUi cu;
        cu.path = c.path;
        cu.start = (float)c.startSec;
        cu.end = (float)c.endSec;
        cu.repeat = c.repeat;
        cu.timing = c.timing;
        cu.look = c.look;
        cu.joined = c.path == js.input && c.subtitlePath == js.subtitlePath && c.subtitleStream == js.subtitleStream && c.captionPath == js.captionPath &&
                    c.captionStream == js.captionStream && std::fabs(c.subOffsetSec - js.subOffsetSec) < 0.001;
        cu.subFile = c.subtitlePath;
        cu.capFile = c.captionPath;
        cu.capStream = c.captionStream;
        cu.subOffset = (float)c.subOffsetSec;
        cu.seeded = js.freeTracks;
        CopyTo(cu.lookFilter, sizeof(cu.lookFilter), c.look.filter);
        ProbeClip(cu);
        for (size_t k = 0; k < cu.info.audio.size(); ++k) if (cu.info.audio[k].index == c.audioStream) cu.audioTrack = (int)k + 1;
        for (size_t k = 0; k < cu.info.subtitles.size(); ++k) if (cu.info.subtitles[k].index == c.subtitleStream) cu.subTrack = (int)k + 1;
        S.clips.push_back(cu);
    }
    S.rangeMode = js.rangeMode;
    S.colourMode = js.colourMode;
    for (int i = 0; i < 4; ++i) S.crop[i] = js.crop[i];
    S.autoCrop = js.autoCrop;
    S.matchSpeed = js.matchSpeed;
    S.scaleMode = js.pic.scaleMode;
    S.zoom = js.pic.zoomPct; S.offX = js.pic.offsetXPct; S.offY = js.pic.offsetYPct; S.ratio = js.pic.ratio;
    S.inGamma = js.pic.inGamma; S.gamut = js.pic.gamut;
    std::memcpy(S.primaries, js.pic.primaries, sizeof(S.primaries));
    S.bright = js.pic.brightness; S.contrast = js.pic.contrast; S.satur = js.pic.saturation; S.gammaAdj = js.pic.gamma;
    CopyTo(S.lut, sizeof(S.lut), js.lutPath);
    S.fDeint = S.fDenoise = S.fSharpen = S.fHflip = S.fVflip = false;
    CopyTo(S.fCustom, sizeof(S.fCustom), js.videoFilter);
    S.upmix = js.audio.upmix;
    S.mainTiming = js.timing;
    S.resume = js.resume;
    S.repeat = js.repeat;
    S.mainLook = js.look;
    CopyTo(S.mainFilter, sizeof(S.mainFilter), js.look.filter);
    S.fadeIn = (float)js.fadeInSec; S.fadeOut = (float)js.fadeOutSec; S.maxMbps = (float)js.maxMbps; S.burn = js.burnSubtitles;
    CopyTo(S.rightEye, sizeof(S.rightEye), js.rightEyePath);
    S.stems.clear();
    for (const JobSettings::Stem& x : js.stems) { State::StemUi st; CopyTo(st.path, sizeof(st.path), x.path); st.ch = x.channel; st.gain = (float)x.gainDb; S.stems.push_back(st); }
    S.stereo = js.stereo;
    S.eyeOnly = js.eyeOnly;
    CopyTo(S.signVideo, sizeof(S.signVideo), js.signVideo);
    CopyTo(S.signLang, sizeof(S.signLang), js.signLanguage);
    S.swapEyes = js.swapEyes;
    S.ccExtra.clear();
    for (const JobSettings::ExtraSubtitle& x : js.extraCaptions) {
        State::SubExtraUi u;
        CopyTo(u.path, sizeof(u.path), x.path);
        CopyTo(u.lang, sizeof(u.lang), x.language);
        u.offset = (float)x.offsetSec;
        S.ccExtra.push_back(u);
    }
    S.subExtra.clear();
    for (const JobSettings::ExtraSubtitle& x : js.extraSubtitles) {
        State::SubExtraUi u;
        CopyTo(u.path, sizeof(u.path), x.path);
        CopyTo(u.lang, sizeof(u.lang), x.language);
        u.offset = (float)x.offsetSec;
        S.subExtra.push_back(u);
    }
}

void JoinTool() {
    if (S.toolThread.joinable() && !S.toolBusy) S.toolThread.join();
}

void StartVerify(const std::wstring& folder);   // Tools > Verify (after ui_verifier.inc)

void StartAnalysis(const std::string& input, double target) {
    JoinTool();
    if (S.toolBusy) return;
    S.toolBusy = true;
    S.toolKind = 1;
    S.toolCancel = false;
    S.toolPct = 0;
    {
        std::lock_guard<std::mutex> lock(S.toolMutex);
        S.analysisText = tr("Analizando...", "Analysing...");
    }
    const int stream = S.audioTrack > 0 && S.audioTrack <= (int)S.info.audio.size() ? S.info.audio[(size_t)S.audioTrack - 1].index : -1;
    S.toolThread = std::thread([input, target, stream] {
        std::string report, err;
        std::vector<float> peak, rms;
        const bool ok = AnalyzeAudio(input, target, report, err, &peak, &rms, stream, &S.toolCancel, &S.toolPct);
        {
            std::lock_guard<std::mutex> lock(S.toolMutex);
            S.levelPeak = std::move(peak);
            S.levelRms = std::move(rms);
            S.analysisText = ok ? report : tr("Error: ", "Error: ") + err;
        }
        S.toolBusy = false;
    });
}

// Buttons of a question window side by side, all the same width. Returns the width of the row and reserves it, so that the
// window is wide enough from its first frame and nothing wraps below.
float DialogRow(std::initializer_list<const char*> labels, float& buttonW) {
    const float s = fl::Scale();
    buttonW = 150 * s;
    for (const char* l : labels) buttonW = std::max(buttonW, ImGui::CalcTextSize(l, nullptr, true).x + 48 * s);
    const float row = (float)labels.size() * buttonW + (float)(labels.size() - 1) * ImGui::GetStyle().ItemSpacing.x;
    ImGui::Dummy(ImVec2(row, 0));
    return row;
}
bool AskUnsavedBeforeQuit();   // ui_project.inc

// Opens the "abort the conversion" window; the job waits while the question is open.
void AskAbort() {
    S.abortWasPaused = S.job.Paused();
    S.job.SetPaused(true);
    S.abortAsk = true;
}
void DrawRunButtons(const char* id, float width);

// Runs the queued jobs one after another.
void PumpQueue() {
    if (!S.queueRun) return;
    const JobState st = S.job.State();
    if (S.queueActive && st != JobState::Running) {
        S.queue[(size_t)S.queueCur].state = st == JobState::Done ? 2 : (st == JobState::Cancelled ? 4 : 3);
        S.queueActive = false;
        if (st == JobState::Cancelled) { S.queueRun = false; return; }
    }
    if (S.queueActive) return;
    for (size_t i = 0; i < S.queue.size(); ++i) {
        if (S.queue[i].state != 0) continue;
        S.started = std::chrono::steady_clock::now();
        if (S.job.Start(S.queue[i].js)) {
            S.queue[i].state = 1;
            S.queueCur = (int)i;
            S.queueActive = true;
        } else {
            S.queue[i].state = 3;
        }
        return;
    }
    S.queueRun = false;
}

extern float g_navBottom;
// Width of the control column: beside the text on a wide page, the whole card (under the text) on a narrow one.
float RowWidth() {
    const float s = fl::Scale(), avail = ImGui::GetContentRegionAvail().x;
    return avail * 0.46f >= 360 * s ? avail * 0.46f : std::max(120 * s, avail - 90 * s);
}

// Two number fields side by side, or one per line when half the column is too narrow for them.
float HalfWidth(float rowW) { return rowW * 0.46f >= 210 * fl::Scale() ? rowW * 0.46f : rowW; }

// A number field is never narrower than its longest text.
float FieldW(float w, const char* longest) { return std::max(w, ImGui::CalcTextSize(longest).x + 2 * ImGui::GetStyle().FramePadding.x + 6 * fl::Scale()); }

float BrowseW() { return std::max(96 * fl::Scale(), ImGui::CalcTextSize(tr("Examinar", "Browse")).x + ImGui::GetStyle().FramePadding.x * 2); }

std::vector<std::string> ProjectHints();
std::vector<std::string> OpenHints();

void DrawSidebar() {
    const float s = fl::Scale();
    ImGui::BeginChild("nav", ImVec2(210 * s, 0), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::Dummy(ImVec2(0, 10 * s));
    ImGui::Indent(14 * s);
    fl::Brand(ImGui::GetContentRegionAvail().x - 8 * s);
    ImGui::PushFont(fl::fontSmall);
    {
        // left out when the window is too short for it and the seven entries below
        const char* about = tr("Crea, revisa y reproduce DCP, los paquetes de cine digital que se proyectan en las salas.",
                               "Make, check and play DCPs, the Digital Cinema Packages that cinemas project.");
        const float wrap = ImGui::GetContentRegionAvail().x - 8 * s;
        const float entries = 7 * (36 * s + ImGui::GetStyle().ItemSpacing.y) + 60 * s;
        if (ImGui::GetContentRegionAvail().y >= ImGui::CalcTextSize(about, nullptr, false, wrap).y + entries) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
            ImGui::TextColored(fl::T.textDim, "%s", about);
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 14 * s));

    if (fl::NavItem(ICON_VIDEO, tr("Proyecto", "Project"), S.page == Page::Convert)) S.page = Page::Convert;
    if (fl::NavItem(ICON_WINDOW, tr("Cola", "Queue"), S.page == Page::Queue)) S.page = Page::Queue;
    if (fl::NavItem(ICON_TOOLS, tr("Herramientas", "Tools"), S.page == Page::Tools)) S.page = Page::Tools;
    const char* tipsName = tr("Buenas prácticas", "Good practices");
    if (fl::NavItem("\xEE\xA0\xAF", tipsName, S.page == Page::Tips)) S.page = Page::Tips;
    if (!OpenHints().empty()) {   // advice waiting: a soft green light beside the name
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float x = std::min(a.x + 46 * s + ImGui::CalcTextSize(tipsName).x + 10 * s, b.x - 7 * s);
        ImVec4 c = fl::T.success;
        c.w = 0.35f + 0.65f * (0.5f + 0.5f * std::sin((float)ImGui::GetTime() * 2.4f));
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(x, (a.y + b.y) * 0.5f), 4 * s, ImGui::ColorConvertFloat4ToU32(c), 16);
    }
    if (fl::NavItem(ICON_SETTINGS, tr("Ajustes", "Settings"), S.page == Page::Settings)) S.page = Page::Settings;
    if (fl::NavItem("\xEE\xA2\x97", tr("Acerca de", "About"), S.page == Page::About)) S.page = Page::About;
    if (fl::NavItem(ICON_INFO, tr("Registro", "Log"), S.page == Page::Log)) S.page = Page::Log;

    ImGui::Dummy(ImVec2(0, 6 * s));
    ImGui::PushFont(fl::fontSmall);
    ImGui::TextColored(fl::T.textFaint, "v%s", kVersion);
    ImGui::PopFont();
    g_navBottom = ImGui::GetCursorPosY();
    ImGui::Unindent(14 * s);
    ImGui::EndChild();
}

void DrawKdmCard(float rowW);
void OpenInPlayer();
bool OpenWithKeys(DcpPlayer& player, const std::string& dir, std::string& err);
void OpenDcpByUser();
std::string Timecode(int64_t frame, int fps);
void DrawCueOverlay(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int64_t pos, const std::vector<SubCue>& cues);
#include "ui_subfont.inc"
void FollowDcp(const char* folder);
void DrawSplCard(float rowW);
void DrawSubtitleOverlay(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int64_t pos, DcpPlayer& player);
int JobFps() { return kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)]; }
#include "ui_codes.inc"
namespace tl { double HeadTime(); std::vector<TrackSeg> SoundPieces(); }


// ============================================================================================================
// Convert page: one tab per topic.
// ============================================================================================================

void PathField(const char* id, char* buf, size_t n, float w, const std::function<bool(std::string&)>& browse) {
    const float s = fl::Scale();
    ImGui::SetNextItemWidth(std::max(60.0f * s, std::min(w, ImGui::GetContentRegionAvail().x) - BrowseW() - 14 * s));
    ImGui::InputText((std::string("##") + id).c_str(), buf, n);
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##b" + id).c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (browse(p)) CopyTo(buf, n, p);
    }
}

// A comma-separated list of files: the button appends the chosen one.
void ListField(const char* id, char* buf, size_t n, float w, const std::function<bool(std::string&)>& browse) {
    const float s = fl::Scale();
    ImGui::SetNextItemWidth(std::max(60.0f * s, std::min(w, ImGui::GetContentRegionAvail().x) - BrowseW() - 14 * s));
    ImGui::InputText((std::string("##") + id).c_str(), buf, n);
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##b" + id).c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (browse(p)) CopyTo(buf, n, buf[0] ? std::string(buf) + ", " + p : p);
    }
}

bool BrowseAnyFile(std::string& p) { return BrowseWith(p, trw(L"Todos los archivos\0*.*\0\0", L"All files\0*.*\0\0")); }
bool BrowseMxf(std::string& p) { return BrowseWith(p, trw(L"MXF (*.mxf)\0*.mxf\0Todos los archivos\0*.*\0\0", L"MXF (*.mxf)\0*.mxf\0All files\0*.*\0\0")); }
bool BrowseKeys(std::string& p) { return BrowseWith(p, trw(L"Claves (*_KEYS.txt)\0*.txt\0Todos los archivos\0*.*\0\0", L"Keys (*_KEYS.txt)\0*.txt\0All files\0*.*\0\0")); }
bool BrowseWav(std::string& p) { return BrowseWith(p, trw(L"WAV (*.wav)\0*.wav\0Todos los archivos\0*.*\0\0", L"WAV (*.wav)\0*.wav\0All files\0*.*\0\0")); }

// Combo box over a list of strings.
bool StringCombo(const char* id, int* sel, const std::vector<std::string>& items, float w) {
    bool changed = false;
    ImGui::SetNextItemWidth(w);
    const char* preview = *sel >= 0 && *sel < (int)items.size() ? items[(size_t)*sel].c_str() : "";
    const bool comboOpen = fl::BeginCombo(id, preview);
    if (comboOpen) {
        for (int i = 0; i < (int)items.size(); ++i) {
            const bool on = *sel == i;
            if (ImGui::Selectable(items[(size_t)i].c_str(), on) && !on) { *sel = i; changed = true; }
            if (on) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}


// Waveform of the chosen audio track with the trim marks.
void DrawWaveformCard(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Forma de onda", "Waveform"));
    fl::BeginCard("wave");
    const int stream = S.audioTrack > 0 && S.audioTrack <= (int)S.info.audio.size() ? S.info.audio[(size_t)S.audioTrack - 1].index : -1;
    const std::string key = std::string(S.input) + "|" + std::to_string(stream);
    if (S.waveBusy == false && S.waveThread.joinable()) S.waveThread.join();
    ImGui::BeginDisabled(S.waveBusy || !S.input[0] || S.info.audio.empty() || busy);
    if (fl::SubtleButton((std::string(ICON_CHART) + "  " + tr("Calcular forma de onda", "Compute waveform") + "##wave").c_str(), ImVec2(260 * s, 0))) {
        S.waveBusy = true;
        S.wavePct = 0;
        const std::string in = S.input;
        S.waveFor = key;
        S.waveThread = std::thread([in, stream] {
            std::vector<float> peaks;
            double dur = 0;
            std::string err;
            std::atomic<bool> cancel{false};
            const bool ok = ComputeWaveform(in, stream, 1200, peaks, dur, S.wavePct, cancel, err);
            {
                std::lock_guard<std::mutex> lock(S.waveMutex);
                S.wavePeaks = ok ? peaks : std::vector<float>();
                S.waveDur = dur;
                if (!ok) S.waveFor.clear();
            }
            S.waveBusy = false;
        });
    }
    ImGui::EndDisabled();
    if (S.waveBusy) { ImGui::SameLine(); ImGui::TextColored(fl::T.textDim, "%d %%", S.wavePct.load()); }
    std::vector<float> peaks;
    double dur = 0;
    {
        std::lock_guard<std::mutex> lock(S.waveMutex);
        if (S.waveFor == key) { peaks = S.wavePeaks; dur = S.waveDur; }
    }
    const float w = ImGui::GetContentRegionAvail().x, h = 110 * s;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(14, 14, 18, 255), 6 * s);
    if (!peaks.empty()) {
        const float mid = p0.y + h * 0.5f;
        for (int x = 0; x < (int)w; ++x) {
            const size_t b = std::min(peaks.size() - 1, (size_t)((double)x / w * (double)peaks.size()));
            const float v = std::min(1.0f, peaks[b]);
            const float a = v * h * 0.46f;
            dl->AddLine(ImVec2(p0.x + x, mid - a), ImVec2(p0.x + x, mid + a), v > 0.98f ? ImGui::ColorConvertFloat4ToU32(fl::T.danger) : ImGui::ColorConvertFloat4ToU32(fl::T.accent));
        }
        dl->AddLine(ImVec2(p0.x, mid), ImVec2(p0.x + w, mid), IM_COL32(255, 255, 255, 30));
        if (dur > 0) {   // part that goes into the DCP
            const double a = std::clamp((double)S.trimIn / dur, 0.0, 1.0), b = S.trimOut > 0 ? std::clamp((double)S.trimOut / dur, 0.0, 1.0) : 1.0;
            dl->AddRectFilled(p0, ImVec2(p0.x + (float)(a * w), p0.y + h), IM_COL32(0, 0, 0, 150), 6 * s);
            dl->AddRectFilled(ImVec2(p0.x + (float)(b * w), p0.y), ImVec2(p0.x + w, p0.y + h), IM_COL32(0, 0, 0, 150), 6 * s);
        }
    } else {
        const char* t = tr("Pulse «Calcular forma de onda» para verla.", "Press “Compute waveform” to see it.");
        const float wrap = w - 20 * s;
        const ImVec2 ts = ImGui::CalcTextSize(t, nullptr, false, wrap);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p0.x + (w - ts.x) * 0.5f, p0.y + (h - ts.y) * 0.5f), ImGui::ColorConvertFloat4ToU32(fl::T.textDim), t, nullptr, wrap);
    }
    ImGui::Dummy(ImVec2(w, h));
    if (!peaks.empty()) ImGui::TextColored(fl::T.textDim, "%s", tr("Rojo = muestras cerca del máximo (posible recorte). Lo oscuro queda fuera del recorte del DCP.", "Red = samples near full scale (possible clipping). The dark parts are outside the DCP trim."));
    fl::EndCard();
}

// Black before / after one clip and its own fades, in seconds.
void DrawTimingEditor(ClipTiming& t, float rowW) {
    float v[4] = {(float)t.blackBefore, (float)t.blackAfter, (float)t.fadeIn, (float)t.fadeOut};
    ImGui::TextColored(fl::T.textDim, "%s", tr("Negro antes / después · fundido de entrada / salida (s)", "Black before / after · fade in / out (s)"));
    ImGui::SetNextItemWidth(rowW * 0.62f >= 340 * fl::Scale() ? rowW * 0.62f : rowW);
    const bool timed = ImGui::InputFloat4("##timing", v, "%.1f");
    tips::Offer("##timing");
    if (timed) {
        for (float& x : v) x = std::clamp(x, 0.0f, 3600.0f);
        t.blackBefore = v[0]; t.blackAfter = v[1]; t.fadeIn = v[2]; t.fadeOut = v[3];
    }
    fl::Check(tr("Ignorar el vídeo (solo sonido y subtítulos, imagen en negro)", "Ignore the video (sound and subtitles only, black picture)"), &t.noPicture);
    float rate = (float)t.fps;
    ImGui::TextColored(fl::T.textDim, "%s", tr("Forzar la cadencia de la fuente (fps, 0 = la del archivo)", "Override the source frame rate (fps, 0 = the file's)"));
    ImGui::SetNextItemWidth(rowW * 0.3f);
    if (ImGui::InputFloat("##srcfps", &rate, 0.0f, 0.0f, "%.3f"))
        t.fps = rate <= 1.0f ? 0.0 : std::min(rate, 240.0f);
}

// Own colour, crop, level and filter for one clip.
void DrawLookEditor(ClipLook& l, char* filter, size_t filterSize, float rowW) {
    const float s = fl::Scale();
    ImGui::TextColored(fl::T.textDim, "%s", tr("Ajustes propios de este clip", "This clip's own settings"));
    ImGui::SameLine();
    fl::Toggle("##lookuse", &l.use);
    if (!l.use) return;
    ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputInt("##lcl", &l.crop[0], 0, 0);
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputInt("##lcr", &l.crop[1], 0, 0);
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputInt("##lct", &l.crop[2], 0, 0);
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputInt("##lcb", &l.crop[3], 0, 0);
    for (int& c : l.crop) c = std::max(0, c);
    ImGui::TextColored(fl::T.textFaint, "%s", tr("recorte en píxeles: izquierda, derecha, arriba, abajo", "crop in pixels: left, right, top, bottom"));
    ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputFloat("##lb", &l.brightness, 0, 0, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputFloat("##lc", &l.contrast, 0, 0, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputFloat("##ls", &l.saturation, 0, 0, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputFloat("##lg", &l.gamma, 0, 0, "%.2f");
    l.brightness = std::clamp(l.brightness, -0.5f, 0.5f); l.contrast = std::clamp(l.contrast, 0.5f, 1.5f);
    l.saturation = std::clamp(l.saturation, 0.0f, 2.0f); l.gamma = std::clamp(l.gamma, 0.5f, 2.0f);
    ImGui::TextColored(fl::T.textFaint, "%s", tr("brillo · contraste · saturación · gamma", "brightness · contrast · saturation · gamma"));
    float gain = (float)l.gainDb;
    ImGui::SetNextItemWidth(FieldW(rowW * 0.3f, "-00.0 dB")); ImGui::InputFloat("##lgain", &gain, 0, 0, "%.1f dB");
    l.gainDb = std::clamp(gain, -40.0f, 20.0f);
    ImGui::SameLine(); ImGui::TextColored(fl::T.textFaint, "%s", tr("nivel del sonido", "sound level"));
    ImGui::SetNextItemWidth(rowW * 1.0f); ImGui::InputText("##lfilter", filter, filterSize);
    ImGui::TextColored(fl::T.textFaint, "%s", tr("cadena de filtros FFmpeg propia (vacío = la del programa)", "own FFmpeg filter chain (empty = the programme's)"));
    (void)s;
}

// The package name, the same control in the Source and Package tabs: plain title, ISDCF convention or a template of your own,
// with what comes out of it.
void NamingControls(float rowW) {
    static bool templ = false;
    int how = S.dcnc ? 1 : ((S.nameTpl[0] || templ) ? 2 : 0);
    const char* kinds[] = {tr("Nombre simple", "Plain name"), tr("Convención ISDCF", "ISDCF convention"), tr("Plantilla propia", "Own template")};
    ImGui::SetNextItemWidth(rowW);
    if (fl::Combo("##naming", &how, kinds, 3)) {
        S.dcnc = how == 1;
        templ = how == 2;
        if (how == 0) S.nameTpl[0] = 0;
        if (how == 2 && !S.nameTpl[0]) CopyTo(S.nameTpl, sizeof(S.nameTpl), "%t_%K_%r");
    }
    if (how == 2) {
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##tpl", S.nameTpl, sizeof(S.nameTpl));
    }
    if (how != 0) {
        JobSettings pv = BuildJob();
        pv.title = S.title[0] ? S.title : "DCP";
        const std::string shown = how == 1 ? IsdcfName(pv) : ExpandName(S.nameTpl, pv);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + rowW);
        ImGui::TextColored(fl::T.accent, "%s", shown.c_str());
        ImGui::PopTextWrapPos();
    }
}

bool VideoMounted() { return S.input[0] && S.info.hasVideo && !IsDcpFolder(Utf8ToWide(S.input)); }

void DropVideoEdits() {   // whatever was cut and arranged belonged to what is being replaced
    S.clips.clear();
    S.segs.clear();
    S.freeTracks = false;
}

// Makes a DCP folder the input and loads it into the monitor too.
void DoMountDcp(const std::string& dir, bool readOnly) {
    if (VideoMounted()) DropVideoEdits();
    CopyTo(S.playerDir, sizeof(S.playerDir), dir);
    OpenInPlayer();
    S.monMode = 1;
    CopyTo(S.input, sizeof(S.input), dir);
    if (!S.title[0]) CopyTo(S.title, sizeof(S.title), dir.substr(dir.find_last_of("\\/") + 1));
    RefreshInfo();
    S.mounted = dir;
    S.dcpReadOnly = readOnly;
}

void MountDcp(const std::string& dir, bool readOnly) {
    if (VideoMounted()) { S.askDcp = dir; S.askReadOnly = readOnly; return; }
    DoMountDcp(dir, readOnly);
}

void UnmountDcp() {
    if (S.mounted == S.playerDir) {
        S.player.Close();
        PreviewRelease(S.playerTex);
        S.playerTex = nullptr;
        S.playerDir[0] = 0;
        S.followed.clear();
        S.monMode = 0;
    }
    S.mounted.clear();
    S.dcpReadOnly = false;
}

// Once per frame: a DCP given as the input brings its markers into the project, where they can be edited and are
// written to the new DCP. FFOC and LFOC at the two ends are left out: they are added to every DCP by themselves.
void ImportDcpMarkers() {
    static std::string tried;
    if (ImGui::IsAnyItemActive()) return;
    const std::string dir = S.input[0] && IsDcpFolder(Utf8ToWide(S.input)) ? S.input : "";
    if (dir == S.markersFrom) return;
    const std::string attempt = dir + "|" + S.dcpKey + "|" + S.playerKeys + "|" + S.dcpOv + "|" + S.playerOv;
    if (attempt == tried) return;
    tried = attempt;
    S.markers.erase(std::remove_if(S.markers.begin(), S.markers.end(), [](const State::MarkerUi& m) { return m.fromDcp; }), S.markers.end());
    if (dir.empty()) { S.markersFrom.clear(); return; }
    DcpPlayer dcp;
    std::string err;
    const bool opened = OpenWithKeys(dcp, dir, err);   // markers are in the clear: they are read even without the key
    if (!opened && dcp.Markers().empty()) return;      // tried again when a key or an original is given
    S.markersFrom = dir;
    static const char* names[] = {"FFTC", "LFTC", "FFOI", "LFOI", "FFEC", "LFEC", "FFMC", "LFMC", "FFOC", "LFOC"};
    const double fps = std::max(1, (int)dcp.Info().fps);
    int taken = 0;
    for (const auto& m : dcp.Markers()) {
        int kind = -1;
        for (int k = 0; k < 10; ++k) if (m.first == names[k]) kind = k;
        if (kind < 0 || (kind == 8 && m.second <= 1) || (kind == 9 && m.second >= dcp.Info().frames - 2)) continue;
        if (std::any_of(S.markers.begin(), S.markers.end(), [&](const State::MarkerUi& u) { return u.kind == kind; })) continue;
        State::MarkerUi mu;
        mu.kind = kind;
        mu.sec = (float)((double)m.second / fps);
        mu.fromDcp = true;
        S.markers.push_back(mu);
        ++taken;
    }
    if (taken) LogLine(std::to_string(taken) + tr(" marca(s) del DCP de entrada añadidas al proyecto.", " marker(s) of the input DCP added to the project."));
}

// Once per frame: notices when the input stops being a DCP, or a video is about to take its place.
void WatchMount() {
    if (ImGui::IsAnyItemActive()) return;
    {   // a key or an original given now opens the DCP that could not be opened before
        static std::string given;
        const std::string now = std::string(S.dcpKey) + "|" + S.playerKeys + "|" + S.dcpOv + "|" + S.playerOv;
        if (now != given) {
            given = now;
            if (S.playerDir[0] && !S.player.IsOpen()) OpenInPlayer();
        }
    }
    const bool isDcp = S.input[0] && IsDcpFolder(Utf8ToWide(S.input));
    if (S.mounted == S.input) return;
    if (isDcp) { S.mounted = S.input; S.dcpReadOnly = false; return; }
    if (S.mounted.empty()) return;
    if (!S.input[0]) { UnmountDcp(); return; }
    if (GetFileAttributesW(Utf8ToWide(S.input).c_str()) == INVALID_FILE_ATTRIBUTES && !std::strchr(S.input, '%')) return;
    S.askVideo = S.input;   // put the DCP back until the user says yes
    CopyTo(S.input, sizeof(S.input), S.mounted);
    RefreshInfo();
}

void DrawMountPopup() {
    const char* name = tr("Cambiar de contenido###mount", "Change content###mount");
    const bool toVideo = !S.askVideo.empty(), toDcp = !S.askDcp.empty();
    if ((toVideo || toDcp) && !ImGui::IsPopupOpen("###mount")) ImGui::OpenPopup("###mount");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!fl::BeginDialog(name)) return;
    const float s = fl::Scale();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 460 * s);
    ImGui::TextUnformatted(toVideo ? tr("Si carga un archivo de vídeo, el DCP cargado se desmontará de WinDCP. ¿Está seguro?",
                                        "If you load a video file, the loaded DCP is unmounted from WinDCP. Are you sure?")
                                   : tr("Si carga un DCP, el archivo de vídeo cargado (con sus clips y cortes) se desmontará de WinDCP. ¿Está seguro?",
                                        "If you load a DCP, the loaded video file (with its clips and cuts) is unmounted from WinDCP. Are you sure?"));
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 16 * s));
    if (fl::AccentButton(tr("Sí, cambiar", "Yes, change"), ImVec2(225 * s, 0))) {
        if (toVideo) {
            const std::string p = S.askVideo;
            UnmountDcp();
            DropVideoEdits();
            CopyTo(S.input, sizeof(S.input), p);
            RefreshInfo();
        } else DoMountDcp(S.askDcp, S.askReadOnly);
        S.askDcp.clear(); S.askVideo.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine(0, 10 * s);
    if (fl::SubtleButton(tr("No, dejar como está", "No, leave it"), ImVec2(225 * s, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        S.askDcp.clear(); S.askVideo.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// A DCP opened by hand in the monitor also goes to the timeline, to be looked at.
void OpenDcpByUser() {
#if defined(WINDCP_PLAYER) || defined(WINDCP_VERIFIER)
    OpenInPlayer();
#else
    const std::string dir = S.playerDir;
    if (dir.empty() || S.job.State() == JobState::Running || !IsDcpFolder(Utf8ToWide(dir)) || dir == S.input) { OpenInPlayer(); return; }
    if (VideoMounted()) { S.askDcp = dir; S.askReadOnly = true; return; }
    DoMountDcp(dir, true);
#endif
}

void DrawTabSource(float rowW, bool busy) {
    const float s = fl::Scale();
    if (S.infoFor != S.input && !ImGui::IsAnyItemActive()) RefreshInfo();

    fl::Section(tr("Archivo principal", "Main file"));
    fl::BeginCard("src");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_FOLDER, tr("Archivo de entrada", "Input file"),
                 tr("Vídeo con audio, solo audio, una imagen o una secuencia de imágenes (MP4, MOV, MKV, MXF, WAV, PNG, ...). También puede arrastrarlo a la ventana.",
                    "Video with audio, audio only, a still image or an image sequence (MP4, MOV, MKV, MXF, WAV, PNG, ...). You can also drag it onto the window."), rowW);
    ImGui::SetNextItemWidth(std::max(60.0f * s, std::min(rowW, ImGui::GetContentRegionAvail().x) - BrowseW() - 14 * s));
    ImGui::InputText("##in", S.input, sizeof(S.input));
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##in").c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (BrowseInputFile(p)) {
            CopyTo(S.input, sizeof(S.input), p);
            if (!S.title[0]) {
                std::string name = p.substr(p.find_last_of("\\/") + 1);
                name = name.substr(0, name.find_last_of('.'));
                CopyTo(S.title, sizeof(S.title), name);
            }
            RefreshInfo();
        }
    }
    if (fl::SubtleButton((std::string(ICON_FOLDER) + "  " + tr("Usar la carpeta de un DCP...", "Use a DCP folder...") + "##indcp").c_str())) {
        std::string p;
        if (BrowseFolder(p)) MountDcp(p, false);
    }
    if (!S.infoErr.empty() && S.input[0]) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.danger, "%s", S.infoErr.c_str());
        ImGui::PopTextWrapPos();
    } else if (S.input[0] && (S.info.hasVideo || !S.info.audio.empty())) {
        std::string line;
        char b[160];
        if (S.info.hasVideo) {
            std::snprintf(b, sizeof(b), "%dx%d  ·  %.3f fps  ·  %s  ·  ", S.info.width, S.info.height, S.info.fps, S.info.videoCodec.c_str());
            line += b;
        }
        line += DurationText(S.info.duration);
        ImGui::TextColored(fl::T.textDim, "%s", line.c_str());
        std::snprintf(b, sizeof(b), tr("%d pista(s) de audio  ·  %d de subtítulos  ·  %d capítulo(s)", "%d audio track(s)  ·  %d subtitle track(s)  ·  %d chapter(s)"),
                      (int)S.info.audio.size(), (int)S.info.subtitles.size(), (int)S.info.chapters.size());
        ImGui::TextColored(fl::T.textDim, "%s", b);
        for (size_t k = 0; k < S.info.audio.size(); ++k) {
            const StreamInfo& a = S.info.audio[k];
            ImGui::PushTextWrapPos(0);
            // the sound of a DCP has fixed channel places, whatever of them it fills
            const std::string detail = IsDcpFolder(Utf8ToWide(S.input))
                ? std::to_string(a.channels) + tr(" canales en el MXF, en el orden DCP (L R C LFE Ls Rs HI VI-N ...)", " channels in the MXF, in DCP order (L R C LFE Ls Rs HI VI-N ...)")
                : ChannelDetail(a.channels);
            ImGui::TextColored(fl::T.textDim, "%s %d: %s%s", tr("Audio", "Audio"), (int)k + 1, detail.c_str(),
                               a.language.empty() ? "" : (" [" + a.language + "]").c_str());
            ImGui::PopTextWrapPos();
        }
    }
    fl::EndRow();
    fl::RowSeparator();

    {
        bool anyDcp = IsDcpFolder(Utf8ToWide(S.input));
        for (const State::ClipUi& c : S.clips) anyDcp |= IsDcpFolder(Utf8ToWide(c.path));
        if (anyDcp) {
            fl::BeginRow(ICON_FOLDER, tr("Claves de los DCP", "Keys of the DCPs"),
                         tr("Un DCP se copia sin recodificar: el proyecto debe tener su contenedor, resolución y fps. Si está cifrado: un _KEYS.txt o un KDM dirigido a WinDCP.",
                            "A DCP is copied without re-encoding: the project must have its container, resolution and frame rate. If encrypted: a _KEYS.txt or a KDM addressed to WinDCP."), rowW);
            PathField("dcpkey", S.dcpKey, sizeof(S.dcpKey), rowW, [](std::string& p) { return BrowseInputFile(p); });
            fl::EndRow();
            fl::RowSeparator();
            fl::BeginRow(ICON_FOLDER, tr("Original (OV) de una versión", "Original (OV) of a version file"),
                         tr("Solo si el DCP es una VF: la carpeta de su original. Las carpetas vecinas se buscan solas.", "Only for a VF: the folder of its original. Neighbouring folders are searched on their own."), rowW);
            PathField("dcpov", S.dcpOv, sizeof(S.dcpOv), rowW, [](std::string& p) { return BrowseFolder(p); });
            fl::EndRow();
            fl::RowSeparator();
        }
    }
    fl::BeginRow(ICON_FOLDER, tr("Carpeta de salida", "Output folder"),
                 tr("Se crea aquí una carpeta DCP con todos los archivos", "A DCP folder with all the files is created here"), rowW);
    PathField("out", S.output, sizeof(S.output), rowW, [](std::string& p) { return BrowseFolder(p); });
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Título", "Title"), tr("Nombre del contenido en el CPL y, si no escribe otro en Metadatos, el título completo", "Content name in the CPL and, unless another is written in Metadata, the full content title"), rowW);
    ImGui::SetNextItemWidth(rowW);
    ImGui::InputText("##title", S.title, sizeof(S.title));
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_EDIT, tr("Nombre del paquete", "Package name"),
                 tr("Cómo se llaman la carpeta y el contenido. La convención ISDCF es la que esperan las salas; no es lo mismo que el estándar SMPTE / Interop, que va dentro del nombre.",
                    "How the folder and the content are called. Cinemas expect the ISDCF convention; it is not the same thing as the SMPTE / Interop standard, which is one of its fields."), rowW);
    NamingControls(rowW);
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_CUT, tr("Recorte (segundos)", "Trim (seconds)"),
                 tr("Inicio y fin del DCP en el archivo fuente (fin 0 = hasta el final)",
                    "Start and end of the DCP in the source file (end 0 = to the end)"), rowW);
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##trimin", &S.trimIn, 0.5f, 5.0f, "%.2f");
    if (HalfWidth(rowW) < rowW) ImGui::SameLine();
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##trimout", &S.trimOut, 0.5f, 5.0f, "%.2f");
    if (S.trimIn < 0.0f) S.trimIn = 0.0f;
    if (S.trimOut < 0.0f) S.trimOut = 0.0f;
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Este clip: repetir y ajustes propios", "This clip: repeat and own settings"));
    fl::BeginCard("mainclip");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_REFRESH, tr("Repetir", "Repeat"), tr("El archivo principal se reproduce este número de veces seguidas.", "The main file plays this many times in a row."), rowW);
    ImGui::SetNextItemWidth(std::max(rowW * 0.3f, 140.0f * fl::Scale())); ImGui::InputInt("##mrep", &S.repeat, 1, 5);
    S.repeat = std::clamp(S.repeat, 1, 99);
    fl::EndRow();
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::PushID("mainlook");
    DrawTimingEditor(S.mainTiming, rowW);
    DrawLookEditor(S.mainLook, S.mainFilter, sizeof(S.mainFilter), rowW);
    ImGui::PopID();
    ImGui::EndDisabled();
    fl::EndCard();

    // ---- Playlist ----
    fl::Section(tr("Programa: más clips", "Programme: more clips"));
    fl::BeginCard("clips");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Los clips se reproducen uno tras otro después del archivo principal. Todos se adaptan al formato del DCP; cada uno tiene su recorte, su pista de audio y sus subtítulos.",
                                               "Clips play one after the other after the main file. All are conformed to the DCP format; each has its own trim, audio track and subtitles."));
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(busy);
    int remove = -1, moveUp = -1;
    for (size_t i = 0; i < S.clips.size(); ++i) {
        State::ClipUi& c = S.clips[i];
        ImGui::PushID((int)i + 5000);
        ImGui::Dummy(ImVec2(0, 4 * s));
        ImGui::TextColored(fl::T.accent, "%s %d", tr("Clip", "Clip"), (int)i + 2);
        ImGui::SameLine();
        ImGui::TextColored(fl::T.textDim, "%s", c.path.substr(c.path.find_last_of("\\/") + 1).c_str());
        if (!c.err.empty()) ImGui::TextColored(fl::T.danger, "%s", c.err.c_str());
        ImGui::SetNextItemWidth(rowW * 0.3f);
        ImGui::InputFloat("##cs", &c.start, 0, 0, "%.2f s");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(rowW * 0.3f);
        ImGui::InputFloat("##ce", &c.end, 0, 0, "%.2f s");
        c.start = std::max(0.0f, c.start);
        c.end = std::max(0.0f, c.end);
        ImGui::SetNextItemWidth(std::max(rowW * 0.3f, 140 * fl::Scale()));
        ImGui::InputInt("##crep", &c.repeat, 1, 5);
        c.repeat = std::clamp(c.repeat, 1, 99);
        ImGui::SameLine(); ImGui::TextColored(fl::T.textFaint, "%s", tr("veces", "times"));
        DrawTimingEditor(c.timing, rowW);
        DrawLookEditor(c.look, c.lookFilter, sizeof(c.lookFilter), rowW);
        if (!c.info.audio.empty()) {
            std::vector<std::string> items{tr("Audio: automático", "Audio: automatic")};
            for (const StreamInfo& a : c.info.audio) items.push_back(TrackLabel(a, true));
            StringCombo("##ca", &c.audioTrack, items, rowW * 0.62f);
        }
        if (!c.info.subtitles.empty()) {
            std::vector<std::string> items{tr("Subtítulos: ninguno", "Subtitles: none")};
            for (const StreamInfo& a : c.info.subtitles) items.push_back(TrackLabel(a, false));
            StringCombo("##cu", &c.subTrack, items, rowW * 0.62f);
        }
        if (fl::SubtleButton((std::string(ICON_DELETE) + "##del").c_str(), ImVec2(44 * s, 0))) remove = (int)i;
        ImGui::SameLine();
        if (i > 0 && fl::SubtleButton((std::string(tr("Subir", "Up")) + "##up").c_str(), ImVec2(80 * s, 0))) moveUp = (int)i;
        ImGui::PopID();
    }
    if (remove >= 0) S.clips.erase(S.clips.begin() + remove);
    if (moveUp > 0) std::swap(S.clips[(size_t)moveUp], S.clips[(size_t)moveUp - 1]);
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir clip", "Add clip") + "##addclip").c_str(), ImVec2(190 * s, 0))) {
        std::string p;
        if (BrowseInputFile(p)) {
            State::ClipUi c;
            c.path = p;
            ProbeClip(c);
            if (!S.mounted.empty() && c.info.hasVideo && !IsDcpFolder(Utf8ToWide(p))) S.askVideo = p;   // it would replace the DCP: ask
            else S.clips.push_back(c);
        }
    }
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir DCP", "Add DCP") + "##adddcp").c_str(), ImVec2(190 * s, 0))) {
        std::string p;
        if (BrowseFolder(p)) {
            State::ClipUi c;
            c.path = p;
            ProbeClip(c);
            if (VideoMounted() && IsDcpFolder(Utf8ToWide(p))) { S.askDcp = p; S.askReadOnly = false; }
            else S.clips.push_back(c);
        }
    }
    ImGui::EndDisabled();
    fl::EndCard();
}

// The stream of the main file chosen in the Sound tab (-1 = the best one).
int ChosenStream() { return S.audioTrack > 0 && S.audioTrack <= (int)S.info.audio.size() ? S.info.audio[(size_t)S.audioTrack - 1].index : -1; }

// What the measurement depends on, so that the button, the monitor and the graphs talk about the same one.
LevelOptions LevelSettings() { return LevelOptions{std::max(1, S.level), S.levelPerChannel != 0, S.target, S.levelCeiling}; }
int LevelStream() { return ChosenStream() >= 0 || S.info.audio.empty() ? ChosenStream() : S.info.audio[0].index; }

void StartLevelPreview() {
    JoinTool();
    if (S.toolBusy) return;
    S.toolBusy = true;
    S.toolKind = 2;
    S.toolCancel = false;
    S.toolPct = 0;
    S.levelText.clear();
    const std::string input = S.input;
    const int stream = LevelStream(), bus = S.soundLayout == 1 ? 8 : 6;
    const LevelOptions o = LevelSettings();
    S.toolThread = std::thread([input, stream, bus, o] {
        std::string err;
        if (!CachedLevelEnvelope(input, stream, bus, o, err, {}, &S.toolCancel, &S.toolPct)) {
            std::lock_guard<std::mutex> lock(S.toolMutex);
            S.levelText = tr("Error: ", "Error: ") + err;
        }
        S.toolBusy = false;
    });
}

void DrawLevelCard(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Normalización natural de la dinámica", "Natural dynamic-range levelling"));
    fl::BeginCard("level");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_MIXER, tr("Intensidad", "Strength"),
                 tr("Acerca los pasajes muy suaves y muy fuertes sin distorsionar: mide toda la pista, mueve el nivel despacio y anticipándose, y no sube el ruido de fondo.",
                    "Brings very quiet and very loud passages closer without distortion: the whole track is measured, the level moves slowly and ahead of time, and background noise is not raised."), rowW);
    const char* strengths[] = {tr("No", "Off"), tr("Suave", "Gentle"), tr("Media", "Medium"), tr("Fuerte", "Strong")};
    fl::Segmented("lvlstrength", &S.level, strengths, 4, rowW);
    fl::EndRow();
    ImGui::BeginDisabled(S.level == 0);
    fl::RowSeparator();
    fl::BeginRow(ICON_MIXER, tr("Cómo se aplica", "How it is applied"),
                 tr("La suma conserva el equilibrio de la mezcla. Por canal nivela cada uno por separado (el LFE sigue a la suma).",
                    "The sum keeps the balance of the mix. Per channel levels each one on its own (the LFE follows the sum)."), rowW);
    const char* how[] = {tr("Suma de todos los canales", "Sum of all channels"), tr("Cada canal", "Each channel")};
    fl::Segmented("lvlhow", &S.levelPerChannel, how, 2, rowW);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_VOLUME, tr("Objetivo y techo", "Target and ceiling"),
                 tr("Sonoridad media del resultado (el mismo objetivo que «Medir») y pico máximo. ISDCF no fija una sonoridad para largometrajes: ajuste el objetivo a lo que pida la sala o el festival.",
                    "Average loudness of the result (the same target as “Measure”) and highest peak. ISDCF sets no loudness for features: match what the cinema or festival asks for."), rowW);
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##lvltarget", &S.target, 0.0f, 0.0f, "%.1f LUFS");
    if (HalfWidth(rowW) < rowW) ImGui::SameLine();
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##lvlceil", &S.levelCeiling, 0.0f, 0.0f, "%.1f dBFS");
    S.levelCeiling = std::clamp(S.levelCeiling, -12.0f, -0.5f);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::RowSeparator();
    fl::BeginRow(ICON_CHART, tr("Previsualizar", "Preview"),
                 tr("Calcula el antes y el después sobre la pista elegida. Al convertir se aplica a cada archivo de sonido; los archivos por canal (stems) conservan su nivel medio.",
                    "Works out before and after on the chosen track. When converting it is applied to every sound file; single-channel files (stems) keep their average level."), rowW);
    if (S.toolBusy && S.toolKind == 2) {
        if (fl::SubtleButton((std::string(tr("Cancelar", "Cancel")) + "##lvlcancel").c_str(), ImVec2(130 * s, 0))) S.toolCancel = true;
        ImGui::ProgressBar(S.toolPct / 100.0f, ImVec2(rowW, 0));
    } else {
        ImGui::BeginDisabled(S.toolBusy || !S.input[0] || S.info.audio.empty() || S.level == 0);
        if (fl::SubtleButton((std::string(tr("Analizar", "Analyse")) + "##lvlrun").c_str(), ImVec2(130 * s, 0))) StartLevelPreview();
        ImGui::EndDisabled();
    }
    {
        std::lock_guard<std::mutex> lock(S.toolMutex);
        if (!S.levelText.empty()) ImGui::TextColored(fl::T.danger, "%s", S.levelText.c_str());
    }
    // the figures and graphs of the current settings, whoever measured: this button, playing the monitor or a conversion
    LevelReport r;
    if (S.level != 0 && S.input[0] && CachedLevelReport(S.input, LevelStream(), S.soundLayout == 1 ? 8 : 6, LevelSettings(), r)) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, tr("Sonoridad: %.1f → %.1f LUFS\nDiferencia entre pasajes suaves y fuertes: %.1f → %.1f LU\nPico: %.1f → %.1f dBFS\nSube hasta %.1f dB, baja hasta %.1f dB; ganancia general %+.1f dB",
                                             "Loudness: %.1f → %.1f LUFS\nSpread between quiet and loud passages: %.1f → %.1f LU\nPeak: %.1f → %.1f dBFS\nRaises up to %.1f dB, lowers up to %.1f dB; overall gain %+.1f dB"),
                           r.lufsBefore, r.lufsAfter, r.rangeBefore, r.rangeAfter, r.peakBefore, r.peakAfter, r.maxBoostDb, r.maxCutDb, r.overallGainDb);
        ImGui::PopTextWrapPos();
        if (!r.curveBefore.empty()) {
            const ImVec2 size(rowW, 54 * s);
            ImGui::PlotLines("##lvlb", r.curveBefore.data(), (int)r.curveBefore.size(), 0, tr("Antes (LUFS)", "Before (LUFS)"), -60.0f, 0.0f, size);
            ImGui::PlotLines("##lvla", r.curveAfter.data(), (int)r.curveAfter.size(), 0, tr("Después (LUFS)", "After (LUFS)"), -60.0f, 0.0f, size);
        }
    }
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();
}

void DrawTabSound(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Pista y formato de sonido", "Audio track and format"));
    fl::BeginCard("snd");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_VOLUME, tr("Pista de audio", "Audio track"),
                 tr("Pista del archivo que se usa como sonido del DCP", "Track of the file used as the DCP sound"), rowW);
    if (S.info.audio.empty()) {
        ImGui::TextColored(fl::T.textDim, "%s", S.input[0] ? tr("El archivo no tiene audio.", "The file has no audio.") : tr("Elija un archivo en «Origen».", "Choose a file in “Source”."));
    } else {
        std::vector<std::string> items{tr("Automática (la mejor pista)", "Automatic (the best track)")};
        for (const StreamInfo& a : S.info.audio) items.push_back(TrackLabel(a, true));
        if (S.audioTrack > (int)S.info.audio.size()) S.audioTrack = 0;
        StringCombo("##atrack", &S.audioTrack, items, rowW);
    }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_MIXER, tr("Distribución", "Layout"),
                 tr("Si su vídeo es estéreo, deje 5.1: su sonido irá en L y R y los demás canales en silencio, que es lo normal y correcto en cine; no hace falta un 2.0. 5.1: L R C LFE Ls Rs · 7.1: L R C LFE Lss Rss Lrs Rrs (7.1 DS). Cualquier códec de entrada (AAC, AC-3, E-AC-3, DTS, TrueHD, FLAC, Opus, PCM, MP3...) se escribe como PCM de 24 bits a la frecuencia elegida abajo.",
                    "If your video is stereo, keep 5.1: its sound goes to L and R and the other channels are silent, which is normal and correct for cinema; no 2.0 is needed. 5.1: L R C LFE Ls Rs · 7.1: L R C LFE Lss Rss Lrs Rrs (7.1 DS). Any input codec (AAC, AC-3, E-AC-3, DTS, TrueHD, FLAC, Opus, PCM, MP3...) is written as 24-bit PCM at the rate chosen below."), rowW);
    static const char* layouts[] = {"5.1", "7.1"};
    ImGui::BeginGroup();   // the tip belongs to both choices
    if (fl::Segmented("layout", &S.soundLayout, layouts, 2, 200 * s)) {
        S.audioPreset = 0;
        for (int i = 0; i < 8; ++i) S.audioMap[i] = kAudioPresets[S.soundLayout][0][i];
    }
    ImGui::EndGroup();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tr("¿Solo tiene estéreo? No se preocupe: elija 5.1. Se oirá por L y R igual que su mezcla y el resto queda en silencio.\nSi prefiere voces en el centro, pruebe «Upmix» más abajo.",
                                   "Only have stereo? No need to worry: choose 5.1. L and R play your mix as it is and the rest stays silent.\nIf you would rather have voices in the centre, try “Upmix” below."));
    if (S.audioTrack > 0 && S.audioTrack <= (int)S.info.audio.size()) {
        const StreamInfo& a = S.info.audio[(size_t)S.audioTrack - 1];
        ImGui::TextColored(fl::T.textDim, "%s", (std::string(tr("Entrada: ", "Input: ")) + a.codec + ", " + ChannelText(a.channels) + ", " + std::to_string(a.rate) + " Hz").c_str());
    } else if (!S.info.audio.empty()) {
        const StreamInfo& a = S.info.audio[0];
        ImGui::TextColored(fl::T.textDim, "%s", (std::string(tr("Entrada: ", "Input: ")) + a.codec + ", " + ChannelText(a.channels) + ", " + std::to_string(a.rate) + " Hz").c_str());
    }
    if (S.soundLayout == 0) fl::ControlNote(fl::T.textDim, tr("El MXF de sonido llevará 8 canales (ISDCF Doc 4); los que sobran van en silencio.", "The sound MXF will carry 8 channels (ISDCF Doc 4); the unused ones are silent."));
    if (S.soundLayout == 1) fl::ControlNote(fl::T.textDim, tr("El MXF de sonido llevará 16 canales, con los traseros en el 11 y el 12 (7.1 DS, ISDCF).", "The sound MXF will carry 16 channels, with the rear surrounds on 11 and 12 (7.1 DS, ISDCF)."));
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_VOLUME, tr("Frecuencia de muestreo", "Sample rate"),
                 tr("48 kHz es lo habitual. 96 kHz está permitido, pero no todos los equipos de sala lo reproducen", "48 kHz is the usual choice. 96 kHz is allowed, but not every cinema server plays it"), rowW);
    {
        static const char* rates[] = {"48 kHz", "96 kHz"};
        fl::Segmented("srate", &S.soundRate96, rates, 2, 200 * s);
    }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_MIXER, tr("Canales", "Channels"),
                 tr("Reparto del sonido decodificado en los canales del DCP", "Routing of the decoded sound into the DCP channels"), rowW);
    const char* presets[] = {tr("Tal cual", "As decoded"), tr("Solo L R", "L R only"), tr("Solo C", "C only"), tr("Intercambiar L / R", "Swap L / R"), tr("L R copiado a surround", "L R + copy to surrounds"), tr("Personalizado", "Custom")};
    int preset = S.audioPreset;
    ImGui::SetNextItemWidth(rowW);
    if (fl::Combo("##apreset", &preset, presets, 6)) {
        S.audioPreset = preset;
        if (preset < 5) for (int i = 0; i < 8; ++i) S.audioMap[i] = kAudioPresets[S.soundLayout][preset][i];
    }
    if (S.audioPreset == 5) {
        static const char* outs51[6] = {"L", "R", "C", "LFE", "Ls", "Rs"};
        static const char* outs71[8] = {"L", "R", "C", "LFE", "Lss", "Rss", "Lrs", "Rrs"};
        const int n = S.soundLayout == 1 ? 8 : 6;
        const float cellW = std::max(rowW * 0.2f, 44 * s);
        for (int i = 0; i < n; ++i) {
            if (i % 4) SameLineIfFits(cellW + ImGui::CalcTextSize("Lrs").x + ImGui::GetStyle().ItemInnerSpacing.x, ImGui::GetStyle().ItemSpacing.x);
            ImGui::SetNextItemWidth(cellW);
            ImGui::PushID(i);
            ImGui::InputInt(S.soundLayout == 1 ? outs71[i] : outs51[i], &S.audioMap[i], 0, 0);
            ImGui::PopID();
            S.audioMap[i] = std::clamp(S.audioMap[i], -1, n - 1);
        }
        ImGui::TextColored(fl::T.textDim, "%s", S.soundLayout == 1
            ? tr("Cada salida toma un canal fuente (0 L, 1 R, 2 C, 3 LFE, 4 Lrs, 5 Rrs, 6 Lss, 7 Rss; -1 = silencio).",
                 "Each output takes a source channel (0 L, 1 R, 2 C, 3 LFE, 4 Lrs, 5 Rrs, 6 Lss, 7 Rss; -1 = silence).")
            : tr("Cada salida toma un canal fuente (0 L … 5 Rs, -1 = silencio).", "Each output takes a source channel (0 L … 5 Rs, -1 = silence)."));
    }
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_MIXER, tr("Matriz con ganancias", "Matrix with gains"),
                 tr("En vez del reparto de arriba, cada canal del DCP (fila) suma los canales de la fuente (columna) con la ganancia en dB de cada celda; -99 = nada",
                    "Instead of the routing above, each DCP channel (row) adds the source channels (column) with the gain in dB of each cell; -99 = none"), 44 * s);
    fl::Toggle("##usematrix", &S.matrix.useMatrix);
    fl::EndRow();
    {   // a source with more than 8 channels: the routing above works on 6 or 8 of them, chosen here
        int inputs = 0;
        for (const StreamInfo& a : S.info.audio) inputs = std::max(inputs, a.channels);
        for (const State::ClipUi& c : S.clips) for (const StreamInfo& a : c.info.audio) inputs = std::max(inputs, a.channels);
        if (inputs > 8) {
            const bool seven = S.soundLayout == 1;
            static const char* bus51[6] = {"L", "R", "C", "LFE", "Ls", "Rs"};
            static const char* bus71[8] = {"L", "R", "C", "LFE", "Lrs", "Rrs", "Lss", "Rss"};
            fl::RowSeparator();
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(fl::T.textDim, "%s", (tr("La fuente tiene ", "The source has ") + std::to_string(inputs) +
                tr(" canales. Elija cuál entra en cada canal del reparto (del 1 en adelante, 0 = silencio).", " channels. Choose which one enters each channel of the routing (1 onwards, 0 = silence).")).c_str());
            ImGui::PopTextWrapPos();
            const float cellW = std::max(rowW * 0.2f, 44 * s);
            for (int i = 0; i < (seven ? 8 : 6); ++i) {
                if (i % 4) SameLineIfFits(cellW + ImGui::CalcTextSize("Lrs").x + ImGui::GetStyle().ItemInnerSpacing.x, ImGui::GetStyle().ItemSpacing.x);
                ImGui::SetNextItemWidth(cellW);
                ImGui::PushID(100 + i);
                int shown = S.audioPick[i] + 1;
                if (ImGui::InputInt(seven ? bus71[i] : bus51[i], &shown, 0, 0)) S.audioPick[i] = std::clamp(shown, 0, inputs) - 1;
                ImGui::PopID();
            }
        }
    }
    if (S.matrix.useMatrix) {
        const bool seven = S.soundLayout == 1;
        const int n = seven ? 8 : 6;
        const char* names51[] = {"L", "R", "C", "LFE", "Ls", "Rs"};
        const char* names71[] = {"L", "R", "C", "LFE", "Lrs", "Rrs", "Lss", "Rss"};
        const char** names = seven ? names71 : names51;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2 * s, ImGui::GetStyle().FramePadding.y));   // narrow cells
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(2 * s, ImGui::GetStyle().CellPadding.y));
        ImGui::PushFont(fl::fontSmall);
        // as many source columns per table as hold "-99" whole; the rest go in the next table below
        const float headW = std::max(ImGui::CalcTextSize("Lrs").x, ImGui::CalcTextSize("DCP").x) + 6 * s;
        const float cellW = ImGui::CalcTextSize("-99").x + 12 * s;
        const int per = std::clamp((int)((ImGui::GetContentRegionAvail().x - headW) / cellW), 1, n);
        for (int first = 0; first < n; first += per) {
            ImGui::PushID(first);
            if (ImGui::BeginTable("##matrix", per + 1, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, headW);
                for (int k = 0; k < per; ++k) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextColored(fl::T.textFaint, "DCP");
                for (int k = first; k < std::min(first + per, n); ++k) { ImGui::TableNextColumn(); ImGui::TextUnformatted(names[k]); }
                for (int c = 0; c < n; ++c) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn(); ImGui::TextUnformatted(names[c]);
                    for (int k = first; k < std::min(first + per, n); ++k) {
                        ImGui::TableNextColumn();
                        ImGui::PushID(c * 8 + k);
                        ImGui::SetNextItemWidth(-1);
                        ImGui::InputFloat("##cell", &S.matrix.matrix[c][k], 0, 0, "%.0f");
                        S.matrix.matrix[c][k] = std::clamp(S.matrix.matrix[c][k], -99.0f, 20.0f);
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            ImGui::PopID();
        }
        ImGui::PopFont();
        ImGui::PopStyleVar(2);
    }
    fl::RowSeparator();
    fl::BeginRow(ICON_MIXER, tr("Upmix", "Upmix"),
                 tr("Fuente mono o estéreo. Matriz: centro, surround y LFE. Mid-side: la parte común al centro. Por bandas: voces al centro y agudos al surround. Surround con retardo: la diferencia entre lados, 20 ms tarde. Escúchelo antes de entregar.",
                    "Mono or stereo source. Matrix: centre, surrounds and LFE. Mid-side: the shared part to the centre. By bands: voices to the centre, highs to the surrounds. Delayed surround: the difference between sides, 20 ms late. Listen to it before delivering."), 260 * s);
    {
        const char* up[] = {tr("No", "Off"), tr("Matriz", "Matrix"), "Mid-side", tr("Por bandas", "By bands"), tr("Surround con retardo", "Delayed surround"), tr("LtRt lógico", "LtRt logic"), "FreeSurround"};
        ImGui::SetNextItemWidth(260 * s);
        fl::Combo("##upmix", &S.upmix, up, 7);
    }
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Archivos de audio por canal (stems)", "Audio files per channel (stems)"));
    fl::BeginCard("stems");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Mezcla archivos de audio sueltos, por ejemplo un WAV mono por canal de un 5.1, en canales del DCP. Se suman a lo que ya sale de la pista elegida (ponga el reparto de canales en «Solo…» o desactive el que no quiera). Aquí se añaden también las pistas de accesibilidad: HI (refuerzo para sordera) y VI-N (audiodescripción).",
                                               "Mixes separate audio files, for example one mono WAV per channel of a 5.1, into DCP channels. They are added to what the chosen track already gives (set the channel routing so the track does not fill that channel). The accessibility tracks are added here too: HI (hearing impaired) and VI-N (audio description)."));
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(busy);
    int delStem = -1;
    for (size_t i = 0; i < S.stems.size(); ++i) {
        ImGui::PushID((int)i + 15000);
        {
            const std::string before = S.stems[i].path;
            PathField("stem", S.stems[i].path, sizeof(S.stems[i].path), rowW * 1.2f, [](std::string& p) { return BrowseAnyFile(p); });
            if (before != S.stems[i].path) {   // the channel from the end of the name (Film_Ls.wav), as DCP-o-matic does
                std::string n = S.stems[i].path;
                n = n.substr(0, n.find_last_of('.'));
                for (char& c : n) c = (char)tolower((unsigned char)c);
                const std::pair<const char*, int> tags[] = {{"lfe", 3}, {"lrs", kDcpLrs}, {"rrs", kDcpRrs}, {"lss", 4}, {"rss", 5}, {"ls", 4}, {"rs", 5},
                                                            {"hi", kDcpHi}, {"vin", kDcpVi}, {"l", 0}, {"r", 1}, {"c", 2}};
                for (const auto& tg : tags) {
                    const std::string t = tg.first;
                    if (n.size() > t.size() && n.compare(n.size() - t.size(), t.size(), t) == 0 && std::strchr("-_. ", n[n.size() - t.size() - 1])) { S.stems[i].ch = tg.second; break; }
                }
            }
        }
        {
            const int ids[] = {0, 1, 2, 3, 4, 5, kDcpHi, kDcpVi, kDcpLrs, kDcpRrs};
            const std::vector<std::string> names = {"L", "R", "C", "LFE", S.soundLayout == 1 ? "Lss" : "Ls", S.soundLayout == 1 ? "Rss" : "Rs",
                                                    tr("HI (sordera)", "HI (hearing)"), tr("VI-N (audiodescripción)", "VI-N (audio description)"), tr("Lrs (7.1)", "Lrs (7.1)"), "Rrs (7.1)"};
            const int count = S.soundLayout == 1 ? 10 : 8;
            int sel = 0;
            for (int k = 0; k < count; ++k) if (ids[k] == S.stems[i].ch) sel = k;
            StringCombo("##sch", &sel, std::vector<std::string>(names.begin(), names.begin() + count), rowW * 0.55f);
            S.stems[i].ch = ids[sel];
        }
        ImGui::SameLine(); ImGui::SetNextItemWidth(std::max(rowW * 0.3f, ImGui::CalcTextSize("-00.0 dB").x + 24 * s)); ImGui::InputFloat("##sg", &S.stems[i].gain, 0, 0, "%.1f dB");
        ImGui::SameLine(); if (fl::SubtleButton((std::string(ICON_DELETE) + "##sd").c_str(), ImVec2(44 * s, 0))) delStem = (int)i;
        ImGui::PopID();
    }
    if (delStem >= 0) S.stems.erase(S.stems.begin() + delStem);
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir archivo de audio", "Add audio file") + "##addstem").c_str(), ImVec2(260 * s, 0))) S.stems.push_back({});
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Lengua de signos (canal 15)", "Sign language (channel 15)"));
    fl::BeginCard("signlang");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_VIDEO, tr("Vídeo del intérprete", "Interpreter video"),
                 tr("Se codifica en VP9 480x640 a 24 fps dentro del canal 15 (ISDCF Doc 13). Debe empezar con la película y durar lo mismo. La sala necesita un decodificador para mostrarlo.",
                    "Encoded as VP9 480x640 at 24 fps into channel 15 (ISDCF Doc 13). It must start with the film and last as long. The cinema needs a decoder to show it."), rowW);
    PathField("signvid", S.signVideo, sizeof(S.signVideo), rowW, [](std::string& p) { return BrowseInputFile(p); });
    if (S.signVideo[0]) {
        CodeField("##signlang", S.signLang, sizeof(S.signLang), 130 * s, kSignLanguages, "ssp");
        ImGui::SameLine();
        ImGui::TextColored(fl::T.textDim, "%s", tr("Lengua de signos: ssp española, aed argentina, ase estadounidense, bfi británica", "Sign language: ssp Spanish, aed Argentine, ase American, bfi British"));
        if (S.standard == 1) fl::ControlNote(fl::T.warning, tr("Necesita un DCP SMPTE.", "Needs a SMPTE DCP."));
    }
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Nivel y sincronía", "Level and sync"));
    fl::BeginCard("snd2");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_VOLUME, tr("Ganancia y retardo", "Gain and delay"),
                 tr("Ganancia en dB y retardo del sonido en ms (negativo = adelanta)", "Gain in dB and sound delay in ms (negative = earlier)"), rowW);
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##gain", &S.gain, 0.5f, 3.0f, "%.1f dB");
    if (HalfWidth(rowW) < rowW) ImGui::SameLine();
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##delay", &S.delay, 10.0f, 100.0f, "%.0f ms");
    S.gain = std::clamp(S.gain, -40.0f, 20.0f);
    S.delay = std::clamp(S.delay, -5000.0f, 5000.0f);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_VOLUME, tr("Calculadora de fader (CP650 / CP750)", "Fader calculator (CP650 / CP750)"),
                 tr("Quiero reproducirlo con el fader en el primer valor, pero solo suena bien en el segundo", "I want to play it at the first fader value, but it only sounds right at the second"), rowW);
    {
        auto db = [](float f) { return f <= 4.0f ? (f - 4.0f) * 20.0f : (f - 4.0f) * 10.0f / 3.0f; };
        const float change = db(S.faderGood) - db(S.faderWant);
        ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputFloat("##fw", &S.faderWant, 0, 0, "%.1f");
        ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.2f); ImGui::InputFloat("##fg", &S.faderGood, 0, 0, "%.1f");
        S.faderWant = std::clamp(S.faderWant, 0.0f, 10.0f); S.faderGood = std::clamp(S.faderGood, 0.0f, 10.0f);
        ImGui::SameLine(); ImGui::TextColored(fl::T.textDim, "%+.1f dB", change);
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(tr("Aplicar", "Apply")) + "##fader").c_str(), ImVec2(100 * s, 0))) { S.gain = std::clamp(S.gain + change, -40.0f, 20.0f); S.faderGood = S.faderWant; }
    }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_CHART, tr("Medir sonido", "Measure sound"),
                 tr("Sonoridad integrada (LUFS) y pico del archivo; calcula la ganancia hasta el objetivo",
                    "Integrated loudness (LUFS) and peak of the file; computes the gain to the target"), rowW);
    ImGui::SetNextItemWidth(FieldW(rowW * 0.3f, "-00.0 LUFS"));
    ImGui::InputFloat("##target", &S.target, 0.0f, 0.0f, "%.1f LUFS");
    ImGui::SameLine();
    if (S.toolBusy && S.toolKind == 1) {
        if (fl::SubtleButton((std::string(tr("Cancelar", "Cancel")) + "##meascancel").c_str(), ImVec2(110 * s, 0))) S.toolCancel = true;
        ImGui::ProgressBar(S.toolPct / 100.0f, ImVec2(rowW, 0));
    } else {
        ImGui::BeginDisabled(S.toolBusy || !S.input[0]);
        if (fl::SubtleButton((std::string(tr("Medir", "Measure")) + "##meas").c_str(), ImVec2(110 * s, 0))) StartAnalysis(S.input, S.target);
        ImGui::EndDisabled();
    }
    {
        std::lock_guard<std::mutex> lock(S.toolMutex);
        if (!S.analysisText.empty()) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(fl::T.textDim, "%s", S.analysisText.c_str());
            ImGui::PopTextWrapPos();
        }
        if (!S.levelPeak.empty()) {
            const ImVec2 size(rowW, 54 * s);
            ImGui::PlotLines("##lvpeak", S.levelPeak.data(), (int)S.levelPeak.size(), 0, tr("Pico (dBFS)", "Peak (dBFS)"), -60.0f, 0.0f, size);
            ImGui::PlotLines("##lvrms", S.levelRms.data(), (int)S.levelRms.size(), 0, "RMS (dBFS)", -60.0f, 0.0f, size);
        }
    }
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();
    DrawLevelCard(rowW, busy);
    DrawWaveformCard(rowW, busy);
}

void DrawTabSubtitles(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Origen de los subtítulos", "Subtitle source"));
    fl::BeginCard("subsrc");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_EDIT, tr("Subtítulos", "Subtitles"),
                 tr("Un archivo de texto (SRT, VTT, ASS) o una pista de texto incluida en el vídeo (SRT, ASS, mov_text, WebVTT)",
                    "A text file (SRT, VTT, ASS) or a text track inside the video (SRT, ASS, mov_text, WebVTT)"), rowW);
    const char* modes[] = {tr("Ninguno", "None"), tr("Archivo", "File"), tr("Pista del vídeo", "Video track")};
    fl::Segmented("submode", &S.subMode, modes, 3, rowW);
    fl::EndRow();
    if (S.subMode == 1) {
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Archivo", "File"), tr("Con el tiempo del vídeo fuente", "Timed to the source video"), rowW);
        PathField("srt", S.subtitle, sizeof(S.subtitle), rowW, [](std::string& p) { return BrowseSubtitle(p); });
        fl::EndRow();
        {   // a DVD pair may carry several languages: which one is burned
            static std::string read;
            static std::vector<StreamInfo> tracks;
            if (S.idxTrackOf != S.subtitle) { S.idxTrack = -1; S.idxTrackOf = S.subtitle; }   // another file
            if (read != S.subtitle) {
                read = S.subtitle;
                tracks.clear();
                MediaInfo mi;
                std::string e;
                if (IsBitmapSubtitleFile(read) && ProbeMedia(read.substr(0, read.find_last_of('.')) + (read.substr(read.find_last_of('.') + 1) == "sup" ? ".sup" : ".idx"), mi, e)) tracks = mi.subtitles;
            }
            if (tracks.size() > 1) {
                std::vector<std::string> items{tr("Según el idioma del subtítulo", "By the subtitle language")};
                int chosen = 0;
                for (size_t k = 0; k < tracks.size(); ++k) {
                    items.push_back(TrackLabel(tracks[k], false));
                    if (tracks[k].index == S.idxTrack) chosen = (int)k + 1;
                }
                fl::RowSeparator();
                fl::BeginRow(ICON_FONT, tr("Pista del archivo", "Track in the file"), tr("El .idx trae varios idiomas", "The .idx holds several languages"), rowW);
                if (StringCombo("##idxtrack", &chosen, items, rowW)) S.idxTrack = chosen > 0 ? tracks[(size_t)chosen - 1].index : -1;
                fl::EndRow();
            }
        }
    } else if (S.subMode == 2) {
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Pista", "Track"), tr("Pista de subtítulos del archivo principal", "Subtitle track of the main file"), rowW);
        if (S.info.subtitles.empty()) {
            ImGui::TextColored(fl::T.warning, "%s", tr("El archivo no tiene pistas de subtítulos.", "The file has no subtitle tracks."));
        } else {
            std::vector<std::string> items;
            for (const StreamInfo& a : S.info.subtitles) items.push_back(TrackLabel(a, false));
            if (S.subTrack >= (int)items.size()) S.subTrack = 0;
            StringCombo("##utrack", &S.subTrack, items, rowW);
            if (S.info.subtitles[(size_t)S.subTrack].bitmap)
                ImGui::TextColored(fl::T.warning, "%s", tr("Pista de imágenes (PGS / DVD): solo se puede usar con «Grabar en la imagen».", "Picture track (PGS / DVD): it can only be used with “Burn into the picture”."));
        }
        fl::EndRow();
    }
    fl::RowSeparator();
    fl::BeginRow(ICON_FONT, tr("Grabar en la imagen", "Burn into the picture"),
                 tr("Dibuja los subtítulos con libass dentro de la imagen en vez de escribir un subtítulo de DCP (no se pueden apagar en la sala). Útil si la sala no admite subtítulos.", "Draws the subtitles with libass into the picture instead of writing a DCP subtitle (the cinema cannot turn them off). Useful if the cinema cannot show subtitles."), 44 * s);
    fl::Toggle("##burn", &S.burn);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Otros idiomas de subtítulos", "Further subtitle languages"));
    fl::BeginCard("subextra");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Cada composición DCP lleva una sola pista de subtítulos (SMPTE 429-7). Por cada idioma que añada aquí, sin límite, se crea junto al DCP principal una versión (VF) que reutiliza su imagen y sonido e incluye las pistas de closed captions: entregue el principal y sus versiones. Los tiempos son los del archivo principal.",
                                               "A DCP composition carries a single subtitle track (SMPTE 429-7). For each language added here, with no limit, a version file (VF) is written next to the main DCP, reusing its picture and sound and including the closed caption tracks: deliver the main DCP and its versions. Times are those of the main file."));
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(busy);
    {
        int del = -1;
        for (size_t i = 0; i < S.subExtra.size(); ++i) {
            ImGui::PushID((int)i);
            State::SubExtraUi& x = S.subExtra[i];
            CodeField("##xl", x.lang, sizeof(x.lang), 110 * s, kLanguages, "es");
            ImGui::SameLine();
            PathField("xsub", x.path, sizeof(x.path), rowW, [](std::string& p) { return BrowseSubtitle(p); });
            ImGui::SetNextItemWidth(110 * s);
            ImGui::InputFloat("##xo", &x.offset, 0, 0, "%.2f s");
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(ICON_DELETE) + "##xd").c_str(), ImVec2(44 * s, 0))) del = (int)i;
            ImGui::PopID();
        }
        if (del >= 0) S.subExtra.erase(S.subExtra.begin() + del);
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir idioma", "Add language") + "##addx").c_str(), ImVec2(220 * s, 0))) S.subExtra.push_back({});
    }
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Closed captions (subtítulos para personas sordas)", "Closed captions (for deaf and hard-of-hearing audiences)"));
    fl::BeginCard("ccsrc");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_EDIT, tr("Origen", "Source"),
                 tr("Pista de texto aparte (SMPTE 429-12): la sala la muestra en un dispositivo personal, no sobre la imagen. Mismo formato de archivo o pista que los subtítulos.",
                    "A separate text track (SMPTE 429-12): the cinema shows it on a personal device, not over the picture. Same file formats or tracks as subtitles."), rowW);
    const char* ccModes[] = {tr("Ninguno", "None"), tr("Archivo", "File"), tr("Pista del vídeo", "Video track")};
    fl::Segmented("ccmode", &S.ccMode, ccModes, 3, rowW);
    fl::EndRow();
    if (S.ccMode == 1) {
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Archivo", "File"), tr("SRT, VTT o ASS con el tiempo del vídeo fuente", "SRT, VTT or ASS timed to the source video"), rowW);
        PathField("cc", S.cc, sizeof(S.cc), rowW, [](std::string& p) { return BrowseSubtitle(p); });
        fl::EndRow();
    } else if (S.ccMode == 2) {
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Pista", "Track"), tr("Pista de texto del archivo principal", "Text track of the main file"), rowW);
        if (S.info.subtitles.empty()) ImGui::TextColored(fl::T.warning, "%s", tr("El archivo no tiene pistas de subtítulos.", "The file has no subtitle tracks."));
        else {
            std::vector<std::string> items;
            for (const StreamInfo& a : S.info.subtitles) items.push_back(TrackLabel(a, false));
            if (S.ccTrack >= (int)items.size()) S.ccTrack = 0;
            StringCombo("##cctrack", &S.ccTrack, items, rowW);
        }
        fl::EndRow();
    }
    if (S.ccMode != 0) {
        fl::RowSeparator();
        fl::BeginRow(ICON_GLOBE, tr("Idioma", "Language"), tr("Etiqueta (en, es, fr-CA...)", "Tag (en, es, fr-CA...)"), rowW);
        CodeField("##cclang", S.ccLang, sizeof(S.ccLang), rowW * 0.4f, kLanguages, "en");
        fl::EndRow();
    }
    fl::RowSeparator();
    ImGui::TextColored(fl::T.textDim, "%s", tr("Otras pistas de closed captions (mismo CPL, archivo de texto, idioma)", "Further closed caption tracks (same CPL, text file, language)"));
    {
        int delCc = -1;
        for (size_t i = 0; i < S.ccExtra.size(); ++i) {
            ImGui::PushID((int)i + 7000);
            State::SubExtraUi& x = S.ccExtra[i];
            CodeField("##cl", x.lang, sizeof(x.lang), 110 * s, kLanguages, "es");
            ImGui::SameLine();
            PathField("xcc", x.path, sizeof(x.path), rowW, [](std::string& p) { return BrowseSubtitle(p); });
            ImGui::SetNextItemWidth(110 * s);
            ImGui::InputFloat("##cof", &x.offset, 0, 0, "%.2f s");
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(ICON_DELETE) + "##cd").c_str(), ImVec2(44 * s, 0))) delCc = (int)i;
            ImGui::PopID();
        }
        if (delCc >= 0) S.ccExtra.erase(S.ccExtra.begin() + delCc);
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir pista", "Add track") + "##addcc").c_str(), ImVec2(220 * s, 0))) S.ccExtra.push_back({});
    }
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Subtítulos ya presentes en el vídeo", "Subtitles already in the video"));
    fl::BeginCard("subburned");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_GLOBE, tr("Idioma de los subtítulos ya dibujados", "Language of the subtitles already drawn"),
                 tr("Solo si el vídeo de origen ya trae subtítulos pintados en la imagen. No añade ni quita nada: solo lo anota en el nombre ISDCF, en minúsculas. Vacío = la imagen no trae ninguno.",
                    "Only when the source video already has subtitles painted into the picture. It adds and removes nothing: it is only noted in the ISDCF name, in lower case. Empty = there are none."), rowW);
    CodeField("##burnedlang", S.burnedLang, sizeof(S.burnedLang), rowW * 0.4f, kLanguages);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Estilo de subtítulos", "Subtitle style"));
    fl::BeginCard("substyle");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_FONT, tr("Texto", "Text"), tr("Tamaño (pt), color y cursiva", "Size (pt), colour and italic"), rowW);
    ImGui::SetNextItemWidth(std::max(rowW * 0.5f, 150 * s));
    ImGui::InputInt("##subsize", &S.subSize, 2, 6);
    S.subSize = std::clamp(S.subSize, 12, 120);
    ImGui::SameLine();
    ImGui::ColorEdit3("##subcol", S.subColor, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    tips::Offer("##subcol");
    ImGui::SameLine();
    fl::Check(tr("Cursiva", "Italic"), &S.subItalic);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_EDIT, tr("Efecto", "Effect"), tr("Borde o sombra, y su color", "Border or shadow, and its colour"), rowW);
    const char* effects[] = {tr("Ninguno", "None"), tr("Borde", "Border"), tr("Sombra", "Shadow")};
    ImGui::SetNextItemWidth(rowW * 0.6f);
    fl::Combo("##subeff", &S.subEffect, effects, 3);
    ImGui::SameLine();
    ImGui::BeginDisabled(S.subEffect == 0);
    ImGui::ColorEdit3("##subefc", S.subEffectColor, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    tips::Offer("##subefc");
    ImGui::EndDisabled();
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Posición", "Position"),
                 tr("Alineación, distancia al borde (% de la altura) y ajuste de sincronía (s)", "Alignment, distance from the edge (% of the height) and sync offset (s)"), rowW);
    const char* valigns[] = {tr("Abajo", "Bottom"), tr("Arriba", "Top"), tr("Medio", "Middle")};
    const char* haligns[] = {tr("Izquierda", "Left"), tr("Centro", "Centre"), tr("Derecha", "Right")};
    ImGui::SetNextItemWidth(rowW * 0.46f);
    fl::Combo("##subv", &S.subValign, valigns, 3);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.46f);
    if (fl::Combo("##subh", &S.subHalign, haligns, 3)) {   // a side alignment needs a margin; the centre does not
        if (S.subHalign != 1 && S.subHPos == 0.0f) S.subHPos = 8.0f;
        else if (S.subHalign == 1 && S.subHPos == 8.0f) S.subHPos = 0.0f;
    }
    ImGui::SetNextItemWidth(rowW * 0.46f);
    ImGui::InputFloat("##subpos", &S.subPos, 0, 0, "%.1f %%");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.46f);
    ImGui::InputFloat("##suboff", &S.subOffset, 0, 0, "%.2f s");
    S.subPos = std::clamp(S.subPos, S.subValign == 2 ? -45.0f : 0.0f, 80.0f);
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Ajuste fino", "Fine tuning"),
                 tr("Desplazamiento horizontal (%), interlineado (%) y anchura de la letra (%; la vista previa no muestra la anchura)",
                    "Horizontal offset (%), line spacing (%) and letter width (%; the preview does not show the width)"), rowW);
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##subhpos", &S.subHPos, 0, 0, "H %.1f %%");
    if (HalfWidth(rowW) < rowW) ImGui::SameLine();
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##subspc", &S.subSpacing, 0, 0, tr("alto %.0f %%", "line %.0f %%"));
    ImGui::SetNextItemWidth(HalfWidth(rowW));
    ImGui::InputFloat("##substr", &S.subStretch, 0, 0, tr("ancho %.0f %%", "width %.0f %%"));
    S.subHPos = std::clamp(S.subHPos, -45.0f, 45.0f);
    S.subSpacing = std::clamp(S.subSpacing, 50.0f, 300.0f);
    S.subStretch = std::clamp(S.subStretch, 50.0f, 200.0f);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_TIMER, tr("Fundidos", "Fades"), tr("Entrada y salida de cada subtítulo, en segundos", "Fade in and fade out of every subtitle, in seconds"), rowW);
    ImGui::SetNextItemWidth(std::max(rowW * 0.3f, 100 * s));
    ImGui::InputFloat("##subfi", &S.subFadeIn, 0, 0, "%.2f s");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(rowW * 0.3f, 100 * s));
    ImGui::InputFloat("##subfo", &S.subFadeOut, 0, 0, "%.2f s");
    S.subFadeIn = std::clamp(S.subFadeIn, 0.0f, 3.0f);
    S.subFadeOut = std::clamp(S.subFadeOut, 0.0f, 3.0f);
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_FONT, tr("Fuente instalada", "Installed font"), tr("Liberation Sans va incluida y es libre (SIL OFL). También puede elegir una fuente TrueType de Windows por su nombre.", "Liberation Sans is included and free (SIL OFL). You can also pick a TrueType font of Windows by name."), rowW);
    {
        static std::vector<std::string> fams;
        if (fams.empty()) fams = SystemFontFamilies();
        static int famSel = -1;
        if (!S.subFont[0]) famSel = -1;   // no file chosen: the included font
        std::vector<std::string> items{S.subFont[0] && famSel < 0 ? tr("(archivo propio)", "(your own file)")
                                                                  : tr("Liberation Sans (incluida)", "Liberation Sans (included)")};
        for (const std::string& f : fams) items.push_back(f);
        int sel = famSel + 1;
        if (StringCombo("##subfam", &sel, items, rowW) && sel == 0) { S.subFont[0] = 0; famSel = -1; }
        else if (sel > 0 && sel != famSel + 1) {
            famSel = sel - 1;
            const std::string file = FontFileForFamily(fams[(size_t)famSel]);
            if (!file.empty()) CopyTo(S.subFont, sizeof(S.subFont), file);
        }
    }
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_GLOBE, tr("Idioma de los subtítulos", "Language of the subtitles"),
                 tr("Etiqueta que se escribe en el DCP y en su nombre. No cambia la imagen ni cómo se proyecta. Sirve cualquier etiqueta RFC 5646.",
                    "Tag written into the DCP and its name. It does not change the picture or how it is projected. Any RFC 5646 tag works."), rowW);
    CodeField("##sublang", S.subLang, sizeof(S.subLang), rowW * 0.4f, kLanguages, "en");
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_GLOBE, tr("Más idiomas en la misma pista", "More languages in the same track"),
                 tr("Solo si cada subtítulo muestra varios idiomas a la vez (bilingüe): escríbalos separados por espacios. Se declaran todos en el DCP y en su nombre, con el principal primero. Para proyectar un idioma cada vez, use «Otros idiomas de subtítulos».",
                    "Only if each subtitle shows several languages at once (bilingual): type them separated by spaces. All are declared in the DCP and its name, the main one first. To show one language at a time, use \"Further subtitle languages\"."), rowW);
    CodeField("##sublangmore", S.subLangMore, sizeof(S.subLangMore), rowW * 0.4f, kLanguages, "");
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_FONT, tr("Archivo de fuente propio", "Your own font file"),
                 tr("TTF u OTF que se incrusta en el DCP. Vacío = Liberation Sans, incluida.", "TTF or OTF embedded in the DCP. Empty = Liberation Sans, included."), rowW);
    ImGui::SetNextItemWidth(rowW - 104 * s);
    ImGui::InputText("##subfont", S.subFont, sizeof(S.subFont));
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##subfontb").c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (BrowseFont(p)) CopyTo(S.subFont, sizeof(S.subFont), p);
    }
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();


    // ---- style preview ----
    fl::Section(tr("Vista previa del estilo", "Style preview"));
    fl::BeginCard("subprev");
    {
        static int mode = 0, ground = 1;
        static float zoom = 0.75f;
        static SubPicture picture;
        const char* modes[] = {tr("Encuadre del DCP", "DCP frame"), tr("Texto grande", "Large text")};
        fl::Segmented("subprevmode", &mode, modes, 2, std::min(420.0f * s, ImGui::GetContentRegionAvail().x));
        const char* grounds[] = {tr("Negro", "Black"), tr("Gris", "Grey"), tr("Claro", "Light"), tr("Blanco", "White"), tr("Verde", "Green"), tr("Degradado", "Gradient")};
        fl::Segmented("subprevbg", &ground, grounds, 6, std::min(620.0f * s, ImGui::GetContentRegionAvail().x));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(fl::T.textDim, "%s", tr("Tamaño del marco", "Frame size"));
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, (ImGui::GetFrameHeight() - 18 * s) * 0.5f));
        fl::SeekBar("##subprevzoom", &zoom, 0.35f, 1.0f, std::min(260.0f * s, ImGui::GetContentRegionAvail().x));

        int cw = 0, ch = 0;
        ContainerCanvas(S.resolution == 1, S.container, cw, ch);
        const float avail = ImGui::GetContentRegionAvail().x, w = std::floor(avail * zoom), h = std::floor(w * (float)ch / (float)std::max(1, cw));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((avail - w) * 0.5f));   // centred
        const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + w, p0.y + h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        static const ImU32 fill[] = {IM_COL32(0, 0, 0, 255), IM_COL32(72, 72, 72, 255), IM_COL32(170, 170, 170, 255), IM_COL32(255, 255, 255, 255), IM_COL32(40, 120, 70, 255)};
        if (ground == 5) dl->AddRectFilledMultiColor(p0, p1, IM_COL32(10, 20, 60, 255), IM_COL32(230, 140, 60, 255), IM_COL32(250, 240, 200, 255), IM_COL32(20, 20, 20, 255));
        else dl->AddRectFilled(p0, p1, fill[ground]);
        dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(fl::T.stroke));
        const std::string text = tr("Texto de ejemplo\nsegunda línea", "Sample text\nsecond line");
        const size_t cut = text.find('\n');
        SubCue q;
        q.in = 0;
        q.out = 1;
        const SubtitleStyle st = BuildJob().subStyle;
        for (int i = 0; i < 2; ++i) {
            SubLine l;
            l.text = i == 0 ? text.substr(0, cut) : text.substr(cut + 1);
            l.valign = st.valign;
            l.halign = st.halign;
            l.hpos = st.hPosition;
            l.vpos = SubtitleLinePos(st, i, 2);
            l.size = st.size;
            l.rgb = st.rgb;
            l.effect = st.effect;
            l.effectRgb = st.effectRgb;
            if (mode == 1) {   // the two lines filling the frame, to look at the letters
                l.valign = 2;
                l.halign = 1;
                l.hpos = 0;
                l.vpos = i == 0 ? -14.0 : 14.0;
                l.size = 170;
            }
            q.lines.push_back(l);
        }
        DrawFontCues(picture, dl, p0, p1, 0, {q}, mode == 1);
        ImGui::Dummy(ImVec2(w, h));
    }
    fl::EndCard();
}

void DrawTabReels(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Bobinas", "Reels"));
    fl::BeginCard("reels");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_CUT, tr("Dividir en bobinas", "Split into reels"),
                 tr("Cada bobina lleva sus propios MXF de imagen, sonido y subtítulos", "Each reel has its own picture, sound and subtitle MXF files"), rowW);
    const char* modes[] = {tr("Una sola", "One reel"), tr("Cada N s", "Every N s"), tr("En cortes", "At cuts")};
    fl::Segmented("reelmode", &S.reelMode, modes, 3, rowW);
    fl::EndRow();
    if (S.reelMode == 1) {
        fl::RowSeparator();
        fl::BeginRow(ICON_TIMER, tr("Duración de cada bobina", "Length of each reel"), tr("Segundos (típico: 1200 = 20 minutos)", "Seconds (typical: 1200 = 20 minutes)"), rowW);
        ImGui::SetNextItemWidth(rowW * 0.46f);
        ImGui::InputFloat("##reel", &S.reelSec, 60.0f, 600.0f, "%.0f s");
        S.reelSec = std::max(0.0f, S.reelSec);
        fl::EndRow();
    } else if (S.reelMode == 2) {
        fl::RowSeparator();
        fl::BeginRow(ICON_TIMER, tr("Puntos de corte", "Cut points"),
                     tr("Segundos del DCP en los que empieza una bobina nueva, separados por comas (por ejemplo 600, 1500)",
                        "DCP seconds where a new reel starts, separated by commas (for example 600, 1500)"), rowW);
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##cuts", S.reelCuts, sizeof(S.reelCuts));
        const double head = tl::HeadTime();
        ImGui::BeginDisabled(head <= 0.0);
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Usar posición actual del cabezal", "Use the playhead position") + " (" + Timecode((int64_t)std::llround(head * JobFps()), JobFps()) + ")##cuthead").c_str())) {
            char b[32];
            std::snprintf(b, sizeof(b), "%s%.3f", S.reelCuts[0] ? ", " : "", head);
            if (std::strlen(S.reelCuts) + std::strlen(b) < sizeof(S.reelCuts)) strcat_s(S.reelCuts, sizeof(S.reelCuts), b);
        }
        ImGui::EndDisabled();
        fl::EndRow();
    }
    fl::RowSeparator();
    fl::BeginRow(ICON_VIDEO, tr("Cortes automáticos", "Automatic cuts"),
                 tr("Empieza una bobina en cada clip del programa o en cada capítulo del archivo principal", "Start a reel at every clip of the programme or every chapter of the main file"), rowW);
    ImGui::BeginDisabled(S.clips.empty());
    fl::Check(tr("En cada clip", "At every clip"), &S.reelAtClips);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(S.info.chapters.empty());
    fl::Check(tr("En cada capítulo", "At every chapter"), &S.reelAtChapters);
    ImGui::EndDisabled();
    if (!S.info.chapters.empty()) ImGui::TextColored(fl::T.textDim, "%d %s", (int)S.info.chapters.size(), tr("capítulo(s) en el archivo", "chapter(s) in the file"));
    if (S.clips.empty()) fl::ControlNote(fl::T.textDim, tr("«En cada clip» se activa al añadir más clips al programa (Origen).", "“At every clip” is enabled once more clips are added to the programme (Source)."));
    if (S.info.chapters.empty()) fl::ControlNote(fl::T.textDim, tr("«En cada capítulo» necesita un archivo con capítulos; este no tiene.", "“At every chapter” needs a file with chapters; this one has none."));
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Marcadores del CPL", "CPL markers"));
    fl::BeginCard("markers");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Solo SMPTE. FFOC y LFOC se añaden siempre. Añada créditos, intermedio, etc. con su tiempo en segundos del DCP.",
                                               "SMPTE only. FFOC and LFOC are always added. Add credits, intermission, etc. at their time in DCP seconds."));
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(busy);
    const char* names[] = {tr("FFTC — inicio de títulos", "FFTC — first frame of title credits"), tr("LFTC — fin de títulos", "LFTC — last frame of title credits"),
                           tr("FFOI — inicio de intermedio", "FFOI — first frame of intermission"), tr("LFOI — fin de intermedio", "LFOI — last frame of intermission"),
                           tr("FFEC — inicio de créditos finales", "FFEC — first frame of end credits"), tr("LFEC — fin de créditos finales", "LFEC — last frame of end credits"),
                           tr("FFMC — inicio de créditos móviles", "FFMC — first frame of moving credits"), tr("LFMC — fin de créditos móviles", "LFMC — last frame of moving credits"),
                           tr("FFOC — primer fotograma del contenido", "FFOC — first frame of content"), tr("LFOC — último fotograma del contenido", "LFOC — last frame of content")};
    int del = -1;
    for (size_t i = 0; i < S.markers.size(); ++i) {
        ImGui::PushID((int)i + 9000);
        ImGui::SetNextItemWidth(rowW * 0.62f);
        fl::Combo("##mk", &S.markers[i].kind, names, 10);
        SameLineIfFits(std::max(rowW * 0.26f, 110 * s), ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(std::max(rowW * 0.26f, 110 * s));
        ImGui::InputFloat("##mt", &S.markers[i].sec, 0, 0, "%.2f s");
        S.markers[i].sec = std::max(0.0f, S.markers[i].sec);
        SameLineIfFits(44 * s, ImGui::GetStyle().ItemSpacing.x);
        if (fl::SubtleButton((std::string("\xEE\x9F\x81") + "##mkhead").c_str(), ImVec2(44 * s, 0))) S.markers[i].sec = (float)tl::HeadTime();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Usar posición actual del cabezal", "Use the playhead position"));
        SameLineIfFits(220 * s, ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(std::min(220 * s, ImGui::GetContentRegionAvail().x));
        ImGui::InputTextWithHint("##mn", tr("anotación (opcional)", "annotation (optional)"), S.markers[i].note, sizeof(S.markers[i].note));
        SameLineIfFits(44 * s, ImGui::GetStyle().ItemSpacing.x);
        if (fl::SubtleButton((std::string(ICON_DELETE) + "##mkdel").c_str(), ImVec2(44 * s, 0))) del = (int)i;
        ImGui::PopID();
    }
    if (del >= 0) S.markers.erase(S.markers.begin() + del);
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir marcador", "Add marker") + "##addmk").c_str(), ImVec2(200 * s, 0))) S.markers.push_back({0, 0.0f});
    ImGui::SameLine();
    if (fl::SubtleButton((std::string("\xEE\x9F\x81  ") + tr("Marcador en la posición del cabezal", "Marker at the playhead") + "##addmkhead").c_str())) S.markers.push_back({0, (float)tl::HeadTime()});
    ImGui::EndDisabled();
    fl::EndCard();
}


void DrawScaleColourCards(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Fundidos y velocidad de bits", "Fades and bit rate"));
    fl::BeginCard("fades");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_TIMER, tr("Fundidos", "Fades"), tr("Entrada desde negro y salida a negro, en segundos (imagen y sonido). 0 = sin fundido.", "Fade in from black and out to black, in seconds (picture and sound). 0 = none."), rowW);
    ImGui::SetNextItemWidth(FieldW(rowW * 0.46f, "00.00 s out")); ImGui::InputFloat("##fin", &S.fadeIn, 0, 0, "%.2f s in");
    SameLineIfFits(FieldW(rowW * 0.46f, "00.00 s out"), ImGui::GetStyle().ItemSpacing.x); ImGui::SetNextItemWidth(FieldW(rowW * 0.46f, "00.00 s out")); ImGui::InputFloat("##fout", &S.fadeOut, 0, 0, "%.2f s out");
    S.fadeIn = std::clamp(S.fadeIn, 0.0f, 30.0f); S.fadeOut = std::clamp(S.fadeOut, 0.0f, 30.0f);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_CHART, tr("Velocidad de bits máxima", "Maximum bit rate"), tr("Límite del JPEG 2000 en Mbit/s. El estándar permite hasta 250; menos da archivos más pequeños y algo menos de calidad.", "JPEG 2000 limit in Mbit/s. The standard allows up to 250; less gives smaller files and slightly lower quality."), rowW);
    ImGui::SetNextItemWidth(FieldW(rowW * 0.4f, "000 Mbit/s")); ImGui::InputFloat("##mbps", &S.maxMbps, 0, 0, "%.0f Mbit/s");
    S.maxMbps = std::clamp(S.maxMbps, 20.0f, 250.0f);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Color: gamma, gamut, ajustes y LUT", "Colour: gamma, gamut, grade and LUT"));
    fl::BeginCard("grade");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_COLOR, tr("Gamma y gamut de origen", "Source gamma and gamut"),
                 tr("Cómo interpretar los colores del archivo antes de pasarlos al XYZ del DCP", "How the file's colours are read before they become DCP XYZ"), rowW);
    const char* gammas[] = {"Rec.709", "sRGB", "Gamma 2.2", "Gamma 2.4 (BT.1886)", "Gamma 2.6", tr("Lineal", "Linear"), "Cineon / DPX log"};
    ImGui::SetNextItemWidth(rowW * 0.48f);
    fl::Combo("##ingamma", &S.inGamma, gammas, 7);
    ImGui::SameLine();
    const char* gamuts[] = {"Rec.709 / sRGB", "Rec.2020", "Display P3 (D65)", "DCI-P3", tr("Personalizado", "Custom"), "S-Gamut3"};
    ImGui::SetNextItemWidth(rowW * 0.48f);
    fl::Combo("##gamut", &S.gamut, gamuts, 6);
    fl::EndRow();
    fl::RowSeparator();
    if (S.gamut == 4) {
        fl::BeginRow(ICON_COLOR, tr("Primarias y punto blanco", "Primaries and white point"), tr("Coordenadas CIE x, y de rojo, verde, azul y blanco del origen", "CIE x, y of the source's red, green, blue and white"), rowW);
        for (int i = 0; i < 4; ++i) {
            static const char* ids[] = {"R##pr", "G##pr", "B##pr", "W##pr"};
            ImGui::SetNextItemWidth(rowW * 0.62f >= 240 * s ? rowW * 0.62f : rowW * 0.85f);
            ImGui::InputFloat2(ids[i], S.primaries + i * 2, "%.4f");
            for (int k = 0; k < 2; ++k) S.primaries[i * 2 + k] = std::clamp(S.primaries[i * 2 + k], k ? 0.01f : 0.0f, 0.9f);
        }
        fl::EndRow();
        fl::RowSeparator();
    }
    fl::BeginRow(ICON_EDIT, tr("Ajustes", "Adjustments"),
                 tr("Brillo, contraste, saturación y gamma, sobre el color codificado del archivo", "Brightness, contrast, saturation and gamma on the file's encoded colour"), rowW);
    const float gradeW = rowW * 0.23f >= 70 * s ? rowW * 0.23f : rowW * 0.46f;   // two per line when narrow
    ImGui::SetNextItemWidth(gradeW); ImGui::InputFloat("##br", &S.bright, 0, 0, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(gradeW); ImGui::InputFloat("##co", &S.contrast, 0, 0, "%.2f");
    if (gradeW < rowW * 0.3f) ImGui::SameLine();
    ImGui::SetNextItemWidth(gradeW); ImGui::InputFloat("##sa", &S.satur, 0, 0, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(gradeW); ImGui::InputFloat("##ga", &S.gammaAdj, 0, 0, "%.2f");
    S.bright = std::clamp(S.bright, -0.5f, 0.5f); S.contrast = std::clamp(S.contrast, 0.5f, 1.5f);
    S.satur = std::clamp(S.satur, 0.0f, 2.0f); S.gammaAdj = std::clamp(S.gammaAdj, 0.5f, 2.0f);
    ImGui::TextColored(fl::T.textDim, "%s", tr("brillo · contraste · saturación · gamma", "brightness · contrast · saturation · gamma"));
    if (fl::SubtleButton((std::string(tr("Restablecer", "Reset")) + "##resetgrade").c_str(), ImVec2(130 * s, 0))) { S.bright = 0; S.contrast = 1; S.satur = 1; S.gammaAdj = 1; }
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_FOLDER, tr("LUT 3D (.cube, .3dl)", "3D LUT (.cube, .3dl)"),
                 tr("Opcional: una LUT de color de DaVinci Resolve, Premiere, etc. Se aplica después de los ajustes.", "Optional: a colour LUT from DaVinci Resolve, Premiere, etc. Applied after the adjustments."), rowW);
    PathField("lut", S.lut, sizeof(S.lut), rowW, [](std::string& p) { return BrowseWith(p, trw(L"LUT 3D (*.cube, *.3dl)\0*.cube;*.3dl\0Todos los archivos\0*.*\0\0", L"3D LUT (*.cube, *.3dl)\0*.cube;*.3dl\0All files\0*.*\0\0")); });
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("3D estereoscópico", "Stereoscopic 3D"));
    fl::BeginCard("stereo");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_VIDEO, tr("Origen 3D", "3D source"),
                 tr("Si el vídeo lleva los dos ojos en un solo fotograma (lado a lado o arriba y abajo), se separan y se escribe un DCP 3D (SMPTE 429-10): imagen izquierda y derecha alternadas.",
                    "If the video holds both eyes in one frame (side by side or top and bottom), they are split and a 3D DCP (SMPTE 429-10) is written: left and right pictures alternate."), rowW);
    const char* st3[] = {tr("2D", "2D"), tr("Lado a lado", "Side by side"), tr("Arriba y abajo", "Top and bottom"), tr("Dos archivos", "Two files"), tr("Alternos", "Alternate")};
    fl::Segmented("stereo", &S.stereo, st3, 5, rowW);
    if (S.stereo == 3) {
        ImGui::TextColored(fl::T.textDim, "%s", tr("El archivo de entrada es el ojo izquierdo; elija aquí el derecho (misma duración y velocidad).", "The input file is the left eye; choose the right eye here (same length and frame rate)."));
        PathField("righteye", S.rightEye, sizeof(S.rightEye), rowW, [](std::string& p) { return BrowseInputFile(p); });
    }
    if (S.stereo) fl::Check(tr("Intercambiar ojos (derecho primero)", "Swap eyes (right first)"), &S.swapEyes);
    if (S.stereo) {
        const char* eyes[] = {tr("DCP 3D", "3D DCP"), tr("2D: ojo izquierdo", "2D: left eye"), tr("2D: ojo derecho", "2D: right eye")};
        fl::Segmented("eyeonly", &S.eyeOnly, eyes, 3, rowW);
    }
    if (S.stereo && !S.eyeOnly && S.standard == 1) fl::ControlNote(fl::T.warning, tr("El 3D se escribe como SMPTE.", "3D is written as SMPTE."));
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    fl::Section(tr("Filtros de imagen", "Picture filters"));
    fl::BeginCard("filters");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_TOOLS, tr("Filtros", "Filters"), tr("Se aplican con FFmpeg a cada fotograma antes del paso a la GPU", "Applied with FFmpeg to every frame before the GPU stage"), rowW);
    fl::Check(tr("Desentrelazar", "Deinterlace"), &S.fDeint);
    ImGui::SameLine(); fl::Check(tr("Reducir ruido", "Denoise"), &S.fDenoise);
    ImGui::SameLine(); fl::Check(tr("Enfocar", "Sharpen"), &S.fSharpen);
    fl::Check(tr("Espejo horizontal", "Flip horizontal"), &S.fHflip);
    ImGui::SameLine(); fl::Check(tr("Espejo vertical", "Flip vertical"), &S.fVflip);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_EDIT, tr("Filtro propio", "Custom filter"), tr("Cualquier cadena de filtros de FFmpeg, por ejemplo eq=gamma=1.1,hue=s=0.9", "Any FFmpeg filter chain, for example eq=gamma=1.1,hue=s=0.9"), rowW);
    ImGui::SetNextItemWidth(rowW);
    ImGui::InputText("##fcustom", S.fCustom, sizeof(S.fCustom));
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();
}

void DrawTabPicture(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Formato DCP", "DCP format"));
    fl::BeginCard("fmt");
    fl::BeginRow(ICON_MONITOR, tr("Resolución", "Resolution"),
                 tr("2K (2048) o 4K (4096) píxeles por línea", "2K (2048) or 4K (4096) pixels per line"), rowW);
    static const char* res[] = {"2K", "4K"};
    ImGui::BeginDisabled(busy);
    fl::Segmented("res", &S.resolution, res, 2, 220 * s);
    ImGui::EndDisabled();
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_CUT, tr("Contenedor", "Container"),
                 tr("Relación de aspecto de la proyección DCI", "DCI projection aspect ratio"), rowW);
    static const char* cont[] = {"Flat 1.85", "Scope 2.39", "Full 1.90"};
    ImGui::BeginDisabled(busy);
    fl::Segmented("cont", &S.container, cont, 3, 360 * s);
    ImGui::EndDisabled();
    fl::EndRow();
    fl::RowSeparator();

    // framing sits beside the size it frames into
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_MONITOR, tr("Modo de escala", "Scale mode"),
                 tr("Ajustar: entra entero con barras. Rellenar: cubre el contenedor y recorta lo que sobra. Estirar: deforma. Personalizado: zoom y desplazamiento.",
                    "Fit: whole picture with bars. Fill: covers the container and crops the overflow. Stretch: distorts. Custom: zoom and offset."), rowW);
    const char* modes[] = {tr("Ajustar", "Fit"), tr("Rellenar", "Fill"), tr("Estirar", "Stretch"), tr("Personalizado", "Custom")};
    fl::Segmented("scalemode", &S.scaleMode, modes, 4, rowW);
    if (S.scaleMode == 3) {
        const float zw = FieldW(rowW * 0.3f, "000 % zoom");
        ImGui::SetNextItemWidth(zw);
        ImGui::InputFloat("##zoom", &S.zoom, 0, 0, "%.0f %% zoom");
        SameLineIfFits(zw, ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(zw);
        ImGui::InputFloat("##ox", &S.offX, 0, 0, "X %.1f %%");
        SameLineIfFits(zw, ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(zw);
        ImGui::InputFloat("##oy", &S.offY, 0, 0, "Y %.1f %%");
        S.zoom = std::clamp(S.zoom, 10.0f, 400.0f);
    }
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_CUT, tr("Recorte de imagen (píxeles)", "Picture crop (pixels)"),
                 tr("Izquierda, derecha, arriba, abajo del vídeo fuente", "Left, right, top, bottom of the source video"), rowW);
    ImGui::SetNextItemWidth(rowW * 0.22f);
    ImGui::InputInt("##cl", &S.crop[0], 0, 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.22f);
    ImGui::InputInt("##cr", &S.crop[1], 0, 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.22f);
    ImGui::InputInt("##ct", &S.crop[2], 0, 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.22f);
    ImGui::InputInt("##cb", &S.crop[3], 0, 0);
    for (int& c : S.crop) c = std::max(0, c);
    fl::Check(tr("Detectar bandas negras automáticamente", "Detect black bars automatically"), &S.autoCrop);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_CUT, tr("Relación de aspecto de la fuente", "Source aspect ratio"),
                 tr("0 = la del archivo. Úsela con vídeo anamórfico o de píxel no cuadrado (por ejemplo 2.39 o 1.78).", "0 = the file's own. Use it for anamorphic or non-square-pixel video (for example 2.39 or 1.78)."), rowW);
    ImGui::SetNextItemWidth(rowW * 0.4f);
    ImGui::InputFloat("##ratio", &S.ratio, 0, 0, "%.3f");
    S.ratio = std::max(0.0f, S.ratio);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::RowSeparator();

    fl::BeginRow(ICON_TIMER, tr("Fotogramas por segundo", "Frame rate"),
                 tr("Velocidad de proyección del DCP", "DCP playback frame rate"), rowW);
    static const char* fpsItems[] = {"24", "25", "30", "48", "50", "60", "96", "100", "120", "16", "20"};
    ImGui::SetNextItemWidth(160 * s);
    ImGui::BeginDisabled(busy);
    fl::Combo("##fps", &S.fpsIndex, fpsItems, kFpsCount);
    ImGui::EndDisabled();
    if (S.resolution == 1 && kFps[S.fpsIndex] >= 48)
        fl::ControlNote(fl::T.warning, tr("4K admite 24, 25, 30 fps en este programa.",
                                          "4K supports 24, 25 and 30 fps in this program."));
    fl::EndRow();
    fl::EndCard();

    fl::Section(tr("Imagen", "Picture"));
    fl::BeginCard("pic");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_COLOR, tr("Rango y matriz de color", "Range and colour matrix"),
                 tr("Anula la detección automática del archivo", "Overrides the automatic detection from the file"), rowW);
    const char* ranges[] = {"Auto", tr("Limitado 16-235", "Limited 16-235"), tr("Completo 0-255", "Full 0-255")};
    static const char* mats[] = {"Auto", "BT.709", "BT.601"};
    ImGui::SetNextItemWidth(rowW * 0.46f);
    fl::Combo("##range", &S.rangeMode, ranges, 3);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.46f);
    fl::Combo("##mat", &S.colourMode, mats, 3);
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_TIMER, tr("Cambio de velocidad", "Speed change"),
                 tr("Muestra cada fotograma fuente una vez a la velocidad del DCP (23,976 → 24, 25 → 24); el sonido acompaña",
                    "Shows every source frame once at the DCP rate (23.976 → 24, 25 → 24); the sound follows"), 44 * s);
    fl::Toggle("##speed", &S.matchSpeed);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

    DrawScaleColourCards(rowW, busy);
}

void DrawTabPackage(float rowW, bool busy) {
    const float s = fl::Scale();
    fl::Section(tr("Paquete y metadatos", "Package and metadata"));
    fl::BeginCard("pkg");
    ImGui::BeginDisabled(busy);
    fl::BeginRow(ICON_APP, tr("Estándar", "Standard"),
                 tr("SMPTE (actual) o Interop (salas antiguas)", "SMPTE (current) or Interop (older cinemas)"), rowW);
    static const char* stds[] = {"SMPTE", "Interop"};
    fl::Segmented("std", &S.standard, stds, 2, 240 * s);
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_VIDEO, tr("Tipo de contenido", "Content kind"), tr("ContentKind del CPL", "CPL ContentKind"), rowW);
    {
        int nKinds = 0;
        const ContentKindInfo* kinds = ContentKinds(nKinds);
        std::vector<const char*> names;
        for (int i = 0; i < nKinds; ++i) names.push_back(KindLabel(kinds[i].name));
        ImGui::SetNextItemWidth(rowW * 0.7f);
        fl::Combo("##kind", &S.kind, names.data(), nKinds);
    }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Nombre del paquete", "Package name"),
                 tr("El mismo ajuste que en Origen. Plantilla: %t título %K tipo %r 2K/4K %c contenedor %a F/S/C %f fps %s estándar %d fecha %l idioma.",
                    "The same setting as in Source. Template: %t title %K kind %r 2K/4K %c container %a F/S/C %f fps %s standard %d date %l language."), rowW);
    NamingControls(rowW);
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Emisor y creador", "Issuer and creator"), tr("Campos Issuer y Creator", "Issuer and Creator fields"), rowW);
    ImGui::SetNextItemWidth(rowW * 0.46f);
    ImGui::InputText("##issuer", S.issuer, sizeof(S.issuer));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.46f);
    ImGui::InputText("##creator", S.creator, sizeof(S.creator));
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Anotación y versión", "Annotation and version"),
                 tr("AnnotationText y etiqueta de ContentVersion (vacío = título)", "AnnotationText and ContentVersion label (empty = title)"), rowW);
    ImGui::SetNextItemWidth(rowW * 0.46f);
    ImGui::InputText("##annot", S.annotation, sizeof(S.annotation));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.46f);
    ImGui::InputText("##ver", S.version, sizeof(S.version));
    fl::EndRow();
    fl::RowSeparator();


    fl::BeginRow(ICON_SHIELD, tr("Cifrar", "Encrypt"),
                 tr("Cifra imagen, sonido y subtítulos con AES-128 y firma el CPL y el PKL; las claves se guardan junto a la carpeta del DCP y sirven para generar KDM.",
                    "Encrypts picture, sound and subtitles with AES-128 and signs the CPL and PKL; the keys are saved next to the DCP folder and are used to make KDMs."), 44 * s);
    fl::Toggle("##encrypt", &S.encrypt);
    fl::EndRow();
    fl::RowSeparator();
    if (S.encrypt) {
        fl::BeginRow(ICON_SHIELD, tr("Pistas cifradas", "Encrypted tracks"), tr("Desmarque las que deban quedar sin cifrar. Un DCP cifrado a medias no cumple SMPTE Bv2.1.", "Untick those to leave unencrypted. A partly encrypted DCP does not meet SMPTE Bv2.1."), rowW);
        const char* kinds[] = {tr("Imagen", "Picture"), tr("Sonido", "Sound"), tr("Texto", "Text")};
        for (int i = 0; i < 3; ++i) {
            bool on = !(S.clearTracks & (1 << i));
            if (i) ImGui::SameLine();
            if (fl::Check(kinds[i], &on)) S.clearTracks = on ? S.clearTracks & ~(1 << i) : S.clearTracks | (1 << i);
        }
        fl::EndRow();
        fl::RowSeparator();
    }
    ImGui::BeginDisabled(S.encrypt);
    fl::BeginRow(ICON_SHIELD, tr("Firmar", "Sign"), tr("Firma el CPL y el PKL sin cifrar el contenido (el cifrado ya incluye la firma).", "Signs the CPL and PKL without encrypting the content (encryption already includes the signature)."), 44 * s);
    fl::Toggle("##sign", &S.sign);
    fl::EndRow();
    ImGui::EndDisabled();
    if (S.standard == 1 && S.encrypt) ImGui::TextColored(fl::T.warning, "%s", tr("Interop: los subtítulos van sin cifrar.", "Interop: subtitles stay unencrypted."));
    fl::RowSeparator();

    fl::BeginRow(ICON_SHIELD, tr("Verificar al terminar", "Verify when done"),
                 tr("Comprueba hashes, MXF, perfil JPEG 2000 y duraciones del DCP creado", "Checks hashes, MXF, JPEG 2000 profile and durations of the new DCP"), 44 * s);
    fl::Toggle("##verify", &S.verifyAfter);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_FOLDER, tr("Hoja de carátula", "Cover sheet"),
                 tr("Escribe junto al DCP un texto con título, formato, idiomas, duración, tamaño y marcadores", "Writes next to the DCP a text file with title, format, languages, length, size and markers"), 44 * s);
    fl::Toggle("##cover", &S.coverSheet);
    fl::EndRow();
    if (S.coverSheet) {
        fl::RowSeparator();
        fl::BeginRow(ICON_EDIT, tr("Plantilla de carátula", "Cover sheet template"),
                     tr("Texto UTF-8 propio (vacío: el de WinDCP). Marcadores: $CPL_NAME $TYPE $STANDARD $CONTAINER $FRAME_RATE $AUDIO $AUDIO_LANGUAGE $SUBTITLE_LANGUAGE $LENGTH $SIZE $ENCRYPTED $FILES",
                        "Your own UTF-8 text (empty: WinDCP's). Markers: $CPL_NAME $TYPE $STANDARD $CONTAINER $FRAME_RATE $AUDIO $AUDIO_LANGUAGE $SUBTITLE_LANGUAGE $LENGTH $SIZE $ENCRYPTED $FILES"), rowW);
        PathField("covertpl", S.coverTemplate, sizeof(S.coverTemplate), rowW, [](std::string& p) {
            return BrowseWith(p, trw(L"Texto (*.txt)\0*.txt\0Todos los archivos\0*.*\0\0", L"Text (*.txt)\0*.txt\0All files\0*.*\0\0"));
        });
        fl::EndRow();
    }
    fl::RowSeparator();
    fl::BeginRow(ICON_EDIT, tr("Título en los nombres de archivo", "Title in the file names"),
                 tr("CPL, PKL y MXF llevan el título además del identificador", "CPL, PKL and MXF carry the title besides the id"), 44 * s);
    fl::Toggle("##byTitle", &S.filesByTitle);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_EDIT, tr("Sin etiquetas de canal (MCA)", "No channel labels (MCA)"),
                 tr("Solo para servidores antiguos que las rechazan. Sin ellas el DCP no cumple Bv2.1", "Only for old servers that reject them. Without them the DCP is not Bv2.1"), 44 * s);
    fl::Toggle("##noMca", &S.noMca);
    fl::EndRow();
    ImGui::EndDisabled();
    fl::EndCard();

}

void DrawTabMetadata(float rowW, bool busy) {
    const float s = fl::Scale();
    ImGui::BeginDisabled(busy);
    fl::Section(tr("Identificación y versión", "Identification and version"));
    fl::BeginCard("meta1");
    fl::BeginRow(ICON_EDIT, tr("Título completo", "Full content title"), tr("FullContentTitleText del CPL; vacío = el título. Y el idioma del título.", "CPL FullContentTitleText; empty = the title. And the language of the title."), rowW);
    {
        const bool own = S.ownFullTitle || S.mFull[0];
        bool same = !own;
        ImGui::SetNextItemWidth(rowW * 0.66f);
        if (own) ImGui::InputText("##mfull", S.mFull, sizeof(S.mFull));
        else ImGui::InputText("##mfull", S.title, sizeof(S.title));   // one text, shown in both tabs
        ImGui::SameLine(); CodeField("##mtl", S.mTitleLang, sizeof(S.mTitleLang), rowW * 0.3f, kLanguages, "en");
        if (fl::Check(tr("Igual que el título de Origen", "Same as the title in Source"), &same)) {
            S.ownFullTitle = !same;
            if (same) S.mFull[0] = 0;
            else CopyTo(S.mFull, sizeof(S.mFull), S.title);
        }
    }
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_VOLUME, tr("Idioma del audio", "Audio language"), tr("Etiqueta RFC 5646 (es, en, fr-CA...). Se escribe en el sonido del CPL (SMPTE) y en el nombre ISDCF.", "RFC 5646 tag (es, en, fr-CA...). Written in the CPL sound asset (SMPTE) and in the ISDCF name."), rowW);
    CodeField("##mal", S.mAudioLang, sizeof(S.mAudioLang), rowW * 0.4f, kLanguages);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_GLOBE, tr("Territorio de estreno", "Release territory"), tr("País (ISO 3166, como US o ES) o región UN M.49 (como 826).", "Country (ISO 3166, like US or ES) or UN M.49 region (like 826)."), rowW);
    CodeField("##mterr", S.mTerritory, sizeof(S.mTerritory), rowW * 0.4f, kTerritories);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_INFO, tr("Versión de la composición", "Composition version"), tr("Número y estado: final, temporal (temp) o previa (pre).", "Number and status: final, temporary (temp) or pre-release (pre)."), rowW);
    ImGui::SetNextItemWidth(std::max(rowW * 0.3f, 140 * fl::Scale())); ImGui::InputInt("##mver", &S.mVersion, 1, 1);
    S.mVersion = std::clamp(S.mVersion, 0, 999);
    ImGui::SameLine();
    const char* sts[] = {"final", "temp", "pre"};
    ImGui::SetNextItemWidth(rowW * 0.3f); fl::Combo("##mstat", &S.mStatus, sts, 3);
    fl::EndRow();
    fl::EndCard();

    fl::Section(tr("Distribución y exhibición", "Distribution and exhibition"));
    fl::BeginCard("meta2");
    fl::BeginRow(ICON_APP, tr("Cadena y distribuidor", "Chain and distributor"), tr("Cadena de cines y distribuidora a la que va dirigido el DCP.", "Cinema chain and distributor the DCP is meant for."), rowW);
    ImGui::SetNextItemWidth(rowW * 0.46f); ImGui::InputText("##mchain", S.mChain, sizeof(S.mChain));
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.46f); ImGui::InputText("##mdist", S.mDistributor, sizeof(S.mDistributor));
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_APP, tr("Instalación y estudio", "Facility and studio"), tr("Laboratorio o instalación que lo crea y estudio (el estudio solo va en el nombre ISDCF).", "Lab or facility that makes it and studio (the studio only goes in the ISDCF name)."), rowW);
    ImGui::SetNextItemWidth(rowW * 0.46f); ImGui::InputText("##mfac", S.mFacility, sizeof(S.mFacility));
    ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.46f); ImGui::InputText("##mstu", S.mStudio, sizeof(S.mStudio));
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_MONITOR, tr("Luminancia prevista", "Intended luminance"), tr("Brillo de pantalla para el que se ha etalonado (0 = sin indicar).", "Screen brightness it was graded for (0 = not stated)."), rowW);
    ImGui::SetNextItemWidth(rowW * 0.3f); ImGui::InputFloat("##mlum", &S.mLum, 0, 0, "%.1f");
    S.mLum = std::max(0.0f, S.mLum);
    ImGui::SameLine();
    const char* lu[] = {"foot-lambert", "cd/m²"};
    ImGui::SetNextItemWidth(FieldW(rowW * 0.4f, "foot-lambert (fL)  ")); fl::Combo("##mlu", &S.mLumUnit, lu, 2);
    fl::EndRow();
    fl::EndCard();

    fl::Section(tr("Calificaciones por edades", "Age ratings"));
    fl::BeginCard("meta3");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Una o varias calificaciones. Elija el país o sistema en la flecha (registro de ISDCF) y después su etiqueta; también puede escribir otra dirección.", "One or more ratings. Pick the country or system from the arrow (ISDCF registry), then its label; another address can also be typed."));
    ImGui::PopTextWrapPos();
    int del = -1;
    for (size_t i = 0; i < S.mRatings.size(); ++i) {
        ImGui::PushID((int)i + 13000);
        CodeField("##ra", S.mRatings[i].agency, sizeof(S.mRatings[i].agency), rowW * 0.55f, kRatingAgencies);
        ImGui::SameLine();
        RatingLabelField("##rl", S.mRatings[i].label, sizeof(S.mRatings[i].label), rowW * 0.3f, S.mRatings[i].agency);
        ImGui::SameLine(); if (fl::SubtleButton((std::string(ICON_DELETE) + "##rd").c_str(), ImVec2(44 * s, 0))) del = (int)i;
        ImGui::PopID();
    }
    if (del >= 0) S.mRatings.erase(S.mRatings.begin() + del);
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir calificación", "Add rating") + "##addrating").c_str(), ImVec2(230 * s, 0))) {
        State::RatingUi r;
        std::snprintf(r.agency, sizeof(r.agency), "http://www.mpaa.org/2003-ratings");
        S.mRatings.push_back(r);
    }
    fl::EndCard();

    fl::Section(tr("Versiones de contenido alternativas", "Alternate content versions"));
    fl::BeginCard("meta4");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Etiquetas de otras versiones que esta composición también satisface (AlternateContentVersionList, solo SMPTE).", "Labels of other versions this composition also satisfies (AlternateContentVersionList, SMPTE only)."));
    ImGui::PopTextWrapPos();
    int delA = -1;
    for (size_t i = 0; i < S.mAlt.size(); ++i) {
        ImGui::PushID((int)i + 14000);
        ImGui::SetNextItemWidth(rowW * 0.8f); ImGui::InputText("##alt", S.mAlt[i].v, sizeof(S.mAlt[i].v));
        ImGui::SameLine(); if (fl::SubtleButton((std::string(ICON_DELETE) + "##altd").c_str(), ImVec2(44 * s, 0))) delA = (int)i;
        ImGui::PopID();
    }
    if (delA >= 0) S.mAlt.erase(S.mAlt.begin() + delA);
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir versión", "Add version") + "##addalt").c_str(), ImVec2(210 * s, 0))) S.mAlt.push_back({});
    fl::EndCard();

    fl::Section(tr("Nombre ISDCF", "ISDCF name"));
    fl::BeginCard("meta5");
    fl::BeginRow(ICON_EDIT, tr("Usar el nombre ISDCF", "Use the ISDCF name"), tr("Convención de nombres del cine digital: título, tipo y versión, formato, idiomas, territorio y calificación, audio, resolución, estudio, fecha, instalación, estándar y paquete.", "Digital cinema naming convention: title, type and version, format, languages, territory and rating, audio, resolution, studio, date, facility, standard and package."), 44 * s);
    fl::Toggle("##isdcf", &S.dcnc);
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_INFO, tr("Marcas del nombre", "Name flags"), tr("Se añaden al tipo de contenido: -RedBand y -2D. Temp y Pre salen del estado de la versión; -3D del modo 3D.", "Added to the content type: -RedBand and -2D. Temp and Pre come from the version status; -3D from the 3D mode."), rowW);
    fl::Check(tr("Red band (solo adultos)", "Red band (adults only)"), &S.mRedBand);
    ImGui::SameLine(0, 24 * s);
    fl::Check(tr("Versión 2D de una 3D", "2D version of a 3D"), &S.m2dOf3d);
    ImGui::SameLine(0, 24 * s);
    fl::Check(tr("Texto quemado para sordos (OCAP)", "Burned-in captions (OCAP)"), &S.mOcap);
    fl::EndRow();
    ImGui::EndDisabled();
    {
        const JobSettings pv = BuildJob();
        JobSettings q = pv;
        q.title = S.title[0] ? S.title : "DCP";
        ImGui::TextColored(fl::T.textDim, "%s", IsdcfName(q).c_str());
    }
    fl::EndCard();
}

#include "ui_overlap.inc"

// Advice about the current settings, like the hints of DCP-o-matic: things that will work but probably not as intended.
extern std::set<std::string> g_limitHints;
extern std::set<std::string> g_validated;   // dismissed in the assistant

// The advice about this project that has not been dismissed.
std::vector<std::string> OpenHints() {
    std::vector<std::string> h = ProjectHints();
    h.erase(std::remove_if(h.begin(), h.end(), [](const std::string& t) { return g_validated.count(t) != 0; }), h.end());
    return h;
}

// Under the suggestions, in Good practices and in Create DCP: set them all aside, or bring the dismissed ones back.
void DrawHintButtons(const std::vector<std::string>& hints, bool hidden) {
    if (hints.empty() && !hidden) return;
    ImGui::Dummy(ImVec2(0, 4 * fl::Scale()));
    ImGui::BeginDisabled(hints.empty());
    if (fl::SubtleButton(tr("Descartar todo##tipsall", "Dismiss all##tipsall"), ImVec2(0, 0))) g_validated.insert(hints.begin(), hints.end());
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!hidden);
    if (fl::SubtleButton(tr("Volver a mostrar lo descartado##tipsreset", "Show dismissed items again##tipsreset"), ImVec2(0, 0))) g_validated.clear();
    ImGui::EndDisabled();
}

extern std::map<std::string, std::pair<int, std::string>> g_hintWhere;
std::vector<std::string> ProjectHints() {
    std::vector<std::string> h;
    auto limit = [&](std::string t) { g_limitHints.insert(t); h.push_back(std::move(t)); };
    if (!S.input[0]) return h;
    size_t done = 0;
    auto go = [&](int tab, const std::string& row) {   // the hints added since the last call are answered there
        for (; done < h.size(); ++done) g_hintWhere[h[done]] = {tab, row};
    };
    const MediaInfo& mi = S.info;
    const int fps = kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)];
    if (mi.hasVideo && mi.fps > 1.0) {
        const double ratio = mi.fps / fps;
        if (std::fabs(ratio - 1.0) > 0.001 && std::fabs(ratio - 1.0) <= 0.10 && !S.matchSpeed)
            h.push_back(std::string(tr("El vídeo va a ", "The video runs at ")) + std::to_string(mi.fps).substr(0, 6) + tr(" fps y el DCP a ", " fps and the DCP at ") + std::to_string(fps) + tr(" fps: se repetirán u omitirán fotogramas. «Cambio de velocidad» (pestaña Imagen) lo evita cambiando algo la duración.", " fps: frames will be repeated or dropped. “Speed change” (Picture tab) avoids it by changing the length a little."));
        else if (ratio > 1.10 || ratio < 0.90)
            h.push_back(std::string(tr("El vídeo va a ", "The video runs at ")) + std::to_string(mi.fps).substr(0, 6) + tr(" fps y el DCP a ", " fps and the DCP at ") + std::to_string(fps) + tr(" fps: se omitirán o duplicarán muchos fotogramas.", " fps: many frames will be dropped or duplicated."));
    go(1, tr("Cambio de velocidad", "Speed change"));
        if (mi.width > 0 && mi.width < 1500 && !S.resolution)
            h.push_back(std::string(tr("La imagen es más pequeña (", "The picture is smaller (")) + std::to_string(mi.width) + tr(" px de ancho) que el DCP 2K: se ampliará.", " px wide) than the 2K DCP: it will be enlarged."));
    go(1, tr("Resolución", "Resolution"));
        if (mi.width > 0 && mi.height > 0) {
            const double a = (double)mi.width / mi.height, c = S.container == 1 ? 2.39 : (S.container == 2 ? 1.90 : 1.85);
            if (S.scaleMode == 0 && S.ratio <= 0 && std::fabs(a - c) / c > 0.25)
                h.push_back(std::string(tr("La relación de la imagen (", "The picture aspect (")) + std::to_string(a).substr(0, 4) + tr(") es muy distinta de la del contenedor (", ") is very different from the container (") + std::to_string(c).substr(0, 4) + tr("): habrá barras negras; pruebe el otro contenedor o «Rellenar».", "): there will be black bars; try the other container or “Fill”."));
        }
    }
    go(1, tr("Contenedor", "Container"));
    if (mi.audio.empty() && mi.hasVideo) h.push_back(tr("El archivo no tiene audio: el DCP llevará silencio.", "The file has no audio: the DCP will carry silence."));
    go(2, tr("Pista de audio", "Audio track"));
    if (!mi.audio.empty() && S.soundLayout == 0) {
        const StreamInfo& a = S.audioTrack > 0 && S.audioTrack <= (int)mi.audio.size() ? mi.audio[(size_t)S.audioTrack - 1] : mi.audio[0];
        if (a.channels > 6 && !IsDcpFolder(Utf8ToWide(S.input))) limit(tr("La pista tiene más de 6 canales y el DCP es 5.1: se mezclarán. Para conservarlos use 7.1.", "The track has more than 6 channels and the DCP is 5.1: they will be mixed down. Use 7.1 to keep them."));
    }
    if (!mi.audio.empty()) {
        const StreamInfo& a = S.audioTrack > 0 && S.audioTrack <= (int)mi.audio.size() ? mi.audio[(size_t)S.audioTrack - 1] : mi.audio[0];
        if (a.channels == 2 && !S.upmix)
            h.push_back(tr("La pista es estéreo y está bien así: irá en L y R de un DCP 5.1 y los demás canales en silencio. No necesita un 2.0. Opcional: «Upmix» lleva voces al centro.",
                           "The track is stereo and that is fine: it goes to L and R of a 5.1 DCP and the other channels stay silent. No 2.0 is needed. Optional: “Upmix” moves voices to the centre."));
    }
    go(2, tr("Distribución", "Layout"));
    if (S.standard == 1 && (S.ccMode != 0)) limit(tr("Interop admite closed captions, pero muchas salas solo los leen en SMPTE.", "Interop supports closed captions, but many cinemas only read them in SMPTE."));
    if (S.standard == 1 && S.stereo && !S.eyeOnly) limit(tr("El 3D solo se escribe como SMPTE.", "3D is only written as SMPTE."));
    go(4, tr("Estándar", "Standard"));
    const bool timedText = (S.subMode == 1 && S.subtitle[0]) || S.subMode == 2 || (S.ccMode == 1 && S.cc[0]) || S.ccMode == 2;
    if (S.maxMbps < 100.0f) h.push_back(tr("Con menos de 100 Mbit/s la imagen puede perder calidad en escenas con mucho detalle.", "Below 100 Mbit/s the picture may lose quality in very detailed scenes."));
    go(1, tr("Velocidad de bits máxima", "Maximum bit rate"));
    if (S.resolution == 1 && kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)] >= 48) limit(tr("4K a 48 fps o más no está permitido: se usará 24 fps.", "4K at 48 fps or more is not allowed: 24 fps will be used."));
    const int rate = kFps[std::clamp(S.fpsIndex, 0, kFpsCount - 1)];
    if (rate != 24 && rate != 48 && !(rate == 25 && S.standard == 0))
        limit(std::string(std::to_string(rate)) + tr(" fps no lo admiten todos los proyectores; 24 es lo más seguro.", " fps is not supported by every projector; 24 is the safest."));
    if (S.standard == 1 && rate == 25) h.push_back(tr("A 25 fps use SMPTE: muchos equipos no aceptan 25 fps en Interop.", "Use SMPTE at 25 fps: much equipment does not accept it in Interop."));
    go(1, tr("Fotogramas por segundo", "Frame rate"));
    if (S.standard == 1) h.push_back(tr("SMPTE es el estándar actual; use Interop solo si la sala lo pide.", "SMPTE is the current standard; use Interop only if the cinema asks for it."));
    go(4, tr("Estándar", "Standard"));
    if (S.maxMbps >= 245.0f) h.push_back(tr("Algunos proyectores fallan cerca de 250 Mbit/s; bajar a unos 200 no suele notarse.", "A few projectors struggle close to 250 Mbit/s; about 200 is unlikely to be visible."));
    go(1, tr("Velocidad de bits máxima", "Maximum bit rate"));
    if (S.container == 2) h.push_back(tr("El contenedor completo (1.90) no es habitual y puede fallar en algunos proyectores; si puede, use Flat o Scope.", "The full container (1.90) is unusual and may fail on some projectors; use Flat or Scope if you can."));
    go(1, tr("Contenedor", "Container"));
    if (S.resolution == 1 && S.stereo && !S.eyeOnly) h.push_back(tr("El 3D en 4K lo reproducen muy pocos proyectores.", "Very few projectors play 4K 3D."));
    go(1, tr("Resolución", "Resolution"));
    {
        std::set<std::string> seen;
        std::string repeated;
        for (const State::SubExtraUi& x : S.subExtra) {
            if (!x.path[0]) continue;
            std::string key;
            for (const std::string& l : SplitLanguages(x.lang[0] ? x.lang : "es")) key += l + " ";
            for (char& c : key) c = (char)std::tolower((unsigned char)c);
            if (!seen.insert(key).second) repeated = x.lang;
        }
        if (!repeated.empty()) h.push_back(tr("Hay dos versiones con el mismo idioma (", "Two versions have the same language (") + repeated + tr("): use la etiqueta con región (es-ES, es-419...) para distinguirlas.", "): use the tag with its region (es-ES, es-419...) to tell them apart."));
        go(3, tr("Idioma de los subtítulos", "Language of the subtitles"));
    }
    if (!mi.audio.empty() && !S.mAudioLang[0]) h.push_back(tr("No ha indicado el idioma del sonido (pestaña Metadatos).", "The language of the sound is not set (Metadata tab)."));
    go(6, tr("Idioma del audio", "Audio language"));
    if (S.kind == 0) {   // feature
        bool ffec = false, ffmc = false;
        for (const State::MarkerUi& m : S.markers) { ffec |= m.kind == 4; ffmc |= m.kind == 6; }
        if (!ffec || !ffmc) h.push_back(tr("Un largometraje SMPTE debería marcar el inicio de los créditos (FFEC) y de los créditos en movimiento (FFMC): pestaña Bobinas (solo si la sala exige cumplir SMPTE Bv2.1).", "A SMPTE feature should mark the first frame of end credits (FFEC) and of moving credits (FFMC): Reels tab (only if the cinema requires SMPTE Bv2.1)."));
    }
    go(5, tr("Marcadores del CPL", "CPL markers"));
    if (S.subMode != 0 && !S.monSrt.empty()) {
        bool early = false, brief = false, many = false, wide = false;
        for (const SrtCue& c : S.monSrt) {
            early |= c.start + S.subOffset - S.trimIn < 4.0 && &c == &S.monSrt.front();
            brief |= (c.end - c.start) * rate < 15.0;
            int lines = 1, chars = 0;
            for (unsigned char ch : PlainText(c.text)) {
                if (ch == '\n') { ++lines; chars = 0; }
                else if ((ch & 0xC0) != 0x80) wide |= ++chars > 52;   // count characters, not UTF-8 bytes
            }
            many |= lines > 3;
        }
        if (early) h.push_back(tr("El primer subtítulo aparece antes de 4 s: algunas salas pueden perderlo.", "The first subtitle comes before 4 s: some cinemas may miss it."));
        if (brief) h.push_back(tr("Hay subtítulos de menos de 15 fotogramas.", "Some subtitles last less than 15 frames."));
        if (many) h.push_back(tr("Hay subtítulos de más de 3 líneas.", "Some subtitles have more than 3 lines."));
        if (wide) h.push_back(tr("Hay líneas de más de 52 caracteres: pueden no caber en pantalla.", "Some lines are longer than 52 characters: they may not fit the screen."));
    }
    go(3, tr("Archivo", "File"));
    g_overlapHint.clear();
    {
        const std::vector<OverlapTrack> over = Overlaps();
        for (size_t i = 0; i < over.size(); ++i) {
            const std::string t = over[i].name + ": " + std::to_string(over[i].bad.size()) + tr(" bloque(s) solapado(s) o a menos de 2 fotogramas del anterior.", " block(s) overlapping or less than 2 frames after the previous one.");
            g_overlapHint[t] = i;
            limit(t);
        }
    }
    go(3, tr("Archivo", "File"));
    if (S.ccMode == 1 && S.cc[0]) {   // closed captions (Bv2.1): 3 lines of 32 characters
        static std::string key;
        static bool many = false, wide = false;
        if (key != S.cc) {
            key = S.cc;
            many = wide = false;
            std::vector<SrtCue> cc;
            std::string e;
            if (ParseSubtitleFile(Utf8ToWide(key), cc, e))
                for (const SrtCue& c : cc) {
                    const auto lines = CueLines(c.text);
                    many |= lines.size() > 3;
                    for (const auto& l : lines) {
                        int n = 0;
                        for (const TextRun& r : l) for (unsigned char ch : r.text) n += (ch & 0xC0) != 0x80;
                        wide |= n > 32;
                    }
                }
        }
        if (many) h.push_back(tr("Hay subtítulos cerrados de más de 3 líneas.", "Some closed captions have more than 3 lines."));
        if (wide) h.push_back(tr("Hay líneas de subtítulos cerrados de más de 32 caracteres (el límite de la norma; se recomiendan 30).", "Some closed caption lines are longer than 32 characters (the standard's limit; 30 is recommended)."));
    }
    go(3, tr("Closed captions (subtítulos para personas sordas)", "Closed captions (for deaf and hard-of-hearing audiences)"));
    if (S.subMode != 0 && !S.burn) {   // font size limits: 640 KB (Interop), 10 MB (SMPTE)
        const std::wstring font = S.subFont[0] ? Utf8ToWide(S.subFont) : DefaultSubtitleFont();
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!font.empty() && GetFileAttributesExW(font.c_str(), GetFileExInfoStandard, &fa)) {
            const uint64_t size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
            if (S.standard == 1 && size > 640 * 1024) limit(tr("La fuente de los subtítulos pesa más de 640 KB, el límite habitual en Interop: elija otra más pequeña.", "The subtitle font is larger than 640 KB, the usual Interop limit: choose a smaller one."));
            if (size > 10u * 1024 * 1024) limit(tr("La fuente de los subtítulos pesa más de 10 MB (límite Bv2.1).", "The subtitle font is larger than 10 MB (Bv2.1 limit)."));
        }
    }
    go(3, tr("Archivo de fuente propio", "Your own font file"));
    // Combinations the conversion refuses: said here, before Convert is pressed.
    if (S.signVideo[0]) {
        if (S.standard == 1) limit(tr("El vídeo en lengua de signos solo existe en SMPTE: cambie el estándar o quite el vídeo.", "Sign language video only exists in SMPTE: change the standard or remove the video."));
        go(4, tr("Estándar", "Standard"));
        if (S.soundRate96) limit(tr("El vídeo en lengua de signos necesita sonido a 48 kHz.", "Sign language video needs 48 kHz sound."));
        if (!S.signLang[0]) limit(tr("Indique el idioma de la lengua de signos (por ejemplo ssp o lsa).", "Give the sign language of the video (for example ssp or ase)."));
        for (const State::StemUi& st : S.stems)
            if (st.path[0] && st.ch == kDcpSign) { limit(tr("El canal 15 lleva el vídeo en lengua de signos: quite el archivo de audio asignado a él.", "Channel 15 carries the sign language video: remove the audio file routed to it.")); break; }
        go(2, tr("Distribución", "Layout"));
    }
    if (mi.hasVideo && mi.hdr && !S.lut[0]) limit(tr("El vídeo es HDR (PQ o HLG) y el DCP es SDR: cargue una LUT de HDR a Rec.709 o la conversión no empezará.", "The video is HDR (PQ or HLG) and the DCP is SDR: load an HDR to Rec.709 LUT or the conversion will not start."));
    go(1, tr("LUT 3D (.cube, .3dl)", "3D LUT (.cube, .3dl)"));
    if (!mi.hasVideo && !mi.audio.empty() && !IsDcpFolder(Utf8ToWide(S.input))) {
        h.push_back(tr("El archivo solo tiene sonido: el DCP llevará imagen negra.", "The file has sound only: the DCP will carry a black picture."));
        if (S.burn && S.subMode != 0) limit(tr("No hay imagen sobre la que grabar los subtítulos: desactive esa opción.", "There is no picture to burn the subtitles into: turn that option off."));
        go(3, tr("Archivo", "File"));
    }
    if (!S.burn && ((S.subMode == 2 && S.subTrack >= 0 && S.subTrack < (int)mi.subtitles.size() && mi.subtitles[(size_t)S.subTrack].bitmap) ||
                    (S.subMode == 1 && S.subtitle[0] && IsBitmapSubtitleFile(S.subtitle))))
        limit(tr("Los subtítulos de imagen (PGS / DVD) solo pueden ir grabados en la imagen: active esa opción.", "Picture subtitles (PGS / DVD) can only be burned into the picture: turn that option on."));
    {   // version files and closed captions are text: picture subtitles cannot feed them
        bool pictures = S.ccMode == 1 && S.cc[0] && IsBitmapSubtitleFile(S.cc);
        for (const State::SubExtraUi& x : S.subExtra) pictures |= x.path[0] && IsBitmapSubtitleFile(x.path);
        for (const State::SubExtraUi& x : S.ccExtra) pictures |= x.path[0] && IsBitmapSubtitleFile(x.path);
        if (pictures) limit(tr("Los otros idiomas y los closed captions necesitan subtítulos de texto (SRT, VTT, ASS o DCP), no de imagen (PGS / DVD).", "Further languages and closed captions need text subtitles (SRT, VTT, ASS or DCP), not picture ones (PGS / DVD)."));
    }
    go(3, tr("Archivo", "File"));
    {   // DCP used as content: it is copied as it is
        static std::string key;
        static DcpClipInfo di;
        static bool readable = false, locked = false;
        std::string dcpPath;
        if (IsDcpFolder(Utf8ToWide(S.input))) dcpPath = S.input;
        for (const State::ClipUi& c : S.clips)
            if (dcpPath.empty() && !c.path.empty() && !c.info.hasVideo && c.info.audio.empty() && IsDcpFolder(Utf8ToWide(c.path))) dcpPath = c.path;
        if (!dcpPath.empty()) {
            const std::string monitorKey = dcpPath == std::string(S.playerDir) ? S.playerKeys : "", keyText = S.dcpKey[0] ? std::string(S.dcpKey) : monitorKey;
            const std::string now = dcpPath + "|" + keyText + "|" + S.dcpOv;
            if (now != key) {
                key = now;
                DcpClip clip;
                KeySource ks;
                if (!keyText.empty()) ks.keyFile = Utf8ToWide(keyText);
                std::string e;
                readable = clip.Open(Utf8ToWide(dcpPath), ks, e, Utf8ToWide(S.dcpOv));
                locked = false;
                if (readable) { di = clip.Info(); if (di.encrypted && !clip.CheckKeys(e)) { readable = false; locked = true; } }
                if (!readable) di = DcpClipInfo();
            }
            if (locked) limit(tr("El DCP de origen está cifrado: indique su archivo de claves (_KEYS.txt, KDM o DKDM).", "The source DCP is encrypted: give its key file (_KEYS.txt, KDM or DKDM)."));
            go(3, tr("Archivo", "File"));
            if (readable) {
                int cw = 0, ch = 0;
                ContainerCanvas(S.resolution == 1, S.container, cw, ch);
                if (di.width != cw || di.height != ch || di.frameRate != rate || di.stereo != (S.stereo != 0 && !S.eyeOnly))
                    limit(std::string(tr("El DCP de origen es ", "The source DCP is ")) + std::to_string(di.width) + "x" + std::to_string(di.height) + " / " + std::to_string(di.frameRate) + " fps" + (di.stereo ? " / 3D" : "") +
                          tr(" y se copia sin recodificar: use el mismo contenedor, resolución, fotogramas por segundo y 2D / 3D.", " and is copied without re-encoding: use the same container, resolution, frame rate and 2D / 3D."));
                go(1, tr("Contenedor", "Container"));
                if (di.channels > 0 && di.soundRate != (S.soundRate96 ? 96000 : 48000)) limit(tr("La frecuencia de muestreo del proyecto debe ser la del DCP de origen.", "The sample rate of the project must be that of the source DCP."));
                go(2, tr("Distribución", "Layout"));
            }
            if (S.freeTracks) limit(tr("Las pistas independientes de sonido y subtítulos no admiten un clip DCP, que se copia tal cual.", "Independent sound and subtitle tracks cannot be used with a DCP clip, which is copied as it is."));
            if (S.matchSpeed) h.push_back(tr("El cambio de velocidad no se aplica a un DCP, que se copia fotograma a fotograma.", "The speed change does not apply to a DCP, which is copied frame by frame."));
            if (IsDcpFolder(Utf8ToWide(S.input)) && std::any_of(S.stems.begin(), S.stems.end(), [](const State::StemUi& st) { return st.path[0] != 0; }))
                limit(tr("No se pueden mezclar archivos de audio adicionales en un clip DCP.", "Extra audio files cannot be mixed into a DCP clip."));
            if (S.burn && S.subMode != 0) limit(tr("No se pueden grabar subtítulos sobre la imagen copiada de un DCP.", "Subtitles cannot be burned into the copied picture of a DCP."));
            go(3, tr("Archivo", "File"));
        }
    }
    return h;
}

extern bool g_errorAgain;
int g_padKey = -1;
bool g_wizardAsk = false;   // the assistant is asked for from a place that comes before it
void DrawRunCard(float rowW, bool busy) {
    const float s = fl::Scale();
    // what this tab is for, in view as soon as it opens
    if (!busy) {
        // progress left by an interrupted run of these settings (looked for now and then: it is on disk)
        static ResumableRun kept;
        static std::chrono::steady_clock::time_point looked;
        if (std::chrono::steady_clock::now() - looked > std::chrono::seconds(1)) {
            looked = std::chrono::steady_clock::now();
            if (!S.input[0] || !FindResumableRun(BuildJob(), kept)) kept = ResumableRun();
        }
        fl::BeginCard("create");
        if (kept.frames > 0) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(fl::T.success, tr("Hay una conversión a medias: %lld de %lld fotogramas hechos (%.0f %%). «Reanudar DCP» continúa en la misma carpeta; si cambia los ajustes, se empieza de nuevo.\n%s",
                                                 "There is an unfinished conversion: %lld of %lld frames done (%.0f %%). \"Resume DCP\" carries on in the same folder; changing the settings starts over.\n%s"),
                               (long long)kept.frames, (long long)kept.total, kept.total ? 100.0 * (double)kept.frames / (double)kept.total : 0.0, WideToUtf8(kept.folder).c_str());
            ImGui::PopTextWrapPos();
        }
        if (fl::AccentButton(kept.frames > 0 ? tr("Reanudar DCP##createdcp", "Resume DCP##createdcp") : tr("Crear DCP##createdcp", "Create DCP##createdcp"), ImVec2(180 * s, 0))) {
            if (!S.input[0]) {
                S.lastError = tr("Elija un archivo de entrada.", "Choose an input file.");
                g_errorAgain = true;
            } else {
                const JobSettings js = BuildJob();
                S.started = std::chrono::steady_clock::now();
                if (!S.job.Start(js)) S.lastError = tr("Ya hay una conversión en curso.", "A conversion is already running.");
                else { S.lastError.clear(); S.liveSeq = 0; }
            }
        }
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("A la cola", "Add to queue") + "##q").c_str(), ImVec2(170 * s, 0))) {
            if (!S.input[0]) {
                S.lastError = tr("Elija un archivo de entrada.", "Choose an input file.");
                g_errorAgain = true;
            } else {
                S.queue.push_back({BuildJob(), std::string(S.title[0] ? S.title : "DCP"), 0});
                S.lastError.clear();
            }
        }
        fl::EndCard();
    }
    {
        const std::vector<std::string> hints = OpenHints();
        const bool hidden = hints.size() < ProjectHints().size();
        if (!hints.empty() || hidden) {
            fl::Section(tr("Para este proyecto (no es obligatorio)", "For this project (not mandatory)"));
            fl::BeginCard("hints");
            for (const std::string& hnt : hints) {
                const bool limit = g_limitHints.count(hnt) != 0;
                ImGui::TextColored(limit ? fl::T.warning : fl::T.success, "%s", limit ? ICON_WARNING : "\xEE\xA0\xAF");
                ImGui::SameLine(0, 8 * s);
                ImGui::PushTextWrapPos(0);
                ImGui::TextUnformatted(hnt.c_str());
                ImGui::PopTextWrapPos();
            }
            if (hints.empty()) ImGui::TextColored(fl::T.textDim, "%s", tr("Ha descartado las sugerencias de este proyecto.", "You have dismissed the suggestions for this project."));
            DrawHintButtons(hints, hidden);
            fl::EndCard();
            ImGui::BeginDisabled(!S.input[0]);   // nothing to go through before there is something loaded
            if (fl::AccentButton((std::string(ICON_CHECK) + "  " + tr("Asistente paso a paso", "Step-by-step assistant") + "##wizrun").c_str(), ImVec2(300 * s, 0))) g_wizardAsk = true;
            ImGui::EndDisabled();
        }
    }
    fl::Section(tr("Conversión", "Conversion"));
    fl::BeginCard("run");
    ImGui::PushFont(fl::fontBody);
    ImGui::TextColored(fl::T.textDim, "%s",
                       tr("Vídeo: GPU CUDA (escalado, color DCI XYZ 12 bits y JPEG 2000 con nvJPEG2000; OpenJPEG en CPU como respaldo). "
                          "Audio: PCM 48 o 96 kHz, 24 bits. Contenedor: MXF (asdcplib).",
                          "Video: CUDA GPU (scaling, DCI XYZ 12-bit colour and JPEG 2000 with nvJPEG2000; OpenJPEG on the CPU as a fallback). "
                          "Audio: 48 or 96 kHz PCM, 24-bit. Container: MXF (asdcplib)."));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 4 * s));
    {
        std::string why;
        const bool avail = GpuJ2kAvailable(why);
        ImGui::BeginDisabled(busy || !avail);
        fl::BeginRow(ICON_CHIP, tr("JPEG 2000 en la GPU (CUDA)", "JPEG 2000 on the GPU (CUDA)"),
                     avail ? tr("Codifica con nvJPEG2000 en la tarjeta gráfica; apagado usa OpenJPEG en la CPU.", "Encodes with nvJPEG2000 on the graphics card; off uses OpenJPEG on the CPU.")
                           : (std::string(tr("Sin GPU para JPEG 2000: ", "No GPU JPEG 2000: ")) + why).c_str(), 44 * s);
        fl::Toggle("##gpuj2k", &S.gpuJ2k);
        fl::EndRow();
        ImGui::EndDisabled();
        fl::RowSeparator();
        fl::BeginRow(ICON_CHIP, tr("Ponderación visual", "Visual weighting"),
                     tr("Reparte los bits según la sensibilidad del ojo (menos al detalle más fino). Solo la hace OpenJPEG: al activarla se codifica en la CPU, mucho más despacio.",
                        "Shares out the bits by the eye's sensitivity (fewer for the finest detail). Only OpenJPEG can: turning it on encodes on the CPU, much slower."), 44 * s);
        fl::Toggle("##visualw", &S.visualWeighting);
        fl::EndRow();
        fl::RowSeparator();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_REFRESH, tr("Reanudar un intento interrumpido", "Resume an interrupted run"),
                     tr("Si una conversión se abortó conservando el progreso, o se cortó con bobinas ya terminadas, continúa donde quedó (no con cifrado).", "If a conversion was aborted keeping its progress, or stopped with reels already finished, carries on from there (not with encryption)."), 44 * s);
        fl::Toggle("##resume", &S.resume);
        fl::EndRow();
        ImGui::EndDisabled();
    }
    ImGui::Dummy(ImVec2(0, 8 * s));

    fl::EndCard();
}


// Pause / continue and abort, under the Convert button and in the progress panel.
void DrawRunButtons(const char* id, float width) {
    const bool paused = S.job.Paused();
    ImGui::BeginDisabled(!paused && S.job.Stage() != 1 && S.job.Stage() != 3);   // frames and verification can stop half way
    if (fl::SubtleButton((std::string(paused ? tr("Reanudar", "Resume") : tr("Pausar", "Pause")) + "##pause" + id).c_str(), ImVec2(width, 0))) S.job.SetPaused(!paused);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tr("Detiene la conversión sin perder nada hasta que pulse Reanudar. Mientras se convierten fotogramas o se verifica el DCP.",
                                   "Holds the conversion, losing nothing, until you press Resume. While frames are converted or the DCP is verified."));
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Abortar", "Abort")) + "##abort" + id).c_str(), ImVec2(width, 0))) AskAbort();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Termina la conversión. Pregunta antes si conservar el progreso o eliminarla.",
                                                          "Ends the conversion. Asks first whether to keep the progress or delete it."));
}

// Asks what to do with the work already made. The conversion waits meanwhile.
void DrawAbortPopup() {
    const char* name = tr("Abortar la conversión###abortjob", "Abort the conversion###abortjob");
    if (S.abortAsk && !ImGui::IsPopupOpen("###abortjob")) ImGui::OpenPopup("###abortjob");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!fl::BeginDialog(name)) return;
    const float s = fl::Scale();
    auto close = [&]() { S.abortAsk = false; ImGui::CloseCurrentPopup(); };
    auto abort = [&](bool discard) { S.queueRun = false; S.job.Cancel(discard); close(); };
    if (S.job.State() != JobState::Running) { close(); ImGui::EndPopup(); return; }   // it ended while the window was open
    const bool keep = S.job.CanKeepProgress();
    const char* keepIt = tr("Abortar y conservar", "Abort and keep");
    const char* dropIt = tr("Abortar y eliminar", "Abort and delete");
    const char* goOn = tr("Seguir convirtiendo", "Keep converting");
    float bw = 0.0f;
    const float row = DialogRow({keepIt, dropIt, goOn}, bw);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + row);
    ImGui::TextUnformatted(tr("¿Qué hacer con lo que ya se ha convertido?", "What should happen to what has been converted?"));
    ImGui::TextColored(fl::T.textDim, "%s", keep
        ? tr("Si conserva el progreso, al convertir de nuevo con los mismos ajustes y «Reanudar» activado se continúa donde se quedó.",
             "If you keep the progress, converting again with the same settings and \"Resume\" on carries on where it stopped.")
        : tr("Los paquetes cifrados no se pueden reanudar, así que aquí solo se puede eliminar.",
             "Encrypted packages cannot be resumed, so the only choice here is to delete."));
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 8 * s));
    ImGui::BeginDisabled(!keep);
    if (fl::AccentButton(keepIt, ImVec2(bw, 0))) abort(false);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (fl::SubtleButton(dropIt, ImVec2(bw, 0))) abort(true);
    ImGui::SameLine();
    if (fl::SubtleButton(goOn, ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        S.job.SetPaused(S.abortWasPaused);
        close();
    }
    ImGui::EndPopup();
}

// Closing the window while something is running: asked inside the program, in its own style.
bool VerifyRunning();   // ui_verifier.inc
void DrawQuitBusyPopup() {
    if (S.quitAfterAbort && S.job.State() != JobState::Running) {
        S.quitAfterAbort = false;
        if (!AskUnsavedBeforeQuit()) S.quitApproved = true;
    }
    if (!S.quitBusyAsk) return;
    const float s = fl::Scale();
    const bool job = S.job.State() == JobState::Running;
#ifndef WINDCP_PLAYER
    const bool checking = !job && VerifyRunning();
#else
    const bool checking = false;
#endif
    const char* name = job ? tr("Conversión en curso###quitbusy", "Conversion running###quitbusy")
                     : checking ? tr("Verificación en curso###quitbusy", "Verification running###quitbusy")
                                : tr("Tarea en curso###quitbusy", "Task running###quitbusy");
    if (!ImGui::IsPopupOpen("###quitbusy")) ImGui::OpenPopup("###quitbusy");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!fl::BeginDialog(name)) return;
    auto close = [&]() { S.quitBusyAsk = false; ImGui::CloseCurrentPopup(); };
    if (!ui::IsBusy()) {   // it ended while the question was open: nothing left to abort
        close();
        ImGui::EndPopup();
        if (!AskUnsavedBeforeQuit()) S.quitApproved = true;
        return;
    }
    float bw = 0.0f;
    if (job) {
        const bool keep = S.job.CanKeepProgress();
        const char* keepIt = tr("Conservar y salir", "Keep and quit");
        const char* dropIt = tr("Eliminar y salir", "Delete and quit");
        const char* goOn = tr("Seguir convirtiendo", "Keep converting");
        const float row = DialogRow({keepIt, dropIt, goOn}, bw);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + row);
        ImGui::TextUnformatted(tr("¿Abortar la conversión y salir?", "Abort the conversion and quit?"));
        ImGui::TextColored(fl::T.textDim, "%s", keep
            ? tr("Si conserva el progreso, podrá reanudarla más tarde con los mismos ajustes.", "If you keep the progress, you can resume it later with the same settings.")
            : tr("Los paquetes cifrados no se pueden reanudar.", "Encrypted packages cannot be resumed."));
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 8 * s));
        auto abort = [&](bool discard) { S.queueRun = false; S.job.Cancel(discard); S.quitAfterAbort = true; close(); };
        ImGui::BeginDisabled(!keep);
        if (fl::AccentButton(keepIt, ImVec2(bw, 0))) abort(false);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (fl::SubtleButton(dropIt, ImVec2(bw, 0))) abort(true);
        ImGui::SameLine();
        if (fl::SubtleButton(goOn, ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            S.job.SetPaused(S.abortWasPaused);
            close();
        }
    } else {
        const char* leave = tr("Cancelar y salir", "Cancel and quit");
        const char* stay = tr("Seguir", "Carry on");
        DialogRow({leave, stay}, bw);
        ImGui::TextUnformatted(tr("¿Cancelar la tarea y salir?", "Cancel the task and quit?"));
        ImGui::Dummy(ImVec2(0, 8 * s));
        if (fl::SubtleButton(leave, ImVec2(bw, 0))) {
            S.toolCancel = true;
            close();
            if (!AskUnsavedBeforeQuit()) S.quitApproved = true;
        }
        ImGui::SameLine();
        if (fl::AccentButton(stay, ImVec2(bw, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) close();
    }
    ImGui::EndPopup();
}

void DrawJobVerification();   // ui_verifier.inc
void DrawVerifyKeyRow(float rowW);
void DrawDcpInfo(const std::string& folder);
#ifdef WINDCP_PLAYER
void DrawJobVerification() {}
#endif
#ifdef WINDCP_VERIFIER
void DrawJobVerification() {}
#endif

// Progress of the running (or just finished) conversion: a clear blue bar, the stages and a live monitor of the frames going into the DCP.
void DrawProgressPanel(float rowW) {
    const float s = fl::Scale();
    const JobState st = S.job.State();
    if (st == JobState::Idle) {   // nothing started: an empty bar, no percentage
        fl::Section(tr("Progreso", "Progress"));
        fl::BeginCard("progress");
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = 26 * s;
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), ImGui::ColorConvertFloat4ToU32(fl::T.control), h * 0.5f);
        const char* idle = tr("En espera", "Idle");
        const ImVec2 ts = ImGui::CalcTextSize(idle);
        d->AddText(ImVec2(p0.x + (w - ts.x) * 0.5f, p0.y + (h - ts.y) * 0.5f), ImGui::ColorConvertFloat4ToU32(fl::T.textDim), idle);
        ImGui::Dummy(ImVec2(w, h));
        fl::EndCard();
        return;
    }

    const int64_t done = S.job.FramesDone(), total = S.job.FramesTotal();
    const int stage = S.job.Stage();
    // Overall percentage: none while preparing, frames 0-96 %, DCP packaging 96-100 %.
    float pct = 0.0f;
    if (st == JobState::Done) pct = 100.0f;
    else if (stage == 1) pct = total > 0 ? 96.0f * (float)std::min<double>(1.0, (double)done / (double)total) : 0.0f;
    else if (stage == 2) pct = 97.0f;
    else if (stage >= 3) pct = 99.0f;
    // the check of the written DCP has the bar to itself, from 0 to 100
    const bool verifying = st == JobState::Running && stage == 3;
    if (verifying) pct = 100.0f * (float)S.job.VerifyFraction();
    if (st == JobState::Failed || st == JobState::Cancelled) pct = std::max(pct, total > 0 ? 96.0f * (float)std::min<double>(1.0, (double)done / (double)total) : 0.0f);
    const bool running = st == JobState::Running;
    static double frozen = 0.0;   // elapsed time stays put once the job has ended
    const double secs = running ? (frozen = std::chrono::duration<double>(std::chrono::steady_clock::now() - S.started).count() - S.job.PausedSeconds()) : frozen;
    const bool paused = running && S.job.Paused();
    const int64_t made = done - S.job.FramesResumed();
    // Speed of the last half minute, not of the whole job: the preparation and the changes of pace of the material would
    // otherwise stay in the figure to the end. `secs` leaves pauses out, so these marks do too.
    static std::vector<std::pair<double, int64_t>> marks;   // seconds, frames made
    static double eta = -1.0, etaAt = 0.0, recent = 0.0;
    static std::chrono::steady_clock::time_point marksOf;
    if (marksOf != S.started) { marksOf = S.started; marks.clear(); eta = -1.0; etaAt = recent = 0.0; }
    if (running && stage == 1 && made > 0 && !S.job.Paused()) {
        if (marks.empty() || secs - marks.back().first >= 0.5) marks.push_back({secs, made});
        while (marks.size() > 2 && secs - marks.front().first > 30.0) marks.erase(marks.begin());
        const double span = secs - marks.front().first;
        if (span >= 3.0 && made > marks.front().second) {
            recent = (double)(made - marks.front().second) / span;
            const double fresh = (double)std::max<int64_t>(0, total - done) / recent;
            if (eta < 0) { eta = fresh; etaAt = secs; }
            else if (secs - etaAt >= 0.5) {   // counts down on its own and leans towards the new figure, so it does not jump
                eta = std::max(0.0, eta - (secs - etaAt)) * 0.8 + fresh * 0.2;
                etaAt = secs;
            }
        }
    }
    const double fps = recent > 0 ? recent : (secs > 0 && made > 0 ? made / secs : 0.0);

    fl::Section(paused ? tr("En pausa", "Paused") : verifying ? tr("Verificando el DCP", "Verifying the DCP") : running ? tr("Convirtiendo", "Converting") : (st == JobState::Done ? tr("Conversión terminada", "Conversion finished")
                                                                                  : (st == JobState::Cancelled ? tr("Conversión abortada", "Conversion aborted") : tr("Conversión con error", "Conversion failed"))));
    fl::BeginCard("progress");
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ---- the bar ----
    {
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = 26 * s, r = h * 0.5f;
        const ImU32 track = ImGui::ColorConvertFloat4ToU32(fl::T.control);
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), track, r);
        const float fw = std::max(pct > 0.0f ? h * 0.9f : 0.0f, w * pct / 100.0f);
        ImVec4 base = st == JobState::Failed ? fl::T.danger : (st == JobState::Cancelled || paused ? fl::T.warning : fl::T.accent);
        if (fw > 0.0f) {
            dl->AddRectFilled(p0, ImVec2(p0.x + fw, p0.y + h), ImGui::ColorConvertFloat4ToU32(base), r);
            dl->AddRectFilled(ImVec2(p0.x + 3 * s, p0.y + 2 * s), ImVec2(p0.x + fw - 3 * s, p0.y + h * 0.48f), IM_COL32(255, 255, 255, 42), r);   // soft highlight
            if (running && !paused && fw > 2 * r + 4 * s) {   // a light band travelling along the filled part
                const float t = (float)std::fmod(ImGui::GetTime() * 0.55, 1.0);
                const float x0 = p0.x + r, x1 = p0.x + fw - r;
                const float bx = x0 - 70 * s + ((x1 - x0) + 140 * s) * t;
                dl->PushClipRect(ImVec2(x0, p0.y), ImVec2(x1, p0.y + h), true);
                dl->AddRectFilledMultiColor(ImVec2(bx, p0.y), ImVec2(bx + 70 * s, p0.y + h), IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 55),
                                            IM_COL32(255, 255, 255, 55), IM_COL32(255, 255, 255, 0));
                dl->PopClipRect();
            }
        }
        char txt[32];
        std::snprintf(txt, sizeof(txt), "%.0f %%", pct);
        if (running && stage == 0) std::snprintf(txt, sizeof(txt), "%s", tr("Preparando...", "Preparing..."));
        const ImVec2 ts = ImGui::CalcTextSize(txt);
        dl->AddText(ImVec2(p0.x + (w - ts.x) * 0.5f, p0.y + (h - ts.y) * 0.5f), fw > w * 0.5f ? IM_COL32(255, 255, 255, 255) : ImGui::ColorConvertFloat4ToU32(fl::T.text), txt);
        ImGui::Dummy(ImVec2(w, h));
    }
    ImGui::Dummy(ImVec2(0, 4 * s));

    // ---- stages ----
    {
        static const int kShown[4] = {0, 1, 2, 3};
        for (int i = 0; i < 4; ++i) {
            const int k = kShown[i];
            const bool finished = st == JobState::Done || stage > k;
            const bool active = running && stage == k;
            const ImVec4 c = finished ? fl::T.success : (active ? fl::T.accent : fl::T.textFaint);
            if (i) SameLineIfFits(ImGui::CalcTextSize(ConversionJob::StageLabel(k)).x + 26 * s, 18 * s);
            ImGui::TextColored(c,"%s", finished ? ICON_CHECK : (active ? ICON_REFRESH : "·"));
            ImGui::SameLine(0, 5 * s);
            ImGui::TextColored(active ? fl::T.text : fl::T.textDim, "%s", ConversionJob::StageLabel(k));
        }
    }
    // ---- numbers ----
    {
        char b[200];
        auto clock = [](double t) {
            const long long n = (long long)(t + 0.5);
            char c[32];
            if (n >= 3600) std::snprintf(c, sizeof(c), "%lld:%02lld:%02lld", n / 3600, n / 60 % 60, n % 60);
            else std::snprintf(c, sizeof(c), "%02lld:%02lld", n / 60, n % 60);
            return std::string(c);
        };
        if (running && stage == 1 && total > 0)
            std::snprintf(b, sizeof(b), "%lld / %lld %s   ·   %.1f fps   ·   %s %s   ·   %s %s", (long long)done, (long long)total, tr("fotogramas", "frames"), fps,
                          tr("faltan para los fotogramas", "left for the frames"), eta >= 0 ? clock(eta).c_str() : tr("calculando...", "working it out..."),
                          tr("transcurrido", "elapsed"), clock(secs).c_str());
        else if (running && total > 0)
            std::snprintf(b, sizeof(b), "%lld / %lld %s   ·   %s %s", (long long)done, (long long)total, tr("fotogramas", "frames"), tr("transcurrido", "elapsed"), clock(secs).c_str());
        else
            std::snprintf(b, sizeof(b), "%lld / %lld %s", (long long)done, (long long)total, tr("fotogramas", "frames"));
        ImGui::TextColored(fl::T.textDim, "%s", b);
    }
    ImGui::Dummy(ImVec2(0, 6 * s));

    // ---- messages ----
    {
        const bool wide = true;
        ImGui::BeginGroup();
        const char* statusText = "";
        ImVec4 statusColor = fl::T.textDim;
        switch (st) {
        case JobState::Running:
            statusText = paused ? tr("En pausa.", "Paused.") : verifying ? tr("Verificando...", "Verifying...") : tr("Convirtiendo...", "Converting...");
            statusColor = paused ? fl::T.warning : fl::T.accent;
            break;
        case JobState::Done:      statusText = tr("DCP completado.", "DCP complete."); statusColor = fl::T.success; break;
        case JobState::Failed:    statusText = tr("Error.", "Error."); statusColor = fl::T.danger; break;
        case JobState::Cancelled: statusText = tr("Abortado.", "Aborted."); statusColor = fl::T.warning; break;
        default: break;
        }
        ImGui::PushFont(fl::fontSubtitle);
        ImGui::TextColored(statusColor, "%s", statusText);
        ImGui::PopFont();
        const std::string msg = S.job.Message();
        if (!msg.empty()) {
            ImGui::PushTextWrapPos(wide ? 0 : 0);
            ImGui::TextColored(fl::T.textDim, "%s", msg.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (running) {
            if (!verifying) DrawRunButtons("panel", 160 * s);   // the check below brings its own
        } else if (st == JobState::Done && !S.job.OutputFolder().empty()) {
            if (fl::SubtleButton((std::string(tr("Abrir carpeta", "Open folder")) + "##popen").c_str(), ImVec2(160 * s, 0)))
                ShellExecuteW(nullptr, L"open", S.job.OutputFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            std::vector<std::string> checked;
            VerifyResult ignored;
            bool done = false;
            S.job.VerifyReportNow(checked, ignored, done);
            if (!done) {   // not verified on writing: otherwise the result and its Verify button are below
                ImGui::SameLine();
                if (fl::SubtleButton((std::string(tr("Verificar", "Verify")) + "##pverify").c_str(), ImVec2(130 * s, 0))) StartVerify(S.job.OutputFolder());
            }
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(ICON_PLAY) + "  " + tr("Reproducir", "Play") + "##pplay").c_str(), ImVec2(150 * s, 0))) {
                CopyTo(S.playerDir, sizeof(S.playerDir), WideToUtf8(S.job.OutputFolder()));
                OpenInPlayer();
                S.monMode = 1;
            }
        }
        ImGui::EndGroup();
    }
    fl::EndCard();
    DrawJobVerification();
}


void DrawToolsTabs();
enum class Note { Info, Tip, Limit, Error };   // the floating notices (ui_toasts.inc)
void Notify(Note kind, const std::string& text, bool process = false, bool openTips = false);
#include "ui_project.inc"

// Files dragged onto the window go where their kind belongs: a project opens, a DCP folder or a video becomes the input
// (more than one: the rest follow as clips), subtitles are attached.
void TakeDroppedFiles() {
    std::vector<std::string> files;
    files.swap(g_drop);
    if (S.job.State() == JobState::Running) { S.lastError = tr("No se puede cambiar el proyecto durante una conversión.", "The project cannot change while a conversion runs."); return; }
    std::sort(files.begin(), files.end());   // Explorer gives them in no useful order
    bool haveMain = false;
    std::string subtitle;
    for (const std::string& p : files) {
        const size_t dot = p.find_last_of('.'), slash = p.find_last_of("\\/");
        std::string ext = dot != std::string::npos && (slash == std::string::npos || dot > slash) ? p.substr(dot + 1) : std::string();
        for (char& c : ext) c = (char)std::tolower((unsigned char)c);
        const bool folder = (GetFileAttributesW(Utf8ToWide(p).c_str()) & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (ext == "wdcp") { OpenProjectFile(Utf8ToWide(p)); S.page = Page::Convert; return; }
        if (ext == "srt" || ext == "vtt" || ext == "ass" || ext == "ssa" || ext == "idx" || ext == "sup" || ext == "sub") { if (subtitle.empty() || ext == "idx") subtitle = p; continue; }
        if (folder && !IsDcpFolder(Utf8ToWide(p))) { S.lastError = tr("Esa carpeta no es un DCP: arrastre un archivo de vídeo, audio, imagen o subtítulos.", "That folder is not a DCP: drop a video, audio, picture or subtitle file."); continue; }
        if (!haveMain) {
            haveMain = true;
            if (folder) { MountDcp(p, false); continue; }
            CopyTo(S.input, sizeof(S.input), p);
            if (!S.title[0]) {
                std::string name = p.substr(slash + 1);
                name = name.substr(0, name.find_last_of('.'));
                CopyTo(S.title, sizeof(S.title), name);
            }
            RefreshInfo();
        } else {
            State::ClipUi c;
            c.path = p;
            ProbeClip(c);
            S.clips.push_back(c);
        }
    }
    if (!subtitle.empty()) { CopyTo(S.subtitle, sizeof(S.subtitle), subtitle); S.subMode = 1; }
    if (haveMain || !subtitle.empty()) { S.page = Page::Convert; S.monMode = 0; S.lastError.clear(); }
}
#include "ui_toasts.inc"
#include "ui_wizard.inc"
#include "ui_tips.inc"
#include "ui_about.inc"

void DrawConvertPage() {
    const float s = fl::Scale();
    const bool busy = S.job.State() == JobState::Running;
    const float rowW = RowWidth();
    switch (S.convTab) {
    case 0: DrawTabSource(rowW, busy); break;
    case 1: DrawTabPicture(rowW, busy); break;
    case 2: DrawTabSound(rowW, busy); break;
    case 3: DrawTabSubtitles(rowW, busy); break;
    case 4: DrawTabPackage(rowW, busy); break;
    case 5: DrawTabReels(rowW, busy); break;
    case 6: DrawTabMetadata(rowW, busy); break;
    default:
        DrawRunCard(rowW, busy);
        break;
    }
}

// KDM: a key delivery message for one cinema (its certificate) and a validity window.
std::wstring RecipientsPath() {
    PWSTR appdata = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) { dir = std::wstring(appdata) + L"\\WinDCP"; CoTaskMemFree(appdata); }
    if (dir.empty()) return L"";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\recipients.txt";
}

void LoadRecipients() {
    S.recipients.clear();
    S.recipientsLoaded = true;
    const std::wstring p = RecipientsPath();
    if (p.empty()) return;
    std::ifstream f(p);
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        std::string name, cert, on, tz, place;
        std::getline(ss, name, '|'); std::getline(ss, cert, '|'); std::getline(ss, on, '|'); std::getline(ss, tz, '|'); std::getline(ss, place, '|');
        std::string cinema;
        std::getline(ss, cinema, '|');
        std::string trusted;
        std::getline(ss, trusted, '|');
        if (cert.empty()) continue;
        State::RecUi r;
        r.name = name;
        r.cert = cert;
        r.on = on != "0";
        int off = 0;
        if (!tz.empty() && ParseUtcOffset(tz, off)) CopyTo(r.tz, sizeof(r.tz), FormatUtcOffset(off));
        CopyTo(r.place, sizeof(r.place), place);
        CopyTo(r.cinema, sizeof(r.cinema), cinema);
        r.trusted = trusted;
        S.recipients.push_back(r);
    }
}

void SaveRecipients() {
    const std::wstring p = RecipientsPath();
    if (p.empty()) return;
    std::ofstream f(p, std::ios::trunc);
    f << "# WinDCP cinemas (KDM recipients): screen|certificate|selected|UTC offset|place|cinema|trusted devices\n";
    for (const State::RecUi& r : S.recipients) f << r.name << "|" << r.cert << "|" << (r.on ? 1 : 0) << "|" << r.tz << "|" << r.place << "|" << r.cinema << "|" << r.trusted << "\n";
}

void DrawKdmCard(float rowW) {
    const float s = fl::Scale();
    if (!S.recipientsLoaded) LoadRecipients();
    fl::Section(tr("KDM (mensaje de claves)", "KDM (key delivery message)"));
    fl::BeginCard("kdm");
    fl::BeginRow(ICON_SHIELD, tr("Tipo de KDM", "KDM type"),
                 tr("Si tiene dudas, Modified Transitional 1. Los tipos DCI añaden el autenticador de contenido; «specific» y «multiple» listan dispositivos de confianza",
                    "If in doubt, Modified Transitional 1. The DCI types add the content authenticator; “specific” and “multiple” list trusted devices"), rowW);
    static int form = 0;
    static char trusted[1024] = "";
    static std::vector<std::string> moreTrusted;
    static char nameTemplate[160] = "", outDir[512] = "";
    static KdmOptions baseOptions;
    static bool perCinema = false, zipCinema = false;
    const char* forms[] = {"Modified Transitional 1", "Multiple Modified Transitional 1", "DCI Any", "DCI Specific"};
    ImGui::SetNextItemWidth(rowW);
    fl::Combo("##kdmform", &form, forms, 4);
    fl::EndRow();
    fl::RowSeparator();
    if (form == 1 || form == 3) {
        fl::BeginRow(ICON_FOLDER, tr("Dispositivo de confianza", "Trusted device"), tr("Certificado de otro equipo (procesador de sonido...)", "Certificate of another device (sound processor...)"), rowW);
        PathField("kdmtrust", trusted, sizeof(trusted), rowW, [](std::string& p) { return BrowseCertificate(p); });
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir otro dispositivo", "Add another device") + "##addtrust").c_str(), ImVec2(260 * s, 0))) {
            std::string p;
            if (BrowseCertificate(p)) moreTrusted.push_back(p);
        }
        for (size_t i = 0; i < moreTrusted.size(); ++i) {
            ImGui::PushID((int)i + 17500);
            if (fl::SubtleButton((std::string(ICON_DELETE) + "##td").c_str(), ImVec2(44 * s, 0))) { moreTrusted.erase(moreTrusted.begin() + i); ImGui::PopID(); break; }
            ImGui::SameLine();
            ImGui::TextColored(fl::T.textDim, "%s", moreTrusted[i].c_str());
            ImGui::PopID();
        }
        fl::EndRow();
        fl::RowSeparator();
    }
    {
        KdmOptions ko;
        ko.formulation = form;
        if (form == 1 || form == 3) {
            if (trusted[0]) ko.trusted.push_back(Utf8ToWide(trusted));
            for (const std::string& t : moreTrusted) ko.trusted.push_back(Utf8ToWide(t));
        }
        ko.nameTemplate = nameTemplate;
        ko.outDir = Utf8ToWide(outDir);
        SetKdmOptions(ko);
        baseOptions = ko;
    }
    fl::BeginRow(ICON_EDIT, tr("Nombre de los KDM", "KDM file names"),
                 tr("Vacío: <DCP>_KDM_<destinatario>. Marcadores: {title} {cinema} {screen} {recipient} {from} {to}", "Empty: <DCP>_KDM_<recipient>. Markers: {title} {cinema} {screen} {recipient} {from} {to}"), rowW);
    ImGui::SetNextItemWidth(rowW);
    ImGui::InputText("##kdmname", nameTemplate, sizeof(nameTemplate));
    fl::EndRow();
    fl::RowSeparator();
    fl::BeginRow(ICON_FOLDER, tr("Carpeta de salida de los KDM", "KDM output folder"), tr("Vacía: junto al DCP", "Empty: next to the DCP"), rowW);
    PathField("kdmout", outDir, sizeof(outDir), rowW, [](std::string& p) { return BrowseFolder(p); });
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_FOLDER, tr("DCP cifrado", "Encrypted DCP"),
                 tr("Carpeta de un DCP creado aquí con «Cifrar» (junto a ella debe estar el archivo _KEYS.txt)",
                    "Folder of a DCP made here with “Encrypt” (its _KEYS.txt file must be next to it)"), rowW);
    if (!S.kdmDcp[0] && S.job.State() == JobState::Done && !S.job.OutputFolder().empty() && S.encrypt)
        CopyTo(S.kdmDcp, sizeof(S.kdmDcp), WideToUtf8(S.job.OutputFolder()));
    ImGui::SetNextItemWidth(rowW - 110 * s);
    ImGui::InputText("##kdmdcp", S.kdmDcp, sizeof(S.kdmDcp));
    FollowDcp(S.kdmDcp);
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##kdmdcpb").c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (BrowseFolder(p)) CopyTo(S.kdmDcp, sizeof(S.kdmDcp), p);
    }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_SHIELD, tr("Certificado de la sala", "Cinema certificate"),
                 tr("Certificado del servidor o proyector (PEM o CER, RSA 2048)", "Certificate of the server or projector (PEM or CER, RSA 2048)"), rowW);
    ImGui::SetNextItemWidth(rowW - 110 * s);
    ImGui::InputText("##kdmcert", S.kdmCert, sizeof(S.kdmCert));
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##kdmcertb").c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (BrowseCertificate(p)) CopyTo(S.kdmCert, sizeof(S.kdmCert), p);
    }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_TIMER, tr("Validez (hora de la sala)", "Validity (cinema's local time)"),
                 tr("Desde y hasta, AAAA-MM-DD o AAAA-MM-DDTHH:MM, en la hora local de la sala; a la derecha su huso respecto a UTC (por ejemplo +02:00 o -03:00)",
                    "From and until, YYYY-MM-DD or YYYY-MM-DDTHH:MM, in the cinema's local time; on the right its offset from UTC (for example +02:00 or -03:00)"), rowW);
    ImGui::SetNextItemWidth(rowW * 0.34f);
    ImGui::InputText("##kdmfrom", S.kdmFrom, sizeof(S.kdmFrom));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(rowW * 0.34f);
    ImGui::InputText("##kdmto", S.kdmTo, sizeof(S.kdmTo));
    SameLineIfFits(std::max(rowW * 0.2f, ImGui::CalcTextSize("+00:00").x + 30 * s), ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(std::max(rowW * 0.2f, ImGui::CalcTextSize("+00:00").x + 30 * s));
    ImGui::InputText("##kdmtz", S.kdmTz, sizeof(S.kdmTz));
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_EDIT, tr("Marcas forenses", "Forensic marking"),
                 tr("Desmarcar desactiva el marcado forense de imagen o de audio en la sala", "Unticking disables picture or audio forensic marking in the cinema"), rowW);
    fl::Check(tr("Imagen", "Picture"), &S.kdmPicMark);
    ImGui::SameLine();
    fl::Check(tr("Audio", "Audio"), &S.kdmAudMark);
    fl::EndRow();
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (fl::AccentButton(tr("Generar KDM", "Make KDM"), ImVec2(180 * s, 0))) {
        std::wstring out;
        std::string info, err;
        int tz = 0;
        if (!ParseUtcOffset(S.kdmTz, tz)) { S.kdmOk = false; S.kdmResult = tr("Huso no válido (use +02:00, -0330, UTC+5:45)", "Invalid offset (use +02:00, -0330, UTC+5:45)"); }
        else {
            S.kdmOk = CreateKdmForDcp(Utf8ToWide(S.kdmDcp), Utf8ToWide(S.kdmCert), S.kdmFrom, S.kdmTo, S.kdmPicMark, S.kdmAudMark, out, info, err, tz);
            S.kdmResult = S.kdmOk ? info + "\n" + WideToUtf8(out) : err;
            if (S.kdmOk) LogLine(tr("KDM escrita: ", "KDM written: ") + WideToUtf8(out));
        }
    }
    SameLineIfFits(280 * s);
    if (fl::SubtleButton(tr("Generar DKDM (claves guardadas)", "Make DKDM (stored keys)"), ImVec2(280 * s, 0))) {
        std::wstring out;
        std::string info, err;
        S.kdmOk = CreateDkdmForDcp(Utf8ToWide(S.kdmDcp), out, info, err);
        S.kdmResult = S.kdmOk ? info + "\n" + WideToUtf8(out) : err;
        if (S.kdmOk) { LogLine(tr("DKDM escrita: ", "DKDM written: ") + WideToUtf8(out)); CopyTo(S.kdmDkdm, sizeof(S.kdmDkdm), WideToUtf8(out)); }
    }
    if (!S.kdmResult.empty() && S.kdmOk) {   // a failure is written in red under its card
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(S.kdmOk ? fl::T.success : fl::T.danger, "%s", S.kdmResult.c_str());
        ImGui::PopTextWrapPos();
    }
    fl::EndCard();

    fl::Section(tr("Salas guardadas: KDM para varias a la vez", "Saved cinemas: KDMs for several at once"));
    fl::BeginCard("kdmrec");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Base de datos de salas: guarde el certificado de cada una con su huso horario (respecto a UTC) y un lugar o nota. Las fechas de arriba se leen como la hora local de CADA sala, así el KDM empieza a su hora aunque estén en países distintos. El huso es fijo: ponga el vigente en esas fechas (el horario de verano cambia el desfase). La lista se guarda en su perfil.", "Cinema database: save each certificate with its time zone (offset from UTC) and a place or note. The dates above are read as the LOCAL time of EACH cinema, so every KDM starts at its own time even in different countries. The offset is fixed: enter the one in force on those dates (daylight saving changes it). The list is kept in your profile."));
    ImGui::PopTextWrapPos();
    int delR = -1;
    bool changed = false;
    for (size_t i = 0; i < S.recipients.size(); ++i) {
        ImGui::PushID((int)i + 17000);
        changed |= fl::Check(S.recipients[i].name.empty() ? S.recipients[i].cert.c_str() : S.recipients[i].name.c_str(), &S.recipients[i].on);
        tips::Offer("##rcon");
        const float cinW = std::max(150 * s, ImGui::CalcTextSize(tr("cine (agrupa salas)", "cinema (groups screens)")).x + 24 * s);
        SameLineIfFits(cinW, ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(std::min(cinW, ImGui::GetContentRegionAvail().x));
        ImGui::InputTextWithHint("##rccin", tr("cine (agrupa salas)", "cinema (groups screens)"), S.recipients[i].cinema, sizeof(S.recipients[i].cinema));
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
        SameLineIfFits(std::max(88 * s, ImGui::CalcTextSize("+00:00").x + 24 * s), ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(std::max(88 * s, ImGui::CalcTextSize("+00:00").x + 24 * s));
        ImGui::InputTextWithHint("##rctz", "+00:00", S.recipients[i].tz, sizeof(S.recipients[i].tz));
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            int off = 0;
            if (ParseUtcOffset(S.recipients[i].tz, off)) CopyTo(S.recipients[i].tz, sizeof(S.recipients[i].tz), FormatUtcOffset(off));
            else CopyTo(S.recipients[i].tz, sizeof(S.recipients[i].tz), "+00:00");
            changed = true;
        }
        SameLineIfFits(200 * s, ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(std::min(200 * s, ImGui::GetContentRegionAvail().x));
        ImGui::InputTextWithHint("##rcpl", tr("lugar o notas", "place or notes"), S.recipients[i].place, sizeof(S.recipients[i].place));
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < 104 * s) ImGui::NewLine();   // a long name leaves no room for the buttons
        {
            std::string& list = S.recipients[i].trusted;
            const int devices = list.empty() ? 0 : 1 + (int)std::count(list.begin(), list.end(), ';');
            if (fl::SubtleButton((std::string("+") + std::to_string(devices) + "##rctd").c_str(), ImVec2(52 * s, 0))) {
                std::string p;
                if (BrowseCertificate(p)) { list += (list.empty() ? "" : ";") + p; changed = true; }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", tr("Dispositivos de confianza de esta sala (clic para añadir, clic derecho para vaciar). Los usan los tipos «Multiple» y «DCI Specific».", "Trusted devices of this screen (click to add, right-click to clear). Used by the “Multiple” and “DCI Specific” types."), list.c_str());
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { list.clear(); changed = true; }
        }
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(ICON_DELETE) + "##rcd").c_str(), ImVec2(44 * s, 0))) delR = (int)i;
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textFaint, "%s", S.recipients[i].cert.c_str());
        ImGui::PopTextWrapPos();
        {
            static std::map<std::string, std::string> warnings;   // read once per certificate
            auto it = warnings.find(S.recipients[i].cert);
            if (it == warnings.end()) it = warnings.emplace(S.recipients[i].cert, RecipientCertWarning(Utf8ToWide(S.recipients[i].cert))).first;
            if (!it->second.empty()) ImGui::TextColored(ImVec4(0.95f, 0.66f, 0.24f, 1.0f), "%s", it->second.c_str());
        }
        ImGui::PopID();
    }
    if (delR >= 0) { S.recipients.erase(S.recipients.begin() + delR); changed = true; }
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir sala (certificado)", "Add cinema (certificate)") + "##addrec").c_str(), ImVec2(280 * s, 0))) {
        std::string p;
        if (BrowseCertificate(p)) {
            std::string name = p.substr(p.find_last_of("\\/") + 1);
            name = name.substr(0, name.find_last_of('.'));
            S.recipients.push_back({name, p, true});
            changed = true;
        }
    }
    SameLineIfFits(320 * s);
    if (fl::SubtleButton((std::string(ICON_FOLDER) + "  " + tr("Añadir carpeta", "Add a folder") + "##addrecdir").c_str(), ImVec2(320 * s, 0))) {
        std::string dir;
        if (BrowseFolder(dir)) {
            std::error_code ec;
            int added = 0;
            const std::filesystem::path root(Utf8ToWide(dir));
            for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec)) {
                std::wstring ext = entry.path().extension().wstring();
                for (wchar_t& c : ext) c = (wchar_t)towlower(c);
                if (ext != L".pem" && ext != L".cer" && ext != L".crt" && ext != L".der") continue;
                const std::string path = WideToUtf8(entry.path().wstring()), name = WideToUtf8(entry.path().stem().wstring());
                bool known = false;
                for (const State::RecUi& r : S.recipients) known |= r.cert == path;
                if (!known) {
                    State::RecUi r;
                    r.name = name;
                    r.cert = path;
                    // the subfolder of a certificate names its cinema
                    const std::filesystem::path sub = entry.path().parent_path().lexically_relative(root);
                    if (sub != L".") CopyTo(r.cinema, sizeof(r.cinema), WideToUtf8(sub.wstring()));
                    S.recipients.push_back(r);
                    ++added;
                    changed = true;
                }
            }
            LogLine(tr("Certificados añadidos de la carpeta: ", "Certificates added from the folder: ") + std::to_string(added));
        }
    }
    if (changed) SaveRecipients();
    ImGui::Dummy(ImVec2(0, 4 * s));
    fl::Check(tr("Una carpeta por cine", "One folder per cinema"), &perCinema);
    ImGui::SameLine();
    fl::Check(tr("Un ZIP por cine", "One ZIP per cinema"), &zipCinema);
    static std::vector<std::string> moreSources;   // other films of the same order: DCP folders or DKDM files
    {
        int delS = -1;
        for (size_t i = 0; i < moreSources.size(); ++i) {
            ImGui::PushID((int)i + 17800);
            ImGui::TextColored(fl::T.text, "%s", moreSources[i].substr(moreSources[i].find_last_of("\\/") + 1).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", moreSources[i].c_str());
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(ICON_DELETE) + "##msd").c_str(), ImVec2(44 * s, 0))) delS = (int)i;
            ImGui::PopID();
        }
        if (delS >= 0) moreSources.erase(moreSources.begin() + delS);
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Otro DCP cifrado", "Another encrypted DCP") + "##msadd").c_str(), ImVec2(230 * s, 0))) { std::string p; if (BrowseFolder(p)) moreSources.push_back(p); }
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Un DKDM", "A DKDM") + "##msaddk").c_str(), ImVec2(160 * s, 0))) { std::string p; if (BrowseCertificate(p)) moreSources.push_back(p); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Las salas marcadas reciben una KDM de la carpeta de arriba y otra de cada elemento de esta lista.", "The ticked cinemas get a KDM of the folder above and one of each item in this list."));
    }
    if (fl::AccentButton(tr("Generar KDM para las marcadas", "Make KDMs for the ticked ones"), ImVec2(300 * s, 0))) {
        std::string report;
        int ok = 0, bad = 0;
        std::map<std::string, std::vector<std::pair<std::wstring, std::string>>> byCinema;
        std::vector<std::string> sources;
        if (S.kdmDcp[0]) sources.push_back(S.kdmDcp);
        sources.insert(sources.end(), moreSources.begin(), moreSources.end());
        if (sources.empty()) sources.push_back(std::string());   // reports the missing folder
        for (const std::string& source : sources)
        for (const State::RecUi& r : S.recipients) {
            if (!r.on) continue;
            const bool dkdm = source.size() > 4 && _stricmp(source.c_str() + source.size() - 4, ".xml") == 0;
            const std::string label = r.name + (sources.size() > 1 ? "  [" + source.substr(source.find_last_of("\\/") + 1) + "]" : std::string());
            const std::string cinema = r.cinema[0] ? r.cinema : r.name;
            KdmOptions ko = baseOptions;
            ko.cinema = cinema;
            ko.screen = r.name;
            if (form == 1 || form == 3) {
                std::stringstream devices(r.trusted);
                for (std::string d; std::getline(devices, d, ';');)
                    if (!d.empty()) ko.trusted.push_back(Utf8ToWide(d));
            }
            if (perCinema) {
                std::wstring base = ko.outDir;
                if (base.empty()) {
                    base = Utf8ToWide(sources.front());
                    while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
                    base += L"_KDMs";
                }
                ko.outDir = base + L"\\" + Utf8ToWide(SafeFileName(cinema));
            }
            SetKdmOptions(ko);
            std::wstring out;
            std::string info, err;
            int off = 0;
            ParseUtcOffset(r.tz, off);
            const bool made = dkdm ? CreateKdmFromDkdm(Utf8ToWide(source), Utf8ToWide(r.cert), S.kdmFrom, S.kdmTo, S.kdmPicMark, S.kdmAudMark, out, info, err, off)
                                   : CreateKdmForDcp(Utf8ToWide(source), Utf8ToWide(r.cert), S.kdmFrom, S.kdmTo, S.kdmPicMark, S.kdmAudMark, out, info, err, off);
            if (made) { ++ok; report += "OK  " + label + ": " + WideToUtf8(out) + "\n"; const size_t warn = info.find('\n'); if (warn != std::string::npos) report += "      " + info.substr(warn + 1) + "\n"; LogLine(tr("KDM escrita: ", "KDM written: ") + WideToUtf8(out)); byCinema[cinema].push_back({out, WideToUtf8(out.substr(out.find_last_of(L"\\/") + 1))}); }
            else { ++bad; report += "ERROR  " + label + ": " + err + "\n"; }
        }
        SetKdmOptions(baseOptions);
        if (zipCinema)
            for (const auto& group : byCinema) {
                const std::wstring first = group.second.front().first;
                const std::wstring zip = first.substr(0, first.find_last_of(L"\\/") + 1) + Utf8ToWide(SafeFileName(group.first)) + L"_KDM.zip";
                std::string zerr;
                if (WriteZipStore(zip, group.second, zerr)) report += "ZIP  " + WideToUtf8(zip) + "\n";
                else { ++bad; report += "ERROR  ZIP: " + zerr + "\n"; }
            }
        S.kdmOk = bad == 0 && ok > 0;
        S.kdmResult = ok + bad == 0 ? std::string(tr("Marque al menos una sala.", "Tick at least one cinema.")) : report;
    }
    fl::EndCard();

    fl::Section(tr("DKDM: KDM desde claves guardadas", "DKDM: KDMs from stored keys"));
    fl::BeginCard("dkdm");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Un DKDM es un KDM dirigido al certificado de WinDCP (el de «Certificados»). Con él se guardan las claves del DCP sin dejar la carpeta ni el archivo _KEYS.txt, y de él se sacan KDM para cualquier sala. Solo se abren DKDM hechos para este certificado; un DKDM de otra entidad necesita la clave privada de su destinatario.",
                                              "A DKDM is a KDM addressed to WinDCP's own certificate (the one under “Certificates”). It keeps the DCP's keys without the folder or its _KEYS.txt file, and KDMs for any cinema can be made from it. Only DKDMs made for this certificate can be opened; a DKDM of another entity needs its recipient's private key."));
    ImGui::PopTextWrapPos();
    fl::BeginRow(ICON_FOLDER, tr("Archivo DKDM", "DKDM file"), tr("El .xml generado arriba (o uno guardado antes)", "The .xml made above (or one saved earlier)"), rowW);
    ImGui::SetNextItemWidth(rowW - 110 * s);
    ImGui::InputText("##dkdmfile", S.kdmDkdm, sizeof(S.kdmDkdm));
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(tr("Examinar", "Browse")) + "##dkdmb").c_str(), ImVec2(96 * s, 0))) {
        std::string p;
        if (BrowseCertificate(p)) CopyTo(S.kdmDkdm, sizeof(S.kdmDkdm), p);
    }
    fl::EndRow();
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (fl::AccentButton(tr("KDM desde el DKDM", "KDM from the DKDM"), ImVec2(430 * s, 0))) {
        std::wstring out;
        std::string info, err;
        int tz = 0;
        if (!ParseUtcOffset(S.kdmTz, tz)) { S.kdmOk = false; S.kdmResult = tr("Huso no válido (use +02:00, -0330, UTC+5:45)", "Invalid offset (use +02:00, -0330, UTC+5:45)"); }
        else {
            S.kdmOk = CreateKdmFromDkdm(Utf8ToWide(S.kdmDkdm), Utf8ToWide(S.kdmCert), S.kdmFrom, S.kdmTo, S.kdmPicMark, S.kdmAudMark, out, info, err, tz);
            S.kdmResult = S.kdmOk ? info + "\n" + WideToUtf8(out) : err;
            if (S.kdmOk) LogLine(tr("KDM escrita: ", "KDM written: ") + WideToUtf8(out));
        }
    }
    if (!S.kdmResult.empty() && S.kdmOk) {   // a failure is written in red under its card
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(S.kdmOk ? fl::T.success : fl::T.danger, "%s", S.kdmResult.c_str());
        ImGui::PopTextWrapPos();
    }
    fl::EndCard();
}

std::string Timecode(int64_t frame, int fps) {
    if (fps <= 0) fps = 24;
    char b[40];
    const int64_t sec = frame / fps;
    std::snprintf(b, sizeof(b), "%02d:%02d:%02d:%02d", (int)(sec / 3600), (int)((sec / 60) % 60), (int)(sec % 60), (int)(frame % fps));
    return b;
}

// Keys can be typed in two places (Source > DCP keys and Monitor > KDM and OV): both are tried, the one that belongs to
// this use first.
bool OpenWithKeys(DcpPlayer& player, const std::string& dir, std::string& err) {
    const bool input = S.input[0] && dir == std::string(S.input);
    const std::string first = input && S.dcpKey[0] ? S.dcpKey : S.playerKeys, second = first == S.dcpKey ? S.playerKeys : S.dcpKey;
    const std::string ov = input && S.dcpOv[0] ? S.dcpOv : S.playerOv;
    if (player.Open(Utf8ToWide(dir), err, Utf8ToWide(first), Utf8ToWide(ov))) return true;
    if (second.empty() || second == first) return false;
    std::string other;
    if (player.Open(Utf8ToWide(dir), other, Utf8ToWide(second), Utf8ToWide(ov))) { err.clear(); return true; }
    if (first.empty()) err = other;
    return false;
}

void OpenInPlayer() {
    S.playerErr.clear();
    S.player.Pause();
    PreviewRelease(S.playerTex);
    S.playerTex = nullptr;
    S.playerTexW = S.playerTexH = 0;
    S.playerShown = S.playerRequested = -1;
    std::string err;
    if (!OpenWithKeys(S.player, S.playerDir, err)) { S.playerErr = err; return; }
    S.player.SetVolume(S.playerVolume);
    S.player.SetQuality(S.playerQuality);
    S.player.SetUseGpu(S.playerGpu);
    S.player.RequestFrame(0);
}

void DrawCueOverlay(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int64_t pos, const std::vector<SubCue>& cues) {
    const float w = p1.x - p0.x, h = p1.y - p0.y;
    ImFont* font = ImGui::GetFont();
    for (const SubCue& c : cues) {
        if (pos < c.in) break;
        if (pos >= c.out) continue;
        for (const SubLine& l : c.lines) {
            const float px = std::max(10.0f, h * (float)l.size / 792.0f);
            const ImVec2 sz = font->CalcTextSizeA(px, 100000.0f, 0.0f, l.text.c_str());
            const float hx = w * (float)l.hpos / 100.0f, vy = h * (float)l.vpos / 100.0f;
            const float x = l.halign == 0 ? p0.x + hx : (l.halign == 2 ? p1.x - hx - sz.x : p0.x + (w - sz.x) * 0.5f + hx);
            const float y = l.valign == 1 ? p0.y + vy : (l.valign == 2 ? p0.y + (h - sz.y) * 0.5f + vy : p1.y - vy - sz.y);
            float alpha = 1.0f;
            if (c.fadeIn > 0) alpha = std::min(alpha, (float)(pos - c.in) / (float)c.fadeIn);
            if (c.fadeOut > 0) alpha = std::min(alpha, (float)(c.out - pos) / (float)c.fadeOut);
            const int a = (int)(255 * std::clamp(alpha, 0.0f, 1.0f));
            const ImU32 col = IM_COL32((l.rgb >> 16) & 255, (l.rgb >> 8) & 255, l.rgb & 255, a);
            const ImU32 edge = IM_COL32((l.effectRgb >> 16) & 255, (l.effectRgb >> 8) & 255, l.effectRgb & 255, a);
            const float o = std::max(1.0f, px * 0.04f);
            if (l.effect == 2) dl->AddText(font, px, ImVec2(x + o * 1.5f, y + o * 1.5f), edge, l.text.c_str());
            if (l.effect == 1)
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy)
                        if (dx || dy) dl->AddText(font, px, ImVec2(x + dx * o, y + dy * o), edge, l.text.c_str());
            dl->AddText(font, px, ImVec2(x, y), col, l.text.c_str());
        }
    }
}

void DrawSubtitleOverlay(ImDrawList* dl, ImVec2 p0, ImVec2 p1, int64_t pos, DcpPlayer& player) { DrawCueOverlay(dl, p0, p1, pos, player.Subtitles()); }


// Show playlist (SPL): DCPs played one after the other. Saved as a plain text file, one folder per line.
void DrawSplCard(float rowW) {
    const float s = fl::Scale();
    fl::Section(tr("Lista de reproducción (SPL)", "Show playlist (SPL)"));
    fl::BeginCard("spl");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(fl::T.textDim, "%s", tr("Varios DCP que se reproducen uno tras otro. Guarde la lista en un archivo .spl para repetir la sesión.", "Several DCPs played one after the other. Save the list as an .spl file to repeat the session."));
    ImGui::PopTextWrapPos();
    int remove = -1, up = -1, play = -1;
    for (size_t i = 0; i < S.spl.size(); ++i) {
        ImGui::PushID((int)i + 11000);
        const bool cur = (int)i == S.splCur;
        ImGui::TextColored(cur ? fl::T.accent : fl::T.textDim, "%s %d", cur ? ICON_PLAY : " ", (int)i + 1);
        ImGui::SameLine();
        ImGui::TextColored(fl::T.text, "%s", S.spl[i].substr(S.spl[i].find_last_of("\\/") + 1).c_str());
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(ICON_PLAY) + "##splp").c_str(), ImVec2(40 * s, 0))) play = (int)i;
        ImGui::SameLine();
        if (i > 0 && fl::SubtleButton((std::string(tr("Subir", "Up")) + "##splu").c_str(), ImVec2(70 * s, 0))) up = (int)i;
        ImGui::SameLine();
        if (fl::SubtleButton((std::string(ICON_DELETE) + "##spld").c_str(), ImVec2(40 * s, 0))) remove = (int)i;
        ImGui::PopID();
    }
    if (remove >= 0) { S.spl.erase(S.spl.begin() + remove); if (S.splCur >= (int)S.spl.size()) S.splCur = -1; }
    if (up > 0) std::swap(S.spl[(size_t)up], S.spl[(size_t)up - 1]);
    if (play >= 0) {
        S.splCur = play;
        S.splPlaying = true;
        CopyTo(S.playerDir, sizeof(S.playerDir), S.spl[(size_t)play]);
        OpenInPlayer();
        if (S.player.IsOpen()) S.player.Play();
    }
    if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir DCP", "Add DCP") + "##spladd").c_str(), ImVec2(170 * s, 0))) {
        std::string p;
        if (BrowseFolder(p)) S.spl.push_back(p);
    }
    ImGui::SameLine();
    if (S.playerDir[0] && fl::SubtleButton((std::string(tr("Añadir el abierto", "Add the open one")) + "##spladdcur").c_str(), ImVec2(190 * s, 0))) S.spl.push_back(S.playerDir);
    if (!S.spl.empty() && fl::AccentButton((std::string(tr("Reproducir lista", "Play list")) + "##splgo").c_str(), ImVec2(180 * s, 0))) {
        S.splCur = 0;
        S.splPlaying = true;
        CopyTo(S.playerDir, sizeof(S.playerDir), S.spl[0]);
        OpenInPlayer();
        if (S.player.IsOpen()) S.player.Play();
    }
    if (fl::SubtleButton((std::string(ICON_SAVE) + "  " + tr("Guardar", "Save") + "##splsave").c_str(), ImVec2(130 * s, 0))) {
        if (S.spl.empty()) Notify(Note::Error, tr("La lista está vacía: añada al menos un DCP.", "The playlist is empty: add at least one DCP."));
        else {
        std::string p;
        wchar_t file[4096] = {};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = trw(L"Lista de reproducción (*.spl)\0*.spl\0\0", L"Show playlist (*.spl)\0*.spl\0\0");
        ofn.lpstrDefExt = L"spl";
        ofn.lpstrFile = file;
        ofn.nMaxFile = (DWORD)std::size(file);
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
        if (GetSaveFileNameW(&ofn)) {
            FILE* f = _wfopen(file, L"wb");
            if (f) { fputs("# WinDCP show playlist\n", f); for (const std::string& d : S.spl) { fputs(d.c_str(), f); fputs("\n", f); } fclose(f); }
        }
        }
    }
    ImGui::SameLine();
    if (fl::SubtleButton((std::string(ICON_OPEN) + "  " + tr("Abrir lista", "Open list") + "##splopen").c_str(), ImVec2(150 * s, 0))) {
        std::string p;
        if (BrowseWith(p, trw(L"Lista de reproducción (*.spl)\0*.spl\0\0", L"Show playlist (*.spl)\0*.spl\0\0"))) {
            std::ifstream f(Utf8ToWide(p));
            S.spl.clear();
            for (std::string line; std::getline(f, line);) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (!line.empty() && line[0] != '#') S.spl.push_back(line);
            }
            S.splCur = -1;
        }
    }
    fl::EndCard();
}

bool MonitorLocked();      // a DCP is being verified: the monitor only shows it (after ui_verifier.inc)
#include "ui_meters.inc"
#include "ui_monitor.inc"
#ifdef WINDCP_PLAYER
#include "ui_player.inc"
#endif
#ifndef WINDCP_PLAYER
#include "ui_verifier.inc"
#endif
#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)
void StartVerify(const std::wstring& folder) {
    S.page = Page::Tools;
    S.toolsTab = 6;
    if (g_ver.running) return;
    CopyTo(S.tVerify, sizeof(S.tVerify), WideToUtf8(folder));
    StartVerifier();
}
#else
void StartVerify(const std::wstring&) {}
#endif
#include "ui_timeline.inc"

bool MonitorLocked() {
#if defined(WINDCP_PLAYER)
    return false;
#else
    return VerifyChecking() || (S.job.State() == JobState::Running && S.job.Stage() == 3);
#endif
}

// While a DCP is verified the monitor runs through its frames and the playhead of the timeline goes with them.
void FollowVerify() {
#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)
    static bool was = false;
    static std::string dir;
    static double next = 0.0;
    // the DCP of the Verify tool, or the one a conversion has just written and is checking
    const bool ofJob = S.job.State() == JobState::Running && S.job.Stage() == 3;
    const bool checking = VerifyChecking() || ofJob;
    const double part = ofJob ? S.job.VerifyFraction() : VerifyFraction();
    auto seek = [&](double at) {
        if (!S.player.IsOpen() || S.playerDir != dir) return;
        const int64_t last = std::max<int64_t>(0, S.player.Info().frames - 1);
        S.player.Seek(std::clamp<int64_t>((int64_t)(at * (double)last), 0, last));
        S.playerRequested = -1;
    };
    if (checking && !was) {
        dir = ofJob ? WideToUtf8(S.job.OutputFolder()) : std::string(S.tVerify);
        next = 0.0;
        if ((ofJob || S.job.State() != JobState::Running) && IsDcpFolder(Utf8ToWide(dir))) {
            S.monPlaying = false;
            S.monAudio.Stop();
            // with nothing else loaded the DCP also goes to the timeline, to be looked at; a project is left as it is
            if (!ofJob && (!S.input[0] || IsDcpFolder(Utf8ToWide(S.input))) && dir != S.input) DoMountDcp(dir, true);
            else {
                CopyTo(S.playerDir, sizeof(S.playerDir), dir);
                OpenInPlayer();
                S.monMode = 1;
            }
            S.playerErr.clear();   // an encrypted package without its keys is still verified, with nothing to show
            if (!ofJob) {
                tl::T.open = true;
                tl::T.scroll = 0.0;
                tl::T.toTop = true;
            }
        }
    }
    if (checking && ImGui::GetTime() >= next) {   // ten times a second is enough to see it move
        next = ImGui::GetTime() + 0.1;
        seek(part);
    }
    if (!checking && was && part >= 0.999) seek(1.0);
    was = checking;
#endif
}

// ============================================================================================================
// Tools page: the OpenDCP-style tools, integrated. Everything runs locally on a worker thread.
// ============================================================================================================

void StartToolJob(const std::string& name, std::function<bool(const ToolContext&, std::string&)> fn) {
    JoinTool();
    if (S.toolBusy) return;
    S.toolBusy = true;
    S.toolCancel = false;
    S.toolPct = 0;
    {
        std::lock_guard<std::mutex> lock(S.toolMutex);
        S.toolLines.clear();
        S.toolName = name;
        S.toolResult.clear();
        S.toolDone = false;
    }
    S.toolThread = std::thread([fn, name] {
        ToolContext ctx;
        ctx.log = [](const std::string& l) {
            LogLine(l);
            std::lock_guard<std::mutex> lock(S.toolMutex);
            S.toolLines.push_back(l);
        };
        ctx.progress = [](double p) { S.toolPct = (int)std::lround(std::clamp(p, 0.0, 1.0) * 100.0); };
        ctx.cancel = &S.toolCancel;
        std::string err;
        const bool ok = fn(ctx, err);
        {
            std::lock_guard<std::mutex> lock(S.toolMutex);
            S.toolOk = ok;
            S.toolResult = ok ? std::string() : err;
            S.toolDone = true;
        }
        S.toolBusy = false;
    });
}

void DrawToolRunCard() {
    const float s = fl::Scale();
    std::string name, result;
    bool done, ok;
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(S.toolMutex);
        name = S.toolName;
        result = S.toolResult;
        done = S.toolDone;
        ok = S.toolOk;
        const size_t from = S.toolLines.size() > 10 ? S.toolLines.size() - 10 : 0;
        lines.assign(S.toolLines.begin() + (std::ptrdiff_t)from, S.toolLines.end());
    }
    if (name.empty()) return;
    fl::Section(tr("Resultado", "Result"));
    fl::BeginCard("toolrun");
    ImGui::TextColored(fl::T.text, "%s", ToolLabel(name).c_str());
    const bool busy = S.toolBusy;
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = 10 * s;
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), ImGui::ColorConvertFloat4ToU32(fl::T.control), h * 0.5f);
        const float pct = done ? (ok ? 100.0f : (float)S.toolPct.load()) : (float)S.toolPct.load();
        if (pct > 0) dl->AddRectFilled(p0, ImVec2(p0.x + w * pct / 100.0f, p0.y + h), ImGui::ColorConvertFloat4ToU32(ok && done ? fl::T.success : fl::T.accent), h * 0.5f);
        ImGui::Dummy(ImVec2(w, h));
    }
    for (const std::string& l : lines) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", l.c_str());
        ImGui::PopTextWrapPos();
    }
    if (busy) {
        if (fl::SubtleButton((std::string(tr("Cancelar", "Cancel")) + "##toolcancel").c_str(), ImVec2(150 * s, 0))) S.toolCancel = true;
    } else if (done) {
        ImGui::TextColored(ok ? fl::T.success : fl::T.danger, "%s", ok ? tr("Terminado.", "Finished.") : (std::string(tr("Error: ", "Error: ")) + ToolError(result)).c_str());
    }
    fl::EndCard();
}

DcpSettings ToolDcpSettings(const char* outRoot, const char* title, int standard, int kind, int fpsIndex) {
    DcpSettings d;
    const std::string safe = SafeFileName(title[0] ? title : "DCP");
    d.folder = Utf8ToWide(outRoot[0] ? std::string(outRoot) : DefaultOutputFolder()) + L"\\" + Utf8ToWide(safe);
    d.title = title[0] ? title : "DCP";
    d.interop = standard == 1;
    int nKinds = 0;
    const ContentKindInfo* kinds = ContentKinds(nKinds);
    d.contentKind = kinds[std::clamp(kind, 0, nKinds - 1)].name;
    d.frameRate = kFps[std::clamp(fpsIndex, 0, kFpsCount - 1)];
    d.issuer = S.issuer;
    d.creator = S.creator;
    return d;
}

void KindCombo(const char* id, int* kind, float w) {
    int nKinds = 0;
    const ContentKindInfo* kinds = ContentKinds(nKinds);
    std::vector<const char*> names;
    for (int i = 0; i < nKinds; ++i) names.push_back(KindLabel(kinds[i].name));
    ImGui::SetNextItemWidth(w);
    fl::Combo(id, kind, names.data(), nKinds);
}

void DrawToolsTabs() {
    static const char* tabsEs[] = {"J2K + WAV a DCP", "Extraer de MXF", "Ensamblar DCP", "Subtítulos a DCP", "KDM", "Certificados", "Verificar", "DCP a DCP", "Copiar y exportar"};
    static const char* tabsEn[] = {"J2K + WAV to DCP", "Extract from MXF", "Assemble DCP", "Subtitles to DCP", "KDM", "Certificates", "Verify", "DCP to DCP", "Copy and export"};
    fl::Tabs("toolstabs", &S.toolsTab, CurrentLang() == Lang::Es ? tabsEs : tabsEn, 9);
}

void DrawToolsPage() {
    const float s = fl::Scale();
    const bool busy = S.toolBusy;
    const float rowW = RowWidth();
    static const char* fpsItems[] = {"24", "25", "30", "48", "50", "60", "96", "100", "120", "16", "20"};
    static const char* stds[] = {"SMPTE", "Interop"};

    if (S.toolsTab == 0) {
        fl::Section(tr("Códigos J2K y audio a DCP", "J2K codestreams and audio to DCP"));
        fl::BeginCard("t0");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Para proyectos que ya tienen la imagen codificada (por ejemplo desde DaVinci, Resolve o un renderizador propio): una carpeta con un archivo .j2c por fotograma y, opcionalmente, un WAV de 48 kHz. Se crean los MXF y el DCP completo.",
                                                   "For projects that already have encoded picture (for example from DaVinci Resolve or your own renderer): a folder with one .j2c file per frame and, optionally, a 48 kHz WAV. The MXF files and the whole DCP are created."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("Carpeta de códigos J2K", "J2K codestream folder"), tr("Archivos .j2c, .j2k o .jp2 ordenados por nombre", ".j2c, .j2k or .jp2 files sorted by name"), rowW);
        PathField("j2k", S.tJ2k, sizeof(S.tJ2k), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_VOLUME, tr("Audio (opcional)", "Audio (optional)"), tr("WAV de 16, 24 o 32 bits y 48 kHz, hasta 16 canales en posiciones DCP", "16, 24 or 32-bit 48 kHz WAV, up to 16 channels in DCP positions"), rowW);
        PathField("wav", S.tWav, sizeof(S.tWav), rowW, [](std::string& p) { return BrowseWav(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Carpeta de salida", "Output folder"), "", rowW);
        PathField("t0out", S.tOut, sizeof(S.tOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_EDIT, tr("Título y formato", "Title and format"), tr("Título, estándar, tipo de contenido y fotogramas por segundo", "Title, standard, content kind and frame rate"), rowW);
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##t0title", S.tTitle, sizeof(S.tTitle));
        fl::Segmented("t0std", &S.tStd, stds, 2, rowW * 0.5f);
        KindCombo("##t0kind", &S.tKind, rowW);
        ImGui::SetNextItemWidth(rowW * 0.3f);
        fl::Combo("##t0fps", &S.tFps, fpsItems, kFpsCount);
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Crear DCP", "Create DCP"), ImVec2(180 * s, 0)) && !busy) {
            if (!S.tJ2k[0]) { S.toolResult = tr("Elija la carpeta de códigos J2K.", "Choose the J2K folder."); S.toolDone = true; S.toolOk = false; S.toolName = "J2K + WAV"; }
            else {
                EssenceOptions o;
                o.settings = ToolDcpSettings(S.tOut, S.tTitle, S.tStd, S.tKind, S.tFps);
                o.j2kFolder = Utf8ToWide(S.tJ2k);
                o.wav = Utf8ToWide(S.tWav);
                StartToolJob("J2K + WAV", [o](const ToolContext& c, std::string& e) { return DcpFromEssence(o, c, e); });
            }
        }
        fl::EndCard();
    } else if (S.toolsTab == 1) {
        if (S.tMxfInfoFor != S.tMxf && !ImGui::IsAnyItemActive()) {
            S.tMxfInfoFor = S.tMxf;
            MxfSummary m;
            std::string e;
            S.tMxfInfo = S.tMxf[0] ? (DescribeMxf(Utf8ToWide(S.tMxf), m, e) ? m.kind + ": " + m.text + "\n" + m.assetId + (m.encrypted ? tr("\nid de clave ", "\nkey id ") + m.keyId : std::string()) : e) : std::string();
        }
        MxfSummary m;
        std::string dummy;
        const bool have = S.tMxf[0] && DescribeMxf(Utf8ToWide(S.tMxf), m, dummy);
        fl::Section(tr("Extraer de un MXF", "Extract from an MXF"));
        fl::BeginCard("t1");
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("Archivo MXF", "MXF file"), tr("MXF de imagen, de sonido o de subtítulos de un DCP", "Picture, sound or subtitle MXF of a DCP"), rowW);
        PathField("mxf", S.tMxf, sizeof(S.tMxf), rowW, [](std::string& p) { return BrowseMxf(p); });
        if (!S.tMxfInfo.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(have ? fl::T.textDim : fl::T.danger, "%s", S.tMxfInfo.c_str()); ImGui::PopTextWrapPos(); }
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_SHIELD, tr("Clave (si está cifrado)", "Key (if encrypted)"),
                     tr("32 dígitos hexadecimales, o el archivo _KEYS.txt que WinDCP guarda junto a un DCP cifrado", "32 hex digits, or the _KEYS.txt file WinDCP saves next to an encrypted DCP"), rowW);
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##keyhex", S.tKeyHex, sizeof(S.tKeyHex));
        PathField("keyfile", S.tKeyFile, sizeof(S.tKeyFile), rowW, [](std::string& p) { return BrowseKeys(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, have && m.kind == "sound" ? tr("Archivo WAV de salida", "Output WAV file") : tr("Carpeta de salida", "Output folder"),
                     tr("Imagen: un .j2c por fotograma. Sonido: un WAV de 24 bits. Subtítulos: el XML y las fuentes.", "Picture: one .j2c per frame. Sound: a 24-bit WAV. Subtitles: the XML and the fonts."), rowW);
        PathField("exout", S.tExOut, sizeof(S.tExOut), rowW, [&](std::string& p) { return have && m.kind == "sound" ? BrowseWav(p) : BrowseFolder(p); });
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (!have) ImGui::TextColored(fl::T.textDim, "%s", tr("Elija un archivo MXF para activar el botón.", "Choose an MXF file to enable the button."));
        ImGui::BeginDisabled(!have || busy);
        const char* label = !have ? tr("Extraer", "Extract") : (m.kind == "picture" ? tr("Extraer fotogramas J2K", "Extract J2K frames") : (m.kind == "sound" ? tr("Extraer a WAV", "Extract to WAV") : tr("Extraer subtítulos", "Extract subtitles")));
        if (fl::AccentButton(label, ImVec2(240 * s, 0)) && have && !busy) {
            KeySource ks;
            ks.hex = S.tKeyHex;
            ks.keyFile = Utf8ToWide(S.tKeyFile);
            const std::wstring in = Utf8ToWide(S.tMxf);
            std::string outStr = S.tExOut;
            if (outStr.empty()) {   // default: next to the MXF
                std::string base = S.tMxf;
                base = base.substr(0, base.find_last_of('.'));
                outStr = m.kind == "sound" ? base + ".wav" : base + "_" + m.kind;
            }
            const std::wstring out = Utf8ToWide(outStr);
            const std::string kind = m.kind;
            StartToolJob(kind, [=](const ToolContext& c, std::string& e) {
                if (kind == "picture") return ExtractPicture(in, out, ks, c, e);
                if (kind == "sound") return ExtractSound(in, out, ks, c, e);
                return ExtractSubtitles(in, out, ks, c, e);
            });
        }
        ImGui::EndDisabled();
        fl::EndCard();
    } else if (S.toolsTab == 2) {
        if (S.tReels.empty()) S.tReels.push_back({});
        fl::Section(tr("Ensamblar un DCP con MXF existentes", "Assemble a DCP from existing MXF files"));
        fl::BeginCard("t2");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Copia los MXF a una carpeta nueva y escribe CPL, PKL, ASSETMAP y VOLINDEX. La imagen es obligatoria; el sonido y los subtítulos (SMPTE) son opcionales. Los MXF cifrados se mantienen cifrados y el CPL se firma.",
                                                   "Copies the MXF files into a new folder and writes CPL, PKL, ASSETMAP and VOLINDEX. Picture is required; sound and subtitles (SMPTE) are optional. Encrypted MXF files stay encrypted and the CPL is signed."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        int del = -1;
        for (size_t i = 0; i < S.tReels.size(); ++i) {
            State::AsmReel& r = S.tReels[i];
            ImGui::PushID((int)i + 7000);
            ImGui::Dummy(ImVec2(0, 4 * s));
            ImGui::TextColored(fl::T.accent, "%s %d", tr("Bobina", "Reel"), (int)i + 1);
            const float fw = ImGui::GetContentRegionAvail().x - 8 * s;
            ImGui::TextColored(fl::T.textDim, "%s", tr("MXF de imagen (obligatorio)", "Picture MXF (required)"));
            PathField("p", r.pic, sizeof(r.pic), fw, [](std::string& p) { return BrowseMxf(p); });
            ImGui::TextColored(fl::T.textDim, "%s", tr("MXF de sonido (opcional)", "Sound MXF (optional)"));
            PathField("s", r.snd, sizeof(r.snd), fw, [](std::string& p) { return BrowseMxf(p); });
            ImGui::TextColored(fl::T.textDim, "%s", tr("MXF de subtítulos (opcional, SMPTE)", "Subtitle MXF (optional, SMPTE)"));
            PathField("u", r.sub, sizeof(r.sub), fw, [](std::string& p) { return BrowseMxf(p); });
            if (S.tReels.size() > 1 && fl::SubtleButton((std::string(ICON_DELETE) + "##rd").c_str(), ImVec2(44 * s, 0))) del = (int)i;
            ImGui::PopID();
        }
        if (del >= 0) S.tReels.erase(S.tReels.begin() + del);
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir bobina", "Add reel") + "##addreel").c_str(), ImVec2(200 * s, 0))) S.tReels.push_back({});
        ImGui::Dummy(ImVec2(0, 6 * s));
        fl::BeginRow(ICON_FOLDER, tr("Carpeta de salida", "Output folder"), "", rowW);
        PathField("t2out", S.tOut, sizeof(S.tOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_EDIT, tr("Título y tipo", "Title and kind"), tr("Estándar de los MXF: SMPTE o Interop (deben coincidir)", "Standard of the MXF files: SMPTE or Interop (they must match)"), rowW);
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##t2title", S.tTitle, sizeof(S.tTitle));
        fl::Segmented("t2std", &S.tStd, stds, 2, rowW * 0.5f);
        KindCombo("##t2kind", &S.tKind, rowW);
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Ensamblar DCP", "Assemble DCP"), ImVec2(200 * s, 0)) && !busy) {
            AssembleOptions o;
            o.settings = ToolDcpSettings(S.tOut, S.tTitle, S.tStd, S.tKind, 0);
            for (const State::AsmReel& r : S.tReels) {
                if (!r.pic[0]) continue;
                o.reels.push_back({Utf8ToWide(r.pic), Utf8ToWide(r.snd), Utf8ToWide(r.sub)});
            }
            if (o.reels.empty()) { S.toolName = "Assemble"; S.toolResult = tr("Añada al menos un MXF de imagen.", "Add at least one picture MXF."); S.toolDone = true; S.toolOk = false; }
            else StartToolJob("Assemble", [o](const ToolContext& c, std::string& e) { return AssembleDcp(o, c, e); });
        }
        fl::EndCard();
    } else if (S.toolsTab == 3) {
        fl::Section(tr("Subtítulos a DCP", "Subtitles to DCP"));
        fl::BeginCard("t3");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Convierte un archivo SRT, VTT o ASS en subtítulos de DCP: SMPTE (XML + MXF con la fuente incrustada) o Interop (XML + fuente). Usa el estilo de la pestaña «Subtítulos» del proyecto.",
                                                   "Converts an SRT, VTT or ASS file to DCP subtitles: SMPTE (XML + MXF with the font embedded) or Interop (XML + font). It uses the style of the Subtitles tab of the project."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("Archivo de subtítulos", "Subtitle file"), "", rowW);
        PathField("t3in", S.tSubIn, sizeof(S.tSubIn), rowW, [](std::string& p) { return BrowseSubtitle(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Carpeta de salida", "Output folder"), "", rowW);
        PathField("t3out", S.tSubOut, sizeof(S.tSubOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_EDIT, tr("Nombre y formato", "Name and format"), tr("Estándar y fotogramas por segundo del DCP al que irán", "Standard and frame rate of the DCP they will go in"), rowW);
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##t3title", S.tSubTitle, sizeof(S.tSubTitle));
        fl::Segmented("t3std", &S.tSubStd, stds, 2, rowW * 0.5f);
        ImGui::SetNextItemWidth(rowW * 0.3f);
        fl::Combo("##t3fps", &S.tSubFps, fpsItems, kFpsCount);
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Convertir", "Convert"), ImVec2(180 * s, 0)) && !busy) {
            if (!S.tSubIn[0]) { S.toolName = "Subtitles"; S.toolResult = tr("Elija un archivo de subtítulos.", "Choose a subtitle file."); S.toolDone = true; S.toolOk = false; }
            else {
                SubtitleToolOptions o;
                o.input = Utf8ToWide(S.tSubIn);
                o.outFolder = Utf8ToWide(S.tSubOut[0] ? std::string(S.tSubOut) : DefaultOutputFolder());
                o.frameRate = kFps[S.tSubFps];
                o.interop = S.tSubStd == 1;
                o.style = BuildJob().subStyle;
                o.title = S.tSubTitle[0] ? S.tSubTitle : "Subtitles";
                o.offsetSec = S.subOffset;
                StartToolJob("Subtitles", [o](const ToolContext& c, std::string& e) { return ConvertSubtitles(o, c, e); });
            }
        }
        fl::EndCard();
    } else if (S.toolsTab == 4) {
        DrawKdmCard(rowW);
    } else if (S.toolsTab == 5) {
        fl::Section(tr("Certificados de firma", "Signing certificates"));
        fl::BeginCard("t5");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("WinDCP firma los CPL y PKL de los DCP cifrados con una cadena de certificados propia (raíz, intermedio y hoja) guardada en su perfil. Para recibir un KDM se usa el certificado de la sala o del servidor, no estos.",
                                                   "WinDCP signs the CPL and PKL of encrypted DCPs with its own certificate chain (root, intermediate and leaf) kept in your profile. To receive a KDM you need the cinema or server certificate, not these."));
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Crear o cargar la cadena", "Create or load the chain"), ImVec2(260 * s, 0))) {
            Signer sg;
            std::string e;
            if (LoadOrCreateSigner(sg, false, e))
                S.tCertInfo = tr("Carpeta: ", "Folder: ") + WideToUtf8(SignerFolder()) + tr("\nHoja: ", "\nLeaf: ") + sg.leaf.subject + tr("\nIntermedio: ", "\nIntermediate: ") + sg.intermediate.subject + tr("\nRaíz: ", "\nRoot: ") + sg.root.subject + tr("\nHuella (hoja): ", "\nThumbprint (leaf): ") + sg.leaf.thumbprint;
            else S.tCertInfo = tr("Error: ", "Error: ") + e;
        }
        if (fl::SubtleButton(tr("Exportar cadena y clave", "Export chain and key"), ImVec2(260 * s, 0))) {
            std::string dir, e;
            if (BrowseFolder(dir))
                S.tCertInfo = ExportSignerChain(Utf8ToWide(dir), e) ? tr("Cadena y clave privada copiadas. Quien tenga leaf.key.pem puede firmar como usted: guárdela bien.", "Chain and private key copied. Whoever holds leaf.key.pem can sign as you: keep it safe.") : tr("Error: ", "Error: ") + e;
        }
        if (fl::SubtleButton(tr("Importar cadena", "Import chain"), ImVec2(260 * s, 0))) {
            std::string dir, e;
            if (BrowseFolder(dir))
                S.tCertInfo = ImportSignerChain(Utf8ToWide(dir), e) ? tr("Cadena importada. La anterior quedó en una carpeta certs-backup junto a ella.", "Chain imported. The previous one is kept in a certs-backup folder beside it.") : tr("Error: ", "Error: ") + e;
        }
        if (fl::SubtleButton((std::string(tr("Abrir carpeta", "Open folder")) + "##certfolder").c_str(), ImVec2(260 * s, 0))) {
            SHCreateDirectoryExW(nullptr, SignerFolder().c_str(), nullptr);   // no chain yet: the folder may not exist
            ShellExecuteW(nullptr, L"open", SignerFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        static bool confirmRenew = false;
        ImGui::Dummy(ImVec2(0, 4 * s));
        if (!confirmRenew) {
            if (fl::SubtleButton((std::string(tr("Renovar certificados", "Renew certificates")) + "##renew").c_str(), ImVec2(260 * s, 0))) confirmRenew = true;
        } else {
            ImGui::TextColored(fl::T.warning, "%s", tr("Se crearán certificados nuevos y los anteriores dejarán de firmar. Los DCP ya hechos no cambian.", "New certificates will be created and the old ones will stop signing. DCPs already made do not change."));
            if (fl::AccentButton(tr("Confirmar renovación", "Confirm renewal"), ImVec2(220 * s, 0))) {
                Signer sg;
                std::string e;
                S.tCertInfo = ReplaceSigner(sg, e) ? tr("Renovados. Hoja: ", "Renewed. Leaf: ") + sg.leaf.subject + tr("\nHuella (hoja): ", "\nThumbprint (leaf): ") + sg.leaf.thumbprint : tr("Error: ", "Error: ") + e;
                confirmRenew = false;
            }
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(tr("Cancelar", "Cancel")) + "##renewno").c_str(), ImVec2(140 * s, 0))) confirmRenew = false;
        }
        ImGui::Dummy(ImVec2(0, 4 * s));
        if (fl::SubtleButton((std::string(tr("Exportar mi certificado", "Export my certificate")) + "##certexp").c_str(), ImVec2(380 * s, 0))) {
            wchar_t file[1024] = L"WinDCP_certificate.pem";
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.lpstrFilter = L"PEM (*.pem)\0*.pem\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = 1024;
            ofn.lpstrDefExt = L"pem";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn)) {
                Signer sg;
                std::string e;
                const bool ok = LoadOrCreateSigner(sg, false, e) && CopyFileW((SignerFolder() + L"\\leaf.pem").c_str(), file, FALSE);
                S.tCertInfo = ok ? std::string(tr("Certificado exportado: ", "Certificate exported: ")) + WideToUtf8(file) : tr("Error: ", "Error: ") + e;
            }
        }
        if (!S.tCertInfo.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(fl::T.textDim, "%s", S.tCertInfo.c_str()); ImGui::PopTextWrapPos(); }
        fl::EndCard();
    } else if (S.toolsTab == 8) {
        fl::Section(tr("Copiar un DCP a un disco y verificarlo", "Copy a DCP to a drive and verify it"));
        fl::BeginCard("t8a");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Copia la carpeta a una unidad (disco USB, recurso de red) y después lee las copias y las compara con las huellas del PKL, para descubrir un disco defectuoso o una copia cortada antes de llevarlo a la sala.",
                                                   "Copies the folder to a drive (USB disk, network share) and then reads the copies back and compares them with the PKL hashes, to find a bad drive or a cut copy before taking it to the cinema."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("DCP", "DCP"), "", rowW);
        PathField("cpsrc", S.tCopySrc, sizeof(S.tCopySrc), rowW, [](std::string& p) { return BrowseFolder(p); });
        FollowDcp(S.tCopySrc);
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Destino", "Destination"), tr("Carpeta o unidad donde se creará la carpeta del DCP", "Folder or drive where the DCP folder will be created"), rowW);
        PathField("cpdst", S.tCopyDst, sizeof(S.tCopyDst), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Copiar y verificar", "Copy and verify"), ImVec2(220 * s, 0)) && !busy) {
            if (!S.tCopySrc[0] || !S.tCopyDst[0]) { S.toolName = "Copy"; S.toolResult = tr("Elija el DCP y el destino.", "Choose the DCP and the destination."); S.toolDone = true; S.toolOk = false; }
            else { const std::wstring a = Utf8ToWide(S.tCopySrc), b = Utf8ToWide(S.tCopyDst); StartToolJob("Copy", [a, b](const ToolContext& c, std::string& e) { return CopyDcpVerified(a, b, c, e); }); }
        }
        fl::EndCard();

        fl::Section(tr("Exportar un DCP a MP4", "Export a DCP to MP4"));
        fl::BeginCard("t8b");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Copia de revisión en H.264 + AAC estéreo, decodificada como el reproductor (con la GPU si hay). No dibuja los subtítulos. Un DCP cifrado necesita su archivo _KEYS.txt junto a la carpeta.",
                                                   "Review copy in H.264 + stereo AAC, decoded like the player does (on the GPU when there is one). It does not draw the subtitles. An encrypted DCP needs its _KEYS.txt file next to the folder."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("DCP", "DCP"), "", rowW);
        PathField("exsrc", S.tExpSrc, sizeof(S.tExpSrc), rowW, [](std::string& p) { return BrowseFolder(p); });
        FollowDcp(S.tExpSrc);
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Archivo de salida", "Output file"),
                     tr("La extensión decide: .mp4 (revisión), .mov (ProRes), .wav (todos los canales), .png / .tif / .dpx (un archivo por fotograma). Debajo, el ancho del vídeo",
                        "The extension decides: .mp4 (review), .mov (ProRes), .wav (every channel), .png / .tif / .dpx (one file per frame). Below, the video width"), rowW);
        PathField("exout", S.tExpOut, sizeof(S.tExpOut), rowW, [](std::string& p) { return BrowseAnyFile(p); });
        ImGui::SetNextItemWidth(rowW * 0.4f >= 180 * s ? rowW * 0.4f : rowW);
        ImGui::InputInt("##exw", &S.tExpWidth, 160, 320);
        S.tExpWidth = std::clamp(S.tExpWidth, 320, 4096);
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_VOLUME, tr("Códec de audio", "Audio codec"), tr("AC-3 es Dolby Digital: conserva el 5.1 del DCP (448 kb/s); AAC es estéreo", "AC-3 is Dolby Digital: keeps the DCP's 5.1 (448 kb/s); AAC is stereo"), rowW);
        static const char* exAudio[] = {"AAC (stereo)", "Dolby Digital AC-3 (5.1)"};
        fl::Combo("##exaud", &S.tExpAudio, exAudio, 2);
        fl::EndRow();
        fl::RowSeparator();
        static int exFrom = 0, exTo = 0;
        static bool exTc = false;
        static char exKeys[1024] = "";
        fl::BeginRow(ICON_TIMER, tr("Tramo y código de tiempo", "Range and timecode"), tr("Primer y último fotograma (0 y 0 = todo); la casilla quema el código de tiempo en la imagen", "First and last frame (0 and 0 = all); the box burns the timecode into the picture"), rowW);
        ImGui::SetNextItemWidth(rowW * 0.3f); ImGui::InputInt("##exfrom", &exFrom, 0, 0);
        ImGui::SameLine(); ImGui::SetNextItemWidth(rowW * 0.3f); ImGui::InputInt("##exto", &exTo, 0, 0);
        exFrom = std::max(0, exFrom); exTo = std::max(0, exTo);
        fl::Check(tr("Código de tiempo", "Timecode"), &exTc);
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_SHIELD, tr("Claves (si está cifrado)", "Keys (if encrypted)"), tr("KDM para WinDCP o _KEYS.txt; vacío = el que esté junto al DCP", "KDM for WinDCP or _KEYS.txt; empty = the one next to the DCP"), rowW);
        PathField("exkeys", exKeys, sizeof(exKeys), rowW, [](std::string& p) { return BrowseAnyFile(p); });
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Exportar", "Export"), ImVec2(200 * s, 0)) && !busy) {
            if (!S.tExpSrc[0] || !S.tExpOut[0]) { S.toolName = "Export"; S.toolResult = tr("Elija el DCP y el archivo de salida.", "Choose the DCP and the output file."); S.toolDone = true; S.toolOk = false; }
            else { const std::wstring a = Utf8ToWide(S.tExpSrc), b = Utf8ToWide(S.tExpOut); ExportOptions o; o.width = S.tExpWidth; o.audioCodec = S.tExpAudio; o.from = exFrom; o.to = exTo; o.burnTimecode = exTc; o.keys = Utf8ToWide(exKeys); StartToolJob("Export", [a, b, o](const ToolContext& c, std::string& e) { return ExportDcp(a, b, o, c, e); }); }
        }
        fl::EndCard();

        fl::Section(tr("Editar los metadatos de un DCP", "Edit the metadata of a DCP"));
        fl::BeginCard("t6edit");
        static char edSrc[1024] = "", edOut[1024] = "", edTitle[256] = "", edAnn[256] = "", edIssuer[128] = "", edCreator[128] = "";
        static int edKind = 0;
        fl::BeginRow(ICON_FOLDER, tr("DCP original", "Original DCP"), tr("Sin cifrar ni firmar; no se modifica", "Not encrypted nor signed; it is not modified"), rowW);
        PathField("edsrc", edSrc, sizeof(edSrc), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        fl::BeginRow(ICON_FOLDER, tr("Carpeta nueva", "New folder"), tr("Debe no existir; los MXF se copian tal cual", "Must not exist; the MXF files are copied as they are"), rowW);
        PathField("edout", edOut, sizeof(edOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        fl::BeginRow(ICON_FONT, tr("Título, anotación, emisor, creador", "Title, annotation, issuer, creator"), tr("Los campos vacíos no cambian", "Empty fields stay as they are"), rowW);
        ImGui::SetNextItemWidth(rowW); ImGui::InputTextWithHint("##edt", tr("título", "title"), edTitle, sizeof(edTitle));
        ImGui::SetNextItemWidth(rowW); ImGui::InputTextWithHint("##eda", tr("anotación", "annotation"), edAnn, sizeof(edAnn));
        ImGui::SetNextItemWidth(rowW); ImGui::InputTextWithHint("##edi", tr("emisor", "issuer"), edIssuer, sizeof(edIssuer));
        ImGui::SetNextItemWidth(rowW); ImGui::InputTextWithHint("##edc", tr("creador", "creator"), edCreator, sizeof(edCreator));
        {
            int n = 0;
            const ContentKindInfo* kinds = ContentKinds(n);
            std::vector<std::string> items{tr("tipo: sin cambios", "kind: unchanged")};
            for (int i = 0; i < n; ++i) items.push_back(KindLabel(kinds[i].name));
            StringCombo("##edk", &edKind, items, rowW);
        }
        fl::EndRow();
        ImGui::Dummy(ImVec2(0, 4 * s));
        if (fl::AccentButton((std::string(tr("Guardar copia editada", "Save the edited copy")) + "##edgo").c_str(), ImVec2(260 * s, 0)) && !busy && edSrc[0] && edOut[0]) {
            DcpEdit d; d.title = edTitle; d.annotation = edAnn; d.issuer = edIssuer; d.creator = edCreator;
            int n = 0;
            const ContentKindInfo* kinds = ContentKinds(n);
            if (edKind > 0 && edKind <= n) d.kind = kinds[edKind - 1].name;
            const std::wstring a = Utf8ToWide(edSrc), b = Utf8ToWide(edOut);
            StartToolJob("Edit DCP", [a, b, d](const ToolContext& c, std::string& e) { return EditDcpMetadata(a, b, d, c, e); });
        }
        fl::EndCard();
    } else if (S.toolsTab == 7) {
        fl::Section(tr("DCP a DCP: reempaquetar", "DCP to DCP: rewrap"));
        fl::BeginCard("t7");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Lee un DCP y lo escribe de nuevo sin recodificar la imagen: cambia entre Interop y SMPTE, añade cifrado o firma, cambia el nombre. El sonido y los subtítulos (con el mismo estándar) pasan tal cual.",
                                                   "Reads a DCP and writes it again without re-encoding the picture: switch between Interop and SMPTE, add encryption or a signature, rename. Sound and subtitles (with the same standard) are carried over."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("DCP de origen", "Source DCP"), tr("Carpeta con ASSETMAP y CPL; si está cifrado, indique la clave abajo", "Folder with ASSETMAP and CPL; if encrypted, give the key below"), rowW);
        PathField("rwin", S.tRwIn, sizeof(S.tRwIn), rowW, [](std::string& p) { return BrowseFolder(p); });
        FollowDcp(S.tRwIn);
        {
            const int n = S.tRwIn[0] ? CountCpls(Utf8ToWide(S.tRwIn)) : 0;
            if (n > 1) { ImGui::SetNextItemWidth(rowW * 0.4f); ImGui::InputInt(tr("CPL (0..)", "CPL (0..)"), &S.tRwCpl, 1, 1); S.tRwCpl = std::clamp(S.tRwCpl, 0, n - 1); }
            else S.tRwCpl = 0;
            if (n > 0) ImGui::TextColored(fl::T.textDim, "%d %s", n, tr("composición(es) en la carpeta", "composition(s) in the folder"));
        }
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_SHIELD, tr("Clave (si está cifrado)", "Key (if encrypted)"), tr("32 dígitos hexadecimales, o el archivo _KEYS.txt", "32 hex digits, or the _KEYS.txt file"), rowW);
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##rwkey", S.tKeyHex, sizeof(S.tKeyHex));
        PathField("rwkeyf", S.tKeyFile, sizeof(S.tKeyFile), rowW, [](std::string& p) { return BrowseKeys(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Salida", "Output"), tr("Carpeta de salida y título del nuevo DCP", "Output folder and title of the new DCP"), rowW);
        PathField("rwout", S.tRwOut, sizeof(S.tRwOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##rwtitle", S.tRwTitle, sizeof(S.tRwTitle));
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_APP, tr("Estándar y seguridad", "Standard and security"), tr("«Igual» conserva el del origen", "“Same” keeps the source's"), rowW);
        const char* stds3[] = {"SMPTE", "Interop", tr("Igual", "Same")};
        fl::Segmented("rwstd", &S.tRwStd, stds3, 3, rowW * 0.8f);
        fl::Check(tr("Cifrar", "Encrypt"), &S.tRwEncrypt);
        ImGui::SameLine();
        fl::Check(tr("Firmar", "Sign"), &S.tRwSign);
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Reempaquetar", "Rewrap"), ImVec2(200 * s, 0)) && !busy) {
            if (!S.tRwIn[0]) { S.toolName = "Rewrap"; S.toolResult = tr("Elija el DCP de origen.", "Choose the source DCP."); S.toolDone = true; S.toolOk = false; }
            else {
                RewrapOptions o;
                o.inFolder = Utf8ToWide(S.tRwIn);
                o.cplIndex = S.tRwCpl;
                o.settings = ToolDcpSettings(S.tRwOut, S.tRwTitle, S.tRwStd == 1 ? 1 : 0, 0, 0);
                if (S.tRwStd == 2) { DcpInfo di; std::string e; if (ReadDcp(o.inFolder, o.cplIndex, di, e)) o.settings.interop = di.interop; }
                o.settings.encrypt = S.tRwEncrypt;
                o.settings.sign = S.tRwSign;
                o.key.hex = S.tKeyHex;
                o.key.keyFile = Utf8ToWide(S.tKeyFile);
                StartToolJob("Rewrap", [o](const ToolContext& c, std::string& e) { return RewrapDcp(o, c, e); });
            }
        }
        fl::EndCard();

        fl::Section(tr("Versión (VF): referenciar un DCP existente", "Version file (VF): reference an existing DCP"));
        fl::BeginCard("t7b");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Crea un DCP suplementario: un CPL nuevo que apunta a la imagen (y el sonido) del DCP original sin copiarlos y añade sonido o subtítulos nuevos (por ejemplo otro idioma). La carpeta nueva solo contiene lo nuevo: hay que entregarla junto con el original.",
                                                   "Creates a supplemental DCP: a new CPL that points to the original picture (and sound) without copying them and adds new sound or subtitles (for example another language). The new folder holds only what is new: deliver it together with the original."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("DCP original (OV)", "Original DCP (OV)"), "", rowW);
        PathField("vfov", S.tVfOv, sizeof(S.tVfOv), rowW, [](std::string& p) { return BrowseFolder(p); });
        FollowDcp(S.tVfOv);
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_EDIT, tr("Contenido nuevo", "New content"), tr("MXF de subtítulos (o XML Interop) y/o de sonido; varias bobinas separadas por comas, en orden", "Subtitle MXF (or Interop XML) and/or sound MXF; several reels separated by commas, in order"), rowW);
        ImGui::TextColored(fl::T.textDim, "%s", tr("subtítulos", "subtitles"));
        ListField("vfsub", S.tVfSub, sizeof(S.tVfSub), rowW, [](std::string& p) { return BrowseAnyFile(p); });
        ImGui::TextColored(fl::T.textDim, "%s", tr("sonido de sustitución", "replacement sound"));
        ListField("vfsnd", S.tVfSound, sizeof(S.tVfSound), rowW, [](std::string& p) { return BrowseMxf(p); });
        fl::EndRow();
        fl::RowSeparator();
        fl::BeginRow(ICON_FOLDER, tr("Salida", "Output"), "", rowW);
        PathField("vfout", S.tOut, sizeof(S.tOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##vftitle", S.tVfTitle, sizeof(S.tVfTitle));
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Crear versión", "Create version"), ImVec2(200 * s, 0)) && !busy) {
            if (!S.tVfOv[0]) { S.toolName = "Version"; S.toolResult = tr("Elija el DCP original.", "Choose the original DCP."); S.toolDone = true; S.toolOk = false; }
            else {
                VersionOptions o;
                o.ovFolder = Utf8ToWide(S.tVfOv);
                o.settings = ToolDcpSettings(S.tOut, S.tVfTitle, 0, 0, 0);
                auto split = [](const char* v) { std::vector<std::wstring> r; std::wstringstream ws(Utf8ToWide(v)); for (std::wstring p; std::getline(ws, p, L',');) { while (!p.empty() && p.front() == L' ') p.erase(0, 1); if (!p.empty()) r.push_back(p); } return r; };
                o.sound = split(S.tVfSound);
                o.subtitles = split(S.tVfSub);
                StartToolJob("Version", [o](const ToolContext& c, std::string& e) { return MakeVersionFile(o, c, e); });
            }
        }
        fl::EndCard();

        fl::Section(tr("Combinar varios DCP en uno", "Combine several DCPs into one"));
        fl::BeginCard("t7c");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Une las bobinas de varios DCP, en este orden, en un solo paquete sin recodificar (por ejemplo cortometrajes o una sesión con tráilers). Deben tener la misma velocidad y tamaño de imagen y el mismo reparto de sonido.",
                                                   "Joins the reels of several DCPs, in this order, into one package without re-encoding (for example short films or a trailer reel). They need the same frame rate, picture size and sound layout."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        int delC = -1, upC = -1;
        for (size_t i = 0; i < S.combine.size(); ++i) {
            ImGui::PushID((int)i + 16000);
            ImGui::TextColored(fl::T.accent, "%d", (int)i + 1);
            ImGui::SameLine();
            ImGui::TextColored(fl::T.text, "%s", S.combine[i].substr(S.combine[i].find_last_of("\\/") + 1).c_str());
            ImGui::SameLine();
            if (i > 0 && fl::SubtleButton((std::string(tr("Subir", "Up")) + "##cu").c_str(), ImVec2(70 * s, 0))) upC = (int)i;
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(ICON_DELETE) + "##cd").c_str(), ImVec2(44 * s, 0))) delC = (int)i;
            ImGui::PopID();
        }
        if (delC >= 0) S.combine.erase(S.combine.begin() + delC);
        if (upC > 0) std::swap(S.combine[(size_t)upC], S.combine[(size_t)upC - 1]);
        if (fl::SubtleButton((std::string(ICON_ADD) + "  " + tr("Añadir DCP", "Add DCP") + "##addcomb").c_str(), ImVec2(170 * s, 0))) { std::string p; if (BrowseFolder(p)) S.combine.push_back(p); }
        ImGui::Dummy(ImVec2(0, 4 * s));
        static bool separate = false;
        fl::Check(tr("Mantener cada uno como composición aparte", "Keep each one as its own composition"), &separate);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Un solo paquete con varias CPL; los archivos se copian sin tocarlos, así que valen las firmas y los KDM.", "One package with several CPLs; the files are copied untouched, so signatures and KDMs stay valid."));
        fl::BeginRow(ICON_FOLDER, tr("Salida", "Output"), tr("Carpeta de salida y título del DCP combinado", "Output folder and title of the combined DCP"), rowW);
        PathField("combout", S.tCombOut, sizeof(S.tCombOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        ImGui::SetNextItemWidth(rowW);
        ImGui::InputText("##combtitle", S.tCombTitle, sizeof(S.tCombTitle));
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Combinar", "Combine"), ImVec2(200 * s, 0)) && !busy) {
            if (S.combine.size() < 2) { S.toolName = "Combine"; S.toolResult = tr("Añada al menos dos DCP.", "Add at least two DCPs."); S.toolDone = true; S.toolOk = false; }
            else if (separate) {
                std::vector<std::wstring> dcps;
                for (const std::string& d : S.combine) dcps.push_back(Utf8ToWide(d));
                const DcpSettings out = ToolDcpSettings(S.tCombOut, S.tCombTitle, 0, 0, 0);
                StartToolJob("Combine", [dcps, out](const ToolContext& c, std::string& e) { return BundleDcps(dcps, out.folder, out.title, c, e); });
            } else {
                RewrapOptions o;
                o.inFolder = Utf8ToWide(S.combine[0]);
                for (size_t i = 1; i < S.combine.size(); ++i) o.moreFolders.push_back(Utf8ToWide(S.combine[i]));
                o.settings = ToolDcpSettings(S.tCombOut, S.tCombTitle, 0, 0, 0);
                { DcpInfo di; std::string e; if (ReadDcp(o.inFolder, 0, di, e)) o.settings.interop = di.interop; }
                o.key.hex = S.tKeyHex;
                o.key.keyFile = Utf8ToWide(S.tKeyFile);
                StartToolJob("Combine", [o](const ToolContext& c, std::string& e) { return RewrapDcp(o, c, e); });
            }
        }
        fl::EndCard();

        fl::Section(tr("DCP MPEG-2 (Interop, formato antiguo)", "MPEG-2 DCP (Interop, old format)"));
        fl::BeginCard("t7m");
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(fl::T.textDim, "%s", tr("Vuelve a codificar un DCP ya hecho como MPEG-2 1920x1080 para equipos anteriores a DCI. Lleva el sonido, no los subtítulos, y solo 24, 25 o 30 fps. El reproductor de WinDCP no lo abre.",
                                                   "Re-encodes a finished DCP as 1920x1080 MPEG-2 for pre-DCI equipment. It carries the sound, not the subtitles, at 24, 25 or 30 fps only. WinDCP's player cannot open it."));
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(busy);
        static char mpegIn[1024] = "", mpegOut[1024] = "";
        fl::BeginRow(ICON_FOLDER, tr("DCP de origen", "Source DCP"), tr("Carpeta de un DCP JPEG 2000", "Folder of a JPEG 2000 DCP"), rowW);
        PathField("mpegin", mpegIn, sizeof(mpegIn), rowW, [](std::string& p) { return BrowseFolder(p); });
        FollowDcp(mpegIn);
        fl::EndRow();
        fl::BeginRow(ICON_FOLDER, tr("Carpeta nueva", "New folder"), tr("Vacío: la de origen con _MPEG2", "Empty: the source with _MPEG2"), rowW);
        PathField("mpegout", mpegOut, sizeof(mpegOut), rowW, [](std::string& p) { return BrowseFolder(p); });
        fl::EndRow();
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (fl::AccentButton(tr("Crear MPEG-2", "Make MPEG-2"), ImVec2(200 * s, 0)) && !busy && mpegIn[0]) {
            std::wstring from = Utf8ToWide(mpegIn);
            while (!from.empty() && (from.back() == L'\\' || from.back() == L'/')) from.pop_back();
            const std::wstring to = mpegOut[0] ? Utf8ToWide(mpegOut) : from + L"_MPEG2";
            const std::string title = WideToUtf8(from.substr(from.find_last_of(L"\\/") + 1));
            StartToolJob("MPEG-2", [from, to, title](const ToolContext& c, std::string& e) { return MakeMpeg2Dcp(from, to, title, c, e); });
        }
        ImGui::Dummy(ImVec2(0, 6 * s));
        fl::RowSeparator();
        static char m2vIn[1024] = "";
        static int m2vFps = 0;
        static const char* m2vRates[] = {"24 fps", "25 fps", "30 fps"};
        ImGui::BeginDisabled(busy);
        fl::BeginRow(ICON_FOLDER, tr("Envolver un .m2v en MXF", "Wrap an .m2v into MXF"), tr("Sin recodificar; el MXF queda junto al archivo y sirve para «Ensamblar»", "No re-encoding; the MXF is written next to the file and can be used in \"Assemble\""), rowW);
        PathField("m2vin", m2vIn, sizeof(m2vIn), rowW, [](std::string& p) { return BrowseAnyFile(p); });
        ImGui::SetNextItemWidth(std::max(rowW * 0.3f, 100 * s));
        fl::Combo("##m2vfps", &m2vFps, m2vRates, 3);
        fl::EndRow();
        ImGui::EndDisabled();
        if (fl::SubtleButton(tr("Envolver en MXF", "Wrap into MXF"), ImVec2(200 * s, 0)) && !busy && m2vIn[0]) {
            const std::wstring from = Utf8ToWide(m2vIn);
            const std::wstring to = from.substr(0, from.find_last_of(L'.')) + L".mxf";
            const int fps = m2vFps == 0 ? 24 : m2vFps == 1 ? 25 : 30;
            StartToolJob("MPEG-2 MXF", [from, to, fps](const ToolContext& c, std::string& e) {
                if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) { e = std::string(tr("ya existe ", "already exists: ")) + WideToUtf8(to); return false; }
                return WrapMpeg2Mxf(from, to, fps, c, e);
            });
        }
        fl::EndCard();
    } else {
        fl::Section(tr("Verificar un DCP", "Verify a DCP"));
        fl::BeginCard("t6");
        fl::BeginRow(ICON_SHIELD, tr("Carpeta del DCP", "DCP folder"), tr("Comprueba estructura, hashes, MXF, perfil JPEG 2000, sonido, subtítulos y firmas. El resultado aparece aquí debajo.",
                                                                           "Checks structure, hashes, MXF, JPEG 2000 profile, sound, subtitles and signatures. The result is shown below."), rowW);
        PathField("ver", S.tVerify, sizeof(S.tVerify), rowW, [](std::string& p) { return BrowseFolder(p); });
        FollowDcp(S.tVerify);
        fl::EndRow();
#ifndef WINDCP_PLAYER
        DrawVerifyKeyRow(rowW);
#endif
        fl::EndCard();
        ImGui::Dummy(ImVec2(0, 6 * s));
#ifndef WINDCP_PLAYER
        DrawDcpInfo(S.tVerify);
        DrawVerifyPanel(300);
#endif
        ImGui::Dummy(ImVec2(0, 6 * s));
        fl::Section(tr("Huella SHA-1 de un archivo", "SHA-1 digest of a file"));
        fl::BeginCard("t6b");
        fl::BeginRow(ICON_INFO, tr("Archivo", "File"), tr("La huella en base64 que usa el PKL de un DCP", "The base64 digest the PKL of a DCP uses"), rowW);
        PathField("hash", S.tHashFile, sizeof(S.tHashFile), rowW, [](std::string& p) { return BrowseAnyFile(p); });
        fl::EndRow();
        ImGui::Dummy(ImVec2(0, 6 * s));
        const bool compute = fl::AccentButton(tr("Calcular", "Compute"), ImVec2(180 * s, 0));
        if (compute && !S.tHashFile[0]) Notify(Note::Error, tr("Elija un archivo.", "Choose a file."));
        if (compute && S.tHashFile[0]) {
            uint64_t size = 0;
            const std::string h = Sha1Base64File(Utf8ToWide(S.tHashFile), size);
            S.tHashResult = h.empty() ? tr("no se puede leer el archivo", "cannot read the file") : h + "  (" + std::to_string(size) + " bytes)";
        }
        if (!S.tHashResult.empty()) ImGui::TextColored(fl::T.textDim, "%s", S.tHashResult.c_str());
        fl::EndCard();
    }
    DrawToolRunCard();
}

void DrawQueuePage() {
    const float s = fl::Scale();
    fl::Section(tr("Cola de trabajos", "Job queue"));
    fl::BeginCard("queue");
    if (S.queue.empty()) {
        ImGui::TextColored(fl::T.textDim, "%s", tr("La cola está vacía. Use «A la cola» en Proyecto › Crear DCP.",
                                                    "The queue is empty. Use “Add to queue” in Project › Create DCP."));
    }
    const char* names[] = {tr("En espera", "Waiting"), tr("En curso", "Running"), tr("Hecho", "Done"), tr("Fallido", "Failed"), tr("Cancelado", "Cancelled")};
    int remove = -1;
    for (size_t i = 0; i < S.queue.size(); ++i) {
        const auto& q = S.queue[i];
        const ImVec4 c = q.state == 2 ? fl::T.success : (q.state == 3 ? fl::T.danger : (q.state == 1 ? fl::T.accent : fl::T.textDim));
        ImGui::PushID((int)i);
        ImGui::TextColored(c, "%zu. %s", i + 1, q.label.c_str());
        ImGui::SameLine();
        ImGui::TextColored(fl::T.textFaint, "  %s  ·  %dK %d fps  ·  %s", names[q.state], q.js.is4k ? 4 : 2, q.js.frameRate,
                           q.js.standard == 1 ? "Interop" : "SMPTE");
        if (q.state != 1) {
            ImGui::SameLine();
            if (fl::SubtleButton((std::string(ICON_DELETE) + "##rm").c_str(), ImVec2(40 * s, 0))) remove = (int)i;
        }
        ImGui::PopID();
    }
    if (remove >= 0) S.queue.erase(S.queue.begin() + remove);
    ImGui::Dummy(ImVec2(0, 8 * s));
    if (!S.queueRun) {
        if (fl::AccentButton(tr("Ejecutar cola", "Run queue"), ImVec2(180 * s, 0))) {
            for (auto& q : S.queue) if (q.state == 3 || q.state == 4) q.state = 0;
            S.queueRun = true;
            S.queueActive = false;
        }
        ImGui::SameLine();
        if (fl::SubtleButton(tr("Vaciar terminados", "Clear finished"), ImVec2(180 * s, 0)))
            S.queue.erase(std::remove_if(S.queue.begin(), S.queue.end(), [](const State::QItem& q) { return q.state >= 2; }), S.queue.end());
    } else {
        if (fl::SubtleButton(tr("Detener cola", "Stop queue"), ImVec2(180 * s, 0))) AskAbort();
        ImGui::SameLine();
        ImGui::TextColored(fl::T.textDim, "%lld / %lld %s", (long long)S.job.FramesDone(), (long long)S.job.FramesTotal(), tr("fotogramas", "frames"));
    }
    fl::EndCard();
}

#include "ui_log.inc"

void LanguageSelector(float width);   // ui_about.inc

// Settings: language, GUI scale, font scale and interface font. Changes are saved at once.
void DrawSettingsPage() {
    const float s = fl::Scale();
    const float rowW = RowWidth();
    AppSettings& st = Settings();

    fl::Section(tr("Idioma y región", "Language and region"));
    fl::BeginCard("set-lang");
    fl::BeginRow(ICON_GLOBE, tr("Idioma", "Language"), tr("Idioma de la interfaz", "Interface language"), rowW);
    LanguageSelector(rowW);
    fl::EndRow();
    fl::EndCard();

    fl::Section(tr("Sonidos", "Sounds"));
    fl::BeginCard("set-sounds");
    fl::BeginRow(ICON_VOLUME, tr("Sonidos de aviso", "Notification sounds"),
                 tr("Uno distinto para cada tipo de aviso y para el final, la pausa, el aborto o el fallo de una conversión. Suenan en la salida predeterminada de Windows",
                    "A different one for each kind of notice and for the end, pause, abort or failure of a conversion. They play on the default Windows output"), rowW);
    if (fl::Toggle("##sounds", &st.sounds)) SaveSettings();
    fl::EndRow();
    {
        static const struct { Cue cue; const char* es; const char* en; } tries[] = {
            {Cue::Message, "Mensaje", "Message"}, {Cue::Tip, "Consejo", "Tip"}, {Cue::Warning, "Advertencia", "Warning"}, {Cue::Error, "Error", "Error"},
            {Cue::Done, "Terminado", "Finished"}, {Cue::Paused, "Pausa", "Pause"}, {Cue::Resumed, "Continuar", "Continue"}, {Cue::Aborted, "Abortado", "Aborted"},
            {Cue::Failed, "Fallo del DCP", "DCP failed"}};
        ImGui::TextColored(fl::T.textDim, "%s", tr("Escuchar:", "Listen:"));
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (int i = 0; i < (int)std::size(tries); ++i) {
            const std::string label = std::string(tr(tries[i].es, tries[i].en)) + "##cue" + std::to_string(i);
            const float w = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + 28 * s;
            if (i && ImGui::GetItemRectMax().x + 8 * s + w < right) ImGui::SameLine(0, 8 * s);
            if (fl::SubtleButton(label.c_str(), ImVec2(w, 0))) PlayCue(tries[i].cue);
        }
    }
    fl::EndCard();

    fl::Section(tr("Pantalla", "Display"));
    fl::BeginCard("set-scale");
    fl::BeginRow(ICON_MONITOR, tr("Escala de la interfaz", "Interface scale"),
                 tr("Tamaño de controles y espaciado", "Size of controls and spacing"), rowW);
    ImGui::SetNextItemWidth(rowW);
    int gui = st.guiScalePct;
    if (ImGui::SliderInt("##guiscale", &gui, 75, 200, "%d %%")) st.guiScalePct = gui;
    if (ImGui::IsItemDeactivatedAfterEdit()) { SaveSettings(); RequestApplyLook(); }
    fl::EndRow();
    fl::RowSeparator();

    fl::BeginRow(ICON_FONT, tr("Escala de fuente", "Font scale"),
                 tr("Tamaño del texto, independiente de la escala de la interfaz", "Text size, independent of the interface scale"), rowW);
    ImGui::SetNextItemWidth(rowW);
    int fsz = st.fontScalePct;
    if (ImGui::SliderInt("##fontscale", &fsz, 70, 160, "%d %%")) st.fontScalePct = fsz;
    if (ImGui::IsItemDeactivatedAfterEdit()) { SaveSettings(); RequestApplyLook(); }
    fl::EndRow();
    fl::EndCard();

    fl::Section(tr("Tipografía", "Typography"));
    fl::BeginCard("set-font");
    static std::vector<std::string> families;
    static bool familiesLoaded = false;
    if (!familiesLoaded) {
        families = SystemFontFamilies();
        familiesLoaded = true;
    }
    // Entry 0 is the default (Segoe UI Variable); the rest are the installed TrueType families.
    std::vector<const char*> items;
    items.push_back(tr("Predeterminada (Segoe UI)", "Default (Segoe UI)"));
    for (const auto& f : families) items.push_back(f.c_str());
    int fontIdx = 0;
    for (size_t i = 0; i < families.size(); ++i)
        if (families[i] == st.fontFamily) fontIdx = (int)i + 1;
    fl::BeginRow(ICON_FONT, tr("Fuente del sistema", "System font"),
                 tr("Fuente de la interfaz (solo TrueType instaladas)", "Interface font (installed TrueType fonts only)"), rowW);
    ImGui::SetNextItemWidth(rowW);
    if (fl::Combo("##family", &fontIdx, items.data(), (int)items.size())) {
        st.fontFamily = fontIdx == 0 ? std::string() : families[(size_t)fontIdx - 1];
        SaveSettings();
        RequestApplyLook();
    }
    fl::EndRow();
    fl::EndCard();
}
} // namespace

namespace {
struct AuditEntry { const char* name; Page page; int tab; int monitor; };
const AuditEntry kAudit[] = {
    {"source", Page::Convert, 0, 0}, {"picture", Page::Convert, 1, 0}, {"sound", Page::Convert, 2, 0}, {"subtitles", Page::Convert, 3, 0},
    {"package", Page::Convert, 4, 0}, {"reels", Page::Convert, 5, 0}, {"metadata", Page::Convert, 6, 0}, {"create", Page::Convert, 7, 0},
    {"player", Page::Convert, 0, 1},
    {"tool-j2k", Page::Tools, 0, 0}, {"tool-unwrap", Page::Tools, 1, 0}, {"tool-assemble", Page::Tools, 2, 0}, {"tool-subtitles", Page::Tools, 3, 0},
    {"tool-kdm", Page::Tools, 4, 0}, {"tool-certs", Page::Tools, 5, 0}, {"tool-verify", Page::Tools, 6, 0}, {"tool-dcp2dcp", Page::Tools, 7, 0},
    {"tool-copy", Page::Tools, 8, 0},
    {"queue", Page::Queue, 0, 0}, {"log", Page::Log, 0, 0}, {"tips", Page::Tips, 0, 0}, {"settings", Page::Settings, 0, 0}, {"about", Page::About, 0, 0},
};
}
int AuditViewCount() { return (int)std::size(kAudit); }
const char* AuditViewName(int view) { return kAudit[view].name; }
void AuditView(int view) {
    const AuditEntry& e = kAudit[view];
    S.page = e.page;
    if (e.page == Page::Convert) { S.convTab = e.tab; S.monMode = e.monitor; }
    if (e.page == Page::Tools) S.toolsTab = e.tab;
}
void AuditScroll(float scrollY, float* scrollMax, float* viewHeight) {
    g_auditScroll = scrollY;
    if (scrollMax) *scrollMax = g_auditScrollMax;
    if (viewHeight) *viewHeight = g_auditViewH;
}
void AuditShowEverything() {   // in memory only: nothing here is saved
    S.scaleMode = 3; S.gamut = 4; S.audioPreset = 5; S.matrix.useMatrix = true; S.soundLayout = 1; S.stereo = 3;
    S.subMode = 1; S.ccMode = 1; S.reelMode = 1; S.encrypt = true; S.sign = true; S.coverSheet = true;
    S.mainLook.use = true;
    CopyTo(S.signVideo, sizeof(S.signVideo), "sign.mp4");
    S.stems.push_back({});
    S.level = 2;
    S.subExtra.push_back({});
    S.ccExtra.push_back({});
    S.markers.push_back({4, 0.0f});
    State::ClipUi clip;
    clip.path = "C:\\a rather long folder name\\another clip of the programme.mov";
    clip.look.use = true;
    S.clips.push_back(clip);
    S.recipients.push_back({"Cine de la Plaza, sala 1", "C:\\certificates\\server.pem", true});
}

void Draw() {
    if (!S.outputInitialised) {
        S.outputInitialised = true;
        if (!S.output[0]) CopyTo(S.output, sizeof(S.output), DefaultOutputFolder());
        S.langIndex = CurrentLang() == Lang::Es ? 1 : 0;
    }
    PullLog();
    PumpQueue();
    fl::ErrorsNewFrame();
#ifdef WINDCP_VERIFIER
    DrawVerifierApp();
    DrawQuitBusyPopup();
    return;
#endif
    if (!g_drop.empty()) TakeDroppedFiles();
    if (!g_pvIn.empty()) {
        if (g_pvIn.size() > 5 && _stricmp(g_pvIn.c_str() + g_pvIn.size() - 5, ".wdcp") == 0) OpenProjectFile(Utf8ToWide(g_pvIn));
        else CopyTo(S.input, sizeof(S.input), g_pvIn);
        if (!g_pvSub.empty()) { CopyTo(S.subtitle, sizeof(S.subtitle), g_pvSub); S.subMode = 1; }
        RefreshInfo();
        g_pvIn.clear();
        S.monMode = 0;
    }
    if (!g_launchIn.empty()) {
        CopyTo(S.input, sizeof(S.input), g_launchIn);
        if (!g_launchOut.empty()) CopyTo(S.output, sizeof(S.output), g_launchOut);
        CopyTo(S.title, sizeof(S.title), "GuiConvert");
        RefreshInfo();
        g_launchIn.clear();
        S.started = std::chrono::steady_clock::now();
        S.convTab = 7;
        S.job.Start(BuildJob());
    }
    if (!g_startDcp.empty()) {
        CopyTo(S.playerDir, sizeof(S.playerDir), g_startDcp);
        g_startDcp.clear();
        if (g_startMute) S.playerVolume = 0.0f;
        OpenDcpByUser();
        S.monMode = 1;
        if (g_startPlay && S.player.IsOpen()) S.player.Play();
    }
#ifdef WINDCP_PLAYER
    DrawPlayerApp();
    return;
#endif
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##root", nullptr, flags);
    const float s = fl::Scale();
    DrawSidebar();
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("work", ImVec2(0, 0), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float workH = ImGui::GetContentRegionAvail().y;
    tl::LoadLook();
    WatchMount();
    ImportDcpMarkers();
    // the timeline never takes the room the monitor needs for its picture and its controls
    const float dockMax = std::max(150 * s, workH - 480 * s);
#if !defined(WINDCP_PLAYER) && !defined(WINDCP_VERIFIER)
    FollowVerify();
    const bool withDock = S.page == Page::Convert || (S.page == Page::Tools && S.toolsTab == 6 && VerifyShown());
#else
    const bool withDock = S.page == Page::Convert;
#endif
    const float dockH = !withDock ? 0.0f : (tl::T.open ? std::clamp(tl::T.height * s, 150 * s, dockMax) : ImGui::GetFrameHeight() + 10 * s + 2 * ImGui::GetStyle().ItemSpacing.y);
    if (S.page == Page::Convert) GlobalPlayKey();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::BeginChild("upper", ImVec2(0, workH - dockH - (dockH > 0 ? 8 * s : 0)), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const float area = ImGui::GetContentRegionAvail().x;
    const float monW = std::max(std::min(area * S.monRatio, area - 520 * s), std::min(360 * s, area * 0.45f));
    ImGui::BeginChild("content", ImVec2(area - monW - 8 * s, 0), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::Dummy(ImVec2(0, 14 * s));
    ImGui::Indent(24 * s);
    const char* title = S.page == Page::Convert ? tr("Proyecto", "Project")
                        : S.page == Page::Queue ? tr("Cola", "Queue")
                        : S.page == Page::Tools ? tr("Herramientas", "Tools")
                        : S.page == Page::Log   ? tr("Registro", "Log")
                        : S.page == Page::Tips  ? tr("Buenas prácticas", "Good practices")
                        : S.page == Page::About ? tr("Acerca de", "About")
                                                : tr("Ajustes", "Settings");
    if (S.page != Page::Convert) {   // the project page starts with the project itself
        ImGui::PushFont(fl::fontSubtitle);
        ImGui::TextColored(fl::T.text, "%s", title);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 6 * s));
    }
    DrawPageHeader();
    fl::LooseErrors();
    if (S.page == Page::Convert && S.convTab == 7) DrawProgressPanel(RowWidth());   // the bar stays put while the rest scrolls
    ImGui::BeginChild("page", ImVec2(0, 0), false);
    if (g_auditScroll >= 0) ImGui::SetScrollY(g_auditScroll);
    g_auditScrollMax = ImGui::GetScrollMaxY();
    g_auditViewH = ImGui::GetWindowHeight();
    if (S.page == Page::Convert) DrawConvertPage();
    else if (S.page == Page::Queue) DrawQueuePage();
    else if (S.page == Page::Tools) DrawToolsPage();
    else if (S.page == Page::Log) DrawLogPage();
    else if (S.page == Page::Tips) DrawTipsPage();
    else if (S.page == Page::About) DrawAboutPage();
    else DrawSettingsPage();
    if (g_padKey == (int)S.page * 100 + S.convTab) ImGui::Dummy(ImVec2(0, std::max(0.0f, ImGui::GetWindowHeight() - 60 * s)));
    else g_padKey = -1;
    ImGui::EndChild();
    ImGui::Unindent(24 * s);
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    {   // splitter: drag to resize the monitor
        const ImVec2 q = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetContentRegionAvail().y;
        ImGui::InvisibleButton("##monsplit", ImVec2(8 * s, std::max(1.0f, h)));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive() && area > 0) S.monRatio = std::clamp((monW - ImGui::GetIO().MouseDelta.x) / area, 0.25f, 0.65f);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(q.x + 4 * s, q.y + 10 * s), ImVec2(q.x + 4 * s, q.y + h - 10 * s), ImGui::ColorConvertFloat4ToU32(hot ? fl::T.accent : fl::T.stroke));
    }
    ImGui::SameLine(0, 0);
    DrawMonitorPanel(monW);
    SyncMonitorSound();
    ApplyListening();
    ImGui::EndChild();   // upper
    if (dockH > 0) {
        {   // splitter: drag to resize the timeline
            const ImVec2 q = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::InvisibleButton("##tlsplit", ImVec2(std::max(1.0f, w), 6 * s));
            const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
            if (hot && tl::T.open) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (ImGui::IsItemActive() && tl::T.open) tl::T.height = std::clamp(tl::T.height - ImGui::GetIO().MouseDelta.y / s, 160.0f, 1200.0f);
            if (ImGui::IsItemDeactivated()) tl::SaveLook();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(q.x + 10 * s, q.y + 3 * s), ImVec2(q.x + w - 10 * s, q.y + 3 * s), ImGui::ColorConvertFloat4ToU32(hot ? fl::T.accent : fl::T.stroke));
        }
        DrawTimelineDock(0);
    }
    ImGui::EndChild();   // work
    DrawDiscardPopup();
    DrawAbortPopup();
    DrawQuitBusyPopup();
    DrawMountPopup();
    DrawWizard();
    DrawMixer();
    DrawToasts();
    tips::Show();
    if (S.page == Page::Convert && !S.dcpReadOnly && S.job.State() != JobState::Running && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false) &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        tl::Undo();
    tl::TrackHistory();
    {   // tell the user when a conversion ends while the window is in the background
        static JobState last = JobState::Idle;
        const JobState now = S.job.State();
        HWND hwnd = (HWND)ImGui::GetMainViewport()->PlatformHandleRaw;
        if (last == JobState::Running && now != JobState::Running && hwnd && GetForegroundWindow() != hwnd) {
            FLASHWINFO fi{sizeof(fi), hwnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&fi);
        }
        last = now;
    }
    if (ImGui::GetIO().KeyCtrl && !ImGui::IsPopupOpen("###discard")) {   // Ctrl+N new, Ctrl+O open, Ctrl+S save (Shift: as)
        if (ImGui::IsKeyPressed(ImGuiKey_N, false)) RequestProjectAction(1);
        else if (ImGui::IsKeyPressed(ImGuiKey_O, false)) RequestProjectAction(2);
        else if (ImGui::IsKeyPressed(ImGuiKey_S, false)) SaveCurrentProject(ImGui::GetIO().KeyShift);
    }
    ImGui::End();
}

void Shutdown() {
#ifndef WINDCP_PLAYER
    StopVerifier();
#endif
    S.monAudio.Stop();
    S.live.Stop();
    if (S.monCueJob.valid()) S.monCueJob.wait();
    PreviewRelease(S.monTex);
    S.monTex = nullptr;
    if (S.waveThread.joinable()) S.waveThread.join();
    tl::Shutdown();
    S.queueRun = false;
    S.toolCancel = true;
    S.job.Cancel();
    S.job.Join();
    if (S.toolThread.joinable()) S.toolThread.join();
    S.player.Close();
    PreviewRelease(S.playerTex);
    S.playerTex = nullptr;
    PreviewRelease(S.scopeTex);
    S.scopeTex = nullptr;
    PreviewRelease(S.liveTex);
    S.liveTex = nullptr;
}

bool IsBusy() {
#ifndef WINDCP_PLAYER
    if (g_ver.running) return true;
#endif
    return S.job.State() == JobState::Running || S.toolBusy;
}

bool ConfirmClose() {
    if (S.quitApproved) return true;
    if (IsBusy()) {
        if (!S.quitBusyAsk && !S.quitAfterAbort) {
            if (S.job.State() == JobState::Running) {
                if (!S.abortAsk) S.abortWasPaused = S.job.Paused();   // the abort window already paused it
                S.job.SetPaused(true);
                S.abortAsk = false;
            }
            S.quitBusyAsk = true;
            Sound(Cue::Warning);
        }
        return false;
    }
    return !AskUnsavedBeforeQuit();
}

bool QuitApproved() { return S.quitApproved; }

} // namespace ui

namespace ui {
void OpenDcpOnStart(const char* folder, bool autoplay, bool mute) {
    g_startDcp = folder ? folder : "";
    g_startPlay = autoplay;
    g_startMute = mute;
}
void DropFiles(const std::vector<std::string>& utf8Paths) { g_drop = utf8Paths; }
void PreviewOnLaunch(const char* in, const char* sub) { g_pvIn = in ? in : ""; g_pvSub = sub ? sub : ""; }
void StartConversionOnLaunch(const char* in, const char* out) { g_launchIn = in ? in : ""; g_launchOut = out ? out : ""; }
void SetInitialTab(int tab) {
    if (S.page == Page::Tools) S.toolsTab = std::clamp(tab, 0, 8);
    else S.convTab = std::clamp(tab, 0, 7);
}
void SetInitialPage(const char* name) {
    if (!name) return;
    if (std::strcmp(name, "settings") == 0) S.page = Page::Settings;
    else if (std::strcmp(name, "log") == 0) S.page = Page::Log;
    else if (std::strcmp(name, "queue") == 0) S.page = Page::Queue;
    else if (std::strcmp(name, "tips") == 0) S.page = Page::Tips;
    else if (std::strcmp(name, "about") == 0) S.page = Page::About;
    else if (std::strcmp(name, "tools") == 0) S.page = Page::Tools;
    else if (std::strcmp(name, "player") == 0) { S.page = Page::Convert; S.monMode = 1; }
    else S.page = Page::Convert;
}
} // namespace ui

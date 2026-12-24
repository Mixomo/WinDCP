// Demuxes and decodes a source file with FFmpeg: planar YUV pictures in presentation order,
// and audio resampled to 48 kHz, 24-bit-capable S32 interleaved 5.1 (L R C LFE Ls Rs).
#pragma once

#include "subtitles.h"
#include "ts_timeline.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct AVFilterGraph;
struct AVFilterContext;
struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;
struct SwsContext;

// One decoded picture, copied into tight planar buffers (chroma sized per subsampling).
struct DecodedPicture {
    int width = 0, height = 0;
    int chromaWidth = 0, chromaHeight = 0;
    int chromaShiftX = 1, chromaShiftY = 1;
    int bitDepth = 8;
    bool fullRange = false;
    bool bt709 = true;
    bool bt2020 = false;               // BT.2020 non-constant luminance matrix (wins over bt709)
    double time = 0.0;                 // presentation time in seconds
    std::vector<uint8_t> data;         // Y, then U, then V
    size_t offset[3] = {0, 0, 0};
    int stride[3] = {0, 0, 0};         // bytes per row
};

// What a file contains, read without decoding anything (the Source tab and the track menus use it).
struct StreamInfo {
    int index = 0;                 // FFmpeg stream index
    std::string codec, language, title;
    int channels = 0, rate = 0;    // audio
    bool bitmap = false;           // subtitle stream made of pictures (PGS, DVD): cannot be converted to text
    bool isDefault = false;
};
struct ChapterInfo { double start = 0.0; std::string title; };
struct MediaInfo {
    double duration = 0.0;
    int width = 0, height = 0;     // as shown: turned upright and with square pixels
    bool interlaced = false;
    bool hdr = false;              // PQ or HLG transfer
    int primaries = 0;             // tagged wide gamut, as PictureOptions::gamut: 1 Rec.2020, 2 Display P3, 3 DCI-P3; 0 = Rec.709 or untagged
    double fps = 0.0;
    std::string videoCodec;
    bool hasVideo = false;
    std::vector<StreamInfo> audio, subtitles;
    std::vector<ChapterInfo> chapters;
};
bool ProbeMedia(const std::string& utf8Path, MediaInfo& info, std::string& err);
// Text subtitles of one stream of a file (SRT, ASS, mov_text, WebVTT ...) as timed cues in source seconds.
// Subtitles made of pictures (Blu-ray PGS, DVD): they can only be drawn into the picture.
struct BitmapRect { int x = 0, y = 0, w = 0, h = 0; std::vector<uint32_t> argb; };
struct BitmapCue { double start = 0.0, end = 0.0; int refW = 0, refH = 0; std::vector<BitmapRect> rects; };
bool IsBitmapSubtitleFile(const std::string& utf8Path);   // .sup, .idx, or a .sub with its .idx beside it
// `streamIndex` < 0: the track in `language` (a .idx holds several), else the file's default one, else the first.
// `chosen`, when given, gets the language of the track read.
bool LoadBitmapSubtitles(const std::string& utf8Path, int streamIndex, std::vector<BitmapCue>& cues, std::string& err,
                         const std::string& language = std::string(), std::string* chosen = nullptr);
// Draws a cue over a decoded picture; `bt709` / `fullRange` as the picture will be read.
void DrawBitmapCue(DecodedPicture& pic, const BitmapCue& cue, bool bt709, bool fullRange);

bool ExtractSubtitleStream(const std::string& utf8Path, int streamIndex, std::vector<SrtCue>& cues, std::string& err);

class MediaSource {
public:
    static constexpr int kAudioRate = 48000;
    static constexpr int kAudioChannels = 6;   // default bus: 5.1 (L R C LFE Ls Rs)

    // Audio stream to decode (FFmpeg stream index, -1 = the best one) and width of the audio bus, 6 (5.1) or 8
    // (7.1: L R C LFE Lrs Rrs Lss Rss in FFmpeg order). Set both before Open().
    void SetAudioStream(int streamIndex) { m_wantAudio = streamIndex; }
    void SetAudioBus(int channels) { m_bus = channels >= 8 ? 8 : 6; }
    // Which source channels feed the bus when the source has more than 8 (see AudioOptions::pick). Set before reading.
    void SetSourcePick(const int (&pick)[8]) { for (int i = 0; i < 8; ++i) m_pick[i] = pick[i]; }
    int AudioBus() const { return m_bus; }
    // Sample rate the sound is converted to: 48000 (default) or 96000. Set before Open().
    void SetAudioRate(int rate) { m_rate = rate == 96000 ? 96000 : kAudioRate; }
    int AudioRate() const { return m_rate; }
    // Leaves the picture alone (nothing is decoded from it): for reading the sound of a whole file. Set before Open().
    void SetAudioOnly(bool on) { m_audioOnly = on; }
    // For a source that is only asked for pictures: the sound is no longer read or decoded, so it cannot pile up in memory
    // unread. Call after Open() (and after StartAt(), which may reopen the file).
    void DropSound();
    // FFmpeg filter graph description applied to every decoded picture (for example "yadif=0,hqdn3d"); empty = none. Set before Open().
    void SetVideoFilter(const std::string& desc) { m_filterDesc = desc; }
    const std::string& FilterError() const { return m_filterErr; }   // set when the filter graph could not be built

    MediaSource() = default;
    ~MediaSource();
    MediaSource(const MediaSource&) = delete;
    MediaSource& operator=(const MediaSource&) = delete;

    // `imageRate` is the frame rate given to an image sequence (a numbered file such as shot_0001.png whose
    // successor shot_0002.png exists is read as the whole sequence); 0 = 24.
    bool Open(const std::string& utf8Path, std::string& err, double imageRate = 0.0);
    // Decode the source video on the GPU (NVDEC, FFmpeg's *_cuvid decoders) when the stream allows it. Default: on.
    static void SetHardwareDecode(bool on);
    bool IsStillImage() const { return m_still; }
    bool IsImageSequence() const { return m_sequence; }
    void Close();

    // True also for a file with sound only (IsBlank): it is given a black picture for as long as the sound lasts.
    bool HasVideo() const { return m_vIdx >= 0 || m_blank != nullptr; }
    bool IsBlank() const { return m_blank != nullptr; }
    bool HasAudio() const { return m_aIdx >= 0; }
    int Width() const { return m_width; }
    int Height() const { return m_height; }
    double FrameRate() const { return m_fps; }
    double DurationSeconds() const { return m_duration; }
    std::string VideoCodecName() const { return m_vCodec; }
    std::string AudioCodecName() const { return m_aCodec; }
    int AudioChannels() const { return m_aChannels; }
    int AudioSampleRate() const { return m_aRate; }

    // Nothing before `t` will be asked for: pictures older than that are not kept while the sound is read ahead.
    void SetStartTime(double t) { m_floor = t; }

    // For a trimmed start: jumps the picture close to `t` instead of decoding everything before it. Call right after
    // Open(), before any read. When it jumps (Jumped()), this source gives no more sound: take it from a second source
    // opened with SetAudioOnly(), which reads from the beginning as always, so it cannot drift from the picture.
    // Where the file cannot be trusted to seek, it is read from the beginning. False only if reopening it then fails.
    bool StartAt(double t, std::string& err);
    bool Jumped() const { return m_jumped; }
    int AudioStreamIndex() const { return m_aIdx; }
    const std::string& Path() const { return m_path; }

    // The last picture whose time is <= t (the first one if t is before it). False when the file has no picture.
    bool PictureAt(double t, std::shared_ptr<const DecodedPicture>& out);

    // Jumps to the key frame at or before `t`; the next PictureAt() decodes forward from there. False when the file
    // cannot seek (the caller then reopens it).
    bool SeekTo(double t);

    // Fills `out` with frames*kAudioChannels S32 samples, continuing where the previous call stopped.
    // Missing audio (or the end of the file) is delivered as silence.
    void ReadAudio(size_t frames, std::vector<int32_t>& out);

private:
    void HandleVideoFiltered(AVFrame* f);
    AVFrame* Normalize(AVFrame* f);      // RGB, gray, 12-bit ...: converted to 10-bit YUV before anything else
    void Keep(std::shared_ptr<const DecodedPicture> pic);
    void SyncAudio(const AVFrame* f, std::vector<int32_t>& samples, int count);
    void FlushFilter();
    bool Pump();                                   // reads one packet (or flushes); false when finished
    void HandleVideo(AVFrame* f);
    void HandleSemiPlanar(AVFrame* f);   // NV12 / P010 frames from the GPU decoder
    void HandleAudio(AVFrame* f);
    bool SendAndDrain(AVCodecContext* ctx, AVPacket* pkt, bool video);

    AVFormatContext* m_fmt = nullptr;
    AVCodecContext* m_vctx = nullptr;
    AVCodecContext* m_actx = nullptr;
    AVFrame* m_frame = nullptr;
    SwrContext* m_swr = nullptr;
    std::string m_filterDesc;
    AVFilterGraph* m_graph = nullptr;
    AVFilterContext* m_fsrc = nullptr;
    AVFilterContext* m_fsink = nullptr;
    AVFrame* m_fout = nullptr;
    bool m_graphFailed = false;
    int m_graphW = 0, m_graphH = 0, m_graphFmt = -1, m_graphCsp = 0, m_graphRange = 0;   // what the graph was built for
    std::string m_filterErr;
    int m_wantAudio = -1, m_bus = 6;
    int m_pick[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    int m_rate = kAudioRate;
    bool m_audioOnly = false;
    int m_vIdx = -1, m_aIdx = -1;
    int m_width = 0, m_height = 0, m_aChannels = 0, m_aRate = 0;
    double m_fps = 0.0, m_duration = 0.0;
    double m_vTimeBase = 0.0, m_aTimeBase = 0.0;
    int64_t m_vStartPts = 0;
    int64_t m_vCount = 0;
    std::string m_vCodec, m_aCodec;
    bool m_still = false, m_sequence = false;
    std::shared_ptr<const DecodedPicture> m_blank;   // the black picture of a sound-only file
    bool m_demuxEof = false;
    bool m_eofVideo = false;
    std::string m_fix;                   // filters the file itself asks for: deinterlace, square pixels, upright
    AVFrame* m_norm = nullptr;
    std::vector<SwsContext*> m_bands;    // one converter per thread for Normalize()
    // Picture memory is used again once nothing holds the picture: tens of MB a frame are not worth allocating each time.
    struct Recycler { std::mutex mutex; std::vector<std::vector<uint8_t>> spare; };
    std::shared_ptr<Recycler> m_recycler = std::make_shared<Recycler>();
    std::shared_ptr<DecodedPicture> NewPicture();
    double m_origin = 0.0, m_floor = 0.0;
    std::shared_ptr<const TsTimeline> m_timeline;   // only for a .ts / .mpg whose clock restarts
    size_t m_segment = 0;
    double m_lastTime = -1e300;   // of the last picture decoded
    void InOrder(double& time, bool stamped);
    int64_t m_aOut = 0;                  // samples of sound delivered so far, on the picture's time line
    int64_t m_aDrop = 0;
    bool m_aStarted = false, m_aNoSync = false;
    bool m_aPadded = false;             // silence was delivered in place of sound that had not turned up (see ReadAudio)
    bool m_noStamps = false;             // a picture came without a time stamp
    bool m_jumped = false;
    std::string m_path;
    double m_imageRate = 0.0;

    std::deque<std::shared_ptr<const DecodedPicture>> m_pics;
    std::vector<int32_t> m_fifo;
    size_t m_fifoPos = 0;
};

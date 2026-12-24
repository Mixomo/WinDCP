// DCP player: reads a DCP folder (SMPTE or Interop, encrypted when the key file is next to it), decodes the JPEG 2000
// picture on a worker thread, plays the sound through waveOut (the audio is the master clock) and keeps the subtitles.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct PlayerInfo {
    std::string title;
    std::string standard;           // "SMPTE" or "Interop"
    int fps = 24;
    int64_t frames = 0;             // length of the whole timeline
    int width = 0, height = 0;      // stored picture size
    int reels = 0;
    int soundChannels = 0;
    int soundRate = 48000;
    bool hasSubtitles = false;
    bool stereo = false;      // 3D DCP: SetEyeView chooses what is shown
    bool encrypted = false;
    bool keysMissing = false;       // encrypted but no key file: the essence cannot be played
    std::string backend;            // how the picture is decoded: "GPU (CUDA, nvJPEG2000)" or "CPU (OpenJPEG)"
};

struct SubLine {
    std::string text;
    int valign = 0;                 // vertical reference: 0 bottom edge, 1 top edge, 2 centre
    double hpos = 0.0;              // percent from the aligned edge (centre: offset to the right)
    uint32_t effectRgb = 0;
    int effect = 1;                 // 0 none, 1 border, 2 shadow
    int halign = 1;                 // 0 left, 1 centre, 2 right
    double vpos = 8.0;              // percent of the picture height from the reference edge
    int size = 42;                  // points
    uint32_t rgb = 0xFFFFFF;
};

struct SubCue {
    int64_t in = 0, out = 0;        // timeline frames, [in, out)
    int64_t fadeIn = 0, fadeOut = 0;
    std::vector<SubLine> lines;
};

struct PlayerFrame {
    int64_t frame = -1;
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    uint64_t serial = 0;
};

// One JPEG 2000 codestream of a DCP decoded at full size into its three 12-bit XYZ planes.
bool DecodeXyz(const uint8_t* data, size_t size, std::vector<int32_t> (&planes)[3], int& width, int& height, std::string& err);

class DcpPlayer {
public:
    DcpPlayer();
    ~DcpPlayer();
    DcpPlayer(const DcpPlayer&) = delete;
    DcpPlayer& operator=(const DcpPlayer&) = delete;

    // `keys`: a KDM for WinDCP or a _KEYS.txt (otherwise the one next to the folder); `ov`: the original of a version file.
    bool Open(const std::wstring& folder, std::string& err, const std::wstring& keys = std::wstring(), const std::wstring& ov = std::wstring());
    void Close();
    bool IsOpen() const { return m_open; }
    const PlayerInfo& Info() const { return m_info; }
    const std::vector<SubCue>& Subtitles() const { return m_subs; }
    // Closed caption tracks of the composition (a cinema shows them on devices at the seats, not on the screen).
    struct CaptionTrack { std::string language; std::vector<SubCue> cues; };
    const std::vector<CaptionTrack>& Captions() const { return m_captions; }
    // Markers of the composition (label, timeline frame) and the frame where each reel starts.
    const std::vector<std::pair<std::string, int64_t>>& Markers() const { return m_markers; }
    const std::vector<int64_t>& ReelStarts() const { return m_reelStarts; }
    // Replaces the subtitles shown (to try an external file over the picture). UI thread only.
    void SetSubtitles(std::vector<SubCue> s) { m_subs = std::move(s); m_info.hasSubtitles = !m_subs.empty(); }

    // ---- Transport (call from the UI thread) ----
    void Play();
    void Pause();
    bool Playing() const { return m_playing; }
    void Seek(int64_t frame);
    int64_t Position();                      // current frame (audio clock while playing)
    void SetVolume(float v);                 // 0..1
    void SetSilent(unsigned mask) { m_silent = mask; }   // a bit per DCP channel left out of the listening (solo, mute)
    void SetMonitorProfile(int p);   // see AppSettings::monitorProfile; on-screen playback only
    // Sound output devices (waveOut). The chosen one is used by players opened after the change; "" = the Windows default.
    static std::vector<std::string> OutputDevices();
    static void SetOutputDevice(const std::string& name);
    static unsigned OutputDeviceId();   // waveOut id of the chosen device
    float ChannelPeak(int ch) const { return m_chPeak[ch & 15]; }   // the DCP's own channels, of the sound last sent out
    // Picture quality: 0 = automatic (half resolution while playing), 1 = half, 2 = full.
    void SetQuality(int q) { m_quality = q; }
    // 3D: 0 left eye, 1 right eye, 2 side by side, 3 top and bottom, 4 red / cyan anaglyph.
    void SetEyeView(int v);
    // Decode on the GPU (nvJPEG2000) when it is available, otherwise on the CPU. Default: GPU.
    void SetUseGpu(bool gpu);

    // The decoder works on the latest frame asked for here (frames can be skipped when playing is faster than decoding).
    void RequestFrame(int64_t frame);
    bool TakeFrame(PlayerFrame& out);        // false if nothing new since the last call
    double DecodeMs() const { return m_decodeMs; }
    int64_t Decoded() const { return m_decoded; }
    std::string LastError();

    // ---- Direct (blocking) access, used by the command-line tests ----
    bool DecodeFrame(int64_t frame, int reduce, PlayerFrame& out, std::string& err);
    bool ReadAudioFrame(int64_t frame, std::vector<int16_t>& pcm, int speakers = 2);   // spf samples of 2 (folded down), 6 or 8 channels
    // The DCP's own channels of one frame, interleaved floats (-1..1): `channels` = 1, 2 or 6 (the first six of a bigger layout,
    // L R C LFE Ls Rs). Returns false when the frame has no sound.
    bool ReadAudioChannels(int64_t frame, std::vector<float>& interleaved, int& channels);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    PlayerInfo m_info;
    std::vector<SubCue> m_subs;
    std::vector<CaptionTrack> m_captions;
    std::vector<std::pair<std::string, int64_t>> m_markers;
    std::vector<int64_t> m_reelStarts;
    bool m_open = false;

    std::atomic<bool> m_playing{false};
    std::atomic<int> m_quality{0};
    std::atomic<int> m_eyeView{0};
    std::atomic<float> m_chPeak[16] = {};
    std::atomic<unsigned> m_silent{0};
    float m_readPeak[16] = {};               // of the frame ReadAudioFrame read last (audio thread)
    std::atomic<double> m_decodeMs{0.0};
    std::atomic<int64_t> m_decoded{0};

    void VideoThread();
    void AudioThread();
    int ReduceFor(bool playing) const;

    std::mutex m_mutex;                      // transport state and the published frame
    std::condition_variable m_cv;
    std::thread m_video, m_audio;
    std::atomic<bool> m_stop{false};
    int64_t m_want = -1;
    uint64_t m_wantSerial = 0, m_doneSerial = 0;
    PlayerFrame m_latest;
    uint64_t m_takenSerial = 0;
    std::string m_error;

    // transport
    int64_t m_startFrame = 0;                // frame at which the current run started
    std::atomic<uint64_t> m_audioReady{(uint64_t)-2};
    std::atomic<uint64_t> m_gen{0};          // bumped by Seek/Pause/Play so the audio thread restarts
    int64_t m_stoppedAt = 0;
    double m_clockStart = 0.0;               // steady-clock seconds at Play (used when there is no sound)
    float m_volume = 1.0f;
    std::atomic<int> m_monitorProfile{0};
};

// Audio stage between the decoder and the DCP sound MXF: channel routing, gain, delay, speed change
// (source samples per output sample != 1, for 23.976 -> 24 style frame-rate changes) and loudness metering.
#pragma once

#include "ltrt_decoder.h"
#include <memory>
#include "media_source.h"

#include <atomic>
#include <memory>
#include <cstdint>
#include <string>
#include <vector>

class freesurround_decoder;

struct AudioOptions {
    double gainDb = 0.0;                  // applied to every channel
    double delayMs = 0.0;                 // > 0 delays the sound against the picture, < 0 advances it
    int outChannels = 6;                  // channels of the DCP sound: 6 (5.1: L R C LFE Ls Rs) or 8 (7.1: L R C LFE Lss Rss Lrs Rrs)
    int stream = -1;                      // FFmpeg audio stream to use (-1 = the best one)
    int rate = 48000;                     // sample rate of the DCP sound: 48000 or 96000
    int upmix = 0;                        // mono / stereo to surround: 1 = matrix, 2 = mid-side decoder, 3 = split by bands, 4 = delayed surround, 5 = LtRt logic decoder, 6 = FreeSurround (per frequency)
    // Output channel c takes source bus channel map[c]; -1 = silence. The bus is the decoded 5.1 (L R C LFE Ls Rs)
    // or, with outChannels 8, 7.1 in FFmpeg order (L R C LFE Lrs Rrs Lss Rss).
    int map[8] = {0, 1, 2, 3, 4, 5, -1, -1};
    // For a source with more than 8 channels, which no standard layout describes well: bus channel i takes source channel
    // pick[i] (0-based, -1 = silence). `map` or the matrix then work on that bus as always.
    int pick[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    // Instead of `map`, a matrix: output c is the sum of every source channel k with matrix[c][k] dB (-99 or less = not used).
    bool useMatrix = false;
    float matrix[8][8] = {{0, -99, -99, -99, -99, -99, -99, -99}, {-99, 0, -99, -99, -99, -99, -99, -99}, {-99, -99, 0, -99, -99, -99, -99, -99},
                          {-99, -99, -99, 0, -99, -99, -99, -99}, {-99, -99, -99, -99, 0, -99, -99, -99}, {-99, -99, -99, -99, -99, 0, -99, -99},
                          {-99, -99, -99, -99, -99, -99, 0, -99}, {-99, -99, -99, -99, -99, -99, -99, 0}};
    double chanDb[16] = {};               // mixer faders by DCP channel position, applied last (-60 or less = silence)
    double masterDb = 0.0;                // master fader, over all of them
    unsigned muteMask = 0;                // DCP channel positions switched off in the mixer or the timeline
    double ratio = 1.0;                   // source samples consumed per output sample
    int fileChannels = 0;                 // channels of the sound MXF (0 = like outChannels); set by the conversion
    // Loudness levelling of every source before the routing (audio_level.h): 0 off, 1 gentle, 2 medium, 3 strong.
    int level = 0;
    bool levelPerChannel = false;
    double levelTarget = -27.0;           // integrated loudness, LUFS
    double levelCeiling = -3.0;           // highest sample, dBFS
};

// "out:source:dB;..." sets the matrix (every other cell off) and turns it on; false when nothing could be read.
bool ParseAudioMatrix(const std::string& text, AudioOptions& o);

// Channel positions of a DCP sound track (0-based), as in SMPTE / ISDCF: 0 L, 1 R, 2 C, 3 LFE, 4 Ls (Lss), 5 Rs (Rss),
// 6 hearing impaired (HI), 7 audio description (VI-N), 8-9 unused, 10 Lrs, 11 Rrs.
constexpr int kDcpHi = 6, kDcpVi = 7, kDcpLrs = 10, kDcpRrs = 11;

// Channels the sound MXF needs: 8 for 5.1 (HI / VI-N on 7 and 8 when there are any), 16 for 7.1. ISDCF Doc 4 asks for 8 or 16.
inline int SoundFileChannels(int layout, bool accessibility) { (void)accessibility; return layout >= 8 ? 16 : 8; }

// ITU-R BS.1770-4 integrated loudness (K-weighting, gated) and sample peak of 5.1 audio (LFE not counted).
class LoudnessMeter {
public:
    LoudnessMeter();
    void SetRate(int rate);               // 48000 (default) or 96000, before the first Add
    void Add(const int32_t* interleaved6, size_t frames);
    double IntegratedLufs() const;        // -inf (as -200) when the programme is silent
    double PeakDb() const;                // dBFS of the highest sample, -200 for silence
    double ChannelPeakDb(int c) const;
    double LoudnessRangeLu() const;       // EBU Tech 3342 (short-term loudness, 10th to 95th percentile)
    double TruePeakDb() const;            // 4x oversampled peak of all channels, -200 for silence

    // Cinema loudness (ISO 21727 M weighting, surrounds -3 dB, 85 dB = -20 dBFS). Slow, so only measured after
    // EnableLeqM(), which must come after SetRate and before the first Add.
    void EnableLeqM();
    double LeqM() const;                  // Leq(m) of the whole programme in dB, -200 for silence or when not enabled
    // ISDCF Doc 11: the Leq(m) of the last 10 minutes, read every 750 ms; the excess over 80 dB of every reading is added
    // up and divided by the length in minutes. `peak10` gets the loudest reading.
    double LeqM10Metric(double* peak10 = nullptr) const;

private:
    struct Biquad { double z1 = 0, z2 = 0; };
    Biquad m_s1[6], m_s2[6];
    double m_acc[6] = {};
    size_t m_inBlock = 0;
    size_t m_block = 4800;                // samples of 100 ms
    double m_k[4][3] = {{1.53512485958697, -2.69169618940638, 1.19839281085285}, {1.0, -1.69065929318241, 0.73248077421585},
                        {1.0, -2.0, 1.0}, {1.0, -1.99004745483398, 0.99007225036621}};   // K-weighting: b1, a1, b2, a2 at 48 kHz
    std::vector<double> m_sub;            // weighted power of each 100 ms sub-block
    double m_peak[6] = {};
    double m_hist[6][12] = {};            // last samples of each channel, for the oversampling filter
    double m_truePeak = 0.0;
    int m_rate = 48000;
    std::vector<double> m_fir;            // M-weighting filter; empty = Leq(m) not measured
    std::vector<double> m_line[6];        // the last samples of each channel, written twice so they can be read in one run
    size_t m_lineAt = 0, m_mInBlock = 0;
    double m_mAcc = 0.0;                  // weighted energy of the current 750 ms block
    std::vector<double> m_mBlocks;        // mean weighted power of each finished block
    void AddLeqM(const int32_t* frame);
};

struct LevelEnvelope;

class AudioFeeder {
public:
    ~AudioFeeder();
    // Skips `startSec` of source audio (plus the delay) so the sound starts with the picture.
    AudioFeeder(MediaSource& src, int samplesPerFrame, double startSec, const AudioOptions& o);
    // One DCP frame of interleaved 6-channel S32 samples.
    void NextFrame(std::vector<int32_t>& out);
    void Upmix(std::vector<int32_t>& blk);
    // Mixes the first channel of an extra audio file (a mono stem, or the left of a stereo one) into DCP channel `outChannel`.
    // `startSec` is where the stem starts to be used, like the main source.
    bool AddStem(const std::string& path, int outChannel, double gainDb, double startSec, std::string& err);
    const LoudnessMeter& Meter() const { return m_meter; }

private:
    MediaSource& m_src;
    int m_spf;
    std::shared_ptr<const LevelEnvelope> m_level;   // of the main source; null = no levelling
    int64_t m_read = 0;                   // frames taken from the main source so far
    void Read(size_t frames, std::vector<int32_t>& out);
    AudioOptions m_o;
    double m_gain;
    int64_t m_silence = 0;                // samples of leading silence still to output
    std::vector<int32_t> m_buf;           // source frames (6 channels each), the first one is at index m_base
    double m_pos = 0.0;                   // read position inside m_buf, in frames
    LoudnessMeter m_meter;
    struct Stem {
        std::unique_ptr<MediaSource> src;
        int outChannel = 0, srcChannel = 0;
        double gain = 1.0;
        std::vector<int32_t> buf;
        double pos = 0.0;
        int64_t silence = 0;
        std::shared_ptr<const LevelEnvelope> level;
        int64_t read = 0;
    };
    std::vector<Stem> m_stems;
    std::vector<int32_t> m_six;
    double m_lfeState = 0.0;              // low-pass memory of the upmixed LFE
    struct Filter {                       // second-order Butterworth low or high pass
        double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void Set(double hz, double rate, bool high);
        double Run(double x);
    };
    Filter m_cHigh, m_cLow, m_lfeLow, m_lHigh, m_rHigh, m_sLow;
    bool m_filtersSet = false;
    std::vector<double> m_delay;          // 20 ms of the difference signal
    size_t m_delayAt = 0;
    void UpmixFiltered(std::vector<int32_t>& blk);
    std::unique_ptr<LtRtDecoder> m_ltrt;
    void UpmixLtRt(std::vector<int32_t>& blk);
    std::unique_ptr<freesurround_decoder> m_fs;
    std::vector<int32_t> m_fsOut;         // decoded frames (bus channels) not handed out yet
    size_t m_fsSkip = 0;                  // frames of the decoder's delay still to drop
    std::vector<int32_t> m_fsBass;        // LFE of the frames the decoder has not answered yet
    void ReadFreeSurround(size_t frames, std::vector<int32_t>& blk);
};

// Peak envelope of an audio track (largest absolute sample of any channel per bucket, 0..1) for drawing a waveform.
bool ComputeWaveform(const std::string& utf8Path, int stream, int buckets, std::vector<float>& peaks, double& durationSeconds,
                     std::atomic<int>& percent, std::atomic<bool>& cancel, std::string& err);

// Peaks of every channel of the reader's bus (6 = 5.1, 8 = 7.1), `bucketsPerSecond` values per second, 0..1.
bool ComputeChannelPeaks(const std::string& utf8Path, int stream, int bus, double bucketsPerSecond, std::vector<std::vector<float>>& peaks,
                         std::atomic<bool>& cancel, std::string& err);

// Measures a source file (peak and integrated loudness of its sound after the standard 5.1 mix) and prints through `log`.
// `peak` and `rms` (optional) receive the level over time in dBFS (-60 floor), one value per slice, at most 600 slices.
bool AnalyzeAudio(const std::string& utf8Path, double targetLufs, std::string& report, std::string& err,
                  std::vector<float>* peak = nullptr, std::vector<float>* rms = nullptr,
                  int stream = -1, std::atomic<bool>* cancel = nullptr, std::atomic<int>* percent = nullptr);

// Loudness levelling: evens out the big differences between quiet and loud passages of a sound track before it goes into
// the DCP. Two passes, as the whole programme is known: the sound is measured first (short-term loudness, BS.1770 K
// weighting), a gain curve is built from it looking both ways in time, and the curve is applied while converting. Nothing
// is distorted: only the level moves, slowly, and a look-ahead step keeps the peaks under the ceiling.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

constexpr double kKeepLoudness = 1000.0;   // as targetLufs: the average level of the source is not moved

struct LevelOptions {
    int strength = 2;              // 1 gentle, 2 medium, 3 strong
    bool perChannel = false;       // every channel on its own, instead of one curve for the sum of all
    double targetLufs = -27.0;     // integrated loudness of the result
    double ceilingDb = -3.0;       // no sample goes above this (dBFS)
    int pick[8] = {0, 1, 2, 3, 4, 5, 6, 7};   // source channels that feed the bus, for a source with more than 8
};

struct LevelReport {
    double seconds = 0.0;
    double lufsBefore = -200.0, lufsAfter = -200.0;
    double rangeBefore = 0.0, rangeAfter = 0.0;   // LU between the quiet and the loud passages (10th to 95th percentile)
    double peakBefore = -200.0, peakAfter = -200.0;
    double maxBoostDb = 0.0, maxCutDb = 0.0;      // of the levelling itself, without the overall gain
    double overallGainDb = 0.0;
    std::vector<float> curveBefore, curveAfter;   // short-term loudness over time, at most 600 points (-60 floor)
};

struct LevelEnvelope {
    static constexpr double kStep = 0.1;          // seconds covered by one value
    int channels = 6;
    std::vector<float> gain;                      // linear, blocks x channels
    // Applies the curve to interleaved S32 sound whose first frame is number `first` of the source at `rate` Hz.
    void Apply(int32_t* samples, size_t frames, int64_t first, int rate) const;
};

// Measures one audio stream (`bus` 6 or 8 channels, as the converter reads it) and builds its curve. Null on failure.
std::shared_ptr<const LevelEnvelope> BuildLevelEnvelope(const std::string& utf8Path, int stream, int bus, const LevelOptions& o, LevelReport* report,
                                                        std::string& err, const std::atomic<bool>* cancel = nullptr, std::atomic<int>* percent = nullptr);
// The same, remembered: a file is measured once for the same settings while it does not change. `log` is called only when
// the file really has to be measured.
std::shared_ptr<const LevelEnvelope> CachedLevelEnvelope(const std::string& utf8Path, int stream, int bus, const LevelOptions& o, std::string& err,
                                                         const std::function<void()>& log = {}, const std::atomic<bool>* cancel = nullptr,
                                                         std::atomic<int>* percent = nullptr);
// The figures of a measurement already made (by the monitor, a conversion or the Analyse button). Never measures or waits.
bool CachedLevelReport(const std::string& utf8Path, int stream, int bus, const LevelOptions& o, LevelReport& out);

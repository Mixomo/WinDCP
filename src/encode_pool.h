// Several pictures in flight at once: each worker owns a GPU converter and a GPU JPEG 2000 encoder. The caller submits
// frames in order and takes them back in the same order, so the MXF files are written exactly as by a single encoder.
#pragma once

#include "gpu_convert.h"
#include "gpu_j2k.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// One picture (one eye) to encode. `keep` holds whatever owns the memory the planes of `yuv` point into.
struct EncodeView {
    YuvPicture yuv;
    float eyeRatio = 0.0f;
    std::shared_ptr<const void> keep;
    std::vector<uint8_t> codestream;   // result
    GpuRateHint rate;                  // set by the pool; the worker leaves what it ended with
};

struct EncodeFrame {
    std::vector<EncodeView> views;     // one, or two for 3D
    std::shared_ptr<EncodeFrame> hintFrom;   // set by the pool: the picture whose rate control this one starts from
    std::shared_ptr<const PictureOptions> options;
    float fade = 1.0f;
    std::vector<int32_t> audio;        // carried along so picture and sound are written together
    int64_t number = 0;
    bool ok = false;
    std::string err;
    bool done = false;                 // set by the pool
};

struct EncodePoolSettings {
    int canvasW = 0, canvasH = 0;
    bool is4k = false;
    int codedRate = 24;                // codestreams per second
    double maxMbps = 250.0;
    int workers = 0;                   // 0 = from the free graphics memory and the processor
};

class EncodePool {
public:
    EncodePool();
    ~EncodePool();                     // discards what is still queued
    EncodePool(const EncodePool&) = delete;
    EncodePool& operator=(const EncodePool&) = delete;

    // False (with `why`) when not even one GPU encoder can be opened.
    bool Open(const EncodePoolSettings& s, std::string& why);
    int Workers() const;
    const std::string& Note() const;   // what the encoder accepted (colour space, precincts)
    size_t FreeVramMb() const;         // free graphics memory seen when opening

    void Submit(std::shared_ptr<EncodeFrame> f);
    size_t Pending() const;            // submitted and not yet taken back
    std::shared_ptr<EncodeFrame> Take();   // waits for the oldest one

    // Totals, valid once everything has been taken back.
    int64_t Attempts() const;
    int64_t GuardFrames() const;       // 2K frames encoded again on the CPU
    int ActiveWidth() const;
    int ActiveHeight() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

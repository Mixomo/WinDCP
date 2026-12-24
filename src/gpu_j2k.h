// JPEG 2000 on the GPU (NVIDIA nvJPEG2000): the DCI Cinema encoder used by the converter and the decoder used by the
// DCP player. Both keep the pixels in GPU memory between colour conversion and (de)compression. The CPU codec
// (OpenJPEG) stays as the fallback when nvjpeg2k_0.dll or a CUDA device is missing.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// True when the nvJPEG2000 library can be loaded and a CUDA device exists. `why` explains a failure.
bool GpuJ2kAvailable(std::string& why);

// Where the rate control of a picture starts: what an earlier picture ended with. The step accepted depends on this
// starting point, so the caller chooses it: never from whichever picture an encoder happened to get last.
struct GpuRateHint {
    double q = 3.0;          // quantisation step
    double flatQ = 0.0;      // step and size of a picture that could not fill the cap, 0 = none
    size_t flatLen = 0;
};

class GpuJ2kEncoder {
public:
    GpuJ2kEncoder();
    ~GpuJ2kEncoder();
    GpuJ2kEncoder(const GpuJ2kEncoder&) = delete;
    GpuJ2kEncoder& operator=(const GpuJ2kEncoder&) = delete;

    // `stream` is the cudaStream_t of the GpuConverter that produces the XYZ planes.
    bool Open(int width, int height, bool is4k, int frameRate, void* stream, std::string& err, double maxMbps = 250.0);
    // `dev` = the three int32 XYZ planes (0..4095) in GPU memory. Produces a DCI Cinema codestream under the bit-rate cap.
    bool Encode(const int32_t* const dev[3], std::vector<uint8_t>& out, std::string& err);
    void SetRateHint(const GpuRateHint& h);    // before Encode
    GpuRateHint RateHint() const;              // after Encode: what to start a later picture from
    int Attempts() const { return m_lastAttempts; }
    const std::string& Note() const { return m_note; }
    int GuardsKept() const { return m_guardsKeptFrames; }   // 2K frames that needed two guard bits
    bool LastKeptGuards() const { return m_guardsKept; }    // the last frame did
    void Close();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    int m_lastAttempts = 0;
    std::string m_note;
    bool m_guardsKept = false;
    int m_guardsKeptFrames = 0;
};

class GpuJ2kDecoder {
public:
    GpuJ2kDecoder();
    ~GpuJ2kDecoder();
    GpuJ2kDecoder(const GpuJ2kDecoder&) = delete;
    GpuJ2kDecoder& operator=(const GpuJ2kDecoder&) = delete;

    bool Open(std::string& err);
    // Decodes a JPEG 2000 codestream of 12-bit XYZ and converts it on the GPU to RGBA8 for display, reduced by `step`
    // (1, 2 or 4: box average). `rgba` is resized to (w/step)*(h/step)*4; outW/outH receive that size.
    bool DecodeToRgba(const uint8_t* data, size_t size, int step, std::vector<uint8_t>& rgba, int& outW, int& outH, std::string& err);
    // Raw decoded XYZ planes (uint16 0..4095), for tests.
    bool DecodeToPlanes(const uint8_t* data, size_t size, std::vector<uint16_t> planes[3], int& w, int& h, std::string& err);
    void Close();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

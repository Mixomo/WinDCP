// GPU stage of the DCP pipeline (CUDA): decoded YUV picture -> scaled, letterboxed,
// DCI-XYZ 12-bit code values ready for the JPEG 2000 encoder.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

// A picture in host memory as FFmpeg produced it (planar YUV 4:2:0 / 4:2:2 / 4:4:4, 8 or 10 bit LE).
struct YuvPicture {
    int width = 0;
    int height = 0;
    int chromaWidth = 0;
    int chromaHeight = 0;
    int chromaShiftX = 1;        // 1 = horizontally subsampled chroma
    int chromaShiftY = 1;        // 1 = vertically subsampled chroma
    int bitDepth = 8;            // 8 or 10
    bool fullRange = false;      // JPEG/full range (0-255) instead of video range (16-235)
    bool bt709 = true;           // BT.709 matrix, otherwise BT.601
    bool bt2020 = false;         // BT.2020 non-constant luminance matrix (wins over bt709)
    const uint8_t* plane[3] = {nullptr, nullptr, nullptr};
    int stride[3] = {0, 0, 0};   // bytes per row of each plane
};

// How the picture is placed and coloured on its way into the DCP container.
struct PictureOptions {
    int scaleMode = 0;           // 0 fit inside the canvas, 1 fill the canvas (crops the overflow), 2 stretch to the canvas, 3 custom zoom / offset
    float zoomPct = 100.0f;      // custom: zoom relative to "fit"
    float offsetXPct = 0.0f;     // custom: offset of the picture centre, percent of the canvas width / height
    float offsetYPct = 0.0f;
    float ratio = 0.0f;          // source display aspect (width / height) when the pixels are not square; 0 = from the picture size
    int inGamma = 2;             // transfer function of the source: 0 Rec.709 (camera curve), 1 sRGB, 2 gamma 2.2, 3 gamma 2.4, 4 gamma 2.6, 5 linear, 6 Cineon / DPX log
    int gamut = 0;               // primaries of the source: 0 Rec.709, 1 Rec.2020, 2 Display P3 (D65), 3 DCI-P3 (DCI white), 4 custom, 5 S-Gamut3
    float primaries[8] = {0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f};   // gamut 4: CIE x y of red, green, blue, white
    float brightness = 0.0f;     // -0.5 .. 0.5, added to the encoded RGB
    float contrast = 1.0f;       // 0.5 .. 1.5 around mid grey
    float saturation = 1.0f;     // 0 .. 2
    float gamma = 1.0f;          // 0.5 .. 2, adjustment of the encoded RGB
    std::vector<float> lut;      // optional 3D LUT (.cube): RGB triples, red varies fastest; applied to the encoded RGB
    int lutSize = 0;
};

// Destination 12-bit XYZ planes, width*height int32 each (JPEG 2000 component layout).
struct XyzPlanes {
    int32_t* x = nullptr;
    int32_t* y = nullptr;
    int32_t* z = nullptr;
};

class GpuConverter {
public:
    GpuConverter() = default;
    ~GpuConverter();
    GpuConverter(const GpuConverter&) = delete;
    GpuConverter& operator=(const GpuConverter&) = delete;

    // Selects the CUDA device with the most memory and creates the work stream.
    bool Init(std::string& err);
    // Scaling and colour options used by the next conversions (uploads the LUT once).
    bool SetOptions(const PictureOptions& o, std::string& err);
    // Display aspect of the next pictures when they are one half of a squeezed 3D frame (0 = from the picture size).
    void SetEyeRatio(float r) { m_eyeRatio = r; }
    // Brightness multiplier of the next pictures (0..1), used for fades to and from black.
    void SetFade(float f) { m_fade = f; }
    // Largest picture placed inside the canvas by the conversions so far (without the black bars).
    int ActiveWidth() const { return m_activeW; }
    int ActiveHeight() const { return m_activeH; }
    const std::string& DeviceName() const { return m_deviceName; }

    // Scales `src` to fit inside canvasW x canvasH keeping its aspect ratio (black bars elsewhere),
    // converts to DCI XYZ and writes 12-bit code values to `out` (canvasW*canvasH entries per plane).
    bool Convert(const YuvPicture& src, int canvasW, int canvasH, XyzPlanes& out, std::string& err);

    // Same conversion, but the 12-bit XYZ planes stay in GPU memory (int32, canvasW*canvasH each) for the GPU
    // JPEG 2000 encoder; nothing is copied back to the host. The work is queued on Stream().
    bool ConvertDevice(const YuvPicture& src, int canvasW, int canvasH, std::string& err);
    const int32_t* DevicePlane(int c) const { return m_out[c]; }
    void* Stream() const { return m_stream; }

private:
    std::string m_deviceName;
    void* m_stream = nullptr;             // cudaStream_t
    uint8_t* m_dev[3] = {nullptr, nullptr, nullptr};
    size_t m_devCap[3] = {0, 0, 0};
    int32_t* m_out[3] = {nullptr, nullptr, nullptr};
    size_t m_outCap = 0;
    PictureOptions m_opt;
    float m_eyeRatio = 0.0f;
    float m_fade = 1.0f;
    int m_activeW = 0, m_activeH = 0;
    float* m_lutDev = nullptr;
};

// Linear Rec.709 RGB -> DCI XYZ matrix used by the GPU stage (row-major, includes the 48 cd/m2 scale).
// The preview monitor inverts it to show what the projector will show.
void BuildXyzMatrix(float m[9]);

// ---- Small CUDA helpers shared by the GPU JPEG 2000 encoder and decoder (implemented in gpu_convert.cu) ----
// The CUDA device used by everything (the one with the most memory).
int PickCudaDevice();
// int32 XYZ planes (0..4095) -> uint16 planes, as nvJPEG2000 wants its input. `stream` is a cudaStream_t.
void LaunchNarrowToU16(const int32_t* const src[3], uint16_t* const dst[3], size_t n, void* stream);
// Decoded 12-bit XYZ planes (uint16, `pitchBytes` per row) -> display RGBA8 (Rec.709), optionally box-reduced by `step` (1, 2 or 4).
// `inv` is the XYZ->linear RGB matrix. Output is (w/step) x (h/step) RGBA.
void LaunchXyzToRgba(const uint16_t* x, const uint16_t* y, const uint16_t* z, int w, int h, size_t pitchBytes, int step,
                     uint8_t* rgba, const float inv[9], void* stream);

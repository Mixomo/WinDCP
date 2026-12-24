#include "i18n.h"
#include "gpu_j2k.h"
#include "stage_clock.h"
#include "j2k_compat.h"

#include "gpu_convert.h"
#include "j2k_tileparts.h"

#include <cuda_runtime.h>
#include <windows.h>

#include <algorithm>
#include <optional>
#include <cmath>
#include <cstring>

#ifdef WINDCP_NVJPEG2K
#include "nvjpeg2k.h"
#endif

namespace {

#ifdef WINDCP_NVJPEG2K
bool g_loaded = false, g_tried = false;

bool LoadLibraryOnce() {
    if (!g_tried) {
        g_tried = true;
        g_loaded = LoadLibraryW(L"nvjpeg2k_0.dll") != nullptr;   // next to the executable (delay-loaded import library)
    }
    return g_loaded;
}

std::string Status(nvjpeg2kStatus_t s) {
    const char* names[] = {"success", tr("no inicializado", "not initialised"), tr("parámetro no válido", "invalid parameter"), tr("flujo JPEG 2000 defectuoso", "bad JPEG 2000 stream"), tr("no admitido", "not supported"), tr("fallo del asignador de memoria", "allocator failure"),
                                  tr("fallo de ejecución", "execution failed"), tr("arquitectura incompatible", "architecture mismatch"), tr("error interno", "internal error"), tr("implementación no admitida", "implementation not supported"), tr("tile demasiado grande", "tile too large")};
    return (int)s >= 0 && (int)s < (int)(sizeof(names) / sizeof(names[0])) ? names[s] : "error " + std::to_string((int)s);
}

#define NV(call, what)                                                                     \
    do {                                                                                   \
        const nvjpeg2kStatus_t st_ = (call);                                               \
        if (st_ != NVJPEG2K_STATUS_SUCCESS) { err = std::string("nvJPEG2000 ") + what + ": " + Status(st_); return false; } \
    } while (0)

#define CU(call, what)                                                                     \
    do {                                                                                   \
        const cudaError_t ce_ = (call);                                                    \
        if (ce_ != cudaSuccess) { err = std::string("CUDA ") + what + ": " + cudaGetErrorString(ce_); return false; } \
    } while (0)
#endif

} // namespace

bool GpuJ2kAvailable(std::string& why) {
#ifdef WINDCP_NVJPEG2K
    if (!LoadLibraryOnce()) { why = tr("no se encontró nvjpeg2k_0.dll junto al programa", "nvjpeg2k_0.dll not found next to the program"); return false; }
    if (PickCudaDevice() < 0) { why = tr("no hay dispositivo CUDA", "no CUDA device"); return false; }
    return true;
#else
    why = tr("esta compilación no incluye nvJPEG2000", "this build has no nvJPEG2000");
    return false;
#endif
}

#ifdef WINDCP_NVJPEG2K

// ===================================================================================================
// Encoder
// ===================================================================================================
struct GpuJ2kEncoder::Impl {
    nvjpeg2kEncoder_t enc = nullptr;
    nvjpeg2kEncodeState_t state = nullptr;
    nvjpeg2kEncodeParams_t params = nullptr;
    uint16_t* dev[3] = {nullptr, nullptr, nullptr};
    cudaStream_t stream = nullptr;
    int w = 0, h = 0, fps = 24;
    bool is4k = false;
    size_t maxBytes = 0;          // cap for the finished codestream
    size_t compMax = 0;           // cap for one component (tile-part)
    double q = 3.0;               // quantisation step that carries over from frame to frame
    double flatQ = 0.0;           // step and size of the last frame that could not fill the cap, 0 = none
    size_t flatLen = 0;
    nvjpeg2kEncodeConfig_t cfg{};
    nvjpeg2kImageComponentInfo_t comp[3]{};
};

GpuJ2kEncoder::GpuJ2kEncoder() : m_impl(new Impl) {}
GpuJ2kEncoder::~GpuJ2kEncoder() { Close(); }

void GpuJ2kEncoder::Close() {
    Impl& im = *m_impl;
    if (im.state) nvjpeg2kEncodeStateDestroy(im.state);
    if (im.params) nvjpeg2kEncodeParamsDestroy(im.params);
    if (im.enc) nvjpeg2kEncoderDestroy(im.enc);
    for (auto& p : im.dev) if (p) cudaFree(p);
    im = Impl();
}

bool GpuJ2kEncoder::Open(int width, int height, bool is4k, int frameRate, void* stream, std::string& err, double maxMbps) {
    Close();
    m_guardsKeptFrames = 0;
    if (!GpuJ2kAvailable(err)) return false;
    Impl& im = *m_impl;
    im.w = width;
    im.h = height;
    im.is4k = is4k;
    im.fps = std::max(1, frameRate);
    im.stream = (cudaStream_t)stream;
    // 250 Mbit/s per frame, minus a margin for the tile-part headers and TLM added afterwards; each component at most 80 % of that.
    const double capBits = std::clamp(maxMbps, 20.0, 250.0) * 1e6;
    im.maxBytes = (size_t)(capBits / 8.0 / im.fps) - 64 - 40;
    im.compMax = (size_t)(capBits / 8.0 / im.fps * 0.8) - 32;
    CU(cudaSetDevice(PickCudaDevice()), tr("selección de dispositivo", "set device"));
    for (auto& p : im.dev) CU(cudaMalloc(&p, (size_t)width * height * sizeof(uint16_t)), "alloc");
    NV(nvjpeg2kEncoderCreateSimple(&im.enc), tr("creación del codificador", "encoder create"));
    NV(nvjpeg2kEncodeStateCreate(im.enc, &im.state), tr("estado de codificación", "encode state"));
    NV(nvjpeg2kEncodeParamsCreate(&im.params), tr("parámetros de codificación", "encode params"));

    nvjpeg2kEncodeConfig_t& c = im.cfg;
    std::memset(&c, 0, sizeof(c));
    for (auto& ci : im.comp) { ci.component_width = (uint32_t)width; ci.component_height = (uint32_t)height; ci.precision = 12; ci.sgn = 0; }
    c.stream_type = NVJPEG2K_STREAM_J2K;
    c.color_space = NVJPEG2K_COLORSPACE_SRGB;         // three components with the multi-component transform on
    c.rsiz = 0;                                         // set to the cinema profile after encoding
    c.image_width = (uint32_t)width;
    c.image_height = (uint32_t)height;
    c.enable_tiling = 0;
    c.num_components = 3;
    c.image_comp_info = im.comp;
    c.prog_order = NVJPEG2K_CPRL;
    c.num_layers = 1;
    c.mct_mode = 1;   // cinema streams carry the multi-component transform flag, as OpenJPEG writes them
    c.num_resolutions = is4k ? 7 : 6;                   // 6 / 5 decomposition levels
    c.code_block_w = 32;
    c.code_block_h = 32;
    c.encode_modes = 0;
    c.irreversible = 1;                                 // 9-7 wavelet
    c.num_precincts_init = c.num_resolutions;           // 256x256, 128x128 for the lowest resolution
    for (uint32_t i = 0; i < c.num_resolutions; ++i) {
        const bool lowest = i == c.num_resolutions - 1;   // index 0 is the full resolution for nvJPEG2000
        c.precinct_width[i] = lowest ? 128 : 256;
        c.precinct_height[i] = lowest ? 128 : 256;
    }
    {
        // Probe which fields the library accepts (reported in the error text, to diagnose unsupported combinations).
        std::string tried;
        const nvjpeg2kColorSpace_t spaces[2] = {NVJPEG2K_COLORSPACE_UNKNOWN, NVJPEG2K_COLORSPACE_SRGB};
        bool ok = false;
        for (int variant = 0; variant < 4 && !ok; ++variant) {
            c.color_space = spaces[variant / 2];
            const bool precincts = (variant % 2) == 0;
            c.num_precincts_init = precincts ? c.num_resolutions : 0;
            const nvjpeg2kStatus_t st = nvjpeg2kEncodeParamsSetEncodeConfig(im.params, &c);
            tried += std::string(" [colour=") + (variant / 2 ? "sRGB" : "unknown") + (precincts ? ",precincts" : tr(",sin precintos", ",no precincts")) + ": " + Status(st) + "]";
            ok = st == NVJPEG2K_STATUS_SUCCESS;
            if (ok) m_note = std::string(variant / 2 ? "sRGB" : "unknown") + tr(" espacio de color, ", " colour space, ") + (precincts ? tr("precintos cinema", "cinema precincts") : tr("precintos por defecto", "default precincts"));
        }
        if (!ok) { err = tr("configuración de codificación nvJPEG2000:", "nvJPEG2000 encode config:") + tried; return false; }
    }
    NV(nvjpeg2kEncodeParamsSpecifyQuality(im.params, NVJPEG2K_QUALITY_TYPE_QUANTIZATION_STEP, im.q), "quality");
    return true;
}

namespace {

// Rsiz = cinema profile, and a TLM marker (the DCI profile expects tile-part lengths) in front of the first SOT.
bool FinishCinemaStream(std::vector<uint8_t>& s, bool is4k) {
    if (s.size() < 20 || s[0] != 0xFF || s[1] != 0x4F || s[2] != 0xFF || s[3] != 0x51) return false;
    const uint16_t rsiz = is4k ? 4 : 3;
    s[6] = (uint8_t)(rsiz >> 8);
    s[7] = (uint8_t)rsiz;
    size_t pos = 2;
    bool hasTlm = false;
    while (pos + 4 <= s.size()) {
        if (s[pos] != 0xFF) return false;
        const uint8_t m = s[pos + 1];
        if (m == 0x90) break;   // SOT
        if (m == 0x55) hasTlm = true;
        pos += 2 + (((size_t)s[pos + 2] << 8) | s[pos + 3]);
    }
    if (pos + 12 > s.size() || s[pos + 1] != 0x90) return false;
    if (hasTlm) return true;   // the tile-part split already wrote it
    uint32_t psot = ((uint32_t)s[pos + 6] << 24) | ((uint32_t)s[pos + 7] << 16) | ((uint32_t)s[pos + 8] << 8) | s[pos + 9];
    if (psot == 0) psot = (uint32_t)(s.size() - 2 - pos);   // tile-part runs to the EOC marker
    const uint8_t tlm[10] = {0xFF, 0x55, 0x00, 0x08, 0x00, 0x40, (uint8_t)(psot >> 24), (uint8_t)(psot >> 16), (uint8_t)(psot >> 8), (uint8_t)psot};
    s.insert(s.begin() + (std::ptrdiff_t)pos, tlm, tlm + sizeof(tlm));
    return true;
}

} // namespace

void GpuJ2kEncoder::SetRateHint(const GpuRateHint& h) {
    m_impl->q = h.q;
    m_impl->flatQ = h.flatQ;
    m_impl->flatLen = h.flatLen;
}

GpuRateHint GpuJ2kEncoder::RateHint() const { return {m_impl->q, m_impl->flatQ, m_impl->flatLen}; }

bool GpuJ2kEncoder::Encode(const int32_t* const devIn[3], std::vector<uint8_t>& out, std::string& err) {
    Impl& im = *m_impl;
    if (!im.enc) { err = tr("codificador GPU sin abrir", "GPU encoder not open"); return false; }
    const size_t n = (size_t)im.w * im.h;
    CU(cudaSetDevice(PickCudaDevice()), tr("selección de dispositivo", "set device"));
    LaunchNarrowToU16(devIn, im.dev, n, im.stream);
    CU(cudaGetLastError(), tr("kernel estrecho", "narrow kernel"));

    void* ptr[3] = {im.dev[0], im.dev[1], im.dev[2]};
    size_t pitch[3] = {(size_t)im.w * 2, (size_t)im.w * 2, (size_t)im.w * 2};
    nvjpeg2kImage_t img{ptr, pitch, NVJPEG2K_UINT16, 3};

    // Rate control: the encoder is driven by a quantisation step, the cinema limit is on the size. Search the step
    // (log domain) for the largest codestream that still fits; the previous frame's step is the starting point.
    double lo = 0.0, hi = 0.0;          // lo: too big (step too fine); hi: fits
    double loFill = 0.0, hiFill = 0.0;  // how full each of those was
    double lastQ = 0.0, lastFill = 0.0; // the attempt before, to measure how size follows the step for this picture
    double q = im.flatQ > 0.0 ? im.flatQ : im.q;   // a run of flat frames goes straight to their step
    double prevQ = 0.0;
    size_t prevLen = 0;
    bool flat = false;
    std::vector<uint8_t> best;
    size_t bestLen = 0;
    m_lastAttempts = 0;
    // How close the last attempt came to whichever cap binds first, the whole frame or its largest component (1 = at it).
    // In black and white nearly everything is in one component: the frame then never gets near its own cap.
    double fill = 0.0;
    // One attempt: encode with step `qq`; `fit` tells whether the finished stream (split into component tile-parts when possible) is under the caps.
    auto attempt = [&](double qq, size_t& len, bool& fit, std::string& e) -> bool {
        const std::string& err = e;
        (void)err;
        std::optional<stage::Timer> tm(std::in_place, stage::Encode);
        nvjpeg2kStatus_t st = nvjpeg2kEncodeParamsSpecifyQuality(im.params, NVJPEG2K_QUALITY_TYPE_QUANTIZATION_STEP, qq);
        if (st == NVJPEG2K_STATUS_SUCCESS) st = nvjpeg2kEncode(im.enc, im.state, im.params, &img, im.stream);
        if (st != NVJPEG2K_STATUS_SUCCESS) { e = tr("codificación nvJPEG2000: ", "nvJPEG2000 encode: ") + Status(st); return false; }
        size_t raw = 0;
        st = nvjpeg2kEncodeRetrieveBitstream(im.enc, im.state, nullptr, &raw, im.stream);
        if (st != NVJPEG2K_STATUS_SUCCESS) { e = tr("tamaño del flujo nvJPEG2000: ", "nvJPEG2000 bitstream size: ") + Status(st); return false; }
        ++m_lastAttempts;
        len = raw;
        fit = false;
        fill = (double)raw / (double)im.maxBytes;
        if (raw > im.maxBytes) return true;           // too big, no need to look at the data
        std::vector<uint8_t> data(raw);
        size_t l2 = raw;
        st = nvjpeg2kEncodeRetrieveBitstream(im.enc, im.state, data.data(), &l2, im.stream);
        if (st != NVJPEG2K_STATUS_SUCCESS || cudaStreamSynchronize(im.stream) != cudaSuccess) { e = tr("flujo nvJPEG2000: ", "nvJPEG2000 bitstream: ") + Status(st); return false; }
        tm.emplace(stage::Split);
        std::vector<uint8_t> split;
        size_t comp[3];
        std::string why;
        bool guards = false;   // DCI 2K wants one guard bit, 4K two (what nvJPEG2000 writes)
        if (SplitComponentTileParts(data, split, comp, why, im.is4k ? 0 : 1, &guards, im.is4k)) {
            len = split.size();
            const size_t largest = std::max({comp[0], comp[1], comp[2]});
            fit = split.size() <= im.maxBytes && largest <= im.compMax;
            fill = std::max((double)split.size() / (double)im.maxBytes, (double)largest / (double)im.compMax);
            if (fit) { best.swap(split); m_guardsKept = guards; }
        } else {
            m_note = tr("un solo tile-part (", "single tile-part (") + why + ")";
            len = l2;
            fit = l2 <= im.compMax;                   // one part holds everything: keep the whole frame under the component cap
            fill = (double)l2 / (double)im.compMax;
            if (fit) best.swap(data);
        }
        return true;
    };
    for (int i = 0; i < 12; ++i) {
        q = std::clamp(q, 0.02, 100000.0);
        size_t len = 0;
        bool fit = false;
        if (!attempt(q, len, fit, err)) return false;
        if (fit) {
            bestLen = best.size();
            hi = q;
            hiFill = fill;
            if (fill >= 0.90) break;   // close enough to the cap that binds
            // A frame with little detail (black, titles) cannot reach the cap: stop at the finest step, or when a much finer
            // step (or the same step as the frame before) gives about the same size.
            const bool sameAsBefore = i == 0 && im.flatLen > 0 && len <= im.flatLen + im.flatLen / 50 && len + im.flatLen / 50 >= im.flatLen;
            const bool saturated = prevLen > 0 && q < prevQ * 0.5 && len <= prevLen + prevLen / 50;
            if (q <= 0.02 || sameAsBefore || saturated) { flat = true; break; }
            prevQ = q;
            prevLen = len;
        } else {
            lo = q;
            loFill = fill;
        }
        if (lo > 0.0 && hi > 0.0) {
            if (hi / lo < 1.01) break;
            // between the two, where a straight line in log-log says the target is (kept away from the ends)
            double t = loFill > hiFill ? std::log(loFill / 0.95) / std::log(loFill / std::max(hiFill, 1e-6)) : 0.5;
            t = std::clamp(t, 0.15, 0.85);
            q = lo * std::pow(hi / lo, t);
        } else {
            // Size falls roughly with q^-1.1 here, and as measured once there are two attempts: jump toward the target,
            // a bit beyond so the next try lands inside.
            double fall = 1.1;
            if (lastQ > 0.0 && std::abs(std::log(q / lastQ)) > 0.02) fall = std::clamp(std::log(lastFill / fill) / std::log(q / lastQ), 0.35, 2.0);
            lastQ = q;
            lastFill = fill;
            q *= std::pow(std::max(0.05, fill / 0.95), 1.0 / fall);
        }
    }
    int guard = 0;
    while (bestLen == 0 && guard++ < 30) {   // never found a fit: coarsen until it does
        q *= 1.4;
        size_t len = 0;
        bool fit = false;
        if (!attempt(q, len, fit, err)) return false;
        if (fit) { bestLen = best.size(); hi = q; }
    }
    if (bestLen == 0) { err = tr("el codificador GPU no pudo ajustar el fotograma al límite de bits de cine", "the GPU encoder could not fit the frame in the cinema bit-rate limit"); return false; }
    best.resize(bestLen);
    im.flatQ = flat ? hi : 0.0;
    im.flatLen = flat ? bestLen : 0;
    if (!flat) im.q = hi > 0 ? hi : q;   // the step of a flat frame is no guide for the next picture
    if (!FinishCinemaStream(best, im.is4k)) { err = tr("estructura de codestream inesperada del codificador GPU", "unexpected codestream layout from the GPU encoder"); return false; }
    // FF FF where old media blocks choke on it (ISDCF Note 1): a slightly coarser step moves every byte
    for (int k = 1; k <= 8 && HitsLegacyFFFF(best.data(), best.size()); ++k) {
        size_t len = 0;
        bool fit = false;
        if (!attempt(hi * (1.0 + 0.004 * k), len, fit, err)) return false;
        if (fit && !FinishCinemaStream(best, im.is4k)) { err = tr("estructura de codestream inesperada del codificador GPU", "unexpected codestream layout from the GPU encoder"); return false; }
    }
    out.swap(best);
    if (m_guardsKept) ++m_guardsKeptFrames;
    return true;
}

// ===================================================================================================
// Decoder
// ===================================================================================================
struct GpuJ2kDecoder::Impl {
    nvjpeg2kHandle_t handle = nullptr;
    nvjpeg2kDecodeState_t state = nullptr;
    nvjpeg2kStream_t stream = nullptr;
    cudaStream_t cs = nullptr;
    uint16_t* planes[3] = {nullptr, nullptr, nullptr};
    size_t pitch = 0;
    size_t cap = 0;                 // bytes per plane allocated
    int pw = 0, ph = 0;
    uint8_t* devRgba = nullptr;
    size_t rgbaCap = 0;
    uint8_t* pinned = nullptr;
    size_t pinnedCap = 0;
    float inv[9] = {};
};

GpuJ2kDecoder::GpuJ2kDecoder() : m_impl(new Impl) {}
GpuJ2kDecoder::~GpuJ2kDecoder() { Close(); }

void GpuJ2kDecoder::Close() {
    Impl& im = *m_impl;
    if (im.cs) cudaStreamSynchronize(im.cs);
    if (im.stream) nvjpeg2kStreamDestroy(im.stream);
    if (im.state) nvjpeg2kDecodeStateDestroy(im.state);
    if (im.handle) nvjpeg2kDestroy(im.handle);
    for (auto& p : im.planes) if (p) cudaFree(p);
    if (im.devRgba) cudaFree(im.devRgba);
    if (im.pinned) cudaFreeHost(im.pinned);
    if (im.cs) cudaStreamDestroy(im.cs);
    im = Impl();
}

namespace {
void Invert3(const float m[9], float inv[9]) {
    const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    const double id = 1.0 / (a * A + b * B + c * C);
    inv[0] = (float)(A * id);
    inv[1] = (float)(-(b * i - c * h) * id);
    inv[2] = (float)((b * f - c * e) * id);
    inv[3] = (float)(B * id);
    inv[4] = (float)((a * i - c * g) * id);
    inv[5] = (float)(-(a * f - c * d) * id);
    inv[6] = (float)(C * id);
    inv[7] = (float)(-(a * h - b * g) * id);
    inv[8] = (float)((a * e - b * d) * id);
}
} // namespace

bool GpuJ2kDecoder::Open(std::string& err) {
    Close();
    if (!GpuJ2kAvailable(err)) return false;
    Impl& im = *m_impl;
    CU(cudaSetDevice(PickCudaDevice()), tr("selección de dispositivo", "set device"));
    CU(cudaStreamCreate(&im.cs), "stream");
    NV(nvjpeg2kCreateSimple(&im.handle), "create");
    NV(nvjpeg2kDecodeStateCreate(im.handle, &im.state), tr("estado de decodificación", "decode state"));
    NV(nvjpeg2kStreamCreate(&im.stream), tr("creación del flujo", "stream create"));
    float m[9];
    BuildXyzMatrix(m);
    Invert3(m, im.inv);
    return true;
}

bool GpuJ2kDecoder::DecodeToPlanes(const uint8_t* data, size_t size, std::vector<uint16_t> planes[3], int& w, int& h, std::string& err) {
    Impl& im = *m_impl;
    if (!im.handle) { err = tr("decodificador GPU sin abrir", "GPU decoder not open"); return false; }
    CU(cudaSetDevice(PickCudaDevice()), tr("selección de dispositivo", "set device"));
    NV(nvjpeg2kStreamParse(im.handle, data, size, 0, 0, im.stream), "parse");
    nvjpeg2kImageInfo_t info{};
    NV(nvjpeg2kStreamGetImageInfo(im.stream, &info), tr("información de imagen", "image info"));
    if (info.num_components < 3) { err = tr("el codestream tiene menos de 3 componentes", "the codestream has fewer than 3 components"); return false; }
    w = (int)info.image_width;
    h = (int)info.image_height;
    if (w != im.pw || h != im.ph || !im.planes[0]) {
        for (auto& p : im.planes) { if (p) cudaFree(p); p = nullptr; }
        size_t pitch = 0;
        for (auto& p : im.planes) CU(cudaMallocPitch((void**)&p, &pitch, (size_t)w * 2, (size_t)h), tr("reserva de planos", "alloc planes"));
        im.pitch = pitch;
        im.pw = w;
        im.ph = h;
    }
    void* ptr[3] = {im.planes[0], im.planes[1], im.planes[2]};
    size_t pitch[3] = {im.pitch, im.pitch, im.pitch};
    nvjpeg2kImage_t out{ptr, pitch, NVJPEG2K_UINT16, 3};
    NV(nvjpeg2kDecode(im.handle, im.state, im.stream, &out, im.cs), "decode");
    for (int c = 0; c < 3; ++c) {
        planes[c].resize((size_t)w * h);
        CU(cudaMemcpy2DAsync(planes[c].data(), (size_t)w * 2, im.planes[c], im.pitch, (size_t)w * 2, (size_t)h, cudaMemcpyDeviceToHost, im.cs), "copy");
    }
    CU(cudaStreamSynchronize(im.cs), "sync");
    return true;
}

bool GpuJ2kDecoder::DecodeToRgba(const uint8_t* data, size_t size, int step, std::vector<uint8_t>& rgba, int& outW, int& outH, std::string& err) {
    Impl& im = *m_impl;
    if (!im.handle) { err = tr("decodificador GPU sin abrir", "GPU decoder not open"); return false; }
    step = (step >= 4) ? 4 : (step >= 2 ? 2 : 1);
    CU(cudaSetDevice(PickCudaDevice()), tr("selección de dispositivo", "set device"));
    NV(nvjpeg2kStreamParse(im.handle, data, size, 0, 0, im.stream), "parse");
    nvjpeg2kImageInfo_t info{};
    NV(nvjpeg2kStreamGetImageInfo(im.stream, &info), tr("información de imagen", "image info"));
    if (info.num_components < 3) { err = tr("el codestream tiene menos de 3 componentes", "the codestream has fewer than 3 components"); return false; }
    const int w = (int)info.image_width, h = (int)info.image_height;
    if (w != im.pw || h != im.ph || !im.planes[0]) {
        for (auto& p : im.planes) { if (p) cudaFree(p); p = nullptr; }
        size_t pitch = 0;
        for (auto& p : im.planes) CU(cudaMallocPitch((void**)&p, &pitch, (size_t)w * 2, (size_t)h), tr("reserva de planos", "alloc planes"));
        im.pitch = pitch;
        im.pw = w;
        im.ph = h;
    }
    void* ptr[3] = {im.planes[0], im.planes[1], im.planes[2]};
    size_t pitch[3] = {im.pitch, im.pitch, im.pitch};
    nvjpeg2kImage_t out{ptr, pitch, NVJPEG2K_UINT16, 3};
    NV(nvjpeg2kDecode(im.handle, im.state, im.stream, &out, im.cs), "decode");

    outW = w / step;
    outH = h / step;
    const size_t bytes = (size_t)outW * outH * 4;
    if (bytes > im.rgbaCap) {
        if (im.devRgba) cudaFree(im.devRgba);
        im.devRgba = nullptr;
        CU(cudaMalloc((void**)&im.devRgba, bytes), tr("reserva de rgba", "alloc rgba"));
        im.rgbaCap = bytes;
    }
    if (bytes > im.pinnedCap) {
        if (im.pinned) cudaFreeHost(im.pinned);
        im.pinned = nullptr;
        CU(cudaMallocHost((void**)&im.pinned, bytes), tr("reserva de memoria fijada", "alloc pinned"));
        im.pinnedCap = bytes;
    }
    LaunchXyzToRgba(im.planes[0], im.planes[1], im.planes[2], w, h, im.pitch, step, im.devRgba, im.inv, im.cs);
    CU(cudaGetLastError(), tr("kernel de color", "colour kernel"));
    CU(cudaMemcpyAsync(im.pinned, im.devRgba, bytes, cudaMemcpyDeviceToHost, im.cs), "copy");
    CU(cudaStreamSynchronize(im.cs), "sync");
    rgba.resize(bytes);
    std::memcpy(rgba.data(), im.pinned, bytes);
    return true;
}

#else   // built without nvJPEG2000: the classes exist but never open, so callers fall back to the CPU codec

struct GpuJ2kEncoder::Impl {};
GpuJ2kEncoder::GpuJ2kEncoder() : m_impl(new Impl) {}
GpuJ2kEncoder::~GpuJ2kEncoder() {}
void GpuJ2kEncoder::Close() {}
void GpuJ2kEncoder::SetRateHint(const GpuRateHint&) {}
GpuRateHint GpuJ2kEncoder::RateHint() const { return {}; }
bool GpuJ2kEncoder::Open(int, int, bool, int, void*, std::string& err, double) { err = tr("esta compilación no incluye nvJPEG2000", "this build has no nvJPEG2000"); return false; }
bool GpuJ2kEncoder::Encode(const int32_t* const[3], std::vector<uint8_t>&, std::string& err) { err = tr("no hay codificador GPU", "no GPU encoder"); return false; }

struct GpuJ2kDecoder::Impl {};
GpuJ2kDecoder::GpuJ2kDecoder() : m_impl(new Impl) {}
GpuJ2kDecoder::~GpuJ2kDecoder() {}
void GpuJ2kDecoder::Close() {}
bool GpuJ2kDecoder::Open(std::string& err) { err = tr("esta compilación no incluye nvJPEG2000", "this build has no nvJPEG2000"); return false; }
bool GpuJ2kDecoder::DecodeToRgba(const uint8_t*, size_t, int, std::vector<uint8_t>&, int&, int&, std::string& err) { err = tr("no hay decodificador GPU", "no GPU decoder"); return false; }
bool GpuJ2kDecoder::DecodeToPlanes(const uint8_t*, size_t, std::vector<uint16_t>[3], int&, int&, std::string& err) { err = tr("no hay decodificador GPU", "no GPU decoder"); return false; }

#endif

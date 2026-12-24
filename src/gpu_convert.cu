// CUDA kernels and host wrapper for the picture pipeline.
//
// One kernel does the whole picture stage per destination pixel:
//   YUV (8/10-bit, 4:2:0/4:2:2/4:4:4) -> RGB (BT.709 or BT.601, video or full range)
//   -> linear light (Rec.709 transfer) -> anti-aliased area sampling over the source footprint
//   -> XYZ (source white point kept, 48 cd/m2 reference)
//   -> DCI gamma 2.6 encode -> 12-bit code values.
#include "i18n.h"
#include "gpu_convert.h"

#include <cuda_runtime.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

struct KParams {
    int srcW, srcH;          // luma size of the source
    int cw, ch;              // chroma size
    int shiftX, shiftY;      // chroma subsampling shifts
    int bps;                 // bytes per sample: 1 or 2
    int bitDepth;
    int fullRange;
    int bt709;
    int offX, offY;          // placement of the picture inside the canvas
    int fitW, fitH;          // size of the picture inside the canvas
    int taps;                // samples per axis for anti-aliasing (1..4)
    float footX, footY;      // source pixels per destination pixel
    int dstW, dstH;
    float m[9];              // linear source RGB -> DCI XYZ, includes 48/52.37 scale
    int transfer;            // source transfer function (see PictureOptions::inGamma)
    int hasGrade;
    float bright, contrast, sat, invGamma;
    int lutN;
    const float* lut;
    float fade;
};

__device__ __forceinline__ float ReadSample(const uint8_t* base, int stride, int bps, int x, int y) {
    const uint8_t* p = base + (size_t)y * stride + (size_t)x * bps;
    return bps == 1 ? (float)p[0] : (float)(p[0] | (p[1] << 8));
}

__device__ __forceinline__ float Rec709ToLinear(float v) {
    return v < 0.081f ? v / 4.5f : powf((v + 0.099f) / 1.099f, 1.0f / 0.45f);
}

__device__ __forceinline__ float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

__device__ __forceinline__ float ToLinear(float v, int kind) {
    switch (kind) {
    case 1: return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
    case 2: return powf(v, 2.2f);
    case 3: return powf(v, 2.4f);
    case 4: return powf(v, 2.6f);
    case 5: return v;
    case 6: {   // Cineon / DPX printing density (10-bit code 685 = white, 95 = black)
        const float off = powf(10.0f, (95.0f - 685.0f) * 0.002f / 0.6f);
        return fmaxf(0.0f, (powf(10.0f, (1023.0f * v - 685.0f) * 0.002f / 0.6f) - off) / (1.0f - off));
    }
    default: return Rec709ToLinear(v);
    }
}

// Colour adjustments and the optional 3D LUT, on the encoded RGB in 0..1.
__device__ __forceinline__ void GradeRgb(const KParams& p, float& r, float& g, float& b) {
    if (p.hasGrade) {
        const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        r = y + (r - y) * p.sat; g = y + (g - y) * p.sat; b = y + (b - y) * p.sat;
        r = (r - 0.5f) * p.contrast + 0.5f + p.bright;
        g = (g - 0.5f) * p.contrast + 0.5f + p.bright;
        b = (b - 0.5f) * p.contrast + 0.5f + p.bright;
        r = powf(Clamp01(r), p.invGamma); g = powf(Clamp01(g), p.invGamma); b = powf(Clamp01(b), p.invGamma);
    }
    if (p.lutN > 1) {
        const int n = p.lutN;
        const float fr = Clamp01(r) * (n - 1), fg = Clamp01(g) * (n - 1), fb = Clamp01(b) * (n - 1);
        const int r0 = min((int)fr, n - 2), g0 = min((int)fg, n - 2), b0 = min((int)fb, n - 2);
        const float tr = fr - r0, tg = fg - g0, tb = fb - b0;
        float o[3] = {0, 0, 0};
        for (int k = 0; k < 8; ++k) {
            const int dr = k & 1, dg = (k >> 1) & 1, db = (k >> 2) & 1;
            const float w = (dr ? tr : 1 - tr) * (dg ? tg : 1 - tg) * (db ? tb : 1 - tb);
            const float* c = p.lut + (((size_t)(b0 + db) * n + (g0 + dg)) * n + (r0 + dr)) * 3;
            o[0] += w * c[0]; o[1] += w * c[1]; o[2] += w * c[2];
        }
        r = o[0]; g = o[1]; b = o[2];
    }
}

__global__ void PictureToXyzKernel(KParams p,
                                   const uint8_t* __restrict__ py, const uint8_t* __restrict__ pu,
                                   const uint8_t* __restrict__ pv, int sY, int sC,
                                   int32_t* __restrict__ outX, int32_t* __restrict__ outY,
                                   int32_t* __restrict__ outZ) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= p.dstW || y >= p.dstH) return;

    const size_t idx = (size_t)y * p.dstW + x;
    const int lx = x - p.offX, ly = y - p.offY;
    if (lx < 0 || ly < 0 || lx >= p.fitW || ly >= p.fitH) {   // letterbox / pillarbox: black
        outX[idx] = 0; outY[idx] = 0; outZ[idx] = 0;
        return;
    }

    // Centre of this destination pixel in source coordinates.
    const float cu = ((float)lx + 0.5f) * p.footX - 0.5f;
    const float cv = ((float)ly + 0.5f) * p.footY - 0.5f;

    // Scale factors for the YUV -> RGB step.
    const float s = (float)(1 << (p.bitDepth - 8));
    const float maxv = (float)((1 << p.bitDepth) - 1);
    float yoff, yrng, cen, crng;
    if (p.fullRange) { yoff = 0.0f; yrng = maxv; cen = 128.0f * s; crng = maxv; }
    else             { yoff = 16.0f * s; yrng = 219.0f * s; cen = 128.0f * s; crng = 224.0f * s; }

    float r = 0.0f, g = 0.0f, b = 0.0f;
    const int n = p.taps;
    const float inv = 1.0f / (float)(n * n);
    for (int j = 0; j < n; ++j) {
        const float oy = ((j + 0.5f) / (float)n - 0.5f) * p.footY;
        int sy = (int)floorf(cv + oy + 0.5f);
        sy = sy < 0 ? 0 : (sy >= p.srcH ? p.srcH - 1 : sy);
        const int cy = min(sy >> p.shiftY, p.ch - 1);
        for (int i = 0; i < n; ++i) {
            const float ox = ((i + 0.5f) / (float)n - 0.5f) * p.footX;
            int sx = (int)floorf(cu + ox + 0.5f);
            sx = sx < 0 ? 0 : (sx >= p.srcW ? p.srcW - 1 : sx);
            const int cx = min(sx >> p.shiftX, p.cw - 1);

            const float Y = (ReadSample(py, sY, p.bps, sx, sy) - yoff) / yrng;
            const float U = (ReadSample(pu, sC, p.bps, cx, cy) - cen) / crng;
            const float V = (ReadSample(pv, sC, p.bps, cx, cy) - cen) / crng;

            float R, G, B;
            if (p.bt709 == 2) {
                R = Y + 1.4746f * V;
                G = Y - 0.16455f * U - 0.57135f * V;
                B = Y + 1.8814f * U;
            } else if (p.bt709) {
                R = Y + 1.5748f * V;
                G = Y - 0.1873f * U - 0.4681f * V;
                B = Y + 1.8556f * U;
            } else {
                R = Y + 1.4020f * V;
                G = Y - 0.3441f * U - 0.7141f * V;
                B = Y + 1.7720f * U;
            }
            R = Clamp01(R); G = Clamp01(G); B = Clamp01(B);
            if (p.hasGrade || p.lutN > 1) GradeRgb(p, R, G, B);
            r += ToLinear(Clamp01(R), p.transfer);
            g += ToLinear(Clamp01(G), p.transfer);
            b += ToLinear(Clamp01(B), p.transfer);
        }
    }
    r *= inv * p.fade; g *= inv * p.fade; b *= inv * p.fade;

    const float X = p.m[0] * r + p.m[1] * g + p.m[2] * b;
    const float Yc = p.m[3] * r + p.m[4] * g + p.m[5] * b;
    const float Zc = p.m[6] * r + p.m[7] * g + p.m[8] * b;

    // DCI encoding: code = 4095 * (X / 52.37)^(1/2.6), with X already in cd/m2 scale.
    auto encode = [](float v) {
        float c = powf(Clamp01(v / 52.37f), 1.0f / 2.6f) * 4095.0f + 0.5f;
        int ci = (int)c;
        return ci < 0 ? 0 : (ci > 4095 ? 4095 : ci);
    };
    outX[idx] = encode(X);
    outY[idx] = encode(Yc);
    outZ[idx] = encode(Zc);
}

// Linear Rec.709 RGB -> DCI XYZ, 48 cd/m2 reference white. The white point of the source is kept (D65 stays D65), as
// DCP-o-matic and OpenDCP do by default: adapting it to the DCI white would turn neutral greys green on the screen.
void BuildMatrix(float m[9]) {
    const double M709[3][3] = {{0.4124564, 0.3575761, 0.1804375},
                               {0.2126729, 0.7151522, 0.0721750},
                               {0.0193339, 0.1191920, 0.9503041}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m[i * 3 + j] = (float)(M709[i][j] * 48.0);
}

// Linear RGB of the given primaries -> DCI XYZ, 48 cd/m2 reference white. gamut: 1 Rec.2020, 2 Display P3 (D65), 3 DCI-P3 (DCI white).
void BuildMatrixGamut(int gamut, const float custom[8], float m[9]) {
    struct Prim { double rx, ry, gx, gy, bx, by, wx, wy; };
    Prim pr;
    switch (gamut) {
    case 1: pr = {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290}; break;
    case 2: pr = {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290}; break;
    case 4: pr = {custom[0], custom[1], custom[2], custom[3], custom[4], custom[5], custom[6], custom[7]}; break;
    case 5: pr = {0.730, 0.280, 0.140, 0.855, 0.100, -0.050, 0.3127, 0.3290}; break;   // S-Gamut3
    default: pr = {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.314, 0.351}; break;
    }
    auto xyz = [](double x, double y, double v[3]) { v[0] = x / y; v[1] = 1.0; v[2] = (1.0 - x - y) / y; };
    double r[3], g[3], b[3], w[3];
    xyz(pr.rx, pr.ry, r); xyz(pr.gx, pr.gy, g); xyz(pr.bx, pr.by, b); xyz(pr.wx, pr.wy, w);
    // solve [r g b] * S = w
    const double M[3][3] = {{r[0], g[0], b[0]}, {r[1], g[1], b[1]}, {r[2], g[2], b[2]}};
    auto det3 = [](const double a[3][3]) {
        return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    };
    const double d = det3(M);
    double S[3];
    for (int c = 0; c < 3; ++c) {
        double T[3][3];
        for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) T[i][j] = (j == c) ? w[i] : M[i][j];
        S[c] = det3(T) / d;
    }
    double rgb2xyz[3][3];
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) rgb2xyz[i][j] = M[i][j] * S[j];
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) m[i * 3 + j] = (float)(rgb2xyz[i][j] * 48.0);   // white point kept
}

bool Check(cudaError_t e, const char* what, std::string& err) {
    if (e == cudaSuccess) return true;
    char buf[512];
    snprintf(buf, sizeof(buf), "%s: %s", what, cudaGetErrorString(e));
    err = buf;
    return false;
}

} // namespace

void BuildXyzMatrix(float m[9]) { BuildMatrix(m); }

GpuConverter::~GpuConverter() {
    if (m_lutDev) cudaFree(m_lutDev);
    for (auto& d : m_dev) if (d) cudaFree(d);
    for (auto& o : m_out) if (o) cudaFree(o);
    if (m_stream) cudaStreamDestroy((cudaStream_t)m_stream);
}

bool GpuConverter::Init(std::string& err) {
    int count = 0;
    if (!Check(cudaGetDeviceCount(&count), "cudaGetDeviceCount", err)) return false;
    if (count <= 0) { err = tr("No se encontró ninguna GPU CUDA", "No CUDA device found"); return false; }
    int best = 0;
    size_t bestMem = 0;
    for (int i = 0; i < count; ++i) {
        cudaDeviceProp prop{};
        cudaGetDeviceProperties(&prop, i);
        if (prop.totalGlobalMem > bestMem) { bestMem = prop.totalGlobalMem; best = i; }
    }
    if (!Check(cudaSetDevice(best), "cudaSetDevice", err)) return false;
    cudaDeviceProp prop{};
    cudaGetDeviceProperties(&prop, best);
    m_deviceName = prop.name;
    cudaStream_t st = nullptr;
    if (!Check(cudaStreamCreate(&st), "cudaStreamCreate", err)) return false;
    m_stream = st;
    return true;
}

bool GpuConverter::SetOptions(const PictureOptions& o, std::string& err) {
    m_opt = o;
    if (m_lutDev) { cudaFree(m_lutDev); m_lutDev = nullptr; }
    if (o.lutSize > 1 && o.lut.size() == (size_t)o.lutSize * o.lutSize * o.lutSize * 3) {
        if (!Check(cudaMalloc(&m_lutDev, o.lut.size() * sizeof(float)), "cudaMalloc(LUT)", err)) return false;
        if (!Check(cudaMemcpy(m_lutDev, o.lut.data(), o.lut.size() * sizeof(float), cudaMemcpyHostToDevice), tr("copia de la LUT", "copy LUT"), err)) return false;
    }
    return true;
}

bool GpuConverter::ConvertDevice(const YuvPicture& src, int canvasW, int canvasH, std::string& err) {
    if (!m_stream) { err = tr("conversor GPU sin inicializar", "GPU converter not initialised"); return false; }
    if (src.width <= 0 || src.height <= 0 || canvasW <= 0 || canvasH <= 0) { err = tr("tamaño de imagen no válido", "invalid picture size"); return false; }
    const cudaStream_t st = (cudaStream_t)m_stream;
    const int bps = src.bitDepth > 8 ? 2 : 1;

    // Upload the three planes (pitched copies, no CPU-side repacking).
    const int planeW[3] = {src.width, src.chromaWidth, src.chromaWidth};
    const int planeH[3] = {src.height, src.chromaHeight, src.chromaHeight};
    for (int p = 0; p < 3; ++p) {
        const size_t need = (size_t)planeW[p] * bps * planeH[p];
        if (need > m_devCap[p]) {
            if (m_dev[p]) cudaFree(m_dev[p]);
            m_dev[p] = nullptr;
            if (!Check(cudaMalloc(&m_dev[p], need), "cudaMalloc(input)", err)) return false;
            m_devCap[p] = need;
        }
        if (!Check(cudaMemcpy2DAsync(m_dev[p], (size_t)planeW[p] * bps, src.plane[p], src.stride[p],
                                     (size_t)planeW[p] * bps, planeH[p], cudaMemcpyHostToDevice, st),
                   "cudaMemcpy2D(input)", err)) return false;
    }

    const size_t outCount = (size_t)canvasW * canvasH;
    if (outCount * sizeof(int32_t) > m_outCap) {
        for (auto& o : m_out) { if (o) cudaFree(o); o = nullptr; }
        for (auto& o : m_out)
            if (!Check(cudaMalloc(&o, outCount * sizeof(int32_t)), "cudaMalloc(output)", err)) return false;
        m_outCap = outCount * sizeof(int32_t);
    }

    // Fit the picture inside the canvas, keeping its aspect ratio (even sizes).
    const double sa = m_opt.ratio > 0.1f ? (double)m_opt.ratio : (m_eyeRatio > 0.1f ? (double)m_eyeRatio : (double)src.width / src.height);
    double fw = canvasW, fh = canvasW / sa;
    if (m_opt.scaleMode == 1) { if (fh < canvasH) { fh = canvasH; fw = canvasH * sa; } }              // fill: cover the canvas
    else if (m_opt.scaleMode == 2) { fw = canvasW; fh = canvasH; }                                     // stretch
    else if (fh > canvasH) { fh = canvasH; fw = canvasH * sa; }                                        // fit (also the base of custom)
    double cxo = 0.0, cyo = 0.0;
    if (m_opt.scaleMode == 3) {
        const double z = std::clamp((double)m_opt.zoomPct, 10.0, 400.0) / 100.0;
        fw *= z; fh *= z;
        cxo = m_opt.offsetXPct / 100.0 * canvasW;
        cyo = m_opt.offsetYPct / 100.0 * canvasH;
    }
    KParams p{};
    p.fitW = std::max(2, ((int)std::lround(fw)) & ~1);
    p.fitH = std::max(2, ((int)std::lround(fh)) & ~1);
    p.offX = (int)std::lround((canvasW - p.fitW) / 2.0 + cxo);
    p.offY = (int)std::lround((canvasH - p.fitH) / 2.0 + cyo);
    m_activeW = std::max(m_activeW, std::min(p.fitW, canvasW));
    m_activeH = std::max(m_activeH, std::min(p.fitH, canvasH));
    p.srcW = src.width;
    p.srcH = src.height;
    p.cw = src.chromaWidth;
    p.ch = src.chromaHeight;
    p.shiftX = src.chromaShiftX;
    p.shiftY = src.chromaShiftY;
    p.bps = bps;
    p.bitDepth = src.bitDepth > 8 ? 10 : 8;
    p.fullRange = src.fullRange ? 1 : 0;
    p.bt709 = src.bt2020 ? 2 : (src.bt709 ? 1 : 0);
    p.footX = (float)src.width / (float)p.fitW;
    p.footY = (float)src.height / (float)p.fitH;
    const float foot = std::max(p.footX, p.footY);
    p.taps = std::min(4, std::max(1, (int)std::ceil(foot)));
    p.dstW = canvasW;
    p.dstH = canvasH;
    if (m_opt.gamut == 0) BuildMatrix(p.m); else BuildMatrixGamut(m_opt.gamut, m_opt.primaries, p.m);
    p.transfer = m_opt.inGamma;
    p.hasGrade = (m_opt.brightness != 0.0f || m_opt.contrast != 1.0f || m_opt.saturation != 1.0f || m_opt.gamma != 1.0f) ? 1 : 0;
    p.bright = m_opt.brightness;
    p.contrast = m_opt.contrast;
    p.sat = m_opt.saturation;
    p.invGamma = 1.0f / std::max(0.1f, m_opt.gamma);
    // m_fade is how bright the picture should look; the pixels are in linear light here, so it takes the display gamma
    p.fade = m_fade >= 1.0f ? 1.0f : powf(m_fade, 2.6f);
    p.lutN = m_lutDev ? m_opt.lutSize : 0;
    p.lut = m_lutDev;

    dim3 block(16, 16);
    dim3 grid((canvasW + block.x - 1) / block.x, (canvasH + block.y - 1) / block.y);
    PictureToXyzKernel<<<grid, block, 0, st>>>(p, m_dev[0], m_dev[1], m_dev[2],
                                               planeW[0] * bps, planeW[1] * bps,
                                               m_out[0], m_out[1], m_out[2]);
    if (!Check(cudaGetLastError(), tr("lanzamiento del kernel", "kernel launch"), err)) return false;

    return true;
}

bool GpuConverter::Convert(const YuvPicture& src, int canvasW, int canvasH, XyzPlanes& out, std::string& err) {
    if (!ConvertDevice(src, canvasW, canvasH, err)) return false;
    const cudaStream_t st = (cudaStream_t)m_stream;
    const size_t outCount = (size_t)canvasW * canvasH;
    const size_t bytes = outCount * sizeof(int32_t);
    if (!Check(cudaMemcpyAsync(out.x, m_out[0], bytes, cudaMemcpyDeviceToHost, st), tr("copia X", "copy X"), err)) return false;
    if (!Check(cudaMemcpyAsync(out.y, m_out[1], bytes, cudaMemcpyDeviceToHost, st), tr("copia Y", "copy Y"), err)) return false;
    if (!Check(cudaMemcpyAsync(out.z, m_out[2], bytes, cudaMemcpyDeviceToHost, st), tr("copia Z", "copy Z"), err)) return false;
    if (!Check(cudaStreamSynchronize(st), tr("sincronización del flujo", "stream sync"), err)) return false;
    return true;
}


// ---------------------------------------------------------------------------------------------------
// Helpers for the GPU JPEG 2000 encoder / decoder
// ---------------------------------------------------------------------------------------------------
int PickCudaDevice() {
    int count = 0;
    if (cudaGetDeviceCount(&count) != cudaSuccess || count <= 0) return -1;
    int best = 0;
    size_t bestMem = 0;
    for (int i = 0; i < count; ++i) {
        cudaDeviceProp prop{};
        cudaGetDeviceProperties(&prop, i);
        if (prop.totalGlobalMem > bestMem) { bestMem = prop.totalGlobalMem; best = i; }
    }
    return best;
}

namespace {

__global__ void NarrowKernel(const int32_t* x, const int32_t* y, const int32_t* z, uint16_t* dx, uint16_t* dy, uint16_t* dz, size_t n) {
    const size_t i = (size_t)blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    dx[i] = (uint16_t)min(max(x[i], 0), 4095);
    dy[i] = (uint16_t)min(max(y[i], 0), 4095);
    dz[i] = (uint16_t)min(max(z[i], 0), 4095);
}

__device__ __forceinline__ float DisplayCurve(float v) {
    if (v <= 0.0f) return 0.0f;
    if (v >= 1.0f) return 1.0f;
    return powf(v, 1.0f / 2.2f);   // the inverse of the default source curve
}

struct RgbParams {
    float inv[9];
};

// One thread per output pixel; the source footprint is step x step pixels (box average of the converted values).
__global__ void XyzToRgbaKernel(const uint16_t* x, const uint16_t* y, const uint16_t* z, int w, int h, size_t pitchElems, int step,
                                uint8_t* rgba, RgbParams p) {
    const int ox = blockIdx.x * blockDim.x + threadIdx.x;
    const int oy = blockIdx.y * blockDim.y + threadIdx.y;
    const int ow = w / step, oh = h / step;
    if (ox >= ow || oy >= oh) return;
    float r = 0, g = 0, b = 0;
    for (int dy = 0; dy < step; ++dy) {
        for (int dx = 0; dx < step; ++dx) {
            const size_t i = (size_t)(oy * step + dy) * pitchElems + (size_t)(ox * step + dx);
            const float cx = powf(x[i] / 4095.0f, 2.6f) * 52.37f;
            const float cy = powf(y[i] / 4095.0f, 2.6f) * 52.37f;
            const float cz = powf(z[i] / 4095.0f, 2.6f) * 52.37f;
            r += DisplayCurve(p.inv[0] * cx + p.inv[1] * cy + p.inv[2] * cz);
            g += DisplayCurve(p.inv[3] * cx + p.inv[4] * cy + p.inv[5] * cz);
            b += DisplayCurve(p.inv[6] * cx + p.inv[7] * cy + p.inv[8] * cz);
        }
    }
    const float k = 255.0f / (float)(step * step);
    uint8_t* o = rgba + ((size_t)oy * ow + ox) * 4;
    o[0] = (uint8_t)(r * k + 0.5f);
    o[1] = (uint8_t)(g * k + 0.5f);
    o[2] = (uint8_t)(b * k + 0.5f);
    o[3] = 255;
}

} // namespace

void LaunchNarrowToU16(const int32_t* const src[3], uint16_t* const dst[3], size_t n, void* stream) {
    const int block = 256;
    const int grid = (int)((n + block - 1) / block);
    NarrowKernel<<<grid, block, 0, (cudaStream_t)stream>>>(src[0], src[1], src[2], dst[0], dst[1], dst[2], n);
}

void LaunchXyzToRgba(const uint16_t* x, const uint16_t* y, const uint16_t* z, int w, int h, size_t pitchBytes, int step, uint8_t* rgba,
                     const float inv[9], void* stream) {
    RgbParams p;
    for (int i = 0; i < 9; ++i) p.inv[i] = inv[i];
    dim3 block(16, 16);
    dim3 grid((w / step + block.x - 1) / block.x, (h / step + block.y - 1) / block.y);
    XyzToRgbaKernel<<<grid, block, 0, (cudaStream_t)stream>>>(x, y, z, w, h, pitchBytes / 2, step, rgba, p);
}

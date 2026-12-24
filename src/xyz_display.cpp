#include "xyz_display.h"

#include "gpu_convert.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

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

float DisplayCurve(float v) {
    if (v <= 0.0f) return 0.0f;
    if (v >= 1.0f) return 1.0f;
    return std::pow(v, 1.0f / 2.2f);   // the inverse of the default source curve
}

} // namespace

XyzDisplay::XyzDisplay() {
    float m[9];
    BuildXyzMatrix(m);
    Invert3(m, m_inv);
    for (int i = 0; i < 4096; ++i) m_lin[i] = std::pow(i / 4095.0f, 2.6f) * 52.37f;
    for (int i = 0; i < 16384; ++i) m_oetf[i] = (uint8_t)std::lround(DisplayCurve(i / 16383.0f) * 255.0f);
}

void XyzDisplay::Convert(const int32_t* X, const int32_t* Y, const int32_t* Z, size_t n, uint8_t* rgba) const {
    auto idx = [](float v) { return (size_t)(v <= 0 ? 0 : (v >= 1 ? 16383 : v * 16383.0f + 0.5f)); };
    for (size_t i = 0; i < n; ++i) {
        const float cx = m_lin[std::clamp(X[i], 0, 4095)], cy = m_lin[std::clamp(Y[i], 0, 4095)], cz = m_lin[std::clamp(Z[i], 0, 4095)];
        rgba[i * 4 + 0] = m_oetf[idx(m_inv[0] * cx + m_inv[1] * cy + m_inv[2] * cz)];
        rgba[i * 4 + 1] = m_oetf[idx(m_inv[3] * cx + m_inv[4] * cy + m_inv[5] * cz)];
        rgba[i * 4 + 2] = m_oetf[idx(m_inv[6] * cx + m_inv[7] * cy + m_inv[8] * cz)];
        rgba[i * 4 + 3] = 255;
    }
}

void XyzDisplay::ConvertParallel(const int32_t* X, const int32_t* Y, const int32_t* Z, size_t n, uint8_t* rgba, int threads) const {
    threads = std::max(1, threads);
    if (threads == 1 || n < 65536) { Convert(X, Y, Z, n, rgba); return; }
    std::vector<std::thread> t;
    const size_t chunk = (n + (size_t)threads - 1) / (size_t)threads;
    for (int k = 0; k < threads; ++k) {
        const size_t a = (size_t)k * chunk, b = std::min(n, a + chunk);
        if (a >= b) break;
        t.emplace_back([=] { Convert(X + a, Y + a, Z + a, b - a, rgba + a * 4); });
    }
    for (auto& th : t) th.join();
}

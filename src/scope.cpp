#include "scope.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

void Plot(ScopeImage& o, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    if (x < 0 || y < 0 || x >= o.w || y >= o.h) return;
    uint8_t* p = &o.rgba[((size_t)y * o.w + x) * 4];
    p[0] = r; p[1] = g; p[2] = b; p[3] = a;
}

void Clear(ScopeImage& o, int w, int h) {
    o.w = w;
    o.h = h;
    o.rgba.assign((size_t)w * h * 4, 0);
    for (size_t i = 3; i < o.rgba.size(); i += 4) o.rgba[i] = 255;
    for (size_t i = 0; i < o.rgba.size(); i += 4) { o.rgba[i] = 10; o.rgba[i + 1] = 10; o.rgba[i + 2] = 12; }
}

// Density -> brightness: a level that most pixels of a column share shines, rare ones stay dim.
inline uint8_t Shine(float count, float samples) {
    return (uint8_t)std::min(255.0f, 255.0f * (1.0f - std::exp(-count * 14.0f / std::max(1.0f, samples))));
}

void Graticule(ScopeImage& o, int x0, int x1) {   // 0, 25, 50, 75, 100 % lines
    for (int k = 0; k <= 4; ++k) {
        const int y = (o.h - 1) - k * (o.h - 1) / 4;
        for (int x = x0; x < x1; ++x) if ((x & 3) != 3) Plot(o, x, y, 70, 70, 76);
    }
}

} // namespace

void MakeScope(ScopeKind kind, const uint8_t* rgba, int w, int h, ScopeImage& out) {
    if (!rgba || w <= 0 || h <= 0) { Clear(out, 256, 256); return; }
    const int sx = std::max(1, w / 640), sy = std::max(1, h / 360);   // sampling step: a full picture is not needed
    if (kind == ScopeKind::Vectorscope) {
        Clear(out, 256, 256);
        std::vector<float> cnt(256 * 256, 0.0f);
        float total = 0;
        for (int y = 0; y < h; y += sy)
            for (int x = 0; x < w; x += sx) {
                const uint8_t* p = rgba + ((size_t)y * w + x) * 4;
                const float r = p[0], g = p[1], b = p[2];
                const float Y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                const float cb = (b - Y) / 1.8556f, cr = (r - Y) / 1.5748f;   // -127.5 .. 127.5
                const int px = std::clamp((int)std::lround(128.0f + cb * 0.98f), 0, 255), py = std::clamp((int)std::lround(127.0f - cr * 0.98f), 0, 255);
                cnt[(size_t)py * 256 + px] += 1.0f;
                total += 1.0f;
            }
        // graticule: circle at 75 % saturation and the axes
        for (int a = 0; a < 720; ++a) {
            const float t = (float)a * 3.14159265f / 360.0f;
            Plot(out, (int)(128 + 96 * std::cos(t)), (int)(128 - 96 * std::sin(t)), 70, 70, 76);
        }
        for (int i = 0; i < 256; ++i) { if (!(i & 3)) { Plot(out, i, 128, 60, 60, 66); Plot(out, 128, i, 60, 60, 66); } }
        // the six colour targets (R, Y, G, C, B, M at 75 %)
        const float tgt[6][3] = {{191, 0, 0}, {191, 191, 0}, {0, 191, 0}, {0, 191, 191}, {0, 0, 191}, {191, 0, 191}};
        for (const auto& c : tgt) {
            const float Y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            const int px = (int)std::lround(128.0f + (c[2] - Y) / 1.8556f * 0.98f), py = (int)std::lround(127.0f - (c[0] - Y) / 1.5748f * 0.98f);
            for (int d = -3; d <= 3; ++d) { Plot(out, px + d, py - 3, 120, 120, 128); Plot(out, px + d, py + 3, 120, 120, 128); Plot(out, px - 3, py + d, 120, 120, 128); Plot(out, px + 3, py + d, 120, 120, 128); }
        }
        const float samples = std::max(1.0f, total / 600.0f);
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const float c = cnt[(size_t)y * 256 + x];
                if (c <= 0) continue;
                const uint8_t v = Shine(c, samples);
                Plot(out, x, y, (uint8_t)(40 + v * 0.65f), v, (uint8_t)(60 + v * 0.7f));
            }
        return;
    }
    const int ow = 512, oh = 256;
    Clear(out, ow, oh);
    const bool parade = kind == ScopeKind::Parade;
    const int bands = parade ? 3 : 1, bw = ow / bands;
    std::vector<float> cnt((size_t)ow * oh * (parade ? 1 : 1), 0.0f);
    for (int y = 0; y < h; y += sy)
        for (int x = 0; x < w; x += sx) {
            const uint8_t* p = rgba + ((size_t)y * w + x) * 4;
            if (!parade) {
                const float Y = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
                const int col = x * ow / w, row = (oh - 1) - (int)(Y * (oh - 1) / 255.0f);
                cnt[(size_t)row * ow + col] += 1.0f;
            } else {
                for (int c = 0; c < 3; ++c) {
                    const int col = c * bw + x * bw / w, row = (oh - 1) - (int)(p[c] * (oh - 1) / 255.0f);
                    cnt[(size_t)row * ow + col] += 1.0f;
                }
            }
        }
    Graticule(out, 0, ow);
    const float samples = (float)((h + sy - 1) / sy) * (float)((w + sx - 1) / sx) / (float)(bw);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) {
            const float c = cnt[(size_t)y * ow + x];
            if (c <= 0) continue;
            const uint8_t v = Shine(c, samples * 0.5f);
            if (!parade) Plot(out, x, y, (uint8_t)(v * 0.35f), v, (uint8_t)(v * 0.45f));
            else {
                const int band = x / bw;
                Plot(out, x, y, band == 0 ? v : (uint8_t)(v * 0.15f), band == 1 ? v : (uint8_t)(v * 0.15f), band == 2 ? v : (uint8_t)(v * 0.15f));
            }
        }
    if (parade) for (int y = 0; y < oh; ++y) { Plot(out, bw, y, 90, 90, 96); Plot(out, 2 * bw, y, 90, 90, 96); }
}

bool ParseTimecode(const char* text, int fps, int64_t& frame) {
    if (!text || !*text || fps <= 0) return false;
    std::string t;
    for (const char* p = text; *p; ++p) if (*p != ' ') t += *p;
    if (t.empty()) return false;
    if (t.back() == 's' || t.back() == 'S') {   // seconds
        char* e = nullptr;
        const double v = std::strtod(t.c_str(), &e);
        if (e == t.c_str() || v < 0) return false;
        frame = (int64_t)std::llround(v * fps);
        return true;
    }
    for (char& c : t) if (c == ';' || c == '.') c = ':';
    int f[4] = {0, 0, 0, 0}, n = 0;
    size_t a = 0;
    while (a <= t.size() && n < 4) {
        const size_t b = t.find(':', a);
        const std::string part = t.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (part.empty() || part.find_first_not_of("0123456789") != std::string::npos) return false;
        f[n++] = std::atoi(part.c_str());
        if (b == std::string::npos) break;
        a = b + 1;
    }
    if (n == 1) { frame = f[0]; return true; }   // a plain number is a frame number
    // the last field is frames, then seconds, minutes, hours
    int v[4] = {0, 0, 0, 0};
    for (int k = 0; k < n; ++k) v[3 - k] = f[n - 1 - k];
    frame = (((int64_t)v[0] * 60 + v[1]) * 60 + v[2]) * fps + v[3];
    return true;
}

#include "sub_raster.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include "util.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/imgui/imstb_truetype.h"

namespace {

struct Font {
    std::wstring path;
    std::vector<uint8_t> data;
    stbtt_fontinfo info{};
    bool ok = false;
};

const Font& Load(const std::wstring& path) {
    static Font f;
    if (path == f.path) return f;
    f.path = path;
    f.ok = false;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff n = in ? (std::streamoff)in.tellg() : 0;
    if (n <= 12 || n > 64 * 1024 * 1024) return f;
    f.data.resize((size_t)n);
    in.seekg(0);
    in.read((char*)f.data.data(), n);
    const int at = stbtt_GetFontOffsetForIndex(f.data.data(), 0);
    f.ok = in && at >= 0 && stbtt_InitFont(&f.info, f.data.data(), at) != 0;
    return f;
}

float LineWidth(const stbtt_fontinfo& info, const std::wstring& text, float scale) {
    float x = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info, text[i], &adv, &lsb);
        x += adv * scale;
        if (i + 1 < text.size()) x += stbtt_GetCodepointKernAdvance(&info, text[i], text[i + 1]) * scale;
    }
    return x;
}

// Coverage of one line in a mask of its own, with `pad` pixels of margin around it.
void LineMask(const stbtt_fontinfo& info, const std::wstring& text, float scale, int baseline, int pad, int mw, int mh, std::vector<uint8_t>& mask) {
    mask.assign((size_t)mw * mh, 0);
    float x = (float)pad;
    for (size_t i = 0; i < text.size(); ++i) {
        int gw = 0, gh = 0, ox = 0, oy = 0;
        unsigned char* g = stbtt_GetCodepointBitmap(&info, scale, scale, text[i], &gw, &gh, &ox, &oy);
        for (int y = 0; g && y < gh; ++y) {
            const int ty = pad + baseline + oy + y;
            if (ty < 0 || ty >= mh) continue;
            for (int gx = 0; gx < gw; ++gx) {
                const int tx = (int)(x + 0.5f) + ox + gx;
                if (tx < 0 || tx >= mw) continue;
                uint8_t& m = mask[(size_t)ty * mw + tx];
                m = std::max(m, g[y * gw + gx]);
            }
        }
        if (g) stbtt_FreeBitmap(g, nullptr);
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info, text[i], &adv, &lsb);
        x += adv * scale;
        if (i + 1 < text.size()) x += stbtt_GetCodepointKernAdvance(&info, text[i], text[i + 1]) * scale;
    }
}

void Paint(std::vector<uint8_t>& rgba, int w, int h, const std::vector<uint8_t>& mask, int mw, int mh, int x0, int y0, uint32_t rgb, float alpha) {
    const float r = (float)((rgb >> 16) & 255), g = (float)((rgb >> 8) & 255), b = (float)(rgb & 255);
    for (int y = std::max(0, -y0); y < mh && y0 + y < h; ++y)
        for (int x = std::max(0, -x0); x < mw && x0 + x < w; ++x) {
            const float a = mask[(size_t)y * mw + x] / 255.0f * alpha;
            if (a <= 0) continue;
            uint8_t* p = &rgba[(size_t)((y0 + y) * w + x0 + x) * 4];
            const float under = p[3] / 255.0f, out = a + under * (1 - a);
            p[0] = (uint8_t)((r * a + p[0] * under * (1 - a)) / out);
            p[1] = (uint8_t)((g * a + p[1] * under * (1 - a)) / out);
            p[2] = (uint8_t)((b * a + p[2] * under * (1 - a)) / out);
            p[3] = (uint8_t)(out * 255.0f + 0.5f);
        }
}

}

bool RasterSubtitles(const std::wstring& fontPath, const std::vector<SubCue>& cues, int64_t pos, int w, int h, bool fit, std::vector<uint8_t>& rgba) {
    const Font& font = Load(fontPath);
    if (!font.ok || w <= 0 || h <= 0) return false;
    rgba.assign((size_t)w * h * 4, 0);
    std::vector<uint8_t> mask;
    for (const SubCue& c : cues) {
        if (pos < c.in || pos >= c.out) continue;
        float alpha = 1.0f;
        if (c.fadeIn > 0) alpha = std::min(alpha, (float)(pos - c.in) / (float)c.fadeIn);
        if (c.fadeOut > 0) alpha = std::min(alpha, (float)(c.out - pos) / (float)c.fadeOut);
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        for (const SubLine& l : c.lines) {
            const std::wstring text = Utf8ToWide(l.text);
            if (text.empty()) continue;
            float px = std::max(10.0f, h * (float)l.size / 792.0f);
            float scale = stbtt_ScaleForMappingEmToPixels(&font.info, px);
            float tw = LineWidth(font.info, text, scale);
            if (fit && tw > w * 0.94f) {
                const float k = w * 0.94f / tw;
                px *= k; scale *= k; tw *= k;
            }
            int ascent = 0, descent = 0, gap = 0;
            stbtt_GetFontVMetrics(&font.info, &ascent, &descent, &gap);
            const int baseline = (int)(ascent * scale + 0.5f), th = (int)((ascent - descent) * scale + 0.5f);
            const int o = std::max(1, (int)(px * 0.04f + 0.5f)), pad = o * 2 + (int)(px * 0.25f);
            const int mw = (int)tw + pad * 2 + 1, mh = th + pad * 2 + 1;
            LineMask(font.info, text, scale, baseline, pad, mw, mh, mask);
            const float hx = w * (float)l.hpos / 100.0f, vy = h * (float)l.vpos / 100.0f;
            const float x = l.halign == 0 ? hx : (l.halign == 2 ? w - hx - tw : (w - tw) * 0.5f + hx);
            const float y = l.valign == 1 ? vy : (l.valign == 2 ? (h - th) * 0.5f + vy : h - vy - th);
            const int ix = (int)std::floor(x) - pad, iy = (int)std::floor(y) - pad;
            if (l.effect == 2) Paint(rgba, w, h, mask, mw, mh, ix + o + o / 2, iy + o + o / 2, l.effectRgb, alpha);
            if (l.effect == 1)
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy)
                        if (dx || dy) Paint(rgba, w, h, mask, mw, mh, ix + dx * o, iy + dy * o, l.effectRgb, alpha);
            Paint(rgba, w, h, mask, mw, mh, ix, iy, l.rgb, alpha);
        }
    }
    return true;
}

#include "live_preview.h"
#include "i18n.h"

#include "conversion_job.h"
#include "media_source.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {

// 12-bit DCI XYZ code values back to display RGB (Rec.709), through two lookup tables.
struct XyzToRgb {
    float lin[4096];
    uint8_t oetf[16384];
    float mi[9];
    XyzToRgb() {
        for (int i = 0; i < 4096; ++i) {
            lin[i] = std::pow(i / 4095.0f, 2.6f) * 52.37f;
        }
        for (int i = 0; i < 16384; ++i) oetf[i] = (uint8_t)std::lround(std::pow(i / 16383.0f, 1.0f / 2.2f) * 255.0f);
        float m[9];
        BuildXyzMatrix(m);
        const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
        const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
        const double id = 1.0 / (a * A + b * B + c * C);
        mi[0] = (float)(A * id);
        mi[1] = (float)(-(b * i - c * h) * id);
        mi[2] = (float)((b * f - c * e) * id);
        mi[3] = (float)(B * id);
        mi[4] = (float)((a * i - c * g) * id);
        mi[5] = (float)(-(a * f - c * d) * id);
        mi[6] = (float)(C * id);
        mi[7] = (float)(-(a * h - b * g) * id);
        mi[8] = (float)((a * e - b * d) * id);
    }
    uint8_t Enc(float v) const { return oetf[v <= 0.0f ? 0 : (v >= 1.0f ? 16383 : (int)(v * 16383.0f + 0.5f))]; }
};

YuvPicture Cropped(const DecodedPicture& pic, const LiveSettings& s) {
    YuvPicture yp;
    yp.width = pic.width;
    yp.height = pic.height;
    yp.chromaWidth = pic.chromaWidth;
    yp.chromaHeight = pic.chromaHeight;
    yp.chromaShiftX = pic.chromaShiftX;
    yp.chromaShiftY = pic.chromaShiftY;
    yp.bitDepth = pic.bitDepth;
    yp.fullRange = s.rangeMode == 1 ? false : (s.rangeMode == 2 ? true : pic.fullRange);
    yp.bt709 = s.colourMode == 1 ? true : (s.colourMode == 2 ? false : pic.bt709);
    for (int p = 0; p < 3; ++p) {
        yp.plane[p] = pic.data.data() + pic.offset[p];
        yp.stride[p] = pic.stride[p];
    }
    if (s.crop[0] || s.crop[1] || s.crop[2] || s.crop[3]) {
        const int bps = pic.bitDepth > 8 ? 2 : 1;
        const int sx = pic.chromaShiftX, sy = pic.chromaShiftY;
        const int mx = (1 << sx) - 1, my = (1 << sy) - 1;
        const int l = std::max(0, s.crop[0]) & ~mx, r = std::max(0, s.crop[1]) & ~mx;
        const int t = std::max(0, s.crop[2]) & ~my, b = std::max(0, s.crop[3]) & ~my;
        const int w = pic.width - l - r, h = pic.height - t - b;
        if (w >= 16 && h >= 16) {
            yp.width = w;
            yp.height = h;
            yp.chromaWidth = (w + mx) >> sx;
            yp.chromaHeight = (h + my) >> sy;
            yp.plane[0] += (size_t)t * yp.stride[0] + (size_t)l * bps;
            for (int p = 1; p < 3; ++p) yp.plane[p] += (size_t)(t >> sy) * yp.stride[p] + (size_t)(l >> sx) * bps;
        }
    }
    return yp;
}

} // namespace

void LivePreview::Request(const LiveSettings& s, double seconds, int reduce) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_req = s;
    m_reqT = seconds;
    m_reqReduce = reduce;
    m_pending = true;
    if (!m_thread.joinable()) {
        m_quit = false;
        m_thread = std::thread(&LivePreview::Run, this);
    }
    m_cv.notify_one();
}

bool LivePreview::Take(PreviewImage& out, double& seconds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_fresh) return false;
    out = std::move(m_image);
    seconds = m_imageT;
    m_fresh = false;
    return true;
}

void LivePreview::Stop() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_cv.notify_one();
    }
    if (m_thread.joinable()) m_thread.join();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending = m_fresh = false;
    m_duration = m_fps = 0.0;
    m_error.clear();
}

double LivePreview::Duration() { std::lock_guard<std::mutex> lock(m_mutex); return m_duration; }
double LivePreview::FrameRate() { std::lock_guard<std::mutex> lock(m_mutex); return m_fps; }
std::string LivePreview::Error() { std::lock_guard<std::mutex> lock(m_mutex); return m_error; }

void LivePreview::Run() {
    const XyzToRgb back;
    GpuConverter gpu;
    bool gpuReady = false, optsSet = false;
    uint64_t optsSerial = 0;
    std::unique_ptr<MediaSource> src;
    std::string key;
    double lastT = 0.0;
    std::vector<int32_t> X, Y, Z;

    while (true) {
        LiveSettings s;
        double t = 0.0;
        int reduce = 1;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [&] { return m_quit || m_pending; });
            if (m_quit) return;
            s = m_req;
            t = m_reqT;
            reduce = m_reqReduce;
            m_pending = false;
        }
        std::string err;
        auto fail = [&](const std::string& why) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_error = why;
        };
        const std::string newKey = s.input + "\n" + s.filter;
        auto reopen = [&]() -> bool {
            src = std::make_unique<MediaSource>();
            src->SetVideoFilter(s.filter);
            lastT = 0.0;
            if (!src->Open(s.input, err)) { src.reset(); return false; }
            if (!src->HasVideo()) { err = tr("no hay pista de vídeo", "no video stream"); src.reset(); return false; }
            src->DropSound();
            std::lock_guard<std::mutex> lock(m_mutex);
            m_duration = src->DurationSeconds();
            m_fps = src->FrameRate();
            return true;
        };
        if (!src || newKey != key) {
            key = newKey;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_duration = m_fps = 0.0;
            }
            if (!reopen()) { key.clear(); fail(err); continue; }
        }
        // Going back, or far ahead: jump to the key frame instead of decoding everything in between.
        if (t < lastT - 0.001 || t > lastT + 1.5) {
            if (!src->SeekTo(t) && !reopen()) { key.clear(); fail(err); continue; }
        }
        std::shared_ptr<const DecodedPicture> pic;
        if (!src->PictureAt(t, pic)) { key.clear(); fail(tr("no hay imagen en esta posición", "no picture at this position")); continue; }
        lastT = t;
        if (!src->FilterError().empty()) { fail(src->FilterError()); continue; }

        if (!gpuReady) {
            if (!gpu.Init(err)) { fail(err); continue; }
            gpuReady = true;
        }
        if (!optsSet || optsSerial != s.picSerial) {
            if (!gpu.SetOptions(s.pic, err)) { fail(err); continue; }
            optsSet = true;
            optsSerial = s.picSerial;
        }
        gpu.SetFade(s.fade);

        int cw = 0, ch = 0;
        ContainerCanvas(s.is4k, s.container, cw, ch);
        const int shift = std::max(reduce, s.is4k ? 1 : 0);
        cw = (cw >> shift) & ~1;
        ch = (ch >> shift) & ~1;
        const size_t n = (size_t)cw * ch;
        X.resize(n);
        Y.resize(n);
        Z.resize(n);
        XyzPlanes planes{X.data(), Y.data(), Z.data()};
        std::shared_ptr<DecodedPicture> drawn;   // a copy: the source keeps its own picture
        if (s.bitmaps)
            for (const BitmapCue& cue : *s.bitmaps) {
                if (t < cue.start + s.bitmapShift || t >= cue.end + s.bitmapShift) continue;
                if (!drawn) drawn = std::make_shared<DecodedPicture>(*pic);
                DrawBitmapCue(*drawn, cue, s.colourMode == 1 ? true : (s.colourMode == 2 ? false : pic->bt709),
                              s.rangeMode == 1 ? false : (s.rangeMode == 2 ? true : pic->fullRange));
            }
        const YuvPicture yp = Cropped(drawn ? *drawn : *pic, s);
        if (!gpu.Convert(yp, cw, ch, planes, err)) { fail(err); continue; }

        PreviewImage img;
        img.w = cw;
        img.h = ch;
        img.rgba.resize(n * 4);
        const float* m = back.mi;
        for (size_t i = 0; i < n; ++i) {
            const float x = back.lin[X[i] & 4095], y = back.lin[Y[i] & 4095], z = back.lin[Z[i] & 4095];
            uint8_t* d = &img.rgba[i * 4];
            d[0] = back.Enc(m[0] * x + m[1] * y + m[2] * z);
            d[1] = back.Enc(m[3] * x + m[4] * y + m[5] * z);
            d[2] = back.Enc(m[6] * x + m[7] * y + m[8] * z);
            d[3] = 255;
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_image = std::move(img);
        m_imageT = t;
        m_fresh = true;
        m_error.clear();
    }
}

#include "i18n.h"
#include "preview.h"

#include "conversion_job.h"
#include "gpu_convert.h"
#include "media_source.h"

#include <cmath>
#include <memory>

namespace {

// Inverse of a row-major 3x3 matrix (no singularity check needed: it is a fixed colour transform).
void Invert3(const float m[9], float inv[9]) {
    const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    const double det = a * A + b * B + c * C;
    const double id = 1.0 / det;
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

bool RenderPreview(const std::string& input, double seconds, bool is4k, int container,
                   PreviewImage& out, double& durationSeconds, std::string& err, const PictureOptions* opts, const std::string& filter) {
    MediaSource src;
    src.SetVideoFilter(filter);
    if (!src.Open(input, err)) return false;
    durationSeconds = src.DurationSeconds();
    if (!src.HasVideo()) { err = tr("no hay pista de vídeo", "no video stream"); return false; }
    src.DropSound();
    std::shared_ptr<const DecodedPicture> pic;
    if (!src.PictureAt(seconds, pic)) { err = tr("no hay imagen en esta posición", "no picture at this position"); return false; }

    int cw = 0, ch = 0;
    ContainerCanvas(is4k, container, cw, ch);

    static GpuConverter gpu;
    static bool gpuReady = false;
    if (!gpuReady) {
        if (!gpu.Init(err)) return false;
        gpuReady = true;
    }

    {
        PictureOptions none;
        if (!gpu.SetOptions(opts ? *opts : none, err)) return false;
    }
    YuvPicture yp;
    yp.width = pic->width;
    yp.height = pic->height;
    yp.chromaWidth = pic->chromaWidth;
    yp.chromaHeight = pic->chromaHeight;
    yp.chromaShiftX = pic->chromaShiftX;
    yp.chromaShiftY = pic->chromaShiftY;
    yp.bitDepth = pic->bitDepth;
    yp.fullRange = pic->fullRange;
    yp.bt709 = pic->bt709;
    for (int p = 0; p < 3; ++p) {
        yp.plane[p] = pic->data.data() + pic->offset[p];
        yp.stride[p] = pic->stride[p];
    }

    const size_t n = (size_t)cw * ch;
    std::vector<int32_t> X(n), Y(n), Z(n);
    XyzPlanes planes{X.data(), Y.data(), Z.data()};
    if (!gpu.Convert(yp, cw, ch, planes, err)) return false;

    float m[9], mi[9];
    BuildXyzMatrix(m);
    Invert3(m, mi);

    out.w = cw;
    out.h = ch;
    out.rgba.resize(n * 4);
    for (size_t i = 0; i < n; ++i) {
        // Decode the 12-bit DCI code values back to CIE XYZ (cd/m2), then to linear display RGB.
        const float cx = std::pow(X[i] / 4095.0f, 2.6f) * 52.37f;
        const float cy = std::pow(Y[i] / 4095.0f, 2.6f) * 52.37f;
        const float cz = std::pow(Z[i] / 4095.0f, 2.6f) * 52.37f;
        const float r = mi[0] * cx + mi[1] * cy + mi[2] * cz;
        const float g = mi[3] * cx + mi[4] * cy + mi[5] * cz;
        const float b = mi[6] * cx + mi[7] * cy + mi[8] * cz;
        out.rgba[i * 4 + 0] = (uint8_t)std::lround(DisplayCurve(r < 0 ? 0 : (r > 1 ? 1 : r)) * 255.0f);
        out.rgba[i * 4 + 1] = (uint8_t)std::lround(DisplayCurve(g < 0 ? 0 : (g > 1 ? 1 : g)) * 255.0f);
        out.rgba[i * 4 + 2] = (uint8_t)std::lround(DisplayCurve(b < 0 ? 0 : (b > 1 ? 1 : b)) * 255.0f);
        out.rgba[i * 4 + 3] = 255;
    }
    return true;
}

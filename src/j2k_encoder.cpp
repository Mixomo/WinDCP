#include "i18n.h"
#include "j2k_encoder.h"
#include "j2k_compat.h"

#include <openjpeg.h>

extern "C" double windcp_vw_ppd;   // our addition to OpenJPEG's t1.c

#include <algorithm>
#include <cstring>
#include <thread>

namespace {

struct MemStream {
    std::vector<uint8_t>* buf;
    size_t pos;
};

OPJ_SIZE_T MemWrite(void* p, OPJ_SIZE_T n, void* user) {
    auto* m = static_cast<MemStream*>(user);
    const size_t end = m->pos + n;
    if (end > m->buf->size()) m->buf->resize(end);
    std::memcpy(m->buf->data() + m->pos, p, n);
    m->pos = end;
    return n;
}

OPJ_OFF_T MemSkip(OPJ_OFF_T n, void* user) {
    auto* m = static_cast<MemStream*>(user);
    const size_t end = m->pos + (size_t)n;
    if (end > m->buf->size()) m->buf->resize(end);
    m->pos = end;
    return n;
}

OPJ_BOOL MemSeek(OPJ_OFF_T n, void* user) {
    auto* m = static_cast<MemStream*>(user);
    m->pos = (size_t)n;
    if (m->pos > m->buf->size()) m->buf->resize(m->pos);
    return OPJ_TRUE;
}

void OpjError(const char* msg, void* user) { if (user) *static_cast<std::string*>(user) += msg; }
void OpjQuiet(const char*, void*) {}

} // namespace

bool J2kEncoder::Open(int width, int height, bool is4k, int frameRate, std::string& err, double maxMbps) {
    if (width <= 0 || height <= 0) { err = tr("tamaño de lienzo no válido", "invalid canvas size"); return false; }
    m_w = width;
    m_h = height;
    m_is4k = is4k;
    m_frameRate = frameRate;
    m_maxMbps = std::clamp(maxMbps, 20.0, 250.0);
    const size_t n = (size_t)width * height;
    for (auto& p : m_planes) p.assign(n, 0);
    return true;
}

void J2kEncoder::Close() {
    for (auto& p : m_planes) { p.clear(); p.shrink_to_fit(); }
    m_w = m_h = 0;
}

bool J2kEncoder::Encode(std::vector<uint8_t>& out, std::string& err) {
    // FF FF where old media blocks choke on it (ISDCF Note 1): ask for a few hundred bytes less and encode again
    for (int k = 0;; ++k) {
        if (!EncodeOnce(out, err, k)) return false;
        if (k >= 6 || !HitsLegacyFFFF(out.data(), out.size())) return true;
    }
}

bool J2kEncoder::EncodeOnce(std::vector<uint8_t>& out, std::string& err, int shrink) {
    if (m_w == 0) { err = tr("codificador sin abrir", "encoder not open"); return false; }
    out.clear();

    opj_image_cmptparm_t cmpt[3];
    std::memset(cmpt, 0, sizeof(cmpt));
    for (auto& c : cmpt) { c.dx = 1; c.dy = 1; c.w = m_w; c.h = m_h; c.prec = 12; c.sgnd = 0; }
    opj_image_t* image = opj_image_create(3, cmpt, OPJ_CLRSPC_SRGB);
    if (!image) { err = tr("falló opj_image_create", "opj_image_create failed"); return false; }
    image->x0 = 0; image->y0 = 0; image->x1 = m_w; image->y1 = m_h;
    for (int c = 0; c < 3; ++c)
        std::memcpy(image->comps[c].data, m_planes[c].data(), m_planes[c].size() * sizeof(int32_t));

    opj_cparameters_t params;
    opj_set_default_encoder_parameters(&params);
    // DCI cinema profile (Rsiz 3 for 2K, 4 for 4K). The codestream is limited to 250 Mbit/s, i.e. 250e6/8/fps bytes per
    // frame, minus a small margin because OpenJPEG's rate control does not count the last marker segments;
    // each colour component may use at most 80 % of that (1041666 of 1302083 bytes at 24 fps).
    params.rsiz = m_is4k ? OPJ_PROFILE_CINEMA_4K : OPJ_PROFILE_CINEMA_2K;
    params.numresolution = m_is4k ? 7 : 6;
    const int maxFrame = (int)(m_maxMbps * 1e6 / 8.0 / (double)std::max(1, m_frameRate)) - 64;
    params.max_cs_size = maxFrame - shrink * (maxFrame / 500);
    params.max_comp_size = (int)(maxFrame * 0.8);
    // one degree seen from two picture heights covers 2 * tan(0.5 deg) * 2 = 0.0349 of the 2160 (4K) or 1080 rows
    windcp_vw_ppd = m_visual ? (m_is4k ? 75.4 : 37.7) : 0.0;
    params.cp_disto_alloc = 1;
    params.tcp_numlayers = 1;
    params.tcp_mct = 1;                    // cinema streams carry the multi-component transform flag
    params.irreversible = 1;               // 9-7 irreversible wavelet, as the DCI profile expects
    params.prog_order = OPJ_CPRL;
    params.cblockw_init = 32;
    params.cblockh_init = 32;
    params.tile_size_on = OPJ_FALSE;

    opj_codec_t* codec = opj_create_compress(OPJ_CODEC_J2K);
    std::string errText;
    opj_set_error_handler(codec, OpjError, &errText);
    opj_set_warning_handler(codec, OpjQuiet, nullptr);
    opj_set_info_handler(codec, OpjQuiet, nullptr);
    bool ok = codec && opj_setup_encoder(codec, &params, image);
    if (ok) {
        const int threads = std::max(1u, std::thread::hardware_concurrency());
        opj_codec_set_threads(codec, threads);
    }

    opj_stream_t* stream = ok ? opj_stream_create(1 << 20, OPJ_FALSE) : nullptr;
    MemStream ms{&out, 0};
    if (stream) {
        opj_stream_set_write_function(stream, MemWrite);
        opj_stream_set_skip_function(stream, MemSkip);
        opj_stream_set_seek_function(stream, MemSeek);
        opj_stream_set_user_data(stream, &ms, nullptr);
        opj_stream_set_user_data_length(stream, 0);
        ok = opj_start_compress(codec, image, stream) && opj_encode(codec, stream) && opj_end_compress(codec, stream);
    } else {
        ok = false;
    }

    if (stream) opj_stream_destroy(stream);
    if (codec) opj_destroy_codec(codec);
    opj_image_destroy(image);

    if (!ok) {
        err = errText.empty() ? std::string(tr("falló la codificación JPEG 2000", "JPEG 2000 encoding failed")) : errText;
        out.clear();
        return false;
    }
    return true;
}

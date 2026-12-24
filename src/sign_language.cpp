#include "i18n.h"
#include "sign_language.h"
#include "media_source.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int kW = 480, kH = 640, kFps = 24, kFramesPerBlock = 48;

AVPixelFormat FormatOf(const DecodedPicture& p) {
    const bool deep = p.bitDepth > 8, twelve = p.bitDepth > 10;
    if (p.chromaShiftX == 1 && p.chromaShiftY == 1) return deep ? (twelve ? AV_PIX_FMT_YUV420P12LE : AV_PIX_FMT_YUV420P10LE) : AV_PIX_FMT_YUV420P;
    if (p.chromaShiftX == 1) return deep ? (twelve ? AV_PIX_FMT_YUV422P12LE : AV_PIX_FMT_YUV422P10LE) : AV_PIX_FMT_YUV422P;
    return deep ? (twelve ? AV_PIX_FMT_YUV444P12LE : AV_PIX_FMT_YUV444P10LE) : AV_PIX_FMT_YUV444P;
}

void Put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
}

struct SignLanguageEncoder::Impl {
    MediaSource src;
    SwsContext* sws = nullptr;
    std::vector<uint8_t> block = std::vector<uint8_t>(kSignBlockBytes, 0);
    int64_t index = -1;   // block held
};

SignLanguageEncoder::SignLanguageEncoder() : m_impl(new Impl) {}
SignLanguageEncoder::~SignLanguageEncoder() { sws_freeContext(m_impl->sws); }

bool SignLanguageEncoder::Open(const std::string& path, std::string& err) {
    if (!avcodec_find_encoder_by_name("libvpx-vp9")) { err = tr("esta compilación de FFmpeg no tiene codificador VP9 (libvpx)", "this FFmpeg build has no VP9 encoder (libvpx)"); return false; }
    if (!m_impl->src.Open(path, err)) return false;
    if (!m_impl->src.HasVideo() || m_impl->src.IsBlank()) { err = tr("el archivo de lengua de signos no tiene imagen", "the sign language file has no picture"); return false; }
    m_impl->src.DropSound();
    return true;
}

double SignLanguageEncoder::VideoSeconds() const { return m_impl->src.DurationSeconds(); }

bool SignLanguageEncoder::Read(int64_t first, size_t count, std::vector<int32_t>& out, std::string& err) {
    constexpr int64_t perBlock = (int64_t)kSignBlockBytes / 3;
    out.assign(count, 0);
    for (size_t i = 0; i < count; ++i) {
        const int64_t n = first + (int64_t)i;
        const int64_t b = n / perBlock;
        if ((double)(b * 2) >= VideoSeconds()) break;   // past the end of the video: silence
        if (b != m_impl->index && !EncodeBlock(b, err)) return false;
        const uint8_t* p = m_impl->block.data() + (size_t)(n % perBlock) * 3;
        out[i] = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
    }
    return true;
}

bool SignLanguageEncoder::EncodeBlock(int64_t index, std::string& err) {
    Impl& im = *m_impl;
    // the 48 pictures of the block, fitted inside 480x640
    std::vector<AVFrame*> frames;
    auto freeFrames = [&] { for (AVFrame* f : frames) av_frame_free(&f); frames.clear(); };
    std::shared_ptr<const DecodedPicture> pic;
    for (int k = 0; k < kFramesPerBlock; ++k) {
        const double t = (double)(index * kFramesPerBlock + k) / kFps;
        if (!im.src.PictureAt(t, pic)) { err = tr("no se puede decodificar el vídeo en lengua de signos", "cannot decode the sign language video"); freeFrames(); return false; }
        AVFrame* f = av_frame_alloc();
        f->format = AV_PIX_FMT_YUV420P;
        f->width = kW;
        f->height = kH;
        if (av_frame_get_buffer(f, 0) < 0) { err = tr("sin memoria", "out of memory"); av_frame_free(&f); freeFrames(); return false; }
        frames.push_back(f);
        std::memset(f->data[0], 16, (size_t)f->linesize[0] * kH);
        std::memset(f->data[1], 128, (size_t)f->linesize[1] * kH / 2);
        std::memset(f->data[2], 128, (size_t)f->linesize[2] * kH / 2);
        const double scale = std::min((double)kW / pic->width, (double)kH / pic->height);
        const int w = std::clamp(((int)std::lround(pic->width * scale)) & ~1, 2, kW), h = std::clamp(((int)std::lround(pic->height * scale)) & ~1, 2, kH);
        const int x = ((kW - w) / 2) & ~1, y = ((kH - h) / 2) & ~1;
        im.sws = sws_getCachedContext(im.sws, pic->width, pic->height, FormatOf(*pic), w, h, AV_PIX_FMT_YUV420P, SWS_BICUBIC, nullptr, nullptr, nullptr);
        if (!im.sws) { err = tr("no se puede escalar el vídeo en lengua de signos", "cannot scale the sign language video"); freeFrames(); return false; }
        const uint8_t* in[3] = {pic->data.data() + pic->offset[0], pic->data.data() + pic->offset[1], pic->data.data() + pic->offset[2]};
        const int inStride[3] = {pic->stride[0], pic->stride[1], pic->stride[2]};
        uint8_t* outp[3] = {f->data[0] + (size_t)y * f->linesize[0] + x, f->data[1] + (size_t)(y / 2) * f->linesize[1] + x / 2,
                            f->data[2] + (size_t)(y / 2) * f->linesize[2] + x / 2};
        sws_scale(im.sws, in, inStride, 0, pic->height, outp, f->linesize);
        f->pts = index * kFramesPerBlock + k;
    }

    // encode, lower the rate until the chunk fits the block and stays under 1 Mb/s
    for (int bitrate : {576000, 480000, 380000, 300000, 220000, 150000, 90000}) {
        const AVCodec* codec = avcodec_find_encoder_by_name("libvpx-vp9");
        AVCodecContext* enc = avcodec_alloc_context3(codec);
        enc->width = kW;
        enc->height = kH;
        enc->pix_fmt = AV_PIX_FMT_YUV420P;
        enc->time_base = {1, kFps};
        enc->framerate = {kFps, 1};
        enc->gop_size = enc->keyint_min = kFramesPerBlock;
        enc->bit_rate = enc->rc_max_rate = enc->rc_min_rate = bitrate;
        enc->rc_buffer_size = bitrate;
        enc->thread_count = 4;
        AVDictionary* o = nullptr;
        av_dict_set(&o, "deadline", "good", 0);
        av_dict_set(&o, "cpu-used", "4", 0);
        av_dict_set(&o, "row-mt", "1", 0);
        av_dict_set(&o, "lag-in-frames", "0", 0);
        av_dict_set(&o, "error-resilient", "1", 0);
        av_dict_set(&o, "tile-columns", "1", 0);

        AVFormatContext* mux = nullptr;
        AVPacket* pkt = av_packet_alloc();
        uint8_t* buf = nullptr;
        int header = 0, total = 0;
        bool ok = avcodec_open2(enc, codec, &o) >= 0 && avformat_alloc_output_context2(&mux, nullptr, "webm", nullptr) >= 0 && avio_open_dyn_buf(&mux->pb) >= 0;
        av_dict_free(&o);
        AVStream* st = ok ? avformat_new_stream(mux, nullptr) : nullptr;
        ok = st && avcodec_parameters_from_context(st->codecpar, enc) >= 0;
        if (ok) {
            st->time_base = enc->time_base;
            mux->flags |= AVFMT_FLAG_BITEXACT;
            AVDictionary* mo = nullptr;
            av_dict_set(&mo, "live", "1", 0);                  // unknown sizes, no cues: header + clusters
            av_dict_set(&mo, "cluster_time_limit", "10000", 0);   // one cluster for the whole block
            av_dict_set(&mo, "cluster_size_limit", "10000000", 0);
            ok = avformat_write_header(mux, &mo) >= 0;
            av_dict_free(&mo);
            if (ok) { avio_flush(mux->pb); header = (int)avio_tell(mux->pb); }
        }
        auto drain = [&] {
            while (ok && avcodec_receive_packet(enc, pkt) == 0) {
                pkt->stream_index = 0;
                av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
                ok = av_write_frame(mux, pkt) >= 0;
                av_packet_unref(pkt);
            }
        };
        for (AVFrame* f : frames) {
            if (!ok) break;
            f->pict_type = f == frames.front() ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
            ok = avcodec_send_frame(enc, f) >= 0;
            drain();
        }
        if (ok) { avcodec_send_frame(enc, nullptr); drain(); }
        if (ok) ok = av_write_trailer(mux) >= 0;
        if (mux && mux->pb) total = avio_close_dyn_buf(mux->pb, &buf);
        if (mux) avformat_free_context(mux);
        avcodec_free_context(&enc);
        av_packet_free(&pkt);
        if (!ok || !buf || total <= header || header <= 0) { av_free(buf); freeFrames(); err = tr("falló la codificación VP9", "VP9 encoding failed"); return false; }

        const uint32_t le = (uint32_t)header, lv = (uint32_t)(total - header);
        const bool fits = 20 + (size_t)total <= kSignBlockBytes && lv <= 250000;   // 1 Mb/s over 2 s
        const bool sane = total > header + 4 && std::memcmp(buf, "\x1A\x45\xDF\xA3", 4) == 0 && std::memcmp(buf + header, "\x1F\x43\xB6\x75", 4) == 0;
        if (fits && sane) {
            std::fill(im.block.begin(), im.block.end(), (uint8_t)0);
            uint8_t* p = im.block.data();
            Put32(p, 0xFFFFFFFFu);
            Put32(p + 4, lv);
            Put32(p + 8, (uint32_t)kSignBlockBytes);
            Put32(p + 12, le);
            Put32(p + 16, 0xFFFFFFFFu);
            std::memcpy(p + 20, buf, (size_t)total);
            av_free(buf);
            im.index = index;
            freeFrames();
            return true;
        }
        av_free(buf);
        if (!sane) { freeFrames(); err = tr("el flujo VP9 no tiene la estructura esperada", "the VP9 stream does not have the expected layout"); return false; }
    }
    freeFrames();
    err = tr("el vídeo en lengua de signos no cabe en 1 Mb/s", "the sign language video does not fit in 1 Mb/s");
    return false;
}

#include "media_source.h"
#include "subtitles.h"
#include "dcp_tools.h"
#include "i18n.h"
#include "util.h"
#include "dcp_tools.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <cstdlib>
#include <atomic>
#include <cmath>
#include <cstring>

namespace {

struct PixelInfo { int sx, sy, bits; bool full; };

// Planar formats the GPU stage reads directly; anything else is converted to YUV 4:2:0 8-bit first.
bool LookupPixelFormat(AVPixelFormat f, PixelInfo& info) {
    switch (f) {
    case AV_PIX_FMT_YUV420P:    info = {1, 1, 8, false}; return true;
    case AV_PIX_FMT_YUVJ420P:   info = {1, 1, 8, true};  return true;
    case AV_PIX_FMT_YUV422P:    info = {1, 0, 8, false}; return true;
    case AV_PIX_FMT_YUVJ422P:   info = {1, 0, 8, true};  return true;
    case AV_PIX_FMT_YUV444P:    info = {0, 0, 8, false}; return true;
    case AV_PIX_FMT_YUVJ444P:   info = {0, 0, 8, true};  return true;
    case AV_PIX_FMT_YUV420P10LE: info = {1, 1, 10, false}; return true;
    case AV_PIX_FMT_YUV422P10LE: info = {1, 0, 10, false}; return true;
    case AV_PIX_FMT_YUV444P10LE: info = {0, 0, 10, false}; return true;
    default: return false;
    }
}

std::string FfErr(int code) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(code, buf, sizeof(buf));
    return buf;
}

std::atomic<bool> g_hwDecode{true};

// Where the file's time line starts: its first picture. Sound and embedded subtitles are placed against this.
double TimeOrigin(const AVFormatContext* fmt) {
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO || (st->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
        if (st->start_time != AV_NOPTS_VALUE) return st->start_time * av_q2d(st->time_base);
        break;
    }
    return fmt->start_time != AV_NOPTS_VALUE ? (double)fmt->start_time / AV_TIME_BASE : 0.0;
}

// Length of the programme. Matroska counts its duration from time zero, not from where the content starts.
double LengthSeconds(const AVFormatContext* fmt) {
    if (fmt->duration <= 0) return 0.0;
    const double d = (double)fmt->duration / AV_TIME_BASE, from = TimeOrigin(fmt);
    // compressed sound ends a few milliseconds after the last picture (encoder padding): that is not one more picture
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO || (st->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
        const double v = st->duration > 0 ? st->duration * av_q2d(st->time_base) : 0.0;
        if (v > 1.0 && d > v && d - v < 0.1) return v;
        break;
    }
    return std::strstr(fmt->iformat->name, "matroska") && from > 0 && d > from ? d - from : d;
}

// How the stored pictures differ from what a player shows: fields, non-square pixels and the rotation a phone records.
struct Geometry { int width = 0, height = 0; std::string filters; bool interlaced = false; };
Geometry ReadGeometry(const AVStream* st) {
    const AVCodecParameters* par = st->codecpar;
    Geometry g;
    g.width = par->width;
    g.height = par->height;
    auto add = [&](const std::string& f) { g.filters += (g.filters.empty() ? "" : ",") + f; };
    g.interlaced = par->field_order == AV_FIELD_TT || par->field_order == AV_FIELD_BB || par->field_order == AV_FIELD_TB || par->field_order == AV_FIELD_BT;
    if (g.interlaced) add("bwdif=mode=send_frame:parity=auto:deint=all");
    const AVRational sar = st->sample_aspect_ratio.num > 0 ? st->sample_aspect_ratio : par->sample_aspect_ratio;
    if (sar.num > 0 && sar.den > 0 && std::fabs(av_q2d(sar) - 1.0) > 0.005 && av_q2d(sar) > 0.25 && av_q2d(sar) < 4.0) {
        g.width = 2 * (int)std::lround(par->width * av_q2d(sar) / 2.0);
        add("scale=w=" + std::to_string(g.width) + ":h=ih:flags=bicubic,setsar=1");
    }
    if (const AVPacketSideData* sd = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX)) {
        const double angle = -av_display_rotation_get(reinterpret_cast<const int32_t*>(sd->data));
        const int turn = std::isnan(angle) ? 0 : ((int)std::lround(angle / 90.0) % 4 + 4) % 4;
        if (turn == 1) add("transpose=clock");
        else if (turn == 2) add("hflip,vflip");
        else if (turn == 3) add("transpose=cclock");
        if (turn & 1) std::swap(g.width, g.height);
    }
    return g;
}

bool UserDeinterlaces(const std::string& filters) {
    for (const char* f : {"yadif", "bwdif", "w3fdif", "estdif", "nnedi", "pullup", "fieldmatch", "kerndeint"})
        if (filters.find(f) != std::string::npos) return true;
    return false;
}

// The matrix a YUV picture was made with. Untagged: BT.709 for anything HD sized (a 1280x536 scope film included), else BT.601.
void PickMatrix(const AVFrame* f, DecodedPicture& pic) {
    pic.bt2020 = f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL;
    pic.bt709 = f->colorspace == AVCOL_SPC_BT709 || pic.bt2020 ||
                (f->colorspace == AVCOL_SPC_UNSPECIFIED && (f->width >= 1280 || f->height > 576));
}

// The NVDEC decoder that matches `codec`, when the stream is something it handles: 4:2:0, 8 bit (10 bit for HEVC/AV1/VP9).
const AVCodec* FindNvdec(const AVCodec* codec, const AVCodecParameters* par) {
    if (!g_hwDecode || par->width < 144 || par->height < 144 || par->width > 8192 || par->height > 8192) return nullptr;
    const int f = par->format;
    const std::string n = codec->name;
    const bool tenBit = f == AV_PIX_FMT_YUV420P10LE;
    const bool eightBit = f == AV_PIX_FMT_YUV420P || f == AV_PIX_FMT_YUVJ420P;
    if (!eightBit && !(tenBit && (n == "hevc" || n == "av1" || n == "vp9"))) return nullptr;
    std::string hw = n == "mpeg2video" ? "mpeg2_cuvid" : n + "_cuvid";
    if (n != "h264" && n != "hevc" && n != "av1" && n != "vp9" && n != "mpeg2video" && n != "mpeg4") return nullptr;
    return avcodec_find_decoder_by_name(hw.c_str());
}

// Opens the decoder for a stream: NVDEC (GPU) for suitable video, otherwise software, multi-threaded.
AVCodecContext* OpenDecoder(AVFormatContext* fmt, int idx, std::string& name, std::string& err, bool video = false) {
    AVStream* st = fmt->streams[idx];
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) { err = tr("no hay decodificador para este códec", "no decoder for this codec"); return nullptr; }
    if (video) {
        if (const AVCodec* hw = FindNvdec(codec, st->codecpar)) {
            AVCodecContext* hc = avcodec_alloc_context3(hw);
            if (hc) hc->pkt_timebase = st->time_base;
            if (hc && avcodec_parameters_to_context(hc, st->codecpar) >= 0 && avcodec_open2(hc, hw, nullptr) >= 0) {
                name = std::string(hw->name) + " (GPU, NVDEC)";
                return hc;
            }
            if (hc) avcodec_free_context(&hc);   // not usable on this GPU or stream: software decoder below
        }
    }
    name = codec->name;
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) { err = tr("sin memoria", "out of memory"); return nullptr; }
    ctx->pkt_timebase = st->time_base;
    int r = avcodec_parameters_to_context(ctx, st->codecpar);
    if (r < 0) { err = FfErr(r); avcodec_free_context(&ctx); return nullptr; }
    ctx->thread_count = 0;
    ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    r = avcodec_open2(ctx, codec, nullptr);
    if (r < 0) { err = FfErr(r); avcodec_free_context(&ctx); return nullptr; }
    return ctx;
}

} // namespace

namespace {

bool IsImageExtension(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = path.substr(dot + 1);
    for (char& c : e) c = (char)tolower((unsigned char)c);
    return e == "png" || e == "jpg" || e == "jpeg" || e == "tif" || e == "tiff" || e == "bmp" || e == "dpx" || e == "exr" || e == "webp" || e == "tga" || e == "jp2";
}

bool FileExistsUtf8(const std::string& p) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, p.c_str(), -1, nullptr, 0);
    std::wstring w((size_t)std::max(0, n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, p.c_str(), -1, &w[0], n);
    return GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// shot_0007.png -> shot_%04d.png, first number 7, when shot_0008.png exists too.
bool DetectSequence(const std::string& path, std::string& pattern, int& first) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    size_t i = dot;
    while (i > 0 && isdigit((unsigned char)path[i - 1])) --i;
    const size_t digits = dot - i;
    if (digits == 0 || digits > 9) return false;
    const int number = std::atoi(path.substr(i, digits).c_str());
    char next[32];
    std::snprintf(next, sizeof(next), "%0*d", (int)digits, number + 1);
    if (!FileExistsUtf8(path.substr(0, i) + next + path.substr(dot))) return false;
    // the pattern is read like a printf format: a "%" that is part of a folder or file name has to be doubled
    auto literal = [](const std::string& s) { std::string o; for (char c : s) { o += c; if (c == '%') o += '%'; } return o; };
    pattern = literal(path.substr(0, i)) + "%0" + std::to_string(digits) + "d" + literal(path.substr(dot));
    first = number;
    return true;
}

} // namespace

MediaSource::~MediaSource() { Close(); }

void MediaSource::Close() {
    if (m_graph) avfilter_graph_free(&m_graph);
    m_fsrc = m_fsink = nullptr;
    m_graphFailed = false;
    m_filterErr.clear();
    if (m_fout) av_frame_free(&m_fout);
    if (m_swr) swr_free(&m_swr);
    if (m_frame) av_frame_free(&m_frame);
    if (m_vctx) avcodec_free_context(&m_vctx);
    if (m_actx) avcodec_free_context(&m_actx);
    if (m_fmt) avformat_close_input(&m_fmt);
    if (m_norm) av_frame_free(&m_norm);
    for (SwsContext* c : m_bands) sws_freeContext(c);
    m_bands.clear();
    m_fix.clear();
    m_origin = m_floor = 0.0;
    m_aOut = m_aDrop = 0;
    m_aStarted = m_aNoSync = m_aPadded = m_noStamps = m_jumped = false;
    m_pics.clear();
    m_fifo.clear();
    m_fifoPos = 0;
    m_vIdx = m_aIdx = -1;
    m_demuxEof = m_eofVideo = false;
    m_still = m_sequence = false;
    m_blank.reset();
    m_timeline.reset();
    m_segment = 0;
    m_lastTime = -1e300;
}

bool MediaSource::Open(const std::string& path, std::string& err, double imageRate) {
    Close();
    m_path = path;
    m_imageRate = imageRate;
    std::string use = path;
    AVDictionary* opts = nullptr;
    std::string pattern;
    int first = 0;
    if (IsImageExtension(path)) {
        if (DetectSequence(path, pattern, first)) {
            use = pattern;
            m_sequence = true;
            av_dict_set(&opts, "framerate", std::to_string(imageRate > 0 ? imageRate : 24.0).c_str(), 0);
            av_dict_set(&opts, "start_number", std::to_string(first).c_str(), 0);
        } else {
            m_still = true;
            av_dict_set(&opts, "loop", "0", 0);
        }
    }
    int r = avformat_open_input(&m_fmt, use.c_str(), nullptr, &opts);
    av_dict_free(&opts);
    if (r < 0) { err = tr("no se puede abrir el archivo: ", "cannot open file: ") + FfErr(r); return false; }
    r = avformat_find_stream_info(m_fmt, nullptr);
    if (r < 0) { err = tr("no se puede leer la información de las pistas: ", "cannot read stream info: ") + FfErr(r); Close(); return false; }

    m_duration = LengthSeconds(m_fmt);
    m_timeline = TimelineOf(path, m_fmt);
    if (m_timeline) m_duration = m_timeline->duration;

    m_vIdx = m_audioOnly ? -1 : av_find_best_stream(m_fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (m_vIdx >= 0 && (m_fmt->streams[m_vIdx]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {   // the cover art of a music file is not its video
        m_fmt->streams[m_vIdx]->discard = AVDISCARD_ALL;
        m_vIdx = -1;
    }
    m_aIdx = av_find_best_stream(m_fmt, AVMEDIA_TYPE_AUDIO, -1, m_vIdx, nullptr, 0);
    if (m_wantAudio >= 0) {
        if (m_wantAudio < (int)m_fmt->nb_streams && m_fmt->streams[m_wantAudio]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) m_aIdx = m_wantAudio;
        else { err = tr("la pista de audio elegida no existe en este archivo", "the chosen audio track does not exist in this file"); Close(); return false; }
    }
    if (m_audioOnly)   // nothing else is read from the disk where the container allows it
        for (unsigned i = 0; i < m_fmt->nb_streams; ++i) if ((int)i != m_aIdx) m_fmt->streams[i]->discard = AVDISCARD_ALL;
    if (m_vIdx < 0 && m_aIdx < 0) { err = tr("no se encontró pista de audio ni de vídeo", "no audio or video stream found"); Close(); return false; }

    if (m_vIdx >= 0) {
        AVStream* st = m_fmt->streams[m_vIdx];
        std::string e;
        m_vctx = OpenDecoder(m_fmt, m_vIdx, m_vCodec, e, true);
        if (!m_vctx) { err = tr("decodificador de vídeo: ", "video decoder: ") + e; Close(); return false; }
        const Geometry g = ReadGeometry(st);
        m_width = g.width;
        m_height = g.height;
        m_fix = g.filters;
        if (g.interlaced && UserDeinterlaces(m_filterDesc)) m_fix.erase(0, m_fix.find(',') == std::string::npos ? std::string::npos : m_fix.find(',') + 1);
        AVRational fr = st->avg_frame_rate.num > 0 ? st->avg_frame_rate : st->r_frame_rate;
        m_fps = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 24.0;
        m_vTimeBase = av_q2d(st->time_base);
        m_vStartPts = st->start_time != AV_NOPTS_VALUE ? st->start_time : 0;
        if (m_duration <= 0 && st->duration > 0) m_duration = st->duration * m_vTimeBase;
    }
    if (m_vIdx < 0 && !m_audioOnly) {   // sound only: black 1080p at the rate asked for
        auto black = std::make_shared<DecodedPicture>();
        black->width = m_width = 1920;
        black->height = m_height = 1080;
        black->chromaWidth = 960;
        black->chromaHeight = 540;
        black->data.assign((size_t)1920 * 1080 + (size_t)960 * 540 * 2, 128);
        std::fill(black->data.begin(), black->data.begin() + (ptrdiff_t)1920 * 1080, (uint8_t)16);
        black->offset[1] = (size_t)1920 * 1080;
        black->offset[2] = black->offset[1] + (size_t)960 * 540;
        black->stride[0] = 1920;
        black->stride[1] = black->stride[2] = 960;
        m_blank = black;
        m_fps = imageRate > 0 ? imageRate : 24.0;
        m_vCodec = tr("sin imagen (negro)", "no picture (black)");
    }
    m_origin = TimeOrigin(m_fmt);
    if (m_aIdx >= 0) {
        std::string e;
        m_actx = OpenDecoder(m_fmt, m_aIdx, m_aCodec, e);
        if (!m_actx) { err = tr("decodificador de audio: ", "audio decoder: ") + e; Close(); return false; }
        m_aTimeBase = av_q2d(m_fmt->streams[m_aIdx]->time_base);
        m_aChannels = m_actx->ch_layout.nb_channels;
        m_aRate = m_actx->sample_rate;
    }
    m_frame = av_frame_alloc();
    if (!m_frame) { err = tr("sin memoria", "out of memory"); Close(); return false; }
    return true;
}

bool MediaSource::SeekTo(double t) {
    if (!m_fmt || m_vIdx < 0 || m_vTimeBase <= 0) return false;
    m_lastTime = -1e300;
    if (m_timeline && m_timeline->segments.size() > 1) return false;   // a restarting clock cannot be seeked by time: the caller opens the file again
    if (m_still) return true;   // one picture, nothing to seek
    const int64_t ts = (int64_t)((t > 0 ? t : 0.0) / m_vTimeBase) + m_vStartPts;
    if (av_seek_frame(m_fmt, m_vIdx, ts, AVSEEK_FLAG_BACKWARD) < 0) return false;
    m_floor = t > 0 ? t : 0.0;
    m_aNoSync = true;   // the preview, which is the one that seeks, plays no sound
    if (m_vctx) avcodec_flush_buffers(m_vctx);
    if (m_actx) avcodec_flush_buffers(m_actx);
    if (m_graph) avfilter_graph_free(&m_graph);   // rebuilt with the next frame (temporal filters start afresh)
    m_fsrc = m_fsink = nullptr;
    m_pics.clear();
    m_fifo.clear();
    m_fifoPos = 0;
    m_demuxEof = m_eofVideo = false;
    return true;
}

bool MediaSource::StartAt(double t, std::string& err) {
    const double margin = 5.0;   // lets a long-GOP decoder, the sound decoder and temporal filters settle before `t`
    if (!m_fmt || m_vIdx < 0 || m_vTimeBase <= 0 || m_still || m_sequence || t <= margin + 1.0) return true;
    if (std::getenv("WINDCP_NO_SEEK")) return true;   // test hook: compare with a linear read
    // containers with a real index; transport and program streams or raw streams are read from the start
    const std::string kind = m_fmt->iformat && m_fmt->iformat->name ? m_fmt->iformat->name : "";
    if (kind.find("mp4") == std::string::npos && kind.find("matroska") == std::string::npos && kind != "mxf") return true;

    const int64_t ts = (int64_t)((t - margin) / m_vTimeBase) + m_vStartPts;
    const int sound = m_aIdx;
    bool good = av_seek_frame(m_fmt, m_vIdx, ts, AVSEEK_FLAG_BACKWARD) >= 0;
    if (good) {
        // the sound of this source is not used any more: do not even read it
        if (m_actx) avcodec_free_context(&m_actx);
        if (sound >= 0) m_fmt->streams[sound]->discard = AVDISCARD_ALL;
        if (m_vctx) avcodec_flush_buffers(m_vctx);
        m_floor = t;
        // the first picture must be at or before `t`, and the pictures must carry time stamps
        while (!m_demuxEof && m_pics.empty()) Pump();
        good = !m_noStamps && !m_pics.empty() && m_pics.front()->time <= t + 0.0015;
    }
    if (good) { m_jumped = true; return true; }
    const std::string path = m_path;
    if (!Open(path, err, m_imageRate)) return false;
    m_floor = t;
    return true;
}

bool MediaSource::PictureAt(double t, std::shared_ptr<const DecodedPicture>& out) {
    if (m_blank) { out = m_blank; return true; }
    m_floor = std::max(m_floor, t);
    while (true) {
        if (m_pics.size() >= 2 && m_pics[1]->time <= t + 0.0015) { m_pics.pop_front(); continue; }   // MKV and FLV stamp whole milliseconds
        if (m_pics.size() >= 2 || (m_pics.size() == 1 && m_eofVideo)) { out = m_pics[0]; return true; }
        if (m_eofVideo) return false;
        if (!Pump()) m_eofVideo = true;
    }
}

void MediaSource::DropSound() {
    if (m_aIdx < 0) return;
    if (m_actx) avcodec_free_context(&m_actx);
    if (m_fmt) m_fmt->streams[m_aIdx]->discard = AVDISCARD_ALL;
    m_aIdx = -1;
    std::vector<int32_t>().swap(m_fifo);
    m_fifoPos = 0;
}

void MediaSource::ReadAudio(size_t frames, std::vector<int32_t>& out) {
    const size_t need = frames * (size_t)m_bus;
    if (m_aIdx < 0) { out.assign(need, 0); return; }   // no sound: reading on would only pile up decoded pictures
    while (m_fifo.size() - m_fifoPos < need && !m_demuxEof) {
        // A sound track that ends before the picture, or has a hole of minutes, must not make every picture still to come
        // wait in memory: past this much, silence is delivered instead.
        constexpr size_t kMaxAhead = size_t(1536) << 20;
        if (m_vIdx >= 0 && m_pics.size() > 8 && m_pics.size() * m_pics.front()->data.size() > kMaxAhead) {
            const size_t pad = need - (m_fifo.size() - m_fifoPos);
            m_fifo.insert(m_fifo.end(), pad, 0);
            m_aOut += (int64_t)(pad / (size_t)m_bus);
            m_aPadded = true;
            break;
        }
        Pump();
    }
    const size_t avail = std::min(need, m_fifo.size() - m_fifoPos);
    out.assign(need, 0);
    if (avail) std::memcpy(out.data(), m_fifo.data() + m_fifoPos, avail * sizeof(int32_t));
    m_fifoPos += avail;
    if (m_fifoPos > (1u << 22)) {   // compact the FIFO occasionally
        m_fifo.erase(m_fifo.begin(), m_fifo.begin() + (std::ptrdiff_t)m_fifoPos);
        m_fifoPos = 0;
    }
}

bool MediaSource::Pump() {
    if (m_demuxEof) return false;
    AVPacket* pkt = av_packet_alloc();
    int r = av_read_frame(m_fmt, pkt);
    if (r < 0) {
        // End of file: flush both decoders so their buffered frames come out.
        m_demuxEof = true;
        if (m_vctx) SendAndDrain(m_vctx, nullptr, true);
        FlushFilter();
        if (m_actx) SendAndDrain(m_actx, nullptr, false);
        av_packet_free(&pkt);
        return true;
    }
    if (m_timeline) m_timeline->Apply(m_fmt, pkt, m_segment);
    if (pkt->stream_index == m_vIdx && m_vctx) SendAndDrain(m_vctx, pkt, true);
    else if (pkt->stream_index == m_aIdx && m_actx) SendAndDrain(m_actx, pkt, false);
    av_packet_free(&pkt);
    return true;
}

bool MediaSource::SendAndDrain(AVCodecContext* ctx, AVPacket* pkt, bool video) {
    int r;
    do {
        r = avcodec_send_packet(ctx, pkt);
        if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF) return false;
        while (true) {
            int rr = avcodec_receive_frame(ctx, m_frame);
            if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF) break;
            if (rr < 0) return false;
            if (video) HandleVideoFiltered(m_frame); else HandleAudio(m_frame);
            av_frame_unref(m_frame);
        }
    } while (r == AVERROR(EAGAIN));
    return true;
}

void MediaSource::SetHardwareDecode(bool on) { g_hwDecode = on; }

// Pictures go through the user's filter graph (deinterlace, denoise, sharpen, flip ...) before the GPU stage.
void MediaSource::HandleVideoFiltered(AVFrame* f) {
    // A YUV picture cannot be "RGB": the GPU MPEG-2 decoder says so from the second sequence header on when the stream
    // carries no colour description, which broke the filter graph in the middle of DVD material.
    if (const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)f->format)) {
        if (!(d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL))) {
            if (f->colorspace == AVCOL_SPC_RGB || f->colorspace == AVCOL_SPC_RESERVED) f->colorspace = AVCOL_SPC_UNSPECIFIED;
            if (f->color_primaries == AVCOL_PRI_RESERVED0 || f->color_primaries == AVCOL_PRI_RESERVED) f->color_primaries = AVCOL_PRI_UNSPECIFIED;
            if (f->color_trc == AVCOL_TRC_RESERVED0 || f->color_trc == AVCOL_TRC_RESERVED) f->color_trc = AVCOL_TRC_UNSPECIFIED;
        }
    }
    if (!(f = Normalize(f))) return;
    if ((m_filterDesc.empty() && m_fix.empty()) || m_graphFailed) { HandleVideo(f); return; }
    // broadcast and disc streams may change size or colour on the way: the graph is built again for the new pictures
    if (m_graph && (f->width != m_graphW || f->height != m_graphH || f->format != m_graphFmt || f->colorspace != m_graphCsp || f->color_range != m_graphRange)) {
        FlushFilter();
        avfilter_graph_free(&m_graph);
        m_fsrc = m_fsink = nullptr;
        if (m_fout) av_frame_free(&m_fout);
    }
    if (!m_graph) {
        m_graphW = f->width; m_graphH = f->height; m_graphFmt = f->format; m_graphCsp = f->colorspace; m_graphRange = f->color_range;
        m_graph = avfilter_graph_alloc();
        const AVStream* st = m_fmt->streams[m_vIdx];
        char args[512];
        std::snprintf(args, sizeof(args), "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=1/1:colorspace=%d:range=%d", f->width, f->height, f->format,
                      st->time_base.num, st->time_base.den, (int)f->colorspace, (int)f->color_range);
        AVFilterInOut* outs = avfilter_inout_alloc();
        AVFilterInOut* ins = avfilter_inout_alloc();
        int r = avfilter_graph_create_filter(&m_fsrc, avfilter_get_by_name("buffer"), "in", args, nullptr, m_graph);
        if (r >= 0) r = avfilter_graph_create_filter(&m_fsink, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, m_graph);
        if (r >= 0) {
            outs->name = av_strdup("in"); outs->filter_ctx = m_fsrc; outs->pad_idx = 0; outs->next = nullptr;
            ins->name = av_strdup("out"); ins->filter_ctx = m_fsink; ins->pad_idx = 0; ins->next = nullptr;
            const std::string desc = m_fix + (m_fix.empty() || m_filterDesc.empty() ? "" : ",") + m_filterDesc + ",format=pix_fmts=yuv420p|yuv422p|yuv444p|yuv420p10le|yuv422p10le|yuv444p10le";
            r = avfilter_graph_parse_ptr(m_graph, desc.c_str(), &ins, &outs, nullptr);
        }
        if (r >= 0) r = avfilter_graph_config(m_graph, nullptr);
        avfilter_inout_free(&ins);
        avfilter_inout_free(&outs);
        if (r < 0) { m_graphFailed = true; m_filterErr = tr("filtro de vídeo no válido \"", "invalid video filter \"") + m_filterDesc + "\": " + FfErr(r); avfilter_graph_free(&m_graph); m_fsrc = m_fsink = nullptr; HandleVideo(f); return; }
        m_fout = av_frame_alloc();
    }
    if (av_buffersrc_add_frame_flags(m_fsrc, f, AV_BUFFERSRC_FLAG_KEEP_REF) < 0) return;
    const AVRational sinkTb = av_buffersink_get_time_base(m_fsink);
    const AVRational srcTb = m_fmt->streams[m_vIdx]->time_base;
    while (av_buffersink_get_frame(m_fsink, m_fout) >= 0) {
        m_fout->best_effort_timestamp = m_fout->pts != AV_NOPTS_VALUE ? av_rescale_q(m_fout->pts, sinkTb, srcTb) : AV_NOPTS_VALUE;
        HandleVideo(m_fout);
        av_frame_unref(m_fout);
    }
}

// The kernel reads planar YUV of 8 or 10 bits. Everything else is brought there here, keeping 4:4:4 and 10 bits, and
// with the matrix stated: left to itself libswscale turns RGB into BT.601, which was then read back as BT.709.
AVFrame* MediaSource::Normalize(AVFrame* f) {
    PixelInfo info{};
    const AVPixelFormat in = (AVPixelFormat)f->format;
    if (in == AV_PIX_FMT_NV12 || in == AV_PIX_FMT_P010LE || LookupPixelFormat(in, info)) return f;
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(in);
    if (!d) return nullptr;
    const bool rgb = (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) != 0;
    const bool gray = !rgb && d->nb_components < 3;
    const AVPixelFormat out = rgb || gray || d->log2_chroma_w == 0 ? AV_PIX_FMT_YUV444P10LE
                              : (d->log2_chroma_h == 0 ? AV_PIX_FMT_YUV422P10LE : AV_PIX_FMT_YUV420P10LE);
    if (!m_norm) m_norm = av_frame_alloc();
    av_frame_unref(m_norm);
    m_norm->format = out;
    m_norm->width = f->width;
    m_norm->height = f->height;
    if (av_frame_get_buffer(m_norm, 0) < 0 || av_frame_copy_props(m_norm, f) < 0) return nullptr;
    DecodedPicture tag;
    PickMatrix(f, tag);
    const int* table = sws_getCoefficients(rgb ? SWS_CS_ITU709 : (tag.bt2020 ? SWS_CS_BT2020 : (tag.bt709 ? SWS_CS_ITU709 : SWS_CS_ITU601)));
    const bool full = rgb || gray || f->color_range == AVCOL_RANGE_JPEG;
    // Horizontal bands, converted at once. The size does not change, so no row depends on its neighbours; bands start on
    // multiples of 16 rows to keep the dither pattern where a single pass would put it.
    const int threads = std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 16);
    const int bandRows = std::max(64, ((f->height + threads - 1) / threads + 15) & ~15);
    const int bands = (f->height + bandRows - 1) / bandRows;
    if ((int)m_bands.size() < bands) m_bands.resize((size_t)bands, nullptr);
    const AVPixFmtDescriptor* od = av_pix_fmt_desc_get(out);
    std::atomic<bool> failed{false};
    auto convert = [&](int band) {
        const int y = band * bandRows, rows = std::min(bandRows, f->height - y);
        SwsContext*& sws = m_bands[(size_t)band];
        sws = sws_getCachedContext(sws, f->width, rows, in, f->width, rows, out,
                                   SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP, nullptr, nullptr, nullptr);
        if (!sws) { failed = true; return; }
        sws_setColorspaceDetails(sws, table, full, table, full, 0, 1 << 16, 1 << 16);
        const uint8_t* src[4] = {};
        uint8_t* dst[4] = {};
        for (int p = 0; p < 4; ++p) {
            const int chroma = p == 1 || p == 2;
            if (f->data[p]) src[p] = (d->flags & AV_PIX_FMT_FLAG_PAL) && p == 1 ? f->data[p]   // the palette, not a plane
                                     : f->data[p] + (ptrdiff_t)(chroma && !rgb ? y >> d->log2_chroma_h : y) * f->linesize[p];
            if (m_norm->data[p]) dst[p] = m_norm->data[p] + (ptrdiff_t)(chroma ? y >> od->log2_chroma_h : y) * m_norm->linesize[p];
        }
        sws_scale(sws, src, f->linesize, 0, rows, dst, m_norm->linesize);
    };
    std::vector<std::thread> helpers;
    for (int i = 1; i < bands; ++i) helpers.emplace_back(convert, i);
    convert(0);
    for (std::thread& t : helpers) t.join();
    if (failed) return nullptr;
    m_norm->colorspace = rgb ? AVCOL_SPC_BT709 : f->colorspace;
    m_norm->color_range = full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    m_norm->best_effort_timestamp = f->best_effort_timestamp;
    return m_norm;
}

// Pictures leave a decoder in the order they are shown. A stamp that is missing or goes back (program streams stamp only some
// packets) would hide every picture after it, so it takes the place that follows the previous one instead.
void MediaSource::InOrder(double& time, bool stamped) {
    if (m_lastTime > -1e299 && (!stamped || time <= m_lastTime)) time = m_lastTime + 1.0 / (m_fps > 0 ? m_fps : 24.0);
    m_lastTime = time;
}

void MediaSource::Keep(std::shared_ptr<const DecodedPicture> pic) {
    while (!m_pics.empty() && pic->time <= m_floor) m_pics.pop_front();   // the newest one not after the floor stays
    m_pics.push_back(std::move(pic));
}

void MediaSource::FlushFilter() {
    if (!m_graph || !m_fsrc || m_graphFailed) return;
    av_buffersrc_add_frame_flags(m_fsrc, nullptr, 0);
    const AVRational sinkTb = av_buffersink_get_time_base(m_fsink);
    const AVRational srcTb = m_fmt->streams[m_vIdx]->time_base;
    while (av_buffersink_get_frame(m_fsink, m_fout) >= 0) {
        m_fout->best_effort_timestamp = m_fout->pts != AV_NOPTS_VALUE ? av_rescale_q(m_fout->pts, sinkTb, srcTb) : AV_NOPTS_VALUE;
        HandleVideo(m_fout);
        av_frame_unref(m_fout);
    }
}

std::shared_ptr<DecodedPicture> MediaSource::NewPicture() {
    auto* raw = new DecodedPicture;
    {
        std::lock_guard<std::mutex> l(m_recycler->mutex);
        if (!m_recycler->spare.empty()) { raw->data = std::move(m_recycler->spare.back()); m_recycler->spare.pop_back(); }
    }
    return std::shared_ptr<DecodedPicture>(raw, [r = m_recycler](DecodedPicture* p) {
        {
            std::lock_guard<std::mutex> l(r->mutex);
            if (r->spare.size() < 8 && !p->data.empty()) r->spare.push_back(std::move(p->data));
        }
        delete p;
    });
}

// NV12 (8 bit) and P010 (10 bit in the high bits) frames from NVDEC: de-interleave the chroma into the planar layout the GPU stage reads.
void MediaSource::HandleSemiPlanar(AVFrame* f) {
    const bool p010 = f->format == AV_PIX_FMT_P010LE;
    std::shared_ptr<DecodedPicture> pic = NewPicture();
    pic->width = f->width;
    pic->height = f->height;
    pic->chromaShiftX = pic->chromaShiftY = 1;
    pic->chromaWidth = (f->width + 1) >> 1;
    pic->chromaHeight = (f->height + 1) >> 1;
    pic->bitDepth = p010 ? 10 : 8;
    pic->fullRange = f->color_range == AVCOL_RANGE_JPEG;
    PickMatrix(f, *pic);
    const int bps = p010 ? 2 : 1;
    const int pw[3] = {pic->width, pic->chromaWidth, pic->chromaWidth};
    const int ph[3] = {pic->height, pic->chromaHeight, pic->chromaHeight};
    size_t total = 0;
    for (int p = 0; p < 3; ++p) {
        pic->stride[p] = pw[p] * bps;
        pic->offset[p] = total;
        total += (size_t)pic->stride[p] * ph[p];
    }
    pic->data.resize(total);
    uint8_t* base = pic->data.data();
    for (int y = 0; y < pic->height; ++y) {
        const uint8_t* s = f->data[0] + (size_t)y * f->linesize[0];
        uint8_t* d = base + pic->offset[0] + (size_t)y * pic->stride[0];
        if (!p010) std::memcpy(d, s, (size_t)pic->width);
        else for (int x = 0; x < pic->width; ++x) { const uint16_t v = (uint16_t)(s[2 * x] | (s[2 * x + 1] << 8)) >> 6; d[2 * x] = (uint8_t)v; d[2 * x + 1] = (uint8_t)(v >> 8); }
    }
    for (int y = 0; y < pic->chromaHeight; ++y) {
        const uint8_t* s = f->data[1] + (size_t)y * f->linesize[1];
        uint8_t* u = base + pic->offset[1] + (size_t)y * pic->stride[1];
        uint8_t* v = base + pic->offset[2] + (size_t)y * pic->stride[2];
        if (!p010) {
            for (int x = 0; x < pic->chromaWidth; ++x) { u[x] = s[2 * x]; v[x] = s[2 * x + 1]; }
        } else {
            for (int x = 0; x < pic->chromaWidth; ++x) {
                const uint16_t a = (uint16_t)(s[4 * x] | (s[4 * x + 1] << 8)) >> 6, b = (uint16_t)(s[4 * x + 2] | (s[4 * x + 3] << 8)) >> 6;
                u[2 * x] = (uint8_t)a; u[2 * x + 1] = (uint8_t)(a >> 8);
                v[2 * x] = (uint8_t)b; v[2 * x + 1] = (uint8_t)(b >> 8);
            }
        }
    }
    int64_t ts = f->best_effort_timestamp;
    m_noStamps = m_noStamps || ts == AV_NOPTS_VALUE;
    pic->time = ts != AV_NOPTS_VALUE ? (ts - m_vStartPts) * m_vTimeBase : (double)m_vCount / (m_fps > 0 ? m_fps : 24.0);
    ++m_vCount;
    InOrder(pic->time, ts != AV_NOPTS_VALUE);
    Keep(pic);
}

void MediaSource::HandleVideo(AVFrame* f) {
    if (f->format == AV_PIX_FMT_NV12 || f->format == AV_PIX_FMT_P010LE) { HandleSemiPlanar(f); return; }
    PixelInfo info{};
    if (!LookupPixelFormat((AVPixelFormat)f->format, info)) return;   // Normalize() leaves nothing else
    AVFrame* src = f;

    std::shared_ptr<DecodedPicture> pic = NewPicture();
    pic->width = src->width;
    pic->height = src->height;
    pic->chromaShiftX = info.sx;
    pic->chromaShiftY = info.sy;
    pic->chromaWidth = (src->width + info.sx) >> info.sx;
    pic->chromaHeight = (src->height + info.sy) >> info.sy;
    pic->bitDepth = info.bits;
    pic->fullRange = info.full || src->color_range == AVCOL_RANGE_JPEG;
    PickMatrix(src, *pic);

    const int bps = info.bits > 8 ? 2 : 1;
    const int pw[3] = {pic->width, pic->chromaWidth, pic->chromaWidth};
    const int ph[3] = {pic->height, pic->chromaHeight, pic->chromaHeight};
    size_t total = 0;
    for (int p = 0; p < 3; ++p) {
        pic->stride[p] = pw[p] * bps;
        pic->offset[p] = total;
        total += (size_t)pic->stride[p] * ph[p];
    }
    pic->data.resize(total);
    for (int p = 0; p < 3; ++p)
        for (int y = 0; y < ph[p]; ++y)
            std::memcpy(pic->data.data() + pic->offset[p] + (size_t)y * pic->stride[p],
                        src->data[p] + (size_t)y * src->linesize[p], (size_t)pic->stride[p]);

    int64_t ts = f->best_effort_timestamp;
    m_noStamps = m_noStamps || ts == AV_NOPTS_VALUE;
    pic->time = ts != AV_NOPTS_VALUE ? (ts - m_vStartPts) * m_vTimeBase
                                     : (double)m_vCount / (m_fps > 0 ? m_fps : 24.0);
    ++m_vCount;
    InOrder(pic->time, ts != AV_NOPTS_VALUE);
    Keep(pic);
}

void MediaSource::HandleAudio(AVFrame* f) {
    if (!m_swr) {
        AVChannelLayout out{};
        av_channel_layout_from_mask(&out, m_bus == 8 ? AV_CH_LAYOUT_7POINT1 : AV_CH_LAYOUT_5POINT1_BACK);
        AVChannelLayout in{};
        if (f->ch_layout.nb_channels > 0) av_channel_layout_copy(&in, &f->ch_layout);
        else av_channel_layout_default(&in, m_aChannels > 0 ? m_aChannels : 2);
        int r = swr_alloc_set_opts2(&m_swr, &out, AV_SAMPLE_FMT_S32, m_rate,
                                    &in, (AVSampleFormat)f->format, f->sample_rate, 0, nullptr);
        // more than 8 channels: taken one to one, as asked, instead of a downmix from a layout FFmpeg has to guess
        const int inputs = f->ch_layout.nb_channels;
        if (r >= 0 && m_swr && inputs > 8) {
            std::vector<double> matrix((size_t)m_bus * (size_t)inputs, 0.0);
            for (int o = 0; o < m_bus; ++o)
                if (m_pick[o] >= 0 && m_pick[o] < inputs) matrix[(size_t)o * (size_t)inputs + (size_t)m_pick[o]] = 1.0;
            r = swr_set_matrix(m_swr, matrix.data(), inputs);
        }
        av_channel_layout_uninit(&in);
        if (r < 0 || !m_swr || swr_init(m_swr) < 0) { if (m_swr) swr_free(&m_swr); return; }
    }
    const int maxOut = (int)av_rescale_rnd(swr_get_delay(m_swr, f->sample_rate) + f->nb_samples,
                                           m_rate, f->sample_rate, AV_ROUND_UP) + 16;
    std::vector<int32_t> tmp((size_t)maxOut * (size_t)m_bus);
    uint8_t* outp[1] = {reinterpret_cast<uint8_t*>(tmp.data())};
    const int n = swr_convert(m_swr, outp, maxOut, (const uint8_t**)f->data, f->nb_samples);
    if (n > 0) SyncAudio(f, tmp, n);
}

// The sound goes where its time stamps say on the picture's time line: a track that starts later or earlier than the
// picture, or has holes, would otherwise play out of sync from there on.
void MediaSource::SyncAudio(const AVFrame* f, std::vector<int32_t>& samples, int count) {
    const int64_t ts = f->best_effort_timestamp;
    if (!m_aNoSync && ts != AV_NOPTS_VALUE) {
        const int64_t target = (int64_t)std::llround((ts * m_aTimeBase - m_origin) * m_rate);
        const int64_t gap = target - m_aOut;
        const bool first = !m_aStarted;
        if (first ? gap > m_rate / 500 : (gap > m_rate / 10 && gap < (int64_t)m_rate * 600)) {
            m_fifo.insert(m_fifo.end(), (size_t)gap * (size_t)m_bus, 0);
            m_aOut += gap;
        } else if (first && gap < -(int64_t)(m_rate / 500)) {
            m_aDrop = -gap;   // the sound starts before the first picture
        } else if (m_aPadded && gap < -(int64_t)(m_rate / 10)) {
            m_aDrop = -gap;   // silence already stands where this sound belongs
        }
    }
    m_aStarted = true;
    const int drop = (int)std::min<int64_t>(m_aDrop, count);
    m_aDrop -= drop;
    m_fifo.insert(m_fifo.end(), samples.begin() + (size_t)drop * (size_t)m_bus, samples.begin() + (size_t)count * (size_t)m_bus);
    m_aOut += count - drop;
}


// ---- Probing and embedded subtitles -------------------------------------------------------------------

namespace {
std::string MetaValue(AVDictionary* d, const char* key) {
    AVDictionaryEntry* e = av_dict_get(d, key, nullptr, 0);
    return e && e->value ? e->value : "";
}
}

bool ProbeMedia(const std::string& path, MediaInfo& info, std::string& err) {
    if (IsDcpFolder(Utf8ToWide(path))) {   // a DCP used as content
        DcpClip d;
        info = MediaInfo();
        if (!d.Open(Utf8ToWide(path), KeySource(), err)) return false;
        const DcpClipInfo& di = d.Info();
        info.width = di.width;
        info.height = di.height;
        info.fps = di.frameRate;
        info.duration = (double)di.frames / di.frameRate;
        info.hasVideo = true;
        info.videoCodec = std::string("DCP") + (di.stereo ? " 3D" : "") + (di.encrypted ? (CurrentLang() == Lang::Es ? ", cifrado" : ", encrypted") : "") +
                          (di.subtitles ? (CurrentLang() == Lang::Es ? ", con subtítulos propios" : ", with its own subtitles") : "");
        if (di.channels) {
            StreamInfo a;
            a.channels = di.channels;
            a.rate = di.soundRate;
            a.codec = "pcm";
            a.isDefault = true;
            info.audio.push_back(a);
        }
        return true;
    }
    info = MediaInfo();
    AVFormatContext* fmt = nullptr;
    int r = avformat_open_input(&fmt, path.c_str(), nullptr, nullptr);
    if (r < 0) { err = tr("no se puede abrir el archivo: ", "cannot open file: ") + FfErr(r); return false; }
    r = avformat_find_stream_info(fmt, nullptr);
    if (r < 0) { err = tr("no se puede leer la información de las pistas: ", "cannot read stream info: ") + FfErr(r); avformat_close_input(&fmt); return false; }
    info.duration = LengthSeconds(fmt);
    if (const auto timeline = TimelineOf(path, fmt)) info.duration = timeline->duration;
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        AVStream* st = fmt->streams[i];
        const AVCodecParameters* cp = st->codecpar;
        const AVCodecDescriptor* d = avcodec_descriptor_get(cp->codec_id);
        StreamInfo si;
        si.index = (int)i;
        si.codec = d ? d->name : "?";
        si.language = MetaValue(st->metadata, "language");
        si.title = MetaValue(st->metadata, "title");
        si.isDefault = (st->disposition & AV_DISPOSITION_DEFAULT) != 0;
        if (cp->codec_type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC) && !info.hasVideo) {
            info.hasVideo = true;
            const Geometry g = ReadGeometry(st);
            info.width = g.width;
            info.height = g.height;
            info.interlaced = g.interlaced;
            info.hdr = cp->color_trc == AVCOL_TRC_SMPTE2084 || cp->color_trc == AVCOL_TRC_ARIB_STD_B67;
            info.primaries = cp->color_primaries == AVCOL_PRI_BT2020 ? 1 : (cp->color_primaries == AVCOL_PRI_SMPTE432 ? 2 : (cp->color_primaries == AVCOL_PRI_SMPTE431 ? 3 : 0));
            AVRational fr = st->avg_frame_rate.num > 0 ? st->avg_frame_rate : st->r_frame_rate;
            info.fps = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 0.0;
            info.videoCodec = si.codec;
        } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            si.channels = cp->ch_layout.nb_channels;
            si.rate = cp->sample_rate;
            info.audio.push_back(si);
        } else if (cp->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            si.bitmap = d && (d->props & AV_CODEC_PROP_BITMAP_SUB);
            info.subtitles.push_back(si);
        }
    }
    for (unsigned i = 0; i < fmt->nb_chapters; ++i) {
        const AVChapter* c = fmt->chapters[i];
        info.chapters.push_back({std::max(0.0, c->start * av_q2d(c->time_base) - TimeOrigin(fmt)), MetaValue(c->metadata, "title")});
    }
    avformat_close_input(&fmt);
    return true;
}

bool ExtractSubtitleStream(const std::string& path, int streamIndex, std::vector<SrtCue>& cues, std::string& err) {
    cues.clear();
    AVFormatContext* fmt = nullptr;
    int r = avformat_open_input(&fmt, path.c_str(), nullptr, nullptr);
    if (r < 0) { err = tr("no se puede abrir el archivo: ", "cannot open file: ") + FfErr(r); return false; }
    struct Guard { AVFormatContext** f; AVCodecContext** c; ~Guard() { if (*c) avcodec_free_context(c); avformat_close_input(f); } };
    AVCodecContext* ctx = nullptr;
    Guard guard{&fmt, &ctx};
    if (avformat_find_stream_info(fmt, nullptr) < 0) { err = tr("no se puede leer la información de las pistas", "cannot read stream info"); return false; }
    if (streamIndex < 0 || streamIndex >= (int)fmt->nb_streams || fmt->streams[streamIndex]->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) {
        err = tr("la pista de subtítulos elegida no existe en este archivo", "the chosen subtitle track does not exist in this file");
        return false;
    }
    AVStream* st = fmt->streams[streamIndex];
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) { err = tr("no hay decodificador para este códec de subtítulos", "no decoder for this subtitle codec"); return false; }
    const AVCodecDescriptor* d = avcodec_descriptor_get(st->codecpar->codec_id);
    if (d && (d->props & AV_CODEC_PROP_BITMAP_SUB)) {
        err = tr("esta pista de subtítulos está hecha de imágenes (PGS / DVD): active «grabar en la imagen» para usarla", "this subtitle track is made of pictures (PGS / DVD): turn on \"burn into the picture\" to use it");
        return false;
    }
    ctx = avcodec_alloc_context3(codec);
    if (!ctx || avcodec_parameters_to_context(ctx, st->codecpar) < 0 || avcodec_open2(ctx, codec, nullptr) < 0) {
        err = tr("no se puede abrir el decodificador de subtítulos", "cannot open the subtitle decoder");
        return false;
    }
    const double tb = av_q2d(st->time_base);
    const double origin = TimeOrigin(fmt);
    const auto timeline = TimelineOf(path, fmt);
    size_t segment = 0;
    AVPacket* pkt = av_packet_alloc();
    while (av_read_frame(fmt, pkt) >= 0) {
        if (timeline) timeline->Apply(fmt, pkt, segment);
        if (pkt->stream_index == streamIndex) {
            AVSubtitle sub{};
            int got = 0;
            if (avcodec_decode_subtitle2(ctx, &sub, &got, pkt) >= 0 && got) {
                const double base = pkt->pts != AV_NOPTS_VALUE ? pkt->pts * tb - origin : 0.0;
                double a = base + sub.start_display_time / 1000.0;
                double b = pkt->duration > 0 ? base + pkt->duration * tb : base + sub.end_display_time / 1000.0;
                if (sub.end_display_time > 0 && sub.end_display_time != 0xFFFFFFFFu) b = std::min(b > a ? b : 1e18, base + sub.end_display_time / 1000.0);
                std::string text;
                for (unsigned i = 0; i < sub.num_rects; ++i) {
                    const AVSubtitleRect* rc = sub.rects[i];
                    std::string line;
                    if (rc->type == SUBTITLE_ASS && rc->ass) {
                        // "ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text"
                        const char* p = rc->ass;
                        int commas = 0;
                        while (*p && commas < 8) { if (*p == ',') ++commas; ++p; }
                        line = p;
                    } else if (rc->type == SUBTITLE_TEXT && rc->text) {
                        line = rc->text;
                    } else continue;
                    // strip {\an8}-style override blocks and turn ASS line breaks into newlines
                    std::string clean;
                    for (size_t k = 0; k < line.size(); ++k) {
                        if (line[k] == '\\' && k + 1 < line.size() && (line[k + 1] == 'N' || line[k + 1] == 'n')) { clean += '\n'; ++k; continue; }
                        if (line[k] == '\r') continue;
                        clean += line[k];
                    }
                    if (!text.empty()) text += '\n';
                    text += CleanCueText(clean);
                }
                avsubtitle_free(&sub);
                while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
                if (!text.empty() && b > a) {
                    SrtCue c;
                    c.start = a;
                    c.end = b;
                    c.text = text;
                    cues.push_back(c);
                }
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    std::stable_sort(cues.begin(), cues.end(), [](const SrtCue& x, const SrtCue& y) { return x.start < y.start; });
    if (cues.empty()) { err = tr("la pista de subtítulos no tiene líneas de texto", "the subtitle track has no text cues"); return false; }
    return true;
}

namespace {
std::string LowerExtension(const std::string& path) {
    std::string e = path.size() >= 4 ? path.substr(path.size() - 4) : std::string();
    for (char& c : e) c = (char)tolower((unsigned char)c);
    return e;
}
// "es-419" and "ES" are the language "es"
std::string PrimarySubtag(const std::string& tag) {
    std::string s = tag.substr(0, tag.find_first_of("-_ ,;+"));
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}
}

bool IsBitmapSubtitleFile(const std::string& path) {
    const std::string e = LowerExtension(path);
    // a .sub on its own may be MicroDVD text; with an .idx beside it, it is the picture half of a DVD pair
    if (e == ".sub") return FileExistsUtf8(path.substr(0, path.size() - 4) + ".idx");
    return e == ".sup" || e == ".idx";
}

bool LoadBitmapSubtitles(const std::string& input, int streamIndex, std::vector<BitmapCue>& cues, std::string& err,
                         const std::string& language, std::string* chosen) {
    cues.clear();
    std::string path = input;
    if (IsBitmapSubtitleFile(path) && LowerExtension(path) == ".sub") path = path.substr(0, path.size() - 4) + ".idx";
    if (LowerExtension(path) == ".idx" && !FileExistsUtf8(path.substr(0, path.size() - 4) + ".sub")) {
        err = tr("falta el archivo .sub que acompaña al .idx: ", "the .sub file that goes with the .idx is missing: ") + path;
        return false;
    }
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) { err = tr("no se puede abrir ", "cannot open ") + path; return false; }
    AVCodecContext* ctx = nullptr;
    AVPacket* pkt = av_packet_alloc();
    auto done = [&](bool ok) { av_packet_free(&pkt); if (ctx) avcodec_free_context(&ctx); avformat_close_input(&fmt); return ok; };
    if (avformat_find_stream_info(fmt, nullptr) < 0) { err = tr("no se puede leer la información de las pistas", "cannot read stream info"); return done(false); }
    if (streamIndex < 0) {
        int first = -1, preferred = -1;
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            const AVStream* s = fmt->streams[i];
            if (s->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) continue;
            if (first < 0 || ((s->disposition & AV_DISPOSITION_DEFAULT) && !(fmt->streams[first]->disposition & AV_DISPOSITION_DEFAULT))) first = (int)i;
            const std::string lang = PrimarySubtag(MetaValue(s->metadata, "language"));
            if (preferred < 0 && !lang.empty() && lang == PrimarySubtag(language)) preferred = (int)i;
        }
        streamIndex = preferred >= 0 ? preferred : first;
    }
    if (streamIndex < 0 || streamIndex >= (int)fmt->nb_streams) { err = tr("no hay pista de subtítulos", "no subtitle track"); return done(false); }
    AVStream* st = fmt->streams[streamIndex];
    if (chosen) *chosen = MetaValue(st->metadata, "language");
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (codec) ctx = avcodec_alloc_context3(codec);
    if (!ctx || avcodec_parameters_to_context(ctx, st->codecpar) < 0 || avcodec_open2(ctx, codec, nullptr) < 0) { err = tr("no se puede abrir el decodificador de subtítulos", "cannot open the subtitle decoder"); return done(false); }
    const double tb = av_q2d(st->time_base);
    // times as the picture reader counts them: from the start of the file
    const double origin = IsBitmapSubtitleFile(path) ? 0.0 : TimeOrigin(fmt);
    int videoW = 0, videoH = 0;
    for (unsigned i = 0; i < fmt->nb_streams; ++i)
        if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) { videoW = fmt->streams[i]->codecpar->width; videoH = fmt->streams[i]->codecpar->height; break; }
    const auto timeline = TimelineOf(path, fmt);
    size_t segment = 0;
    while (av_read_frame(fmt, pkt) >= 0) {
        if (timeline) timeline->Apply(fmt, pkt, segment);
        if (pkt->stream_index == streamIndex) {
            AVSubtitle sub{};
            int got = 0;
            if (avcodec_decode_subtitle2(ctx, &sub, &got, pkt) >= 0 && got) {
                const double base = (pkt->pts != AV_NOPTS_VALUE ? pkt->pts * tb : 0.0) - origin;
                const double a = base + sub.start_display_time / 1000.0;
                // a new display set (PGS: also an empty one) ends the one on screen
                if (!cues.empty() && cues.back().end > a) cues.back().end = a;
                BitmapCue cue;
                cue.start = a;
                cue.end = sub.end_display_time > 0 && sub.end_display_time != 0xFFFFFFFFu ? base + sub.end_display_time / 1000.0
                          : (pkt->duration > 0 ? base + pkt->duration * tb : 1e9);
                cue.refW = ctx->width > 0 ? ctx->width : videoW;
                cue.refH = ctx->height > 0 ? ctx->height : videoH;
                for (unsigned i = 0; i < sub.num_rects; ++i) {
                    const AVSubtitleRect* r = sub.rects[i];
                    if (r->type != SUBTITLE_BITMAP || r->w <= 0 || r->h <= 0 || !r->data[0] || !r->data[1]) continue;
                    BitmapRect rc;
                    rc.x = r->x; rc.y = r->y; rc.w = r->w; rc.h = r->h;
                    rc.argb.resize((size_t)r->w * r->h);
                    const uint32_t* pal = reinterpret_cast<const uint32_t*>(r->data[1]);
                    for (int y = 0; y < r->h; ++y)
                        for (int x = 0; x < r->w; ++x) rc.argb[(size_t)y * r->w + x] = pal[r->data[0][(size_t)y * r->linesize[0] + x]];
                    cue.rects.push_back(std::move(rc));
                }
                avsubtitle_free(&sub);
                if (!cue.rects.empty() && cue.end > cue.start) cues.push_back(std::move(cue));
            }
        }
        av_packet_unref(pkt);
    }
    if (cues.empty()) { err = tr("no se encontró ningún subtítulo de imagen", "no picture subtitle found"); return done(false); }
    return done(true);
}

void DrawBitmapCue(DecodedPicture& pic, const BitmapCue& cue, bool bt709, bool fullRange) {
    const int refW = cue.refW > 0 ? cue.refW : pic.width, refH = cue.refH > 0 ? cue.refH : pic.height;
    const double sx = (double)pic.width / refW, sy = (double)pic.height / refH;
    const double kr = bt709 ? 0.2126 : 0.299, kb = bt709 ? 0.0722 : 0.114;
    const int depth = pic.bitDepth;
    const double up = (double)(1 << (depth - 8));
    auto blend = [&](int plane, int x, int y, double value, double alpha) {   // value in 8-bit units
        uint8_t* row = pic.data.data() + pic.offset[plane] + (size_t)y * pic.stride[plane];
        const double maxv = (double)((1 << depth) - 1);
        if (depth > 8) { uint16_t& p = reinterpret_cast<uint16_t*>(row)[x]; p = (uint16_t)std::clamp(p + (value * up - p) * alpha + 0.5, 0.0, maxv); }
        else { uint8_t& p = row[x]; p = (uint8_t)std::clamp(p + (value - p) * alpha + 0.5, 0.0, maxv); }
    };
    for (const BitmapRect& r : cue.rects) {
        const int x0 = std::max(0, (int)std::floor(r.x * sx)), x1 = std::min(pic.width, (int)std::ceil((r.x + r.w) * sx));
        const int y0 = std::max(0, (int)std::floor(r.y * sy)), y1 = std::min(pic.height, (int)std::ceil((r.y + r.h) * sy));
        auto sample = [&](int x, int y, double& red, double& green, double& blue) -> double {   // alpha 0..1 at a picture pixel
            const int u = std::clamp((int)((x + 0.5) / sx) - r.x, 0, r.w - 1), v = std::clamp((int)((y + 0.5) / sy) - r.y, 0, r.h - 1);
            const uint32_t c = r.argb[(size_t)v * r.w + u];
            red = (c >> 16) & 255; green = (c >> 8) & 255; blue = c & 255;
            return (c >> 24) / 255.0;
        };
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                double red, green, blue;
                const double a = sample(x, y, red, green, blue);
                if (a <= 0) continue;
                const double l = (kr * red + (1 - kr - kb) * green + kb * blue) / 255.0;
                blend(0, x, y, fullRange ? l * 255.0 : 16.0 + l * 219.0, a);
            }
        const int mx = pic.chromaShiftX, my = pic.chromaShiftY;
        for (int cy = y0 >> my; cy < std::min(pic.chromaHeight, ((y1 - 1) >> my) + 1); ++cy)
            for (int cx = x0 >> mx; cx < std::min(pic.chromaWidth, ((x1 - 1) >> mx) + 1); ++cx) {
                double red, green, blue;
                const double a = sample(std::min(pic.width - 1, (cx << mx) + mx), std::min(pic.height - 1, (cy << my) + my), red, green, blue);
                if (a <= 0) continue;
                const double l = (kr * red + (1 - kr - kb) * green + kb * blue) / 255.0;
                const double cb = (blue / 255.0 - l) / (2 * (1 - kb)), cr = (red / 255.0 - l) / (2 * (1 - kr));
                const double scale = fullRange ? 255.0 : 224.0;
                blend(1, cx, cy, 128.0 + cb * scale, a);
                blend(2, cx, cy, 128.0 + cr * scale, a);
            }
    }
}

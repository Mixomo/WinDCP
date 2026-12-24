// DCP -> MP4 export for review copies.
#include "i18n.h"
#include "dcp_tools.h"

#include "dcp_player.h"
#include "AS_DCP.h"
#include "util.h"
#include "crypto_dcp.h"

#include <array>
#include <cwctype>
#include <filesystem>
#include <fstream>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
std::string Ff(int code) {
    char b[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(code, b, sizeof(b));
    return b;
}
}

// A range that holds no frame would be written as an empty file and reported as done.
static bool RangeOk(const ExportOptions& o, int64_t frames, std::string& err) {
    if (o.from >= 0 && o.from < frames && (o.to <= 0 || o.to > o.from)) return true;
    err = tr("el intervalo pedido no contiene ningún fotograma (el DCP tiene ", "the range asked for holds no frame (the DCP has ") + std::to_string(frames) + ")";
    return false;
}

namespace {

// HH:MM:SS:FF in the lower left corner of an 8-bit RGBA picture, with a 5x7 font.
void BurnTimecode(std::vector<uint8_t>& rgba, int w, int h, int64_t frame, int fps) {
    static const uint8_t font[11][7] = {
        {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14}, {14, 17, 1, 2, 4, 8, 31}, {31, 2, 4, 2, 1, 17, 14}, {2, 6, 10, 18, 31, 2, 2},
        {31, 16, 30, 1, 1, 17, 14}, {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8}, {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12},
        {0, 4, 4, 0, 4, 4, 0}};
    char text[16];
    snprintf(text, sizeof(text), "%02d:%02d:%02d:%02d", (int)(frame / fps / 3600) % 100, (int)(frame / fps / 60 % 60), (int)(frame / fps % 60), (int)(frame % fps));
    const int k = std::max(2, h / 180), x0 = w / 30, y0 = h - h / 15 - 7 * k;
    auto box = [&](int x, int y, int bw, int bh, uint8_t v) {
        for (int j = std::max(0, y); j < std::min(h, y + bh); ++j)
            for (int i = std::max(0, x); i < std::min(w, x + bw); ++i) { uint8_t* p = &rgba[((size_t)j * w + i) * 4]; p[0] = p[1] = p[2] = v; }
    };
    box(x0 - 2 * k, y0 - 2 * k, 11 * 6 * k + 3 * k, 11 * k, 0);
    for (int c = 0; c < 11 && text[c]; ++c) {
        const int g = text[c] == ':' ? 10 : text[c] - '0';
        for (int row = 0; row < 7; ++row)
            for (int col = 0; col < 5; ++col)
                if (font[g][row] & (16 >> col)) box(x0 + (c * 6 + col) * k, y0 + row * k, k, k, 235);
    }
}

bool ExportWav(const std::wstring& dcpFolder, const std::wstring& outFile, const ExportOptions& o, const ToolContext& ctx, std::string& err) {
    DcpClip clip;
    KeySource key;
    key.keyFile = o.keys.empty() ? KeyFilePathFor(dcpFolder) : o.keys;
    if (!clip.Open(dcpFolder, key, err, o.ov)) return false;
    const DcpClipInfo& in = clip.Info();
    if (in.channels <= 0) { err = tr("el DCP no tiene sonido", "the DCP has no sound"); return false; }
    if (in.encrypted && !clip.CheckKeys(err)) return false;
    if (!RangeOk(o, in.frames, err)) return false;
    const int64_t to = o.to > 0 ? std::min<int64_t>(o.to, in.frames) : in.frames;
    std::ofstream f(outFile, std::ios::binary);
    if (!f) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(outFile); return false; }
    auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
    auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
    const uint32_t hz = (uint32_t)in.soundRate;
    const uint64_t spf = hz / std::max(1, in.frameRate);
    const uint64_t bytes = (uint64_t)std::max<int64_t>(0, to - o.from) * spf * in.channels * 3;
    if (bytes > 0xFFFF0000ull) { err = tr("demasiado largo para un solo archivo WAV (4 GB): exporte un tramo más corto", "too long for one WAV file (4 GB): export a shorter range"); return false; }
    f.write("RIFF", 4); u32((uint32_t)bytes + 60); f.write("WAVEfmt ", 8); u32(40);
    u16(0xFFFE); u16((uint16_t)in.channels); u32(hz); u32(hz * in.channels * 3); u16((uint16_t)(in.channels * 3)); u16(24);
    u16(22); u16(24); u32(0);   // no speaker mask: the DCP positions are kept in order
    static const uint8_t pcmGuid[16] = {1, 0, 0, 0, 0, 0, 16, 0, 128, 0, 0, 170, 0, 56, 155, 113};
    f.write((const char*)pcmGuid, 16); f.write("data", 4); u32((uint32_t)bytes);
    std::vector<int32_t> pcm;
    std::vector<char> out;
    for (int64_t n = o.from; n < to; ++n) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        if (!clip.ReadSound(n, in.channels, pcm, err)) return false;
        pcm.resize((size_t)spf * in.channels, 0);
        out.resize(pcm.size() * 3);
        for (size_t i = 0; i < pcm.size(); ++i) { out[i * 3] = (char)(pcm[i] >> 8); out[i * 3 + 1] = (char)(pcm[i] >> 16); out[i * 3 + 2] = (char)(pcm[i] >> 24); }
        f.write(out.data(), (std::streamsize)out.size());
        if (n % 24 == 0) ctx.Progress((double)(n - o.from) / (double)std::max<int64_t>(1, to - o.from));
    }
    if (!f) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(outFile); return false; }
    ctx.Log("WAV: " + std::to_string(in.channels) + tr(" canales, 24 bits, ", " channels, 24 bit, ") + std::to_string(hz / 1000) + " kHz");
    ctx.Progress(1.0);
    return true;
}

bool ExportStills(DcpPlayer& player, const std::wstring& outFile, const std::wstring& ext, const ExportOptions& o, const ToolContext& ctx, std::string& err) {
    const AVCodecID id = ext == L".png" ? AV_CODEC_ID_PNG : ext == L".dpx" ? AV_CODEC_ID_DPX : AV_CODEC_ID_TIFF;
    const AVCodec* codec = avcodec_find_encoder(id);
    if (!codec) { err = tr("esta compilación de FFmpeg no puede escribir ese formato de imagen", "this FFmpeg build cannot write that image format"); return false; }
    const AVPixelFormat fmt = id == AV_CODEC_ID_PNG ? AV_PIX_FMT_RGB48BE : AV_PIX_FMT_RGB48LE;
    const PlayerInfo info = player.Info();
    if (!RangeOk(o, info.frames, err)) return false;
    const int64_t to = o.to > 0 ? std::min<int64_t>(o.to, info.frames) : info.frames;
    const std::wstring base = outFile.substr(0, outFile.size() - ext.size());
    PlayerFrame f;
    for (int64_t n = o.from; n < to; ++n) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        if (!player.DecodeFrame(n, 0, f, err)) return false;
        if (o.burnTimecode) BurnTimecode(f.rgba, f.w, f.h, n, info.fps);
        AVCodecContext* c = avcodec_alloc_context3(codec);
        c->width = f.w; c->height = f.h; c->pix_fmt = fmt; c->time_base = AVRational{1, info.fps};
        AVFrame* av = av_frame_alloc();
        av->format = fmt; av->width = f.w; av->height = f.h;
        SwsContext* sws = sws_getContext(f.w, f.h, AV_PIX_FMT_RGBA, f.w, f.h, fmt, SWS_POINT, nullptr, nullptr, nullptr);
        AVPacket* pkt = av_packet_alloc();
        bool ok = avcodec_open2(c, codec, nullptr) >= 0 && av_frame_get_buffer(av, 0) >= 0 && sws;
        if (ok) {
            const uint8_t* src[1] = {f.rgba.data()};
            const int stride[1] = {f.w * 4};
            sws_scale(sws, src, stride, 0, f.h, av->data, av->linesize);
            ok = avcodec_send_frame(c, av) >= 0;
            avcodec_send_frame(c, nullptr);
            ok = ok && avcodec_receive_packet(c, pkt) >= 0;
        }
        if (ok) {
            wchar_t num[16];
            std::swprintf(num, 16, L"_%06lld", (long long)n);
            std::ofstream file(base + num + ext, std::ios::binary);
            file.write((const char*)pkt->data, pkt->size);
            ok = (bool)file;
        }
        av_packet_free(&pkt); if (sws) sws_freeContext(sws); av_frame_free(&av); avcodec_free_context(&c);
        if (!ok) { err = tr("no se puede escribir la imagen del fotograma ", "cannot write the image of frame ") + std::to_string(n); return false; }
        ctx.Progress((double)(n - o.from + 1) / (double)std::max<int64_t>(1, to - o.from));
    }
    ctx.Log(tr("Escrito ", "Wrote ") + std::to_string(to - o.from) + tr(" imágenes", " images"));
    return true;
}

} // namespace

bool ExportDcpToMp4(const std::wstring& dcpFolder, const std::wstring& outFile, int width, const ToolContext& ctx, std::string& err, int audioCodec) {
    ExportOptions o;
    o.width = width;
    o.audioCodec = audioCodec;
    return ExportDcp(dcpFolder, outFile, o, ctx, err);
}

bool ExportDcp(const std::wstring& dcpFolder, const std::wstring& outFile, const ExportOptions& o, const ToolContext& ctx, std::string& err) {
    std::wstring ext = outFile.size() > 4 ? outFile.substr(outFile.size() - 4) : L"";
    for (auto& c : ext) c = (wchar_t)towlower(c);
    {   // never a file inside the package being read
        std::wstring a = outFile, b = dcpFolder;
        wchar_t full[4096] = {};
        if (GetFullPathNameW(outFile.c_str(), 4096, full, nullptr)) a = full;
        if (GetFullPathNameW(dcpFolder.c_str(), 4096, full, nullptr)) b = full;
        while (!b.empty() && b.back() == L'\\') b.pop_back();
        if (a.size() > b.size() && a[b.size()] == L'\\' && _wcsnicmp(a.c_str(), b.c_str(), b.size()) == 0) {
            err = tr("la salida no puede estar dentro del DCP de origen: elija otra carpeta", "the output cannot be inside the source DCP: choose another folder");
            return false;
        }
    }
    {   // the folder of the output may not exist yet
        std::error_code ec;
        const std::filesystem::path parent = std::filesystem::path(outFile).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    }
    if (ext == L".wav") return ExportWav(dcpFolder, outFile, o, ctx, err);
    const bool prores = ext == L".mov";
    const int width = prores ? std::max(o.width, 1) : o.width, audioCodec = o.audioCodec;
    DcpPlayer player;
    if (!player.Open(dcpFolder, err, o.keys, o.ov)) return false;
    if (ext == L".png" || ext == L".tif" || ext == L".dpx") return ExportStills(player, outFile, ext, o, ctx, err);
    const PlayerInfo info = player.Info();
    if (info.frames <= 0 || info.width <= 0) { err = tr("el DCP no tiene imagen", "the DCP has no picture"); return false; }
    if (!RangeOk(o, info.frames, err)) return false;
    const int fps = info.fps;
    int ow = std::max(320, std::min(width, info.width)) & ~1;
    int oh = (int)std::lround((double)ow * info.height / info.width) & ~1;

    AVFormatContext* oc = nullptr;
    const std::string outUtf8 = WideToUtf8(outFile);
    int r = avformat_alloc_output_context2(&oc, nullptr, nullptr, outUtf8.c_str());
    if (r < 0 || !oc) { err = tr("no se puede crear la salida: ", "cannot create the output: ") + Ff(r); return false; }
    struct Guard { AVFormatContext*& oc; AVCodecContext* v = nullptr; AVCodecContext* a = nullptr; SwsContext* sws = nullptr; SwrContext* swr = nullptr;
        ~Guard() { if (v) avcodec_free_context(&v); if (a) avcodec_free_context(&a); if (sws) sws_freeContext(sws); if (swr) swr_free(&swr);
                   if (oc) { if (!(oc->oformat->flags & AVFMT_NOFILE) && oc->pb) avio_closep(&oc->pb); avformat_free_context(oc); } } } g{oc};

    // picture: H.264 through OpenH264 when the build has it, MPEG-4 part 2 otherwise
    const AVCodec* vc = avcodec_find_encoder_by_name("libopenh264");
    if (!vc) vc = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    if (prores) vc = avcodec_find_encoder_by_name("prores_ks") ? avcodec_find_encoder_by_name("prores_ks") : avcodec_find_encoder(AV_CODEC_ID_PRORES);
    const bool useAc3 = !prores && audioCodec == 1;
    const AVCodec* ac = avcodec_find_encoder(prores ? AV_CODEC_ID_PCM_S24LE : (useAc3 ? AV_CODEC_ID_AC3 : AV_CODEC_ID_AAC));
    if (!vc || !ac) { err = useAc3 ? tr("esta compilación de FFmpeg no tiene codificador de vídeo o AC-3", "this FFmpeg build has no video or AC-3 encoder") : tr("esta compilación de FFmpeg no tiene codificador de vídeo o AAC", "this FFmpeg build has no video or AAC encoder"); return false; }
    const int nch = useAc3 || prores ? std::max(1, std::min(6, info.soundChannels >= 6 ? 6 : (info.soundChannels == 1 ? 1 : 2))) : 2;
    AVStream* vs = avformat_new_stream(oc, nullptr);
    AVStream* as = avformat_new_stream(oc, nullptr);
    g.v = avcodec_alloc_context3(vc);
    g.v->width = ow; g.v->height = oh;
    g.v->time_base = AVRational{1, fps};
    g.v->framerate = AVRational{fps, 1};
    g.v->pix_fmt = prores ? AV_PIX_FMT_YUV422P10LE : AV_PIX_FMT_YUV420P;
    g.v->bit_rate = prores ? 0 : (int64_t)ow * oh * fps / 6;
    g.v->gop_size = fps * 2;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) g.v->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    r = avcodec_open2(g.v, vc, nullptr);
    if (r < 0) { err = tr("no se puede abrir el codificador de vídeo: ", "cannot open the video encoder: ") + Ff(r); return false; }
    avcodec_parameters_from_context(vs->codecpar, g.v);
    vs->time_base = g.v->time_base;
    g.a = avcodec_alloc_context3(ac);
    g.a->sample_rate = 48000;
    g.a->bit_rate = prores ? 0 : (nch == 6 ? 448000 : 192000);
    g.a->time_base = AVRational{1, 48000};
    av_channel_layout_default(&g.a->ch_layout, nch);
    g.a->sample_fmt = prores ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_FLTP;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) g.a->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    r = avcodec_open2(g.a, ac, nullptr);
    if (r < 0) { err = std::string(tr("no se puede abrir el ", "cannot open the ")) + (useAc3 ? "AC-3" : "AAC") + tr(" (codificador): ", " encoder: ") + Ff(r); return false; }
    avcodec_parameters_from_context(as->codecpar, g.a);
    as->time_base = g.a->time_base;
    if (!(oc->oformat->flags & AVFMT_NOFILE) && (r = avio_open(&oc->pb, outUtf8.c_str(), AVIO_FLAG_WRITE)) < 0) { err = tr("no se puede escribir ", "cannot write ") + outUtf8 + ": " + Ff(r); return false; }
    if ((r = avformat_write_header(oc, nullptr)) < 0) { err = tr("no se puede escribir la cabecera: ", "cannot write the header: ") + Ff(r); return false; }

    AVFrame* vf = av_frame_alloc();
    vf->format = g.v->pix_fmt; vf->width = ow; vf->height = oh;
    av_frame_get_buffer(vf, 0);
    AVFrame* af = av_frame_alloc();
    AVChannelLayout stereo;
    av_channel_layout_default(&stereo, 2);
    AVPacket* pkt = av_packet_alloc();
    auto drain = [&](AVCodecContext* c, AVStream* st) -> bool {
        while (true) {
            const int rr = avcodec_receive_packet(c, pkt);
            if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF) return true;
            if (rr < 0) return false;
            // a packet without a length makes the container cut the last frame off (seen at 25 fps)
            if (c->codec_type == AVMEDIA_TYPE_VIDEO && pkt->duration <= 0) pkt->duration = 1;
            av_packet_rescale_ts(pkt, c->time_base, st->time_base);
            pkt->stream_index = st->index;
            if (av_interleaved_write_frame(oc, pkt) < 0) return false;
        }
    };
    const int spf = info.soundRate / fps;   // samples of one DCP frame; the copy itself is 48 kHz
    std::vector<std::array<float, 6>> history;   // half-band filter memory of each channel, for 96 kHz sound
    std::vector<size_t> filtered;
    int64_t audioPts = 0;
    std::vector<int16_t> pcm;
    std::vector<float> raw;
    std::vector<std::vector<float>> chan;
    PlayerFrame f;
    bool ok = true;
    ctx.Log(tr("Exportando ", "Exporting ") + std::to_string((o.to > 0 ? std::min<int64_t>(o.to, info.frames) : info.frames) - o.from) + tr(" fotogramas a ", " frames to ") + outUtf8 + " (" + std::to_string(ow) + "x" + std::to_string(oh) + ")");
    const int64_t last = o.to > 0 ? std::min<int64_t>(o.to, info.frames) : info.frames;
    for (int64_t n = o.from; n < last && ok; ++n) {
        if (ctx.Cancelled()) { err = "cancelled"; ok = false; break; }
        if (!player.DecodeFrame(n, 0, f, err)) { ok = false; break; }
        if (o.burnTimecode) BurnTimecode(f.rgba, f.w, f.h, n, fps);
        if (!g.sws || n == o.from) {
            if (g.sws) sws_freeContext(g.sws);
            g.sws = sws_getContext(f.w, f.h, AV_PIX_FMT_RGBA, ow, oh, g.v->pix_fmt, SWS_BICUBIC, nullptr, nullptr, nullptr);
        }
        av_frame_make_writable(vf);
        const uint8_t* srcp[1] = {f.rgba.data()};
        const int srcStride[1] = {f.w * 4};
        sws_scale(g.sws, srcp, srcStride, 0, f.h, vf->data, vf->linesize);
        vf->pts = n - o.from;
        if (avcodec_send_frame(g.v, vf) < 0 || !drain(g.v, vs)) { err = tr("falló la codificación de vídeo", "video encoding failed"); ok = false; break; }
        // the sound of this frame (stereo mix of the DCP channels)
        const int frameSize = !prores && g.a->frame_size > 0 ? g.a->frame_size : 1024;
        if (n == o.from) { chan.assign((size_t)nch, std::vector<float>()); }
        if (nch == 2 && !useAc3 && !prores) {   // AAC: stereo mix of the DCP channels
            if (!player.ReadAudioFrame(n, pcm)) pcm.assign((size_t)spf * 2, 0);
            pcm.resize((size_t)spf * 2, 0);
            for (int i = 0; i < spf; ++i) { chan[0].push_back(pcm[(size_t)i * 2] / 32768.0f); chan[1].push_back(pcm[(size_t)i * 2 + 1] / 32768.0f); }
        } else {   // AC-3: the DCP's own channels (5.1 stays 5.1)
            int got = nch;
            if (!player.ReadAudioChannels(n, raw, got)) { raw.assign((size_t)spf * (size_t)got, 0.0f); }
            for (int i = 0; i < spf; ++i)
                for (int c = 0; c < nch; ++c) chan[(size_t)c].push_back(got == nch ? raw[(size_t)i * (size_t)got + (size_t)c] : (c < got ? raw[(size_t)i * (size_t)got + (size_t)c] : 0.0f));
        }
        if (info.soundRate == 96000) {   // low-pass at 24 kHz and keep every other sample
            history.resize((size_t)nch, std::array<float, 6>{});
            filtered.resize((size_t)nch, 0);
            for (int c = 0; c < nch; ++c) {
                std::vector<float>& v = chan[(size_t)c];
                std::array<float, 6>& h = history[(size_t)c];
                size_t out = filtered[(size_t)c];
                for (size_t i = out; i + 1 < v.size(); i += 2) {
                    float y = 0;
                    for (int k = 0; k < 2; ++k) {
                        const float s7[7] = {h[0], h[1], h[2], h[3], h[4], h[5], v[i + (size_t)k]};
                        if (k == 0) y = (-s7[0] + 9.0f * s7[2] + 16.0f * s7[3] + 9.0f * s7[4] - s7[6]) / 32.0f;
                        for (int j = 0; j < 6; ++j) h[(size_t)j] = s7[j + 1];
                    }
                    v[out++] = y;
                }
                v.resize(out);
                filtered[(size_t)c] = out;
            }
        }
        while ((int)chan[0].size() >= frameSize || (n == last - 1 && !chan[0].empty())) {
            const int cnt = std::min<int>(frameSize, (int)chan[0].size());
            av_frame_unref(af);
            af->format = g.a->sample_fmt; af->nb_samples = cnt; af->sample_rate = 48000;
            av_channel_layout_default(&af->ch_layout, nch);
            av_frame_get_buffer(af, 0);
            if (prores) {   // interleaved 32-bit for the PCM encoder
                int32_t* out = (int32_t*)af->data[0];
                for (int i = 0; i < cnt; ++i)
                    for (int c = 0; c < nch; ++c) out[i * nch + c] = (int32_t)(std::clamp(chan[(size_t)c][(size_t)i], -1.0f, 1.0f) * 2147483000.0f);
                for (int c = 0; c < nch; ++c) chan[(size_t)c].erase(chan[(size_t)c].begin(), chan[(size_t)c].begin() + cnt);
            } else for (int c = 0; c < nch; ++c) {
                memcpy(af->data[c], chan[(size_t)c].data(), (size_t)cnt * sizeof(float));
                chan[(size_t)c].erase(chan[(size_t)c].begin(), chan[(size_t)c].begin() + cnt);
            }
            for (size_t& n96 : filtered) n96 -= std::min<size_t>(n96, (size_t)cnt);
            af->pts = audioPts;
            audioPts += cnt;
            if (avcodec_send_frame(g.a, af) < 0 || !drain(g.a, as)) { err = tr("falló la codificación de audio", "audio encoding failed"); ok = false; break; }
        }
        if (n % 12 == 0) ctx.Progress((double)(n - o.from) / (double)std::max<int64_t>(1, last - o.from));
    }
    if (ok) {
        avcodec_send_frame(g.v, nullptr); drain(g.v, vs);
        avcodec_send_frame(g.a, nullptr); drain(g.a, as);
        av_write_trailer(oc);
        ctx.Progress(1.0);
        ctx.Log(tr("Hecho", "Done"));
    }
    av_frame_free(&vf);
    av_frame_free(&af);
    av_packet_free(&pkt);
    av_channel_layout_uninit(&stereo);
    return ok;
}


static void InteropWriterInfo(ASDCP::WriterInfo& wi) {
    wi.LabelSetType = ASDCP::LS_MXF_INTEROP;
    wi.ProductVersion = "1.0.0"; wi.CompanyName = "WinDCP"; wi.ProductName = "WinDCP";
    NewUuid(reinterpret_cast<uint8_t*>(wi.AssetUUID));
    NewUuid(reinterpret_cast<uint8_t*>(wi.ContextID));
}

bool WrapMpeg2Mxf(const std::wstring& m2v, const std::wstring& mxf, int fps, const ToolContext& ctx, std::string& err) {
    if (fps != 24 && fps != 25 && fps != 30) { err = tr("MPEG-2 solo admite 24, 25 o 30 fps", "MPEG-2 only takes 24, 25 or 30 fps"); return false; }
    ASDCP::MPEG2::Parser parser;
    ASDCP::MPEG2::VideoDescriptor vd{};
    ASDCP::MPEG2::MXFWriter w;
    ASDCP::WriterInfo wi;
    InteropWriterInfo(wi);
    ASDCP::MPEG2::FrameBuffer fb(4u << 20);
    if (ASDCP_FAILURE(parser.OpenRead(WideToUtf8(m2v))) || ASDCP_FAILURE(parser.FillVideoDescriptor(vd))) { err = tr("no se puede leer el flujo MPEG-2 (.m2v sin contenedor)", "cannot read the MPEG-2 stream (raw .m2v)"); return false; }
    if ((vd.StoredWidth != 1920 || vd.StoredHeight < 1080) && vd.StoredWidth != 1280) { err = tr("el flujo MPEG-2 debe ser de 1920x1080 o 1280x720", "the MPEG-2 stream must be 1920x1080 or 1280x720"); return false; }
    parser.Reset();   // asdcplib leaves its end-of-file flag uninitialised until the first Reset
    vd.EditRate = ASDCP::Rational(fps, 1);
    if (ASDCP_FAILURE(w.OpenWrite(WideToUtf8(mxf), wi, vd))) { err = tr("no se puede escribir el MXF de imagen", "cannot write the picture MXF"); return false; }
    int64_t n = 0;
    for (;; ++n) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        const ASDCP::Result_t r = parser.ReadFrame(fb);
        if (r == ASDCP::RESULT_ENDOFFILE) break;
        if (ASDCP_FAILURE(r) || ASDCP_FAILURE(w.WriteFrame(fb))) { err = tr("no se puede escribir el fotograma ", "cannot write frame ") + std::to_string(n); return false; }
    }
    if (!n) { err = tr("el flujo MPEG-2 no tiene fotogramas", "the MPEG-2 stream has no frames"); return false; }
    const ASDCP::Result_t done = w.Finalize();
    if (ASDCP_FAILURE(done)) { err = std::string(tr("no se puede finalizar el MXF de imagen: ", "cannot finalize the picture MXF: ")) + done.Label() + " (" + std::to_string(n) + ")"; return false; }
    return true;
}

bool MakeMpeg2Dcp(const std::wstring& dcpFolder, const std::wstring& outFolder, const std::string& title, const ToolContext& ctx, std::string& err) {
    DcpPlayer player;
    if (!player.Open(dcpFolder, err)) return false;
    const PlayerInfo info = player.Info();
    if (info.frames <= 0 || info.width <= 0) { err = tr("el DCP no tiene imagen", "the DCP has no picture"); return false; }
    if (info.fps != 24 && info.fps != 25 && info.fps != 30) { err = tr("MPEG-2 solo admite 24, 25 o 30 fps", "MPEG-2 only takes 24, 25 or 30 fps"); return false; }
    DcpClip clip;
    KeySource key;
    key.keyFile = KeyFilePathFor(dcpFolder);
    if (!clip.Open(dcpFolder, key, err)) return false;
    const DcpClipInfo& in = clip.Info();
    if (GetFileAttributesW(outFolder.c_str()) != INVALID_FILE_ATTRIBUTES) { err = tr("la carpeta de salida ya existe", "the output folder already exists"); return false; }
    const std::wstring work = outFolder + L".mpeg2tmp";
    if (!CreateDirectoryW(work.c_str(), nullptr)) { err = tr("no se puede crear la carpeta temporal (¿quedó de antes?): ", "cannot create the temporary folder (left over?): ") + WideToUtf8(work); return false; }
    const std::wstring m2v = work + L"\\picture.m2v", picMxf = work + L"\\picture.mxf", sndMxf = work + L"\\sound.mxf";
    struct Cleanup {   // only the files this function wrote
        std::wstring dir, a, b, c;
        ~Cleanup() { DeleteFileW(a.c_str()); DeleteFileW(b.c_str()); DeleteFileW(c.c_str()); RemoveDirectoryW(dir.c_str()); }
    } cleanup{work, m2v, picMxf, sndMxf};

    // ---- picture: decode, fit into 1920x1080 and encode (no B frames, closed GOPs: every packet is the next frame) ----
    const int W = 1920, H = 1080;
    int ow = W, oh = (int)std::lround((double)W * info.height / info.width) & ~1;
    if (oh > H) { oh = H; ow = (int)std::lround((double)H * info.width / info.height) & ~1; }
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MPEG2VIDEO);
    if (!codec) { err = tr("esta compilación de FFmpeg no tiene codificador MPEG-2", "this FFmpeg build has no MPEG-2 encoder"); return false; }
    AVCodecContext* c = avcodec_alloc_context3(codec);
    c->width = W; c->height = H; c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->time_base = AVRational{1, info.fps}; c->framerate = AVRational{info.fps, 1};
    c->gop_size = 15; c->max_b_frames = 0;
    c->bit_rate = 60000000; c->rc_max_rate = 79000000; c->rc_buffer_size = 9781248;   // Main Profile @ High Level
    c->profile = 4; c->level = 4;
    c->flags |= AV_CODEC_FLAG_CLOSED_GOP;
    av_opt_set_int(c->priv_data, "sc_threshold", 1000000000, 0);   // no extra I frames on cuts: closed GOPs need it
    c->color_primaries = AVCOL_PRI_BT709; c->color_trc = AVCOL_TRC_BT709; c->colorspace = AVCOL_SPC_BT709;
    AVFrame* av = av_frame_alloc();
    av->format = c->pix_fmt; av->width = W; av->height = H;
    AVPacket* pkt = av_packet_alloc();
    SwsContext* sws = nullptr;
    std::ofstream es(m2v, std::ios::binary);
    bool ok = avcodec_open2(c, codec, nullptr) >= 0 && av_frame_get_buffer(av, 0) >= 0 && es.good();
    auto drain = [&]() {
        while (avcodec_receive_packet(c, pkt) >= 0) { es.write((const char*)pkt->data, pkt->size); av_packet_unref(pkt); }
    };
    PlayerFrame f;
    for (int64_t n = 0; n < info.frames && ok; ++n) {
        if (ctx.Cancelled()) { err = "cancelled"; ok = false; break; }
        if (!player.DecodeFrame(n, 0, f, err)) { ok = false; break; }
        if (!sws) {
            sws = sws_getContext(f.w, f.h, AV_PIX_FMT_RGBA, ow, oh, AV_PIX_FMT_YUV420P, SWS_BICUBIC, nullptr, nullptr, nullptr);
            if (!sws) { ok = false; break; }
            sws_setColorspaceDetails(sws, sws_getCoefficients(SWS_CS_ITU709), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
        }
        if (av_frame_make_writable(av) < 0) { ok = false; break; }
        const int x0 = ((W - ow) / 2) & ~1, y0 = ((H - oh) / 2) & ~1;
        for (int y = 0; y < H; ++y) std::memset(av->data[0] + (size_t)y * av->linesize[0], 16, W);
        for (int y = 0; y < H / 2; ++y) { std::memset(av->data[1] + (size_t)y * av->linesize[1], 128, W / 2); std::memset(av->data[2] + (size_t)y * av->linesize[2], 128, W / 2); }
        uint8_t* dst[4] = {av->data[0] + (size_t)y0 * av->linesize[0] + x0, av->data[1] + (size_t)(y0 / 2) * av->linesize[1] + x0 / 2,
                           av->data[2] + (size_t)(y0 / 2) * av->linesize[2] + x0 / 2, nullptr};
        const uint8_t* src[1] = {f.rgba.data()};
        const int stride[1] = {f.w * 4};
        sws_scale(sws, src, stride, 0, f.h, dst, av->linesize);
        av->pts = n;
        if (avcodec_send_frame(c, av) < 0) { ok = false; break; }
        drain();
        ctx.Progress(0.7 * (double)(n + 1) / (double)info.frames);
    }
    if (ok) { avcodec_send_frame(c, nullptr); drain(); }
    ok = ok && es.good();
    es.close();
    if (sws) sws_freeContext(sws);
    av_packet_free(&pkt); av_frame_free(&av); avcodec_free_context(&c);
    if (!ok) { if (err.empty()) err = tr("falló la codificación MPEG-2", "MPEG-2 encoding failed"); return false; }

    // ---- wrap the elementary stream and the sound in Interop MXF ----
    if (!WrapMpeg2Mxf(m2v, picMxf, info.fps, ctx, err)) return false;
    ctx.Progress(0.8);
    const bool sound = in.channels > 0;
    if (sound) {
        const int hz = in.soundRate;
        const size_t spf = (size_t)(hz / info.fps);
        ASDCP::PCM::AudioDescriptor ad{};
        ad.EditRate = ASDCP::Rational(info.fps, 1);
        ad.AudioSamplingRate = ASDCP::Rational(hz, 1);
        ad.Locked = 0;
        ad.ChannelCount = (ui32_t)in.channels;
        ad.QuantizationBits = 24;
        ad.BlockAlign = (ui32_t)in.channels * 3;
        ad.AvgBps = (ui32_t)hz * ad.BlockAlign;
        ad.LinkedTrackID = 2;
        ad.ChannelFormat = ASDCP::PCM::CF_NONE;
        ASDCP::PCM::MXFWriter w;
        ASDCP::WriterInfo wi;
        InteropWriterInfo(wi);
        if (ASDCP_FAILURE(w.OpenWrite(WideToUtf8(sndMxf), wi, ad))) { err = tr("no se puede escribir el MXF de sonido", "cannot write the sound MXF"); return false; }
        ASDCP::PCM::FrameBuffer fb((ui32_t)(spf * ad.BlockAlign));
        std::vector<int32_t> pcm;
        for (int64_t n = 0; n < info.frames; ++n) {
            if (ctx.Cancelled()) { err = "cancelled"; return false; }
            if (!clip.ReadSound(n, in.channels, pcm, err)) return false;
            pcm.resize(spf * (size_t)in.channels, 0);
            byte_t* o = fb.Data();
            for (const int32_t v : pcm) { *o++ = (byte_t)(v >> 8); *o++ = (byte_t)(v >> 16); *o++ = (byte_t)(v >> 24); }
            fb.Size((ui32_t)(spf * ad.BlockAlign));
            if (ASDCP_FAILURE(w.WriteFrame(fb))) { err = tr("no se puede escribir el sonido", "cannot write the sound"); return false; }
        }
        if (ASDCP_FAILURE(w.Finalize())) { err = tr("no se puede finalizar el MXF de sonido", "cannot finalize the sound MXF"); return false; }
    }
    AssembleOptions o;
    o.settings.folder = outFolder;
    o.settings.title = title;
    o.settings.interop = true;
    o.reels.push_back({picMxf, sound ? sndMxf : std::wstring(), std::wstring()});
    return AssembleDcp(o, ctx, err);
}

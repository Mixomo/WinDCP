#include "ts_timeline.h"

#include "i18n.h"
#include "util.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

namespace {

// A clock that goes back more than this, or forward more than that, has been restarted.
constexpr double kBack = 1.0, kAhead = 10.0;

std::shared_ptr<const TsTimeline> Scan(const std::string& path) {
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) return nullptr;
    if (avformat_find_stream_info(fmt, nullptr) < 0) { avformat_close_input(&fmt); return nullptr; }
    auto t = std::make_shared<TsTimeline>();
    t->segments.push_back({});
    std::map<int, double> last;            // stream -> last time, restarts joined
    double shift = 0.0, previous = 0.0, start = 0.0, end = 0.0;
    bool any = false, fresh = true;
    // The pictures are counted too: a program stream stamps only some packets and a raw stream none, so the length
    // worked out from the stamps comes out short, or is not known at all.
    const int video = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    double frameLength = 0.0;
    if (video >= 0) {
        AVRational r = fmt->streams[video]->avg_frame_rate;
        if (r.num <= 0 || r.den <= 0) r = fmt->streams[video]->r_frame_rate;
        frameLength = r.num > 0 && r.den > 0 ? av_q2d(av_inv_q(r)) : 0.04;
    }
    int64_t pictures = 0;
    AVPacket* pkt = av_packet_alloc();
    while (av_read_frame(fmt, pkt) >= 0) {
        const AVStream* st = fmt->streams[pkt->stream_index];
        const AVMediaType type = st->codecpar->codec_type;
        const int64_t ts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
        if (pkt->stream_index == video) ++pictures;
        if ((type == AVMEDIA_TYPE_VIDEO || type == AVMEDIA_TYPE_AUDIO) && ts != AV_NOPTS_VALUE) {
            const double tb = av_q2d(st->time_base), raw = ts * tb;
            double at = raw + shift;
            const auto seen = last.find(pkt->stream_index);
            bool late = false;             // a packet of the stretch before, interleaved after the restart
            if (seen != last.end() && (at < seen->second - kBack || at > seen->second + kAhead)) {
                const double before = raw + previous;
                if (t->segments.size() > 1 && before >= seen->second - kBack && before <= seen->second + kAhead) {
                    late = true;
                    at = before;
                } else {
                    previous = shift;
                    shift = end - raw;
                    at = end;
                    t->segments.push_back({pkt->pos >= 0 ? pkt->pos : t->segments.back().pos, shift, raw, raw});
                    fresh = false;
                }
            }
            if (!late) {
                TsTimeline::Segment& s = t->segments.back();
                if (fresh) { s.rawFrom = s.rawTo = raw; fresh = false; }
                s.rawFrom = std::min(s.rawFrom, raw);
                s.rawTo = std::max(s.rawTo, raw);
            }
            last[pkt->stream_index] = at;
            if (!any) { start = at; any = true; }
            start = std::min(start, at);
            end = std::max(end, at + (pkt->duration > 0 ? pkt->duration * tb : 0.04));
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    t->duration = any ? end - start : 0.0;
    const double counted = pictures * frameLength;
    // two field pictures a frame would count double: the count only completes what the stamps say
    if (counted > t->duration && (t->duration <= 0.0 || counted < t->duration * 1.2 + 1.0)) t->duration = counted;
    // sound that runs a few milliseconds past the last picture (encoder padding) is not one more picture
    if (counted > 1.0 && t->duration > counted && t->duration - counted < 0.1) t->duration = counted;
    if (t->duration <= 0.0) return nullptr;
    if (t->segments.size() > 1) LogLine(std::string(tr("El reloj del archivo se reinicia ", "The clock of the file restarts ")) + std::to_string(t->segments.size() - 1) +
            tr(" vez/veces; los tramos se unen: ", " time(s); the stretches are joined: ") + path);
    return t;
}

} // namespace

void TsTimeline::Apply(const AVFormatContext* fmt, AVPacket* pkt, size_t& current) const {
    if (segments.size() < 2) return;
    if (pkt->pos >= 0) {
        current = 0;
        while (current + 1 < segments.size() && segments[current + 1].pos <= pkt->pos) ++current;
    }
    current = std::min(current, segments.size() - 1);
    const double tb = av_q2d(fmt->streams[pkt->stream_index]->time_base);
    const int64_t ts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
    size_t use = current;
    if (use > 0 && ts != AV_NOPTS_VALUE) {
        const double raw = ts * tb;
        const Segment& now = segments[use], &before = segments[use - 1];
        if ((raw < now.rawFrom - kBack || raw > now.rawTo + kBack) && raw >= before.rawFrom - kBack && raw <= before.rawTo + kBack) --use;
    }
    const int64_t move = (int64_t)std::llround(segments[use].shift / tb);
    if (pkt->pts != AV_NOPTS_VALUE) pkt->pts += move;
    if (pkt->dts != AV_NOPTS_VALUE) pkt->dts += move;
}

std::shared_ptr<const TsTimeline> TimelineOf(const std::string& path, const AVFormatContext* fmt) {
    const char* kind = fmt && fmt->iformat && fmt->iformat->name ? fmt->iformat->name : "";
    bool wanted = false;
    for (const char* k : {"mpegts", "mpeg", "mpegvideo", "h264", "hevc", "m4v", "av1", "obu"}) wanted |= std::strcmp(kind, k) == 0;
    if (!wanted) return nullptr;
    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const TsTimeline>> cache;
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(Utf8ToWide(path).c_str(), GetFileExInfoStandard, &fa)) return nullptr;
    const std::string key = path + "|" + std::to_string(fa.nFileSizeHigh) + "|" + std::to_string(fa.nFileSizeLow) + "|" +
                            std::to_string(fa.ftLastWriteTime.dwHighDateTime) + "|" + std::to_string(fa.ftLastWriteTime.dwLowDateTime);
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    return cache[key] = Scan(path);
}

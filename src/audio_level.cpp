#include "audio_level.h"
#include "i18n.h"
#include "media_source.h"
#include "util.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace {

constexpr int kRate = 48000;                 // the measurement is made at this rate
constexpr size_t kBlock = 4800;              // 100 ms
constexpr double kFull = 2147483648.0;

struct Biquad {
    double z1 = 0, z2 = 0;
    double Run(double in, double b1, double b2, double b0, double a1, double a2) {
        const double out = b0 * in + z1;
        z1 = b1 * in - a1 * out + z2;
        z2 = b2 * in - a2 * out;
        return out;
    }
};

// ITU-R BS.1770 K weighting at 48 kHz.
struct KFilter {
    Biquad shelf, high;
    double Run(double x) {
        x = shelf.Run(x, -2.69169618940638, 1.19839281085285, 1.53512485958697, -1.69065929318241, 0.73248077421585);
        return high.Run(x, -2.0, 1.0, 1.0, -1.99004745483398, 0.99007225036621);
    }
};

double Lufs(double power) { return power > 1e-20 ? -0.691 + 10.0 * std::log10(power) : -200.0; }
double Db(double peak) { return peak > 1e-10 ? 20.0 * std::log10(peak) : -200.0; }

// Mean of the values of `power` around every block, `radius` blocks to each side.
std::vector<double> Window(const std::vector<double>& power, int radius) {
    const int n = (int)power.size();
    std::vector<double> sum((size_t)n + 1, 0.0), out((size_t)n, 0.0);
    for (int i = 0; i < n; ++i) sum[(size_t)i + 1] = sum[(size_t)i] + power[(size_t)i];
    for (int i = 0; i < n; ++i) {
        const int a = std::max(0, i - radius), b = std::min(n, i + radius + 1);
        out[(size_t)i] = (sum[(size_t)b] - sum[(size_t)a]) / (double)(b - a);
    }
    return out;
}

// Integrated loudness with the gates of BS.1770-4 (400 ms blocks every 100 ms).
double Integrated(const std::vector<double>& power) {
    std::vector<double> blocks;
    for (size_t i = 0; i + 4 <= power.size(); ++i) blocks.push_back((power[i] + power[i + 1] + power[i + 2] + power[i + 3]) / 4.0);
    if (blocks.empty()) for (double p : power) blocks.push_back(p);
    double sum = 0;
    size_t n = 0;
    for (double p : blocks) if (Lufs(p) > -70.0) { sum += p; ++n; }
    if (!n) return -200.0;
    const double gate = Lufs(sum / (double)n) - 10.0;
    sum = 0; n = 0;
    for (double p : blocks) if (Lufs(p) > -70.0 && Lufs(p) > gate) { sum += p; ++n; }
    return n ? Lufs(sum / (double)n) : -200.0;
}

double Range(const std::vector<double>& shortTerm, double reference) {
    std::vector<double> v;
    for (double p : shortTerm) if (Lufs(p) > std::max(-60.0, reference - 30.0)) v.push_back(Lufs(p));
    if (v.size() < 2) return 0.0;
    std::sort(v.begin(), v.end());
    return v[(size_t)(0.95 * (double)(v.size() - 1))] - v[(size_t)(0.10 * (double)(v.size() - 1))];
}

// The levelling gain in dB of every block, from the loudness around it.
std::vector<double> Curve(const std::vector<double>& power, int strength) {
    const double tolerance = strength == 1 ? 6.0 : (strength == 3 ? 2.0 : 4.0);
    const double ratio = strength == 1 ? 0.4 : (strength == 3 ? 0.75 : 0.6);
    const double limit = strength == 1 ? 9.0 : (strength == 3 ? 15.0 : 12.0);
    const std::vector<double> st = Window(power, 15);   // 3 s, centred
    const double ref = Integrated(power);
    std::vector<double> g(power.size(), 0.0);
    if (ref <= -150.0) return g;
    const double floor = std::max(-60.0, ref - 30.0);   // room tone and noise below this are not raised
    for (size_t i = 0; i < power.size(); ++i) {
        const double l = Lufs(st[i]), d = l - ref;
        if (d > tolerance) g[i] = -std::min(limit, (d - tolerance) * ratio);
        else if (d < -tolerance) g[i] = std::min(limit, (-d - tolerance) * ratio) * std::clamp((l - floor) / 10.0, 0.0, 1.0);
    }
    // two passes of a 1.5 s mean: the level moves without steps, and starts moving before the change arrives
    for (int pass = 0; pass < 2; ++pass) g = Window(g, 7);
    return g;
}

// Lowers the gain where a peak would pass the ceiling, easing in and out around the place.
void Limit(std::vector<double>& g, const std::vector<double>& peak, double ceilingDb) {
    const int n = (int)g.size();
    std::vector<double> need((size_t)n, 0.0), low((size_t)n, 0.0);
    for (int i = 0; i < n; ++i) need[(size_t)i] = std::min(0.0, ceilingDb - (Db(peak[(size_t)i]) + g[(size_t)i]));
    for (int i = 0; i < n; ++i) {
        double m = 0.0;
        for (int k = std::max(0, i - 4); k <= std::min(n - 1, i + 4); ++k) m = std::min(m, need[(size_t)k]);
        low[(size_t)i] = m;
    }
    low = Window(low, 3);   // the minimum is wider than the mean, so every peak still gets all it needs
    for (int i = 0; i < n; ++i) g[(size_t)i] += low[(size_t)i];
}

} // namespace

void LevelEnvelope::Apply(int32_t* samples, size_t frames, int64_t first, int rate) const {
    const size_t blocks = channels ? gain.size() / (size_t)channels : 0;
    if (!blocks) return;
    const double perBlock = kStep * rate;
    for (size_t i = 0; i < frames; ++i) {
        const double x = std::max(0.0, (double)(first + (int64_t)i) / perBlock - 0.5);   // between block centres
        const size_t a = std::min(blocks - 1, (size_t)x), b = std::min(blocks - 1, a + 1);
        const float f = (float)std::min(1.0, x - (double)a);
        for (int c = 0; c < channels; ++c) {
            const float g = gain[a * channels + c] + (gain[b * channels + c] - gain[a * channels + c]) * f;
            const double v = (double)samples[i * channels + c] * g;
            samples[i * channels + c] = (int32_t)std::clamp(v, -kFull, kFull - 1.0);
        }
    }
}

std::shared_ptr<const LevelEnvelope> BuildLevelEnvelope(const std::string& path, int stream, int bus, const LevelOptions& o, LevelReport* report,
                                                        std::string& err, const std::atomic<bool>* cancel, std::atomic<int>* percent) {
    MediaSource src;
    src.SetAudioStream(stream);
    src.SetAudioBus(bus);
    src.SetSourcePick(o.pick);
    src.SetAudioOnly(true);
    if (!src.Open(path, err)) return nullptr;
    if (!src.HasAudio()) { err = tr("el archivo no tiene audio", "the file has no audio"); return nullptr; }
    const double duration = src.DurationSeconds();
    if (duration <= 0.0 || duration > 12 * 3600.0) { err = tr("se desconoce la duración del archivo", "the length of the file is unknown"); return nullptr; }
    const int ch = src.AudioBus();
    const size_t blocks = (size_t)std::ceil(duration / LevelEnvelope::kStep);
    // per block and channel: weighted power and sample peak
    std::vector<std::vector<double>> power((size_t)ch, std::vector<double>(blocks, 0.0)), peak = power;
    std::vector<KFilter> filter((size_t)ch);
    std::vector<int32_t> blk;
    for (size_t b = 0; b < blocks; ++b) {
        if (cancel && *cancel) { err = tr("medición cancelada", "measurement cancelled"); return nullptr; }
        src.ReadAudio(kBlock, blk);
        for (int c = 0; c < ch; ++c) {
            double sum = 0, hi = 0;
            for (size_t i = 0; i < kBlock; ++i) {
                const double v = (double)blk[i * ch + c] / kFull;
                const double k = filter[(size_t)c].Run(v);
                sum += k * k;
                hi = std::max(hi, std::fabs(v));
            }
            const double weight = c == 3 ? 0.0 : (c >= 4 ? 1.41 : 1.0);   // the LFE does not count, the surrounds weigh more
            power[(size_t)c][b] = weight * sum / (double)kBlock;
            peak[(size_t)c][b] = hi;
        }
        if (percent && b % 64 == 0) *percent = (int)(100 * b / blocks);
    }

    std::vector<double> total(blocks, 0.0), top(blocks, 0.0);
    for (int c = 0; c < ch; ++c)
        for (size_t b = 0; b < blocks; ++b) { total[b] += power[(size_t)c][b]; top[b] = std::max(top[b], peak[(size_t)c][b]); }

    const std::vector<double> linked = Curve(total, o.strength);
    std::vector<std::vector<double>> g((size_t)ch, linked);
    if (o.perChannel)
        for (int c = 0; c < ch; ++c)
            if (c != 3) g[(size_t)c] = Curve(power[(size_t)c], o.strength);   // the LFE follows the sum

    // one overall gain for all the channels (their balance stays), so that the result lands on the target
    auto levelled = [&] {
        std::vector<double> out(blocks, 0.0);
        for (int c = 0; c < ch; ++c)
            for (size_t b = 0; b < blocks; ++b) out[b] += power[(size_t)c][b] * std::pow(10.0, g[(size_t)c][b] / 10.0);
        return out;
    };
    double boost = 0, cut = 0;
    for (int c = 0; c < ch; ++c)
        for (double v : g[(size_t)c]) { boost = std::max(boost, v); cut = std::min(cut, v); }
    const double mid = Integrated(levelled());
    const double target = o.targetLufs >= kKeepLoudness ? Integrated(total) : o.targetLufs;
    const double makeup = mid > -150.0 ? std::clamp(target - mid, -30.0, 30.0) : 0.0;
    for (auto& curve : g) for (double& v : curve) v += makeup;
    if (o.perChannel) for (int c = 0; c < ch; ++c) Limit(g[(size_t)c], peak[(size_t)c], o.ceilingDb);
    else {
        Limit(g[0], top, o.ceilingDb);
        for (int c = 1; c < ch; ++c) g[(size_t)c] = g[0];
    }

    auto env = std::make_shared<LevelEnvelope>();
    env->channels = ch;
    env->gain.resize(blocks * (size_t)ch);
    for (size_t b = 0; b < blocks; ++b)
        for (int c = 0; c < ch; ++c) env->gain[b * ch + c] = (float)std::pow(10.0, g[(size_t)c][b] / 20.0);

    if (report) {
        const std::vector<double> after = levelled(), stBefore = Window(total, 15), stAfter = Window(after, 15);
        report->seconds = duration;
        report->lufsBefore = Integrated(total);
        report->lufsAfter = Integrated(after);
        report->rangeBefore = Range(stBefore, report->lufsBefore);
        report->rangeAfter = Range(stAfter, report->lufsAfter);
        double p0 = 0, p1 = 0;
        for (int c = 0; c < ch; ++c)
            for (size_t b = 0; b < blocks; ++b) {
                p0 = std::max(p0, peak[(size_t)c][b]);
                p1 = std::max(p1, peak[(size_t)c][b] * std::pow(10.0, g[(size_t)c][b] / 20.0));
            }
        report->peakBefore = Db(p0);
        report->peakAfter = Db(p1);
        report->maxBoostDb = boost;
        report->maxCutDb = -cut;
        report->overallGainDb = makeup;
        const size_t step = blocks / 600 + 1;
        report->curveBefore.clear();
        report->curveAfter.clear();
        for (size_t b = 0; b < blocks; b += step) {
            report->curveBefore.push_back((float)std::max(-60.0, Lufs(stBefore[b])));
            report->curveAfter.push_back((float)std::max(-60.0, Lufs(stAfter[b])));
        }
    }
    if (percent) *percent = 100;
    return env;
}

namespace {
struct Measured { std::shared_ptr<const LevelEnvelope> env; LevelReport report; };
std::mutex g_cacheMutex;   // held only to look up and to store, never while measuring
std::map<std::string, Measured> g_cache;

std::string CacheKey(const std::string& path, int stream, int bus, const LevelOptions& o) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    GetFileAttributesExW(Utf8ToWide(path).c_str(), GetFileExInfoStandard, &fa);
    std::string key = path + "|" + std::to_string(stream) + "|" + std::to_string(bus) + "|" + std::to_string(o.strength) + (o.perChannel ? "c" : "s") + "|" +
                      std::to_string(o.targetLufs) + "|" + std::to_string(o.ceilingDb) + "|" + std::to_string(fa.ftLastWriteTime.dwLowDateTime) + "|" +
                      std::to_string(fa.nFileSizeLow);
    for (int i : o.pick) key += "," + std::to_string(i);
    return key;
}
} // namespace

std::shared_ptr<const LevelEnvelope> CachedLevelEnvelope(const std::string& path, int stream, int bus, const LevelOptions& o, std::string& err,
                                                         const std::function<void()>& log, const std::atomic<bool>* cancel, std::atomic<int>* percent) {
    const std::string key = CacheKey(path, stream, bus, o);
    {
        std::lock_guard<std::mutex> lock(g_cacheMutex);
        const auto it = g_cache.find(key);
        if (it != g_cache.end()) return it->second.env;
    }
    if (log) log();
    Measured m;
    m.env = BuildLevelEnvelope(path, stream, bus, o, &m.report, err, cancel, percent);
    if (!m.env) return nullptr;
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    if (g_cache.size() >= 16) g_cache.clear();
    return g_cache.emplace(key, std::move(m)).first->second.env;
}

bool CachedLevelReport(const std::string& path, int stream, int bus, const LevelOptions& o, LevelReport& out) {
    const std::string key = CacheKey(path, stream, bus, o);
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    const auto it = g_cache.find(key);
    if (it == g_cache.end()) return false;
    out = it->second.report;
    return true;
}

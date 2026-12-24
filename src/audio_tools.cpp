#include "i18n.h"
#include "audio_tools.h"
#include "freesurround_decoder.h"
#include "audio_level.h"
#include "util.h"

#include <algorithm>
#include <cstring>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>

namespace {

constexpr double kFull = 2147483648.0;   // S32 full scale

double Run(double in, const double b[3], const double a[3], double& z1, double& z2) {
    const double out = b[0] * in + z1;
    z1 = b[1] * in - a[1] * out + z2;
    z2 = b[2] * in - a[2] * out;
    return out;
}

int32_t ClampS32(double v) {
    if (v > 2147483647.0) return 2147483647;
    if (v < -2147483648.0) return INT32_MIN;
    return (int32_t)std::llround(v);
}

} // namespace

LoudnessMeter::LoudnessMeter() = default;

// The K-weighting filters of BS.1770-4 for another sample rate (the same design that gives the published 48 kHz numbers).
void LoudnessMeter::SetRate(int rate) {
    m_rate = rate;
    if (rate == 48000) return;
    m_block = (size_t)rate / 10;
    {
        const double f0 = 1681.974450955533, q = 0.7071752369554196, k = std::tan(3.14159265358979323846 * f0 / rate);
        const double vh = std::pow(10.0, 3.999843853973347 / 20.0), vb = std::pow(vh, 0.4996667741545416), a0 = 1.0 + k / q + k * k;
        const double b[3] = {(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0};
        const double d[3] = {1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0};
        for (int i = 0; i < 3; ++i) { m_k[0][i] = b[i]; m_k[1][i] = d[i]; }
    }
    {
        const double f0 = 38.13547087602444, q = 0.5003270373238773, k = std::tan(3.14159265358979323846 * f0 / rate);
        const double a0 = 1.0 + k / q + k * k;
        m_k[3][1] = 2.0 * (k * k - 1.0) / a0;
        m_k[3][2] = (1.0 - k / q + k * k) / a0;
    }
}

void LoudnessMeter::EnableLeqM() {
    // ISO 21727 M weighting (CCIR 468 shape, 0 dB at 2 kHz)
    static const double hz[] = {31, 63, 100, 200, 400, 800, 1000, 2000, 3150, 4000, 5000, 6300, 7100, 8000, 9000, 10000, 12500, 14000, 16000, 20000, 31500};
    static const double db[] = {-35.5, -29.5, -25.4, -19.4, -13.4, -7.5, -5.6, 0.0, 3.4, 4.9, 6.1, 6.6, 6.4, 5.8, 4.5, 2.5, -5.6, -10.9, -17.3, -27.8, -48.3};
    constexpr int n = (int)(sizeof(hz) / sizeof(hz[0])), bins = 4096;
    const size_t taps = m_rate > 48000 ? 511 : 255;
    const int mid = (int)taps / 2;
    auto gain = [&](double f) {   // straight lines in dB against log frequency
        f = std::max(f, 5.0);
        int i = 0;
        while (i < n - 2 && f > hz[i + 1]) ++i;
        const double t = std::log(f / hz[i]) / std::log(hz[i + 1] / hz[i]);
        return std::pow(10.0, (db[i] + t * (db[i + 1] - db[i])) / 20.0);
    };
    std::vector<double> amp((size_t)bins);
    for (int k = 0; k < bins; ++k) amp[(size_t)k] = gain((k + 0.5) * (m_rate / 2.0) / bins);
    m_fir.assign(taps, 0.0);
    for (int t = 0; t <= mid; ++t) {   // linear phase, frequency sampling, Hamming window
        double v = 0;
        for (int k = 0; k < bins; ++k) v += amp[(size_t)k] * std::cos(3.14159265358979323846 * (k + 0.5) / bins * t);
        v = v / bins * (0.54 + 0.46 * std::cos(3.14159265358979323846 * t / (mid + 1)));
        m_fir[(size_t)(mid + t)] = m_fir[(size_t)(mid - t)] = v;
    }
    for (auto& l : m_line) l.assign(taps * 2, 0.0);
}

void LoudnessMeter::AddLeqM(const int32_t* x) {
    static const double surround = 0.7079457843841379;   // -3 dB
    const size_t taps = m_fir.size();
    for (int c = 0; c < 6; ++c) {
        double* line = m_line[c].data();
        line[m_lineAt] = line[m_lineAt + taps] = x[c] / kFull * (c >= 4 ? surround : 1.0);
        const double* from = line + m_lineAt + 1;
        double y = 0;
        for (size_t k = 0; k < taps; ++k) y += from[k] * m_fir[k];
        m_mAcc += y * y;
    }
    m_lineAt = (m_lineAt + 1) % taps;
    const size_t block = (size_t)m_rate * 3 / 4;
    if (++m_mInBlock == block) { m_mBlocks.push_back(m_mAcc / (double)block); m_mAcc = 0; m_mInBlock = 0; }
}

// dB of a mean power: a full scale sine is 105 dB, so -20 dBFS is 85 dB.
static double CinemaDb(double power) { return power > 0 ? 10.0 * std::log10(power) + 108.010299957 : -200.0; }

double LoudnessMeter::LeqM() const {
    const double block = m_rate * 0.75;
    double sum = m_mAcc, count = (double)m_mInBlock;
    for (double p : m_mBlocks) { sum += p * block; count += block; }
    return count > 0 ? CinemaDb(sum / count) : -200.0;
}

double LoudnessMeter::LeqM10Metric(double* peak10) const {
    constexpr size_t window = 800;   // 10 minutes of 750 ms blocks
    double sum = 0, excess = 0, top = -200.0;
    for (size_t i = 0; i < m_mBlocks.size(); ++i) {
        sum += m_mBlocks[i];
        if (i >= window) sum -= m_mBlocks[i - window];
        const double v = CinemaDb(sum / (double)std::min(i + 1, window));
        top = std::max(top, v);
        excess += std::max(0.0, v - 80.0);
    }
    if (peak10) *peak10 = top;
    return m_mBlocks.empty() ? 0.0 : excess / ((double)m_mBlocks.size() * 0.75 / 60.0);
}

void LoudnessMeter::Add(const int32_t* x, size_t frames) {
    // BS.1770-4 K-weighting: high shelf, then the RLB high-pass.
    const double (&b1)[3] = m_k[0];
    const double (&a1)[3] = m_k[1];
    const double (&b2)[3] = m_k[2];
    const double (&a2)[3] = m_k[3];
    static const double weight[6] = {1.0, 1.0, 1.0, 0.0, 1.41253754462275, 1.41253754462275};   // L R C LFE Ls Rs
    for (size_t f = 0; f < frames; ++f) {
        if (!m_fir.empty()) AddLeqM(x + f * 6);
        for (int c = 0; c < 6; ++c) {
            const double v = x[f * 6 + (size_t)c] / kFull;
            m_peak[c] = std::max(m_peak[c], std::fabs(v));
            {   // true peak: the three points between samples, by a windowed sinc of 12 taps
                static const auto taps = [] {
                    std::array<std::array<double, 12>, 3> t{};
                    for (int p = 0; p < 3; ++p)
                        for (int k = 0; k < 12; ++k) {
                            const double x = 3.14159265358979 * ((double)(k - 5) - (p + 1) / 4.0);
                            t[(size_t)p][(size_t)k] = std::sin(x) / x * (0.5 + 0.5 * std::cos(x / 6.5));
                        }
                    return t;
                }();
                double* h = m_hist[c];
                std::memmove(h, h + 1, 11 * sizeof(double));
                h[11] = v;
                m_truePeak = std::max(m_truePeak, std::fabs(v));
                if (std::fabs(v) * 2.0 > m_truePeak)
                    for (const auto& ph : taps) {
                        double s = 0;
                        for (int k = 0; k < 12; ++k) s += h[k] * ph[(size_t)k];
                        m_truePeak = std::max(m_truePeak, std::fabs(s));
                    }
            }
            if (weight[c] == 0.0) continue;
            const double y = Run(Run(v, b1, a1, m_s1[c].z1, m_s1[c].z2), b2, a2, m_s2[c].z1, m_s2[c].z2);
            m_acc[c] += y * y;
        }
        if (++m_inBlock == m_block) {   // 100 ms
            double p = 0;
            for (int c = 0; c < 6; ++c) { p += weight[c] * m_acc[c] / (double)m_block; m_acc[c] = 0; }
            m_sub.push_back(p);
            m_inBlock = 0;
        }
    }
}

double LoudnessMeter::IntegratedLufs() const {
    if (m_sub.size() < 4) return -200.0;
    std::vector<double> z;   // 400 ms blocks, 75 % overlap
    for (size_t i = 0; i + 4 <= m_sub.size(); ++i) z.push_back((m_sub[i] + m_sub[i + 1] + m_sub[i + 2] + m_sub[i + 3]) / 4.0);
    auto lufs = [](double p) { return p > 0 ? -0.691 + 10.0 * std::log10(p) : -200.0; };
    double sum = 0;
    size_t n = 0;
    for (double p : z) if (lufs(p) > -70.0) { sum += p; ++n; }
    if (n == 0) return -200.0;
    const double gate = lufs(sum / (double)n) - 10.0;
    sum = 0;
    n = 0;
    for (double p : z) if (lufs(p) > -70.0 && lufs(p) > gate) { sum += p; ++n; }
    return n ? lufs(sum / (double)n) : -200.0;
}

double LoudnessMeter::LoudnessRangeLu() const {
    auto lufs = [](double p) { return p > 0 ? -0.691 + 10.0 * std::log10(p) : -200.0; };
    std::vector<double> power, level;   // 3 s windows every 100 ms
    for (size_t i = 0; i + 30 <= m_sub.size(); ++i) {
        double p = 0;
        for (size_t k = 0; k < 30; ++k) p += m_sub[i + k];
        p /= 30.0;
        if (lufs(p) > -70.0) power.push_back(p);
    }
    if (power.empty()) return 0.0;
    double sum = 0;
    for (double p : power) sum += p;
    const double gate = lufs(sum / (double)power.size()) - 20.0;
    for (double p : power) if (lufs(p) > gate) level.push_back(lufs(p));
    if (level.size() < 2) return 0.0;
    std::sort(level.begin(), level.end());
    auto at = [&](double q) { return level[(size_t)std::llround(q * (double)(level.size() - 1))]; };
    return at(0.95) - at(0.10);
}

double LoudnessMeter::TruePeakDb() const { return m_truePeak > 0 ? 20.0 * std::log10(m_truePeak) : -200.0; }

double LoudnessMeter::ChannelPeakDb(int c) const {
    return m_peak[c] > 0 ? 20.0 * std::log10(m_peak[c]) : -200.0;
}

double LoudnessMeter::PeakDb() const {
    double m = 0;
    for (int c = 0; c < 6; ++c) m = std::max(m, m_peak[c]);
    return m > 0 ? 20.0 * std::log10(m) : -200.0;
}

AudioFeeder::AudioFeeder(MediaSource& src, int spf, double startSec, const AudioOptions& o)
    : m_src(src), m_spf(spf), m_o(o), m_gain(std::pow(10.0, o.gainDb / 20.0)) {
    m_src.SetSourcePick(o.pick);
    m_meter.SetRate(src.AudioRate());
    bool heard = o.useMatrix;   // a source that is routed nowhere (the carrier of a lone stem) is not measured
    for (int k = 0; k < 8; ++k) heard |= o.map[k] >= 0;
    if (o.level > 0 && heard && src.HasAudio()) {
        std::string err;
        LevelOptions lo{o.level, o.levelPerChannel, o.levelTarget, o.levelCeiling};
        for (int k = 0; k < 8; ++k) lo.pick[k] = o.pick[k];
        m_level = CachedLevelEnvelope(src.Path(), src.AudioStreamIndex(), src.AudioBus(), lo, err,
                                      [&] { LogLine(tr("Normalizando: midiendo el sonido de ", "Levelling: measuring the sound of ") + src.Path()); });
        if (!m_level) LogLine(tr("Aviso: no se pudo normalizar ", "Warning: could not level ") + src.Path() + ": " + err);
    }
    const int64_t delay = (int64_t)std::llround(o.delayMs * src.AudioRate() / 1000.0);
    int64_t skip = (int64_t)std::llround(startSec * src.AudioRate());
    if (delay >= 0) m_silence = delay; else skip += -delay;
    std::vector<int32_t> tmp;
    while (skip > 0) {
        const size_t block = (size_t)std::min<int64_t>(skip, 48000);
        m_src.ReadAudio(block, tmp);
        m_read += (int64_t)block;
        skip -= (int64_t)block;
    }
}

// The main source, levelled when asked.
void AudioFeeder::Read(size_t frames, std::vector<int32_t>& out) {
    m_src.ReadAudio(frames, out);
    if (m_level) m_level->Apply(out.data(), frames, m_read, m_src.AudioRate());
    m_read += (int64_t)frames;
}

void AudioFeeder::Filter::Set(double hz, double rate, bool high) {
    const double k = std::tan(3.14159265358979323846 * hz / rate), q = 0.7071067811865476, a0 = 1.0 + k / q + k * k;
    b0 = (high ? 1.0 : k * k) / a0;
    b1 = (high ? -2.0 : 2.0 * k * k) / a0;
    b2 = b0;
    a1 = 2.0 * (k * k - 1.0) / a0;
    a2 = (1.0 - k / q + k * k) / a0;
}

double AudioFeeder::Filter::Run(double x) {
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
}

// The two filtered upmixers: left and right keep the source; the LFE is what both share under 120 Hz.
//   3 "bands": centre = the shared 150 Hz - 4 kHz (voices), surrounds = each side above 4.8 kHz.
//   4 "delayed surround": centre = the shared signal, surrounds = the difference under 7 kHz, 20 ms late (passive matrix).
AudioFeeder::~AudioFeeder() = default;

// FreeSurround (third_party/freesurround) takes blocks of N stereo frames and answers N frames that lag N/2 behind. The first
// N/2 are dropped so the sound stays in sync; more source than asked for is read to make up for them. The decoder keeps the
// full band in its speakers, so the LFE is a copy of what both sides share under 120 Hz, recorded 10 dB down: cinemas play
// that channel 10 dB louder.
void AudioFeeder::ReadFreeSurround(size_t frames, std::vector<int32_t>& blk) {
    const size_t ch = (size_t)m_src.AudioBus(), N = m_src.AudioRate() > 48000 ? 8192 : 4096;
    const channel_setup setup = ch == 8 ? cs_7point1 : cs_5point1;
    if (!m_fs) {
        m_fs = std::make_unique<freesurround_decoder>(setup, (unsigned)N);
        m_fsSkip = N / 2;
        m_lfeLow.Set(120, m_src.AudioRate(), false);
    }
    const size_t outs = freesurround_decoder::num_channels(setup);
    std::vector<int> to(outs, -1);   // bus position of every decoder output
    for (size_t o = 0; o < outs; ++o)
        switch (freesurround_decoder::channel_at(setup, (unsigned)o)) {
            case ci_front_left: to[o] = 0; break;
            case ci_front_right: to[o] = 1; break;
            case ci_front_center: to[o] = 2; break;
            case ci_lfe: to[o] = 3; break;
            case ci_back_left: to[o] = 4; break;
            case ci_back_right: to[o] = 5; break;
            case ci_side_center_left: to[o] = 6; break;    // 7.1 only
            case ci_side_center_right: to[o] = 7; break;
            default: break;
        }
    std::vector<int32_t> in;
    std::vector<float> stereo(2 * N);
    while (m_fsOut.size() < frames * ch) {
        Read(N, in);
        for (size_t i = 0; i < N; ++i) {
            stereo[2 * i] = (float)(in[i * ch] / 8388608.0);
            stereo[2 * i + 1] = (float)(in[i * ch + 1] / 8388608.0);
            m_fsBass.push_back(ClampS32(m_lfeLow.Run(((double)in[i * ch] + in[i * ch + 1]) * 0.5) * 0.31623));
        }
        const float* out = m_fs->decode(stereo.data());
        const size_t drop = std::min(m_fsSkip, N);
        m_fsSkip -= drop;
        for (size_t i = drop; i < N; ++i) {
            const size_t at = m_fsOut.size();
            m_fsOut.resize(at + ch, 0);
            for (size_t o = 0; o < outs; ++o)
                if (to[o] >= 0 && to[o] < (int)ch) m_fsOut[at + (size_t)to[o]] = ClampS32(out[i * outs + o] * 8388608.0);
            m_fsOut[at + 3] = m_fsBass[i - drop];
        }
        m_fsBass.erase(m_fsBass.begin(), m_fsBass.begin() + (std::ptrdiff_t)(N - drop));
    }
    blk.assign(m_fsOut.begin(), m_fsOut.begin() + (std::ptrdiff_t)(frames * ch));
    m_fsOut.erase(m_fsOut.begin(), m_fsOut.begin() + (std::ptrdiff_t)(frames * ch));
}

void AudioFeeder::UpmixLtRt(std::vector<int32_t>& blk) {
    const size_t ch = (size_t)m_src.AudioBus(), n = blk.size() / ch;
    if (!m_ltrt) m_ltrt = std::make_unique<LtRtDecoder>(m_src.AudioRate());
    for (size_t i = 0; i < n; ++i) {
        int32_t* f = &blk[i * ch];
        double l, r, c, s;
        m_ltrt->Process(f[0] / 8388608.0, f[1] / 8388608.0, l, r, c, s);
        f[0] = ClampS32(l * 8388608.0); f[1] = ClampS32(r * 8388608.0);
        f[2] = ClampS32(c * 8388608.0);
        f[3] = 0;
        const int32_t sur = ClampS32(s * 8388608.0);
        if (ch == 8) { f[6] = f[7] = sur; f[4] = f[5] = ClampS32(s * 0.7071 * 8388608.0); }
        else f[4] = f[5] = sur;
    }
}

void AudioFeeder::UpmixFiltered(std::vector<int32_t>& blk) {
    const size_t ch = (size_t)m_src.AudioBus(), n = blk.size() / ch;
    const double rate = m_src.AudioRate();
    if (!m_filtersSet) {
        m_filtersSet = true;
        m_cHigh.Set(150, rate, true); m_cLow.Set(4000, rate, false); m_lfeLow.Set(120, rate, false);
        m_lHigh.Set(4800, rate, true); m_rHigh.Set(4800, rate, true); m_sLow.Set(7000, rate, false);
        m_delay.assign((size_t)(rate * 0.020), 0.0);
    }
    for (size_t i = 0; i < n; ++i) {
        int32_t* f = &blk[i * ch];
        const double L = f[0], R = m_src.AudioChannels() == 1 ? (double)f[0] : (double)f[1];
        const double mid = (L + R) * 0.5;
        double ls, rs, centre;
        if (m_o.upmix == 3) {
            centre = m_cLow.Run(m_cHigh.Run(mid)) * 0.7071;
            ls = m_lHigh.Run(L) * 0.7071;
            rs = m_rHigh.Run(R) * 0.7071;
        } else {
            centre = mid * 0.7071;
            const double side = m_delay[m_delayAt];
            m_delay[m_delayAt] = m_sLow.Run((L - R) * 0.5);
            m_delayAt = (m_delayAt + 1) % m_delay.size();
            ls = side * 0.7071;
            rs = -ls;
        }
        f[0] = ClampS32(L); f[1] = ClampS32(R);
        f[2] = ClampS32(centre);
        f[3] = ClampS32(m_lfeLow.Run(mid) * 0.7071);
        if (ch == 8) {   // L R C LFE Lrs Rrs Lss Rss
            f[6] = ClampS32(ls);         f[7] = ClampS32(rs);
            f[4] = ClampS32(ls * 0.7071); f[5] = ClampS32(rs * 0.7071);
        } else {
            f[4] = ClampS32(ls); f[5] = ClampS32(rs);
        }
    }
}

// Matrix upmix of a stereo (or mono) bus to the surround channels: centre = L+R, surrounds = the difference signal (opposite
// signs), LFE = a 120 Hz low-pass of the sum. The front channels keep their level. It is not a decorrelating upmixer.
void AudioFeeder::Upmix(std::vector<int32_t>& blk) {
    const size_t ch = (size_t)m_src.AudioBus();
    const size_t n = blk.size() / ch;
    const double a = 1.0 - std::exp(-2.0 * 3.14159265358979 * 120.0 / m_src.AudioRate());
    for (size_t i = 0; i < n; ++i) {
        int32_t* f = &blk[i * ch];
        double L = f[0], R = f[1];
        if (m_src.AudioChannels() == 1) R = L;
        const double sum = (L + R) * 0.5, diff = (L - R) * 0.5;
        m_lfeState += a * (sum - m_lfeState);
        f[0] = ClampS32(L); f[1] = ClampS32(R);
        f[2] = ClampS32(sum * 0.7071);
        f[3] = ClampS32(m_lfeState * 0.7071);
        if (ch == 8) {   // L R C LFE Lrs Rrs Lss Rss
            f[6] = ClampS32(diff * 0.7071);  f[7] = ClampS32(-diff * 0.7071);
            f[4] = ClampS32(diff * 0.5);     f[5] = ClampS32(-diff * 0.5);
        } else {
            f[4] = ClampS32(diff * 0.7071);  f[5] = ClampS32(-diff * 0.7071);
        }
    }
}

bool AudioFeeder::AddStem(const std::string& path, int outChannel, double gainDb, double startSec, std::string& err) {
    Stem st;
    st.src.reset(new MediaSource);
    st.src->SetAudioOnly(true);
    st.src->SetAudioBus(6);
    st.src->SetAudioRate(m_src.AudioRate());
    if (!st.src->Open(path, err)) { err = path + ": " + err; return false; }
    if (!st.src->HasAudio()) { err = path + tr(": el archivo no tiene audio", ": the file has no audio"); return false; }
    st.outChannel = std::clamp(outChannel, 0, 15);
    st.srcChannel = st.src->AudioChannels() == 1 ? 2 : 0;   // a mono file is decoded to the centre of the 5.1 bus
    st.gain = std::pow(10.0, gainDb / 20.0);
    if (m_o.level > 0) {   // a stem keeps its average level, so the balance of the mix stays: only its swings are evened out
        std::string why;
        const LevelOptions lo{m_o.level, m_o.levelPerChannel, kKeepLoudness, m_o.levelCeiling};
        st.level = CachedLevelEnvelope(path, st.src->AudioStreamIndex(), 6, lo, why, [&] { LogLine(tr("Normalizando: midiendo ", "Levelling: measuring ") + path); });
        if (!st.level) LogLine(tr("Aviso: no se pudo normalizar ", "Warning: could not level ") + path + ": " + why);
    }
    const int64_t delay = (int64_t)std::llround(m_o.delayMs * m_src.AudioRate() / 1000.0);
    int64_t skip = (int64_t)std::llround(startSec * m_src.AudioRate());
    if (delay >= 0) st.silence = delay; else skip += -delay;
    std::vector<int32_t> tmp;
    while (skip > 0) {
        const size_t block = (size_t)std::min<int64_t>(skip, 48000);
        st.src->ReadAudio(block, tmp);
        st.read += (int64_t)block;
        skip -= (int64_t)block;
    }
    m_stems.push_back(std::move(st));
    return true;
}

void AudioFeeder::NextFrame(std::vector<int32_t>& out) {
    const size_t oc = (size_t)(m_o.outChannels >= 8 ? 8 : 6);      // channels of the programme (5.1 / 7.1)
    const size_t fc = std::max(oc, (size_t)m_o.fileChannels);      // channels of the file
    out.assign((size_t)m_spf * fc, 0);
    const size_t ch = (size_t)m_src.AudioBus();
    std::vector<int32_t> blk;
    for (int i = 0; i < m_spf; ++i) {
        if (m_silence > 0) { --m_silence; continue; }
        const size_t i0 = (size_t)m_pos;
        while (m_buf.size() / ch < i0 + 2) {
            if (m_o.upmix == 6 && m_src.AudioChannels() == 2) ReadFreeSurround(4800, blk);
            else Read(4800, blk);
            if (m_o.upmix == 1 && m_src.AudioChannels() <= 2) Upmix(blk);
            if ((m_o.upmix == 3 || m_o.upmix == 4) && m_src.AudioChannels() <= 2) UpmixFiltered(blk);
            if (m_o.upmix == 5 && m_src.AudioChannels() == 2) UpmixLtRt(blk);
            if (m_o.upmix == 2 && m_src.AudioChannels() == 2)   // mid-side, as DCP-o-matic: L - M, R - M, and M in the centre
                for (size_t k = 0; k + ch <= blk.size(); k += ch) {
                    const double l = blk[k], r = blk[k + 1], mid = (l + r) / 2.0;
                    blk[k] = ClampS32(l - mid); blk[k + 1] = ClampS32(r - mid); blk[k + 2] = ClampS32(mid);
                }
            m_buf.insert(m_buf.end(), blk.begin(), blk.end());
        }
        const double frac = m_pos - (double)i0;
        auto source = [&](size_t k) {
            const double a = m_buf[i0 * ch + k], b = m_buf[(i0 + 1) * ch + k];
            return frac == 0.0 ? a : a + (b - a) * frac;
        };
        for (size_t c = 0; c < oc; ++c) {
            double v = 0.0;
            if (m_o.useMatrix) {
                for (size_t k = 0; k < ch && k < 8; ++k)
                    if (m_o.matrix[c][k] > -99.0f) v += source(k) * std::pow(10.0, m_o.matrix[c][k] / 20.0);
            } else {
                if (m_o.map[c] < 0 || m_o.map[c] >= (int)ch) continue;
                v = source((size_t)m_o.map[c]);
            }
            // the rear surrounds of 7.1 sit at their DCP positions, past the HI / VI-N slots
            const size_t pos = c >= 6 && fc >= 12 ? c - 6 + (size_t)kDcpLrs : c;
            out[(size_t)i * fc + pos] = ClampS32(v * m_gain);
        }
        m_pos += m_o.ratio;
    }
    // Drop the source frames already consumed.
    const size_t used = (size_t)m_pos;
    if (used > 48000) {
        m_buf.erase(m_buf.begin(), m_buf.begin() + (std::ptrdiff_t)(used * ch));
        m_pos -= (double)used;
    }
    for (Stem& st : m_stems) {   // extra files, one per channel
        if ((size_t)st.outChannel >= fc) continue;
        std::vector<int32_t> blk2;
        for (int i = 0; i < m_spf; ++i) {
            if (st.silence > 0) { --st.silence; continue; }
            const size_t i0 = (size_t)st.pos;
            while (st.buf.size() / 6 < i0 + 2) {
                st.src->ReadAudio(4800, blk2);
                if (st.level) st.level->Apply(blk2.data(), 4800, st.read, st.src->AudioRate());
                st.read += 4800;
                st.buf.insert(st.buf.end(), blk2.begin(), blk2.end());
            }
            const double frac = st.pos - (double)i0;
            const double a2 = st.buf[i0 * 6 + (size_t)st.srcChannel], b2 = st.buf[(i0 + 1) * 6 + (size_t)st.srcChannel];
            const double v = frac == 0.0 ? a2 : a2 + (b2 - a2) * frac;
            int32_t& o2 = out[(size_t)i * fc + (size_t)st.outChannel];
            o2 = ClampS32((double)o2 + v * st.gain);
            st.pos += m_o.ratio;
        }
        const size_t used = (size_t)st.pos;
        if (used > 48000) { st.buf.erase(st.buf.begin(), st.buf.begin() + (std::ptrdiff_t)(used * 6)); st.pos -= (double)used; }
    }
    for (size_t c = 0; c < fc && c < 16; ++c) {   // post fader
        const bool muted = (m_o.muteMask >> c & 1) != 0;
        if (!muted && m_o.chanDb[c] == 0.0 && m_o.masterDb == 0.0) continue;
        const double g = muted || m_o.chanDb[c] <= -60.0 || m_o.masterDb <= -60.0 ? 0.0 : std::pow(10.0, (m_o.chanDb[c] + m_o.masterDb) / 20.0);
        for (int i = 0; i < m_spf; ++i) out[(size_t)i * fc + c] = ClampS32(out[(size_t)i * fc + c] * g);
    }
    if (fc == 6) {
        m_meter.Add(out.data(), (size_t)m_spf);
    } else {   // the loudness model is 5.1: L R C LFE Lss Rss
        m_six.resize((size_t)m_spf * 6);
        for (int i = 0; i < m_spf; ++i) for (int c = 0; c < 6; ++c) m_six[(size_t)i * 6 + c] = out[(size_t)i * fc + c];
        m_meter.Add(m_six.data(), (size_t)m_spf);
    }
}

bool AnalyzeAudio(const std::string& path, double target, std::string& report, std::string& err, std::vector<float>* peak, std::vector<float>* rms,
                  int stream, std::atomic<bool>* cancel, std::atomic<int>* percent) {
    MediaSource src;
    src.SetAudioStream(stream);
    src.SetAudioOnly(true);   // without it every picture of the file is decoded and kept in memory until the end
    if (!src.Open(path, err)) return false;
    if (!src.HasAudio()) { err = tr("el archivo no tiene audio", "the file has no audio"); return false; }
    LoudnessMeter meter;
    meter.EnableLeqM();
    std::vector<int32_t> blk;
    const double dur = src.DurationSeconds();
    const int64_t total = (int64_t)(dur * MediaSource::kAudioRate);
    for (int64_t done = 0; done < total; done += 48000) {
        const size_t n = (size_t)std::min<int64_t>(48000, total - done);
        if (cancel && *cancel) { err = tr("medición cancelada", "measurement cancelled"); return false; }
        src.ReadAudio(n, blk);
        meter.Add(blk.data(), n);
        if (percent) *percent = (int)(100 * done / total);
        if (peak && rms && !blk.empty()) {
            // slices long enough for the whole programme to fit in 600 points
            const size_t slice = (size_t)std::max<int64_t>(4800, total / 600 + 1), ch = blk.size() / std::max<size_t>(1, n);
            for (size_t at = 0; at < n; at += slice) {
                double hi = 0, sum = 0;
                const size_t end = std::min(n, at + slice);
                for (size_t i = at * ch; i < end * ch; ++i) {
                    const double v = std::fabs((double)blk[i]) / 2147483648.0;   // S32 samples
                    hi = std::max(hi, v);
                    sum += v * v;
                }
                peak->push_back((float)std::max(-60.0, 20.0 * std::log10(hi + 1e-9)));
                rms->push_back((float)std::max(-60.0, 10.0 * std::log10(sum / (double)std::max<size_t>(1, (end - at) * ch) + 1e-18)));
            }
        }
    }
    const double lufs = meter.IntegratedLufs();
    char b[512];
    std::snprintf(b, sizeof(b), tr("Audio: %s, %d canales %d Hz, %.1f s\nSonoridad integrada: %.1f LUFS\nRango de sonoridad: %.1f LU\nPico de muestra: %.1f dBFS\nPico real: %.1f dBTP", "Audio: %s, %d ch %d Hz, %.1f s\nIntegrated loudness: %.1f LUFS\nLoudness range: %.1f LU\nSample peak: %.1f dBFS\nTrue peak: %.1f dBTP"),
                  src.AudioCodecName().c_str(), src.AudioChannels(), src.AudioSampleRate(), dur, lufs, meter.LoudnessRangeLu(), meter.PeakDb(), meter.TruePeakDb());
    report = b;
    const double leqm = meter.LeqM();
    if (leqm > -150.0) {
        double top = 0;
        const double metric = meter.LeqM10Metric(&top);
        std::snprintf(b, sizeof(b), tr("\nSonoridad de cine: %.1f dB Leq(m)", "\nCinema loudness: %.1f dB Leq(m)"), leqm);
        report += b;
        if (top > -150.0) {
            std::snprintf(b, sizeof(b), tr("\nLeq(m10) máximo: %.1f dB; métrica ISDCF Doc 11: %.0f", "\nHighest Leq(m10): %.1f dB; ISDCF Doc 11 metric: %.0f"), top, metric);
            report += b;
        }
    }
    if (lufs > -150.0) {
        const double gain = target - lufs;
        std::snprintf(b, sizeof(b), tr("\nGanancia para llegar a %.1f LUFS: %+.1f dB (el pico sería %.1f dBFS%s)", "\nGain to reach %.1f LUFS: %+.1f dB (peak would be %.1f dBFS%s)"), target, gain,
                      meter.PeakDb() + gain, meter.PeakDb() + gain > -1.0 ? tr(" - riesgo de saturación", " - risk of clipping") : "");
        report += b;
    }
    return true;
}


bool ComputeWaveform(const std::string& path, int stream, int buckets, std::vector<float>& peaks, double& duration,
                     std::atomic<int>& percent, std::atomic<bool>& cancel, std::string& err) {
    MediaSource src;
    src.SetAudioStream(stream);
    src.SetAudioOnly(true);
    if (!src.Open(path, err)) return false;
    if (!src.HasAudio()) { err = tr("el archivo no tiene audio", "the file has no audio"); return false; }
    duration = src.DurationSeconds();
    if (duration <= 0.0) { err = tr("se desconoce la duración del archivo", "the length of the file is unknown"); return false; }
    peaks.assign((size_t)buckets, 0.0f);
    const int64_t total = (int64_t)(duration * MediaSource::kAudioRate);
    const size_t ch = (size_t)src.AudioBus();
    std::vector<int32_t> blk;
    int64_t pos = 0;
    const size_t block = 4800;
    while (pos < total) {
        if (cancel) { err = "cancelled"; return false; }
        src.ReadAudio(block, blk);
        for (size_t i = 0; i < block && pos + (int64_t)i < total; ++i) {
            int64_t m = 0;
            for (size_t c = 0; c < ch; ++c) m = std::max<int64_t>(m, std::llabs((int64_t)blk[i * ch + c]));
            const size_t b = (size_t)std::min<int64_t>(buckets - 1, (pos + (int64_t)i) * buckets / total);
            peaks[b] = std::max(peaks[b], (float)((double)m / 2147483648.0));
        }
        pos += (int64_t)block;
        if ((pos / (int64_t)block) % 200 == 0) percent = (int)(100 * pos / total);
    }
    percent = 100;
    return true;
}

bool ComputeChannelPeaks(const std::string& path, int stream, int bus, double rate, std::vector<std::vector<float>>& peaks,
                         std::atomic<bool>& cancel, std::string& err) {
    MediaSource src;
    src.SetAudioStream(stream);
    src.SetAudioBus(bus);
    src.SetAudioOnly(true);
    if (!src.Open(path, err)) return false;
    if (!src.HasAudio()) { err = tr("el archivo no tiene audio", "the file has no audio"); return false; }
    const double duration = src.DurationSeconds();
    if (duration <= 0.0 || duration > 12 * 3600.0) { err = tr("se desconoce la duración del archivo", "the length of the file is unknown"); return false; }
    const size_t ch = (size_t)src.AudioBus();
    peaks.assign(ch, std::vector<float>((size_t)(duration * rate) + 1, 0.0f));
    const int64_t total = (int64_t)(duration * MediaSource::kAudioRate);
    std::vector<int32_t> blk;
    const size_t block = 4800;
    for (int64_t pos = 0; pos < total; pos += (int64_t)block) {
        if (cancel) { err = "cancelled"; return false; }
        src.ReadAudio(block, blk);
        for (size_t i = 0; i < block && pos + (int64_t)i < total; ++i) {
            const size_t b = std::min(peaks[0].size() - 1, (size_t)((double)(pos + (int64_t)i) / MediaSource::kAudioRate * rate));
            for (size_t c = 0; c < ch; ++c) peaks[c][b] = std::max(peaks[c][b], (float)(std::llabs((int64_t)blk[i * ch + c]) / 2147483648.0));
        }
    }
    return true;
}

bool ParseAudioMatrix(const std::string& text, AudioOptions& o) {
    float m[8][8];
    for (auto& row : m) for (float& v : row) v = -99.0f;
    int cells = 0;
    for (size_t a = 0; a < text.size();) {
        size_t b = text.find(';', a);
        if (b == std::string::npos) b = text.size();
        int c = -1, k = -1;
        float db = 0;
        const int n = std::sscanf(text.substr(a, b - a).c_str(), "%d:%d:%f", &c, &k, &db);
        if (n >= 2 && c >= 0 && c < 8 && k >= 0 && k < 8) { m[c][k] = n == 3 ? std::clamp(db, -99.0f, 20.0f) : 0.0f; ++cells; }
        a = b + 1;
    }
    if (!cells) return false;
    std::memcpy(o.matrix, m, sizeof(m));
    o.useMatrix = true;
    return true;
}

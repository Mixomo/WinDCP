// SPDX-License-Identifier: GPL-3.0-or-later
// Port of "LtRt Matrix Decoder" v0.4 (GPLv3), with its default settings: bass crossover 80 Hz, steering band 200 Hz - 10 kHz,
// surround low-pass 7 kHz, 20 ms surround delay, steering strength 2, -3 dB output and surround level, no soft clip.
#include "ltrt_decoder.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
struct Biquad {
    double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    void Set(double hz, double rate, bool high) {
        const double w = 2.0 * 3.14159265358979323846 * hz / rate, c = std::cos(w), alpha = std::sin(w) / (2 * 0.7071), a0 = 1 + alpha;
        b0 = b2 = (high ? 1 + c : 1 - c) / 2 / a0;
        b1 = (high ? -(1 + c) : 1 - c) / a0;
        a1 = -2 * c / a0;
        a2 = (1 - alpha) / a0;
    }
    double Run(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};
}

struct LtRtDecoder::State {
    double rate;
    Biquad lowL1, lowR1, lowL, lowR, hpL, hpR, lpL, lpR, surLp;
    double lLevel = 1e-10, rLevel = 1e-10, cLevel = 1e-10, sLevel = 1e-10;
    double kf = 0, kb = 0, kl = 0, kr = 0;
    std::vector<double> delay;
    size_t at = 0;
};

LtRtDecoder::LtRtDecoder(double sampleRate) : m(new State) {
    m->rate = sampleRate;
    m->lowL1.Set(80, sampleRate, false); m->lowR1.Set(80, sampleRate, false); m->lowL.Set(80, sampleRate, false); m->lowR.Set(80, sampleRate, false);
    m->hpL.Set(200, sampleRate, true); m->hpR.Set(200, sampleRate, true);
    m->lpL.Set(10000, sampleRate, false); m->lpR.Set(10000, sampleRate, false);
    m->surLp.Set(7000, sampleRate, false);
    m->delay.assign((size_t)std::floor(0.020 * sampleRate + 0.5), 0.0);
}

LtRtDecoder::~LtRtDecoder() = default;

void LtRtDecoder::Process(double lt, double rt, double& left, double& right, double& centre, double& surround) {
    State& s = *m;
    const double lLow = s.lowL.Run(s.lowL1.Run(lt)), rLow = s.lowR.Run(s.lowR1.Run(rt));
    const double lMid = lt - lLow, rMid = rt - rLow;
    const double lf = s.lpL.Run(s.hpL.Run(lt)), rf = s.lpR.Run(s.hpR.Run(rt));
    const double alpha = std::exp(-1 / (0.02 * s.rate)), beta = 1 - alpha;
    s.lLevel = alpha * s.lLevel + beta * std::fabs(lf);
    s.rLevel = alpha * s.rLevel + beta * std::fabs(rf);
    s.cLevel = alpha * s.cLevel + beta * std::fabs(lf + rf);
    s.sLevel = alpha * s.sLevel + beta * std::fabs(lf - rf);
    auto db = [](double v) { return 20 * std::log10(v + 1e-24); };
    const double maxDb = 30.0 / 2.0;
    const double lr = std::clamp(db(s.lLevel) - db(s.rLevel), -maxDb, maxDb);
    const double fb = std::clamp(db(s.cLevel) - db(s.sLevel), -maxDb, maxDb);
    const double dominance = std::max(std::fabs(lr), std::fabs(fb)) / maxDb;
    const double releaseTau = 0.2 - (0.2 - 0.005) * dominance;
    const double attack = std::exp(-1 / (0.005 * s.rate)), release = std::exp(-1 / (releaseTau * s.rate));
    auto follow = [&](double& v, double target) {
        const double a = target > v ? attack : release;
        v = a * v + (1 - a) * target;
    };
    follow(s.kf, std::max(0.0, fb / maxDb));
    follow(s.kb, std::max(0.0, -fb / maxDb));
    follow(s.kl, std::max(0.0, lr / maxDb));
    follow(s.kr, std::max(0.0, -lr / maxDb));
    const double fl = lMid - 0.16 * rMid + 0.16 * s.kr * rMid - 0.58 * s.kb * (lMid - rMid) - 0.42 * s.kf * (lMid + rMid);
    const double fr = rMid - 0.16 * lMid + 0.16 * s.kl * lMid + 0.58 * s.kb * (lMid - rMid) - 0.42 * s.kf * (lMid + rMid);
    const double fc = 0.5 * (lMid + rMid) - 0.5 * s.kl * lMid - 0.5 * s.kr * rMid + 0.205 * s.kf * (lMid + rMid);
    const double sm = 0.5 * (lMid - rMid) - 0.5 * s.kl * lMid + 0.5 * s.kr * rMid + 0.205 * s.kb * (lMid - rMid);
    const double gain = std::pow(10.0, -3.0 / 20.0);
    left = (lLow + fl) * gain;
    right = (rLow + fr) * gain;
    centre = (0.7071 * (lLow + rLow) + fc) * gain;
    const double sf = s.surLp.Run(0.7071 * (lLow - rLow) + sm);
    const double delayed = s.delay[s.at];
    s.delay[s.at] = sf;
    s.at = (s.at + 1) % s.delay.size();
    surround = delayed * gain * gain;   // surround level -3 dB
}

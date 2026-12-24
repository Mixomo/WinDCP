#include "sounds.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

struct Note { double hz, at, len; };   // at and len in seconds
struct Voice {
    std::vector<Note> notes;
    double level;     // peak, 1 = full scale
    double edge;      // amount of third harmonic: 0 is a clean bell, higher is harsher
    int rank;         // what it may interrupt
};

const Voice& VoiceOf(Cue c) {
    static const Voice v[(int)Cue::Count] = {
        /* Message */ {{{987.8, 0.00, 0.14}}, 0.10, 0.00, 0},
        /* Tip     */ {{{659.3, 0.00, 0.22}, {987.8, 0.11, 0.40}}, 0.14, 0.00, 1},
        /* Warning */ {{{740.0, 0.00, 0.16}, {740.0, 0.19, 0.24}}, 0.18, 0.10, 2},
        /* Error   */ {{{415.3, 0.00, 0.22}, {277.2, 0.18, 0.42}}, 0.24, 0.22, 3},
        /* Done    */ {{{523.3, 0.00, 0.30}, {659.3, 0.11, 0.30}, {784.0, 0.22, 0.30}, {1046.5, 0.33, 0.70}}, 0.20, 0.00, 4},
        /* Paused  */ {{{784.0, 0.00, 0.18}, {587.3, 0.13, 0.30}}, 0.16, 0.00, 4},
        /* Resumed */ {{{587.3, 0.00, 0.18}, {784.0, 0.13, 0.30}}, 0.16, 0.00, 4},
        /* Aborted */ {{{523.3, 0.00, 0.16}, {392.0, 0.13, 0.16}, {261.6, 0.26, 0.40}}, 0.20, 0.06, 4},
        /* Failed  */ {{{233.1, 0.00, 0.28}, {220.0, 0.32, 0.28}, {174.6, 0.64, 0.60}}, 0.26, 0.30, 5},
    };
    return v[(int)c];
}

// A 16-bit stereo WAV file in memory, the same on both sides: a mono one comes out of a single speaker on some devices.
std::vector<uint8_t> Render(const Voice& voice) {
    constexpr int rate = 44100;
    double end = 0;
    for (const Note& n : voice.notes) end = std::max(end, n.at + n.len);
    std::vector<double> pcm((size_t)(end * rate) + 1, 0.0);
    for (const Note& n : voice.notes) {
        const size_t first = (size_t)(n.at * rate), count = (size_t)(n.len * rate);
        for (size_t i = 0; i < count && first + i < pcm.size(); ++i) {
            const double t = (double)i / rate, p = 6.283185307179586 * n.hz * t;
            const double env = std::min(1.0, t / 0.006) * std::exp(-4.0 * t / n.len) * std::min(1.0, (n.len - t) / 0.02);
            pcm[first + i] += env * (std::sin(p) + 0.18 * std::sin(2 * p) + voice.edge * std::sin(3 * p));
        }
    }
    double peak = 1e-9;
    for (double v : pcm) peak = std::max(peak, std::fabs(v));
    const uint32_t bytes = (uint32_t)pcm.size() * 4;
    std::vector<uint8_t> wav(44 + bytes);
    auto put = [&](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) wav[at + i] = (uint8_t)(v >> (8 * i)); };
    std::memcpy(wav.data(), "RIFF", 4);
    put(4, 36 + bytes, 4);
    std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
    put(16, 16, 4); put(20, 1, 2); put(22, 2, 2); put(24, rate, 4); put(28, rate * 4, 4); put(32, 4, 2); put(34, 16, 2);
    std::memcpy(wav.data() + 36, "data", 4);
    put(40, bytes, 4);
    for (size_t i = 0; i < pcm.size(); ++i) {
        const uint16_t v = (uint16_t)(int16_t)(pcm[i] / peak * voice.level * 32767.0);
        put(44 + i * 4, v, 2);
        put(46 + i * 4, v, 2);
    }
    return wav;
}

}

void PlayCue(Cue cue) {
    static std::vector<uint8_t> waves[(int)Cue::Count];
    static ULONGLONG until = 0;
    static int rank = -1;
    const Voice& voice = VoiceOf(cue);
    const ULONGLONG now = GetTickCount64();
    // the run's own sounds (rank 4 and up) may follow one of their rank at once
    if (now < until && (voice.rank < rank || (voice.rank == rank && voice.rank < 4))) return;
    std::vector<uint8_t>& w = waves[(int)cue];
    if (w.empty()) w = Render(voice);
    PlaySoundW((LPCWSTR)w.data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    rank = voice.rank;
    until = now + (ULONGLONG)((w.size() - 44) / 176.4) + 80;
}

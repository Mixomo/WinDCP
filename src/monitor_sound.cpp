#include "monitor_sound.h"
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include "audio_tools.h"
#include "dcp_player.h"
#include "media_source.h"
#include "speakers.h"
#include "util.h"

namespace {

constexpr int kFps = 24, kBuffers = 4;

struct Piece {
    TrackSeg seg;
    int64_t first = 0, last = 0;
    bool broken = false;
    std::unique_ptr<MediaSource> src;
    std::unique_ptr<AudioFeeder> feeder;
};

// One frame of the programme, in the channel positions of a DCP sound track.
void MixFrame(const JobSettings& s, const AudioOptions& base, std::vector<Piece>& pieces, int64_t frame, int spf, int channels, std::vector<int64_t>& mix) {
    mix.assign((size_t)spf * (size_t)channels, 0);
    std::vector<int32_t> blk;
    for (Piece& p : pieces) {
        if (p.broken) continue;
        if (frame < p.first || frame >= p.last) {
            p.feeder.reset();
            p.src.reset();
            continue;
        }
        if (!p.feeder) {
            const bool stem = p.seg.kind == kSegStem;
            std::string err;
            p.src.reset(new MediaSource);
            p.src->SetAudioOnly(true);
            p.src->SetAudioRate(base.rate);
            p.src->SetAudioBus(stem ? 6 : base.outChannels);
            if (!stem) p.src->SetAudioStream(p.seg.stream);
            if (!p.src->Open(p.seg.path, err) || !p.src->HasAudio()) { p.broken = true; p.src.reset(); continue; }
            AudioOptions ao = base;
            double start = p.seg.in + (double)(frame - p.first) / kFps - base.delayMs / 1000.0;
            ao.delayMs = start < 0 ? -start * 1000.0 : 0.0;
            start = std::max(0.0, start);
            if (stem) { for (int& m : ao.map) m = -1; ao.useMatrix = false; ao.upmix = 0; }
            else ao.gainDb = base.gainDb + p.seg.gainDb;
            p.feeder.reset(new AudioFeeder(*p.src, spf, start, ao));
            if (stem) {
                double gain = 0.0;
                for (const JobSettings::Stem& st : s.stems) if (st.path == p.seg.path && st.channel == p.seg.channel) gain = st.gainDb;
                if (!p.feeder->AddStem(p.seg.path, p.seg.channel, gain, start, err)) { p.broken = true; p.feeder.reset(); p.src.reset(); continue; }
            }
        }
        p.feeder->NextFrame(blk);
        const int have = (int)(blk.size() / (size_t)spf);
        for (int i = 0; i < spf && have > 0; ++i)
            for (int c = 0; c < have && c < channels; ++c) mix[(size_t)i * channels + c] += blk[(size_t)i * have + c];
    }
}

// Lo/Ro fold down (LFE, HI and VI-N left out) to 16 bits.
void FoldDown(const std::vector<int64_t>& mix, int spf, int channels, float volume, int16_t* out) {
    const double g = volume * volume / 65536.0;   // a squared fader: fine control at low levels
    for (int i = 0; i < spf; ++i) {
        const int64_t* f = mix.data() + (size_t)i * channels;
        auto at = [&](int c) { return c < channels ? (double)f[c] : 0.0; };
        const double l = at(0) + 0.707 * (at(2) + at(4) + at(kDcpLrs));
        const double r = at(1) + 0.707 * (at(2) + at(5) + at(kDcpRrs));
        out[i * 2] = (int16_t)std::clamp(l * g, -32768.0, 32767.0);
        out[i * 2 + 1] = (int16_t)std::clamp(r * g, -32768.0, 32767.0);
    }
}

}

void MonitorSound::Go() {
    if (!m_ctl) return;
    m_ctl->goAt = std::chrono::steady_clock::now().time_since_epoch().count();
    m_ctl->go = true;
}

void MonitorSound::Launch(const JobSettings& s, std::vector<TrackSeg> segs, double at, float volume, bool go) {
    Stop();
    m_volume = volume;
    m_ctl = std::make_shared<Control>();
    if (go) Go();
    auto ctl = m_ctl;
    m_thread = std::thread([this, ctl, s, segs = std::move(segs), at] {
        std::atomic<bool>* const stop = &ctl->stop;
        AudioOptions base = s.audio;
        for (double& d : base.chanDb) d = 0.0;   // the faders are applied here, live
        base.masterDb = 0.0;
        base.muteMask = 0;
        const int channels = SoundFileChannels(base.outChannels >= 8 ? 8 : 6, false);
        base.fileChannels = channels;
        const int rate = base.rate == 96000 ? 96000 : 48000, spf = rate / kFps;
        std::vector<Piece> pieces;
        for (const TrackSeg& g : segs) {
            Piece p;
            p.seg = g;
            p.first = (int64_t)std::llround(g.at * kFps);
            p.last = (int64_t)std::llround((g.at + g.len) * kFps);
            if (p.last > p.first) pieces.push_back(std::move(p));
        }
        const unsigned device = DcpPlayer::OutputDeviceId();
        int speakers = OutputSpeakers(device);
        HWAVEOUT wo = nullptr;
        if (speakers > 2 && !OpenSpeakers(&wo, device, rate, speakers)) speakers = 2;
        if (speakers == 2 && !OpenSpeakers(&wo, device, rate, 2)) { ctl->failed = true; ctl->ready = true; return; }
        std::vector<int16_t> data[kBuffers];
        WAVEHDR hdr[kBuffers] = {};
        for (int i = 0; i < kBuffers; ++i) {
            data[i].assign((size_t)spf * (size_t)speakers, 0);
            hdr[i].lpData = (LPSTR)data[i].data();
            hdr[i].dwBufferLength = (DWORD)(data[i].size() * 2);
            waveOutPrepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
            hdr[i].dwFlags |= WHDR_DONE;
        }
        std::vector<int64_t> mix, faded;
        float peaks[kBuffers][16] = {};
        int64_t frame = (int64_t)std::llround(at * kFps);
        MixFrame(s, base, pieces, frame, spf, channels, mix);
        ctl->ready = true;
        while (!ctl->go && !*stop) Sleep(2);
        // opening the files (and measuring them when levelling) takes a moment: skip what the picture has passed meanwhile
        const std::chrono::steady_clock::time_point asked{std::chrono::steady_clock::duration(ctl->goAt.load())};
        const int64_t late = *stop ? 0 : (int64_t)(std::chrono::duration<double>(std::chrono::steady_clock::now() - asked).count() * kFps);
        for (int64_t k = 0; k < late && !*stop; ++k) MixFrame(s, base, pieces, ++frame, spf, channels, mix);
        bool mixed = true;
        int slot = 0;
        while (!*stop) {
            if (!(hdr[slot].dwFlags & WHDR_DONE)) { Sleep(5); continue; }
            if (!mixed) MixFrame(s, base, pieces, frame, spf, channels, mix);
            mixed = false;
            // this buffer is free again, so the next one has just started to sound
            for (int c = 0; c < 16; ++c) m_peak[c] = peaks[(slot + 1) % kBuffers][c];
            faded = mix;
            for (int c = 0; c < 16; ++c) {
                int64_t top = 0;
                if (c < channels) {
                    const double g = m_fader[c];
                    for (int i = 0; i < spf; ++i) {
                        int64_t& v = faded[(size_t)i * channels + c];
                        if (g != 1.0) v = (int64_t)((double)v * g);
                        top = std::max(top, v < 0 ? -v : v);
                    }
                }
                peaks[slot][c] = (float)((double)top / 2147483648.0);   // S32 samples
            }
            if (speakers == 2) {
                FoldDown(faded, spf, channels, m_volume, data[slot].data());
            } else {
                const double g = m_volume * m_volume / 65536.0;
                double one[16] = {};
                for (int i = 0; i < spf; ++i) {
                    for (int c = 0; c < channels && c < 16; ++c) one[c] = (double)faded[(size_t)i * channels + c];
                    ToSpeakers(one, channels, speakers, g, data[slot].data() + (size_t)i * speakers);
                }
            }
            hdr[slot].dwFlags &= ~WHDR_DONE;
            waveOutWrite(wo, &hdr[slot], sizeof(WAVEHDR));
            slot = (slot + 1) % kBuffers;
            ++frame;
        }
        for (auto& p : m_peak) p = 0.0f;
        waveOutReset(wo);
        for (int i = 0; i < kBuffers; ++i) waveOutUnprepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
        waveOutClose(wo);
    });
}

void MonitorSound::SetFaders(const double* channelDb, double masterDb, unsigned silent) {
    for (int c = 0; c < 16; ++c) {
        const double db = channelDb[c] + masterDb;
        m_fader[c] = (silent >> c & 1) || channelDb[c] <= -60.0 || masterDb <= -60.0 ? 0.0f : (float)std::pow(10.0, db / 20.0);
    }
}

void MonitorSound::Stop() {
    Cancel();
    if (m_thread.joinable()) m_thread.join();
}

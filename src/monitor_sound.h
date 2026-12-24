// Sound of the programme monitor: the pieces of the timeline mixed as the conversion mixes them (routing, gain, stems,
// levelling), folded down to stereo and played from a given place.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>
#include "conversion_job.h"

class MonitorSound {
public:
    MonitorSound() = default;
    ~MonitorSound() { Stop(); }
    // `at` = programme seconds. `pieces` are sound and stem pieces placed on the programme.
    void Start(const JobSettings& s, std::vector<TrackSeg> pieces, double at, float volume) { Launch(s, std::move(pieces), at, volume, true); }
    // The same, but held: files and device are opened and the first frame mixed, so that Go() sounds at once.
    void Prepare(const JobSettings& s, std::vector<TrackSeg> pieces, double at, float volume) { Launch(s, std::move(pieces), at, volume, false); }
    void Go();
    bool Held() const { return Running() && !m_ctl->go && !m_ctl->stop && !m_ctl->failed; }
    bool Sounding() const { return Running() && m_ctl->go && !m_ctl->stop; }
    // Still opening (or measuring the sound for the levelling): Stop() would wait for it.
    bool Busy() const { return Running() && !m_ctl->ready; }
    void Cancel() { if (m_ctl) m_ctl->stop = true; }   // stops without waiting
    void Stop();
    void SetVolume(float v) { m_volume = v; }
    // The mixer: applied while playing, so moving a fader does not restart the sound.
    // `silent`: a bit per DCP channel that is not to be heard (muted, or left out by a solo).
    void SetFaders(const double* channelDb, double masterDb, unsigned silent);
    // Highest sample of DCP channel `ch` in what is sounding now, after the faders (1 = full scale).
    float Peak(int ch) const { return m_peak[ch & 15]; }
    bool Running() const { return m_thread.joinable(); }

private:
    struct Control {
        std::atomic<bool> stop{false}, go{false}, ready{false}, failed{false};
        std::atomic<int64_t> goAt{0};   // steady clock ticks of the moment it was asked to sound
    };
    void Launch(const JobSettings& s, std::vector<TrackSeg> pieces, double at, float volume, bool go);
    std::thread m_thread;
    std::shared_ptr<Control> m_ctl;
    std::atomic<float> m_volume{1.0f};
    std::atomic<float> m_fader[16] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::atomic<float> m_peak[16] = {};
};

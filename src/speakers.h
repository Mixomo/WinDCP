// Sound output to the speakers Windows has configured: a DCP track is heard channel by channel on a 5.1 or 7.1 device.
#pragma once
#include <cstdint>

// Channels the output device (waveOut id, or the default one) is set to in Windows: 2, 6 (5.1) or 8 (7.1).
int OutputSpeakers(unsigned waveId);
// Opens 16-bit PCM for that many channels; returns false when the device refuses it. `wo` is an HWAVEOUT*.
bool OpenSpeakers(void* wo, unsigned waveId, int rate, int speakers);
// One sample of a DCP sound track (channel positions L R C LFE Ls Rs ... Lrs 11th, Rrs 12th; `have` of them) to a 5.1 or
// 7.1 device. HI, VI-N and data channels are not played. `scale` turns a channel value into 16 bits.
void ToSpeakers(const double* dcp, int have, int speakers, double scale, int16_t* out);

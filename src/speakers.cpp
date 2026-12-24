#include "speakers.h"
#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <algorithm>
#include <string>

#ifndef DRV_QUERYFUNCTIONINSTANCEID
#define DRV_QUERYFUNCTIONINSTANCEID (DRV_RESERVED + 17)
#define DRV_QUERYFUNCTIONINSTANCEIDSIZE (DRV_RESERVED + 18)
#endif

int OutputSpeakers(unsigned waveId) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int found = 2;
    IMMDeviceEnumerator* all = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&all))) {
        IMMDevice* dev = nullptr;
        if (waveId == WAVE_MAPPER) {
            all->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
        } else {
            size_t bytes = 0;
            const HWAVEOUT id = (HWAVEOUT)(UINT_PTR)waveId;
            if (waveOutMessage(id, DRV_QUERYFUNCTIONINSTANCEIDSIZE, (DWORD_PTR)&bytes, 0) == MMSYSERR_NOERROR && bytes) {
                std::wstring name(bytes / sizeof(wchar_t) + 1, 0);
                if (waveOutMessage(id, DRV_QUERYFUNCTIONINSTANCEID, (DWORD_PTR)&name[0], bytes) == MMSYSERR_NOERROR) all->GetDevice(name.c_str(), &dev);
            }
        }
        IAudioClient* client = nullptr;
        if (dev && SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client))) {
            WAVEFORMATEX* mix = nullptr;
            if (SUCCEEDED(client->GetMixFormat(&mix)) && mix) {
                found = mix->nChannels >= 8 ? 8 : mix->nChannels >= 6 ? 6 : 2;
                CoTaskMemFree(mix);
            }
            client->Release();
        }
        if (dev) dev->Release();
        all->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return found;
}

bool OpenSpeakers(void* wo, unsigned waveId, int rate, int speakers) {
    WAVEFORMATEXTENSIBLE f{};
    f.Format.wFormatTag = speakers > 2 ? WAVE_FORMAT_EXTENSIBLE : WAVE_FORMAT_PCM;
    f.Format.nChannels = (WORD)speakers;
    f.Format.nSamplesPerSec = (DWORD)rate;
    f.Format.wBitsPerSample = 16;
    f.Format.nBlockAlign = (WORD)(speakers * 2);
    f.Format.nAvgBytesPerSec = (DWORD)rate * f.Format.nBlockAlign;
    if (speakers > 2) {
        f.Format.cbSize = sizeof(f) - sizeof(WAVEFORMATEX);
        f.Samples.wValidBitsPerSample = 16;
        f.dwChannelMask = speakers == 8 ? 0x63F : 0x3F;   // FL FR FC LFE BL BR (SL SR)
        const GUID pcm = {1, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
        f.SubFormat = pcm;
    }
    return waveOutOpen((HWAVEOUT*)wo, waveId, &f.Format, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
}

void ToSpeakers(const double* dcp, int have, int speakers, double scale, int16_t* out) {
    auto at = [&](int c) { return c < have ? dcp[c] : 0.0; };
    double v[8] = {at(0), at(1), at(2), at(3), at(4) + at(10), at(5) + at(11), 0, 0};
    if (speakers == 8) {   // back pair, then side pair: a 5.1 surround is a side pair
        v[4] = at(10); v[5] = at(11); v[6] = at(4); v[7] = at(5);
    }
    for (int c = 0; c < speakers; ++c) out[c] = (int16_t)std::clamp(v[c] * scale, -32768.0, 32767.0);
}

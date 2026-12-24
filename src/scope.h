// Video scopes of a picture (luma waveform, RGB parade, vectorscope), drawn into small RGBA images.
#pragma once

#include <cstdint>
#include <vector>

struct ScopeImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

enum class ScopeKind { Waveform, Parade, Vectorscope };

// `rgba` is the picture as the monitor shows it (display RGB, Rec.709). Output sizes: waveform and parade 512x256, vectorscope 256x256.
void MakeScope(ScopeKind kind, const uint8_t* rgba, int w, int h, ScopeImage& out);

// "HH:MM:SS:FF", "MM:SS:FF" or "SS:FF" (also with ';' or '.' as separators), a plain number = a frame number, "12.5s" = seconds.
// Returns false when the text is not a time.
bool ParseTimecode(const char* text, int fps, int64_t& frame);

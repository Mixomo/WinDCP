// DCI XYZ (12-bit, gamma 2.6) -> Rec.709 display RGB, with look-up tables, for the preview and the DCP player.
#pragma once

#include <cstddef>
#include <cstdint>

class XyzDisplay {
public:
    XyzDisplay();
    // X, Y, Z planes of 12-bit code values (0..4095), n pixels -> RGBA8 (alpha 255).
    void Convert(const int32_t* X, const int32_t* Y, const int32_t* Z, size_t n, uint8_t* rgba) const;
    // Same, split over `threads` threads.
    void ConvertParallel(const int32_t* X, const int32_t* Y, const int32_t* Z, size_t n, uint8_t* rgba, int threads) const;

private:
    float m_lin[4096];          // (code/4095)^2.6 * 52.37 / 48 normalised so 48 cd/m2 white = 1.0 after the matrix
    uint8_t m_oetf[16384];      // linear 0..1 (14-bit index) -> Rec.709 OETF 8-bit
    float m_inv[9];
};

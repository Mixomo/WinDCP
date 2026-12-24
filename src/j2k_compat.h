#pragma once
#include "i18n.h"
#include <cstddef>
#include <cstdint>

// Shape of a D-Cinema codestream (SMPTE RDD 52 10.2.1): one guard bit in 2K and two in 4K, one tile-part per component in 2K,
// six and a POC marker in 4K, and no 2K component tile-part above `partCap` bytes. Returns nullptr, or what is wrong.
inline const char* CinemaShapeProblem(const uint8_t* s, size_t n, bool is4k, size_t partCap) {
    if (n < 4 || s[0] != 0xFF || s[1] != 0x4F) return tr("no es un codestream", "not a codestream");
    size_t p = 2;
    bool tlm = false, poc = false;
    int guard = -1;
    while (p + 5 <= n && s[p] == 0xFF && s[p + 1] != 0x90) {
        if (s[p + 1] == 0x55) tlm = true;
        if (s[p + 1] == 0x5F) poc = true;
        if (s[p + 1] == 0x5C) guard = s[p + 4] >> 5;
        p += 2 + (((size_t)s[p + 2] << 8) | s[p + 3]);
    }
    int parts = 0;
    bool big = false;
    while (p + 12 <= n && s[p] == 0xFF && s[p + 1] == 0x90) {
        const size_t len = ((size_t)s[p + 6] << 24) | ((size_t)s[p + 7] << 16) | ((size_t)s[p + 8] << 8) | s[p + 9];
        if (len < 12) break;
        if (parts < 3 && len > partCap) big = true;
        ++parts;
        p += len;
    }
    if (guard != (is4k ? 2 : 1)) return is4k ? tr("los bits de guarda no son 2", "guard bits are not 2") : tr("los bits de guarda no son 1", "guard bits are not 1");
    if (!tlm) return tr("falta el marcador TLM", "no TLM marker");
    if (parts != (is4k ? 6 : 3)) return is4k ? "not 6 tile-parts" : "not 3 tile-parts";
    if (poc != is4k) return is4k ? tr("falta el marcador POC", "no POC marker") : tr("hay un marcador POC en 2K", "a POC marker in 2K");
    if (big) return tr("un componente de color supera su límite de bytes", "a colour component is over its byte limit");
    return nullptr;
}

// ISDCF "Legacy Compatibility Note 1": some older media blocks (Dolby Cat 862 / DSP100) fail on a codestream with the
// bytes FF FF at every 256th position of "main header + tile-part", for the first three tile-parts, starting at byte 254.
// True when the codestream has the pattern, and so should be encoded again with a slightly different size.
inline bool HitsLegacyFFFF(const uint8_t* s, size_t n) {
    if (n < 4 || s[0] != 0xFF || s[1] != 0x4F) return false;
    size_t mhl = 2;   // length of the main header = offset of the first SOT
    while (mhl + 4 <= n && s[mhl] == 0xFF && s[mhl + 1] != 0x90) mhl += 2 + (((size_t)s[mhl + 2] << 8) | s[mhl + 3]);
    size_t off = mhl;
    for (int k = 0; k < 3; ++k) {
        if (off + 12 > n || s[off] != 0xFF || s[off + 1] != 0x90) break;
        size_t len = ((size_t)s[off + 6] << 24) | ((size_t)s[off + 7] << 16) | ((size_t)s[off + 8] << 8) | s[off + 9];
        if (len == 0) len = n - off;
        if (len < 12) break;
        for (size_t p = 254; p < mhl + len; p += 256) {
            const size_t a = p < mhl ? p : p - mhl + off;
            if (a + 1 < n && s[a] == 0xFF && s[a + 1] == 0xFF) return true;
        }
        off += len;
    }
    return false;
}

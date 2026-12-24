// Re-packs a single-tile JPEG 2000 codestream (CPRL, one layer, no SOP/EPH) into one tile-part per component, with a TLM
// marker, as the cinema profile does. nvJPEG2000 writes one tile-part; the packets of CPRL come component by component, so the
// split only needs the packet lengths, which are read from the packet headers.
// With `cinema4k` the result is the 4K layout of SMPTE RDD 52: a POC marker and 6 tile-parts, the 2K resolutions of the three
// components first and then their 4K packets (compBytes is the sum of the two parts of each component).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// `in` is a codestream from the GPU encoder. On success `out` is the codestream with 3 tile-parts (+ TLM) and compBytes holds the
// size of each component's tile-part. Returns false (and `why`) when the stream is not of the supported shape; callers keep `in`.
// `guardBits` > 0: also lowers the guard bits from guardBits + 1 to guardBits (same coefficients, same decoded picture; the packet
// headers are written again). A frame that needs the extra bit keeps it, and `guardsKept` says so.
bool SplitComponentTileParts(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, size_t compBytes[3], std::string& why,
                             int guardBits = 0, bool* guardsKept = nullptr, bool cinema4k = false);

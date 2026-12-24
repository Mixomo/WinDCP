// Sign language video carried in sound channel 15 (ISDCF Document 13): VP9, 480x640, 24 fps, at most 1 Mb/s, in blocks
// of 2 seconds. Each block is 288000 bytes of 48 kHz / 24 bit sound:
//   FFFFFFFF | Lv | Lb = 288000 | Le | FFFFFFFF | EBML header (Le bytes) | VP9 segment (Lv bytes) | zeros
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

constexpr int kDcpSign = 14;   // channel 15, counted from 0
constexpr size_t kSignBlockBytes = 288000;

class SignLanguageEncoder {
public:
    SignLanguageEncoder();
    ~SignLanguageEncoder();
    bool Open(const std::string& utf8Path, std::string& err);
    // Samples [first, first + count) of the channel (48 kHz from the start of the composition), as the 32 bit values
    // the sound writer takes (the block's bytes in the upper 24 bits). False when a block cannot be encoded.
    bool Read(int64_t first, size_t count, std::vector<int32_t>& out, std::string& err);
    double VideoSeconds() const;

private:
    bool EncodeBlock(int64_t index, std::string& err);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

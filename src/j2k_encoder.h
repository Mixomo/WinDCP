// JPEG 2000 encoder for DCI picture (OpenJPEG, Cinema 2K/4K profiles). Input: 12-bit XYZ planes.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

class J2kEncoder {
public:
    // Frame rate selects the cinema profile: <= 30 fps uses the 24 fps class, 48+ fps the 48 fps class.
    bool Open(int width, int height, bool is4k, int frameRate, std::string& err, double maxMbps = 250.0);
    void Close();

    // Visual frequency weighting of the rate allocation (seen from two picture heights). Off by default.
    void SetVisualWeighting(bool on) { m_visual = on; }

    // Plane buffers the GPU writes straight into (width*height int32 each).
    int32_t* PlaneX() { return m_planes[0].data(); }
    int32_t* PlaneY() { return m_planes[1].data(); }
    int32_t* PlaneZ() { return m_planes[2].data(); }

    // Encodes the current planes into a raw J2K codestream (no JP2 wrapper).
    bool Encode(std::vector<uint8_t>& codestream, std::string& err);

private:
    bool EncodeOnce(std::vector<uint8_t>& codestream, std::string& err, int shrink);

    int m_w = 0, m_h = 0;
    bool m_is4k = false;
    bool m_visual = false;
    double m_maxMbps = 250.0;
    int m_frameRate = 24;
    std::vector<int32_t> m_planes[3];
};

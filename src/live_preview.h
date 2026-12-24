// Live programme monitor: keeps the source open on a worker thread and renders the picture at any position through the
// same GPU pipeline as the conversion (crop, scale, colour, LUT, filters, range, fades), without writing any DCP.
#pragma once

#include "gpu_convert.h"
#include "media_source.h"
#include "preview.h"

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct LiveSettings {
    std::string input;
    std::string filter;          // FFmpeg filter chain of the conversion
    PictureOptions pic;
    uint64_t picSerial = 0;      // change it whenever `pic` changes
    bool is4k = false;
    int container = 0;           // 0 Flat, 1 Scope, 2 Full
    int crop[4] = {0, 0, 0, 0};  // left, right, top, bottom, source pixels
    int rangeMode = 0;           // 0 from the file, 1 video, 2 full
    int colourMode = 0;          // 0 from the file, 1 BT.709, 2 BT.601
    float fade = 1.0f;           // brightness multiplier (fades to and from black)
    // picture subtitles (PGS / DVD) to draw into the picture, as the conversion burns them in; source times plus the shift
    std::shared_ptr<const std::vector<BitmapCue>> bitmaps;
    double bitmapShift = 0.0;
};

class LivePreview {
public:
    LivePreview() = default;
    ~LivePreview() { Stop(); }
    LivePreview(const LivePreview&) = delete;
    LivePreview& operator=(const LivePreview&) = delete;

    // Asks for the picture at `seconds`; only the latest request is rendered. reduce 0 = full container size, 1 = half.
    void Request(const LiveSettings& s, double seconds, int reduce);
    // The newest rendered picture, if there is one that has not been taken yet.
    bool Take(PreviewImage& out, double& seconds);
    void Stop();                 // ends the worker thread and closes the source
    double Duration();           // source length in seconds (0 until it is open)
    double FrameRate();
    std::string Error();

private:
    void Run();

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_quit = false;
    bool m_pending = false;
    LiveSettings m_req;
    double m_reqT = 0.0;
    int m_reqReduce = 1;
    PreviewImage m_image;
    double m_imageT = 0.0;
    bool m_fresh = false;
    double m_duration = 0.0, m_fps = 0.0;
    std::string m_error;
};

// Transport and program streams (.ts, .m2ts, .mpg, .vob) may restart their clock part way: joined recordings, the VOB
// files of a DVD copied together, a broadcast that resets. Read as they are, everything after the first restart is lost.
// The file is gone through once (packets only, nothing is decoded), the restarts are noted, and every reader moves the
// time stamps that follow one so that the programme runs on.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVPacket;

struct TsTimeline {
    struct Segment {
        int64_t pos = 0;                  // byte of the file where this stretch of the clock begins
        double shift = 0.0;               // seconds added to its time stamps
        double rawFrom = 0.0, rawTo = 0.0;   // the time stamps found in it
    };
    std::vector<Segment> segments;
    double duration = 0.0;                // of the whole programme, restarts joined

    // Moves the time stamps of a packet just read. `current` is the reader's own memory of where it is (start at 0).
    void Apply(const AVFormatContext* fmt, AVPacket* pkt, size_t& current) const;
};

// For transport, program and raw video streams: restarts and the real length. Null for any other container. The answer is remembered while the
// file does not change; the first call reads the whole file.
std::shared_ptr<const TsTimeline> TimelineOf(const std::string& utf8Path, const AVFormatContext* fmt);

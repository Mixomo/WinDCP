// Time spent in each stage of a conversion, added up over all threads. Printed only with WINDCP_PROFILE set.
#pragma once

#include <atomic>
#include <chrono>

namespace stage {

enum Id { Decode, Wait, WriteMxf, Convert, Encode, Split, CpuRedo, Count };

inline std::atomic<long long> nanos[Count];

struct Timer {
    Id id;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    explicit Timer(Id i) : id(i) {}
    ~Timer() { nanos[id] += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(); }
};

} // namespace stage

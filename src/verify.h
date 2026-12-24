// In-app DCP verification: structure (ASSETMAP, PKL, CPL), hashes and sizes, MXF essence and a semantic
// check of the JPEG 2000 codestreams against the DCI Cinema profile limits, sound and subtitle assets.
// Not a substitute for a certified validator (no signature, encryption or KDM checks).
#pragma once

#include <atomic>
#include <chrono>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct VerifyResult {
    int errors = 0;
    int warnings = 0;
    int checks = 0;
    bool cancelled = false;
    double seconds = 0.0;      // what it took, pauses left out
    long long frames = 0;      // picture frames checked
    bool Ok() const { return errors == 0 && !cancelled; }
};

// Shared with the thread that verifies: it advances `done` towards `total` (bytes), waits on `pause` and stops on `cancel`.
struct VerifyControl {
    std::atomic<bool> cancel{false};
    std::wstring keyPath;                     // a KDM or key file for an encrypted DCP, besides the one next to it
    std::atomic<bool> pause{false};   // the check waits while it is set
    std::atomic<uint64_t> done{0}, total{0};
    // The two readers, which run side by side: the check is over when the slower one is. Each has half of `total`.
    std::atomic<uint64_t> hashDone{0}, essenceDone{0};
    std::atomic<bool> essenceOver{false};
    std::atomic<long long> frames{0}, framesTotal{0};           // picture frames checked, out of those the compositions play
    std::atomic<long long> startMs{0}, endMs{0}, pausedMs{0}, pauseFromMs{0};   // the clock of the check

    // Seconds still to go, below 0 while it cannot be told. From the speed of the last half minute, not of the whole
    // check: the files differ and the disk does not keep one speed. To be called from one thread (the interface's).
    double Remaining() const {
        const double now = Elapsed(), half = (double)total / 2.0;
        if (etaStart != startMs) { etaStart = startMs; marks.clear(); eta = -1.0; etaAt = 0.0; }
        if (half <= 0) return -1.0;
        const Mark here{now, (double)hashDone, (double)essenceDone};
        if (marks.empty() || now - marks.back().t >= 0.5) marks.push_back(here);
        while (marks.size() > 2 && now - marks.front().t > 30.0) marks.erase(marks.begin());
        const double span = now - marks.front().t;
        if (span < 3.0) return eta;
        auto left = [&](double read, double before) {
            const double rest = std::max(0.0, half - read), rate = read > before ? (read - before) / span : read / std::max(now, 1.0);
            return rest <= 0 ? 0.0 : rate > 0 ? rest / rate : -1.0;
        };
        const double a = left(here.hash, marks.front().hash), b = essenceOver ? 0.0 : left(here.essence, marks.front().essence);
        if (a < 0 || b < 0) return eta;
        const double fresh = std::max(a, b);
        if (eta < 0) { eta = fresh; etaAt = now; }
        else if (now - etaAt >= 0.5) {   // counts down on its own and leans towards the new figure, so it does not jump
            eta = std::max(0.0, eta - (now - etaAt)) * 0.8 + fresh * 0.2;
            etaAt = now;
        }
        return eta;
    }
    struct Mark { double t, hash, essence; };
    mutable std::vector<Mark> marks;
    mutable double eta = -1.0, etaAt = 0.0;
    mutable long long etaStart = 0;

    static long long NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    double Elapsed() const {   // seconds working, pauses left out
        const long long from = startMs;
        if (!from) return 0.0;
        const long long held = pauseFromMs, till = endMs ? (long long)endMs : (held ? held : NowMs());
        return (double)std::max(0LL, till - from - pausedMs) / 1000.0;
    }
};

using VerifyLog = std::function<void(const std::string&)>;

// `folder` is the DCP folder. Findings and a summary are sent to `log`.
VerifyResult VerifyDcp(const std::wstring& folder, const VerifyLog& log, VerifyControl* control = nullptr);

// Writes an HTML report of a verification already made: its lines, and the JPEG 2000 bit rate of every reel.
bool SaveVerifyReport(const std::wstring& folder, const std::wstring& htmlPath, const std::vector<std::string>& lines, const VerifyResult& result, std::string& err, const VerifyControl* control = nullptr);

// Verifies the DCP and writes an HTML report: findings, and the JPEG 2000 bit rate of every reel.
bool WriteVerifyReport(const std::wstring& folder, const std::wstring& htmlPath, std::string& err);

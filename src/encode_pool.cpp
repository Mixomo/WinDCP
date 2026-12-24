#include "i18n.h"
#include "encode_pool.h"
#include "gpu_j2k.h"
#include "j2k_encoder.h"
#include "stage_clock.h"

#include <cuda_runtime.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace {

// Graphics memory one worker needs (converter planes and encoder buffers), with room to spare.
size_t WorkerVramMb(bool is4k) { return is4k ? 1400 : 500; }
const size_t kReserveMb = 1024;   // left for the desktop, the monitor and a DCP player
const int kMaxWorkers = 8;
// Each picture starts its rate control from what the picture kHintLag submissions earlier ended with. A fixed distance,
// not "the worker's last one", so the same input always gives the same codestreams however the threads are scheduled.
// Half a second at 24 fps: at least the number of workers, so none of them waits for another in normal running, and one
// group of pictures of much delivery video, whose pictures then start from one of their own kind.
const size_t kHintLag = 12;

} // namespace

struct EncodePool::Impl {
    EncodePoolSettings set;
    std::mutex m;
    std::condition_variable work, done, opened;
    std::deque<std::shared_ptr<EncodeFrame>> todo, order;
    std::deque<std::shared_ptr<EncodeFrame>> recent;   // the last submissions, for their rate control results
    std::vector<std::thread> threads;
    bool stop = false;
    int starting = 0, ready = 0;
    std::string openError, note;
    size_t freeMb = 0;
    int64_t attempts = 0, guards = 0;
    int activeW = 0, activeH = 0;

    void Run();
};

void EncodePool::Impl::Run() {
    GpuConverter gpu;
    GpuJ2kEncoder enc;
    J2kEncoder cpu;   // the few 2K frames the GPU cannot write with one guard bit
    std::string err;
    const bool ok = gpu.Init(err) &&
                    enc.Open(set.canvasW, set.canvasH, set.is4k, set.codedRate, gpu.Stream(), err, set.maxMbps) &&
                    cpu.Open(set.canvasW, set.canvasH, set.is4k, set.codedRate, err, set.maxMbps);
    {
        std::lock_guard<std::mutex> l(m);
        --starting;
        if (ok) { ++ready; note = enc.Note(); }
        else openError = err;
    }
    opened.notify_all();
    if (!ok) return;

    std::shared_ptr<const PictureOptions> current;
    XyzPlanes planes{cpu.PlaneX(), cpu.PlaneY(), cpu.PlaneZ()};
    while (true) {
        std::shared_ptr<EncodeFrame> f;
        {
            std::unique_lock<std::mutex> l(m);
            work.wait(l, [&] { return stop || !todo.empty(); });
            if (stop) return;
            f = todo.front();
            todo.pop_front();
            // Pictures are taken in order, so the one waited for is already being worked on or done.
            if (const std::shared_ptr<EncodeFrame> from = std::move(f->hintFrom)) {
                done.wait(l, [&] { return stop || from->done; });
                if (stop) return;
                for (size_t i = 0; i < f->views.size() && i < from->views.size(); ++i) f->views[i].rate = from->views[i].rate;
            }
        }
        bool good = true;
        int attemptsHere = 0, guardsHere = 0;
        if (f->options != current) {
            good = gpu.SetOptions(*f->options, f->err);
            current = good ? f->options : nullptr;
        }
        gpu.SetFade(f->fade);
        for (EncodeView& v : f->views) {
            if (!good) break;
            gpu.SetEyeRatio(v.eyeRatio);
            enc.SetRateHint(v.rate);
            { stage::Timer tm(stage::Convert); good = gpu.ConvertDevice(v.yuv, set.canvasW, set.canvasH, f->err); }
            if (!good) break;
            const int32_t* dev[3] = {gpu.DevicePlane(0), gpu.DevicePlane(1), gpu.DevicePlane(2)};
            good = enc.Encode(dev, v.codestream, f->err);
            attemptsHere += enc.Attempts();
            v.rate = enc.RateHint();
            // RDD 52 wants one guard bit in 2K: the few frames the GPU cannot write so are encoded again on the CPU
            if (good && enc.LastKeptGuards()) {
                ++guardsHere;
                stage::Timer tm(stage::CpuRedo);
                good = gpu.Convert(v.yuv, set.canvasW, set.canvasH, planes, f->err) && cpu.Encode(v.codestream, f->err);
            }
            v.keep.reset();
        }
        {
            std::lock_guard<std::mutex> l(m);
            attempts += attemptsHere;
            guards += guardsHere;
            activeW = std::max(activeW, gpu.ActiveWidth());
            activeH = std::max(activeH, gpu.ActiveHeight());
            f->ok = good;
            f->done = true;
        }
        done.notify_all();
    }
}

EncodePool::EncodePool() : m_impl(new Impl) {}

EncodePool::~EncodePool() {
    {
        std::lock_guard<std::mutex> l(m_impl->m);
        m_impl->stop = true;
    }
    m_impl->work.notify_all();
    for (std::thread& t : m_impl->threads) t.join();
}

bool EncodePool::Open(const EncodePoolSettings& s, std::string& why) {
    Impl& im = *m_impl;
    im.set = s;
    if (!GpuJ2kAvailable(why)) return false;
    size_t freeBytes = 0, totalBytes = 0;
    if (cudaSetDevice(PickCudaDevice()) == cudaSuccess && cudaMemGetInfo(&freeBytes, &totalBytes) == cudaSuccess) im.freeMb = freeBytes >> 20;

    int n = s.workers;
    if (n <= 0) {
        const size_t usable = im.freeMb > kReserveMb ? im.freeMb - kReserveMb : 0;
        const int byMemory = (int)(usable / WorkerVramMb(s.is4k));
        const int byCpu = (int)std::thread::hardware_concurrency() / 2;   // the other half decodes the source
        n = std::min({byMemory, byCpu, kMaxWorkers});
    }
    n = std::clamp(n, 1, 32);

    {
        std::lock_guard<std::mutex> l(im.m);
        im.starting = n;
    }
    for (int i = 0; i < n; ++i) im.threads.emplace_back([&im] { im.Run(); });
    std::unique_lock<std::mutex> l(im.m);
    im.opened.wait(l, [&] { return im.starting == 0; });
    if (im.ready == 0) { why = im.openError; return false; }
    return true;
}

int EncodePool::Workers() const { return m_impl->ready; }
const std::string& EncodePool::Note() const { return m_impl->note; }
size_t EncodePool::FreeVramMb() const { return m_impl->freeMb; }

void EncodePool::Submit(std::shared_ptr<EncodeFrame> f) {
    {
        Impl& im = *m_impl;
        std::lock_guard<std::mutex> l(im.m);
        if (im.recent.size() >= kHintLag) {
            f->hintFrom = std::move(im.recent.front());
            im.recent.pop_front();
        }
        im.recent.push_back(f);
        m_impl->order.push_back(f);
        m_impl->todo.push_back(std::move(f));
    }
    m_impl->work.notify_one();
}

size_t EncodePool::Pending() const {
    std::lock_guard<std::mutex> l(m_impl->m);
    return m_impl->order.size();
}

std::shared_ptr<EncodeFrame> EncodePool::Take() {
    Impl& im = *m_impl;
    std::unique_lock<std::mutex> l(im.m);
    if (im.order.empty()) return nullptr;
    im.done.wait(l, [&] { return im.order.front()->done; });
    std::shared_ptr<EncodeFrame> f = im.order.front();
    im.order.pop_front();
    return f;
}

int64_t EncodePool::Attempts() const { std::lock_guard<std::mutex> l(m_impl->m); return m_impl->attempts; }
int64_t EncodePool::GuardFrames() const { std::lock_guard<std::mutex> l(m_impl->m); return m_impl->guards; }
int EncodePool::ActiveWidth() const { std::lock_guard<std::mutex> l(m_impl->m); return m_impl->activeW; }
int EncodePool::ActiveHeight() const { std::lock_guard<std::mutex> l(m_impl->m); return m_impl->activeH; }

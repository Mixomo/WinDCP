// Produces items on its own thread, a few ahead of the consumer: decoding a source overlaps with everything done
// with its frames, whatever the format.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

template <class T> class ReadAhead {
public:
    // `make(i, item)` fills item i of `count`; false ends the sequence early. At most `depth` items wait to be taken.
    ReadAhead(int64_t count, size_t depth, std::function<bool(int64_t, T&)> make)
        : m_thread([this, count, depth, make = std::move(make)] {
              for (int64_t i = 0; i < count; ++i) {
                  T item;
                  if (!make(i, item)) break;
                  std::unique_lock<std::mutex> l(m_mutex);
                  m_room.wait(l, [&] { return m_stop || m_items.size() < depth; });
                  if (m_stop) break;
                  m_items.push_back(std::move(item));
                  m_ready.notify_one();
              }
              std::lock_guard<std::mutex> l(m_mutex);
              m_finished = true;
              m_ready.notify_one();
          }) {}

    // Stops the thread (after the item it is making) and waits for it.
    void Stop() {
        {
            std::lock_guard<std::mutex> l(m_mutex);
            m_stop = true;
        }
        m_room.notify_one();
        if (m_thread.joinable()) m_thread.join();
    }
    ~ReadAhead() { Stop(); }

    ReadAhead(const ReadAhead&) = delete;
    ReadAhead& operator=(const ReadAhead&) = delete;

    // The next item in order; false when there are no more.
    bool Next(T& out) {
        std::unique_lock<std::mutex> l(m_mutex);
        m_ready.wait(l, [&] { return !m_items.empty() || m_finished; });
        if (m_items.empty()) return false;
        out = std::move(m_items.front());
        m_items.pop_front();
        m_room.notify_one();
        return true;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_room, m_ready;
    std::deque<T> m_items;
    bool m_stop = false, m_finished = false;
    std::thread m_thread;   // last: it starts when everything above exists
};

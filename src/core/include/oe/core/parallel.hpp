#pragma once
// Runs independent pieces of work on every core. For loading and tools: it starts threads of its
// own, so it is not for work of a frame or a tick.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace oe {

// Calls fn(i) for every i below `count`, `grain` neighbours at a time, on up to `threads` threads
// (0: one per core), this one included. Returns when all are done. The first exception stops the
// rest and is thrown again here.
template <typename Fn>
void parallel_for(std::size_t count, Fn&& fn, std::size_t grain = 1, unsigned threads = 0) {
    grain = std::max<std::size_t>(grain, 1);
    std::atomic<std::size_t> next{0};
    std::exception_ptr error;
    std::mutex error_lock;
    const auto work = [&]() noexcept {
        try {
            for (std::size_t i = next.fetch_add(grain); i < count; i = next.fetch_add(grain)) {
                for (std::size_t k = i; k < std::min(i + grain, count); ++k) {
                    fn(k);
                }
            }
        } catch (...) {
            next = count;
            const std::scoped_lock lock(error_lock);
            if (!error) {
                error = std::current_exception();
            }
        }
    };
    const std::size_t pieces = (count + grain - 1) / grain;
    const std::size_t wanted =
        std::min<std::size_t>(threads != 0 ? threads : std::max(1u, std::thread::hardware_concurrency()), pieces);
    std::vector<std::thread> pool;
    try {
        for (std::size_t t = 1; t < wanted; ++t) {
            pool.emplace_back(work);
        }
    } catch (...) {
        // No more threads to be had: those that started, and this one, do the work.
    }
    work();
    for (auto& t : pool) {
        t.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
}

} // namespace oe

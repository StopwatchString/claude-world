#ifndef CLAUDE_WORLD_UTIL_PARALLEL_H
#define CLAUDE_WORLD_UTIL_PARALLEL_H

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace util {

/// @brief Calls `work(i)` for every i in [0, count) on several threads and
///        waits for all of them. Leaves one core free for the main thread.
template <typename F>
void parallel_for(const uint32_t count, const F& work)
{
    const uint32_t cores = std::max(std::thread::hardware_concurrency(), 2u) - 1;
    const uint32_t workers = std::min({cores, count, 16u});
    std::atomic<uint32_t> next{0};
    const auto run = [&]() {
        for (uint32_t i = next.fetch_add(1); i < count; i = next.fetch_add(1))
            work(i);
    };
    std::vector<std::thread> threads;
    threads.reserve(workers);
    for (uint32_t t = 1; t < workers; ++t)
        threads.emplace_back(run);
    run();
    for (std::thread& thread : threads)
        thread.join();
}

} // namespace util

#endif // CLAUDE_WORLD_UTIL_PARALLEL_H

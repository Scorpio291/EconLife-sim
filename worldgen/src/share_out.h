#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace worldgen {

// Calls work(0) to work(count - 1), each once and in any order, on as many threads; 0 = as many
// as the machine has. What is thrown on any of them is thrown here. The viewer's build has no
// threads and does them in order.
template <typename Work>
void share_out(uint32_t count, uint32_t threads, const Work& work) {
#ifdef __EMSCRIPTEN__
    (void)threads;
    for (uint32_t k = 0; k < count; ++k)
        work(k);
#else
    std::atomic<uint32_t> next{0};
    std::mutex lock;
    std::exception_ptr failed;
    const auto run = [&]() {
        try {
            for (uint32_t k = next.fetch_add(1); k < count; k = next.fetch_add(1))
                work(k);
        } catch (...) {
            const std::lock_guard<std::mutex> hold(lock);
            failed = std::current_exception();
            next = count;
        }
    };
    if (threads == 0)
        threads = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> others;
    for (uint32_t k = 1; k < std::min(threads, count); ++k)
        others.emplace_back(run);
    run();
    for (std::thread& t : others)
        t.join();
    if (failed)
        std::rethrow_exception(failed);
#endif
}

}  // namespace worldgen

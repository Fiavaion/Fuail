// Work on many vertices or triangles that do not depend on each other, on all cores.
#pragma once

#include <algorithm>
#include <cstddef>
#include <thread>
#include <vector>

namespace fuail::fit::detail {

// Calls work(i) for each i below n, in no order.
template <typename Work>
void each(std::size_t n, const Work& work) {
    const std::size_t threads = std::max(1U, std::thread::hardware_concurrency());
    std::vector<std::thread> workers;
    workers.reserve(threads);
    for (std::size_t w = 0; w < threads; ++w) {
        workers.emplace_back([&, w] {
            for (std::size_t i = w; i < n; i += threads) {
                work(i);
            }
        });
    }
    for (std::thread& w : workers) {
        w.join();
    }
}

} // namespace fuail::fit::detail

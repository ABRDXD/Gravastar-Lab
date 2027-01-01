// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Small helpers shared by the looks and the effects.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace gravastar::rendering::detail {
inline std::uint64_t splitmix(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
inline double unit(std::uint64_t x) { return double(x >> 11) * 0x1.0p-53; }

// Runs body(i) for i in [0, n) on several threads. Bodies write disjoint
// data, so the result does not depend on the thread count.
template <class Body> void parallel(int n, unsigned threads, const Body &body) {
    threads = std::min<unsigned>(threads, unsigned(std::max(n, 1)));
    if (threads <= 1) {
        for (int i = 0; i < n; ++i)
            body(i);
        return;
    }
    std::atomic<int> next{0};
    std::vector<std::jthread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (int i; (i = next++) < n;)
                body(i);
        });
}
inline unsigned thread_count(unsigned requested) {
    return requested ? requested : std::max(1U, std::thread::hardware_concurrency());
}
inline std::uint32_t pack(const std::array<float, 3> &c) {
    std::uint32_t out = 0xff000000U;
    for (std::size_t k = 0; k < 3; ++k)
        out |= std::uint32_t(std::lround(255 * std::clamp(c[k], 0.F, 1.F))) << (8 * k);
    return out;
}
// Gaussian blur of one channel as three running-mean passes in each
// direction, so the cost does not grow with sigma. Edges repeat.
void blur(std::vector<float> &image, int width, int height, double sigma);
} // namespace gravastar::rendering::detail

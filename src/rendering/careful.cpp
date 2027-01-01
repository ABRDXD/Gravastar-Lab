// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/rendering/careful.hpp"
#include "gravastar/optics/chart.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace gravastar::rendering {
namespace o = optics;
namespace {
using Clock = std::chrono::steady_clock;
double seconds_since(Clock::time_point t) {
    return std::chrono::duration<double>(Clock::now() - t).count();
}
// body(first, last) over [0, count) in contiguous ranges. Items are
// independent, so the thread count never changes a result. The first
// exception is rethrown here.
template <class Body> void parallel_ranges(std::size_t count, const Body &body) {
    const std::size_t workers = std::clamp<std::size_t>(
        count / 256, 1, std::max(1U, std::thread::hardware_concurrency()));
    std::vector<std::exception_ptr> errors(workers);
    auto run = [&](std::size_t w) {
        try {
            body(count * w / workers, count * (w + 1) / workers);
        } catch (...) {
            errors[w] = std::current_exception();
        }
    };
    {
        std::vector<std::jthread> pool;
        for (std::size_t w = 1; w < workers; ++w)
            pool.emplace_back(run, w);
        run(0);
    }
    for (const auto &e : errors)
        if (e)
            std::rethrow_exception(e);
}
bool differs(const RayMark &a, const RayMark &b, const CarefulRule &rule) {
    return a.outcome != b.outcome || (a.outcome == o::Outcome::emitted &&
                                      std::abs(a.affine - b.affine) > rule.disk_affine);
}
} // namespace

std::size_t redo_risky(std::vector<RayMark> &marks, int width, int height, const CarefulRule &rule,
                       const std::function<bool(std::span<const std::uint32_t>)> &redo) {
    const std::size_t n = marks.size(), w = std::size_t(width), h = std::size_t(height);
    if (width < 1 || height < 1 || n != w * h || n > UINT32_MAX)
        throw std::invalid_argument("the marks do not fit the grid");
    if (!(rule.longest >= 0 && rule.longest <= 1))
        throw std::invalid_argument("the longest share must be in [0, 1]");
    // Rays above `limit` are the costliest share; at most `count` of them.
    std::vector<std::uint32_t> costs(n);
    std::transform(marks.begin(), marks.end(), costs.begin(), [](const RayMark &m) { return m.cost; });
    const std::size_t count =
        std::min(n - 1, std::size_t(std::llround(rule.longest * double(n))));
    const auto cut = costs.begin() + std::ptrdiff_t(n - 1 - count);
    std::nth_element(costs.begin(), cut, costs.end());
    const std::uint32_t limit = *cut;
    std::vector<char> listed(n, 0);
    std::size_t total = 0;
    for (bool first = true;; first = false) {
        std::vector<std::uint32_t> list;
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < w; ++x) {
                const std::size_t i = y * w + x;
                if (listed[i])
                    continue;
                bool risky = first && marks[i].cost > limit;
                for (std::size_t ny = y ? y - 1 : 0; ny <= std::min(y + 1, h - 1) && !risky; ++ny)
                    for (std::size_t nx = x ? x - 1 : 0; nx <= std::min(x + 1, w - 1) && !risky; ++nx)
                        risky = differs(marks[i], marks[ny * w + nx], rule);
                if (risky)
                    list.push_back(std::uint32_t(i));
            }
        if (list.empty())
            return total;
        for (const auto i : list)
            listed[i] = 1;
        total += list.size();
        if (!redo(list))
            return total;
    }
}

CarefulResult trace_careful(GpuTracer &fast, GpuTracer &accurate, const o::Scene &scene,
                            const RaySink &sink, const CarefulRule &rule,
                            const std::atomic<bool> *cancel, const MoreRays &more,
                            CarefulProgress *progress) {
    if (fast.precision() != GpuTracer::Precision::fp32 ||
        accurate.precision() != GpuTracer::Precision::fp64)
        throw std::invalid_argument("careful tracing needs an FP32 and an FP64 tracer, in that order");
    CarefulResult out;
    const std::size_t w = std::size_t(scene.width), n = w * std::size_t(scene.height);
    out.rays = n;
    std::vector<RayMark> marks(n);
    std::vector<char> redone(n, 0); // traced in FP64
    const auto camera = o::scene_observer(scene);
    const auto patch =
        scene.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
    // Traces the rays index(0) .. index(count - 1); false when cancelled.
    auto pass = [&](GpuTracer &tracer, const o::Scene &s, std::size_t count, const auto &index) {
        // FP64 chunks are about half a second of GPU work on an RTX 3050.
        const std::size_t chunk = &tracer == &fast ? 32768 : 4096;
        for (std::size_t first = 0; first < count; first += chunk) {
            const std::size_t size = std::min(chunk, count - first);
            std::vector<o::State> initial(size), start(size);
            parallel_ranges(size, [&](std::size_t a, std::size_t b) {
                for (std::size_t i = a; i < b; ++i) {
                    const std::size_t p = index(first + i);
                    initial[i] = o::scene_pixel(s, camera, int(p % w), int(p / w));
                    start[i] = o::transform_state(initial[i], o::Chart::boyer_lindquist, patch);
                }
            });
            const auto result = tracer.trace(s, start, patch, chunk, cancel);
            if (result.cancelled) {
                out.cancelled = true;
                return false;
            }
            (&tracer == &fast ? out.fast_gpu_milliseconds : out.careful_gpu_milliseconds) +=
                result.gpu_milliseconds;
            out.preparation_milliseconds += result.preparation_milliseconds;
            for (std::size_t r = 0; r < out.fallback.size(); ++r)
                out.fallback[r] += result.fallback[r];
            parallel_ranges(size, [&](std::size_t a, std::size_t b) {
                for (std::size_t i = a; i < b; ++i) {
                    const auto &t = result.rays[i].trace;
                    const std::size_t p = index(first + i);
                    marks[p] = {t.outcome, float(t.final.affine), std::uint32_t(t.rhs_calls)};
                    redone[p] = &tracer == &accurate;
                    sink(p, camera.frame, initial[i], t);
                }
            });
            if (progress)
                (&tracer == &fast ? progress->done : progress->redone) += size;
        }
        return true;
    };
    auto begin = Clock::now();
    const bool traced = pass(fast, o::with_tolerance(scene, careful_fast_tolerance), n,
                             [](std::size_t i) { return i; });
    out.fast_seconds = seconds_since(begin);
    if (!traced)
        return out;
    begin = Clock::now();
    out.redone = redo_risky(marks, scene.width, scene.height, rule,
                            [&](std::span<const std::uint32_t> list) {
                                if (progress)
                                    progress->risky += list.size();
                                return pass(accurate, scene, list.size(),
                                            [&](std::size_t i) { return std::size_t(list[i]); });
                            });
    while (more && !out.cancelled) {
        std::vector<std::uint32_t> list;
        for (const auto i : more())
            if (i >= n)
                throw std::out_of_range("a ray outside the grid was asked for");
            else if (!redone[i])
                list.push_back(i);
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
        if (list.empty())
            break;
        out.redone += list.size();
        if (progress)
            progress->risky += list.size();
        pass(accurate, scene, list.size(), [&](std::size_t i) { return std::size_t(list[i]); });
    }
    out.careful_seconds = seconds_since(begin);
    return out;
}
} // namespace gravastar::rendering

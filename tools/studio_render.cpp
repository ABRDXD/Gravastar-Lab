// SPDX-License-Identifier: GPL-3.0-or-later
#include "studio_render.hpp"
#include <algorithm>
#include <chrono>
#include <exception>
#include <numbers>

namespace gravastar::studio {
namespace o = optics;
namespace {
// Calls body(first, last) over [0, count) in contiguous ranges on several
// threads. Items must be independent, so the result does not depend on the
// thread count. The first exception is rethrown here.
template <class Body> void parallel_ranges(std::size_t count, const Body &body) {
    constexpr std::size_t smallest = 256; // below this a thread costs more than it saves
    const std::size_t workers = std::clamp<std::size_t>(
        count / smallest, 1, std::max(1U, std::thread::hardware_concurrency()));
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
} // namespace

ProgressiveRender::ProgressiveRender(std::string fp64_spirv, std::string fp32_spirv)
    : fp64_spirv_(std::move(fp64_spirv)), fp32_spirv_(std::move(fp32_spirv)),
      worker_([this](std::stop_token stop) { run(stop); }) {}

ProgressiveRender::~ProgressiveRender() {
    worker_.request_stop(); // before cancel_: run() checks them in the other order
    cancel_ = true;
    wake_.notify_all();
}

void ProgressiveRender::start(RenderJob job) {
    std::lock_guard lock(mutex_);
    pending_ = std::move(job);
    // The current job stops at its next chunk, or once its first picture is up:
    // otherwise a drag, which restarts every frame, would never show one.
    if (shown_)
        cancel_ = true;
    wake_.notify_all();
}

bool ProgressiveRender::fetch(std::vector<std::uint32_t> &pixels, int &width, int &height) {
    std::lock_guard lock(mutex_);
    if (version_ == fetched_ || pixels_.empty())
        return false;
    pixels = pixels_;
    width = width_;
    height = height_;
    fetched_ = version_;
    return true;
}

RenderStatus ProgressiveRender::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void ProgressiveRender::run(std::stop_token stop) {
    std::optional<rendering::GpuTracer> accurate, fast;
    auto tracer_for = [&](Maths maths) -> rendering::GpuTracer & {
        const bool fp32 = maths == Maths::fast;
        auto &tracer = fp32 ? fast : accurate;
        if (!tracer) {
            rendering::vulkan::ComputeOptions options;
            options.validation = rendering::vulkan::ValidationMode::automatic;
            try {
                tracer.emplace((fp32 ? fp32_spirv_ : fp64_spirv_).c_str(), options,
                               fp32 ? rendering::GpuTracer::Precision::fp32
                                    : rendering::GpuTracer::Precision::fp64);
            } catch (const std::exception &e) {
                throw std::runtime_error(std::string("GPU tracer unavailable: ") + e.what());
            }
        }
        return *tracer;
    };
    while (!stop.stop_requested()) {
        RenderJob job;
        std::uint64_t generation;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [&] { return pending_.has_value(); });
            if (stop.stop_requested())
                return;
            job = std::move(*pending_);
            pending_.reset();
            cancel_ = false;
            if (stop.stop_requested())
                cancel_ = true; // the destructor's own cancel may just have been cleared
            generation = ++generation_;
            shown_ = false; // the previous picture stays up until this job has one
            status_ = {};
            status_.generation = generation;
            status_.rays_total = std::size_t(job.scene.width) * job.scene.height;
            status_.running = true;
        }
        try {
            job.scene = with_maths(job.scene, job.maths);
            render(job, generation, tracer_for(job.maths));
        } catch (const std::exception &e) {
            std::lock_guard lock(mutex_);
            status_.error = e.what();
            status_.running = false;
            clear_picture(job.scene); // not the previous scene's picture under this error
        }
    }
}

void ProgressiveRender::clear_picture(const o::Scene &s) {
    pixels_.assign(std::size_t(s.width) * s.height, 0xff100c0cU);
    width_ = s.width;
    height_ = s.height;
    shown_ = true;
    ++version_;
}

void ProgressiveRender::render(const RenderJob &job, std::uint64_t generation,
                               rendering::GpuTracer &tracer) {
    const auto &s = job.scene;
    const int w = s.width, h = s.height;
    const auto patch =
        s.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
    const auto begin = std::chrono::steady_clock::now();
    std::vector<char> traced(std::size_t(w) * h, 0);
    // Work between cancel checks: about 0.25 s of FP64 GPU work. FP32 steps are
    // far cheaper, so larger chunks spend less time on per-batch overhead.
    const std::size_t chunk = job.maths == Maths::fast ? 16384 : 2048;
    // The camera frame is the same for every pixel; computing it once gives
    // the same launch states and samples bit for bit.
    const auto camera = o::scene_observer(s);
    for (int level : {16, 8, 4, 2, 1}) {
        std::vector<int> xs, ys;
        for (int y = 0; y < h; y += level)
            for (int x = 0; x < w; x += level)
                if (!traced[std::size_t(y) * w + x]) {
                    xs.push_back(x);
                    ys.push_back(y);
                }
        {
            std::lock_guard lock(mutex_);
            status_.level = level;
        }
        for (std::size_t first = 0; first < xs.size(); first += chunk) {
            if (cancel_)
                return;
            const std::size_t count = std::min(chunk, xs.size() - first);
            std::vector<o::State> initial(count), start(count);
            for (std::size_t i = 0; i < count; ++i) {
                initial[i] = o::scene_pixel(s, camera, xs[first + i], ys[first + i]);
                start[i] = o::transform_state(initial[i], o::Chart::boyer_lindquist, patch);
            }
            const auto result = tracer.trace(s, start, patch, chunk, &cancel_);
            if (result.cancelled)
                return;
            std::vector<std::uint32_t> colours(count);
            std::size_t tangent = 0;
            for (const auto &ray : result.rays)
                tangent += !ray.trace.tangencies.empty();
            parallel_ranges(count, [&](std::size_t begin_ray, std::size_t end_ray) {
                for (std::size_t i = begin_ray; i < end_ray; ++i) {
                    const auto &t = result.rays[i].trace;
                    const auto c = o::sample_color(
                        t.outcome, o::ray_sample(s, camera.frame, initial[i], t));
                    colours[i] = 0xff000000U | std::uint32_t(c[2]) << 16 | std::uint32_t(c[1]) << 8 |
                                 std::uint32_t(c[0]);
                }
            });
            std::lock_guard lock(mutex_);
            if (generation != generation_)
                return;
            if (!shown_)
                clear_picture(s);
            for (std::size_t i = 0; i < count; ++i) {
                const int x0 = xs[first + i], y0 = ys[first + i];
                traced[std::size_t(y0) * w + x0] = 1;
                // Fill the block this sample stands for; finer levels overwrite it.
                for (int y = y0; y < std::min(h, y0 + level); ++y)
                    for (int x = x0; x < std::min(w, x0 + level); ++x)
                        if (level == 1 || !traced[std::size_t(y) * w + x] || (x == x0 && y == y0))
                            pixels_[std::size_t(y) * w + x] = colours[i];
            }
            status_.rays_done += count;
            status_.gpu_milliseconds += result.gpu_milliseconds;
            status_.preparation_milliseconds += result.preparation_milliseconds;
            for (std::size_t r = 0; r < 7; ++r)
                status_.fallback[r] += result.fallback[r];
            status_.near_tangent += tangent;
            status_.seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            ++version_;
            if (pending_)
                return; // a newer job waited only for this picture
        }
    }
    std::lock_guard lock(mutex_);
    if (generation == generation_) {
        status_.level = 0;
        status_.finished = true;
        status_.running = false;
    }
}
} // namespace gravastar::studio

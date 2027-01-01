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
// Rays per chunk, the work between two cancel checks: about 0.25 s of FP64 GPU
// work. FP32 steps are far cheaper, so larger chunks waste less on overhead.
std::size_t chunk_size(Maths maths) { return maths == Maths::fast ? 32768 : 2048; }

// Every `step`-th pixel of a map whose finest finished samples are that far
// apart, as a small map of its own.
rendering::LightMap thin_out(const rendering::LightMap &map, int step) {
    rendering::LightMap out;
    out.width = (map.width + step - 1) / step;
    out.height = (map.height + step - 1) / step;
    out.fov = map.fov;
    out.disk_inner = map.disk_inner;
    out.disk_outer = map.disk_outer;
    out.samples.reserve(std::size_t(out.width) * out.height);
    for (int y = 0; y < map.height; y += step)
        for (int x = 0; x < map.width; x += step)
            out.samples.push_back(map.samples[std::size_t(y) * map.width + x]);
    if (!map.gas.empty())
        for (int y = 0; y < map.height; y += step)
            for (int x = 0; x < map.width; x += step)
                out.gas.push_back(map.gas[std::size_t(y) * map.width + x]);
    return out;
}
// Stretches an image whose pixel (x, y) belongs at (x * step, y * step).
std::vector<std::uint32_t> enlarge(const std::vector<std::uint32_t> &in, int in_width, int in_height,
                                   int step, int width, int height) {
    std::vector<std::uint32_t> out(std::size_t(width) * height);
    parallel_ranges(out.size(), [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) {
            const int x = int(i % std::size_t(width)), y = int(i / std::size_t(width));
            const int x0 = x / step, y0 = y / step;
            const int x1 = std::min(x0 + 1, in_width - 1), y1 = std::min(y0 + 1, in_height - 1);
            const auto tx = std::uint32_t(x % step), ty = std::uint32_t(y % step);
            const auto whole = std::uint32_t(step);
            const std::uint32_t a = in[std::size_t(y0) * in_width + x0],
                                b = in[std::size_t(y0) * in_width + x1],
                                c = in[std::size_t(y1) * in_width + x0],
                                d = in[std::size_t(y1) * in_width + x1];
            std::uint32_t pixel = 0xff000000U;
            for (int k = 0; k < 24; k += 8) {
                auto part = [k](std::uint32_t v) { return v >> k & 255U; };
                const std::uint32_t sum =
                    (part(a) * (whole - tx) + part(b) * tx) * (whole - ty) +
                    (part(c) * (whole - tx) + part(d) * tx) * ty;
                pixel |= (sum + whole * whole / 2) / (whole * whole) << k;
            }
            out[i] = pixel;
        }
    });
    return out;
}
} // namespace

ProgressiveRender::ProgressiveRender(std::string fp64_spirv, std::string fp32_spirv)
    : fp64_spirv_(std::move(fp64_spirv)), fp32_spirv_(std::move(fp32_spirv)),
      worker_([this](std::stop_token stop) { run(stop); }) {}

ProgressiveRender::~ProgressiveRender() {
    worker_.request_stop(); // before cancel_: run() checks them in the other order
    cancel_ = true;
    still_progress_.cancel = true;
    wake_.notify_all();
}

void ProgressiveRender::start(RenderJob job) {
    std::lock_guard lock(mutex_);
    look_ = job.look;
    effects_ = job.effects;
    recolour_ = false;
    pending_ = std::move(job);
    // The current job stops at its next chunk, or once its first picture is up:
    // otherwise a drag, which restarts every frame, would never show one.
    if (shown_)
        cancel_ = true;
    wake_.notify_all();
}

void ProgressiveRender::set_look(rendering::Look look, const rendering::Effects &effects) {
    std::lock_guard lock(mutex_);
    look_ = look; // a running job picks it up at its next image
    effects_ = effects;
    if (pending_) {
        pending_->look = look;
        pending_->effects = effects;
    }
    recolour_ = true;
    wake_.notify_all();
}

void ProgressiveRender::start_still(StillJob job) {
    std::lock_guard lock(mutex_);
    if (still_status_.running)
        return;
    still_ = std::move(job);
    still_status_ = {};
    still_status_.running = true;
    still_progress_.done = 0;
    still_progress_.total = 0;
    still_progress_.careful.done = 0;
    still_progress_.careful.redone = 0;
    still_progress_.careful.risky = 0;
    still_progress_.colouring = false;
    still_progress_.cancel = false;
    still_begin_ = std::chrono::steady_clock::now();
    cancel_ = true; // the view's job starts over after the picture
    wake_.notify_all();
}

void ProgressiveRender::cancel_still() { still_progress_.cancel = true; }

StillStatus ProgressiveRender::still_status() const {
    std::lock_guard lock(mutex_);
    auto out = still_status_;
    if (out.running) {
        out.done = still_progress_.done + still_progress_.careful.done;
        out.redone = still_progress_.careful.redone;
        out.risky = still_progress_.careful.risky;
        out.total = still_progress_.total;
        out.colouring = still_progress_.colouring;
        out.seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - still_begin_).count();
    }
    return out;
}

void ProgressiveRender::make_still(const StillJob &job, rendering::GpuTracer &tracer,
                                   rendering::GpuTracer *careful) {
    auto still = job.still;
    if (!careful) // careful maths loosens only its FP32 rays, by itself
        still.scene = with_maths(still.scene, job.maths);
    rendering::check_still_path(job.png); // before the long part, not after it
    const auto picture = rendering::render_still(tracer, still, still_progress_, careful);
    std::string message = "Cancelled. No picture was saved.";
    if (!picture.pixels.empty()) {
        rendering::save_still(job.png, picture, still, job.name, tracer.precision(),
                              tracer.device().name);
        message = "Saved " + job.png.string();
    }
    std::lock_guard lock(mutex_);
    still_status_.message = std::move(message);
    still_status_.seconds = picture.seconds;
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
    std::optional<RenderJob> done; // the finished job whose light map is kept
    while (!stop.stop_requested()) {
        RenderJob job;
        std::uint64_t generation;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [&] { return still_ || pending_ || (recolour_ && done); });
            if (stop.stop_requested())
                return;
            if (still_) {
                const auto still = std::move(*still_);
                still_.reset();
                lock.unlock();
                std::string error;
                try {
                    const bool careful = still.careful && still.maths == Maths::fast;
                    make_still(still, tracer_for(still.maths),
                               careful ? &tracer_for(Maths::accurate) : nullptr);
                } catch (const std::exception &e) {
                    error = e.what();
                }
                lock.lock();
                cancel_ = false;
                still_status_.running = false;
                if (!error.empty()) {
                    still_status_.failed = true;
                    still_status_.message = "No picture was saved: " + error;
                }
                continue;
            }
            recolour_ = false;
            if (!pending_) {
                generation = generation_;
                lock.unlock();
                std::string error;
                try {
                    finish(*done, generation, tracer_for(done->maths));
                } catch (const std::exception &e) {
                    error = e.what();
                }
                lock.lock();
                if (!error.empty())
                    status_.error = error;
                if (still_)
                    recolour_ = true; // a picture may have cut this short
                continue;
            }
            done.reset();
            job = std::move(*pending_);
            pending_.reset();
            cancel_ = false;
            if (stop.stop_requested())
                cancel_ = true; // the destructor's own cancel may just have been cleared
            generation = ++generation_;
            shown_ = false; // the previous picture stays up until this job has one
            const auto shown_look = status_.look; // of the picture that stays up
            status_ = {};
            status_.look = shown_look;
            status_.generation = generation;
            status_.rays_total = std::size_t(job.scene.width) * job.scene.height;
            status_.running = true;
        }
        try {
            job.scene = with_maths(job.scene, job.maths);
            map_ = rendering::make_light_map(job.scene);
            if (job.gas) {
                job.scene.settings.disk = false; // light passes through the gas
                map_.gas.resize(map_.samples.size());
                map_.disk_inner = job.gas->inner;
                map_.disk_outer = job.gas->outer;
            }
            render(job, generation, tracer_for(job.maths));
            if (status().finished && !cancel_) {
                done = std::move(job);
            } else {
                std::lock_guard lock(mutex_);
                if (still_ && !pending_) { // stopped only to make a picture: start over later
                    job.look = look_;
                    job.effects = effects_;
                    pending_ = std::move(job);
                }
            }
        } catch (const std::exception &e) {
            std::lock_guard lock(mutex_);
            status_.error = e.what();
            status_.running = false;
            clear_picture(job.scene); // not the previous scene's picture under this error
        }
    }
}

bool ProgressiveRender::publish(std::uint64_t generation, bool stars, int step) {
    rendering::Look look;
    rendering::DevelopOptions options{.stars = stars};
    {
        std::lock_guard lock(mutex_);
        look = look_;
        options.effects = effects_;
    }
    const auto begin = std::chrono::steady_clock::now();
    std::vector<std::uint32_t> image;
    if (step > 1 && look != rendering::Look::plain) {
        // Unfinished: colour only the samples there are, not every copy.
        const auto small = thin_out(map_, step);
        image = enlarge(rendering::develop(small, look, options), small.width,
                        small.height, step, map_.width, map_.height);
    } else {
        image = rendering::develop(map_, look, options);
    }
    std::lock_guard lock(mutex_);
    if (generation != generation_)
        return false;
    pixels_ = std::move(image);
    width_ = map_.width;
    height_ = map_.height;
    shown_ = true;
    status_.look = look;
    status_.colour_seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    status_.all_colour_seconds += status_.colour_seconds;
    ++version_;
    return true;
}

std::vector<rendering::LightSample>
ProgressiveRender::trace_pixels(const o::Scene &s, const RenderJob &job,
                                const std::vector<std::array<int, 2>> &pixels,
                                std::vector<rendering::GasSample> &gas_out,
                                rendering::GpuTracer &tracer, std::uint64_t generation) {
    const std::size_t chunk = chunk_size(job.maths);
    gas_out.resize(job.gas ? pixels.size() : 0);
    const auto patch =
        s.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
    // The camera frame is the same for every pixel; computing it once gives
    // the same launch states and samples bit for bit.
    const auto camera = o::scene_observer(s);
    std::vector<rendering::LightSample> out(pixels.size());
    for (std::size_t first = 0; first < pixels.size(); first += chunk) {
        const std::size_t count = std::min(chunk, pixels.size() - first);
        std::vector<o::State> initial(count), start(count);
        auto begin = std::chrono::steady_clock::now();
        parallel_ranges(count, [&](std::size_t begin_ray, std::size_t end_ray) {
            for (std::size_t i = begin_ray; i < end_ray; ++i) {
                initial[i] = o::scene_pixel(s, camera, pixels[first + i][0], pixels[first + i][1]);
                start[i] = o::transform_state(initial[i], o::Chart::boyer_lindquist, patch);
            }
        });
        double light_seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        if (cancel_)
            return {};
        const auto result = job.gas ? tracer.trace(s, start, patch, *job.gas, chunk, &cancel_)
                                    : tracer.trace(s, start, patch, chunk, &cancel_);
        if (result.cancelled)
            return {};
        begin = std::chrono::steady_clock::now();
        std::size_t tangent = 0, unresolved = 0;
        for (const auto &ray : result.rays) {
            tangent += !ray.trace.tangencies.empty();
            const auto outcome = ray.trace.outcome;
            unresolved += !ray.hidden && outcome != o::Outcome::escaped && outcome != o::Outcome::emitted &&
                          outcome != o::Outcome::capture_surface;
        }
        parallel_ranges(count, [&](std::size_t begin_ray, std::size_t end_ray) {
            for (std::size_t i = begin_ray; i < end_ray; ++i)
                if (result.rays[i].hidden)
                    out[first + i].kind = rendering::LightSample::Kind::dark;
                else
                    out[first + i] =
                        rendering::light_sample(s, camera.frame, initial[i], result.rays[i].trace);
            if (job.gas)
                for (std::size_t i = begin_ray; i < end_ray; ++i)
                    gas_out[first + i] = result.rays[i].gas;
        });
        light_seconds +=
            std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        std::lock_guard lock(mutex_);
        if (generation != generation_)
            return {};
        status_.light_seconds += light_seconds;
        status_.fallback_seconds += result.fallback_seconds;
        status_.gpu_milliseconds += result.gpu_milliseconds;
        status_.preparation_milliseconds += result.preparation_milliseconds;
        for (std::size_t r = 0; r < 7; ++r)
            status_.fallback[r] += result.fallback[r];
        status_.near_tangent += tangent;
        status_.unresolved += unresolved;
    }
    return out;
}

void ProgressiveRender::finish(const RenderJob &job, std::uint64_t generation,
                               rendering::GpuTracer &tracer) {
    bool plain;
    {
        std::lock_guard lock(mutex_);
        plain = look_ == rendering::Look::plain;
    }
    if (!plain && map_.edges.empty()) {
        // Show it now; edges and stars come next. In Fast they take a moment, so
        // a quarter of the pixels will do until then.
        if (!publish(generation, false, job.maths == Maths::fast ? 2 : 1))
            return;
        const auto edges = rendering::find_edges(map_);
        // Pixel (2x+i, 2y+j) of a scene twice the size is the quarter point
        // (i, j) of pixel (x, y).
        auto fine = job.scene;
        fine.width *= 2;
        fine.height *= 2;
        std::vector<std::array<int, 2>> pixels;
        pixels.reserve(4 * edges.size());
        for (const auto e : edges)
            for (int j = 0; j < 4; ++j)
                pixels.push_back({2 * (int(e) % map_.width) + (j & 1),
                                  2 * (int(e) / map_.width) + (j >> 1)});
        std::vector<rendering::GasSample> gas;
        auto samples = trace_pixels(fine, job, pixels, gas, tracer, generation);
        if (samples.size() != pixels.size())
            return; // cancelled: a new job is waiting
        map_.edges = edges;
        map_.edge_samples = std::move(samples);
        map_.edge_gas = std::move(gas);
        std::lock_guard lock(mutex_);
        if (generation == generation_)
            status_.edge_rays = pixels.size();
    }
    publish(generation, true);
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
    const auto begin = std::chrono::steady_clock::now();
    std::vector<char> traced(std::size_t(w) * h, 0);
    const std::size_t chunk = chunk_size(job.maths);
    for (int level : {16, 8, 4, 2, 1}) {
        std::vector<std::array<int, 2>> pixels;
        for (int y = 0; y < h; y += level)
            for (int x = 0; x < w; x += level)
                if (!traced[std::size_t(y) * w + x])
                    pixels.push_back({x, y});
        {
            std::lock_guard lock(mutex_);
            status_.level = level;
        }
        for (std::size_t first = 0; first < pixels.size(); first += chunk) {
            const std::vector<std::array<int, 2>> part(
                pixels.begin() + std::ptrdiff_t(first),
                pixels.begin() + std::ptrdiff_t(std::min(first + chunk, pixels.size())));
            std::vector<rendering::GasSample> gas;
            const auto samples = trace_pixels(s, job, part, gas, tracer, generation);
            if (samples.size() != part.size())
                return;
            for (std::size_t i = 0; i < part.size(); ++i) {
                const auto [x0, y0] = part[i];
                traced[std::size_t(y0) * w + x0] = 1;
                // Fill the block this sample stands for; finer levels overwrite it.
                for (int y = y0; y < std::min(h, y0 + level); ++y)
                    for (int x = x0; x < std::min(w, x0 + level); ++x)
                        if (level == 1 || !traced[std::size_t(y) * w + x] || (x == x0 && y == y0)) {
                            map_.samples[std::size_t(y) * w + x] = samples[i];
                            if (job.gas)
                                map_.gas[std::size_t(y) * w + x] = gas[i];
                        }
            }
            const double elapsed =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            {
                std::lock_guard lock(mutex_);
                status_.rays_done += part.size();
                status_.seconds = elapsed;
            }
            const bool last = first + chunk >= pixels.size();
            if (last && level == 1)
                break; // finish() makes the final image
            // The first picture is the whole coarse one: the old one stays up till
            // then. Later ones get a tenth of the time. While the last level is
            // traced they show the one before it, at a quarter of the cost.
            if (level == 16 ? last : status().all_colour_seconds < .1 * elapsed) {
                if (!publish(generation, false, std::max(level, 2)))
                    return;
                std::lock_guard lock(mutex_);
                if (pending_)
                    return; // a newer job waited only for this picture
            }
        }
    }
    finish(job, generation, tracer);
    std::lock_guard lock(mutex_);
    if (generation == generation_ && !cancel_) {
        status_.seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        status_.level = 0;
        status_.finished = true;
        status_.running = false;
    }
}
} // namespace gravastar::studio

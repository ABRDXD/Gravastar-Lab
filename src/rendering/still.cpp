// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/rendering/still.hpp"
#include "gravastar/recording/image_io.hpp"
#include "gravastar/rendering/careful_looks.hpp"
#include "gravastar/tools/artifacts.hpp"
#include "image_math.hpp"
#include <chrono>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <string>

namespace gravastar::rendering {
namespace o = optics;
using detail::parallel;
using detail::thread_count;
namespace {
double seconds_since(std::chrono::steady_clock::time_point begin) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
}
// body(i) for i in [0, n), in blocks on every thread. The first error is rethrown.
template <class Body> void each(std::size_t n, const Body &body) {
    constexpr std::size_t block = 256;
    std::mutex mutex;
    std::exception_ptr error;
    parallel(int((n + block - 1) / block), n > block ? thread_count(0) : 1, [&](int b) {
        try {
            for (std::size_t i = std::size_t(b) * block; i < std::min(n, (std::size_t(b) + 1) * block); ++i)
                body(i);
        } catch (...) {
            std::lock_guard lock(mutex);
            if (!error)
                error = std::current_exception();
        }
    });
    if (error)
        std::rethrow_exception(error);
}
} // namespace

std::size_t batch_size(GpuTracer::Precision precision) {
    // FP64 costs a laptop GPU about 0.15 ms per ray, FP32 about 1/100 of that.
    return precision == GpuTracer::Precision::fp64 ? 2048 : 32768;
}

bool trace_light(GpuTracer &tracer, const o::Scene &s, const GasDisk *gas,
                 std::span<const std::array<int, 2>> pixels, LightSample *out, GasSample *gas_out,
                 const std::atomic<bool> *cancel, TraceCost &cost) {
    const std::size_t batch = batch_size(tracer.precision());
    const auto patch =
        s.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
    // The camera frame is the same for every pixel; computing it once gives
    // the same launch states and samples bit for bit.
    const auto camera = o::scene_observer(s);
    for (std::size_t first = 0; first < pixels.size(); first += batch) {
        const std::size_t count = std::min(batch, pixels.size() - first);
        std::vector<o::State> initial(count), start(count);
        auto begin = std::chrono::steady_clock::now();
        each(count, [&](std::size_t i) {
            const auto [x, y] = pixels[first + i];
            initial[i] = o::scene_pixel(s, camera, x, y);
            start[i] = o::transform_state(initial[i], o::Chart::boyer_lindquist, patch);
        });
        cost.light_seconds += seconds_since(begin);
        if (cancel && cancel->load())
            return false;
        const auto result = gas ? tracer.trace(s, start, patch, *gas, batch, cancel)
                                : tracer.trace(s, start, patch, batch, cancel);
        if (result.cancelled)
            return false;
        begin = std::chrono::steady_clock::now();
        each(count, [&](std::size_t i) {
            if (result.rays[i].hidden)
                out[first + i].kind = LightSample::Kind::dark;
            else
                out[first + i] = light_sample(s, camera.frame, initial[i], result.rays[i].trace);
            if (gas)
                gas_out[first + i] = result.rays[i].gas;
        });
        cost.light_seconds += seconds_since(begin);
        cost.rays += count;
        cost.gpu_milliseconds += result.gpu_milliseconds;
        cost.preparation_milliseconds += result.preparation_milliseconds;
        cost.fallback_seconds += result.fallback_seconds;
        for (std::size_t r = 0; r < cost.fallback.size(); ++r)
            cost.fallback[r] += result.fallback[r];
        for (const auto &ray : result.rays)
            cost.near_tangent += !ray.trace.tangencies.empty();
    }
    return true;
}

std::size_t still_memory(const Still &still, bool careful) {
    const auto pixels = std::size_t(still.width) * std::size_t(still.height);
    const auto rays = pixels * std::size_t(still.rays * still.rays);
    // One map with room for edge rays, its light, then the glow layers.
    return rays * (sizeof(LightSample) + (still.gas ? sizeof(GasSample) : 0)) * 5 / 4 +
           rays * (sizeof(LinearColour) + sizeof(float)) + pixels * 90 +
           (careful ? rays * (sizeof(RayMark) + 8) : 0); // what tells which rays to redo
}

namespace {
// Memory the system can still give, in bytes; 0 when unknown.
std::size_t free_memory() {
    std::ifstream file("/proc/meminfo");
    for (std::string line; std::getline(file, line);)
        if (line.rfind("MemAvailable:", 0) == 0)
            return std::stoull(line.substr(13)) * 1024;
    return 0;
}
} // namespace

StillPicture render_still(GpuTracer &tracer, const Still &still, StillProgress &progress,
                          GpuTracer *accurate) {
    if (still.rays < 1 || still.rays > 8 || still.width < 16 || still.height < 16 ||
        still.width > 16384 || still.height > 16384)
        throw std::invalid_argument("a picture needs 16 to 16384 pixels per side and 1 to 8 rays per side");
    // Running out halfway would take the whole desktop down with it.
    if (const auto have = free_memory(), need = still_memory(still, accurate != nullptr); have > 0 && need > have / 10 * 9) {
        auto gigabytes = [](std::size_t bytes) {
            return std::to_string(bytes / 1000000000) + "." +
                   std::to_string(bytes / 100000000 % 10) + " GB";
        };
        throw std::runtime_error("this picture needs " + gigabytes(need) + " of memory and " +
                                 gigabytes(have) +
                                 " is free. Choose a smaller size or fewer rays per pixel.");
    }
    if (accurate && (tracer.precision() != GpuTracer::Precision::fp32 ||
                     accurate->precision() != GpuTracer::Precision::fp64))
        throw std::invalid_argument("careful maths needs an FP32 and an FP64 tracer, in that order");
    if (accurate && still.gas)
        throw std::invalid_argument("careful maths cannot draw thick gas; use fast or accurate maths");
    const auto begin = std::chrono::steady_clock::now();
    StillPicture out;
    out.width = still.width;
    out.height = still.height;
    auto s = still.scene;
    s.width = still.width * still.rays;
    s.height = still.height * still.rays;
    s.settings.save_trajectory = false;
    const GasDisk *gas = still.gas ? &*still.gas : nullptr;
    auto map = make_light_map(s);
    if (gas) {
        s.settings.disk = false;
        map.gas.resize(map.samples.size());
        map.elapsed = gas->time - GasDisk{}.time;
        map.disk_inner = gas->inner;
        map.disk_outer = gas->outer;
    }
    const bool plain = still.look == Look::plain;
    progress.total = map.samples.size();
    progress.done = 0;
    progress.careful.done = progress.careful.redone = progress.careful.risky = 0;
    std::vector<std::array<int, 2>> pixels;
    // Traces rays [0, count), where pixel_of(i) is the pixel of `scene`.
    auto run = [&](GpuTracer &with, const o::Scene &scene, std::size_t count, auto pixel_of,
                   LightSample *samples, GasSample *gas_samples, std::atomic<std::size_t> &done) {
        const std::size_t part = 4 * batch_size(with.precision());
        for (std::size_t first = 0; first < count; first += part) {
            pixels.resize(std::min(part, count - first));
            for (std::size_t i = 0; i < pixels.size(); ++i)
                pixels[i] = pixel_of(first + i);
            if (!trace_light(with, scene, gas, pixels, samples + first,
                             gas ? gas_samples + first : nullptr, &progress.cancel, out.cost))
                return false;
            done += pixels.size();
        }
        return true;
    };
    const auto w = std::size_t(s.width);
    if (accurate) {
        const auto r = trace_careful_light(tracer, *accurate, s, still.look, map, {}, {},
                                           &progress.cancel, &progress.careful);
        if (r.cancelled)
            return out;
        out.redone = r.redone;
        out.cost.rays += r.rays;
        out.cost.gpu_milliseconds += r.fast_gpu_milliseconds + r.careful_gpu_milliseconds;
        out.cost.preparation_milliseconds += r.preparation_milliseconds;
        for (std::size_t k = 0; k < r.fallback.size(); ++k)
            out.cost.fallback[k] += r.fallback[k];
    } else if (!run(tracer, s, map.samples.size(),
                    [&](std::size_t i) { return std::array{int(i % w), int(i / w)}; },
                    map.samples.data(), map.gas.data(), progress.done)) {
        return out;
    }
    if (!plain) {
        map.edges = find_edges(map);
        map.edge_samples.resize(4 * map.edges.size());
        if (gas)
            map.edge_gas.resize(map.edge_samples.size());
        // Careful maths takes these straight to FP64: being at an edge, they
        // are the ones FP32 is most likely to get wrong.
        if (accurate)
            out.redone += map.edge_samples.size();
        (accurate ? progress.careful.risky : progress.total) += map.edge_samples.size();
        // Pixel (2x+i, 2y+j) of a scene twice the size is a quarter point of (x, y).
        auto fine = s;
        fine.width *= 2;
        fine.height *= 2;
        if (!run(accurate ? *accurate : tracer, fine, map.edge_samples.size(),
                 [&](std::size_t i) {
                     const std::size_t e = map.edges[i / 4], j = i % 4;
                     return std::array{int(2 * (e % w) + (j & 1)), int(2 * (e / w) + (j >> 1))};
                 },
                 map.edge_samples.data(), map.edge_gas.data(),
                 accurate ? progress.careful.redone : progress.done))
            return out;
    }
    progress.colouring = true;
    const auto colouring = std::chrono::steady_clock::now();
    if (plain) {
        const int n = still.rays;
        out.pixels.resize(std::size_t(still.width) * still.height);
        each(out.pixels.size(), [&](std::size_t i) {
            const std::size_t x = i % still.width * n, y = i / still.width * n;
            std::uint32_t c = 0xff000000U;
            for (int k = 0; k < 3; ++k) {
                std::uint32_t sum = 0;
                for (int j = 0; j < n * n; ++j)
                    sum += map.samples[(y + j / n) * w + x + j % n].plain >> (8 * k) & 255U;
                c |= (sum + n * n / 2) / (n * n) << (8 * k);
            }
            out.pixels[i] = c;
        });
    } else {
        auto light = light_image(map, still.look, {.effects = still.effects});
        map = {}; // the glow needs the room
        if (progress.cancel)
            return out;
        if (still.rays > 1)
            light = average_light(light, s.width, s.height, still.rays);
        out.pixels = finish_image(std::move(light), still.width, still.height, still.look,
                                  still.effects);
    }
    if (progress.cancel)
        out.pixels.clear();
    out.colour_seconds = seconds_since(colouring);
    out.seconds = seconds_since(begin);
    return out;
}

void check_still_path(const std::filesystem::path &png) {
    if (png.extension() != ".png")
        throw std::invalid_argument("a picture's name must end in .png");
    auto note = png, partial = png;
    note.replace_extension(".json");
    partial += ".part";
    if (std::filesystem::exists(png) || std::filesystem::exists(note))
        throw std::runtime_error("will not overwrite " + png.string());
    if (png.has_parent_path())
        std::filesystem::create_directories(png.parent_path());
    if (!std::ofstream(partial, std::ios::binary))
        throw std::runtime_error("cannot write " + png.string());
    std::filesystem::remove(partial);
}

void save_still(const std::filesystem::path &png, const StillPicture &picture, const Still &still,
                std::string_view scene_name, GpuTracer::Precision precision,
                std::string_view device) {
    if (picture.pixels.empty())
        throw std::invalid_argument("no picture to save");
    check_still_path(png); // again: another program may have been quicker
    auto note = png;
    note.replace_extension(".json");
    recording::Rgb8Image image{picture.width, picture.height, {}};
    image.rgb.resize(3 * picture.pixels.size());
    for (std::size_t i = 0; i < picture.pixels.size(); ++i)
        for (std::size_t k = 0; k < 3; ++k)
            image.rgb[3 * i + k] = std::uint8_t(picture.pixels[i] >> (8 * k));
    const auto bytes = recording::encode_png(image);
    const auto &s = still.scene;
    const auto &g = s.geometry;
    constexpr double degree = 180 / std::numbers::pi;
    tools::Json effects = tools::Json::object();
    if (still.look != Look::plain && still.look != Look::radio && still.effects.on)
        for (const auto &c : effect_controls)
            effects[std::string(c.key)] = still.effects.*c.value;
    tools::Json j{
        {"picture", png.filename().string()},
        {"calculated", "Light paths, redshifts and brightness changes, from the traced model. A "
                       "gravastar is hypothetical, and the see-through shell is an assumption."},
        {"only_for_looks", std::string(look_label(still.look)) +
                               (effects.empty() ? "" : " Every effect listed below.") +
                               (still.gas ? " The place, clumps and brightness of the gas." : "")},
        {"scene", scene_name},
        {"model", {{"family", geometry::family_name(g.family)}, {"M", g.mass}, {"a", g.spin},
                   {"Lambda", g.cosmological_constant}, {"r_in", g.r_in}, {"r_out", g.r_out}}},
        {"camera", {{"r", s.position[1]}, {"theta_degrees", s.position[2] * degree},
                    {"phi_degrees", s.position[3] * degree}, {"field_of_view_degrees", s.fov * degree},
                    {"roll_degrees", s.roll * degree}, {"shift_right", s.shift_right},
                    {"shift_up", s.shift_up}}},
        {"look", look_key(still.look)},
        {"effects", effects},
        {"gas", nullptr},
        {"maths", precision == GpuTracer::Precision::fp64 ? "accurate (64-bit)"
                  : picture.redone > 0 ? "careful (32-bit, edges and stars redone in 64-bit)"
                                       : "fast (32-bit)"},
        {"tolerance", s.settings.relative_tolerance},
        {"width", picture.width}, {"height", picture.height},
        {"rays_per_pixel", still.rays * still.rays}, {"rays", picture.cost.rays},
        {"seconds", picture.seconds}, {"gpu_seconds", picture.cost.gpu_milliseconds / 1000},
        {"device", device}};
    if (picture.redone > 0) {
        j["rays_redone"] = picture.redone;
        j["fast_tolerance"] = careful_fast_tolerance; // the redone rays used "tolerance"
    }
    if (still.gas)
        j["gas"] = {{"inner", still.gas->inner}, {"outer", still.gas->outer},
                    {"thickness", still.gas->thickness}, {"depth", still.gas->depth},
                    {"stride", still.gas->stride}, {"time", still.gas->time}};
    // The picture appears under its name only once it is complete.
    auto partial = png;
    partial += ".part";
    {
        std::ofstream file(partial, std::ios::binary);
        file.write(bytes.data(), std::streamsize(bytes.size()));
        if (!file.flush())
            throw std::runtime_error("cannot write " + partial.string());
    }
    std::ofstream text(note);
    text << j.dump(2) << '\n';
    if (!text.flush())
        throw std::runtime_error("cannot write " + note.string());
    std::filesystem::rename(partial, png);
}

std::filesystem::path picture_folder() {
    if (const char *pictures = std::getenv("XDG_PICTURES_DIR"); pictures && *pictures)
        return std::filesystem::path(pictures) / "Gravastar";
    if (const char *home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / "Pictures" / "Gravastar";
    return std::filesystem::path("results") / "local" / "renders";
}
} // namespace gravastar::rendering

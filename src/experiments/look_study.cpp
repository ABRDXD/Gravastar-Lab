// SPDX-License-Identifier: GPL-3.0-or-later
// Does FP32 with careful FP64 edges (rendering/careful.hpp) hold up in the
// finished looks, with several rays per pixel, and from frame to frame?
// Every frame is traced fully in FP32 and fully in FP64; the rule then picks
// which FP64 rays it would have used. Errors are measured on developed images.
#include "gravastar/optics/chart.hpp"
#include "gravastar/rendering/careful_looks.hpp"
#include "gravastar/rendering/looks.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numbers>
namespace o = gravastar::optics;
namespace r = gravastar::rendering;
namespace {
using Image = std::vector<std::uint32_t>;
struct Frame {
    r::LightMap map;
    std::vector<r::RayMark> marks;
};
Frame trace(r::GpuTracer &tracer, const o::Scene &s) {
    Frame f{r::make_light_map(s), std::vector<r::RayMark>(std::size_t(s.width) * s.height)};
    const auto camera = o::scene_observer(s);
    const auto patch = s.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
    const std::size_t n = f.marks.size(), chunk = 16384;
    for (std::size_t first = 0; first < n; first += chunk) {
        const std::size_t count = std::min(chunk, n - first);
        std::vector<o::State> initial(count), start(count);
        for (std::size_t i = 0; i < count; ++i) {
            initial[i] = o::scene_pixel(s, camera, int((first + i) % std::size_t(s.width)),
                                        int((first + i) / std::size_t(s.width)));
            start[i] = o::transform_state(initial[i], o::Chart::boyer_lindquist, patch);
        }
        const auto result = tracer.trace(s, start, patch, chunk);
        for (std::size_t i = 0; i < count; ++i) {
            const auto &t = result.rays[i].trace;
            f.map.samples[first + i] = r::light_sample(s, camera.frame, initial[i], t);
            f.marks[first + i] = {t.outcome, float(t.final.affine), std::uint32_t(t.rhs_calls)};
        }
    }
    return f;
}
// Average of k x k blocks, rounded.
Image shrink(const Image &in, int w, int k) {
    if (k == 1)
        return in;
    const int h = int(in.size()) / w;
    Image out(std::size_t(w / k) * std::size_t(h / k));
    for (int y = 0; y < h / k; ++y)
        for (int x = 0; x < w / k; ++x) {
            std::uint32_t pixel = 0xff000000U;
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int j = 0; j < k * k; ++j)
                    sum += int(in[std::size_t(y * k + j / k) * std::size_t(w) + std::size_t(x * k + j % k)] >>
                               (8 * c) & 255U);
                pixel |= std::uint32_t((sum + k * k / 2) / (k * k)) << (8 * c);
            }
            out[std::size_t(y) * std::size_t(w / k) + std::size_t(x)] = pixel;
        }
    return out;
}
int channel(const Image &a, std::size_t i, int c) { return int(a[i] >> (8 * c) & 255U); }
std::string score(const Image &a, const Image &b) {
    std::size_t above2 = 0, above8 = 0;
    int worst = 0;
    double squares = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        int d = 0;
        for (int c = 0; c < 3; ++c) {
            const int e = std::abs(channel(a, i, c) - channel(b, i, c));
            d = std::max(d, e);
            squares += double(e) * e;
        }
        above2 += d > 2;
        above8 += d > 8;
        worst = std::max(worst, d);
    }
    std::ostringstream s;
    s << std::fixed << std::setprecision(1) << "over2=" << above2 << " over8=" << above8
      << " worst=" << worst << " psnr="
      << (squares > 0 ? 10 * std::log10(255. * 255 * 3 * double(a.size()) / squares) : 999.);
    return s.str();
}
// Change of the error from one frame to the next: what could flicker.
std::string flicker(const Image &a0, const Image &b0, const Image &a1, const Image &b1) {
    std::size_t above2 = 0, above8 = 0;
    int worst = 0;
    for (std::size_t i = 0; i < a0.size(); ++i) {
        int d = 0;
        for (int c = 0; c < 3; ++c)
            d = std::max(d, std::abs((channel(a1, i, c) - channel(b1, i, c)) -
                                     (channel(a0, i, c) - channel(b0, i, c))));
        above2 += d > 2;
        above8 += d > 8;
        worst = std::max(worst, d);
    }
    return "over2=" + std::to_string(above2) + " over8=" + std::to_string(above8) +
           " worst=" + std::to_string(worst);
}
} // namespace

int main(int argc, char **argv) {
    try {
        int width = 960, height = 540, frames = 1, grid = 1;
        double theta = 0, radius = 0; // 0: the look's own camera
        double step = .0105; // rad per frame: one turn in 600 frames
        std::string only = "gold";
        std::string scene_name = "optics_keplerian_stars_v1";
        bool timing = false;
        for (int i = 1; i < argc; i += 2) {
            const std::string a = argv[i];
            if (a == "--timing") {
                timing = true;
                --i;
                continue;
            }
            if (a == "--help" || i + 1 >= argc) {
                std::cout << "gravastar_look_study [--look gold|glass|blue|radio|plain] [--width W]\n"
                             "  [--height H] [--grid K (K x K rays per pixel)] [--frames N]\n"
                             "  [--step RADIANS] [--theta RADIANS] [--r RADIUS] [--scene NAME]\n"
                             "  [--timing: time trace_careful_light() without the FP64 reference]\n";
                return a == "--help" ? 0 : 1;
            }
            const std::string v = argv[i + 1];
            if (a == "--look") only = v;
            else if (a == "--width") width = std::stoi(v);
            else if (a == "--height") height = std::stoi(v);
            else if (a == "--grid") grid = std::stoi(v);
            else if (a == "--frames") frames = std::stoi(v);
            else if (a == "--step") step = std::stod(v);
            else if (a == "--theta") theta = std::stod(v);
            else if (a == "--r") radius = std::stod(v);
            else if (a == "--scene") scene_name = v;
            else throw std::invalid_argument("unknown option " + a);
        }
        if (width < 16 || height < 16 || grid < 1 || grid > 4 || frames < 1 ||
            width * grid > 4096 || height * grid > 4096)
            throw std::invalid_argument("size, grid or frame count out of range");
        const auto look = r::parse_look(only);
        std::ifstream in(std::string(GRAVASTAR_SOURCE_ROOT) + "/benchmarks/" + scene_name + ".json");
        auto s = r::look_view(o::parse_scene(gravastar::tools::Json::parse(in)), look);
        if (theta > 0)
            s.position[2] = theta;
        if (radius > 0)
            s.position[1] = radius;
        s.width = width * grid;
        s.height = height * grid;
        r::GpuTracer fast(GRAVASTAR_TRACE32_SPV, {}, r::GpuTracer::Precision::fp32);
        r::GpuTracer accurate(GRAVASTAR_TRACE64_SPV);
        std::cout << "look=" << only << " scene=" << scene_name << " size=" << width << 'x' << height
                  << " rays_per_pixel=" << grid * grid << " frames=" << frames << '\n';
        Image previous[4];
        for (int f = 0; f < frames; ++f, s.position[3] += step) {
            if (timing) {
                r::LightMap map;
                const auto t = r::trace_careful_light(fast, accurate, s, look, map);
                std::cout << std::fixed << std::setprecision(2) << "frame=" << f << " fp32_s="
                          << t.fast_seconds << " fp32_gpu_s=" << t.fast_gpu_milliseconds / 1000
                          << " redone=" << 100. * double(t.redone) / double(t.rays)
                          << "% careful_s=" << t.careful_seconds
                          << " careful_gpu_s=" << t.careful_gpu_milliseconds / 1000
                          << " setup_s=" << t.preparation_milliseconds / 1000
                          << " total_s=" << t.fast_seconds + t.careful_seconds << std::endl;
                continue;
            }
            auto quick = trace(fast, o::with_tolerance(s, r::careful_fast_tolerance));
            const auto reference = trace(accurate, s);
            auto mixed = quick;
            double spent = 0, cost = 0;
            std::vector<char> taken(quick.marks.size(), 0);
            for (const auto &m : reference.marks)
                cost += m.cost;
            const auto redone = r::redo_risky(
                mixed.marks, s.width, s.height, {}, [&](std::span<const std::uint32_t> list) {
                    for (const auto i : list) {
                        mixed.marks[i] = reference.marks[i];
                        mixed.map.samples[i] = reference.map.samples[i];
                        spent += reference.marks[i].cost;
                        taken[i] = 1;
                    }
                    return true;
                });
            // The same with the rays that place stars and fine sky detail.
            auto light = mixed;
            auto done = taken;
            double light_spent = spent;
            std::size_t light_redone = redone;
            int rounds = 0;
            for (bool again = true; again; ++rounds) {
                again = false;
                for (const auto i : r::risky_light(light.map, look))
                    if (!done[i]) {
                        done[i] = 1;
                        light.map.samples[i] = reference.map.samples[i];
                        light_spent += reference.marks[i].cost;
                        ++light_redone;
                        again = true;
                    }
            }
            std::size_t wrong_fast = 0, wrong_mixed = 0;
            for (std::size_t i = 0; i < mixed.marks.size(); ++i) {
                wrong_fast += quick.marks[i].outcome != reference.marks[i].outcome;
                wrong_mixed += mixed.marks[i].outcome != reference.marks[i].outcome;
            }
            const Image now[4] = {shrink(r::develop(quick.map, look), s.width, grid),
                                  shrink(r::develop(mixed.map, look), s.width, grid),
                                  shrink(r::develop(reference.map, look), s.width, grid),
                                  shrink(r::develop(light.map, look), s.width, grid)};
            std::cout << std::fixed << std::setprecision(2) << "frame=" << f << " redone="
                      << 100. * double(redone) / double(mixed.marks.size())
                      << "% fp64_work=" << 100 * spent / cost << "%\n  fast:    wrong_rays=" << wrong_fast
                      << ' ' << score(now[0], now[2]) << "\n  careful: wrong_rays=" << wrong_mixed << ' '
                      << score(now[1], now[2]) << "\n  light:   " << score(now[3], now[2]) << " redone="
                      << 100. * double(light_redone) / double(mixed.marks.size())
                      << "% fp64_work=" << 100 * light_spent / cost << "% rounds=" << rounds - 1 << '\n';
            if (f)
                std::cout << "  flicker fast:    " << flicker(previous[0], previous[2], now[0], now[2])
                          << "\n  flicker careful: " << flicker(previous[1], previous[2], now[1], now[2])
                          << "\n  flicker light:   " << flicker(previous[3], previous[2], now[3], now[2])
                          << "\n  real change:     " << score(previous[2], now[2]) << '\n';
            std::cout << std::flush;
            std::copy(now, now + 4, previous);
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "look study: " << e.what() << '\n';
        return 1;
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Can FP32 plus FP64 re-traces of risky pixels replace a full FP64 image?
// Each view is traced in FP32 at 1e-6. Pixels that differ too much from one of
// their eight neighbours are traced again in FP64 at the scene tolerance, and
// the rule is applied again to the updated image until it flags nothing new.
// A rule may also flag the longest rays: a fixed small share of the image that
// needed the most steps. They wind around the object before leaving, so FP32
// error grows most there, and a wrong one need not differ from its neighbours.
// With a reference, every rule is scored against the full FP64 image; with
// --timing rendering::trace_careful, which applies the chosen rule, is timed
// without a reference.
#include "gravastar/optics/chart.hpp"
#include "gravastar/optics/scene.hpp"
#include "gravastar/rendering/GpuTracer.hpp"
#include "gravastar/rendering/careful.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <numbers>

namespace o = gravastar::optics;
namespace r = gravastar::rendering;
using Clock = std::chrono::steady_clock;
namespace {
constexpr double fast_tolerance = 1e-6;
double seconds_since(Clock::time_point t) {
    return std::chrono::duration<double>(Clock::now() - t).count();
}
struct Pixel {
    o::Outcome outcome{};
    std::array<unsigned char, 3> colour{};
    float affine{};         // where the ray ended, to tell disk images apart
    std::uint32_t rhs{};    // right-hand-side calls: the ray's cost
};
struct Traced {
    std::vector<Pixel> pixels;
    double gpu_seconds{}, seconds{};
    std::size_t cpu_rays{};
};
Pixel pixel(const o::Scene &s, const o::Frame &camera, const o::State &initial,
            const o::Trace &t) {
    return {t.outcome, o::sample_color(t.outcome, o::ray_sample(s, camera, initial, t)),
            float(t.final.affine), std::uint32_t(t.rhs_calls)};
}
// Traces the listed pixels of a scene, on one CPU thread outside the GPU.
Traced trace(r::GpuTracer &tracer, const o::Scene &s, const std::vector<int> &list) {
    Traced out;
    out.pixels.resize(list.size());
    const auto begin = Clock::now();
    const auto camera = o::scene_observer(s);
    const auto patch =
        s.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
    const bool fp32 = tracer.precision() == r::GpuTracer::Precision::fp32;
    const std::size_t chunk = fp32 ? 32768 : 4096;
    for (std::size_t first = 0; first < list.size(); first += chunk) {
        const std::size_t count = std::min(chunk, list.size() - first);
        std::vector<o::State> initial(count), start(count);
        for (std::size_t i = 0; i < count; ++i) {
            const int p = list[first + i];
            initial[i] = o::scene_pixel(s, camera, p % s.width, p / s.width);
            start[i] = o::transform_state(initial[i], o::Chart::boyer_lindquist, patch);
        }
        const auto result = tracer.trace(s, start, patch, chunk);
        out.gpu_seconds += result.gpu_milliseconds / 1000;
        for (std::size_t k = 1; k < result.fallback.size(); ++k)
            out.cpu_rays += result.fallback[k];
        for (std::size_t i = 0; i < count; ++i) {
            const auto &t = result.rays[i].trace;
            out.pixels[first + i] = pixel(s, camera.frame, initial[i], t);
        }
    }
    out.seconds = seconds_since(begin);
    return out;
}
struct Rule {
    const char *name;
    int colour;    // flag when any channel differs by more than this
    float affine;  // flag when two disk hits end this far apart along the ray
    double longest; // flag this share of the image: the costliest FP32 rays
};
constexpr Rule rules[] = {{"outcome", 256, 1e9F, 0},
                          {"outcome+disk_image", 256, 0.5F, 0},
                          {"outcome+disk_image+longest0.2%", 256, 0.5F, 0.002}, // CarefulRule's default
                          {"outcome+disk_image+longest0.5%", 256, 0.5F, 0.005},
                          {"outcome+disk_image+colour24", 24, 0.5F, 0},
                          {"outcome+disk_image+longest0.2%+colour24", 24, 0.5F, 0.002}};
bool differs(const Rule &rule, const Pixel &a, const Pixel &b) {
    if (a.outcome != b.outcome)
        return true;
    if (a.outcome == o::Outcome::emitted && std::abs(a.affine - b.affine) > rule.affine)
        return true;
    for (int k = 0; k < 3; ++k)
        if (std::abs(int(a.colour[k]) - int(b.colour[k])) > rule.colour)
            return true;
    return false;
}
std::vector<int> flagged(const Rule &rule, const std::vector<Pixel> &image, int w, int h,
                         const std::vector<char> &done) {
    std::vector<int> out;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int p = y * w + x;
            if (done[std::size_t(p)])
                continue;
            bool flag = false;
            for (int dy = -1; dy <= 1 && !flag; ++dy)
                for (int dx = -1; dx <= 1 && !flag; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx >= 0 && ny >= 0 && nx < w && ny < h)
                        flag = differs(rule, image[std::size_t(p)], image[std::size_t(ny * w + nx)]);
                }
            if (flag)
                out.push_back(p);
        }
    return out;
}
// Applies a rule until it flags nothing new. `careful` returns FP64 pixels.
template <class Careful>
std::size_t repair(const Rule &rule, std::vector<Pixel> &image, int w, int h, int &passes,
                   const Careful &careful) {
    std::vector<char> done(image.size(), 0);
    std::vector<std::uint32_t> effort(image.size());
    std::transform(image.begin(), image.end(), effort.begin(), [](const Pixel &p) { return p.rhs; });
    auto sorted = effort;
    const auto kept = std::min(sorted.size() - 1,
                               std::size_t((1 - rule.longest) * double(sorted.size())));
    const auto cut = sorted.begin() + std::ptrdiff_t(kept);
    std::nth_element(sorted.begin(), cut, sorted.end());
    const std::uint32_t limit = *cut; // the maximum, so nothing is above it, when longest = 0
    std::size_t total = 0;
    for (passes = 0; passes < 32; ++passes) {
        auto list = flagged(rule, image, w, h, done);
        if (passes == 0) {
            std::vector<int> hard;
            for (std::size_t i = 0; i < effort.size(); ++i)
                if (effort[i] > limit)
                    hard.push_back(int(i));
            std::vector<int> both;
            std::set_union(list.begin(), list.end(), hard.begin(), hard.end(),
                           std::back_inserter(both));
            list = std::move(both);
        }
        if (list.empty())
            break;
        const auto values = careful(list);
        for (std::size_t i = 0; i < list.size(); ++i) {
            image[std::size_t(list[i])] = values[i];
            done[std::size_t(list[i])] = 1;
        }
        total += list.size();
    }
    return total;
}
void score(const std::vector<Pixel> &image, const std::vector<Pixel> &reference) {
    std::size_t outcomes = 0, above2 = 0, above8 = 0;
    int worst = 0;
    double squares = 0;
    for (std::size_t i = 0; i < image.size(); ++i) {
        int d = 0;
        for (int k = 0; k < 3; ++k) {
            const int e = std::abs(int(image[i].colour[k]) - int(reference[i].colour[k]));
            d = std::max(d, e);
            squares += double(e) * e;
        }
        outcomes += image[i].outcome != reference[i].outcome;
        above2 += d > 2;
        above8 += d > 8;
        worst = std::max(worst, d);
    }
    std::cout << " outcome_changes=" << outcomes << " above_2_levels=" << above2
              << " above_8_levels=" << above8 << " worst=" << worst << " psnr_db="
              << (squares > 0 ? 10 * std::log10(255. * 255 * 3 * double(image.size()) / squares) : 999.);
}
struct View {
    const char *name, *scene;
    double radius, theta, phi;
};
constexpr View views[] = {
    {"default", "optics_keplerian_stars_v1", 8, 1.0471975511965976, 0},
    {"low_close", "optics_keplerian_stars_v1", 6.5, 1.3962634, 3.1415926},
    {"edge_on", "optics_keplerian_stars_v1", 8, 1.55, 0.7},
    {"near_pole", "optics_keplerian_stars_v1", 8, 0.35, 0},
    {"kerr_edge_on", "optics_keplerian_kerr_stars_v1", 8, 1.55, 0.7},
    // Added later: the first two exposed a flaw in an earlier long-ray rule; the
    // last two were run only after the present rules were fixed.
    {"check_mid", "optics_keplerian_stars_v1", 7.2, 0.7, 2.1},
    {"check_south", "optics_keplerian_stars_v1", 7.5, 1.85, 4.4},
    {"unseen_high", "optics_keplerian_stars_v1", 6.8, 0.5, 5.3},
    {"unseen_low", "optics_keplerian_stars_v1", 7.8, 1.45, 1.4}};
} // namespace

int main(int argc, char **argv) {
    try {
        int width = 1920, height = 1080;
        bool timing = false;
        std::string only;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--help") {
                std::cout << "gravastar_edge_study [--timing] [--view NAME] [--width W] [--height H]\n"
                             "Scores FP32 + FP64 edge re-traces against full FP64 (slow), or\n"
                             "with --timing runs and times them without the reference.\nViews:";
                for (const auto &v : views)
                    std::cout << ' ' << v.name;
                std::cout << '\n';
                return 0;
            }
            if (a == "--timing") {
                timing = true;
                continue;
            }
            if (i + 1 >= argc)
                throw std::invalid_argument("missing value or unknown option " + a);
            const std::string value = argv[++i];
            if (a == "--view")
                only = value;
            else if (a == "--width")
                width = std::stoi(value);
            else if (a == "--height")
                height = std::stoi(value);
            else
                throw std::invalid_argument("unknown option " + a);
        }
        if (width < 16 || height < 16 || width > 4096 || height > 4096)
            throw std::invalid_argument("image size must be in [16, 4096]");
        r::GpuTracer fast(GRAVASTAR_TRACE32_SPV, {}, r::GpuTracer::Precision::fp32);
        r::GpuTracer accurate(GRAVASTAR_TRACE64_SPV);
        std::cout << std::fixed << std::setprecision(2) << "device=" << fast.device().name
                  << " size=" << width << 'x' << height << '\n';
        std::vector<int> all(std::size_t(width) * height);
        for (std::size_t i = 0; i < all.size(); ++i)
            all[i] = int(i);
        bool matched = false;
        for (const auto &v : views) {
            if (!only.empty() && only != v.name)
                continue;
            matched = true;
            std::ifstream in(std::string(GRAVASTAR_SOURCE_ROOT) + "/benchmarks/" + v.scene + ".json");
            auto s = o::parse_scene(gravastar::tools::Json::parse(in));
            s.width = width;
            s.height = height;
            s.position[1] = v.radius;
            s.position[2] = v.theta;
            s.position[3] = v.phi;
            std::cout << "view=" << v.name;
            if (timing) {
                std::vector<Pixel> image(all.size());
                const auto t = r::trace_careful(
                    fast, accurate, s,
                    [&](std::size_t p, const o::Frame &camera, const o::State &initial,
                        const o::Trace &ray) { image[p] = pixel(s, camera, initial, ray); });
                std::size_t cpu = 0;
                for (std::size_t k = 1; k < t.fallback.size(); ++k)
                    cpu += t.fallback[k];
                std::cout << " fp32_s=" << t.fast_seconds
                          << " fp32_gpu_s=" << t.fast_gpu_milliseconds / 1000
                          << " redone=" << t.redone << " ("
                          << 100. * double(t.redone) / double(t.rays)
                          << "%) edges_s=" << t.careful_seconds
                          << " edges_gpu_s=" << t.careful_gpu_milliseconds / 1000
                          << " setup_s=" << t.preparation_milliseconds / 1000 << " cpu_rays=" << cpu
                          << " total_s=" << t.fast_seconds + t.careful_seconds << std::endl;
                continue;
            }
            const auto quick = trace(fast, o::with_tolerance(s, fast_tolerance), all);
            std::cout << " fp32_s=" << quick.seconds << " fp32_gpu_s=" << quick.gpu_seconds
                      << " fp32_cpu_rays=" << quick.cpu_rays;
            const auto reference = trace(accurate, s, all);
            double cost = 0;
            for (const auto &p : reference.pixels)
                cost += p.rhs;
            std::cout << " fp64_s=" << reference.seconds << " fp64_gpu_s=" << reference.gpu_seconds
                      << "\n  rule=none";
            score(quick.pixels, reference.pixels);
            std::cout << '\n';
            for (const auto &rule : rules) {
                auto image = quick.pixels;
                int passes = 0;
                double spent = 0;
                const auto redone = repair(rule, image, width, height, passes,
                                           [&](const std::vector<int> &list) {
                                               std::vector<Pixel> values;
                                               for (int p : list) {
                                                   values.push_back(reference.pixels[std::size_t(p)]);
                                                   spent += values.back().rhs;
                                               }
                                               return values;
                                           });
                std::cout << "  rule=" << rule.name << " redone=" << redone << " ("
                          << 100. * double(redone) / double(all.size())
                          << "%) fp64_work=" << 100 * spent / cost << "% passes=" << passes;
                score(image, reference.pixels);
                std::cout << std::endl;
            }
        }
        if (!matched)
            throw std::invalid_argument("unknown view " + only);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "edge study: " << e.what() << '\n';
        return 1;
    }
}

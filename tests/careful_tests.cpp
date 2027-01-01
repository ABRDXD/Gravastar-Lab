// SPDX-License-Identifier: GPL-3.0-or-later
// Fast maths with careful edges: the rule on hand-made grids, then a real
// image against full FP64.
#include "gravastar/rendering/careful_looks.hpp"
#include "gravastar/rendering/still.hpp"
#include <cmath>
#include <fstream>
#include <iostream>

namespace o = gravastar::optics;
namespace r = gravastar::rendering;
namespace {
void require(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
std::vector<std::uint32_t> listed(std::vector<r::RayMark> marks, int w, int h, r::CarefulRule rule) {
    std::vector<std::uint32_t> out;
    r::redo_risky(marks, w, h, rule, [&](std::span<const std::uint32_t> list) {
        out.insert(out.end(), list.begin(), list.end());
        return true;
    });
    return out;
}
void rule_tests() {
    using V = std::vector<std::uint32_t>;
    const r::CarefulRule edges{.5F, 0};
    std::vector<r::RayMark> flat(25, {o::Outcome::escaped, 10, 100});
    require(listed(flat, 5, 5, edges).empty(), "a flat grid has no risky rays");
    require(listed(flat, 5, 5, {.5F, .2}).empty(), "equal costs have no longest rays");
    auto corner = flat;
    corner[0].outcome = o::Outcome::emitted;
    require(listed(corner, 5, 5, edges) == V{0, 1, 5, 6}, "a different outcome and its neighbours");
    auto sky = flat;
    sky[12].affine = 20;
    require(listed(sky, 5, 5, edges).empty(), "only disk hits are compared by distance");
    auto disk = flat;
    for (auto &m : disk)
        m.outcome = o::Outcome::emitted;
    disk[24].affine = 10.4F;
    require(listed(disk, 5, 5, edges).empty(), "nearby disk hits are one image");
    disk[24].affine = 11;
    require(listed(disk, 5, 5, edges) == V{18, 19, 23, 24}, "distant disk hits are two images");
    auto costly = flat;
    costly[12].cost = 900;
    require(listed(costly, 5, 5, {.5F, .04}) == V{12}, "the costliest ray alone");
    // A redone ray that changes makes its neighbours risky in the next pass.
    std::size_t passes = 0;
    const auto total = r::redo_risky(costly, 5, 5, {.5F, .04}, [&](auto list) {
        if (++passes == 1)
            costly[list[0]].outcome = o::Outcome::emitted;
        return true;
    });
    require(passes == 2 && total == 9, "a changed ray spreads to its eight neighbours");
}
void image_test() {
    std::ifstream in(GRAVASTAR_SOURCE_ROOT "/benchmarks/optics_keplerian_stars_v1.json");
    auto s = o::parse_scene(gravastar::tools::Json::parse(in));
    s.width = 160;
    s.height = 120;
    const std::size_t n = 160 * 120;
    r::GpuTracer fast(GRAVASTAR_TRACE32_SPV, {}, r::GpuTracer::Precision::fp32);
    r::GpuTracer accurate(GRAVASTAR_TRACE64_SPV);
    using Colour = std::array<unsigned char, 3>;
    auto keep = [&](std::vector<Colour> &colours, std::vector<o::Outcome> &ends) {
        return [&](std::size_t i, const o::Frame &camera, const o::State &initial, const o::Trace &t) {
            colours[i] = o::sample_color(t.outcome, o::ray_sample(s, camera, initial, t));
            ends[i] = t.outcome;
        };
    };
    std::vector<Colour> mixed(n), full(n);
    std::vector<o::Outcome> mixed_ends(n), full_ends(n);
    const auto part = r::trace_careful(fast, accurate, s, keep(mixed, mixed_ends));
    // disk_affine < 0 flags every disk hit; longest 1 flags all but the cheapest.
    const auto all = r::trace_careful(fast, accurate, s, keep(full, full_ends), {-1, 1});
    require(!part.cancelled && part.rays == n && part.redone > 0 && part.redone < n / 4,
            "only a small share is redone");
    require(all.redone > n * 9 / 10, "the reference redoes nearly everything");
    int worst = 0;
    for (std::size_t i = 0; i < n; ++i) {
        require(mixed_ends[i] == full_ends[i], "every ray ends where FP64 says");
        for (std::size_t c = 0; c < 3; ++c)
            worst = std::max(worst, std::abs(int(mixed[i][c]) - int(full[i][c])));
    }
    std::cout << "redone=" << part.redone << '/' << n << " worst=" << worst << " levels\n";
    require(worst <= 8, "no pixel is more than 8 levels off");
    const std::atomic<bool> stop{true};
    require(r::trace_careful(fast, accurate, s, keep(mixed, mixed_ends), {}, &stop).cancelled,
            "cancel is reported");
    bool refused = false;
    try {
        (void)r::trace_careful(accurate, fast, s, keep(mixed, mixed_ends));
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    require(refused, "swapped tracers are refused");
}
// A 12 x 12 patch of plain sky whose rows turn back after row `folded_from`.
r::LightMap sky_patch(int folded_from) {
    r::LightMap map;
    map.width = map.height = 12;
    map.fov = .01;
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 12; ++x) {
            r::LightSample s;
            s.kind = r::LightSample::Kind::sky;
            s.sky_known = true;
            const int row = y < folded_from ? y : 2 * folded_from - y;
            const double a = 1e-5 * x, b = 1e-5 * row, c = std::sqrt(1 - a * a - b * b);
            s.direction = {float(a), float(b), float(c)};
            map.samples.push_back(s);
        }
    return map;
}
void light_rule_tests() {
    const r::LightRule folds{1e9, .2, 256}; // no stars, no contrast
    require(r::risky_light(sky_patch(99), r::Look::gold, folds).empty(), "flat sky is safe");
    const auto fold = r::risky_light(sky_patch(6), r::Look::gold, folds);
    require(fold.size() == 36 && fold.front() == 5 * 12 && fold.back() == 7 * 12 + 11,
            "a fold marks the rows on both sides of it");
    require(r::risky_light(sky_patch(6), r::Look::plain, folds).empty() &&
                r::risky_light(sky_patch(6), r::Look::radio, folds).empty(),
            "looks without stars need no extra rays");
}
// Edges alone leave wrong stars in the gold look; the light rule removes them.
void light_test() {
    std::ifstream in(GRAVASTAR_SOURCE_ROOT "/benchmarks/optics_keplerian_stars_v1.json");
    const auto look = r::Look::glass;
    auto s = r::look_view(o::parse_scene(gravastar::tools::Json::parse(in)), look);
    s.width = 640;
    s.height = 360;
    r::GpuTracer fast(GRAVASTAR_TRACE32_SPV, {}, r::GpuTracer::Precision::fp32);
    r::GpuTracer accurate(GRAVASTAR_TRACE64_SPV);
    r::LightMap edges = r::make_light_map(s), full = edges, light;
    auto keep = [&](r::LightMap &map) {
        return [&](std::size_t i, const o::Frame &camera, const o::State &initial, const o::Trace &t) {
            map.samples[i] = r::light_sample(s, camera, initial, t);
        };
    };
    const auto some = r::trace_careful(fast, accurate, s, keep(edges));
    (void)r::trace_careful(fast, accurate, s, keep(full), {-1, 1});
    const auto more = r::trace_careful_light(fast, accurate, s, look, light);
    const auto truth = r::develop(full, look);
    auto wrong = [&](const r::LightMap &map) {
        const auto image = r::develop(map, look);
        int count = 0;
        for (std::size_t i = 0; i < image.size(); ++i) {
            int d = 0;
            for (int c = 0; c < 24; c += 8)
                d = std::max(d, std::abs(int(image[i] >> c & 255U) - int(truth[i] >> c & 255U)));
            count += d > 8;
        }
        return count;
    };
    const int before = wrong(edges), after = wrong(light);
    std::cout << "glass 640x360: pixels over 8 levels " << before << " -> " << after << ", redone "
              << some.redone << " -> " << more.redone << " of " << more.rays << '\n';
    require(before > 0, "the edge rule alone leaves wrong stars here");
    require(after == 0, "no pixel of the glass look is more than 8 levels off");
    require(more.redone > some.redone && more.redone < more.rays / 5, "only a small share is redone");
    const std::atomic<bool> stop{true};
    require(r::trace_careful_light(fast, accurate, s, look, light, {}, {}, &stop).cancelled,
            "cancel is reported");
}
// A saved picture with 4 rays per pixel and extra ones at edges.
void still_test() {
    std::ifstream in(GRAVASTAR_SOURCE_ROOT "/benchmarks/optics_keplerian_stars_v1.json");
    r::Still still;
    still.look = r::Look::glass;
    still.scene = r::look_view(o::parse_scene(gravastar::tools::Json::parse(in)), still.look);
    still.width = 320;
    still.height = 180;
    r::GpuTracer fast(GRAVASTAR_TRACE32_SPV, {}, r::GpuTracer::Precision::fp32);
    r::GpuTracer accurate(GRAVASTAR_TRACE64_SPV);
    r::StillProgress progress;
    const auto truth = r::render_still(accurate, still, progress).pixels;
    auto wrong = [&](const r::StillPicture &picture) {
        require(picture.pixels.size() == truth.size(), "the picture is complete");
        int count = 0;
        for (std::size_t i = 0; i < truth.size(); ++i) {
            int d = 0;
            for (int c = 0; c < 24; c += 8)
                d = std::max(d, std::abs(int(picture.pixels[i] >> c & 255U) - int(truth[i] >> c & 255U)));
            count += d > 8;
        }
        return count;
    };
    const auto careful = r::render_still(fast, still, progress, &accurate);
    require(progress.careful.redone == careful.redone && progress.careful.risky == careful.redone &&
                progress.careful.done == progress.total,
            "the progress adds up");
    auto loose = still;
    loose.scene = o::with_tolerance(loose.scene, r::careful_fast_tolerance);
    const int before = wrong(r::render_still(fast, loose, progress)), after = wrong(careful);
    std::cout << "glass picture 320x180x4: pixels over 8 levels " << before << " -> " << after
              << ", redone " << careful.redone << " of " << careful.cost.rays << '\n';
    require(before > 0 && after == 0, "a careful picture has no clearly wrong pixel");
    progress.cancel = true;
    require(r::render_still(fast, still, progress, &accurate).pixels.empty(), "cancel leaves no picture");
}
} // namespace
int main() {
    try {
        rule_tests();
        image_test();
        light_rule_tests();
        light_test();
        still_test();
        std::cout << "PASS: fast maths with careful edges\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "careful tests: " << e.what() << '\n';
        return 1;
    }
}

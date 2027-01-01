// SPDX-License-Identifier: GPL-3.0-or-later
// Fast maths with careful edges: the rule on hand-made grids, then a real
// image against full FP64.
#include "gravastar/rendering/careful.hpp"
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
} // namespace
int main() {
    try {
        rule_tests();
        image_test();
        std::cout << "PASS: fast maths with careful edges\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "careful tests: " << e.what() << '\n';
        return 1;
    }
}

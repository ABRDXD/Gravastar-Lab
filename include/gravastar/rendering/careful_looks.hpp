// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Careful fast tracing for the glowing looks (docs/EDGE_STUDY.md). The looks
// draw stars as points and enlarge small patches of sky, so a ray can end in
// the right place and still be aimed badly enough to move or drop a star.
#include "gravastar/rendering/careful.hpp"
#include "gravastar/rendering/looks.hpp"

namespace gravastar::rendering {
struct LightRule {
    double faintest_star{.01}; // star_rays(): peak in the look's linear light
    double span{.2};           // as in place_stars(): wider triangles hold no stars
    int contrast{16};          // colour levels between neighbouring sky pixels
};
// Sky rays whose FP32 direction shows in this look:
// - around a fold, where the sky image turns over and star images appear or
//   vanish in pairs, and where triangles become too wide to hold stars;
// - at the corners of every star image bright enough to notice;
// - where the sky itself, without stars, changes sharply from pixel to pixel.
// Sorted, each ray once. Empty for plain and radio, which need none of it.
std::vector<std::uint32_t> risky_light(const LightMap &, Look, const LightRule & = {});
// trace_careful() plus risky_light(), repeated until nothing new is risky.
// Fills `map` with one light sample per pixel of `scene`; no edge rays.
CarefulResult trace_careful_light(GpuTracer &fast, GpuTracer &accurate, const optics::Scene &scene,
                                  Look look, LightMap &map, const CarefulRule &rule = {},
                                  const LightRule &light = {},
                                  const std::atomic<bool> *cancel = nullptr,
                                  CarefulProgress *progress = nullptr);
} // namespace gravastar::rendering

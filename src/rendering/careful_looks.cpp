// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/rendering/careful_looks.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace gravastar::rendering {
namespace {
using Kind = LightSample::Kind;
enum class Facing : char { none, up, down, wide };

// Which way round a triangle of neighbouring rays sees the sky. Half 0 is the
// upper left one of the square at (x, y), as in place_stars().
Facing facing(const LightMap &map, int x, int y, int half, double span) {
    const std::array<std::array<int, 2>, 3> at{{{x + half, y + half}, {x + 1, y}, {x, y + 1}}};
    std::array<std::array<double, 3>, 3> d{};
    for (std::size_t m = 0; m < 3; ++m) {
        const auto &s = map.samples[std::size_t(at[m][1]) * std::size_t(map.width) +
                                    std::size_t(at[m][0])];
        if (s.kind != Kind::sky || !s.sky_known)
            return Facing::none;
        for (std::size_t k = 0; k < 3; ++k)
            d[m][k] = s.direction[k];
    }
    for (std::size_t k = 0; k < 3; ++k) {
        const auto [low, high] = std::minmax({d[0][k], d[1][k], d[2][k]});
        if (high - low > span)
            return Facing::wide;
    }
    const double volume = d[0][0] * (d[1][1] * d[2][2] - d[1][2] * d[2][1]) -
                          d[0][1] * (d[1][0] * d[2][2] - d[1][2] * d[2][0]) +
                          d[0][2] * (d[1][0] * d[2][1] - d[1][1] * d[2][0]);
    return (volume > 0) == (half == 0) ? Facing::up : Facing::down;
}
} // namespace

std::vector<std::uint32_t> risky_light(const LightMap &map, Look look, const LightRule &rule) {
    if (look == Look::plain || look == Look::radio)
        return {};
    const int w = map.width, h = map.height;
    if (w < 2 || h < 2 || map.samples.size() != std::size_t(w) * std::size_t(h))
        throw std::invalid_argument("the light map is not complete");
    auto index = [w](int x, int y) { return std::size_t(y) * std::size_t(w) + std::size_t(x); };
    std::vector<char> risky(map.samples.size(), 0);

    // Folds: neighbouring triangles that face different ways.
    std::vector<std::array<Facing, 2>> faces(map.samples.size());
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x)
            faces[index(x, y)] = {facing(map, x, y, 0, rule.span), facing(map, x, y, 1, rule.span)};
    auto mark = [&](int x, int y) {
        for (const auto i : {index(x, y), index(x + 1, y), index(x, y + 1), index(x + 1, y + 1)})
            risky[i] = 1;
    };
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x) {
            const auto [upper, lower] = faces[index(x, y)];
            auto compare = [&](Facing a, Facing b, int x1, int y1) {
                if (a == b || a == Facing::none || b == Facing::none)
                    return;
                mark(x, y);
                mark(x1, y1);
            };
            compare(upper, lower, x, y);
            if (x + 2 < w)
                compare(lower, faces[index(x + 1, y)][0], x + 1, y);
            if (y + 2 < h)
                compare(lower, faces[index(x, y + 1)][0], x, y + 1);
        }

    for (const auto i : star_rays(map, look, rule.faintest_star))
        risky[i] = 1;

    // Sharp detail in the sky itself. Without effects: the glow only softens
    // it, and at several rays per pixel would take more memory than the map.
    Effects none;
    none.on = false;
    const auto image = develop(map, look, {.stars = false, .effects = none});
    auto apart = [&](std::size_t a, std::size_t b) {
        if (map.samples[a].kind != Kind::sky && map.samples[b].kind != Kind::sky)
            return;
        for (int c = 0; c < 24; c += 8)
            if (std::abs(int(image[a] >> c & 255U) - int(image[b] >> c & 255U)) > rule.contrast) {
                for (const auto i : {a, b})
                    if (map.samples[i].kind == Kind::sky)
                        risky[i] = 1;
                return;
            }
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (x + 1 < w)
                apart(index(x, y), index(x + 1, y));
            if (y + 1 < h)
                apart(index(x, y), index(x, y + 1));
        }

    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < risky.size(); ++i)
        if (risky[i])
            out.push_back(std::uint32_t(i));
    return out;
}

CarefulResult trace_careful_light(GpuTracer &fast, GpuTracer &accurate, const optics::Scene &scene,
                                  Look look, LightMap &map, const CarefulRule &rule,
                                  const LightRule &light, const std::atomic<bool> *cancel,
                                  CarefulProgress *progress) {
    map = make_light_map(scene);
    return trace_careful(
        fast, accurate, scene,
        [&](std::size_t i, const optics::Frame &camera, const optics::State &initial,
            const optics::Trace &trace) {
            map.samples[i] = light_sample(scene, camera, initial, trace);
        },
        rule, cancel, [&] { return risky_light(map, look, light); }, progress);
}
} // namespace gravastar::rendering

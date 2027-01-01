// SPDX-License-Identifier: GPL-3.0-or-later
// Looks may change colours only. Checks: plain equals the diagnostic mapping,
// star placement and magnification on known maps, thread independence, every
// look's starting view traces fully, and looks do not touch the light data.
#include "gravastar/rendering/looks.hpp"
#include "gravastar/tools/artifacts.hpp"
#include "gravastar/tools/testing.hpp"
#include "gravastar/optics/chart.hpp"
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace o = gravastar::optics;
namespace r = gravastar::rendering;
namespace u = gravastar::tools;
using Kind = r::LightSample::Kind;

namespace {
o::Scene scene(const char *name) {
    const auto path = std::filesystem::path(GRAVASTAR_SOURCE_ROOT) / "benchmarks" / name;
    return o::parse_scene(u::Json::parse(u::read_file(path)));
}
struct Traced {
    r::LightMap map;
    std::vector<std::uint32_t> diagnostic;
    std::size_t unresolved{};
};
Traced trace(const o::Scene &s) {
    Traced out;
    out.map = r::make_light_map(s);
    const auto camera = o::scene_observer(s);
    for (int y = 0; y < s.height; ++y)
        for (int x = 0; x < s.width; ++x) {
            const auto initial = o::scene_pixel(s, camera, x, y);
            auto settings = s.settings;
            settings.save_trajectory = false;
            const auto t = o::trace_angular(
                s.geometry,
                o::transform_state(initial, o::Chart::boyer_lindquist, o::Chart::north),
                o::Chart::north, settings);
            out.map.samples[std::size_t(y) * s.width + x] =
                r::light_sample(s, camera.frame, initial, t);
            const auto c = o::sample_color(t.outcome, o::ray_sample(s, camera.frame, initial, t));
            out.diagnostic.push_back(0xff000000U | std::uint32_t(c[2]) << 16 |
                                     std::uint32_t(c[1]) << 8 | c[0]);
            out.unresolved += t.outcome != o::Outcome::escaped &&
                              t.outcome != o::Outcome::emitted &&
                              t.outcome != o::Outcome::capture_surface;
        }
    return out;
}
// A map without a gravastar: pixel -> direction of a pinhole camera with
// `zoom` times the scale the map claims to have.
r::LightMap flat_map(double zoom) {
    r::LightMap map;
    map.width = map.height = 101;
    map.fov = .2;
    const double pixel = 2 * std::tan(map.fov / 2) / map.height / zoom;
    for (int y = 0; y < map.height; ++y)
        for (int x = 0; x < map.width; ++x) {
            const double a = (x - 50) * pixel, b = (y - 50) * pixel, n = std::sqrt(1 + a * a + b * b);
            r::LightSample s;
            s.kind = Kind::sky;
            s.sky_known = true;
            s.direction = {float(1 / n), float(a / n), float(b / n)};
            map.samples.push_back(s);
        }
    return map;
}
} // namespace

int main() {
    // 1. Stars: position, brightness, g^4 and magnification = image / sky area.
    for (double zoom : {1.0, 2.0, 3.0}) {
        auto map = flat_map(zoom);
        const double pixel = 2 * std::tan(.1) / 101 / zoom, a = 3.3 * pixel, b = -7.6 * pixel,
                     n = std::sqrt(1 + a * a + b * b);
        const std::array<r::Star, 2> stars{{{{1 / n, a / n, b / n}, 5, 6000}, {{-1, 0, 0}, 5, 6000}}};
        auto seen = r::place_stars(map, stars, 1);
        GRAVASTAR_REQUIRE(seen.size() == 1, "one image of the star in view, none behind the camera");
        GRAVASTAR_REQUIRE(std::abs(seen[0].x - 53.3) < .01 && std::abs(seen[0].y - 42.4) < .01,
                          "star lands where the map sends it");
        GRAVASTAR_REQUIRE(std::abs(seen[0].flux / (5 * zoom * zoom) - 1) < .01,
                          "magnification is the area ratio");
        for (auto &s : map.samples)
            s.redshift = .5F;
        seen = r::place_stars(map, stars, 1);
        GRAVASTAR_REQUIRE(std::abs(seen[0].flux / (5 * zoom * zoom / 16) - 1) < .01, "g^4 dimming");
        GRAVASTAR_REQUIRE(std::abs(seen[0].temperature - 3000) < 1, "redshifted temperature");
        GRAVASTAR_REQUIRE(r::place_stars(map, stars, 1, 1e-3)[0].flux < .001, "magnification cap");
    }

    // 2. Looks on real traces, gravastar and black hole.
    std::set<std::vector<std::uint32_t>> images;
    for (const char *name :
         {"optics_keplerian_stars_v1.json", "optics_keplerian_kerr_stars_v1.json"}) {
        const auto base = scene(name);
        for (const auto look : r::all_looks) {
            auto s = r::look_view(base, look);
            GRAVASTAR_REQUIRE(s.geometry.spin == base.geometry.spin &&
                                  s.geometry.family == base.geometry.family &&
                                  s.disk_motion == base.disk_motion,
                              "a look must not change the object or the disk's motion");
            GRAVASTAR_REQUIRE(r::parse_look(r::look_key(look)) == look, "look key round trip");
            const int scale = look == r::Look::plain ? 2 : 3;
            s.width *= scale;
            s.height *= scale;
            const auto traced = trace(s);
            GRAVASTAR_REQUIRE(traced.unresolved == 0, "every ray of a look's view must resolve");
            std::size_t disk = 0;
            for (const auto &q : traced.map.samples)
                disk += q.kind == Kind::disk;
            GRAVASTAR_REQUIRE((disk == 0) == (look == r::Look::glass), "only glass has no disk");
            const auto image = r::develop(traced.map, look, {.threads = 1});
            GRAVASTAR_REQUIRE(image == r::develop(traced.map, look, {.threads = 5}),
                              "thread count must not change the image");
            GRAVASTAR_REQUIRE(r::develop(traced.map, r::Look::plain) == traced.diagnostic,
                              "plain must equal the diagnostic mapping");
            GRAVASTAR_REQUIRE(images.insert(image).second, "every look and object differs");
            std::cout << name << ' ' << r::look_name(look) << ": rays=" << traced.map.samples.size()
                      << " disk=" << disk << " edges=" << r::find_edges(traced.map).size() << '\n';
        }
    }

    // 3. Edge samples replace their pixel: all-dark samples make it darker.
    auto s = r::look_view(scene("optics_keplerian_stars_v1.json"), r::Look::radio);
    auto map = trace(s).map;
    map.edges = r::find_edges(map);
    GRAVASTAR_REQUIRE(!map.edges.empty(), "the disk has edges");
    const auto before = r::develop(map, r::Look::gold);
    map.edge_samples.assign(4 * map.edges.size(), r::LightSample{});
    GRAVASTAR_REQUIRE(r::develop(map, r::Look::gold) != before, "edge samples are used");

    // 4. Effects: only for looks, so never in plain and never in the light data.
    s = r::look_view(scene("optics_keplerian_stars_v1.json"), r::Look::gold);
    s.width = 96;
    s.height = 54;
    map = trace(s).map;
    map.edges = r::find_edges(map);
    map.edge_samples.assign(4 * map.edges.size(), r::LightSample{});
    for (std::size_t i = 0; i < map.edge_samples.size(); ++i)
        map.edge_samples[i] = map.samples[map.edges[i / 4]];
    const auto samples = map.samples;
    const auto natural = r::develop(map, r::Look::gold);
    const auto cinematic = r::effect_preset(r::EffectPreset::cinematic);
    GRAVASTAR_REQUIRE(r::effect_preset(r::EffectPreset::natural) == r::Effects{},
                      "natural is the look as designed");
    GRAVASTAR_REQUIRE(r::develop(map, r::Look::plain, {.effects = cinematic}) ==
                          r::develop(map, r::Look::plain),
                      "plain never uses effects");
    const auto film = r::develop(map, r::Look::gold, {.threads = 1, .effects = cinematic});
    GRAVASTAR_REQUIRE(film != natural && film == r::develop(map, r::Look::gold,
                                                            {.threads = 5, .effects = cinematic}),
                      "effects show, and do not depend on the thread count");
    for (const auto &c : r::effect_controls) {
        r::Effects fx;
        if (c.value == &r::Effects::hue)
            fx.grade = 1; // the hue only matters with a grade
        const auto base = r::develop(map, r::Look::gold, {.effects = fx});
        fx.*c.value = c.high;
        GRAVASTAR_REQUIRE(r::develop(map, r::Look::gold, {.effects = fx}) != base,
                          "every slider does something");
        fx.on = false;
        r::Effects off;
        off.on = false;
        GRAVASTAR_REQUIRE(r::develop(map, r::Look::gold, {.effects = fx}) ==
                              r::develop(map, r::Look::gold, {.effects = off}),
                          "switched off means no effect at all");
        fx.*c.value = c.high + 1e6F;
        GRAVASTAR_REQUIRE(r::clamped(fx).*c.value == c.high, "clamped to the range");
        fx.*c.value = std::numeric_limits<float>::quiet_NaN();
        GRAVASTAR_REQUIRE(r::clamped(fx).*c.value == r::Effects{}.*c.value, "no NaN");
    }
    for (std::size_t i = 0; i < samples.size(); ++i)
        GRAVASTAR_REQUIRE(map.samples[i].redshift == samples[i].redshift &&
                              map.samples[i].intensity == samples[i].intensity,
                          "effects must not touch the light data");
    const std::vector<r::LinearColour> even(std::size_t(8 * 6), {.25F, .5F, 2.F});
    const auto averaged = r::average_light(even, 8, 6, 2);
    GRAVASTAR_REQUIRE(averaged.size() == 12, "two rays per side give a quarter of the pixels");
    for (const auto &c : averaged)
        for (std::size_t k = 0; k < 3; ++k)
            GRAVASTAR_REQUIRE(std::abs(c[k] - even[0][k]) < 1e-5F, "an even image stays even");

    // 5. Framing turns and shifts the camera; it is never a different camera.
    auto turned = s;
    turned.roll = std::numbers::pi;
    for (int y : {0, 20, 53})
        for (int x : {0, 31, 95}) {
            const auto a = o::scene_sight(s, x, y), b = o::scene_sight(turned, 95 - x, 53 - y);
            for (std::size_t k = 0; k < 3; ++k)
                GRAVASTAR_REQUIRE(std::abs(a[k] - b[k]) < 1e-14, "half a turn swaps the corners");
        }
    auto shifted = s;
    shifted.shift_up = 2; // one picture height
    GRAVASTAR_REQUIRE(std::abs(o::scene_sight(shifted, 5, 53)[1] -
                               (o::scene_sight(s, 5, 0)[1] - 2 * std::tan(s.fov / 2) / 54)) < 1e-14,
                      "a shift of two half heights lands on the next picture");
    auto low = r::low_shot(s);
    low.width = 96;
    low.height = 54;
    GRAVASTAR_REQUIRE(low.geometry.spin == s.geometry.spin && low.disk_motion == s.disk_motion &&
                          trace(low).unresolved == 0,
                      "the low view shows the same object and every ray resolves");

    // 6. Disk streaks trail: gas further in has run ahead (+phi), so at a
    // fixed azimuth the pattern shifts backwards as the radius grows.
    r::LightMap sheet;
    sheet.width = 400; // radius 3.5 to 8
    sheet.height = 1200; // once around
    sheet.fov = .6;
    sheet.disk_inner = 3;
    sheet.disk_outer = 16;
    sheet.spin = .875;
    for (int y = 0; y < sheet.height; ++y)
        for (int x = 0; x < sheet.width; ++x) {
            r::LightSample q;
            q.kind = Kind::disk;
            q.intensity = 1;
            q.radius = 3.5F + 4.5F * float(x) / float(sheet.width);
            q.azimuth = float(2 * std::numbers::pi * y / sheet.height);
            sheet.samples.push_back(q);
        }
    for (float detail : {0.F, 1.F}) {
        r::Effects fx;
        fx.detail = detail;
        const auto light = r::light_image(sheet, r::Look::gold, {.effects = fx});
        auto level = [&](int x, int y) {
            return std::log(double(light[std::size_t(y) * std::size_t(sheet.width) + std::size_t(x)][0]) + 1e-9);
        };
        double both = 0, along_r = 0, along_phi = 0;
        for (int y = 1; y + 1 < sheet.height; ++y)
            for (int x = 1; x + 1 < sheet.width; ++x) {
                const double a = level(x + 1, y) - level(x - 1, y),
                             b = level(x, y + 1) - level(x, y - 1);
                both += a * b;
                along_r += a * a;
                along_phi += b * b;
            }
        const double lean = both / std::sqrt(along_r * along_phi);
        std::cout << "streak lean, detail " << detail << ": " << lean << '\n';
        GRAVASTAR_REQUIRE(lean > .02, "disk streaks trail behind the rotation");
    }
    std::cout << "PASS: looks\n";
}

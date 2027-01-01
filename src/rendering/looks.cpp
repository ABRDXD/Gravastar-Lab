// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/rendering/looks.hpp"
#include "gravastar/optics/chart.hpp"
#include "image_math.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <numbers>
#include <stdexcept>

namespace gravastar::rendering {
namespace o = optics;
using namespace detail;
namespace {
using Colour = LinearColour;
using Kind = LightSample::Kind;

struct Style {
    std::array<double, 3> band; // normal of the made-up cloud band
    float band_gain;            // brightness of the clouds
    Colour sky;
    float star_gain;
};
// The band normals are chosen so that clouds are visible through the centre
// from each look's own camera. Art, not astronomy.
Style style(Look look) {
    switch (look) {
    case Look::gold:
        return {{.2, 0, .978}, .11F, {.66F, .80F, 1.F}, .0585F};
    case Look::glass:
        return {{.35, -.45, .82}, .30F, {1.F, 1.F, 1.F}, .065F};
    case Look::blue:
        return {{.7, 0, .719}, .175F, {.75F, .85F, 1.F}, .052F};
    default:
        return {{0, 0, 1}, 0.F, {}, 0.F};
    }
}
// Periodic value noise on a 64^3 lattice.
const std::vector<float> &lattice() {
    static const auto values = [] {
        std::vector<float> v(64 * 64 * 64);
        for (std::size_t i = 0; i < v.size(); ++i)
            v[i] = float(unit(splitmix(0x67726176ULL + i)));
        return v;
    }();
    return values;
}
float noise(float x, float y, float z) {
    const auto &v = lattice();
    const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    const int ix = int(fx), iy = int(fy), iz = int(fz);
    const float tx = x - fx, ty = y - fy, tz = z - fz;
    auto at = [&](int a, int b, int c) {
        return v[std::size_t(((ix + a) & 63) << 12 | ((iy + b) & 63) << 6 | ((iz + c) & 63))];
    };
    auto row = [&](int b, int c) { return std::lerp(at(0, b, c), at(1, b, c), tx); };
    return std::lerp(std::lerp(row(0, 0), row(1, 0), ty), std::lerp(row(0, 1), row(1, 1), ty), tz);
}
// Sum of octaves around 0.5. `footprint` is the pixel size in noise units:
// octaves finer than a pixel fade out instead of turning into speckle.
float clouds(std::array<float, 3> p, int octaves, float footprint = 0) {
    float sum = 0, weight = .5F, total = 0, f = 1;
    for (int i = 0; i < octaves; ++i) {
        const float keep = std::clamp(1.5F - footprint * f * 1.5F, 0.F, 1.F);
        if (keep > 0)
            sum += weight * keep *
                   (noise(p[0] * f + 17 * f, p[1] * f + 17 * f, p[2] * f + 17 * f) - .5F);
        total += weight;
        weight *= .55F;
        f *= 2.03F;
    }
    return sum / total + .5F;
}
// Colour of a glowing body at temperature T (Planck's law at three
// wavelengths, 6500 K shown as white), scaled to a largest channel of 1.
Colour glow(float temperature) {
    const float t = std::max(temperature, 300.F);
    constexpr std::array<float, 3> wavelength{610e-9F, 549e-9F, 465e-9F};
    Colour c{};
    float top = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        const float a = .014388F / wavelength[k];
        c[k] = std::expm1(a / 6500.F) / std::expm1(std::min(a / t, 80.F));
        top = std::max(top, c[k]);
    }
    for (auto &x : c)
        x /= top;
    return c;
}

Colour sky_colour(const LightSample &s, Look look, const Style &st, float footprint) {
    if (!s.sky_known || look == Look::radio)
        return {};
    const auto d = s.direction;
    const double length = std::hypot(st.band[0], st.band[1], st.band[2]);
    const float x =
        float((d[0] * st.band[0] + d[1] * st.band[1] + d[2] * st.band[2]) / length);
    const float body = clouds({d[0] * 3 + 5, d[1] * 3 + 5, d[2] * 3 + 5}, 7, footprint * 3);
    const float lane = clouds({d[0] * 7 + 31, d[1] * 7 + 31, d[2] * 7 + 31}, 6, footprint * 7);
    const float band = std::exp(-(x / .20F) * (x / .20F)) *
                       (.25F + 5.1F * std::pow(std::clamp(body - .28F, 0.F, 1.F), 1.5F));
    const float dust = std::clamp((lane - .47F) * 7, 0.F, 1.F) * std::exp(-(x / .09F) * (x / .09F));
    const float v = band * (1 - .85F * dust);
    Colour c, mean;
    if (look == Look::glass) {
        const float h = std::clamp(
            clouds({d[0] * 2.2F + 40, d[1] * 2.2F + 40, d[2] * 2.2F + 40}, 5, footprint * 2.2F) *
                    2.2F - .6F, 0.F, 1.F);
        constexpr Colour warm{.95F, .55F, .42F}, cool{.25F, .55F, 1.F};
        for (std::size_t k = 0; k < 3; ++k)
            c[k] = (v + .035F) * std::lerp(warm[k], cool[k], h);
        mean = {.03F, .032F, .036F};
    } else {
        for (std::size_t k = 0; k < 3; ++k)
            c[k] = (v + .02F) * st.sky[k];
        mean = {.05F, .047F, .044F};
    }
    // Neighbouring rays that land far apart: show the average sky.
    const float smeared = std::clamp((footprint - .25F) / .5F, 0.F, 1.F);
    const float g4 = s.redshift * s.redshift * s.redshift * s.redshift;
    for (std::size_t k = 0; k < 3; ++k)
        c[k] = std::lerp(c[k], mean[k], smeared) * st.band_gain * g4;
    return c;
}

// Colour of the disk's gas. heat 1 is gas at rest at the inner edge.
Colour hot_gas(Look look, float heat) {
    Colour c, tint;
    float gain;
    if (look == Look::blue) {
        c = glow(26000 * heat);
        tint = {.62F, .88F, 1.1F};
        gain = 3.2F;
    } else if (look == Look::glass) { // only when the disk is switched on by hand
        c = glow(9000);
        tint = {.8F, .95F, 1.F};
        gain = 1.6F;
    } else {
        c = glow(3500 * std::sqrt(std::clamp(heat, .2F, 1.6F)));
        tint = {1.F, .93F, .72F};
        gain = 4.6F;
    }
    for (std::size_t k = 0; k < 3; ++k)
        c[k] *= tint[k] * gain;
    return c;
}
// Thin, wavy filaments along the orbits. `footprint` is the radial size of a
// pixel, so filaments too thin for the picture fade instead of flickering.
float fine_gas(float r, float wound, float footprint) {
    const float x = std::cos(wound), y = std::sin(wound);
    const float bend = clouds({r * .9F, x * 2.5F + 60, y * 2.5F + 60}, 4) - .5F;
    const float u = r + 1.1F * bend;
    const float thread = clouds({u * 9, x * 2.2F + 71, y * 2.2F + 71}, 6, footprint * 9);
    const float clump = clouds({u * 1.3F, x * 5 + 83, y * 5 + 83}, 5, footprint * 1.3F);
    return std::clamp(std::exp(9 * (thread - .5F) + 5 * (clump - .5F)), .04F, 6.F);
}
Colour disk_colour(const LightSample &s, Look look, const LightMap &map, float detail,
                   float footprint) {
    if (look == Look::radio)
        return {s.intensity, s.intensity, s.intensity};
    const float r = s.radius, inner = float(map.disk_inner), outer = float(map.disk_outer);
    // Streaks wound up by orbital shear: inner gas is ahead, so they trail
    // behind the rotation (+phi). The pattern itself is made up.
    const float root = std::sqrt(float(map.mass));
    const float wound = s.azimuth - root / (r * std::sqrt(r) + float(map.spin) * root) * 44.8F;
    auto streak = [&](float fr, float fp, float shift) {
        return clouds({r * fr, std::cos(wound) * fp + shift, std::sin(wound) * fp + shift}, 5);
    };
    float texture = std::clamp(.35F + 2 * (streak(5, 1.6F, 9) - .32F), .12F, 2.2F) *
                          std::clamp(.6F + 1.2F * (streak(1.6F, 2.4F, 40) - .2F), .3F, 2.F);
    if (detail > 0)
        texture = std::lerp(texture, fine_gas(r, wound, footprint), detail);
    const float edge =
        std::pow(std::clamp((outer - r) / (outer - inner) / .55F, 0.F, 1.F), 1.3F) *
        std::clamp((r - inner) / .10F, 0.F, 1.F);
    const float heat = std::pow(inner / r, .75F) * s.redshift;
    auto c = hot_gas(look, heat);
    for (auto &x : c)
        x *= s.intensity * texture * edge;
    return c;
}
// Light of thick gas: its colour follows the average heat of what is seen.
Colour gas_colour(const GasSample &g, Look look) {
    if (look == Look::radio)
        return {g.light, g.light, g.light};
    if (!(g.light > 0))
        return {};
    auto c = hot_gas(look, g.heat / g.light);
    for (auto &x : c)
        x *= .4F * g.light; // evens out the invented brightness of gas and thin disk
    return c;
}

// 90,000 made-up stars, denser along the cloud band.
std::vector<Star> make_stars(const Style &st) {
    constexpr std::size_t count = 90000;
    const double length = std::hypot(st.band[0], st.band[1], st.band[2]);
    std::vector<Star> stars;
    stars.reserve(count);
    std::uint64_t state = 0x7374617273ULL;
    auto next = [&] { return unit(splitmix(state++)); };
    while (stars.size() < count) {
        const double z = 2 * next() - 1, phi = 2 * std::numbers::pi * next(),
                     rho = std::sqrt(1 - z * z);
        const std::array<double, 3> n{rho * std::cos(phi), rho * std::sin(phi), z};
        const double d = (n[0] * st.band[0] + n[1] * st.band[1] + n[2] * st.band[2]) / length;
        const double pick = next(), bright = next(), type = next(), spread = next();
        if (pick > .25 + .75 * std::exp(-d * d / .03))
            continue;
        stars.push_back({n, std::min(400.0, std::pow(1 - bright, -1 / 1.15)),
                         type < .55   ? 3400 + 2200 * spread
                         : type < .88 ? 5600 + 3000 * spread
                                      : 9000 + 12000 * spread});
    }
    return stars;
}
// Stars sorted into cubic cells of the unit sphere's bounding box.
struct StarIndex {
    static constexpr int cells = 100;
    static int cell(double v) { return std::clamp(int((v + 1) * cells / 2), 0, cells - 1); }
    static std::size_t key(int a, int b, int c) {
        return (std::size_t(a) * cells + std::size_t(b)) * cells + std::size_t(c);
    }
    std::vector<std::uint32_t> first, order; // stars of cell k: order[first[k] .. first[k+1])
    explicit StarIndex(std::span<const Star> stars)
        : first(std::size_t(cells) * cells * cells + 1), order(stars.size()) {
        auto star_key = [](const Star &s) {
            return key(cell(s.direction[0]), cell(s.direction[1]), cell(s.direction[2]));
        };
        for (const auto &s : stars)
            ++first[star_key(s) + 1];
        for (std::size_t i = 1; i < first.size(); ++i)
            first[i] += first[i - 1];
        auto next = first;
        for (std::size_t i = 0; i < stars.size(); ++i)
            order[next[star_key(stars[i])]++] = std::uint32_t(i);
    }
};
struct Sky {
    std::vector<Star> stars;
    StarIndex index;
    explicit Sky(const Style &st) : stars(make_stars(st)), index(stars) {}
};
const Sky &sky_for(Look look) { // made once per look, then kept
    static std::mutex mutex;
    static std::map<Look, Sky> cache;
    std::lock_guard lock(mutex);
    return cache.try_emplace(look, style(look)).first->second;
}
} // namespace

std::string_view look_name(Look look) {
    switch (look) {
    case Look::gold: return "Gold disk";
    case Look::glass: return "Glass lens";
    case Look::blue: return "Blue-hot disk";
    case Look::radio: return "Radio telescope";
    case Look::plain: return "Plain";
    }
    return "?";
}
std::string_view look_key(Look look) {
    switch (look) {
    case Look::gold: return "gold";
    case Look::glass: return "glass";
    case Look::blue: return "blue";
    case Look::radio: return "radio";
    case Look::plain: return "plain";
    }
    return "?";
}
Look parse_look(std::string_view key) {
    for (auto look : all_looks)
        if (look_key(look) == key)
            return look;
    throw std::invalid_argument("look must be gold, glass, blue, radio or plain");
}
std::string_view look_label(Look look) {
    switch (look) {
    case Look::gold:
    case Look::blue:
        return "Just for looks: colours, glow, disk streaks, soft edge, stars, clouds.";
    case Look::glass:
        return "Just for looks: colours, glow, star and cloud patterns.";
    case Look::radio:
        return "Just for looks: orange colour and blur. Not a simulated telescope.";
    case Look::plain:
        return "Just for looks: grey and navy colours, star pattern.";
    }
    return "";
}

std::vector<std::uint32_t> star_rays(const LightMap &map, Look look, double faintest,
                                     unsigned threads) {
    const auto st = style(look);
    if (look == Look::plain || !(st.star_gain > 0))
        return {};
    // The star's size and gain are those in develop().
    const double scale = map.height / 720.0, sigma = .62 * std::max(scale, .9);
    const double peak = st.star_gain * scale * scale / (2 * std::numbers::pi * sigma * sigma);
    std::vector<std::uint32_t> out;
    for (const auto &s : place_stars(map, sky_for(look).stars, threads)) {
        const auto c = glow(float(s.temperature));
        if (!(s.flux * peak * std::max({c[0], c[1], c[2]}) >= faintest))
            continue;
        for (int y = int(s.y); y <= std::min(int(s.y) + 1, map.height - 1); ++y)
            for (int x = int(s.x); x <= std::min(int(s.x) + 1, map.width - 1); ++x)
                out.push_back(std::uint32_t(y) * std::uint32_t(map.width) + std::uint32_t(x));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

o::Scene look_view(const o::Scene &scene, Look look) {
    if (look == Look::plain)
        return scene;
    auto s = scene;
    double theta = 80, fov = 38, outer = 11;
    if (look == Look::glass)
        theta = 72, fov = 32;
    else if (look == Look::blue)
        theta = 48, fov = 36, outer = 9;
    else if (look == Look::radio)
        theta = 20, fov = 32, outer = 6;
    s.position = {0, 28, theta * std::numbers::pi / 180, 0};
    s.fov = fov * std::numbers::pi / 180;
    s.width = 16;
    s.height = 9;
    s.settings.outer_radius = 60;
    s.settings.maximum_step = 1;
    s.settings.maximum_affine = 300;
    s.settings.disk = look != Look::glass;
    if (s.settings.disk) {
        s.settings.disk_inner = 3;
        s.settings.disk_outer = outer;
        if (s.disk_motion == o::DiskMotion::keplerian_prograde &&
            !o::keplerian_annulus_supported(s.geometry, 3, outer))
            throw std::invalid_argument("this look's disk leaves the stable orbits of the scene");
    }
    if (!s.background)
        s.background = o::make_catalogue(o::StarField{});
    return s;
}

o::Scene low_shot(const o::Scene &scene) {
    auto s = scene;
    constexpr double degree = std::numbers::pi / 180;
    s.position = {0, 24, 84.3 * degree, 0};
    s.fov = 40 * degree;
    s.roll = -9 * degree;
    s.shift_right = .22;
    s.shift_up = .05;
    s.settings.outer_radius = 60;
    s.settings.maximum_step = 1;
    s.settings.maximum_affine = 300;
    if (s.settings.disk) {
        s.settings.disk_inner = 3;
        s.settings.disk_outer = 16;
        if (s.disk_motion == o::DiskMotion::keplerian_prograde &&
            !o::keplerian_annulus_supported(s.geometry, 3, 16))
            throw std::invalid_argument("this view's disk leaves the stable orbits of the scene");
    }
    return s;
}

LightSample light_sample(const o::Scene &s, const o::Frame &camera, const o::State &initial,
                         const o::Trace &trace) {
    LightSample out;
    const auto ray = o::ray_sample(s, camera, initial, trace);
    const auto c = o::sample_color(trace.outcome, ray);
    out.plain = 0xff000000U | std::uint32_t(c[2]) << 16 | std::uint32_t(c[1]) << 8 |
                std::uint32_t(c[0]);
    if (trace.outcome == o::Outcome::emitted) {
        const auto hit = trace.final.chart == o::Chart::boyer_lindquist
                             ? trace.final.state
                             : o::transform_state(trace.final.state, trace.final.chart,
                                                  o::Chart::boyer_lindquist);
        out.kind = Kind::disk;
        out.redshift = float(*ray.redshift);
        out.intensity = float(*ray.intensity);
        out.radius = float(hit[1]);
        out.azimuth = float(hit[3]);
    } else if (trace.outcome == o::Outcome::escaped) {
        out.kind = Kind::sky;
        if (s.background) {
            // Real stars are very far away, not on the sphere where tracing ends.
            const auto sky = o::distant_sky(s.geometry, trace.final,
                                            o::frequency(initial, camera.basis[0]));
            out.sky_known = true;
            out.redshift = float(sky.redshift);
            for (std::size_t k = 0; k < 3; ++k)
                out.direction[k] = float(sky.direction[k]);
        }
    } else
        out.kind = trace.outcome == o::Outcome::capture_surface ? Kind::dark : Kind::unresolved;
    return out;
}

LightMap make_light_map(const o::Scene &s) {
    LightMap map;
    map.width = s.width;
    map.height = s.height;
    map.fov = s.fov;
    map.disk_inner = s.settings.disk_inner;
    map.disk_outer = s.settings.disk_outer;
    map.mass = s.geometry.mass;
    map.spin = s.geometry.spin;
    map.samples.resize(std::size_t(s.width) * std::size_t(s.height));
    return map;
}

std::vector<std::uint32_t> find_edges(const LightMap &map) {
    std::vector<std::uint32_t> out;
    const int w = map.width, h = map.height;
    auto differs = [](const LightSample &a, const LightSample &b) {
        return a.kind != b.kind || (a.kind == Kind::disk && std::abs(a.radius - b.radius) > .6F);
    };
    const bool gas = map.gas.size() == map.samples.size();
    auto gas_differs = [](const GasSample &a, const GasSample &b) {
        const float low = std::min(a.light, b.light), high = std::max(a.light, b.light);
        return high > 1.6F * low + .02F || std::abs(a.through - b.through) > .3F;
    };
    auto apart = [&](std::size_t i, std::size_t j) {
        // What lies behind thick gas can't be seen, so it makes no edge.
        const bool seen = !gas || std::min(map.gas[i].through, map.gas[j].through) >= gas_opaque;
        return (seen && differs(map.samples[i], map.samples[j])) ||
               (gas && gas_differs(map.gas[i], map.gas[j]));
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            if ((x > 0 && apart(i, i - 1)) || (x + 1 < w && apart(i, i + 1)) ||
                (y > 0 && apart(i, i - w)) || (y + 1 < h && apart(i, i + w)))
                out.push_back(std::uint32_t(i));
        }
    return out;
}

namespace {
std::vector<StarImage> place_stars(const LightMap &map, std::span<const Star> stars,
                                   const StarIndex &index, unsigned threads, double cap,
                                   double span) {
    const auto &first = index.first, &order = index.order;
    const auto cell = StarIndex::cell;
    const auto key = StarIndex::key;
    using V = std::array<double, 3>;
    auto det = [](const V &a, const V &b, const V &c) {
        return a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) +
               a[2] * (b[0] * c[1] - b[1] * c[0]);
    };
    // Solid angle of a pixel at the middle of an unlensed image.
    const double pixel = 2 * std::tan(map.fov / 2) / map.height;
    const int w = map.width, h = map.height;
    std::vector<std::vector<StarImage>> rows(std::size_t(std::max(0, h - 1)));
    parallel(h - 1, thread_count(threads), [&](int y) {
        for (int x = 0; x + 1 < w; ++x)
            for (int half = 0; half < 2; ++half) {
                const std::array<std::array<int, 2>, 3> at{
                    {{x + half, y + half}, {x + 1, y}, {x, y + 1}}};
                std::array<const LightSample *, 3> s{};
                std::array<V, 3> d{};
                V low{9, 9, 9}, high{-9, -9, -9};
                bool sky = true;
                for (std::size_t m = 0; m < 3; ++m) {
                    s[m] = &map.samples[std::size_t(at[m][1]) * w + at[m][0]];
                    sky = sky && s[m]->kind == Kind::sky && s[m]->sky_known;
                    for (std::size_t k = 0; k < 3; ++k) {
                        d[m][k] = s[m]->direction[k];
                        low[k] = std::min(low[k], d[m][k]);
                        high[k] = std::max(high[k], d[m][k]);
                    }
                }
                if (!sky || high[0] - low[0] > span || high[1] - low[1] > span ||
                    high[2] - low[2] > span)
                    continue;
                const double volume = det(d[0], d[1], d[2]);
                if (std::abs(volume) < 1e-18)
                    continue;
                // For a small triangle the solid angle is |det| / 2.
                const double magnification = std::min(cap, pixel * pixel / std::abs(volume));
                const double pad = 1e-3; // the sphere bulges past its chord
                for (int a = cell(low[0] - pad); a <= cell(high[0] + pad); ++a)
                    for (int b = cell(low[1] - pad); b <= cell(high[1] + pad); ++b)
                        for (int c = cell(low[2] - pad); c <= cell(high[2] + pad); ++c)
                            for (auto i = first[key(a, b, c)]; i < first[key(a, b, c) + 1]; ++i) {
                                const auto &star = stars[order[i]];
                                const double u0 = det(star.direction, d[1], d[2]) / volume,
                                             u1 = det(d[0], star.direction, d[2]) / volume,
                                             u2 = det(d[0], d[1], star.direction) / volume;
                                if (u0 < 0 || u1 < 0 || u2 < 0)
                                    continue;
                                const double sum = u0 + u1 + u2;
                                auto mix = [&](double p, double q, double r) {
                                    return (u0 * p + u1 * q + u2 * r) / sum;
                                };
                                const double g = mix(s[0]->redshift, s[1]->redshift, s[2]->redshift);
                                rows[std::size_t(y)].push_back(
                                    {mix(at[0][0], at[1][0], at[2][0]),
                                     mix(at[0][1], at[1][1], at[2][1]),
                                     star.brightness * g * g * g * g * magnification,
                                     star.temperature * g});
                            }
            }
    });
    std::vector<StarImage> out;
    for (const auto &row : rows)
        out.insert(out.end(), row.begin(), row.end());
    return out;
}
} // namespace

namespace {
// Made-up bright specks riding on the disk. As with the stars, only their
// pattern is invented: where each one appears, how often, and how orbital
// motion stretches it follow from the traced map of the disk.
void add_sparks(std::vector<Colour> &light, const LightMap &map, Look look, float gain,
                unsigned threads) {
    const int w = map.width, h = map.height;
    const double inner = map.disk_inner, outer = map.disk_outer;
    if (!(outer > inner))
        return;
    struct Spark {
        double x{}, y{}, r{}, bright{};
    };
    const double cell = .2;
    const int cells = int(2 * outer / cell) + 2;
    auto cell_of = [&](double v) { return std::clamp(int((v + outer) / cell), 0, cells - 1); };
    std::vector<std::vector<Spark>> grid(std::size_t(cells) * std::size_t(cells));
    std::uint64_t state = 0x737061726bULL;
    auto next = [&] { return unit(splitmix(state++)); };
    const int count = int(90 * (outer * outer - inner * inner));
    const double root = std::sqrt(map.mass);
    for (int i = 0; i < count; ++i) {
        const double r = std::sqrt(std::lerp(inner * inner, outer * outer, next())),
                     start = 2 * std::numbers::pi * next(), bright = next(),
                     phi = start + root / (r * std::sqrt(r) + map.spin * root) * map.elapsed;
        const Spark spark{r * std::cos(phi), r * std::sin(phi), r,
                          std::min(40.0, .35 * std::pow(1 - bright, -1 / .95))};
        grid[std::size_t(cell_of(spark.x)) * cells + cell_of(spark.y)].push_back(spark);
    }
    struct Streak {
        float x, y, dx, dy, flux; // image centre, half length in pixels, light per pixel
        float radius, redshift;
    };
    std::vector<std::vector<Streak>> rows(std::size_t(std::max(0, h - 1)));
    const double scale = h / 720.0;
    // Where each pixel sees the disk's midplane, and through how much gas.
    struct Plane {
        float radius{}, azimuth{}, redshift{}, through{}; // radius 0: not at all
    };
    const bool gas = map.gas.size() == map.samples.size();
    auto plane = [&](std::size_t i) -> Plane {
        if (gas) {
            const auto &g = map.gas[i];
            return {g.plane_radius, g.plane_azimuth, g.plane_redshift, g.plane_through};
        }
        const auto &s = map.samples[i];
        return s.kind == Kind::disk ? Plane{s.radius, s.azimuth, s.redshift, 1} : Plane{};
    };
    parallel(h - 1, threads, [&](int y) {
        for (int x = 0; x + 1 < w; ++x)
            for (int half = 0; half < 2; ++half) {
                const std::array<std::array<int, 2>, 3> at{
                    {{x + half, y + half}, {x + 1, y}, {x, y + 1}}};
                std::array<Plane, 3> s{};
                std::array<double, 3> px{}, py{};
                bool disk = true;
                for (std::size_t m = 0; m < 3; ++m) {
                    s[m] = plane(std::size_t(at[m][1]) * w + at[m][0]);
                    disk = disk && s[m].radius > 0;
                    px[m] = s[m].radius * std::cos(s[m].azimuth);
                    py[m] = s[m].radius * std::sin(s[m].azimuth);
                }
                if (!disk)
                    continue;
                const double ax = px[1] - px[0], ay = py[1] - py[0], bx = px[2] - px[0],
                             by = py[2] - py[0], area = ax * by - ay * bx;
                if (std::abs(area) < 1e-12 || std::hypot(ax, ay) > 1 || std::hypot(bx, by) > 1)
                    continue; // folded or not resolved here
                const auto [lowx, highx] = std::minmax({px[0], px[1], px[2]});
                const auto [lowy, highy] = std::minmax({py[0], py[1], py[2]});
                for (int a = cell_of(lowx); a <= cell_of(highx); ++a)
                    for (int b = cell_of(lowy); b <= cell_of(highy); ++b)
                        for (const auto &p : grid[std::size_t(a) * cells + b]) {
                            const double u1 = ((p.x - px[0]) * by - (p.y - py[0]) * bx) / area,
                                         u2 = (ax * (p.y - py[0]) - ay * (p.x - px[0])) / area,
                                         u0 = 1 - u1 - u2;
                            if (u0 < 0 || u1 < 0 || u2 < 0)
                                continue;
                            // One step along the orbit, seen in the image.
                            const double step = .035 * std::sqrt(inner / p.r);
                            const double ox = -p.y / p.r * step, oy = p.x / p.r * step;
                            const double v1 = (ox * by - oy * bx) / area,
                                         v2 = (ax * oy - ay * ox) / area;
                            const double limit = 14 * scale;
                            double dx = (at[1][0] - at[0][0]) * v1 + (at[2][0] - at[0][0]) * v2,
                                   dy = (at[1][1] - at[0][1]) * v1 + (at[2][1] - at[0][1]) * v2;
                            const double length = std::hypot(dx, dy);
                            if (length > limit)
                                dx *= limit / length, dy *= limit / length;
                            const double g = u0 * s[0].redshift + u1 * s[1].redshift + u2 * s[2].redshift;
                            // Some specks sit above the midplane, so deep gas dims them less.
                            const double seen = .15 + .85 * (u0 * s[0].through + u1 * s[1].through + u2 * s[2].through);
                            rows[std::size_t(y)].push_back(
                                {float(u0 * at[0][0] + u1 * at[1][0] + u2 * at[2][0]),
                                 float(u0 * at[0][1] + u1 * at[1][1] + u2 * at[2][1]), float(dx),
                                 float(dy), float(p.bright * seen * g * g * g * g * std::pow(inner / p.r, 2.2)),
                                 float(p.r), float(g)});
                        }
            }
    });
    const double sigma = .55 * std::max(scale, .9);
    for (const auto &row : rows)
        for (const auto &s : row) {
            const float heat = std::pow(float(inner) / s.radius, .75F) * s.redshift;
            const auto c = look == Look::blue ? glow(30000 * heat)
                                              : glow(5200 * std::sqrt(std::clamp(heat, .2F, 1.6F)));
            const double length = std::hypot(s.dx, s.dy), reach = 3 * sigma;
            const double tx = length > 0 ? s.dx / length : 1, ty = length > 0 ? s.dy / length : 0;
            const float peak = .30F * gain * s.flux;
            for (int y = int(std::floor(s.y - std::abs(s.dy) - reach)); y <= s.y + std::abs(s.dy) + reach; ++y)
                for (int x = int(std::floor(s.x - std::abs(s.dx) - reach)); x <= s.x + std::abs(s.dx) + reach; ++x) {
                    if (x < 0 || y < 0 || x >= w || y >= h)
                        continue;
                    const std::size_t i = std::size_t(y) * w + x;
                    if (!(plane(i).radius > 0))
                        continue;
                    const double along = (x - s.x) * tx + (y - s.y) * ty,
                                 across = (y - s.y) * tx - (x - s.x) * ty,
                                 past = std::max(0.0, std::abs(along) - length);
                    const float f = peak * float(std::exp(-(across * across + past * past) / (2 * sigma * sigma)));
                    for (std::size_t k = 0; k < 3; ++k)
                        light[i][k] += c[k] * f;
                }
        }
}
} // namespace

std::vector<StarImage> place_stars(const LightMap &map, std::span<const Star> stars,
                                   unsigned threads, double cap, double span) {
    return place_stars(map, stars, StarIndex(stars), threads, cap, span);
}

std::vector<LinearColour> light_image(const LightMap &map, Look look, DevelopOptions options) {
    if (look == Look::plain)
        throw std::invalid_argument("the plain look has no light image");
    const int w = map.width, h = map.height;
    const std::size_t n = map.samples.size();
    const unsigned threads = thread_count(options.threads);
    const Effects fx = clamped(options.effects);
    const float detail = fx.on ? fx.detail : 0.F;
    auto st = style(look);
    st.band_gain *= fx.on ? fx.sky : 1.F;
    const double scale = h / 720.0; // blur and star sizes are given at 720 rows
    std::vector<Colour> light(n);
    auto shade = [&](const LightSample &s, float footprint) -> Colour {
        if (s.kind == Kind::sky)
            return sky_colour(s, look, st, footprint);
        if (s.kind == Kind::disk)
            return disk_colour(s, look, map, detail, footprint);
        return {};
    };
    auto footprint = [&](int x, int y) {
        const std::size_t i = std::size_t(y) * w + x;
        const auto &s = map.samples[i];
        float size = 0;
        auto step = [&](const LightSample &q) {
            if (q.kind != s.kind)
                return;
            if (s.kind == Kind::disk)
                size = std::max(size, std::abs(s.radius - q.radius));
            else
                size = std::max(size, std::hypot(s.direction[0] - q.direction[0],
                                                 s.direction[1] - q.direction[1],
                                                 s.direction[2] - q.direction[2]));
        };
        const bool lit = s.kind == Kind::sky || (s.kind == Kind::disk && detail > 0);
        if (lit && x > 0)
            step(map.samples[i - 1]);
        if (lit && y > 0)
            step(map.samples[i - w]);
        return size;
    };
    lattice(); // build before the threads need it
    parallel(h, threads, [&](int y) {
        for (int x = 0; x < w; ++x)
            light[std::size_t(y) * w + x] =
                shade(map.samples[std::size_t(y) * w + x], footprint(x, y));
    });
    std::vector<float> sky_part(n); // how much of each pixel shows sky
    for (std::size_t i = 0; i < n; ++i)
        sky_part[i] = map.samples[i].kind == Kind::sky ? 1.F : 0.F;
    auto veil = [&](Colour &c, float &sky, const GasSample &g) {
        const auto front = gas_colour(g, look);
        for (std::size_t k = 0; k < 3; ++k)
            c[k] = front[k] + g.through * c[k];
        sky *= g.through;
    };
    const bool gas = map.gas.size() == n;
    if (gas)
        parallel(h, threads, [&](int y) {
            for (std::size_t i = std::size_t(y) * w; i < std::size_t(y + 1) * w; ++i)
                veil(light[i], sky_part[i], map.gas[i]);
        });
    if (map.edge_samples.size() == 4 * map.edges.size() &&
        (!gas || map.edge_gas.size() == map.edge_samples.size()))
        parallel(int(map.edges.size()), threads, [&](int e) {
            const std::size_t i = map.edges[std::size_t(e)];
            const float size = footprint(int(i % std::size_t(w)), int(i / std::size_t(w)));
            Colour sum{};
            float sky = 0;
            for (std::size_t j = 0; j < 4; ++j) {
                const auto &s = map.edge_samples[4 * std::size_t(e) + j];
                auto c = shade(s, size);
                float clear = s.kind == Kind::sky ? 1.F : 0.F;
                if (gas)
                    veil(c, clear, map.edge_gas[4 * std::size_t(e) + j]);
                for (std::size_t k = 0; k < 3; ++k)
                    sum[k] += c[k] / 4;
                sky += clear / 4;
            }
            light[i] = sum;
            sky_part[i] = sky;
        });

    if (options.stars && st.star_gain > 0) {
        const double sigma = .62 * std::max(scale, .9);
        const float gain = st.star_gain * float(scale * scale);
        const auto &sky = sky_for(look);
        for (const auto &s : place_stars(map, sky.stars, sky.index, threads, 60, .2)) {
            const int cx = int(s.x), cy = int(s.y);
            std::array<double, 81> weight{};
            double total = 0;
            for (int j = 0; j < 81; ++j) {
                const double dx = cx - 4 + j % 9 - s.x, dy = cy - 4 + j / 9 - s.y;
                total += weight[std::size_t(j)] = std::exp(-(dx * dx + dy * dy) / (2 * sigma * sigma));
            }
            // Fades in over the outer 2% of the picture. In a film a bright star
            // crossing the border would otherwise flash for a single frame.
            const double inside = std::clamp(
                std::min({s.x, s.y, w - 1 - s.x, h - 1 - s.y}) / (.02 * h), 0.0, 1.0);
            const float fade = float(inside * inside * (3 - 2 * inside));
            const auto c = glow(float(s.temperature));
            for (int j = 0; j < 81; ++j) {
                const int x = cx - 4 + j % 9, y = cy - 4 + j / 9;
                if (x < 0 || y < 0 || x >= w || y >= h)
                    continue;
                const std::size_t i = std::size_t(y) * w + x;
                const float f = float(s.flux * weight[std::size_t(j)] / total) * gain * fade * sky_part[i];
                for (std::size_t k = 0; k < 3; ++k)
                    light[i][k] += c[k] * f;
            }
        }
    }

    if (options.stars && fx.on && fx.sparks > 0 && look != Look::radio)
        add_sparks(light, map, look, fx.sparks, threads);
    return light;
}

std::vector<LinearColour> average_light(const std::vector<LinearColour> &light, int w, int h, int n,
                                        unsigned threads) {
    if (n < 1 || w % n || h % n || light.size() != std::size_t(w) * std::size_t(h))
        throw std::invalid_argument("picture size must be a multiple of the rays per side");
    const int ow = w / n, oh = h / n;
    std::vector<LinearColour> out(std::size_t(ow) * oh);
    parallel(oh, thread_count(threads), [&](int y) {
        for (int x = 0; x < ow; ++x) {
            LinearColour sum{};
            float total = 0;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    const auto &c = light[std::size_t(y * n + j) * w + x * n + i];
                    const float weight = 1 / (1 + std::max({c[0], c[1], c[2]}));
                    for (std::size_t k = 0; k < 3; ++k)
                        sum[k] += weight * c[k];
                    total += weight;
                }
            for (std::size_t k = 0; k < 3; ++k)
                out[std::size_t(y) * ow + x][k] = sum[k] / total;
        }
    });
    return out;
}

std::vector<std::uint32_t> finish_image(std::vector<LinearColour> light, int w, int h, Look look,
                                        const Effects &effects, unsigned threads) {
    const std::size_t n = light.size();
    if (look != Look::radio)
        return expose(std::move(light), w, h, clamped(effects), threads);
    std::vector<std::uint32_t> out(n);
    std::vector<float> beam(n);
    for (std::size_t i = 0; i < n; ++i)
        beam[i] = light[i][0];
    blur(beam, w, h, 13 * (h / 720.0));
    const float top = std::max(1e-12F, *std::max_element(beam.begin(), beam.end()));
    constexpr std::array<Colour, 6> ramp{{{0, 0, 0}, {.10F, .005F, 0}, {.42F, .05F, 0},
                                          {.85F, .24F, .01F}, {1, .62F, .10F}, {1, .93F, .55F}}};
    for (std::size_t i = 0; i < n; ++i) {
        const float v = 5 * std::pow(std::clamp(beam[i] / top, 0.F, 1.F), .8F);
        const int k = std::min(int(v), 4);
        Colour c;
        for (std::size_t j = 0; j < 3; ++j)
            c[j] = std::lerp(ramp[std::size_t(k)][j], ramp[std::size_t(k) + 1][j], v - float(k));
        out[i] = pack(c);
    }
    return out;
}

std::vector<std::uint32_t> develop(const LightMap &map, Look look, DevelopOptions options) {
    if (look != Look::plain)
        return finish_image(light_image(map, look, options), map.width, map.height, look,
                            options.effects, options.threads);
    std::vector<std::uint32_t> out(map.samples.size());
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = map.samples[i].plain;
    return out;
}
} // namespace gravastar::rendering

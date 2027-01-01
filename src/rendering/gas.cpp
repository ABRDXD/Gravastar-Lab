// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/rendering/gas.hpp"
#include "gravastar/optics/chart.hpp"
#include "image_math.hpp"
#include <bit>
#include <stdexcept>

namespace gravastar::rendering {
namespace o = optics;
void check_gas(const GasDisk &gas, const o::Scene &s) {
    const auto &p = s.geometry;
    if (p.family != geometry::Family::toy && p.family != geometry::Family::kerr)
        throw std::invalid_argument("gas needs the toy or Kerr family");
    if (!s.angular)
        throw std::invalid_argument("gas needs an angular-patch scene");
    if (!(gas.inner > (p.family == geometry::Family::toy ? p.r_out : 0)) || !(gas.outer > gas.inner) ||
        !(gas.outer < s.settings.outer_radius))
        throw std::invalid_argument("gas must lie between the shell and the edge of the scene");
    if (!(gas.thickness > 0 && gas.thickness <= .3) || !(gas.depth >= 0 && gas.depth <= 1000) ||
        !(gas.stride >= .005 && gas.stride <= 1) || !std::isfinite(gas.time))
        throw std::invalid_argument("invalid gas values");
    if (!o::keplerian_annulus_supported(p, gas.inner, gas.outer))
        throw std::invalid_argument("gas leaves the stable circular orbits");
}
GasSample gas_start(const o::State &launch) {
    GasSample out;
    const auto bits = detail::splitmix(std::bit_cast<std::uint64_t>(launch[6])) ^
                      std::bit_cast<std::uint64_t>(launch[7]);
    out.offset = float(detail::unit(detail::splitmix(bits)));
    return out;
}
namespace {
// The functions below mirror shaders/gravastar_gas.glsl line by line.
struct V3 {
    float x{}, y{}, z{};
};
float corner(int x, int y, int z) {
    std::uint32_t h = std::uint32_t(x) * 0x8da6b343U ^ std::uint32_t(y) * 0xd8163841U ^
                      std::uint32_t(z) * 0xcb1ab31fU;
    h ^= h >> 13;
    h *= 0x5bd1e995U;
    h ^= h >> 15;
    h *= 0x5bd1e995U;
    h ^= h >> 14;
    return float(h >> 8) * (1.F / 16777216.F);
}
float mix(float a, float b, float t) { return a * (1 - t) + b * t; }
float noise(V3 p) {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    const int x = int(fx), y = int(fy), z = int(fz);
    const float a = mix(corner(x, y, z), corner(x + 1, y, z), tx);
    const float b = mix(corner(x, y + 1, z), corner(x + 1, y + 1, z), tx);
    const float c = mix(corner(x, y, z + 1), corner(x + 1, y, z + 1), tx);
    const float d = mix(corner(x, y + 1, z + 1), corner(x + 1, y + 1, z + 1), tx);
    return mix(mix(a, b, ty), mix(c, d, ty), tz);
}
float clouds(V3 p, int octaves) {
    float sum = 0, weight = .5F, total = 0, f = 1;
    for (int i = 0; i < octaves; ++i) {
        const float s = 17 * f;
        sum += weight * (noise({p.x * f + s, p.y * f + s, p.z * f + s}) - .5F);
        total += weight;
        weight *= .55F;
        f *= 2.03F;
    }
    return sum / total;
}
struct Model {
    float mass, spin, inner, outer, thickness, depth, stride, time;
};
struct Density {
    float density, brightness;
};
Density density(const Model &m, V3 p, float R) {
    const float zn = p.z / (m.thickness * R);
    if (std::abs(zn) > 6)
        return {0, 1};
    const float root = std::sqrt(m.mass);
    const float turned = root / (R * std::sqrt(R) + m.spin * root) * m.time; // Kerr circular orbit
    const float co = std::cos(turned), si = std::sin(turned);
    const float x = (p.x * co + p.y * si) / R, y = (p.y * co - p.x * si) / R;
    const float z = p.z * (.05F / m.thickness);
    const float bend = clouds({R * .9F, x * 2.5F + 60 + z * .6F, y * 2.5F + 60}, 3);
    const float u = R + 1.1F * bend;
    const float clump =
        clouds({u * 1.3F + z * 1.1F, x * 5 + 83 + z * 1.7F, y * 5 + 83 - z}, 4);
    const float tall = std::clamp(1 + 3 * clump, .25F, 2.4F);
    const float level = zn / tall;
    if (std::abs(level) > 3)
        return {0, 1};
    const float thread =
        clouds({u * 7 + z * 5, x * 2.6F + 71 + z * 3, y * 2.6F + 71 - z * 3}, 5);
    const float edge = std::clamp((m.outer - R) / (m.outer - m.inner) / .75F, 0.F, 1.F);
    return {std::exp(-.5F * level * level + 13 * thread + 9 * clump) * std::pow(edge, 1.6F) *
                std::clamp((R - m.inner) / .25F, 0.F, 1.F),
            std::clamp(std::exp(10 * thread + 7 * clump), .05F, 8.F)};
}
struct Place {
    V3 p, v;
    double affine{}, axial{};
};
Place place(const o::Parameters &g, const o::Point &point) {
    const auto &y = point.state;
    const auto d = o::angular_rhs(g, y);
    const float ax = float(y[2]), ay = float(y[3]), dx = float(d[2]), dy = float(d[3]);
    const float k = 2 / (1 + ax * ax + ay * ay), dk = -k * k * (ax * dx + ay * dy),
                side = point.chart == o::Chart::north ? 1.F : -1.F, r = float(y[1]), dr = float(d[1]);
    const V3 n{k * ax, k * ay, side * (k - 1)}, dn{dk * ax + k * dx, dk * ay + k * dy, side * dk};
    return {{r * n.x, r * n.y, r * n.z},
            {dr * n.x + r * dn.x, dr * n.y + r * dn.y, dr * n.z + r * dn.z},
            point.affine,
            o::axial_momentum(y, point.chart)};
}
// Cubic through both ends of a step with their rates; w from 0 to 1.
V3 path(const Place &a, const Place &b, float h, float w) {
    const float w2 = w * w, w3 = w2 * w;
    const float c0 = 2 * w3 - 3 * w2 + 1, c1 = (w3 - 2 * w2 + w) * h, c2 = 3 * w2 - 2 * w3,
                c3 = (w3 - w2) * h;
    return {c0 * a.p.x + c1 * a.v.x + c2 * b.p.x + c3 * b.v.x,
            c0 * a.p.y + c1 * a.v.y + c2 * b.p.y + c3 * b.v.y,
            c0 * a.p.z + c1 * a.v.z + c2 * b.p.z + c3 * b.v.z};
}
// Photon frequency seen by gas on the circular orbit of the exterior (Kerr)
// metric in the midplane.
float frequency(const Model &m, float R, float pt, float axial) {
    const float omega = std::sqrt(m.mass) / (R * std::sqrt(R) + m.spin * std::sqrt(m.mass));
    const float c = 2 * m.mass / R, turn = 1 - m.spin * omega;
    const float ut =
        1 / std::sqrt(1 - (R * R + m.spin * m.spin) * omega * omega - c * turn * turn);
    return std::abs(pt + omega * axial) * ut;
}
void cross(const Model &m, GasSample &s, V3 p, float pt, float axial) {
    s.plane_radius = std::hypot(p.x, p.y);
    s.plane_azimuth = std::atan2(p.y, p.x);
    s.plane_redshift = 1 / frequency(m, s.plane_radius, pt, axial);
    s.plane_through = s.through;
}
void add_step(const Model &m, GasSample &s, const Place &a, const Place &b, float pt) {
    const float ra = std::hypot(a.p.x, a.p.y), rb = std::hypot(b.p.x, b.p.y);
    const float top = 6 * m.thickness * std::max(ra, rb) + .2F;
    if (std::min(a.p.z, b.p.z) > top || std::max(a.p.z, b.p.z) < -top)
        return;
    const float h = float(b.affine - a.affine);
    const float span = std::hypot(b.p.x - a.p.x, b.p.y - a.p.y, b.p.z - a.p.z);
    if (!(h > 0) || !(span > 0))
        return;
    const float rate = span / h, ds = m.stride * std::max(1.F, ra / 8), axial = float(a.axial);
    float at = s.offset * ds;
    // First crossing of the midplane, found on the curve itself so that it
    // does not depend on where the samples fall.
    float crossing = 2 * span;
    V3 plane{};
    if (s.plane_radius == 0 && a.p.z * b.p.z < 0) {
        // False position: steps are short, so the curve is nearly straight.
        float low = 0, high = 1, below = a.p.z, above = b.p.z, w = 0;
        for (int i = 0; i < 5; ++i) {
            w = low + (high - low) * below / (below - above);
            plane = path(a, b, h, w);
            if (plane.z * a.p.z > 0)
                low = w, below = plane.z;
            else
                high = w, above = plane.z;
        }
        if (const float R = std::hypot(plane.x, plane.y); R > m.inner && R < m.outer)
            crossing = w * span;
    }
    for (; at < span && s.through > gas_opaque; at += ds) {
        if (at > crossing) {
            crossing = 2 * span;
            cross(m, s, plane, pt, axial);
        }
        const V3 p = path(a, b, h, at / span);
        const float R = std::hypot(p.x, p.y);
        if (R <= m.inner || R >= m.outer)
            continue;
        const float nu = frequency(m, R, pt, axial), g = 1 / nu;
        const auto gas = density(m, p, R);
        if (gas.density <= 0)
            continue;
        const float kappa = m.depth * std::sqrt(m.inner / R) / (2.5F * m.thickness * R);
        const float kept = std::exp(-kappa * gas.density * nu * ds / rate);
        const float q = m.inner / R, g2 = g * g;
        const float light = s.through * (1 - kept) * gas.brightness * g2 * g2 * q * q * q;
        s.light += light;
        s.heat += light * g * std::pow(q, .75F);
        s.through *= kept;
    }
    if (crossing <= span && s.through > gas_opaque)
        cross(m, s, plane, pt, axial);
    s.offset = (at - span) / ds;
}
} // namespace

void add_gas(const GasDisk &gas, const o::Scene &scene, const o::Trace &trace, GasSample &sample) {
    const auto &g = scene.geometry;
    const Model m{float(g.mass),        float(g.spin),      float(gas.inner),  float(gas.outer),
                  float(gas.thickness), float(gas.depth),   float(gas.stride), float(gas.time)};
    const o::Point *last = nullptr;
    Place from;
    for (const auto &point : trace.trajectory) {
        if (point.chart != o::Chart::north && point.chart != o::Chart::south) {
            last = nullptr;
            continue;
        }
        const auto to = place(g, point);
        if (last && sample.through >= gas_opaque &&
            !(last->state[1] < gas.inner && point.state[1] < gas.inner))
            add_step(m, sample, from, to, float(last->state[4]));
        last = &point;
        from = to;
    }
}
} // namespace gravastar::rendering

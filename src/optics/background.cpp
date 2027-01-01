// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/optics/background.hpp"
#include "gravastar/optics/chart.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace gravastar::optics {
namespace {
std::uint64_t splitmix(std::uint64_t x) {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}
double unit(std::uint64_t x) { return double(x >> 11) * 0x1.0p-53; }
} // namespace

StarCatalogue make_catalogue(const StarField &f) {
  if (f.count < 1 || !(f.width > 0) || !(f.range >= 1))
    throw std::invalid_argument("invalid star field");
  StarCatalogue out;
  out.field = f;
  out.stars.reserve(f.count);
  const double golden = std::numbers::pi * (3 - std::sqrt(5.0));
  for (int i = 0; i < f.count; ++i) {
    // Fibonacci lattice with hashed jitter of about one lattice spacing.
    const std::uint64_t h = splitmix(f.seed * 0x100000001b3ULL + i);
    const double z0 = 1 - (2 * (i + .5)) / f.count;
    const double spacing = 2.0 / f.count;
    const double z = std::clamp(z0 + (unit(h) - .5) * spacing, -1.0, 1.0);
    const double phi = golden * i + (unit(splitmix(h)) - .5) * golden;
    out.stars.push_back({std::sqrt(std::max(0.0, 1 - z * z)), std::cos(phi),
                         std::sin(phi), z,
                         std::pow(f.range, -unit(splitmix(h ^ 0x5bd1e995)))});
  }
  return out;
}

double star_intensity(const StarCatalogue &catalogue,
                      const std::array<double, 3> &n) {
  const double length = std::hypot(n[0], n[1], n[2]);
  if (!(std::abs(length - 1) < 1e-9))
    throw std::invalid_argument("star field direction must be a unit vector");
  const double w = catalogue.field.width, w2 = w * w, cutoff = 40 * w2;
  double sum = 0;
  // Unit vectors with 1 - dot <= cutoff lie within sqrt(2 cutoff) of each
  // other, so their z differ by no more. make_catalogue() stores the stars by
  // falling z: only a run of them can contribute. The margin covers rounding.
  const double reach = std::sqrt(2 * cutoff) + 1e-6;
  const auto from = std::partition_point(
      catalogue.stars.begin(), catalogue.stars.end(),
      [&](const auto &s) { return s.z > n[2] + reach; });
  const auto to = std::partition_point(
      from, catalogue.stars.end(),
      [&](const auto &s) { return s.z >= n[2] - reach; });
  // Same expression order as the original per-call construction, so values
  // are bit-identical to it.
  for (auto star = from; star != to; ++star) {
    const auto &s = *star;
    const double dot = n[0] * s.rho * s.cos_phi + n[1] * s.rho * s.sin_phi +
                       n[2] * s.z;
    const double x = 1 - dot;
    if (x > cutoff) // exp(-40)
      continue;
    sum += s.brightness * std::exp(-x / w2);
  }
  return sum;
}

double star_intensity(const StarField &f, const std::array<double, 3> &n) {
  return star_intensity(make_catalogue(f), n);
}

std::array<double, 3> sky_direction(const Point &point) {
  const auto &y = point.state;
  if (point.chart == Chart::boyer_lindquist)
    return {std::sin(y[2]) * std::cos(y[3]), std::sin(y[2]) * std::sin(y[3]),
            std::cos(y[2])};
  if (point.chart == Chart::core_cartesian)
    throw std::invalid_argument("sky direction is undefined in the core patch");
  const double q = y[2] * y[2] + y[3] * y[3];
  const double pole = point.chart == Chart::north ? 1 : -1;
  return {2 * y[2] / (1 + q), 2 * y[3] / (1 + q), pole * (1 - q) / (1 + q)};
}

BackgroundSample background_emission(const Parameters &p, const Point &escape,
                                     double nu_observer,
                                     const StarCatalogue &stars) {
  if (!std::isfinite(nu_observer) || nu_observer <= 0)
    throw std::invalid_argument("invalid observer frequency");
  // d/dt is the same vector in BL and in the angular patches, so g_tt is.
  const double gtt = escape.chart == Chart::boyer_lindquist
                         ? metric(p, escape.state).metric[0][0]
                         : angular_metric(p, escape.state).metric[0][0];
  if (!(gtt < 0))
    throw std::runtime_error("no static emitter at the escape point");
  const double nu = -escape.state[4] / std::sqrt(-gtt);
  if (!(nu > 0))
    throw std::runtime_error("nonpositive background emitter frequency");
  BackgroundSample out;
  out.direction = sky_direction(escape);
  out.emitted_frequency = nu;
  out.redshift = nu_observer / nu;
  out.linear_intensity =
      std::pow(out.redshift, 4) * star_intensity(stars, out.direction);
  if (!std::isfinite(out.linear_intensity))
    throw std::runtime_error("nonfinite background intensity");
  return out;
}

DistantSky distant_sky(const Parameters &p, const Point &escape,
                       double nu_observer) {
  using V = std::array<double, 3>;
  const auto &y = escape.state;
  const double energy = -y[4], m = p.mass, a = p.spin;
  if (!(nu_observer > 0) || !(energy > 0) || !(y[1] > 0))
    throw std::invalid_argument("invalid ray for the distant sky");
  // In Mino time (d/dl = Sigma d/d affine) the angles of a Kerr light ray move
  // on the unit sphere under the potential (a E sin theta)^2 / 2, plus a drift
  // about the axis that depends on r alone. Vectors avoid the poles.
  const V n = sky_direction(escape);
  V v{};
  if (escape.chart == Chart::boyer_lindquist) {
    const double st = std::sin(y[2]), ct = std::cos(y[2]), sp = std::sin(y[3]),
                 cp = std::cos(y[3]), around = y[7] / st;
    v = {y[6] * ct * cp - around * sp, y[6] * ct * sp + around * cp,
         -y[6] * st};
  } else {
    const double k = (1 + y[2] * y[2] + y[3] * y[3]) / 2; // sphere: |d|^2 / k^2
    const double pole = escape.chart == Chart::north ? 1 : -1;
    const V dx{1 - y[2] * n[0], -y[2] * n[1], -y[2] * (pole + n[2])};
    const V dy{-y[3] * n[0], 1 - y[3] * n[1], -y[3] * (pole + n[2])};
    for (int i = 0; i < 3; ++i)
      v[i] = k * (y[6] * dx[i] + y[7] * dy[i]);
  }
  const double axial = n[0] * v[1] - n[1] * v[0], ae = a * energy;
  const double carter = v[0] * v[0] + v[1] * v[1] + v[2] * v[2] +
                        ae * ae * (1 - n[2] * n[2]) - 2 * ae * axial;
  // Mino time and drift from here to infinity, in u = 1/r: both integrands are
  // smooth down to u = 0. Eight-point Gauss-Legendre: below 1e-5 rad while the
  // ray came nearer than 0.9 of this radius, the farthest camera in the studio.
  constexpr double node[]{.1834346424956498, .5255324099163290,
                          .7966664774136267, .9602898564975363};
  constexpr double weight[]{.3626837833783620, .3137066458778873,
                            .2223810344533745, .1012285362903763};
  double time = 0, drift = 0;
  for (int i = 0; i < 8; ++i) {
    const double u = (1 + (i % 2 ? 1 : -1) * node[i / 2]) / (2 * y[1]);
    const double reach = energy * (1 + a * a * u * u) - a * axial * u * u;
    const double delta = 1 - 2 * m * u + a * a * u * u;
    const double radial = reach * reach - delta * carter * u * u;
    if (!(radial > 0))
      throw std::runtime_error("the ray does not reach the distant sky");
    const double step = weight[i / 2] / (2 * y[1] * std::sqrt(radial));
    time += step;
    drift += step * a * (2 * m * u * energy - a * axial * u * u) / delta;
  }
  // Follow the ray outwards, whichever way its photon travels.
  const double way = y[5] < 0 ? -1 : 1;
  const double kick = ae * ae * n[2] * time / 2;
  double speed = 0;
  for (int i = 0; i < 3; ++i) {
    v[i] = way * v[i] + kick * ((i == 2 ? 1 : 0) - n[2] * n[i]);
    speed += v[i] * v[i];
  }
  speed = std::sqrt(speed);
  const double c = std::cos(speed * time),
               s = speed > 0 ? std::sin(speed * time) / speed : time;
  const double cd = std::cos(way * drift), sd = std::sin(way * drift);
  const V far{c * n[0] + s * v[0], c * n[1] + s * v[1], c * n[2] + s * v[2]};
  return {{cd * far[0] - sd * far[1], sd * far[0] + cd * far[1], far[2]},
          nu_observer / energy};
}
} // namespace gravastar::optics

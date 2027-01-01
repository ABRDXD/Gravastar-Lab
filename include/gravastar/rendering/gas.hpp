// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A disk of gas with real thickness (docs/LOOKS.md, "Volumetric gas"). The
// gas glows and blocks light; what reaches the camera is summed along the
// traced light path, with the redshift of gas on circular orbits. That sum is
// physics. Where the gas sits and how bright it is are invented.
#include "gravastar/optics/scene.hpp"

namespace gravastar::rendering {
struct GasDisk {
    double inner{3}, outer{16}; // radii; the inner one must lie outside the shell
    double thickness{.035};     // height of the gas divided by its radius
    double depth{12};           // how opaque: larger hides more
    double stride{.05};         // distance between samples along the path
    double time{44.8};          // orbital motion that has wound up the pattern
};
// Gas that lets less than this through hides what is behind it: 0.3%, before
// any glow. The sum stops there, and so does the GPU's path.
inline constexpr float gas_opaque = .003F;
// Throws std::invalid_argument unless the values and the scene fit together:
// the gas must orbit where the metric is exactly Kerr.
void check_gas(const GasDisk &, const optics::Scene &);

struct GasSample {
    float light{};    // gas light reaching the camera, in units of disk intensity
    float heat{};     // sum of light * redshift * (inner / r)^(3/4)
    float through{1}; // part of the light from behind that gets through
    float offset{};   // position of the next sample, in strides
    // First crossing of the midplane, for specks carried by the gas. radius 0: none.
    float plane_radius{}, plane_azimuth{}, plane_redshift{}, plane_through{};
};
// Start value for a ray: a fixed pseudo-random offset per launch state turns
// steps between samples into fine grain instead of bands.
GasSample gas_start(const optics::State &launch);
// Adds the gas along a CPU trace made with save_trajectory. Twin of the GPU
// version in shaders/gravastar_gas.glsl.
void add_gas(const GasDisk &, const optics::Scene &, const optics::Trace &, GasSample &);
} // namespace gravastar::rendering

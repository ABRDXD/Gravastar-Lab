// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Display looks for a traced image (docs/LOOKS.md). A look turns the per-ray
// data of the tracer into colours. It never changes a ray: light paths,
// redshifts and intensities come from the tracer; colours, glow, disk
// streaks, stars and clouds are for looks only.
#include "gravastar/optics/scene.hpp"
#include "gravastar/rendering/effects.hpp"
#include "gravastar/rendering/gas.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace gravastar::rendering {
// plain is the diagnostic mapping of optics::sample_color, byte for byte.
enum class Look { gold, glass, blue, radio, plain };
inline constexpr std::array<Look, 5> all_looks{Look::gold, Look::glass, Look::blue, Look::radio,
                                               Look::plain};
std::string_view look_name(Look);  // "Gold disk"
std::string_view look_key(Look);   // "gold", for command lines
Look parse_look(std::string_view key); // throws std::invalid_argument
// One sentence on what this look adds that is not calculated.
std::string_view look_label(Look);

// The look's own starting view of a scene: camera, field of view, disk and
// escape radius. Geometry, spin and disk motion stay the scene's. plain
// returns the scene unchanged. Throws if the disk has no stable orbits.
optics::Scene look_view(const optics::Scene &, Look);
// The same look from a low, tilted camera close to a wider disk.
optics::Scene low_shot(const optics::Scene &);

// What a look needs to know about one ray.
struct LightSample {
    enum class Kind : std::uint8_t { empty, sky, disk, dark, unresolved };
    Kind kind{Kind::empty};
    bool sky_known{};            // the scene has a background: direction is set
    float redshift{1};           // g = nu_observed / nu_emitted
    float intensity{};           // disk only: g^4 (r_in/r)^3
    float radius{}, azimuth{};   // disk only: Boyer-Lindquist hit point
    std::array<float, 3> direction{}; // sky only: unit vector at the escape sphere
    std::uint32_t plain{0xff100c0cU}; // diagnostic colour, RGBA8
};
LightSample light_sample(const optics::Scene &, const optics::Frame &camera,
                         const optics::State &initial, const optics::Trace &);

struct LightMap {
    int width{}, height{};
    double fov{};                       // vertical, radians
    double disk_inner{}, disk_outer{};
    double mass{1}, spin{};
    double elapsed{};                   // orbital time the specks have moved on, in films
    std::vector<LightSample> samples;   // width * height, row by row
    // Extra rays for pixels on an edge: four per entry of `edges`, at the
    // quarter points of the pixel. Empty until traced.
    std::vector<std::uint32_t> edges;
    std::vector<LightSample> edge_samples;
    // Thick gas in front of the samples, one each, or empty without gas. The
    // samples then hold what lies behind it, never a disk hit.
    std::vector<GasSample> gas, edge_gas;
};
LightMap make_light_map(const optics::Scene &);
// Pixels whose neighbours ended differently, hit a distant part of the disk or
// show clearly different gas.
std::vector<std::uint32_t> find_edges(const LightMap &);

struct Star {
    std::array<double, 3> direction{};
    double brightness{}, temperature{};
};
struct StarImage {
    double x{}, y{};      // pixel coordinates of the image, centres at integers
    double flux{};        // brightness * g^4 * magnification
    double temperature{}; // redshifted
};
// Where the traced ray map puts point stars. Each triangle of neighbouring
// sky rays maps to a triangle of sky; a star inside it is seen at the matching
// image point, with magnification = image area / sky area, capped because it
// diverges on caustics. Triangles spanning more than `span` on the sky are
// skipped: the map is not resolved there.
std::vector<StarImage> place_stars(const LightMap &, std::span<const Star>, unsigned threads,
                                   double cap = 60, double span = .2);

// The rays that place the look's own stars: the corners of the pixel square
// around every star image whose peak, in the look's linear light before glow
// and film curve, is at least `faintest`. Sorted, each ray once. Empty for
// looks without stars.
std::vector<std::uint32_t> star_rays(const LightMap &, Look, double faintest, unsigned threads = 0);

struct DevelopOptions {
    bool stars{true};   // off while an image is still being refined
    unsigned threads{}; // 0: all hardware threads; never changes the result
    Effects effects{};  // ignored by plain; radio has its own beam and ramp
};
// RGBA8 image (0xAABBGGRR) of the map in one look: light_image() followed by
// finish_image(), or the stored diagnostic colours for plain.
std::vector<std::uint32_t> develop(const LightMap &, Look, DevelopOptions = {});
// Linear light of every pixel with stars and sparks, before glow and film.
// Uses only the detail, sparks and sky effects. Not for plain.
std::vector<LinearColour> light_image(const LightMap &, Look, DevelopOptions = {});
// Averages n x n rays into one pixel. Bright rays count less, so an edge
// against very bright gas stays smooth after the film curve.
std::vector<LinearColour> average_light(const std::vector<LinearColour> &, int width, int height,
                                        int n, unsigned threads = 0);
// The remaining effects, or beam and colour ramp for radio.
std::vector<std::uint32_t> finish_image(std::vector<LinearColour>, int width, int height, Look,
                                        const Effects &, unsigned threads = 0);
} // namespace gravastar::rendering

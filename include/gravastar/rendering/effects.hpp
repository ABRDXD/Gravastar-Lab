// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Camera and film effects for a picture in one of the looks (docs/LOOKS.md).
// They run on finished colours, after the tracer, and are only for looks: no
// effect changes a ray, a redshift or an intensity, and none is calculated
// from the physics of a gravastar. The plain look never uses them.
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace gravastar::rendering {
// The default values give the looks exactly as they are without this file.
struct Effects {
    bool on{true};     // false: no effect at all, only the look's colours
    float exposure{0}; // stops: +1 is twice the light
    float glow{1};     // light bleeding around bright gas; 1 is the look's own
    float haze{0};     // very wide, faint glow, as in misty air
    float detail{0};   // finer gas streaks in the disk
    float sparks{0};   // bright specks carried around by the gas
    float sky{1};      // brightness of the clouds behind; stars keep theirs
    float contrast{0}; // deeper blacks
    float grade{0};    // pull every colour towards one hue
    float hue{160};    // that hue in degrees: 0 red, 120 green, 240 blue
    float fringing{0}; // lens colour fringes, growing towards the corners
    float vignette{0}; // darker corners
    float grain{0};    // film grain, the same pattern every time
    bool operator==(const Effects &) const = default;
};
enum class EffectPreset { off, natural, cinematic };
inline constexpr std::array<EffectPreset, 3> all_effect_presets{
    EffectPreset::off, EffectPreset::natural, EffectPreset::cinematic};
std::string_view preset_name(EffectPreset); // "Cinematic"
std::string_view preset_key(EffectPreset);  // "cinematic", for command lines
Effects effect_preset(EffectPreset);
// Values clamped to the ranges below; not-a-number becomes the default.
Effects clamped(Effects);

// One slider: name for people, key for command lines, range.
struct EffectControl {
    std::string_view name, key;
    float Effects::*value;
    float low, high;
};
inline constexpr std::array<EffectControl, 12> effect_controls{{
    {"Exposure", "exposure", &Effects::exposure, -4, 4},
    {"Glow", "glow", &Effects::glow, 0, 4},
    {"Haze", "haze", &Effects::haze, 0, 2},
    {"Gas detail", "detail", &Effects::detail, 0, 1},
    {"Sparks", "sparks", &Effects::sparks, 0, 2},
    {"Sky clouds", "sky", &Effects::sky, 0, 2},
    {"Contrast", "contrast", &Effects::contrast, 0, 1},
    {"One colour", "grade", &Effects::grade, 0, 1},
    {"Colour", "hue", &Effects::hue, 0, 360},
    {"Colour fringes", "fringing", &Effects::fringing, 0, 1},
    {"Dark corners", "vignette", &Effects::vignette, 0, 1},
    {"Film grain", "grain", &Effects::grain, 0, 1},
}};

using LinearColour = std::array<float, 3>;
// Lens, glow and film steps: linear light in, RGBA8 (0xAABBGGRR) out.
std::vector<std::uint32_t> expose(std::vector<LinearColour> light, int width, int height,
                                  const Effects &, unsigned threads);
} // namespace gravastar::rendering

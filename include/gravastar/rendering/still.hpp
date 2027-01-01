// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// High-quality pictures: many rays per pixel, any size (docs/LOOKS.md,
// "Saving a picture"). Shared by the studio's Render button and gravastar_still.
#include "gravastar/rendering/careful.hpp"
#include "gravastar/rendering/looks.hpp"
#include <atomic>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gravastar::rendering {
// Cost and outcome of a set of traced rays.
struct TraceCost {
    std::size_t rays{};
    double gpu_milliseconds{}, preparation_milliseconds{};
    double fallback_seconds{}; // rays the GPU handed back to the CPU
    double light_seconds{};    // launch states before, light samples after
    std::array<std::size_t, 7> fallback{}; // GpuTracer::reasons
    std::size_t near_tangent{};
};
// Traces pixels of `scene` and stores what the looks need to know about each
// ray. `gas_out` is used only with gas. Returns false when cancelled.
bool trace_light(GpuTracer &, const optics::Scene &scene, const GasDisk *gas,
                 std::span<const std::array<int, 2>> pixels, LightSample *out, GasSample *gas_out,
                 const std::atomic<bool> *cancel, TraceCost &cost);
// Rays per call that keep one GPU batch well under a second on a laptop.
std::size_t batch_size(GpuTracer::Precision);

struct Still {
    optics::Scene scene;  // its size is replaced by the one below
    Look look{Look::gold};
    Effects effects{};
    int width{1920}, height{1080};
    int rays{2};          // per side: rays * rays in each pixel, more at edges
    std::optional<GasDisk> gas; // replaces the thin disk
    bool operator==(const Still &) const = delete;
};
struct StillProgress {
    std::atomic<std::size_t> done{}, total{}; // rays; the total grows once edges are known
    std::atomic<bool> colouring{}, cancel{};
    // Careful maths counts here instead: its FP32 rays make up `total`, and the
    // slower FP64 rays have their own count.
    CarefulProgress careful;
};
struct StillPicture {
    std::vector<std::uint32_t> pixels; // RGBA8; empty when cancelled
    int width{}, height{};
    double seconds{}, colour_seconds{};
    TraceCost cost;
    std::size_t redone{}; // rays traced again, or only, in FP64 by careful maths
};
// With `accurate`, careful maths: the first tracer must be FP32 and the second
// FP64, the scene keeps its own tolerance, and the rays whose FP32 answer could
// show are traced again in FP64 (docs/EDGE_STUDY.md). Not with thick gas, whose
// FP32 errors are spread over the whole disk.
StillPicture render_still(GpuTracer &, const Still &, StillProgress &, GpuTracer *accurate = nullptr);
// Memory a still needs at its peak, in bytes.
std::size_t still_memory(const Still &, bool careful = false);
// Throws unless FILE.png and its note can be written: the name ends in .png,
// neither exists yet and the folder (made if missing) accepts files.
void check_still_path(const std::filesystem::path &png);
// Writes FILE.png, and FILE.json saying how it was made, what is calculated
// and what is only for looks. Never overwrites an existing picture.
void save_still(const std::filesystem::path &png, const StillPicture &, const Still &,
                std::string_view scene_name, GpuTracer::Precision, std::string_view device);
// ~/Pictures/Gravastar (or XDG_PICTURES_DIR), else results/local/renders.
std::filesystem::path picture_folder();
} // namespace gravastar::rendering

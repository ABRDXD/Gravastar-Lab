// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Fast maths with careful edges (docs/EDGE_STUDY.md). Every ray of a grid is
// traced in FP32; only the rays most likely to be wrong are traced again in
// FP64. The result is close to a full FP64 image, not identical to it.
#include "gravastar/rendering/GpuTracer.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace gravastar::rendering {
// What the rule needs to know about a traced ray.
struct RayMark {
    optics::Outcome outcome{};
    float affine{};       // where it ended, to tell images of the disk apart
    std::uint32_t cost{}; // right-hand-side calls
};
struct CarefulRule {
    float disk_affine{.5F}; // neighbouring disk hits further apart than this are redone
    double longest{.002};   // and so is this share of the grid: the costliest FP32 rays
};
// Applies the rule to a width x height grid: a ray is redone when its outcome
// or its disk image differs from one of its eight neighbours, or when it is
// among the costliest. `redo` traces the listed rays again and updates their
// marks; the neighbour part then repeats until it lists nothing new. `redo`
// returns false to stop early. Returns the number of rays listed.
std::size_t redo_risky(std::vector<RayMark> &marks, int width, int height, const CarefulRule &rule,
                       const std::function<bool(std::span<const std::uint32_t>)> &redo);

struct CarefulResult {
    std::size_t rays{}, redone{};
    std::array<std::size_t, 7> fallback{}; // GpuTracer::reasons, both passes
    double fast_seconds{}, careful_seconds{};              // wall time of each pass
    double fast_gpu_milliseconds{}, careful_gpu_milliseconds{}; // of which on the GPU
    double preparation_milliseconds{};                     // building kernels, first use only
    bool cancelled{};
};
// Receives ray `index` = y * width + x. Called from several threads, never
// twice at once for one index; a redone ray is delivered again and replaces
// the first delivery.
using RaySink = std::function<void(std::size_t index, const optics::Frame &camera,
                                   const optics::State &initial, const optics::Trace &)>;
// Names more rays to redo in FP64, by index, after the sink has everything the
// rule asked for. Asked again after each round until it names no new ray; rays
// already redone are skipped.
using MoreRays = std::function<std::vector<std::uint32_t>()>;
// Counts for a progress bar, readable from another thread.
struct CarefulProgress {
    std::atomic<std::size_t> done{};             // FP32 rays
    std::atomic<std::size_t> redone{}, risky{}; // FP64 rays; `risky` grows with each round
};
// Traces one ray per pixel of `scene` at its own width and height. For several
// rays per pixel, pass a scene that many times wider and taller. `fast` must be
// an FP32 tracer and `accurate` an FP64 one; FP64 rays use the scene's tolerance.
CarefulResult trace_careful(GpuTracer &fast, GpuTracer &accurate, const optics::Scene &scene,
                            const RaySink &sink, const CarefulRule &rule = {},
                            const std::atomic<bool> *cancel = nullptr, const MoreRays &more = {},
                            CarefulProgress *progress = nullptr);
inline constexpr double careful_fast_tolerance = 1e-6; // FP32 pass (docs/GPU_TRACER.md)
} // namespace gravastar::rendering

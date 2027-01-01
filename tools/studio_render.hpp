// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Progressive studio render on a worker thread. The worker owns one GpuTracer
// per maths setting (docs/GPU_TRACER.md), made when first used, and refines the image coarse to fine: one
// ray per 16x16 block, then 8, 4, 2 and 1, each sample filling its block
// until finer samples replace it. A new job cancels the current one between
// chunks and restarts from the coarsest level.
// The light data of every ray is kept, so another look (docs/LOOKS.md) recolours
// the finished image without tracing it again.
#include "gravastar/optics/scene.hpp"
#include "gravastar/rendering/GpuTracer.hpp"
#include "gravastar/rendering/looks.hpp"
#include "gravastar/rendering/still.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace gravastar::studio {
// Accurate: FP64 at the scene's own tolerance, the reference path.
// Fast: FP32 at fast_tolerance, the recorder's preview path. FP32 cannot meet
// the scene tolerance: most rays would fail their null check and go to the CPU.
enum class Maths { accurate, fast };
inline constexpr double fast_tolerance = 1e-6;
inline optics::Scene with_maths(const optics::Scene &s, Maths m) {
    return m == Maths::fast ? optics::with_tolerance(s, fast_tolerance) : s;
}
struct RenderJob {
    optics::Scene scene;   // width/height are the render resolution
    Maths maths{Maths::accurate}; // applied to the scene by the worker
    std::string name;
    rendering::Look look{rendering::Look::plain};
    rendering::Effects effects{}; // not used by plain
    // Thick gas instead of the scene's thin disk, for looks that can show it.
    std::optional<rendering::GasDisk> gas{};
};
// A high-quality picture saved as a file, from the Render button.
struct StillJob {
    rendering::Still still; // its scene at the scene file's own tolerance
    Maths maths{Maths::accurate};
    bool careful{};         // fast maths only: edges and stars redone in FP64
    std::string name;       // of the scene, for the note beside the picture
    std::filesystem::path png;
};
struct StillStatus {
    bool running{}, colouring{};
    std::size_t done{}, total{}; // rays; a few more are added once edges are known
    std::size_t redone{}, risky{}; // careful maths: FP64 rays done, and found so far
    double seconds{};            // so far, or in all
    std::string message;         // what happened to the last picture
    bool failed{};
};
struct RenderStatus {
    std::uint64_t generation{};
    int level{};                       // current block size (16..1), 0 when done
    std::size_t rays_done{}, rays_total{};
    double gpu_milliseconds{}, seconds{};
    double preparation_milliseconds{}; // building GPU kernels, included in seconds
    std::array<std::size_t, 7> fallback{}; // GpuTracer::reasons
    std::size_t near_tangent{};        // CPU re-traces that recorded a tangency
    std::size_t unresolved{};          // rays without an answer, drawn black
    bool finished{}, running{};
    std::size_t edge_rays{};           // extra rays that smooth edges (not in plain)
    double colour_seconds{};           // last conversion of light data to colours
    // Where the time outside the GPU goes, all included in seconds:
    double light_seconds{};            // aiming rays, redshift and brightness of each
    double fallback_seconds{};         // CPU re-traces
    double all_colour_seconds{};       // every conversion to colours so far
    rendering::Look look{rendering::Look::plain}; // of the latest image
    std::string error;
};

class ProgressiveRender final {
  public:
    ProgressiveRender(std::string fp64_spirv, std::string fp32_spirv);
    ~ProgressiveRender();
    ProgressiveRender(const ProgressiveRender &) = delete;
    ProgressiveRender &operator=(const ProgressiveRender &) = delete;
    // Replaces any current job, which still shows its first coarse picture.
    void start(RenderJob job);
    // Shows the current image in another look. No ray is traced again, except
    // the edge rays when the image was made in the plain look, which has none.
    void set_look(rendering::Look look, const rendering::Effects &effects = {});
    // Makes and saves a picture. The view waits until it is done: changes to it
    // are kept and drawn afterwards. Ignored while a picture is being made.
    void start_still(StillJob job);
    void cancel_still();
    [[nodiscard]] StillStatus still_status() const;
    // Copies the latest image if it changed since the last call.
    bool fetch(std::vector<std::uint32_t> &pixels, int &width, int &height);
    [[nodiscard]] RenderStatus status() const;

  private:
    void run(std::stop_token stop);
    void make_still(const StillJob &job, rendering::GpuTracer &tracer,
                    rendering::GpuTracer *careful);
    void render(const RenderJob &job, std::uint64_t generation, rendering::GpuTracer &tracer);
    // Develops the light map and publishes it; false when the job is outdated.
    // `step` is the distance between finished samples: above 1, only those are
    // coloured and the image is stretched to full size.
    bool publish(std::uint64_t generation, bool stars, int step = 1);
    // Traces rays given by pixel of `s`; empty when cancelled. `gas_out` gets
    // one sample per ray when the job has gas.
    std::vector<rendering::LightSample> trace_pixels(const optics::Scene &s, const RenderJob &job,
                                                     const std::vector<std::array<int, 2>> &pixels,
                                                     std::vector<rendering::GasSample> &gas_out,
                                                     rendering::GpuTracer &tracer,
                                                     std::uint64_t generation);
    // Edge rays (if the look wants them) and the final image of a finished job.
    void finish(const RenderJob &job, std::uint64_t generation, rendering::GpuTracer &tracer);
    void clear_picture(const optics::Scene &s); // caller holds mutex_

    std::string fp64_spirv_, fp32_spirv_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<RenderJob> pending_;
    std::atomic<bool> cancel_{false};
    rendering::Look look_{rendering::Look::plain}; // guarded by mutex_
    rendering::Effects effects_;                   // guarded by mutex_
    bool recolour_{};              // guarded by mutex_
    rendering::LightMap map_;      // worker thread only
    std::uint64_t generation_{};
    bool shown_{true}; // the current job has put up a picture, or there is none
    std::vector<std::uint32_t> pixels_;
    int width_{}, height_{};
    std::uint64_t version_{}, fetched_{};
    RenderStatus status_;
    std::optional<StillJob> still_; // waiting for the worker
    rendering::StillProgress still_progress_;
    std::chrono::steady_clock::time_point still_begin_;
    StillStatus still_status_;
    std::jthread worker_; // last: started after the members it uses
};
} // namespace gravastar::studio

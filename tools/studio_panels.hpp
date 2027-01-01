// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Studio panels beyond the render view: scene presets, emission, scientific
// status and single-pixel inspection (a CPU re-trace with its trajectory).
#include "gravastar/optics/scene.hpp"
#include "studio_render.hpp"
#include "gravastar/rendering/looks.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gravastar::studio {
enum class Side { left, right };
// Default position and size of a panel. The user may move it; resizing the
// window puts it back, or panels on the right would be left outside.
void place(Side side, float top, float width, float height, bool fold = true);

struct SceneEntry {
    std::string name;
    std::filesystem::path path;
};
// Scenes under benchmarks/ the GPU tracer supports (angular patches, toy or
// Kerr), sorted by name.
std::vector<SceneEntry> list_scenes(const std::filesystem::path &benchmarks);
optics::Scene load_scene(const std::filesystem::path &path);

// Model, numerics and honesty labels for the current scene.
void science_panel(const optics::Scene &, const std::string &name, rendering::Look);
// Always on screen: the look, the maths and what is real, theory or decoration.
// `brief` keeps it to two lines, for a picture without panels.
void label_strip(const optics::Scene &, rendering::Look, const rendering::Effects &,
                 bool thick_gas, bool fast_maths, bool brief);
// Looks that can show gas with real depth.
bool shows_gas(rendering::Look);
// Disk on/off, disk motion and the background channel. Returns true when the
// scene changed; `message` explains a refused change.
bool emission_panel(optics::Scene &scene, std::optional<optics::StarCatalogue> &saved_background,
                    std::string &message);

struct Inspection {
    int x{-1}, y{-1};
    optics::State initial{};
    optics::Trace trace;
    optics::RaySample sample;
    std::string error;
};
// CPU re-trace of one render pixel with its trajectory, as the CPU tracer
// would publish it.
Inspection inspect(const optics::Scene &render_scene, int x, int y);
void inspection_panel(const Inspection &);
void recording_panel();

// Sliders for the camera and film effects. True when one changed.
bool effects_panel(rendering::Look, rendering::Effects &);

// "Save a picture": size and rays of the next one, and the worker's progress.
struct PictureChoice {
    int size{}, rays{1};            // into the panel's lists
    Maths maths{Maths::fast};
    bool careful{};                 // with fast maths: edges and stars redone in FP64
    std::array<double, 2> seconds_per_ray{}; // measured, by Maths; 0: not yet
};
enum class PictureAction { none, render, cancel };
PictureAction picture_panel(PictureChoice &, const StillStatus &, bool thick_gas);
std::array<int, 2> picture_size(const PictureChoice &);
int picture_rays(const PictureChoice &); // per side of a pixel
// gravastar-gold-20270101-071500.png in rendering::picture_folder().
std::filesystem::path picture_path(rendering::Look);
} // namespace gravastar::studio

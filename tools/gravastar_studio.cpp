// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/platform/Window.hpp"
#include "gravastar/rendering/vulkan/WindowRenderer.hpp"

#include "studio_panels.hpp"
#include "studio_render.hpp"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <implot.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <numbers>
#include <optional>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
int integer(std::string_view text) {
    int value{};
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < 0)
        throw std::invalid_argument("Expected a nonnegative integer");
    return value;
}
// ImGui and ImPlot contexts plus the GLFW backend. Declared after the window
// and before the renderer, so the renderer's ImGui Vulkan shutdown runs while
// the context exists and the GLFW shutdown runs while the window exists.
struct Interface final {
    explicit Interface(void *native_window) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().IniFilename = nullptr; // no imgui.ini in the working directory
        if (!ImGui_ImplGlfw_InitForVulkan(static_cast<GLFWwindow *>(native_window), true))
            throw std::runtime_error("ImGui GLFW backend initialization failed");
    }
    ~Interface() {
        ImGui_ImplGlfw_Shutdown();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
    Interface(const Interface &) = delete;
    Interface &operator=(const Interface &) = delete;
};
std::vector<std::uint32_t> read_shader(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Missing presentation shader: " + path.string());
    auto length = file.tellg();
    if (length < 20 || length > 16 * 1024 * 1024 || length % 4)
        throw std::runtime_error("Invalid shader file size");
    std::vector<std::uint32_t> result(static_cast<std::size_t>(length) / 4);
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(result.data()), length))
        throw std::runtime_error("Shader read failed");
    return result;
}
} // namespace
int main(int argc, char **argv) {
    try {
        gravastar::rendering::vulkan::ComputeOptions options;
        bool smoke{}, render_smoke{}, until_finished{};
        int start_rows = 192;
        int width = 1440, height = 960, frames = 0; // room for every panel
        std::filesystem::path capture, shader_path, screenshot;
        std::filesystem::path scene_path = "benchmarks/optics_keplerian_stars_v1.json";
        std::optional<std::array<double, 3>> start_camera;
        std::optional<std::array<int, 2>> start_inspect;
        std::optional<gravastar::studio::Maths> start_maths;
        std::optional<gravastar::rendering::Look> start_look;
        gravastar::rendering::Effects effects; // the default is each look as designed
        bool low_view{}, thick_gas{}, show_panels = true;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--help") {
                std::cout << "GravastarLab Desktop Studio\n"
                             "--device N | --validation auto|on|off | --width N | --height N\n"
                             "--frames N (0=until closed) | --capture image.ppm | --shader PATH\n"
                             "--scene benchmarks/X.json: angular-patch scene to render (FP64 GPU)\n"
                             "--camera r,theta,phi: start camera (clamped to the orbit limits)\n"
                             "--maths fast|accurate: FP32 preview (default) or FP64 reference\n"
                             "--look gold|glass|blue|radio|plain: colours and starting view (default gold)\n"
                             "--effects off|natural|cinematic: camera and film effects (default natural)\n"
                             "--view look|low: the look's own view, or a low, tilted camera\n"
                             "--gas thin|thick: a flat disk, or gas with real depth (gold and blue)\n"
                             "--rows 96|192|288|384|720|1080: start resolution\n"
                             "--panels on|off: start with or without the panels; Tab switches them\n"
                             "--until-finished: close when the image is complete (with --screenshot,\n"
                             "  saves it first); prints the timings\n"
                             "--inspect x,y: re-trace that render pixel on the CPU at start\n"
                             "--screenshot image.ppm: last presented frame, panels included\n"
                             "--smoke: calibration pattern only; 24 frames, resize/minimize/restore "
                             "and exact compute-image captures\n"
                             "--render-smoke: real render; quality change, long-job cancel, resize, "
                             "minimize/restore, camera change, look change, finished image screenshot\n"
                             "Escape closes the window. Minimized windows suspend GPU dispatch.\n";
                return 0;
            }
            if (arg == "--smoke") {
                smoke = true;
                continue;
            }
            if (arg == "--render-smoke") {
                render_smoke = true;
                continue;
            }
            if (arg == "--until-finished") {
                until_finished = true;
                continue;
            }
            if (++i == argc)
                throw std::invalid_argument("Missing value for " + std::string(arg));
            const std::string_view value(argv[i]);
            if (arg == "--device")
                options.device_index = integer(value);
            else if (arg == "--width")
                width = integer(value);
            else if (arg == "--height")
                height = integer(value);
            else if (arg == "--rows")
                start_rows = integer(value);
            else if (arg == "--frames")
                frames = integer(value);
            else if (arg == "--capture")
                capture = value;
            else if (arg == "--screenshot")
                screenshot = value;
            else if (arg == "--shader")
                shader_path = value;
            else if (arg == "--scene")
                scene_path = value;
            else if (arg == "--maths") {
                if (value == "fast")
                    start_maths = gravastar::studio::Maths::fast;
                else if (value == "accurate")
                    start_maths = gravastar::studio::Maths::accurate;
                else
                    throw std::invalid_argument("--maths must be fast or accurate");
            } else if (arg == "--look") {
                start_look = gravastar::rendering::parse_look(value);
            } else if (arg == "--effects") {
                const auto &all = gravastar::rendering::all_effect_presets;
                const auto preset = std::find_if(all.begin(), all.end(), [&](auto p) {
                    return gravastar::rendering::preset_key(p) == value;
                });
                if (preset == all.end())
                    throw std::invalid_argument("--effects must be off, natural or cinematic");
                effects = gravastar::rendering::effect_preset(*preset);
            } else if (arg == "--gas") {
                if (value != "thin" && value != "thick")
                    throw std::invalid_argument("--gas must be thin or thick");
                thick_gas = value == "thick";
            } else if (arg == "--view") {
                if (value != "look" && value != "low")
                    throw std::invalid_argument("--view must be look or low");
                low_view = value == "low";
            } else if (arg == "--panels") {
                if (value != "on" && value != "off")
                    throw std::invalid_argument("--panels must be on or off");
                show_panels = value == "on";
            } else if (arg == "--inspect") {
                std::array<int, 2> xy{};
                if (std::sscanf(std::string(value).c_str(), "%d,%d", &xy[0], &xy[1]) != 2)
                    throw std::invalid_argument("--inspect expects x,y");
                start_inspect = xy;
            } else if (arg == "--camera") {
                std::array<double, 3> c{};
                if (std::sscanf(std::string(value).c_str(), "%lf,%lf,%lf", &c[0], &c[1], &c[2]) != 3)
                    throw std::invalid_argument("--camera expects r,theta,phi");
                start_camera = c;
            }
            else if (arg == "--validation") {
                if (value == "auto")
                    options.validation = gravastar::rendering::vulkan::ValidationMode::automatic;
                else if (value == "on")
                    options.validation = gravastar::rendering::vulkan::ValidationMode::required;
                else if (value == "off")
                    options.validation = gravastar::rendering::vulkan::ValidationMode::disabled;
                else
                    throw std::invalid_argument("--validation must be auto, on or off");
            } else
                throw std::invalid_argument("Unknown option: " + std::string(arg));
        }
        if (smoke) {
            frames = 24;
            if (capture.empty())
                capture = "out/window-smoke/final.ppm";
        }
        // The calibration pattern keeps the exact-pixel smoke checks; normal
        // runs show the progressive render through the view shader.
        const bool render_scene = !smoke && shader_path.empty();
        if (shader_path.empty())
            shader_path = smoke ? GRAVASTAR_PRESENTATION_SHADER : GRAVASTAR_VIEW_SHADER;
        const auto shader = read_shader(shader_path);
        std::optional<gravastar::optics::Scene> scene;
        if (render_scene) {
            if (scene_path.is_relative())
                scene_path = std::filesystem::path(GRAVASTAR_SOURCE_ROOT) / scene_path;
            scene = gravastar::studio::load_scene(scene_path);
            if (!scene->angular)
                throw std::runtime_error("The studio renders angular-patch scenes only");
        }
        // The render smoke test keeps the plain look unless --look says otherwise.
        auto look = start_look.value_or(render_smoke ? gravastar::rendering::Look::plain
                                                     : gravastar::rendering::Look::gold);
        bool keep_view = false; // changing the look only recolours the image
        std::optional<gravastar::optics::Scene> file_scene = scene; // as loaded
        // The view a look starts with. Plain keeps the scene file's own.
        auto starting_view = [&](const gravastar::optics::Scene &file,
                                 gravastar::rendering::Look next) {
            const auto s = gravastar::rendering::look_view(file, next);
            return low_view && next != gravastar::rendering::Look::plain
                       ? gravastar::rendering::low_shot(s)
                       : s;
        };
        if (scene)
            scene = starting_view(*file_scene, look);
        gravastar::platform::Window window(
            width, height, "GravastarLab | Vulkan presentation diagnostic | Esc to close");
        Interface interface(window.native_handle());
        gravastar::rendering::vulkan::WindowRenderer renderer(window.surface_source(), options, shader);
        {
            const auto size = window.framebuffer_size();
            renderer.enable_overlay(size[0], size[1]);
        }
        std::array<float, 240> frame_ms{};
        std::size_t frame_slot = 0;
        // Render heights at the scene's aspect ratio.
        constexpr std::array<int, 6> heights{96, 192, 288, 384, 720, 1080};
        const auto rows = std::find(heights.begin(), heights.end(), start_rows);
        if (rows == heights.end())
            throw std::invalid_argument("--rows must be 96, 192, 288, 384, 720 or 1080");
        int quality = static_cast<int>(rows - heights.begin());
        // Live view starts in Fast; the render smoke test keeps the reference
        // path unless --maths says otherwise.
        auto maths = start_maths.value_or(render_smoke ? gravastar::studio::Maths::accurate
                                                       : gravastar::studio::Maths::fast);
        std::optional<gravastar::studio::ProgressiveRender> render;
        int finished_frames = 0;
        // Orbit camera in the scene's BL coordinates around the axis. Elevation
        // stops 0.05 rad short of either pole (the launch frame's polar margin),
        // so the view never flips; distance stays inside the escape sphere.
        struct Camera {
            double r{}, theta{}, phi{};
        };
        Camera camera, home;
        std::vector<std::pair<std::string, Camera>> bookmarks;
        gravastar::studio::Inspection inspection;
        double r_min = 2.5, r_max = 9.0;
        if (scene) {
            home = {scene->position[1], scene->position[2], scene->position[3]};
            camera = home;
            r_max = 0.9 * scene->settings.outer_radius;
            if (start_camera)
                camera = {(*start_camera)[0], (*start_camera)[1], (*start_camera)[2]};
        }
        auto clamp_camera = [&] {
            camera.theta = std::clamp(camera.theta, 0.05, std::numbers::pi - 0.05);
            camera.r = std::clamp(camera.r, r_min, r_max);
            camera.phi = std::remainder(camera.phi, 2 * std::numbers::pi);
        };
        // The scene as rendered now: chosen resolution and camera.
        auto current_scene = [&] {
            auto s = *scene;
            s.height = heights[quality];
            s.width = std::max(1, (heights[quality] * scene->width) / scene->height);
            s.position[1] = camera.r;
            s.position[2] = camera.theta;
            s.position[3] = camera.phi;
            return s;
        };
        // Thick gas where the look and the scene have a disk to replace.
        auto current_gas = [&]() -> std::optional<gravastar::rendering::GasDisk> {
            if (!thick_gas || !gravastar::studio::shows_gas(look) || !scene->settings.disk)
                return {};
            return gravastar::rendering::GasDisk{.inner = scene->settings.disk_inner,
                                                 .outer = scene->settings.disk_outer};
        };
        auto restart = [&] {
            render->start({current_scene(), maths, scene_path.filename().string(), look, effects,
                           current_gas()});
        };
        // A look brings its own camera and disk, which needs a new trace. With
        // keep_view only the colours change and nothing is traced again.
        std::string emission_message;
        auto change_look = [&](gravastar::rendering::Look next) {
            try {
                if (keep_view) {
                    const bool had_gas = current_gas().has_value();
                    look = next;
                    if (had_gas != current_gas().has_value()) {
                        restart(); // other rays: with the thin disk or without
                        return;
                    }
                    render->set_look(look, effects);
                    return;
                }
                scene = starting_view(*file_scene, next);
                look = next;
                home = {scene->position[1], scene->position[2], scene->position[3]};
                camera = home;
                r_max = 0.9 * scene->settings.outer_radius;
                inspection = {};
                emission_message.clear();
                restart();
            } catch (const std::exception &e) {
                emission_message = e.what();
            }
        };
        std::vector<gravastar::studio::SceneEntry> scenes;
        int scene_index = -1;
        std::optional<gravastar::optics::StarCatalogue> saved_background;
        if (scene && start_inspect) {
            clamp_camera();
            inspection = gravastar::studio::inspect(current_scene(), (*start_inspect)[0],
                                                    (*start_inspect)[1]);
            std::cout << "inspect pixel=" << inspection.x << ',' << inspection.y << " outcome="
                      << gravastar::optics::outcome_name(inspection.trace.outcome)
                      << " crossings=" << inspection.trace.crossings.size()
                      << " trajectory_points=" << inspection.trace.trajectory.size()
                      << " chart_switches=" << inspection.trace.chart_switches
                      << " error=" << (inspection.error.empty() ? "none" : inspection.error) << '\n';
            for (const auto &c : inspection.trace.crossings)
                std::cout << "  event " << c.surface << " s=" << c.point.affine << '\n';
        }
        if (scene) {
            scenes = gravastar::studio::list_scenes(std::filesystem::path(GRAVASTAR_SOURCE_ROOT) /
                                                    "benchmarks");
            for (std::size_t i = 0; i < scenes.size(); ++i)
                if (std::filesystem::equivalent(scenes[i].path, scene_path))
                    scene_index = static_cast<int>(i);
        }
        if (scene) {
            render.emplace(GRAVASTAR_TRACE64_SPV, GRAVASTAR_TRACE32_SPV);
            clamp_camera();
            restart();
        }
        gravastar::studio::PictureChoice picture;
        std::uint64_t timed_generation = 0;
        std::vector<std::uint32_t> view;
        int view_width = 0, view_height = 0;
        std::cout << "device=" << renderer.device().name
                  << " queue=" << renderer.device().compute_family << " validation="
                  << (renderer.validation_enabled() ? "enabled" : "disabled/unavailable")
                  << " presentation_fences=KHR_swapchain_maintenance1\n"
                  << std::flush;
        const auto start = std::chrono::steady_clock::now();
        auto minimized_at = start;
        bool resized{}, minimize_requested{}, minimize_observed{}, restored{}, second_resize{},
            initial_capture{}, resized_capture{};
        std::uint64_t title_frame = UINT64_MAX, frames_before_minimize{};
        // --render-smoke: scripted lifecycle of the real render path.
        enum class Step { first_image, long_job, cancelled, resized, minimized, restored,
                          finishing, recoloured, screenshot_taken, done };
        Step step = Step::first_image;
        auto step_time = start;
        double cancel_seconds = -1, traced_milliseconds = 0;
        std::uint64_t recreations_before = 0, presented_at_minimize = 0;
        bool minimize_seen = false, frames_while_minimized = false;
        const std::filesystem::path render_shot = "out/window-render-smoke/final.ppm";
        while (!window.should_close()) {
            window.poll();
            auto statistics = renderer.statistics();
            const auto now = std::chrono::steady_clock::now();
            if (render_smoke && render) {
                const auto st = render->status();
                const auto since = now - step_time;
                if (now - start > std::chrono::seconds(240))
                    throw std::runtime_error("Render smoke exceeded its 240-second deadline at step " +
                                             std::to_string(int(step)));
                if (!st.error.empty())
                    throw std::runtime_error("Render smoke: worker error: " + st.error);
                auto next = [&](Step s) {
                    step = s;
                    step_time = now;
                };
                switch (step) {
                case Step::first_image:
                    if (view_width > 0 && st.rays_done > 0) {
                        quality = 3; // 384 rows: a long FP64 job
                        restart();
                        next(Step::long_job);
                    }
                    break;
                case Step::long_job:
                    if (st.generation >= 2 && st.rays_done >= 4096) {
                        quality = 0; // cancel mid-job
                        restart();
                        next(Step::cancelled);
                    }
                    break;
                case Step::cancelled:
                    if (st.generation >= 3) {
                        cancel_seconds = std::chrono::duration<double>(since).count();
                        recreations_before = statistics.recreations;
                        window.resize(817, 479);
                        next(Step::resized);
                    }
                    break;
                case Step::resized:
                    if (statistics.recreations > recreations_before) {
                        presented_at_minimize = statistics.presented;
                        window.minimize();
                        next(Step::minimized);
                    }
                    break;
                case Step::minimized:
                    if (window.minimized())
                        minimize_seen = true;
                    if (since > std::chrono::milliseconds(300)) {
                        frames_while_minimized =
                            minimize_seen && statistics.presented != presented_at_minimize;
                        window.restore();
                        next(Step::restored);
                    }
                    break;
                case Step::restored:
                    if (!window.minimized()) {
                        camera.phi += 0.3;
                        clamp_camera();
                        restart();
                        next(Step::finishing);
                    }
                    break;
                case Step::finishing:
                    if (st.generation >= 4 && st.finished) {
                        // Another look of the finished image: same rays, new colours.
                        traced_milliseconds = st.gpu_milliseconds;
                        if (look != gravastar::rendering::Look::plain) {
                            look = look == gravastar::rendering::Look::blue
                                       ? gravastar::rendering::Look::gold
                                       : gravastar::rendering::Look::blue;
                            render->set_look(look, effects);
                        }
                        next(Step::recoloured);
                    }
                    break;
                case Step::recoloured:
                    if (st.look == look) {
                        if (st.generation != 4 || st.gpu_milliseconds != traced_milliseconds)
                            throw std::runtime_error("Changing the look traced rays again");
                        renderer.screenshot(render_shot);
                        next(Step::screenshot_taken);
                    }
                    break;
                case Step::screenshot_taken:
                    if (statistics.presented > 0 && since > std::chrono::milliseconds(100))
                        next(Step::done);
                    break;
                case Step::done:
                    break;
                }
                if (step == Step::done)
                    break;
            }
            if (smoke && now - start > std::chrono::seconds(45))
                throw std::runtime_error(
                    "Window smoke test exceeded 45-second work deadline: presented=" +
                    std::to_string(statistics.presented) +
                    " acquire_retries=" + std::to_string(statistics.acquire_retries) +
                    " suspended=" + std::to_string(statistics.suspended) +
                    " recreations=" + std::to_string(statistics.recreations) +
                    " minimized=" + std::to_string(window.minimized()) +
                    " framebuffer=" + std::to_string(window.framebuffer_size()[0]) + "x" +
                    std::to_string(window.framebuffer_size()[1]) +
                    " validation_errors=" + std::to_string(statistics.validation_errors));
            if (smoke && statistics.presented >= 3 && !resized) {
                window.resize(817, 479);
                resized = true;
                window.poll();
            }
            if (smoke && resized && statistics.recreations >= 2 && !resized_capture) {
                // Capture only after drawing at least one frame into the replacement image.
                renderer.capture(capture.parent_path() / "resized.ppm");
                resized_capture = true;
            }
            if (smoke && statistics.presented >= 8 && !minimize_requested) {
                frames_before_minimize = statistics.presented;
                window.minimize();
                minimize_requested = true;
                minimized_at = now;
                window.poll();
            }
            if (smoke && minimize_requested && !restored) {
                if (window.minimized())
                    minimize_observed = true;
                if (now - minimized_at > std::chrono::milliseconds(50)) {
                    if (minimize_observed && renderer.statistics().presented != frames_before_minimize)
                        throw std::runtime_error("Frames were submitted while minimized");
                    window.restore();
                    window.resize(1023, 617);
                    restored = true;
                    second_resize = true;
                    window.poll();
                }
            }
            const auto extent = window.framebuffer_size();
            if (renderer.overlay_ready()) {
                renderer.begin_overlay_frame();
                ImGui_ImplGlfw_NewFrame();
                ImGui::NewFrame();
                frame_ms[frame_slot++ % frame_ms.size()] = 1000.0F / ImGui::GetIO().Framerate;
                if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !ImGui::GetIO().WantTextInput)
                    show_panels = !show_panels;
                if (show_panels) {
                    gravastar::studio::place(gravastar::studio::Side::left, 12, 360, 224);
                    ImGui::Begin("GravastarLab studio");
                    ImGui::TextUnformatted(render ? "Rendering the scene below."
                                                  : "Calibration pattern: not a black-hole image.");
                    ImGui::Text("Device: %s", renderer.device().name.c_str());
                    const auto now_stats = renderer.statistics();
                    ImGui::Text("Extent %u x %u, frames %llu", now_stats.width, now_stats.height,
                                static_cast<unsigned long long>(now_stats.presented));
                    ImGui::Text("%.1f frames per second. Tab hides the panels.", ImGui::GetIO().Framerate);
                    if (ImPlot::BeginPlot("Frame time (ms)", ImVec2(320, 120))) {
                        ImPlot::PlotLine("ms", frame_ms.data(), static_cast<int>(frame_ms.size()));
                        ImPlot::EndPlot();
                    }
                    ImGui::End();
                }
                if (render) {
                    // Drag on the image to orbit, scroll to zoom (not over panels).
                    const auto &io = ImGui::GetIO();
                    bool moved = false;
                    if (!io.WantCaptureMouse && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) {
                        camera.phi -= 0.005 * io.MouseDelta.x;
                        camera.theta -= 0.005 * io.MouseDelta.y;
                        moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
                    }
                    if (!io.WantCaptureMouse && io.MouseWheel != 0) {
                        camera.r *= std::pow(0.9, io.MouseWheel);
                        moved = true;
                    }
                    if (moved) {
                        clamp_camera();
                        restart();
                    }
                    // Right-click: CPU re-trace of the pixel under the cursor, mapped
                    // through the view shader's fit (framebuffer pixels).
                    if (!io.WantCaptureMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
                        view_width > 0) {
                        const auto fb = renderer.statistics();
                        const double mx = io.MousePos.x * io.DisplayFramebufferScale.x,
                                     my = io.MousePos.y * io.DisplayFramebufferScale.y;
                        const double scale = std::min(double(fb.width) / view_width,
                                                      double(fb.height) / view_height);
                        const double ox = 0.5 * (fb.width - scale * view_width),
                                     oy = 0.5 * (fb.height - scale * view_height);
                        const int px = int(std::floor((mx + 0.5 - ox) / scale)),
                                  py = int(std::floor((my + 0.5 - oy) / scale));
                        if (px >= 0 && py >= 0 && px < view_width && py < view_height) {
                            // Just after a resolution change the picture still has the old size.
                            const auto s = current_scene();
                            inspection = gravastar::studio::inspect(s, px * s.width / view_width,
                                                                    py * s.height / view_height);
                        }
                    }
                    const auto st = render->status();
                    gravastar::studio::label_strip(
                        *scene, look, effects, current_gas().has_value(),
                        maths == gravastar::studio::Maths::fast, !show_panels);
                    if (show_panels) {
                        gravastar::studio::place(gravastar::studio::Side::left, 244, 360, 456);
                        ImGui::Begin("Render");
                        if (!scenes.empty()) {
                            const char *preview =
                                scene_index >= 0 ? scenes[std::size_t(scene_index)].name.c_str() : "?";
                            if (ImGui::BeginCombo("Scene", preview)) {
                                for (std::size_t i = 0; i < scenes.size(); ++i)
                                    if (ImGui::Selectable(scenes[i].name.c_str(),
                                                          int(i) == scene_index)) {
                                        try {
                                            auto next = gravastar::studio::load_scene(scenes[i].path);
                                            scene = starting_view(next, look);
                                            file_scene = next;
                                            scene_path = scenes[i].path;
                                            scene_index = static_cast<int>(i);
                                            home = {scene->position[1], scene->position[2],
                                                    scene->position[3]};
                                            camera = home;
                                            r_max = 0.9 * scene->settings.outer_radius;
                                            saved_background.reset();
                                            inspection = {};
                                            restart();
                                        } catch (const std::exception &e) {
                                            emission_message = e.what();
                                        }
                                    }
                                ImGui::EndCombo();
                            }
                        }
                        int maths_index = maths == gravastar::studio::Maths::fast ? 0 : 1;
                        const char *maths_labels[] = {"Fast (FP32)", "Accurate (FP64)"};
                        if (ImGui::Combo("Maths", &maths_index, maths_labels, 2)) {
                            maths = maths_index == 0 ? gravastar::studio::Maths::fast
                                                     : gravastar::studio::Maths::accurate;
                            restart();
                        }
                        ImGui::TextUnformatted(
                            maths == gravastar::studio::Maths::fast
                                ? "Showing: FAST preview, small rounding errors."
                                : "Showing: ACCURATE, full reference maths.");
                        if (ImGui::BeginCombo("Look",
                                              std::string(gravastar::rendering::look_name(look)).c_str())) {
                            for (const auto next : gravastar::rendering::all_looks)
                                if (ImGui::Selectable(
                                        std::string(gravastar::rendering::look_name(next)).c_str(),
                                        next == look) &&
                                    next != look)
                                    change_look(next);
                            ImGui::EndCombo();
                        }
                        ImGui::Checkbox("Keep my camera and disk when I change look", &keep_view);
                        ImGui::BeginDisabled(look == gravastar::rendering::Look::plain);
                        if (ImGui::Checkbox("Low, tilted camera close to the disk", &low_view)) {
                            const bool keep = std::exchange(keep_view, false);
                            change_look(look);
                            keep_view = keep;
                        }
                        ImGui::EndDisabled();
                        ImGui::BeginDisabled(!gravastar::studio::shows_gas(look));
                        if (ImGui::Checkbox("Thick gas: glows and blocks light (slower)", &thick_gas))
                            restart();
                        ImGui::EndDisabled();
                        const char *labels[] = {"96 rows",  "192 rows", "288 rows",
                                                "384 rows", "720 rows", "1080 rows"};
                        if (ImGui::Combo("Resolution", &quality, labels, 6))
                            restart();
                        if (ImGui::Button("Restart"))
                            restart();
                        ImGui::SeparatorText("Camera (ZAMO observer)");
                        ImGui::Text("r = %.3f   theta = %.4f   phi = %.4f", camera.r, camera.theta,
                                    camera.phi);
                        float values[3] = {float(camera.r), float(camera.theta), float(camera.phi)};
                        bool typed = ImGui::DragFloat("r", &values[0], 0.02F, float(r_min), float(r_max));
                        typed |= ImGui::DragFloat("theta", &values[1], 0.002F, 0.05F,
                                                  float(std::numbers::pi - 0.05));
                        typed |= ImGui::DragFloat("phi", &values[2], 0.005F, -float(std::numbers::pi),
                                                  float(std::numbers::pi));
                        if (typed) {
                            camera = {values[0], values[1], values[2]};
                            clamp_camera();
                            restart();
                        }
                        if (ImGui::Button("Reset camera")) {
                            camera = home;
                            restart();
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Bookmark") && bookmarks.size() < 16)
                            bookmarks.emplace_back("view " + std::to_string(bookmarks.size() + 1),
                                                   camera);
                        for (std::size_t b = 0; b < bookmarks.size(); ++b) {
                            ImGui::PushID(static_cast<int>(b));
                            if (ImGui::SmallButton("Go")) {
                                camera = bookmarks[b].second;
                                restart();
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Delete")) {
                                bookmarks.erase(bookmarks.begin() + static_cast<std::ptrdiff_t>(b));
                                ImGui::PopID();
                                break;
                            }
                            ImGui::SameLine();
                            ImGui::Text("%s: r %.2f, theta %.3f, phi %.3f", bookmarks[b].first.c_str(),
                                        bookmarks[b].second.r, bookmarks[b].second.theta,
                                        bookmarks[b].second.phi);
                            ImGui::PopID();
                        }
                        const float progress =
                            st.rays_total ? float(st.rays_done) / float(st.rays_total) : 0.F;
                        ImGui::ProgressBar(progress);
                        if (st.rays_done == 0 && st.error.empty())
                            ImGui::TextUnformatted("Starting the GPU tracer (the first launch after a "
                                                   "build compiles its shader; this can take a while).");
                        else if (st.finished)
                            ImGui::Text("Finished: %zu rays in %.1f s", st.rays_done, st.seconds);
                        else
                            ImGui::Text("Refining: %d-pixel blocks, %zu rays, %.1f s", st.level,
                                        st.rays_done, st.seconds);
                        ImGui::TextWrapped("GPU %.2f s. CPU: light %.2f s, colours %.2f s, re-traces %.2f s",
                                           st.gpu_milliseconds / 1000, st.light_seconds,
                                           st.all_colour_seconds, st.fallback_seconds);
                        // Only a kernel's first use costs real time; later images reuse it.
                        if (st.preparation_milliseconds > 10)
                            ImGui::Text("One-time setup: %.2f s (included above)",
                                        st.preparation_milliseconds / 1000);
                        std::size_t fallback = 0;
                        for (std::size_t r = 1; r < 7; ++r)
                            fallback += st.fallback[r];
                        ImGui::Text("Re-traced on CPU: %zu (core %zu, near tangency %zu)", fallback,
                                    st.fallback[1], st.fallback[2]);
                        ImGui::Text("Near-tangent flags on CPU re-traces: %zu", st.near_tangent);
                        if (st.unresolved > 0)
                            ImGui::TextColored(ImVec4(1, .5F, .3F, 1),
                                               "Rays without an answer: %zu (drawn black)", st.unresolved);
                        if (!st.error.empty())
                            ImGui::TextColored(ImVec4(1, .4F, .4F, 1), "Error: %s", st.error.c_str());
                        ImGui::End();
                        gravastar::studio::science_panel(gravastar::studio::with_maths(*scene, maths),
                                                         scene_path.filename().string(), look);
                        if (gravastar::studio::emission_panel(*scene, saved_background,
                                                              emission_message))
                            restart();
                        if (gravastar::studio::effects_panel(look, effects))
                            render->set_look(look, effects);
                        // Times of finished views predict how long a picture takes.
                        if (st.finished && st.generation != timed_generation) {
                            timed_generation = st.generation;
                            picture.seconds_per_ray[std::size_t(maths)] =
                                (st.seconds - st.preparation_milliseconds / 1000) /
                                double(st.rays_done + st.edge_rays);
                        }
                        switch (gravastar::studio::picture_panel(picture, render->still_status(),
                                                                 current_gas().has_value())) {
                        case gravastar::studio::PictureAction::render: {
                            const auto size = gravastar::studio::picture_size(picture);
                            render->start_still({{current_scene(), look, effects, size[0], size[1],
                                                  gravastar::studio::picture_rays(picture),
                                                  current_gas()},
                                                 picture.maths, picture.careful,
                                                 scene_path.filename().string(),
                                                 gravastar::studio::picture_path(look)});
                            break;
                        }
                        case gravastar::studio::PictureAction::cancel: render->cancel_still(); break;
                        case gravastar::studio::PictureAction::none: break;
                        }
                        gravastar::studio::inspection_panel(inspection);
                        gravastar::studio::recording_panel();
                    }
                }
                ImGui::Render();
            }
            if (render && render->fetch(view, view_width, view_height))
                renderer.set_source(static_cast<std::uint32_t>(view_width),
                                    static_cast<std::uint32_t>(view_height), view);
            const auto status = renderer.draw(
                extent[0], extent[1],
                render && render->status().look != gravastar::rendering::Look::plain ? 1U : 0U);
            if (status != gravastar::rendering::vulkan::FrameStatus::presented) {
                window.wait(0.01);
                continue;
            }
            statistics = renderer.statistics();
            if (smoke)
                std::cout << "smoke_frame=" << statistics.presented << " elapsed_ms="
                          << std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - start)
                                 .count()
                          << '\n'
                          << std::flush;
            if (smoke && !initial_capture) {
                renderer.capture(capture.parent_path() / "initial.ppm");
                initial_capture = true;
            }
            if (statistics.presented / 30 != title_frame) {
                title_frame = statistics.presented / 30;
                window.title("GravastarLab | Desktop Studio | " + renderer.device().name +
                             " | " + std::to_string(statistics.width) + " x " +
                             std::to_string(statistics.height) + " | Esc to close");
            }
            if (until_finished && render) {
                const auto st = render->status();
                if (!st.error.empty())
                    throw std::runtime_error("render: " + st.error);
                // One frame shows the finished image, the next one saves it.
                if (st.finished && ++finished_frames == 2 && !screenshot.empty())
                    renderer.screenshot(screenshot);
                if (finished_frames >= 4)
                    break;
            }
            if (frames > 0 && !screenshot.empty() &&
                statistics.presented + 1 == static_cast<std::uint64_t>(frames))
                renderer.screenshot(screenshot); // taken by the final frame
            if (frames > 0 && statistics.presented >= static_cast<std::uint64_t>(frames))
                break;
        }
        if (!capture.empty())
            renderer.capture(capture);
        if (render) {
            const auto st = render->status();
            std::cout << "render generation=" << st.generation << " rays=" << st.rays_done << '/'
                      << st.rays_total << " level=" << st.level << " finished=" << st.finished
                      << " gpu_s=" << st.gpu_milliseconds / 1000 << " maths="
                      << (maths == gravastar::studio::Maths::fast ? "fast" : "accurate")
                      << " look=" << gravastar::rendering::look_key(st.look)
                      << " edge_rays=" << st.edge_rays << " unresolved=" << st.unresolved
                      << " light_s=" << st.light_seconds
                      << " colour_s=" << st.all_colour_seconds
                      << " retrace_s=" << st.fallback_seconds
                      << " seconds=" << st.seconds << " shown=" << view_width << 'x'
                      << view_height << " error=" << (st.error.empty() ? "none" : st.error)
                      << '\n';
        }
        renderer.finish();
        const auto result = renderer.statistics();
        std::cout << "presented=" << result.presented << " recreations=" << result.recreations
                  << " suspended=" << result.suspended
                  << " acquire_retries=" << result.acquire_retries
                  << " overlay_frames=" << result.overlay_frames
                  << " final_extent=" << result.width << 'x' << result.height
                  << " validation_errors=" << result.validation_errors << '\n';
        if (result.validation_errors)
            return 1;

        if (render_smoke) {
            if (step != Step::done)
                throw std::runtime_error("Render smoke cancelled before it finished (step " +
                                         std::to_string(int(step)) + ")");
            const auto st = render->status();
            // The screenshot must be a real picture, not one colour.
            std::ifstream shot(render_shot, std::ios::binary);
            std::string magic;
            int sw = 0, sh = 0, maxval = 0;
            shot >> magic >> sw >> sh >> maxval;
            shot.get();
            std::vector<unsigned char> rgb(std::size_t(std::max(0, sw)) * std::max(0, sh) * 3);
            shot.read(reinterpret_cast<char *>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
            std::vector<std::uint32_t> colours;
            for (std::size_t i = 0; i + 2 < rgb.size(); i += 3)
                colours.push_back(std::uint32_t(rgb[i]) << 16 | std::uint32_t(rgb[i + 1]) << 8 |
                                  rgb[i + 2]);
            std::sort(colours.begin(), colours.end());
            const auto unique =
                std::distance(colours.begin(), std::unique(colours.begin(), colours.end()));
            std::cout << "render_smoke cancel_seconds=" << cancel_seconds
                      << " generations=" << st.generation << " final_rays=" << st.rays_done
                      << " screenshot=" << sw << 'x' << sh << " colours=" << unique
                      << " minimize_observed=" << minimize_seen
                      << " frames_while_minimized=" << frames_while_minimized << '\n';
            if (!minimize_seen)
                std::cout << "NOTE: the compositor did not minimize the window, so the "
                             "no-frames-while-minimized check was not exercised\n";
            if (!shot || magic != "P6" || unique < 50)
                throw std::runtime_error("Render smoke screenshot is missing or uniform");
            if (cancel_seconds < 0 || cancel_seconds > 3)
                throw std::runtime_error("Long-job cancel took longer than 3 s");
            if (frames_while_minimized)
                throw std::runtime_error("Frames were presented while minimized");
            if (!st.finished || st.generation != 4 || result.overlay_frames == 0)
                throw std::runtime_error("Render smoke lifecycle incomplete");
            std::cout << "PASS: real render, quality change, long-job cancel, resize, minimize, "
                         "camera change, look change and screenshot\n";
            return 0;
        }
        if (smoke &&
            (!resized || !resized_capture || !second_resize ||
             result.recreations < 2 || result.presented < 24 ||
             result.overlay_frames < 20))
            throw std::runtime_error(
                window.should_close()
                    ? "Window smoke cancelled: window closed before all 24 frames completed"
                    : "Window smoke lifecycle checks incomplete");
        std::cout << "PASS: Vulkan compute presentation"
                  << (smoke ? ", ImGui overlay, resize, and exact pixel readback" : "") << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "kerr_window: " << error.what() << '\n';
        return 1;
    }
}

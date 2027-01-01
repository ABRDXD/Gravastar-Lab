// SPDX-License-Identifier: GPL-3.0-or-later
// A camera drag restarts the studio's render on every window frame. The view
// must keep showing a picture, and keep getting new ones, while that goes on.
// Then the Render button's pictures, and effects on a finished view.
#include "../tools/studio_render.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace gs = gravastar::studio;
using Clock = std::chrono::steady_clock;
namespace {
void require(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
} // namespace

int main() {
    try {
        std::ifstream in(GRAVASTAR_SOURCE_ROOT "/benchmarks/optics_keplerian_stars_v1.json");
        auto scene = gravastar::optics::parse_scene(gravastar::tools::Json::parse(in));
        scene.width = 256;
        scene.height = 192;
        gs::ProgressiveRender render(GRAVASTAR_TRACE64_SPV, GRAVASTAR_TRACE32_SPV);
        std::vector<std::uint32_t> view;
        int width = 0, height = 0;
        using gravastar::rendering::Look;
        for (const auto &[maths, look] : {std::pair{gs::Maths::fast, Look::plain},
                                          {gs::Maths::fast, Look::gold},
                                          {gs::Maths::accurate, Look::gold}}) {
            int pictures = 0, restarts = 0;
            bool look_shown = false;
            const auto deadline = Clock::now() + std::chrono::seconds(60);
            // Restarts come faster than most machines finish even one picture.
            while (pictures < 5) {
                require(Clock::now() < deadline, "no new pictures during a drag");
                scene.position[3] += 0.005;
                render.start({scene, maths, "drag", look});
                ++restarts;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                const auto error = render.status().error;
                require(error.empty(), error.c_str());
                // Plain pictures are drawn as blocks and the others smoothly, so the
                // look must stay with the picture that is up, also while none is new.
                const bool right = render.status().look == look;
                require(right || !look_shown, "the look changed during a drag");
                look_shown = look_shown || right;
                if (render.fetch(view, width, height)) {
                    ++pictures;
                    require(width == scene.width && height == scene.height, "wrong picture size");
                    require(std::any_of(view.begin(), view.end(),
                                        [&](auto p) { return p != view.front(); }),
                            "blank picture during a drag");
                }
            }
            require(look_shown, "the look never appeared");
            // The last restart still runs to the end.
            const auto last = render.status().generation;
            while (!render.status().finished || render.status().generation < last) {
                require(Clock::now() < deadline, "the picture after a drag never finished");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            std::cout << (maths == gs::Maths::fast ? "fast " : "accurate ")
                      << gravastar::rendering::look_name(look) << " restarts=" << restarts
                      << " pictures=" << pictures << '\n';
        }

        // The Render button: a picture is saved, the view it interrupted comes
        // back, and nothing is overwritten or left behind after a cancel.
        namespace fs = std::filesystem;
        const auto folder = fs::temp_directory_path() / "gravastar-studio-render-test";
        fs::remove_all(folder);
        auto wait = [&](auto ready, const char *what) {
            const auto deadline = Clock::now() + std::chrono::seconds(60);
            while (!ready()) {
                require(Clock::now() < deadline, what);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        };
        auto saved = [&] { return !render.still_status().running; };
        gs::StillJob job;
        job.still = {scene, Look::gold, {}, 96, 54, 2, {}};
        job.maths = gs::Maths::fast;
        job.name = "test";
        job.png = folder / "picture.png";
        render.start({scene, gs::Maths::accurate, "view", Look::gold});
        wait([&] { return render.status().rays_done > 0; }, "the view never started");
        render.start_still(job);
        render.start_still(job); // ignored: one picture at a time
        wait(saved, "the picture was never saved");
        require(!render.still_status().failed, render.still_status().message.c_str());
        require(fs::file_size(job.png) > 1000, "the picture is empty");
        std::ifstream note_file(folder / "picture.json");
        const auto note = gravastar::tools::Json::parse(note_file);
        require(note.at("rays_per_pixel") == 4 && note.at("width") == 96 &&
                    note.at("maths") == "fast (32-bit)" && note.at("rays") > 4 * 96 * 54,
                "the note must say how the picture was made");
        require(std::distance(fs::directory_iterator(folder), {}) == 2, "left-over files");
        wait([&] { return render.status().finished; }, "the view did not come back");
        const auto time = fs::last_write_time(job.png);
        render.start_still(job);
        wait(saved, "the second picture hangs");
        require(render.still_status().failed && fs::last_write_time(job.png) == time,
                "a picture must never be overwritten");
        // Careful maths says so, and cannot draw thick gas.
        auto careful = job;
        careful.careful = true;
        careful.png = folder / "careful.png";
        render.start_still(careful);
        wait(saved, "the careful picture was never saved");
        require(!render.still_status().failed, render.still_status().message.c_str());
        std::ifstream careful_file(folder / "careful.json");
        const auto careful_note = gravastar::tools::Json::parse(careful_file);
        require(careful_note.at("rays_redone") > 0 &&
                    careful_note.at("maths").get<std::string>().starts_with("careful") &&
                    careful_note.at("tolerance") == scene.settings.relative_tolerance,
                "the note must say that rays were redone");
        careful.png = folder / "gas.png";
        careful.still.gas = gravastar::rendering::GasDisk{};
        render.start_still(careful);
        wait(saved, "thick gas hangs");
        require(render.still_status().failed && !fs::exists(careful.png), "thick gas is refused");
        job.png = folder / "cancelled.png";
        job.still.width = 1920;
        job.still.height = 1080;
        job.maths = gs::Maths::accurate;
        render.start_still(job);
        wait([&] { return render.still_status().done > 0; }, "the long picture never started");
        const auto cancel = Clock::now();
        render.cancel_still();
        wait(saved, "cancel hangs");
        require(Clock::now() - cancel < std::chrono::seconds(10), "cancel is slow");
        require(!fs::exists(job.png) && !render.still_status().failed, "a cancelled picture");
        // Effects recolour the view without tracing again.
        const auto rays = render.status().gpu_milliseconds;
        while (render.fetch(view, width, height)) {
        }
        const auto before = view;
        render.set_look(Look::gold, gravastar::rendering::effect_preset(
                                        gravastar::rendering::EffectPreset::cinematic));
        wait([&] { return render.fetch(view, width, height) && view != before; }, "effects do nothing");
        require(render.status().gpu_milliseconds == rays, "effects must not trace rays");
        // Thick gas: another picture from other rays, and recoloured like any other.
        auto low = gravastar::rendering::low_shot(
            gravastar::rendering::look_view(scene, Look::gold));
        low.width = 128;
        low.height = 72;
        auto finished_view = [&](gs::RenderJob view_job) {
            const auto old = render.status().generation;
            render.start(std::move(view_job));
            wait([&] { return render.status().generation > old && render.status().finished; },
                 "a view never finished");
            require(render.status().error.empty(), render.status().error.c_str());
            while (render.fetch(view, width, height)) {
            }
            return view;
        };
        const auto thin = finished_view({low, gs::Maths::fast, "thin", Look::gold});
        const gravastar::rendering::GasDisk gas{.inner = low.settings.disk_inner,
                                                .outer = low.settings.disk_outer};
        const auto thick = finished_view({low, gs::Maths::fast, "gas", Look::gold, {}, gas});
        require(thick != thin, "gas must show");
        require(render.status().unresolved == 0, "gas must not stop rays");
        render.set_look(Look::blue);
        wait([&] { return render.fetch(view, width, height) && view != thick; }, "gas in blue");
        fs::remove_all(folder);
        std::cout << "PASS: pictures keep coming during a drag; pictures are saved, cancelled and "
                     "never overwritten\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "studio render: " << e.what() << '\n';
        return 1;
    }
}

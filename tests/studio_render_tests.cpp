// SPDX-License-Identifier: GPL-3.0-or-later
// A camera drag restarts the studio's render on every window frame. The view
// must keep showing a picture, and keep getting new ones, while that goes on.
#include "../tools/studio_render.hpp"
#include <algorithm>
#include <chrono>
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
        for (const auto maths : {gs::Maths::fast, gs::Maths::accurate}) {
            int pictures = 0, restarts = 0;
            const auto deadline = Clock::now() + std::chrono::seconds(60);
            // Restarts come faster than most machines finish even one picture.
            while (pictures < 5) {
                require(Clock::now() < deadline, "no new pictures during a drag");
                scene.position[3] += 0.005;
                render.start({scene, maths, "drag"});
                ++restarts;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                const auto error = render.status().error;
                require(error.empty(), error.c_str());
                if (render.fetch(view, width, height)) {
                    ++pictures;
                    require(width == scene.width && height == scene.height, "wrong picture size");
                    require(std::any_of(view.begin(), view.end(),
                                        [&](auto p) { return p != view.front(); }),
                            "blank picture during a drag");
                }
            }
            // The last restart still runs to the end.
            const auto last = render.status().generation;
            while (!render.status().finished || render.status().generation < last) {
                require(Clock::now() < deadline, "the picture after a drag never finished");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            std::cout << (maths == gs::Maths::fast ? "fast" : "accurate") << " restarts=" << restarts
                      << " pictures=" << pictures << '\n';
        }
        std::cout << "PASS: pictures keep coming during a drag\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "studio render: " << e.what() << '\n';
        return 1;
    }
}

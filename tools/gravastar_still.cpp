// SPDX-License-Identifier: GPL-3.0-or-later
// Saves one high-quality picture without opening a window (docs/LOOKS.md,
// "Saving a picture"). The studio's Render button makes the same pictures.
#include "gravastar/rendering/still.hpp"
#include "gravastar/tools/artifacts.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <thread>

namespace r = gravastar::rendering;
namespace o = gravastar::optics;
namespace u = gravastar::tools;
namespace {
double number(const std::string &text) {
    std::size_t used{};
    const double v = std::stod(text, &used);
    if (used != text.size())
        throw std::invalid_argument("not a number: " + text);
    return v;
}
void usage() {
    std::cout
        << "gravastar_still --out PICTURE.png [options]\n"
           "  --scene FILE      scene file (default benchmarks/optics_keplerian_stars_v1.json)\n"
           "  --look KEY        gold, glass, blue, radio or plain (default gold)\n"
           "  --shot look|low   the look's own view, or a low, tilted camera (default look)\n"
           "  --size WxH        pixels (default 1920x1080)\n"
           "  --rays N          rays per side of a pixel, 1 to 8: 2 means 4 rays (default 2)\n"
           "  --maths fast|careful|accurate   (default accurate); careful is fast maths with\n"
           "                    edges and stars redone in accurate maths, not for thick gas\n"
           "  --gas thin|thick  a flat disk, or gas with real depth (default thin)\n"
           "  --effects off|natural|cinematic   (default natural)\n"
           "  --r, --theta, --phi, --fov, --roll VALUE   camera, angles in degrees\n"
           "Effects one by one, all only for looks:\n";
    for (const auto &c : r::effect_controls)
        std::cout << "  --" << std::setw(16) << std::left << c.key << c.name << ", " << c.low
                  << " to " << c.high << '\n';
}
} // namespace

int main(int argc, char **argv) {
    try {
        std::map<std::string, std::string> options;
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--help") {
                usage();
                return 0;
            }
            if (key.rfind("--", 0) != 0 || i + 1 >= argc)
                throw std::invalid_argument("expected --name value, see --help");
            options[key.substr(2)] = argv[++i];
        }
        auto take = [&](const std::string &key, const std::string &standard) {
            const auto found = options.find(key);
            if (found == options.end())
                return standard;
            const auto value = found->second;
            options.erase(found);
            return value;
        };
        const std::filesystem::path out = take("out", "");
        if (out.empty())
            throw std::invalid_argument("--out PICTURE.png is required, see --help");
        const std::filesystem::path root = GRAVASTAR_SOURCE_ROOT;
        const std::filesystem::path scene_path =
            take("scene", (root / "benchmarks/optics_keplerian_stars_v1.json").string());
        r::Still still;
        still.look = r::parse_look(take("look", "gold"));
        const auto file_scene = o::parse_scene(u::Json::parse(u::read_file(scene_path)));
        still.scene = r::look_view(file_scene, still.look);
        const auto shot = take("shot", "look");
        if (shot == "low")
            still.scene = r::low_shot(still.scene);
        else if (shot != "look")
            throw std::invalid_argument("--shot must be look or low");
        constexpr double degree = std::numbers::pi / 180;
        auto &s = still.scene;
        s.position[1] = number(take("r", std::to_string(s.position[1])));
        for (const auto &[key, value] : {std::pair<const char *, double *>{"theta", &s.position[2]},
                                         {"phi", &s.position[3]},
                                         {"fov", &s.fov},
                                         {"roll", &s.roll}})
            if (options.contains(key))
                *value = number(take(key, "")) * degree;
        const auto size = take("size", "1920x1080");
        const auto cross = size.find('x');
        if (cross == std::string::npos)
            throw std::invalid_argument("--size must look like 1920x1080");
        still.width = int(number(size.substr(0, cross)));
        still.height = int(number(size.substr(cross + 1)));
        still.rays = int(number(take("rays", "2")));
        const auto maths = take("maths", "accurate");
        if (maths != "fast" && maths != "careful" && maths != "accurate")
            throw std::invalid_argument("--maths must be fast, careful or accurate");
        const bool careful = maths == "careful", fast = careful || maths == "fast";
        if (fast && !careful) // careful maths loosens only its FP32 rays, by itself
            s = o::with_tolerance(s, 1e-6);
        const auto preset = take("effects", "natural");
        bool known = false;
        for (const auto p : r::all_effect_presets)
            if (r::preset_key(p) == preset) {
                still.effects = r::effect_preset(p);
                known = true;
            }
        if (!known)
            throw std::invalid_argument("--effects must be off, natural or cinematic");
        for (const auto &c : r::effect_controls)
            if (const std::string key(c.key); options.contains(key)) {
                still.effects.*c.value = float(number(take(key, "")));
                still.effects.on = true;
            }
        still.effects = r::clamped(still.effects);
        const auto disk = take("gas", "thin");
        if (disk == "thick")
            still.gas = r::GasDisk{.inner = s.settings.disk_inner, .outer = s.settings.disk_outer};
        else if (disk != "thin")
            throw std::invalid_argument("--gas must be thin or thick");
        if (careful && still.gas)
            throw std::invalid_argument("--maths careful cannot draw thick gas");
        if (!options.empty())
            throw std::invalid_argument("unknown option --" + options.begin()->first);

        r::check_still_path(out); // before the long part, not after it
        const auto precision = fast ? r::GpuTracer::Precision::fp32 : r::GpuTracer::Precision::fp64;
        r::GpuTracer tracer(fast ? GRAVASTAR_TRACE32_SPV : GRAVASTAR_TRACE64_SPV, {}, precision);
        std::optional<r::GpuTracer> accurate;
        if (careful)
            accurate.emplace(GRAVASTAR_TRACE64_SPV);
        r::StillProgress progress;
        std::cerr << "up to " << r::still_memory(still, careful) / 1000000 << " MB of memory\n";
        r::StillPicture picture;
        {
            std::jthread report([&](std::stop_token stop) {
                for (int tick = 0; !stop.stop_requested(); ++tick) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    if (tick % 50 != 49)
                        continue;
                    if (progress.careful.risky > 0)
                        std::cerr << progress.careful.redone << " of " << progress.careful.risky
                                  << " careful rays\n";
                    else
                        std::cerr << progress.done + progress.careful.done << " of "
                                  << progress.total << " rays\n";
                }
            });
            picture = r::render_still(tracer, still, progress, accurate ? &*accurate : nullptr);
        }
        r::save_still(out, picture, still, scene_path.filename().string(), precision,
                      tracer.device().name);
        std::size_t fallback = 0;
        for (const auto n : picture.cost.fallback)
            fallback += n;
        std::cout << "saved " << out.string() << ": " << picture.width << 'x' << picture.height
                  << " rays=" << picture.cost.rays << " redone=" << picture.redone << " seconds=" << picture.seconds
                  << " gpu_s=" << picture.cost.gpu_milliseconds / 1000
                  << " light_s=" << picture.cost.light_seconds
                  << " retrace_s=" << picture.cost.fallback_seconds << " (" << fallback
                  << " rays) colour_s=" << picture.colour_seconds << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "gravastar_still: " << e.what() << '\n';
        return 1;
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Thick gas (docs/LOOKS.md): the GPU sum against its CPU twin on the same
// rays, limits that must hold for any gas, and no change to the light paths.
#include "gravastar/rendering/GpuTracer.hpp"
#include "gravastar/rendering/looks.hpp"
#include "gravastar/tools/artifacts.hpp"
#include "gravastar/tools/testing.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace o = gravastar::optics;
namespace r = gravastar::rendering;
namespace u = gravastar::tools;

int main() {
    const auto path = std::filesystem::path(GRAVASTAR_SOURCE_ROOT) / "benchmarks";
    r::GpuTracer tracer(GRAVASTAR_TRACE64_SPV, {}, r::GpuTracer::Precision::fp64);
    for (const char *name :
         {"optics_keplerian_stars_v1.json", "optics_keplerian_kerr_stars_v1.json"}) {
        auto s = r::low_shot(
            r::look_view(o::parse_scene(u::Json::parse(u::read_file(path / name))), r::Look::gold));
        s.width = 48;
        s.height = 27;
        const auto camera = o::scene_observer(s);
        std::vector<o::State> start;
        for (int y = 0; y < s.height; ++y)
            for (int x = 0; x < s.width; ++x)
                start.push_back(o::transform_state(o::scene_pixel(s, camera, x, y),
                                                   o::Chart::boyer_lindquist, o::Chart::north));
        const r::GasDisk gas;
        const auto with = tracer.trace(s, start, o::Chart::north, gas);
        auto thin = s;
        thin.settings.disk = false;
        const auto without = tracer.trace(thin, start, o::Chart::north);
        auto settings = thin.settings;
        settings.save_trajectory = true;
        auto clear = gas;
        clear.depth = 0;
        const auto empty = tracer.trace(s, start, o::Chart::north, clear);
        const auto flat = tracer.trace(s, start, o::Chart::north);

        std::vector<double> light_gap, through_gap, radius_gap, redshift_gap;
        double brightest = 0;
        std::size_t lit = 0, hidden = 0, stopped = 0;
        for (std::size_t i = 0; i < start.size(); ++i) {
            const auto &a = with.rays[i].gas;
            // Rays end early only where the gas hides the rest.
            GRAVASTAR_REQUIRE(with.rays[i].hidden
                                  ? a.through < r::gas_opaque
                                  : with.rays[i].trace.outcome == without.rays[i].trace.outcome &&
                                        with.rays[i].trace.final.state ==
                                            without.rays[i].trace.final.state,
                              "gas must not change a light path");
            stopped += with.rays[i].hidden;
            GRAVASTAR_REQUIRE(a.light >= 0 && a.through >= 0 && a.through <= 1 && a.heat >= 0 &&
                                  std::isfinite(a.light) && std::isfinite(a.heat),
                              "gas light is positive and hides at most everything");
            GRAVASTAR_REQUIRE(empty.rays[i].gas.light == 0 && empty.rays[i].gas.through == 1,
                              "gas without depth is invisible");
            const auto trace = o::trace_angular(s.geometry, start[i], o::Chart::north, settings);
            auto b = r::gas_start(start[i]);
            r::add_gas(gas, thin, trace, b);
            brightest = std::max(brightest, double(b.light));
            light_gap.push_back(std::abs(double(a.light) - b.light));
            through_gap.push_back(std::abs(double(a.through) - b.through));
            lit += b.light > 0;
            hidden += b.through < .01F;
            // Where the path meets the midplane, the thick gas must give the
            // place and redshift the thin disk has there, from separate code.
            // Near the rims one may see the disk where the other passes by.
            const auto disk = r::light_sample(s, camera.frame, o::scene_pixel(s, camera, int(i) % s.width,
                                                                              int(i) / s.width),
                                              flat.rays[i].trace);
            if (disk.kind == r::LightSample::Kind::disk && empty.rays[i].gas.plane_radius > 0) {
                const auto &e = empty.rays[i].gas;
                radius_gap.push_back(std::abs(double(e.plane_radius) - disk.radius));
                redshift_gap.push_back(std::abs(double(e.plane_redshift) / disk.redshift - 1));
            }
        }
        GRAVASTAR_REQUIRE(lit > start.size() / 4 && lit < start.size() && hidden > 0 &&
                              stopped > 0,
                          "the view has gas, sky and places where gas hides all");
        auto at = [](std::vector<double> v, double part) {
            std::sort(v.begin(), v.end());
            return v[std::size_t(part * double(v.size() - 1))];
        };
        std::cout << name << ": rays=" << start.size() << " lit=" << lit << " hidden=" << hidden << " stopped=" << stopped
                  << " brightest=" << brightest << " light gap median=" << at(light_gap, .5)
                  << " 99%=" << at(light_gap, .99) << " max=" << at(light_gap, 1)
                  << " through gap 99%=" << at(through_gap, .99) << " max=" << at(through_gap, 1)
                  << " disk hits=" << redshift_gap.size() << " radius gap median=" << at(radius_gap, .5)
                  << " 95%=" << at(radius_gap, .95) << " redshift gap median=" << at(redshift_gap, .5)
                  << " 95%=" << at(redshift_gap, .95) << '\n';
        // Ceilings are a few times what was measured on a software GPU. The
        // largest gaps belong to rays that graze the gas or nearly circle.
        GRAVASTAR_REQUIRE(at(light_gap, .99) < 5e-4 && at(light_gap, 1) < .05 &&
                              at(through_gap, .99) < 1e-4 && at(through_gap, 1) < .01,
                          "GPU and CPU must agree");
        GRAVASTAR_REQUIRE(redshift_gap.size() > start.size() / 4 && at(radius_gap, .95) < .001 &&
                              at(redshift_gap, .95) < 1e-5,
                          "gas at the midplane must match the thin disk");
    }
    std::cout << "PASS: gas\n";
}

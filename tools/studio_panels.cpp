// SPDX-License-Identifier: GPL-3.0-or-later
#include "studio_panels.hpp"
#include "gravastar/optics/background.hpp"
#include "gravastar/optics/core_chart.hpp"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <imgui.h>
#include <implot.h>
#include <numbers>

namespace gravastar::studio {
namespace o = optics;
namespace g = geometry;

namespace {
// True during the first frame after the window got its current size.
bool resized(ImVec2 size) {
    static ImVec2 seen;
    static int frame = -1;
    static bool changed = false;
    if (frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        changed = seen.x != size.x || seen.y != size.y;
        seen = size;
    }
    return changed;
}
} // namespace

void place(Side side, float top, float width, float height, bool fold) {
    const auto *viewport = ImGui::GetMainViewport();
    const float x = side == Side::left ? viewport->WorkPos.x + 12
                                       : viewport->WorkPos.x + viewport->WorkSize.x - width - 12;
    // In a low window a panel that would start near or below the bottom edge is
    // folded to its title there, where it can be seen and opened.
    const float room = viewport->WorkSize.y, title = ImGui::GetFrameHeight() + 4;
    const bool low = room - top < .6F * height, again = resized(viewport->WorkSize);
    if (low)
        top = std::max(0.F, room - (fold ? title : height + title));
    ImGui::SetNextWindowPos(ImVec2(x, viewport->WorkPos.y + top), again ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_FirstUseEver);
    // In a narrow one the panels on the right fold too, or they hide the picture.
    if ((low && fold) || (side == Side::right && viewport->WorkSize.x < 1200))
        ImGui::SetNextWindowCollapsed(true, again ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
}

o::Scene load_scene(const std::filesystem::path &path) {
    std::ifstream file(path);
    if (!file)
        throw std::runtime_error("Cannot open scene " + path.string());
    return o::parse_scene(tools::Json::parse(file));
}

std::vector<SceneEntry> list_scenes(const std::filesystem::path &benchmarks) {
    std::vector<SceneEntry> out;
    for (const auto &entry : std::filesystem::directory_iterator(benchmarks)) {
        if (entry.path().extension() != ".json")
            continue;
        try {
            const auto s = load_scene(entry.path());
            if (s.angular &&
                (s.geometry.family == g::Family::toy || s.geometry.family == g::Family::kerr))
                out.push_back({entry.path().stem().string(), entry.path()});
        } catch (const std::exception &) {
            // Not an optics scene (e.g. sampling policies or P1 benchmarks).
        }
    }
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.name < b.name; });
    return out;
}

bool shows_gas(rendering::Look look) {
    return look == rendering::Look::gold || look == rendering::Look::blue;
}

void label_strip(const o::Scene &s, rendering::Look look, const rendering::Effects &effects,
                 bool thick_gas, bool fast_maths, bool brief) {
    const auto *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->GetCenter().x, viewport->Size.y - 8), ImGuiCond_Always,
                            ImVec2(.5F, 1.F));
    ImGui::SetNextWindowBgAlpha(.7F);
    ImGui::Begin("##labels", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoNav);
    const bool toy = s.geometry.family == g::Family::toy;
    ImGui::Text("Look: %s   |   Maths: %s   |   %s", std::string(rendering::look_name(look)).c_str(),
                fast_maths ? "Fast (small rounding errors)" : "Accurate",
                toy ? "Gravastar (theory, never observed)" : "Black hole (Kerr)");
    if (brief) {
        ImGui::TextUnformatted(thick_gas ? "Light paths and redshifts are calculated. Colours and the gas's shape are for looks."
                                         : "Light paths and redshifts are calculated. Colours are for looks.");
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted("Calculated: how light bends, and how motion and gravity change its brightness.");
    if (toy)
        ImGui::TextUnformatted("Our choice: a see-through shell, the centre, the disk's size and speed.");
    else
        ImGui::TextUnformatted("Our choice: the disk's size and speed.");
    ImGui::TextUnformatted(std::string(rendering::look_label(look)).c_str());
    if (thick_gas)
        ImGui::TextUnformatted("Gas: its glow and shade along each light path are calculated; its "
                               "shape and clumps are invented.");
    const bool film = look != rendering::Look::plain && look != rendering::Look::radio &&
                      effects.on && effects != rendering::Effects{};
    if (film)
        ImGui::TextUnformatted("Also just for looks: the camera and film effects you chose.");
    ImGui::End();
}

void science_panel(const o::Scene &s, const std::string &name, rendering::Look look) {
    place(Side::right, 12, 420, 220);
    ImGui::Begin("Science status");
    ImGui::Text("Scene: %s", name.c_str());
    ImGui::Text("Family: %s   M = %.3f   a = %.3f", std::string(g::family_name(s.geometry.family)).c_str(),
                s.geometry.mass, s.geometry.spin);
    if (s.geometry.family == g::Family::toy)
        ImGui::Text("Lambda = %.3f   shell [%.2f, %.2f] (project choice)",
                    s.geometry.cosmological_constant, s.geometry.r_in, s.geometry.r_out);
    ImGui::Text("Core continuation: %s", s.settings.continue_core ? "single-sheet Cartesian" : "off");
    if (s.settings.capture_radius)
        ImGui::Text("Capture proxy r = %.2f (not a horizon crossing)", *s.settings.capture_radius);
    ImGui::Text("Tolerance %.0e   escape r = %.1f   affine budget %.0f",
                s.settings.absolute_tolerance, s.settings.outer_radius, s.settings.maximum_affine);
    ImGui::SeparatorText("What this image is not");
    ImGui::BulletText("Stability: not assessed (research item R1, not started).");
    ImGui::BulletText("Disk: prescribed %s motion, not a self-consistent disk.",
                      s.disk_motion == o::DiskMotion::zamo ? "ZAMO" : "Keplerian");
    ImGui::BulletText("Background: artistic star field; only its redshift is physics.");
    ImGui::BulletText("Colours and effects: %s look, not linear radiance.",
                      std::string(rendering::look_name(look)).c_str());
    ImGui::End();
}

bool emission_panel(o::Scene &s, std::optional<o::StarCatalogue> &saved, std::string &message) {
    bool changed = false;
    place(Side::right, 244, 420, 140);
    ImGui::Begin("Emission");
    bool disk = s.settings.disk;
    if (ImGui::Checkbox("Disk", &disk)) {
        s.settings.disk = disk;
        changed = true;
    }
    ImGui::Text("Annulus [%.1f, %.1f], emissivity (r_in/r)^3, I_obs = g^4 I", s.settings.disk_inner,
                s.settings.disk_outer);
    int motion = s.disk_motion == o::DiskMotion::zamo ? 0 : 1;
    const char *motions[] = {"ZAMO", "Keplerian prograde"};
    if (ImGui::Combo("Disk motion", &motion, motions, 2)) {
        if (motion == 1 && !o::keplerian_annulus_supported(s.geometry, s.settings.disk_inner,
                                                           s.settings.disk_outer))
            message = "Keplerian refused: the annulus leaves the stable timelike orbits.";
        else {
            s.disk_motion = motion == 0 ? o::DiskMotion::zamo : o::DiskMotion::keplerian_prograde;
            message.clear();
            changed = true;
        }
    }
    bool stars = s.background.has_value();
    if (ImGui::Checkbox("Star background (separate channel)", &stars)) {
        if (stars)
            s.background = saved ? *saved : o::make_catalogue(o::StarField{});
        else {
            saved = s.background;
            s.background.reset();
        }
        changed = true;
    }
    if (!message.empty())
        ImGui::TextColored(ImVec4(1, .5F, .3F, 1), "%s", message.c_str());
    ImGui::End();
    return changed;
}

Inspection inspect(const o::Scene &render_scene, int x, int y) {
    Inspection out;
    out.x = x;
    out.y = y;
    try {
        auto s = render_scene;
        s.settings.save_trajectory = true;
        const auto patch =
            s.position[2] <= std::numbers::pi / 2 ? o::Chart::north : o::Chart::south;
        out.initial = o::scene_pixel(s, x, y);
        out.trace = o::trace_angular(
            s.geometry, o::transform_state(out.initial, o::Chart::boyer_lindquist, patch), patch,
            s.settings);
        out.sample = o::ray_sample(s, out.initial, out.trace);
    } catch (const std::exception &e) {
        out.error = e.what();
    }
    return out;
}

void inspection_panel(const Inspection &in) {
    place(Side::right, 776, 420, 290);
    ImGui::Begin("Pixel inspection");
    if (in.x < 0) {
        ImGui::TextUnformatted("Right-click a pixel of the image to re-trace it on the CPU.");
        ImGui::End();
        return;
    }
    ImGui::Text("Pixel (%d, %d)", in.x, in.y);
    if (!in.error.empty()) {
        ImGui::TextColored(ImVec4(1, .4F, .4F, 1), "Error: %s", in.error.c_str());
        ImGui::End();
        return;
    }
    const auto &t = in.trace;
    ImGui::Text("Outcome: %s %s", std::string(o::outcome_name(t.outcome)).c_str(), t.detail.c_str());
    if (in.sample.intensity)
        ImGui::Text("Disk intensity %.4g   redshift g = %.4f", *in.sample.intensity,
                    in.sample.redshift.value_or(0));
    if (in.sample.background)
        ImGui::Text("Background %.4g   g = %.4f", *in.sample.background,
                    in.sample.background_redshift.value_or(0));
    ImGui::Text("Steps %zu accepted, %zu rejected, %zu RHS calls, %zu chart switches", t.accepted,
                t.rejected, t.rhs_calls, t.chart_switches);
    ImGui::Text("Max null residual %.2e   energy drift %.2e   axial drift %.2e",
                t.maximum_null_error, t.energy_error, t.angular_momentum_error);
    ImGui::SeparatorText("Events");
    for (const auto &c : t.crossings)
        ImGui::BulletText("%s at s = %.6f (%s)", c.surface.c_str(), c.point.affine,
                          std::string(o::chart_name(c.point.chart)).c_str());
    for (const auto &n : t.tangencies)
        ImGui::BulletText("near tangency: %s, value %.2e, margin %.1e%s", n.surface.c_str(), n.value,
                          n.margin, n.terminal ? " (outcome may differ)" : "");
    if (t.crossings.empty() && t.tangencies.empty())
        ImGui::TextUnformatted("none");
    // Trajectory: r(s), and the path projected on the x-z plane. Core-patch
    // points use the Cartesian core coordinates (X, Z).
    std::vector<double> s, r, px, pz;
    for (const auto &p : t.trajectory) {
        s.push_back(p.affine);
        if (p.chart == o::Chart::core_cartesian) {
            r.push_back(std::hypot(p.state[1], p.state[2], p.state[3]));
            px.push_back(p.state[1]);
            pz.push_back(p.state[3]);
        } else {
            const auto n = o::sky_direction(p);
            r.push_back(p.state[1]);
            px.push_back(p.state[1] * n[0]);
            pz.push_back(p.state[1] * n[2]);
        }
    }
    if (!s.empty() && ImPlot::BeginPlot("r along the ray", ImVec2(-1, 160))) {
        ImPlot::SetupAxes("affine s (into the past)", "r");
        ImPlot::PlotLine("r", s.data(), r.data(), static_cast<int>(s.size()));
        ImPlot::EndPlot();
    }
    if (!px.empty() && ImPlot::BeginPlot("Path, x-z projection", ImVec2(-1, 220), ImPlotFlags_Equal)) {
        ImPlot::PlotLine("ray", px.data(), pz.data(), static_cast<int>(px.size()));
        ImPlot::EndPlot();
    }
    ImGui::End();
}

void recording_panel() {
    place(Side::left, 950, 360, 110);
    ImGui::Begin("Recording");
    ImGui::TextWrapped("Recording runs outside the studio: gravastar_record renders a camera "
                       "track on this GPU tracer into a resumable job (PNG frames, checksums, "
                       "verified video). See docs/RECORDING.md.");
    ImGui::End();
}

bool effects_panel(rendering::Look look, rendering::Effects &fx) {
    namespace r = rendering;
    bool changed = false;
    place(Side::right, 396, 420, 368);
    ImGui::Begin("Effects (only for looks)");
    if (look == r::Look::plain || look == r::Look::radio) {
        ImGui::TextWrapped("The %s look has no effects. Pick Gold disk, Glass lens or Blue-hot disk.",
                           std::string(r::look_name(look)).c_str());
        ImGui::End();
        return false;
    }
    ImGui::TextUnformatted("Camera and film tricks. None of this is physics.");
    for (const auto preset : r::all_effect_presets) {
        if (preset != r::all_effect_presets.front())
            ImGui::SameLine();
        const bool chosen = fx == r::effect_preset(preset);
        if (ImGui::RadioButton(std::string(r::preset_name(preset)).c_str(), chosen) && !chosen) {
            fx = r::effect_preset(preset);
            changed = true;
        }
    }
    ImGui::BeginDisabled(!fx.on);
    for (const auto &c : r::effect_controls)
        changed |= ImGui::SliderFloat(std::string(c.name).c_str(), &(fx.*c.value), c.low, c.high,
                                      c.high > 100 ? "%.0f" : "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndDisabled();
    ImGui::End();
    return changed;
}

namespace {
constexpr std::array<std::array<int, 2>, 3> picture_sizes{{{1920, 1080}, {2560, 1440}, {3840, 2160}}};
std::string duration_text(double seconds) {
    if (seconds < 90)
        return std::to_string(int(std::ceil(seconds))) + " s";
    return std::to_string(int(std::ceil(seconds / 60))) + " min";
}
} // namespace
std::array<int, 2> picture_size(const PictureChoice &c) { return picture_sizes.at(std::size_t(c.size)); }
int picture_rays(const PictureChoice &c) { return c.rays + 1; }

std::filesystem::path picture_path(rendering::Look look) {
    const auto now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    std::array<char, 32> text{};
    std::strftime(text.data(), text.size(), "%Y%m%d-%H%M%S", &local);
    return rendering::picture_folder() /
           ("gravastar-" + std::string(rendering::look_key(look)) + "-" + text.data() + ".png");
}

// Seconds for a picture of `rays` rays, or 0 when it can't be known yet.
static double picture_seconds(const PictureChoice &c, double rays) {
    const double fast = c.seconds_per_ray[std::size_t(Maths::fast)],
                 accurate = c.seconds_per_ray[std::size_t(Maths::accurate)];
    // Smoothing edges adds rays, about one in twelve.
    if (!c.careful || c.maths != Maths::fast)
        return 1.08 * (c.maths == Maths::fast ? fast : accurate) * rays;
    if (!(fast > 0 && accurate > 0))
        return 0;
    // Measured (docs/EDGE_STUDY.md): almost 20% of half a million rays are
    // redone, and the share halves when the picture has four times as many.
    // They are the slow ones, about twice the usual FP64 ray with their checks.
    const double redone = .2 * std::sqrt(518400 * std::max(rays, 518400.));
    return 1.25 * fast * rays + 2 * accurate * redone;
}

PictureAction picture_panel(PictureChoice &c, const StillStatus &st, bool thick_gas) {
    auto action = PictureAction::none;
    place(Side::left, 712, 360, 226, false); // never hide the Render button
    ImGui::Begin("Save a picture");
    ImGui::BeginDisabled(st.running);
    const char *sizes[] = {"1920 x 1080", "2560 x 1440 (1440p)", "3840 x 2160 (4K)"};
    ImGui::Combo("Size", &c.size, sizes, 3);
    const char *rays[] = {"1 (rough)", "4 (smooth)", "9 (very smooth)", "16 (slowest)"};
    ImGui::Combo("Rays per pixel", &c.rays, rays, 4);
    int maths = c.maths == Maths::accurate ? 2 : c.careful ? 1 : 0;
    const char *names[] = {"Fast (FP32)", "Fast, edges and stars redone", "Accurate (FP64)"};
    if (ImGui::Combo("Maths##picture", &maths, names, 3)) {
        c.maths = maths == 2 ? Maths::accurate : Maths::fast;
        c.careful = maths == 1;
    }
    const bool careful = maths == 1;
    ImGui::EndDisabled();
    if (st.running) {
        const bool redoing = st.risky > 0;
        const auto done = redoing ? st.redone : st.done, total = redoing ? st.risky : st.total;
        ImGui::ProgressBar(total ? float(double(done) / double(total)) : 0.F);
        if (st.colouring)
            ImGui::Text("Colouring and saving, %s so far", duration_text(st.seconds).c_str());
        else
            ImGui::Text(redoing ? "Redoing %zu of %zu rays, %s so far" : "%zu of %zu rays, %s so far",
                        done, total, duration_text(st.seconds).c_str());
        if (ImGui::Button("Cancel"))
            action = PictureAction::cancel;
        ImGui::SameLine();
        ImGui::TextUnformatted("The view waits until this is done.");
    } else {
        const auto size = picture_size(c);
        const int n = picture_rays(c);
        const double seconds = picture_seconds(c, double(size[0]) * size[1] * n * n);
        const bool refused = careful && thick_gas;
        if (refused)
            ImGui::TextUnformatted("Thick gas needs Fast or Accurate.");
        else if (seconds > 0)
            ImGui::Text("Up to about %s on this computer",
                        duration_text(seconds).c_str());
        else if (careful)
            ImGui::TextUnformatted("No time yet: view it in Fast, then Accurate.");
        else
            ImGui::TextUnformatted("Show the view in this maths once to get a time.");
        ImGui::BeginDisabled(refused);
        if (ImGui::Button("Render picture"))
            action = PictureAction::render;
        ImGui::EndDisabled();
        if (!st.message.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, st.failed ? ImVec4(1, .4F, .4F, 1)
                                                           : ImVec4(.5F, 1, .5F, 1));
            ImGui::TextWrapped("%s", st.message.c_str());
            ImGui::PopStyleColor();
        }
    }
    ImGui::End();
    return action;
}
} // namespace gravastar::studio

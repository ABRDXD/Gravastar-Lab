// SPDX-License-Identifier: GPL-3.0-or-later
#include "gravastar/rendering/effects.hpp"
#include "image_math.hpp"

namespace gravastar::rendering {
using namespace detail;
void detail::blur(std::vector<float> &image, int w, int h, double sigma) {
    const int radius = std::max(1, int(std::lround((std::sqrt(4 * sigma * sigma + 1) - 1) / 2)));
    const float scale = 1.F / float(2 * radius + 1);
    std::vector<float> line(std::size_t(std::max(w, h)));
    for (int pass = 0; pass < 3; ++pass)
        for (int y = 0; y < h; ++y) {
            float *row = image.data() + std::size_t(y) * w;
            double sum = 0;
            for (int k = -radius; k <= radius; ++k)
                sum += row[std::clamp(k, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                line[std::size_t(x)] = float(sum) * scale;
                sum += double(row[std::min(x + radius + 1, w - 1)]) - row[std::max(x - radius, 0)];
            }
            std::copy_n(line.begin(), w, row);
        }
    std::vector<double> sums(static_cast<std::size_t>(w));
    std::vector<float> out(image.size());
    for (int pass = 0; pass < 3; ++pass) {
        auto row = [&](int y) { return image.data() + std::size_t(std::clamp(y, 0, h - 1)) * w; };
        std::fill(sums.begin(), sums.end(), 0.0);
        for (int k = -radius; k <= radius; ++k)
            for (int x = 0; x < w; ++x)
                sums[std::size_t(x)] += row(k)[x];
        for (int y = 0; y < h; ++y) {
            const float *in = row(y + radius + 1), *gone = row(y - radius);
            float *to = out.data() + std::size_t(y) * w;
            for (int x = 0; x < w; ++x) {
                to[x] = float(sums[std::size_t(x)]) * scale;
                sums[std::size_t(x)] += double(in[x]) - gone[x];
            }
        }
        image.swap(out);
    }
}


std::string_view preset_name(EffectPreset preset) {
    switch (preset) {
    case EffectPreset::off: return "Off";
    case EffectPreset::natural: return "Natural";
    case EffectPreset::cinematic: return "Cinematic";
    }
    return "?";
}
std::string_view preset_key(EffectPreset preset) {
    switch (preset) {
    case EffectPreset::off: return "off";
    case EffectPreset::natural: return "natural";
    case EffectPreset::cinematic: return "cinematic";
    }
    return "?";
}
Effects effect_preset(EffectPreset preset) {
    Effects fx;
    if (preset == EffectPreset::off)
        fx.on = false;
    if (preset == EffectPreset::cinematic) {
        fx.exposure = .3F;
        fx.glow = 1.6F;
        fx.haze = .25F;
        fx.detail = 1;
        fx.sparks = .8F;
        fx.sky = .35F;
        fx.contrast = .5F;
        fx.fringing = .25F;
        fx.vignette = .5F;
        fx.grain = .25F;
    }
    return fx;
}
Effects clamped(Effects fx) {
    const Effects standard;
    for (const auto &c : effect_controls) {
        float &v = fx.*c.value;
        v = std::isfinite(v) ? std::clamp(v, c.low, c.high) : standard.*c.value;
    }
    return fx;
}
namespace {
LinearColour hue_colour(float degrees) { // brightest channel 1, darkest 0
    LinearColour c;
    for (std::size_t k = 0; k < 3; ++k) {
        const float d = std::abs(std::remainder(degrees - 120.F * float(k), 360.F));
        c[k] = std::clamp(2 - d / 60, 0.F, 1.F);
    }
    return c;
}
// A simple lens bends colours by different amounts: red lands slightly
// further out than green and blue slightly further in.
void fringe(std::vector<LinearColour> &light, int w, int h, float amount, unsigned threads) {
    const auto in = light;
    const float cx = float(w - 1) / 2, cy = float(h - 1) / 2, corner = cx * cx + cy * cy;
    parallel(h, threads, [&](int y) {
        for (int x = 0; x < w; ++x)
            for (std::size_t k : {0U, 2U}) {
                const float dx = float(x) - cx, dy = float(y) - cy;
                const float s = 1 + (k ? .006F : -.006F) * amount * (dx * dx + dy * dy) / corner;
                const float u = std::clamp(cx + dx * s, 0.F, float(w - 1)),
                            v = std::clamp(cy + dy * s, 0.F, float(h - 1));
                const int x0 = std::min(int(u), std::max(w - 2, 0)),
                          y0 = std::min(int(v), std::max(h - 2, 0));
                const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
                auto at = [&](int a, int b) { return in[std::size_t(b) * w + a][k]; };
                const float tx = u - float(x0), ty = v - float(y0);
                light[std::size_t(y) * w + x][k] =
                    std::lerp(std::lerp(at(x0, y0), at(x1, y0), tx),
                              std::lerp(at(x0, y1), at(x1, y1), tx), ty);
            }
    });
}
} // namespace

std::vector<std::uint32_t> expose(std::vector<LinearColour> light, int w, int h,
                                  const Effects &fx, unsigned threads) {
    threads = thread_count(threads);
    const std::size_t n = light.size();
    const double scale = h / 720.0; // blur sizes are given at 720 rows
    if (fx.on && fx.fringing > 0)
        fringe(light, w, h, fx.fringing, threads);
    // Glow: blurs added to the image, one task per blur and channel.
    constexpr std::array<std::array<double, 2>, 6> halos{
        {{3, .09}, {10, .055}, {34, .04}, {90, .025}, {170, .10}, {320, .10}}};
    std::array<float, 6> weight{};
    for (std::size_t b = 0; b < 6; ++b)
        weight[b] = fx.on ? float(halos[b][1]) * (b < 4 ? fx.glow : fx.haze) : 0.F;
    const float direct = fx.on ? std::max(.3F, 1 - .14F * fx.glow) : 1.F;
    std::array<std::vector<float>, 18> halo;
    parallel(18, threads, [&](int task) {
        const auto b = std::size_t(task / 3);
        if (weight[b] <= 0)
            return;
        auto &channel = halo[std::size_t(task)];
        channel.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            channel[i] = light[i][std::size_t(task % 3)];
        blur(channel, w, h, halos[b][0] * scale);
    });
    const float gain = fx.on ? std::exp2(fx.exposure) : 1.F;
    const float vignette = fx.on ? fx.vignette : 0.F, contrast = fx.on ? fx.contrast : 0.F,
                grade = fx.on ? fx.grade : 0.F, grain = fx.on ? fx.grain : 0.F;
    const auto hue = hue_colour(fx.hue);
    const int grain_size = std::max(1, int(std::lround(h / 1080.0)));
    std::vector<std::uint32_t> out(n);
    parallel(h, threads, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = std::size_t(y) * w + x;
            float dim = gain;
            if (vignette > 0) {
                const float dx = (2 * float(x) + 1) / float(w) - 1, dy = (2 * float(y) + 1) / float(h) - 1;
                const float fall = 1 + .6F * vignette * (dx * dx + dy * dy);
                dim *= 1 / (fall * fall);
            }
            LinearColour c;
            for (std::size_t k = 0; k < 3; ++k) {
                float v = direct * light[i][k];
                for (std::size_t b = 0; b < 6; ++b)
                    if (weight[b] > 0)
                        v += weight[b] * halo[3 * b + k][i];
                v *= dim;
                // Filmic curve: soft shoulder instead of hard clipping.
                v = v * (2.51F * v + .03F) / (v * (2.43F * v + .59F) + .14F);
                c[k] = std::clamp(v, 0.F, 1.F);
            }
            if (grade > 0) {
                // Channels away from the chosen hue fall off faster in the
                // dark, so shadows take the colour and highlights stay pale.
                const float bright = .2126F * c[0] + .7152F * c[1] + .0722F * c[2];
                for (std::size_t k = 0; k < 3; ++k)
                    c[k] = std::lerp(c[k], std::pow(bright, .85F + 1.9F * (1 - hue[k])), grade);
            }
            float speck = 0;
            if (grain > 0) {
                const auto cell = splitmix(std::uint64_t(y / grain_size) << 32 |
                                           std::uint64_t(x / grain_size));
                speck = float(unit(cell) + unit(splitmix(cell)) - 1) * .16F * grain;
            }
            for (auto &v : c) {
                v = std::pow(v, 1 / 2.2F);
                if (contrast > 0)
                    v = std::lerp(v, v * v * (3 - 2 * v), contrast);
                if (grain > 0) // strongest in the mid tones, as on film
                    v += speck * (.12F + std::sqrt(std::max(v * (1 - v), 0.F)));
            }
            out[i] = pack(c);
        }
    });
    return out;
}
} // namespace gravastar::rendering

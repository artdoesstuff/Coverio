#pragma once

#include "hash_prng.hpp"
#include "noise.hpp"
#include "renderer.hpp"
#include "types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace coverio {

// Populate deterministic atmospheric palette & shader parameters from DSP metrics + seed.
inline void build_visual_grammar(TrackIdentity& id, int motif_override = -1) {
    PRNG rng(id.seed);

    if (motif_override >= 0 && motif_override <= 3) {
        id.motif = static_cast<MotifFamily>(motif_override);
    } else {
        id.motif = static_cast<MotifFamily>(rng.range_int(0, 3));
    }

    id.base_rotation = rng.range(0.0f, static_cast<float>(kTwoPi));
    id.scale_factor  = 1.85f + 1.35f * id.norm_tempo + rng.range(-0.20f, 0.20f);
    id.warp_strength = 1.25f + 0.95f * (0.6f * id.norm_energy + 0.4f * id.norm_flatness);
    id.focal_offset  = {rng.range(-0.16f, 0.16f), rng.range(-0.14f, 0.14f)};

    // Map spectral centroid smoothly across a rich atmospheric hue spectrum:
    // Bass-heavy (< 0.28): Deep crimson / molten ember (18..48 deg)
    // Warm mid (0.28..0.52): Acid moss / cosmic emerald (108..148 deg)
    // Cool mid (0.52..0.76): Abyssal teal / glacial cyan (185..230 deg)
    // Bright (> 0.76): Indigo plasma / ultraviolet magenta (265..325 deg)
    float hue = 125.0f;
    if (id.norm_centroid < 0.28f) {
        hue = 18.0f + (id.norm_centroid / 0.28f) * 32.0f;
    } else if (id.norm_centroid < 0.54f) {
        hue = 108.0f + ((id.norm_centroid - 0.28f) / 0.26f) * 44.0f;
    } else if (id.norm_centroid < 0.78f) {
        hue = 188.0f + ((id.norm_centroid - 0.54f) / 0.24f) * 48.0f;
    } else {
        hue = 268.0f + ((id.norm_centroid - 0.78f) / 0.22f) * 58.0f;
    }
    hue = std::fmod(hue + rng.range(-12.0f, 12.0f) + 360.0f, 360.0f);
    id.base_hue_deg = hue;

    // Painterly hue-shifted 5-stop OKLCH ramp (cool deep shadows -> vibrant mid -> luminous core).
    float shadow_hue = std::fmod(hue + 85.0f, 360.0f);  // Deep atmospheric contrast in voids
    float mid_hue    = hue;
    float ridge_hue  = std::fmod(hue - 14.0f + 360.0f, 360.0f);
    float core_hue   = std::fmod(hue - 24.0f + 360.0f, 360.0f);

    id.palette.abyss     = oklch_to_srgb(0.085f, 0.024f, shadow_hue, 1.0f);
    id.palette.shadow    = oklch_to_srgb(0.195f, 0.068f, std::fmod(hue + 28.0f, 360.0f), 1.0f);
    id.palette.midtone   = oklch_to_srgb(0.365f, 0.125f, mid_hue, 1.0f);
    id.palette.accent    = oklch_to_srgb(0.585f + 0.06f * id.norm_energy, 0.165f, ridge_hue, 1.0f);
    id.palette.highlight = oklch_to_srgb(0.800f, 0.085f, core_hue, 1.0f);
    id.palette.stamp     = Color::from_hex(0xD8DEE9, 0.55f);
}

namespace shader_detail {

struct LinRGB {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;

    LinRGB operator+(const LinRGB& o) const { return {r + o.r, g + o.g, b + o.b}; }
    LinRGB operator*(float s) const { return {r * s, g * s, b * s}; }
};

inline LinRGB to_lin(const Color& c) {
    return {srgb_to_linear(c.r), srgb_to_linear(c.g), srgb_to_linear(c.b)};
}

inline LinRGB lerp_rgb(const LinRGB& a, const LinRGB& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

// ACES-inspired soft filmic tonemapper so glowing nebula cores never clip harshly.
inline float filmic(float x) {
    x = std::max(0.0f, x);
    return (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
}

inline std::string format_timecode(float sec) {
    int total_cs = std::max(0, static_cast<int>(std::floor(sec * 100.0f)));
    int cs = total_cs % 100;
    int total_s = total_cs / 100;
    int s = total_s % 60;
    int m = total_s / 60;
    std::ostringstream oss;
    oss << std::setw(2) << std::setfill('0') << m << ":"
        << std::setw(2) << std::setfill('0') << s << "."
        << std::setw(2) << std::setfill('0') << cs;
    return oss.str();
}

struct AudioReactiveParams {
    float bass = 0.0f;
    float mid = 0.0f;
    float high = 0.0f;
    float z_time = 0.0f;
    float flow_t = 0.0f;
    float swirl_t = 0.0f;
    float warp_amp = 1.5f;
    float contrast = 1.0f;
    std::array<float, 8> radial_harmonics{};
};

inline AudioReactiveParams extract_reactive(const TrackIdentity& id, const FrameState& frame) {
    AudioReactiveParams p;
    auto avg_band = [&](int lo, int hi) {
        float s = 0.0f;
        for (int i = lo; i < hi; ++i) s += frame.bands[i];
        return s / static_cast<float>(std::max(1, hi - lo));
    };
    p.bass = avg_band(0, 10);
    p.mid  = avg_band(10, 28);
    p.high = avg_band(28, kNumBands);

    // Smooth time evolution locked to track tempo
    float tempo_scale = 0.55f + 0.85f * id.norm_tempo;
    p.z_time  = frame.time_sec * 0.14f * tempo_scale;
    p.flow_t  = frame.time_sec * 0.22f * tempo_scale + 0.12f * p.bass;
    p.swirl_t = id.base_rotation + frame.time_sec * 0.12f * tempo_scale;
    p.warp_amp = id.warp_strength * (0.85f + 0.35f * p.mid + 0.25f * frame.onset);
    p.contrast = 0.92f + 0.35f * id.norm_dynamics;

    for (int i = 0; i < 8; ++i) {
        p.radial_harmonics[i] = avg_band(i * 6, (i + 1) * 6);
    }
    return p;
}

struct FieldSample {
    float density = 0.0f;   // Main cloud/fluid density [0, 1.3]
    float filament = 0.0f;  // High-frequency luminous ridge [0, 1]
    float depth = 0.0f;     // Secondary atmospheric layer [0, 1]
};

// Evaluate the active atmospheric shader world at aspect-corrected coordinate (ux, uy).
inline FieldSample eval_world(const NoiseField& noise, const TrackIdentity& id,
                              const AudioReactiveParams& ap, float ux, float uy,
                              int octaves_main) {
    FieldSample out;
    const float cos_r = std::cos(id.base_rotation);
    const float sin_r = std::sin(id.base_rotation);
    // Slightly offset focal center for organic asymmetry
    float px = ux - id.focal_offset.x;
    float py = uy - id.focal_offset.y;

    float r = std::sqrt(px * px + py * py);
    float theta = std::atan2(py, px);

    // Subtle harmonic radial modulation driven by the track's live FFT bands
    float radial_mod = 0.0f;
    for (int h = 0; h < 4; ++h) {
        radial_mod += ap.radial_harmonics[h] * std::cos(theta * static_cast<float>(h + 2) + ap.swirl_t * (h % 2 == 0 ? 1.0f : -0.7f));
    }
    radial_mod *= 0.075f;

    if (id.motif == MotifFamily::Nebula) {
        // Turbulent domain-warped cosmic nebula with outward radial stellar wind
        float rx = px * cos_r - py * sin_r;
        float ry = px * sin_r + py * cos_r;
        float sx = rx * id.scale_factor;
        float sy = ry * id.scale_factor;

        // Radial streaming pull (gives that outward cosmic wind streakiness)
        float radial_smooth = r / (r + 0.28f);
        float streak_dir_x = (r > 1e-4f) ? ((px / r) * radial_smooth) : 0.0f;
        float streak_dir_y = (r > 1e-4f) ? ((py / r) * radial_smooth) : 0.0f;
        float streak_coord_x = sx * 0.65f + streak_dir_x * (0.45f * std::log(r + 0.25f) - ap.flow_t * 0.6f);
        float streak_coord_y = sy * 0.65f + streak_dir_y * (0.45f * std::log(r + 0.25f) - ap.flow_t * 0.6f);

        // Level-1 domain warp
        float qx = noise.fbm(sx + 0.0f, sy + 0.0f, ap.z_time, std::max(3, octaves_main - 1)) - 0.5f;
        float qy = noise.fbm(sx + 5.2f, sy + 1.3f, ap.z_time + 1.7f, std::max(3, octaves_main - 1)) - 0.5f;

        // Level-2 domain warp blended with radial advection
        float w_scale = ap.warp_amp * 2.1f;
        float wx = noise.fbm(streak_coord_x + w_scale * qx + 1.7f,
                             streak_coord_y + w_scale * qy + 9.2f,
                             ap.z_time * 1.2f, std::max(3, octaves_main - 1)) - 0.5f;
        float wy = noise.fbm(streak_coord_x + w_scale * qx + 8.3f,
                             streak_coord_y + w_scale * qy + 2.8f,
                             ap.z_time * 1.2f + 2.3f, std::max(3, octaves_main - 1)) - 0.5f;

        float f = noise.fbm(sx + w_scale * wx + radial_mod,
                            sy + w_scale * wy - radial_mod,
                            ap.z_time * 0.8f, octaves_main);

        float ridge = noise.ridged(sx * 1.45f + w_scale * 1.15f * wx,
                                   sy * 1.45f + w_scale * 1.15f * wy,
                                   ap.z_time * 1.3f, std::max(3, octaves_main - 1));

        // Gentle radial falloff + breathing core energy
        float radial_env = 1.08f - 0.36f * std::clamp(r * 0.82f, 0.0f, 1.0f);
        float d = std::clamp((f - 0.14f) * 1.38f * radial_env + 0.18f * ap.bass * (1.0f - std::min(1.0f, r)), 0.0f, 1.35f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = std::pow(ridge, 2.6f) * (0.55f + 0.75f * ap.high + 0.45f * ap.mid) * d;
        out.depth    = std::clamp(0.5f + 0.9f * (qx + wy), 0.0f, 1.0f);

    } else if (id.motif == MotifFamily::Vortex) {
        // Spiral accretion curl turbulence pulling inward around the audio core
        float twist = 2.6f / (r + 0.38f) + ap.swirl_t * 0.7f + 0.6f * ap.bass;
        float ct = std::cos(twist);
        float st = std::sin(twist);
        float sx = (px * ct - py * st) * id.scale_factor * 1.05f;
        float sy = (px * st + py * ct) * id.scale_factor * 1.05f;

        float qx = noise.fbm(sx, sy, ap.z_time, std::max(3, octaves_main - 1)) - 0.5f;
        float qy = noise.fbm(sx + 4.1f, sy + 7.3f, ap.z_time + 1.4f, std::max(3, octaves_main - 1)) - 0.5f;

        float w_scale = ap.warp_amp * 1.9f;
        float f = noise.fbm(sx + w_scale * qx + radial_mod,
                            sy + w_scale * qy, ap.z_time, octaves_main);
        float ridge = noise.ridged(sx * 1.35f + w_scale * qy,
                                   sy * 1.35f - w_scale * qx, ap.z_time * 1.4f, std::max(3, octaves_main - 1));

        // Dark central eye with glowing accretion ring
        float ring_env = std::exp(-std::pow((r - (0.34f + 0.08f * ap.bass)) / 0.58f, 2.0f));
        float eye_mask = std::clamp(r / 0.16f, 0.15f, 1.0f);
        float d = std::clamp((f * 1.25f) * (0.45f + 0.75f * ring_env) * eye_mask, 0.0f, 1.35f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = std::pow(ridge, 2.2f) * (0.6f + 0.8f * ap.mid) * (0.35f + 0.85f * ring_env);
        out.depth    = std::clamp(0.5f + qx - qy, 0.0f, 1.0f);

    } else if (id.motif == MotifFamily::Caustics) {
        // Abyssal refracted light filaments & deep interference waves
        float rx = (px * cos_r - py * sin_r) * id.scale_factor * 1.25f;
        float ry = (px * sin_r + py * cos_r) * id.scale_factor * 1.25f;

        float wx = noise.fbm(rx * 0.7f, ry * 0.7f, ap.z_time * 0.9f, 3) - 0.5f;
        float wy = noise.fbm(rx * 0.7f + 6.4f, ry * 0.7f + 2.1f, ap.z_time * 0.9f + 1.9f, 3) - 0.5f;

        float c1 = noise.ridged(rx + ap.warp_amp * 1.5f * wx + ap.flow_t * 0.35f,
                                ry + ap.warp_amp * 1.5f * wy, ap.z_time, octaves_main);
        float c2 = noise.ridged(rx * 1.4f - ap.warp_amp * 1.2f * wy - ap.flow_t * 0.25f + 3.7f,
                                ry * 1.4f + ap.warp_amp * 1.2f * wx + 8.1f, ap.z_time + 2.1f, std::max(3, octaves_main - 1));

        float interference = std::pow(c1 * c2, 1.15f) * 2.1f;
        float cloud = noise.fbm(rx * 0.5f + wx, ry * 0.5f + wy, ap.z_time * 0.5f, 4);
        float env = 1.05f - 0.32f * std::clamp(r * 0.85f, 0.0f, 1.0f);

        out.density  = std::clamp((cloud * 0.65f + interference * 0.55f) * env, 0.0f, 1.35f);
        out.filament = std::clamp(std::pow(c1 * c2, 1.8f) * (1.8f + 1.4f * ap.high + 0.8f * ap.bass), 0.0f, 1.2f);
        out.depth    = std::clamp(cloud, 0.0f, 1.0f);

    } else {
        // Aurora: sweeping harmonic atmospheric curtains over deep starlit obsidian
        float rx = px * cos_r - py * sin_r;
        float ry = px * sin_r + py * cos_r;
        float sx = rx * id.scale_factor * 0.85f;
        float sy = ry * id.scale_factor * 0.45f;

        float wave = std::sin(sx * 1.8f + ap.flow_t * 0.7f) * 0.35f +
                     std::cos(sx * 3.1f - ap.flow_t * 0.45f) * 0.18f * (0.6f + ap.mid);
        float fold = noise.fbm(sx * 1.1f, sy * 0.9f + wave, ap.z_time, octaves_main);
        float curtain = noise.ridged(sx * 1.8f + (fold - 0.5f) * ap.warp_amp * 2.2f,
                                     sy * 0.55f + wave, ap.z_time * 1.1f, octaves_main);

        float band_env = std::exp(-std::pow((ry + wave * 0.55f) / (0.48f + 0.18f * ap.bass), 2.0f));
        float d = std::clamp((0.35f * fold + 0.85f * curtain * band_env) * (0.85f + 0.35f * ap.mid), 0.0f, 1.35f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = std::pow(curtain, 2.4f) * band_env * (0.75f + 0.85f * ap.high);
        out.depth    = std::clamp(fold, 0.0f, 1.0f);
    }

    return out;
}

// Procedural multi-scale stardust field evaluated at full pixel resolution.
inline float eval_stardust(const NoiseField& noise, float x, float y, float high_energy, float time_sec) {
    float stars = 0.0f;

    // Layer 1: fine dense micro-dust (every pixel grid cell of size 14px)
    {
        constexpr float cell = 15.0f;
        int gx = static_cast<int>(std::floor(x / cell));
        int gy = static_cast<int>(std::floor(y / cell));
        float h = noise.hash21(gx, gy);
        if (h > 0.915f) {
            float sx = (gx + 0.15f + 0.70f * noise.hash21(gx + 19, gy - 7)) * cell;
            float sy = (gy + 0.15f + 0.70f * noise.hash21(gx - 13, gy + 31)) * cell;
            float dx = x - sx;
            float dy = y - sy;
            float d2 = dx * dx + dy * dy;
            if (d2 < 3.2f) {
                float twinkle = 0.72f + 0.28f * std::sin(time_sec * 3.5f + h * 60.0f);
                float lum = (h - 0.915f) / 0.085f;
                stars += std::exp(-d2 * 1.45f) * lum * (0.48f + 0.42f * high_energy) * twinkle;
            }
        }
    }

    // Layer 2: occasional brighter pinprick stars with tiny halo (cell size 44px)
    {
        constexpr float cell = 46.0f;
        int gx = static_cast<int>(std::floor(x / cell));
        int gy = static_cast<int>(std::floor(y / cell));
        float h = noise.hash21(gx + 701, gy - 313);
        if (h > 0.945f) {
            float sx = (gx + 0.2f + 0.6f * noise.hash21(gx + 43, gy + 97)) * cell;
            float sy = (gy + 0.2f + 0.6f * noise.hash21(gx - 61, gy - 17)) * cell;
            float dx = x - sx;
            float dy = y - sy;
            float d2 = dx * dx + dy * dy;
            if (d2 < 14.0f) {
                float core = std::exp(-d2 * 1.2f);
                float halo = 0.22f * std::exp(-d2 * 0.22f);
                stars += (core + halo) * (0.65f + 0.45f * high_energy);
            }
        }
    }

    return stars;
}

}  // namespace shader_detail

// Render a full-bleed atmospheric frame directly into an RGBA8 buffer.
// Uses half-res bilinear evaluation for the soft volumetric cloud field + full-res
// stardust, micro-grain, and optional subtle vector monospace telemetry stamp.
inline void render_frame_rgba(std::vector<uint8_t>& out_rgba, int width, int height,
                              const TrackIdentity& id, const FrameState& frame,
                              const Config& cfg, int internal_threads = 1) {
    using namespace shader_detail;

    const NoiseField noise(id.seed);
    const AudioReactiveParams ap = extract_reactive(id, frame);

    const LinRGB c_abyss     = to_lin(id.palette.abyss);
    const LinRGB c_shadow    = to_lin(id.palette.shadow);
    const LinRGB c_midtone   = to_lin(id.palette.midtone);
    const LinRGB c_accent    = to_lin(id.palette.accent);
    const LinRGB c_highlight = to_lin(id.palette.highlight);

    // Evaluate smooth volumetric field on a half-res grid (2x faster per axis = 4x speedup,
    // visually identical for gaseous clouds, while stars & grain stay razor-crisp full-res).
    const int step = (cfg.mode == RenderMode::Video) ? 2 : 2;
    const int gw = (width + step - 1) / step + 1;
    const int gh = (height + step - 1) / step + 1;
    const int octaves = (cfg.mode == RenderMode::Video) ? 4 : 5;

    std::vector<FieldSample> grid(static_cast<size_t>(gw) * static_cast<size_t>(gh));
    const float inv_min_dim = 2.0f / static_cast<float>(std::min(width, height));
    const float half_w = width * 0.5f;
    const float half_h = height * 0.5f;

    auto eval_grid_rows = [&](int y0, int y1) {
        for (int gy = y0; gy < y1; ++gy) {
            float py = static_cast<float>(gy * step);
            float uy = (py - half_h) * inv_min_dim;
            FieldSample* row = grid.data() + static_cast<size_t>(gy) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                float px = static_cast<float>(gx * step);
                float ux = (px - half_w) * inv_min_dim;
                row[gx] = eval_world(noise, id, ap, ux, uy, octaves);
            }
        }
    };

    if (internal_threads > 1 && gh >= 16) {
        int nt = std::min(internal_threads, gh);
        std::vector<std::thread> pool;
        pool.reserve(nt);
        for (int t = 0; t < nt; ++t) {
            int y0 = (gh * t) / nt;
            int y1 = (gh * (t + 1)) / nt;
            pool.emplace_back(eval_grid_rows, y0, y1);
        }
        for (auto& th : pool) th.join();
    } else {
        eval_grid_rows(0, gh);
    }

    // Composite full-res RGBA8: bilinear sample volumetric grid + full-res stardust + filmic tone map + dither.
    out_rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    const float inv_step = 1.0f / static_cast<float>(step);

    auto shade_rows = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            float fy = static_cast<float>(y) * inv_step;
            int gy0 = std::min(gh - 2, static_cast<int>(fy));
            float ty = fy - static_cast<float>(gy0);
            const FieldSample* r0 = grid.data() + static_cast<size_t>(gy0) * static_cast<size_t>(gw);
            const FieldSample* r1 = r0 + gw;

            uint8_t* dst = out_rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 4;
            float uy = (static_cast<float>(y) - half_h) * inv_min_dim;
            float uy2 = uy * uy;

            for (int x = 0; x < width; ++x) {
                float fx = static_cast<float>(x) * inv_step;
                int gx0 = std::min(gw - 2, static_cast<int>(fx));
                float tx = fx - static_cast<float>(gx0);

                const FieldSample& s00 = r0[gx0];
                const FieldSample& s10 = r0[gx0 + 1];
                const FieldSample& s01 = r1[gx0];
                const FieldSample& s11 = r1[gx0 + 1];

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;

                float density  = s00.density  * w00 + s10.density  * w10 + s01.density  * w01 + s11.density  * w11;
                float filament = s00.filament * w00 + s10.filament * w10 + s01.filament * w01 + s11.filament * w11;
                float depth    = s00.depth    * w00 + s10.depth    * w10 + s01.depth    * w01 + s11.depth    * w11;

                // Map density through 5-stop painterly color ramp
                LinRGB col;
                float d = std::clamp(density, 0.0f, 1.25f);
                if (d < 0.30f) {
                    col = lerp_rgb(c_abyss, c_shadow, d / 0.30f);
                } else if (d < 0.64f) {
                    col = lerp_rgb(c_shadow, c_midtone, (d - 0.30f) / 0.34f);
                } else if (d < 0.96f) {
                    col = lerp_rgb(c_midtone, c_accent, (d - 0.64f) / 0.32f);
                } else {
                    col = lerp_rgb(c_accent, c_highlight, (d - 0.96f) / 0.29f);
                }

                // Subtle secondary depth tint & glowing ridged filaments
                col = lerp_rgb(col, c_shadow * 0.85f, (1.0f - depth) * 0.22f);
                col = col + c_accent * (filament * 0.34f) + c_highlight * (filament * filament * 0.22f);

                // Gentle dark vignette toward corners
                float ux = (static_cast<float>(x) - half_w) * inv_min_dim;
                float vig = 1.0f - 0.22f * std::clamp((ux * ux + uy2) * 0.45f, 0.0f, 1.0f);
                col = col * vig;

                // Crisp full-res stardust overlay
                float star = eval_stardust(noise, static_cast<float>(x), static_cast<float>(y),
                                           ap.high, frame.time_sec);
                if (star > 1e-4f) {
                    col = col + c_highlight * (star * 0.85f) + c_accent * (star * 0.25f);
                }

                // Subtle organic film grain / anti-banding dither
                float grain = (noise.hash21(x, y) - 0.5f) * 0.014f;

                float r_out = linear_to_srgb(filmic(col.r)) + grain;
                float g_out = linear_to_srgb(filmic(col.g)) + grain;
                float b_out = linear_to_srgb(filmic(col.b)) + grain;

                dst[x * 4 + 0] = static_cast<uint8_t>(std::clamp(static_cast<int>(r_out * 255.0f + 0.5f), 0, 255));
                dst[x * 4 + 1] = static_cast<uint8_t>(std::clamp(static_cast<int>(g_out * 255.0f + 0.5f), 0, 255));
                dst[x * 4 + 2] = static_cast<uint8_t>(std::clamp(static_cast<int>(b_out * 255.0f + 0.5f), 0, 255));
                dst[x * 4 + 3] = 255;
            }
        }
    };

    if (internal_threads > 1 && height >= 32) {
        int nt = std::min(internal_threads, height);
        std::vector<std::thread> pool;
        pool.reserve(nt);
        for (int t = 0; t < nt; ++t) {
            int y0 = (height * t) / nt;
            int y1 = (height * (t + 1)) / nt;
            pool.emplace_back(shade_rows, y0, y1);
        }
        for (auto& th : pool) th.join();
    } else {
        shade_rows(0, height);
    }

    // Optional minimal corner telemetry stamp (--stamp)
    if (cfg.show_stamp) {
        Canvas overlay(width, height);
        overlay.import_rgba8(out_rgba);

        const float unit = static_cast<float>(std::min(width, height));
        const float margin = unit * 0.055f;
        const float font_h = std::max(8.0f, unit * 0.014f);
        const float stroke = std::max(1.0f, font_h * 0.12f);

        std::ostringstream left;
        left << static_cast<int>(std::lround(id.bpm)) << " BPM // "
             << seed_short_hex(id.seed) << " // "
             << std::fixed << std::setprecision(1) << (id.centroid_hz / 1000.0f) << "KHZ";

        overlay.draw_mono_text({margin, static_cast<float>(height) - margin - font_h},
                               left.str(), font_h, stroke, id.palette.stamp, false);

        std::string right = (cfg.mode == RenderMode::Video)
                                ? (std::string("COVERIO // ") + format_timecode(frame.time_sec))
                                : std::string("COVERIO // WAUVIO");

        overlay.draw_mono_text({static_cast<float>(width) - margin, static_cast<float>(height) - margin - font_h},
                               right, font_h, stroke, id.palette.stamp, true);

        overlay.export_rgba8(out_rgba);
    }
}

}  // namespace coverio

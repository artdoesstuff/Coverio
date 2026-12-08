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
inline void build_visual_grammar(TrackIdentity& id, int motif_override = -1, float hue_override = -1.0f) {
    PRNG rng(id.seed);

    if (motif_override >= 0 && motif_override < kNumWorlds) {
        id.motif = static_cast<MotifFamily>(motif_override);
    } else {
        id.motif = static_cast<MotifFamily>(rng.range_int(0, kNumWorlds - 1));
    }

    id.base_rotation = rng.range(0.0f, static_cast<float>(kTwoPi));
    id.scale_factor  = 1.85f + 1.35f * id.norm_tempo + rng.range(-0.20f, 0.20f);
    id.warp_strength = 1.25f + 0.95f * (0.6f * id.norm_energy + 0.4f * id.norm_flatness);
    id.focal_offset  = {rng.range(-0.16f, 0.16f), rng.range(-0.14f, 0.14f)};

    // Full-spectrum deterministic hue: calibrated centroid anchor + seed & flatness spread
    // so tracks in the same genre still get distinct, intentional color identities.
    float hue = 125.0f;
    if (hue_override >= 0.0f) {
        hue = std::fmod(hue_override, 360.0f);
        if (hue < 0.0f) hue += 360.0f;
    } else {
        float centroid_hue = 18.0f + id.norm_centroid * 315.0f;
        float seed_spread  = rng.range(-62.0f, 62.0f);
        float flat_shift   = (id.norm_flatness - 0.4f) * 38.0f;
        hue = std::fmod(centroid_hue + seed_spread + flat_shift + 720.0f, 360.0f);
    }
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

    } else if (id.motif == MotifFamily::Aurora) {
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

    } else if (id.motif == MotifFamily::Eclipse) {
        // Dark planetary core ringed by a blazing turbulent solar corona & flares
        float disc_r = 0.34f + 0.035f * ap.bass;
        float corona_turb = noise.fbm(std::cos(theta) * 2.4f + ap.z_time * 0.4f,
                                      std::sin(theta) * 2.4f - ap.z_time * 0.3f,
                                      r * 2.2f - ap.flow_t * 0.8f, octaves_main);
        float flare = noise.ridged(std::cos(theta) * 4.2f + corona_turb * 1.4f,
                                   std::sin(theta) * 4.2f - corona_turb * 1.4f,
                                   r * 1.8f - ap.flow_t, std::max(3, octaves_main - 1));
        float dist_out = std::max(0.0f, r - disc_r);
        float corona_env = std::exp(-dist_out * (3.1f - 0.8f * ap.bass));
        float rim = std::exp(-std::pow((r - disc_r) / 0.035f, 2.0f));
        float occ = std::clamp((r - (disc_r - 0.025f)) / 0.035f, 0.0f, 1.0f);
        float bg_haze = noise.fbm(px * 1.8f, py * 1.8f, ap.z_time * 0.5f, 3) * 0.22f;

        float d = (bg_haze + corona_env * (0.55f + 0.85f * corona_turb) + rim * 0.65f) * occ;
        out.density  = std::clamp(std::pow(std::max(0.0f, d), ap.contrast), 0.0f, 1.35f);
        out.filament = (flare * corona_env * (0.75f + 0.65f * ap.high) + rim * (0.75f + 0.5f * ap.bass)) * occ;
        out.depth    = corona_turb;

    } else if (id.motif == MotifFamily::Supernova) {
        // Explosive shockwave shell with anisotropic outward ejecta tendrils
        float shell_r = 0.46f + 0.08f * ap.bass + radial_mod * 1.6f;
        float radial_smooth = r / (r + 0.14f);
        float ang_x = std::cos(theta) * 3.8f * radial_smooth;
        float ang_y = std::sin(theta) * 3.8f * radial_smooth;
        float ejecta = noise.ridged(ang_x + px * 1.4f, ang_y + py * 1.4f,
                                    r * 2.0f - ap.flow_t * 1.1f, octaves_main);
        float smoke  = noise.fbm(px * id.scale_factor + ejecta * 0.9f,
                                 py * id.scale_factor - ejecta * 0.9f, ap.z_time, std::max(3, octaves_main - 1));
        float shell_env = std::exp(-std::pow((r - shell_r) / (0.18f + 0.06f * ap.mid), 2.0f));
        float core_glow = std::exp(-r * r * 14.0f) * (0.65f + 0.40f * ap.bass);
        float d = std::clamp(core_glow + shell_env * (0.22f + 0.78f * smoke * ejecta * 1.6f), 0.0f, 1.15f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = std::pow(ejecta, 2.6f) * (shell_env * 0.95f + core_glow * 0.45f) * (0.6f + 0.65f * ap.high);
        out.depth    = smoke;

    } else if (id.motif == MotifFamily::Topography) {
        // Fluid-warped luminous iso-contour terrain lines over dark obsidian valleys
        float rx = (px * cos_r - py * sin_r) * id.scale_factor * 0.78f;
        float ry = (px * sin_r + py * cos_r) * id.scale_factor * 0.78f;
        float wx = noise.fbm(rx, ry, ap.z_time * 0.6f, 3) - 0.5f;
        float wy = noise.fbm(rx + 4.3f, ry + 7.1f, ap.z_time * 0.6f + 1.5f, 3) - 0.5f;
        float elev = noise.fbm(rx + ap.warp_amp * 1.25f * wx,
                               ry + ap.warp_amp * 1.25f * wy, ap.z_time * 0.5f, octaves_main);
        float bands = 9.0f + 5.0f * id.norm_tempo;
        float phase = elev * bands + ap.flow_t * 0.4f;
        float frac = phase - std::floor(phase);
        float line = std::exp(-std::pow((frac - 0.5f) * 10.5f, 2.0f));
        float valley = std::pow(std::clamp(elev, 0.0f, 1.0f), 1.45f);
        float env = 1.06f - 0.30f * std::clamp(r * 0.85f, 0.0f, 1.0f);

        out.density  = std::clamp((valley * 0.68f + line * (0.48f + 0.35f * ap.mid)) * env, 0.0f, 1.35f);
        out.filament = line * (0.55f + 0.75f * ap.high + 0.35f * valley) * env;
        out.depth    = valley;

    } else if (id.motif == MotifFamily::Cellular) {
        // Organic Voronoi cosmic web / bioluminescent cracked membrane
        float rx = (px * cos_r - py * sin_r) * (2.6f + 1.4f * id.norm_tempo);
        float ry = (px * sin_r + py * cos_r) * (2.6f + 1.4f * id.norm_tempo);
        float wx = noise.fbm(rx * 0.45f, ry * 0.45f, ap.z_time * 0.7f, 3) - 0.5f;
        float wy = noise.fbm(rx * 0.45f + 5.7f, ry * 0.45f + 2.3f, ap.z_time * 0.7f + 1.1f, 3) - 0.5f;
        auto [f1, edge1] = noise.voronoi(rx + wx * ap.warp_amp * 1.15f,
                                         ry + wy * ap.warp_amp * 1.15f, ap.z_time * 1.3f);
        auto [f2, edge2] = noise.voronoi(rx * 1.85f - wy * 0.9f + 3.1f,
                                         ry * 1.85f + wx * 0.9f - 4.7f, ap.z_time * 1.7f + 2.0f);
        float mist = noise.fbm(rx * 0.35f, ry * 0.35f, ap.z_time * 0.5f, 3);
        float web = std::clamp(edge1 * 0.85f + edge2 * 0.45f, 0.0f, 1.2f);
        float env = 1.05f - 0.28f * std::clamp(r * 0.85f, 0.0f, 1.0f);

        out.density  = std::clamp((mist * 0.42f + (1.0f - f1) * 0.32f + web * 0.65f) * env, 0.0f, 1.35f);
        out.filament = std::pow(web, 1.35f) * (0.65f + 0.75f * ap.high + 0.40f * ap.bass) * env;
        out.depth    = 1.0f - f1;

    } else if (id.motif == MotifFamily::Horizon) {
        // Luminous atmospheric sky reflected in rippled dark obsidian liquid
        float hy = 0.06f + 0.05f * std::sin(id.base_rotation);
        float dy = uy - hy;
        bool is_water = (dy > 0.0f);
        float sy = is_water ? (hy - dy * 0.72f) : uy;
        float sx = ux;
        if (is_water) {
            float rip = std::sin(dy * 52.0f - ap.flow_t * 3.2f + noise.grad2(ux * 4.0f, dy * 12.0f) * 3.0f);
            sx += rip * (0.018f + 0.025f * dy) * (0.7f + 0.6f * ap.mid);
        }
        float clouds = noise.fbm(sx * id.scale_factor * 0.95f + ap.flow_t * 0.15f,
                                 sy * id.scale_factor * 1.45f, ap.z_time * 0.8f, octaves_main);
        float ridge  = noise.ridged(sx * id.scale_factor * 1.3f,
                                    sy * id.scale_factor * 1.9f, ap.z_time, std::max(3, octaves_main - 1));
        float horizon_glow = std::exp(-std::fabs(dy) * (4.6f - 1.2f * ap.bass));
        float water_atten = is_water ? (0.76f * std::exp(-dy * 0.75f)) : 1.0f;
        float d = (clouds * 0.58f + horizon_glow * (0.62f + 0.42f * clouds)) * water_atten;

        out.density  = std::clamp(std::pow(std::max(0.0f, d), ap.contrast), 0.0f, 1.35f);
        out.filament = (horizon_glow * (0.70f + 0.60f * ap.bass) + ridge * horizon_glow * 0.65f) * water_atten;
        out.depth    = clouds;

    } else if (id.motif == MotifFamily::Prism) {
        // Volumetric diagonal light shafts cutting through swirling dark mist
        float rx = px * cos_r - py * sin_r;
        float ry = px * sin_r + py * cos_r;
        float fan_x = rx / (1.35f + 0.45f * ry);
        float beam_freq = 11.0f + 7.0f * id.norm_tempo;
        float warp = noise.fbm(rx * 1.5f, ry * 1.5f, ap.z_time * 0.7f, 3) - 0.5f;
        float b1 = 0.5f + 0.5f * std::sin(fan_x * beam_freq + warp * 2.2f + ap.flow_t * 0.5f);
        float b2 = 0.5f + 0.5f * std::sin(fan_x * (beam_freq * 1.65f) - warp * 1.6f - ap.flow_t * 0.35f);
        float beams = (std::pow(b1, 3.2f) * 0.72f + std::pow(b2, 4.0f) * 0.48f) * std::exp(-std::fabs(rx) * 0.45f);
        float mist = noise.fbm(rx * 1.9f + warp * 1.7f, ry * 1.1f - ap.flow_t * 0.25f, ap.z_time, octaves_main);
        float caustic_shaft = noise.ridged(fan_x * 4.5f + warp * 1.1f, ry * 0.6f, ap.z_time * 1.1f, 3);
        float d = std::clamp(mist * 0.42f + beams * (0.48f + 0.72f * mist) * (0.82f + 0.35f * ap.bass), 0.0f, 1.20f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = beams * (0.45f + 0.65f * caustic_shaft) * (0.65f + 0.65f * ap.high + 0.30f * ap.mid);
        out.depth    = mist;

    } else if (id.motif == MotifFamily::Ripples) {
        // Multi-source concentric liquid standing-wave interference
        float k_wave = 14.0f + 10.0f * id.norm_tempo;
        float wsum = 0.0f;
        for (int i = 0; i < 4; ++i) {
            float a = id.base_rotation + static_cast<float>(kTwoPi * i / 4.0) + 0.35f * std::sin(i * 2.7f);
            float dist_c = 0.36f + 0.14f * ((i % 2 == 0) ? 1.0f : -1.0f);
            float sx = px - std::cos(a) * dist_c;
            float sy = py - std::sin(a) * dist_c;
            float dr = std::sqrt(sx * sx + sy * sy);
            float att = std::exp(-dr * 0.95f);
            wsum += std::sin(dr * k_wave - ap.flow_t * 2.6f + ap.radial_harmonics[i] * 2.0f) * att;
        }
        float drift = noise.fbm(px * 2.2f, py * 2.2f, ap.z_time * 0.7f, 4);
        float wave_norm = std::clamp(0.5f + 0.28f * wsum + (drift - 0.5f) * 0.45f, 0.0f, 1.25f);
        float crest = std::pow(std::clamp(wsum * 0.45f + 0.2f, 0.0f, 1.0f), 2.2f);
        float env = 1.08f - 0.34f * std::clamp(r * 0.85f, 0.0f, 1.0f);

        out.density  = std::clamp(std::pow(wave_norm * env, ap.contrast), 0.0f, 1.35f);
        out.filament = crest * (0.65f + 0.75f * ap.high + 0.45f * ap.bass) * env;
        out.depth    = drift;

    } else if (id.motif == MotifFamily::Ember) {
        // Rising convective thermal smoke plumes & incandescent updrafts
        float sx = px * id.scale_factor * 1.15f;
        float sy = py * id.scale_factor * 0.85f + ap.flow_t * 0.95f;  // Upward rise (y increases downward)
        float curl_x = noise.fbm(sx * 0.9f, sy * 0.9f, ap.z_time * 0.8f, 3) - 0.5f;
        float curl_y = noise.fbm(sx * 0.9f + 4.7f, sy * 0.9f - 2.9f, ap.z_time * 0.8f + 1.3f, 3) - 0.5f;
        float plume = noise.fbm(sx + curl_x * ap.warp_amp * 1.9f,
                                sy + curl_y * ap.warp_amp * 1.4f, ap.z_time, octaves_main);
        float tongues = noise.ridged(sx * 1.5f + curl_x * 2.2f,
                                     sy * 1.1f + curl_y * 1.2f, ap.z_time * 1.2f, std::max(3, octaves_main - 1));
        // Stronger heat base near bottom fading softly toward upper void
        float vertical_heat = std::clamp(0.45f + 0.55f * (uy + 0.65f), 0.12f, 1.18f);
        float d = std::clamp(plume * vertical_heat * (0.95f + 0.35f * ap.bass), 0.0f, 1.35f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = std::pow(tongues, 2.3f) * vertical_heat * (0.65f + 0.75f * ap.mid + 0.45f * ap.high);
        out.depth    = plume;

    } else if (id.motif == MotifFamily::Fractal) {
        // Smooth Julia-set orbit-trap filigree suspended in atmospheric nebula haze
        float rot_x = (px * cos_r - py * sin_r) * 1.32f;
        float rot_y = (px * sin_r + py * cos_r) * 1.32f;
        // Deterministic c along the dendrite/spiral boundary of the Mandelbrot cardioid
        float c_ang = id.base_rotation + ap.z_time * 0.25f;
        float cr = -0.745f + 0.11f * std::cos(c_ang) + 0.025f * ap.bass;
        float ci =  0.186f + 0.11f * std::sin(c_ang) + 0.025f * ap.mid;

        float zx = rot_x;
        float zy = rot_y;
        float min_trap = 1e9f;
        float iter_smooth = 0.0f;
        constexpr int kMaxIter = 28;
        for (int it = 0; it < kMaxIter; ++it) {
            float zx2 = zx * zx;
            float zy2 = zy * zy;
            float m2 = zx2 + zy2;
            min_trap = std::min(min_trap, std::fabs(std::sqrt(m2) - 0.65f));
            if (m2 > 16.0f) {
                iter_smooth = static_cast<float>(it) - std::log2(std::max(1.0f, std::log2(m2) * 0.5f));
                break;
            }
            zy = 2.0f * zx * zy + ci;
            zx = zx2 - zy2 + cr;
            iter_smooth = static_cast<float>(it + 1);
        }
        float frac_d = std::clamp(iter_smooth / static_cast<float>(kMaxIter), 0.0f, 1.0f);
        float trap_glow = std::exp(-min_trap * 7.5f);
        float haze = noise.fbm(px * 2.0f, py * 2.0f, ap.z_time * 0.6f, 3);
        float d = std::clamp(haze * 0.30f + std::pow(frac_d, 0.72f) * 0.78f + trap_glow * 0.32f, 0.0f, 1.35f);

        out.density  = std::pow(d, ap.contrast);
        out.filament = trap_glow * (0.60f + 0.70f * ap.high) * (0.4f + 0.7f * frac_d);
        out.depth    = haze;

    } else {
        // Singularity: gravitationally lensed dark event horizon & tilted accretion disk
        float eh_r = 0.23f + 0.025f * ap.bass;
        // Gravitational lensing deflection around event horizon
        float lens = (r > eh_r * 0.5f) ? (1.0f + (eh_r * eh_r * 1.45f) / (r * r + 0.025f)) : 1.0f;
        float rx = (px * cos_r - py * sin_r);
        float ry = (px * sin_r + py * cos_r);
        // Tilted accretion plane (compressed vertically) + lensed upper/lower halo
        float disk_y = ry * 3.8f;
        float disk_r = std::sqrt(rx * rx + disk_y * disk_y);
        float disk_ang = std::atan2(disk_y, rx) + 2.4f / (disk_r + 0.25f) - ap.flow_t * 1.1f;
        float disk_noise = noise.ridged(std::cos(disk_ang) * 2.5f + disk_r * 3.0f,
                                        std::sin(disk_ang) * 2.5f, ap.z_time, std::max(3, octaves_main - 1));
        float disk_band = std::exp(-std::pow((disk_r - 0.52f) / 0.24f, 2.0f)) * std::exp(-std::fabs(ry) * 4.5f);

        // Lensed photon ring & bent background mist
        float photon_ring = std::exp(-std::pow((r - (eh_r * 1.14f)) / 0.032f, 2.0f));
        float lensed_halo = std::exp(-std::pow((r - (eh_r * 1.55f)) / 0.26f, 2.0f)) *
                            noise.fbm(rx * lens * 1.8f, ry * lens * 1.8f, ap.z_time * 0.7f, 4);
        float eh_mask = std::clamp((r - (eh_r - 0.015f)) / 0.028f, 0.0f, 1.0f);

        float d = (disk_band * (0.65f + 0.85f * disk_noise) + lensed_halo * 0.72f + photon_ring * 0.90f) * eh_mask;
        out.density  = std::clamp(std::pow(std::max(0.0f, d), ap.contrast), 0.0f, 1.35f);
        out.filament = (photon_ring * (0.90f + 0.55f * ap.bass) + disk_band * disk_noise * (0.75f + 0.65f * ap.high)) * eh_mask;
        out.depth    = disk_noise;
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

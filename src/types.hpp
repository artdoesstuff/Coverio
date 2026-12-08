#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace coverio {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr int kNumBands = 48;
constexpr int kMacroBins = 16;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    Vec2 operator+(const Vec2& o) const { return {x + o.x, y + o.y}; }
    Vec2 operator-(const Vec2& o) const { return {x - o.x, y - o.y}; }
    Vec2 operator*(float s) const { return {x * s, y * s}; }
};

struct Color {
    float r = 0.0f;  // sRGB [0, 1]
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    Color with_alpha(float alpha) const {
        return {r, g, b, std::clamp(alpha, 0.0f, 1.0f)};
    }

    static Color from_hex(uint32_t hex, float alpha = 1.0f) {
        return {
            static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
            static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
            static_cast<float>(hex & 0xFF) / 255.0f,
            alpha
        };
    }
};

inline float srgb_to_linear(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float linear_to_srgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

// Convert OKLCH (L in [0,1], C >= 0, H in degrees [0,360)) to gamut-clamped sRGB.
inline Color oklch_to_srgb(float L, float C, float H_deg, float alpha = 1.0f) {
    auto eval_linear = [&](float chroma) -> std::array<float, 3> {
        float h_rad = H_deg * static_cast<float>(kPi / 180.0);
        float a = chroma * std::cos(h_rad);
        float b = chroma * std::sin(h_rad);

        float l_ = L + 0.3963377774f * a + 0.2158037573f * b;
        float m_ = L - 0.1055613458f * a - 0.0638541728f * b;
        float s_ = L - 0.0894841775f * a - 1.2914855480f * b;

        float l = l_ * l_ * l_;
        float m = m_ * m_ * m_;
        float s = s_ * s_ * s_;

        return {
            +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
            -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
            -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s
        };
    };

    auto in_gamut = [](const std::array<float, 3>& rgb) {
        return rgb[0] >= 0.0f && rgb[0] <= 1.0f &&
               rgb[1] >= 0.0f && rgb[1] <= 1.0f &&
               rgb[2] >= 0.0f && rgb[2] <= 1.0f;
    };

    auto lin = eval_linear(C);
    if (!in_gamut(lin)) {
        float lo = 0.0f;
        float hi = C;
        for (int i = 0; i < 16; ++i) {
            float mid = 0.5f * (lo + hi);
            if (in_gamut(eval_linear(mid))) lo = mid;
            else hi = mid;
        }
        lin = eval_linear(lo);
    }

    return {
        linear_to_srgb(lin[0]),
        linear_to_srgb(lin[1]),
        linear_to_srgb(lin[2]),
        alpha
    };
}

constexpr int kNumWorlds = 14;

// 14 atmospheric shader worlds driven by domain-warped fBm, curl turbulence, Voronoi, and optics.
enum class MotifFamily : int {
    Nebula      = 0,   // Turbulent domain-warped cosmic dust + radial stellar wind
    Vortex      = 1,   // Spiral accretion curl turbulence + harmonic plasma arms
    Caustics    = 2,   // Abyssal refracted light filaments + deep volumetric interference
    Aurora      = 3,   // Sweeping harmonic light curtains folded over starlit obsidian
    Eclipse     = 4,   // Dark planetary core ringed by turbulent solar corona & flares
    Supernova   = 5,   // Explosive shockwave shell with anisotropic ejecta tendrils
    Topography  = 6,   // Fluid-warped luminous iso-contour terrain ridges
    Cellular    = 7,   // Organic Voronoi cosmic web / bioluminescent cracked membrane
    Horizon     = 8,   // Luminous atmospheric sky mirrored in rippled dark liquid
    Prism       = 9,   // Volumetric diagonal light shafts cutting through swirling mist
    Ripples     = 10,  // Multi-source concentric liquid standing-wave interference
    Ember       = 11,  // Rising convective thermal smoke plumes & glowing updrafts
    Fractal     = 12,  // Smooth Julia orbit-trap filigree suspended in atmospheric haze
    Singularity = 13   // Gravitationally lensed dark event horizon & tilted accretion disk
};

inline const char* motif_name(MotifFamily m) {
    switch (m) {
        case MotifFamily::Nebula:      return "NEBULA";
        case MotifFamily::Vortex:      return "VORTEX";
        case MotifFamily::Caustics:    return "CAUSTICS";
        case MotifFamily::Aurora:      return "AURORA";
        case MotifFamily::Eclipse:     return "ECLIPSE";
        case MotifFamily::Supernova:   return "SUPERNOVA";
        case MotifFamily::Topography:  return "TOPOGRAPHY";
        case MotifFamily::Cellular:    return "CELLULAR";
        case MotifFamily::Horizon:     return "HORIZON";
        case MotifFamily::Prism:       return "PRISM";
        case MotifFamily::Ripples:     return "RIPPLES";
        case MotifFamily::Ember:       return "EMBER";
        case MotifFamily::Fractal:     return "FRACTAL";
        case MotifFamily::Singularity: return "SINGULARITY";
    }
    return "UNKNOWN";
}

// Rich 5-stop filmic OKLCH ramp with cool/shifted abyssal shadows & luminous core.
struct Palette {
    Color abyss;       // Deep shadow void (#080B10 tinted)
    Color shadow;      // Muted deep cloud shadow (hue shifted -28 deg)
    Color midtone;     // Rich atmospheric body (primary centroid hue)
    Color accent;      // Luminous filament ridge (OKLCH L=0.66..0.75)
    Color highlight;   // Hot specular core / starlight (#EAECEF tinted)
    Color stamp;       // Subtle telemetry text color
};

struct TrackIdentity {
    uint64_t seed = 0;
    float duration_sec = 0.0f;
    int sample_rate = 44100;

    // Raw DSP metrics
    float bpm = 120.0f;
    float global_rms = 0.1f;
    float peak_amp = 0.5f;
    float crest_factor = 4.0f;
    float centroid_hz = 1800.0f;
    float flatness = 0.2f;

    // Normalized [0, 1] control signals
    float norm_tempo = 0.5f;
    float norm_energy = 0.5f;
    float norm_centroid = 0.5f;
    float norm_flatness = 0.2f;
    float norm_dynamics = 0.5f;

    // Macro envelopes
    std::array<float, kMacroBins> macro_rms{};
    std::array<float, kNumBands> mean_bands{};
    std::array<float, kNumBands> peak_bands{};

    // Deterministic visual grammar choices
    MotifFamily motif = MotifFamily::Nebula;
    float base_rotation = 0.0f;
    float base_hue_deg = 125.0f;
    float scale_factor = 2.4f;
    float warp_strength = 1.6f;
    Vec2 focal_offset{0.0f, 0.0f};
    Palette palette;
};

struct FrameState {
    float time_sec = 0.0f;
    float progress = 0.0f;
    float rms = 0.0f;
    float onset = 0.0f;
    float centroid = 0.5f;
    float flatness = 0.2f;
    std::array<float, kNumBands> bands{};
    std::vector<std::array<float, kNumBands>> history;
};

enum class RenderMode {
    Cover,
    Video
};

struct Config {
    std::string input_path;
    std::string output_path;
    RenderMode mode = RenderMode::Cover;
    int width = 3000;
    int height = 3000;
    int fps = 60;
    int threads = 0;         // 0 = hardware_concurrency
    int motif_override = -1; // -1 = deterministic from seed
    float hue_override = -1.0f; // < 0 = deterministic from audio
    bool show_stamp = false; // Off by default for pure full-bleed atmospheric artwork
    bool perceptual_hash = false;
};

}  // namespace coverio

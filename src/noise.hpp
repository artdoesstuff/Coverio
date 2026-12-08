#pragma once

#include "types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

namespace coverio {

// Fast, deterministic, zero-dependency 2D/3D procedural noise & domain-warping toolkit
// seeded directly from the track's 64-bit audio hash.
class NoiseField {
public:
    explicit NoiseField(uint64_t seed) : seed_(seed) {
        // Build deterministic 256-entry permutation table via SplitMix64.
        std::array<uint8_t, 256> base{};
        for (int i = 0; i < 256; ++i) base[i] = static_cast<uint8_t>(i);
        uint64_t s = seed ^ 0x9E3779B97F4A7C15ULL;
        for (int i = 255; i > 0; --i) {
            s += 0x9E3779B97F4A7C15ULL;
            uint64_t z = (s ^ (s >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            z ^= (z >> 31);
            int j = static_cast<int>(z % static_cast<uint64_t>(i + 1));
            std::swap(base[i], base[j]);
        }
        for (int i = 0; i < 512; ++i) {
            perm_[i] = base[i & 255];
        }
    }

    // Smooth 2D gradient noise in [-1, 1].
    inline float grad2(float x, float y) const {
        int xi = fast_floor(x);
        int yi = fast_floor(y);
        float xf = x - static_cast<float>(xi);
        float yf = y - static_cast<float>(yi);

        int X = xi & 255;
        int Y = yi & 255;

        float u = fade(xf);
        float v = fade(yf);

        int aa = perm_[perm_[X] + Y];
        int ab = perm_[perm_[X] + Y + 1];
        int ba = perm_[perm_[X + 1] + Y];
        int bb = perm_[perm_[X + 1] + Y + 1];

        float x1 = lerp(dot_grad2(aa, xf, yf), dot_grad2(ba, xf - 1.0f, yf), u);
        float x2 = lerp(dot_grad2(ab, xf, yf - 1.0f), dot_grad2(bb, xf - 1.0f, yf - 1.0f), u);
        return lerp(x1, x2, v);
    }

    // Smooth 3D gradient noise in [-1, 1] (used for seamless time evolution in Video Mode).
    inline float grad3(float x, float y, float z) const {
        int xi = fast_floor(x);
        int yi = fast_floor(y);
        int zi = fast_floor(z);
        float xf = x - static_cast<float>(xi);
        float yf = y - static_cast<float>(yi);
        float zf = z - static_cast<float>(zi);

        int X = xi & 255;
        int Y = yi & 255;
        int Z = zi & 255;

        float u = fade(xf);
        float v = fade(yf);
        float w = fade(zf);

        int A  = perm_[X] + Y;
        int AA = perm_[A] + Z;
        int AB = perm_[A + 1] + Z;
        int B  = perm_[X + 1] + Y;
        int BA = perm_[B] + Z;
        int BB = perm_[B + 1] + Z;

        float x1 = lerp(dot_grad3(perm_[AA], xf, yf, zf),
                        dot_grad3(perm_[BA], xf - 1.0f, yf, zf), u);
        float x2 = lerp(dot_grad3(perm_[AB], xf, yf - 1.0f, zf),
                        dot_grad3(perm_[BB], xf - 1.0f, yf - 1.0f, zf), u);
        float y1 = lerp(x1, x2, v);

        float x3 = lerp(dot_grad3(perm_[AA + 1], xf, yf, zf - 1.0f),
                        dot_grad3(perm_[BA + 1], xf - 1.0f, yf, zf - 1.0f), u);
        float x4 = lerp(dot_grad3(perm_[AB + 1], xf, yf - 1.0f, zf - 1.0f),
                        dot_grad3(perm_[BB + 1], xf - 1.0f, yf - 1.0f, zf - 1.0f), u);
        float y2 = lerp(x3, x4, v);

        return lerp(y1, y2, w);
    }

    // Rotated-octave 2D/3D Fractal Brownian Motion in [0, 1].
    inline float fbm(float x, float y, float z, int octaves = 5, float gain = 0.52f) const {
        float sum = 0.0f;
        float amp = 0.5f;
        float norm = 0.0f;
        // 37-degree octave rotation eliminates axis-aligned grid artifacts.
        constexpr float c = 0.80f;
        constexpr float s = 0.60f;
        for (int i = 0; i < octaves; ++i) {
            float n = (z == 0.0f) ? grad2(x, y) : grad3(x, y, z);
            sum += amp * (0.5f + 0.5f * n);
            norm += amp;
            float nx = (c * x - s * y) * 2.02f;
            float ny = (s * x + c * y) * 2.02f;
            x = nx + 17.3f;
            y = ny - 9.7f;
            z = z * 1.95f + 3.1f;
            amp *= gain;
        }
        return (norm > 0.0f) ? (sum / norm) : 0.5f;
    }

    // Ridged multifractal noise in [0, 1] for glowing nebula filaments & caustics.
    inline float ridged(float x, float y, float z, int octaves = 4) const {
        float sum = 0.0f;
        float amp = 0.5f;
        float weight = 1.0f;
        float norm = 0.0f;
        constexpr float c = 0.80f;
        constexpr float s = 0.60f;
        for (int i = 0; i < octaves; ++i) {
            float n = (z == 0.0f) ? grad2(x, y) : grad3(x, y, z);
            float signal = 1.0f - std::fabs(n);
            signal = signal * signal * weight;
            weight = std::clamp(signal * 1.8f, 0.15f, 1.0f);
            sum += signal * amp;
            norm += amp;
            float nx = (c * x - s * y) * 2.05f;
            float ny = (s * x + c * y) * 2.05f;
            x = nx + 11.4f;
            y = ny + 23.8f;
            z = z * 1.95f + 5.7f;
            amp *= 0.50f;
        }
        return (norm > 0.0f) ? std::clamp(sum / norm, 0.0f, 1.0f) : 0.0f;
    }

    // Fast 2D Voronoi / Worley cellular field returning {f1, edge_ridge} in [0, 1].
    // Smoothly animates cell points using z phase for Video Mode.
    inline std::pair<float, float> voronoi(float x, float y, float z) const {
        int ix = fast_floor(x);
        int iy = fast_floor(y);
        float fx = x - static_cast<float>(ix);
        float fy = y - static_cast<float>(iy);

        float d1 = 8.0f;
        float d2 = 8.0f;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                int cx = ix + dx;
                int cy = iy + dy;
                float h1 = hash21(cx, cy);
                float h2 = hash21(cx + 131, cy - 277);
                float px = static_cast<float>(dx) + 0.5f + 0.42f * std::sin(h1 * 6.283185f + z * 1.6f);
                float py = static_cast<float>(dy) + 0.5f + 0.42f * std::cos(h2 * 6.283185f - z * 1.3f);
                float rx = px - fx;
                float ry = py - fy;
                float d = std::sqrt(rx * rx + ry * ry);
                if (d < d1) {
                    d2 = d1;
                    d1 = d;
                } else if (d < d2) {
                    d2 = d;
                }
            }
        }
        float edge = std::exp(-(d2 - d1) * 9.5f);
        return {std::clamp(d1, 0.0f, 1.0f), std::clamp(edge, 0.0f, 1.0f)};
    }

    // Fast deterministic cell hash in [0, 1) for stardust & micro-grain.
    inline float hash21(int ix, int iy) const {
        uint64_t h = static_cast<uint64_t>(ix) * 374761393ULL +
                     static_cast<uint64_t>(iy) * 668265263ULL +
                     seed_ * 1442695040888963407ULL;
        h = (h ^ (h >> 13)) * 1274126177ULL;
        h ^= (h >> 16);
        return static_cast<float>(h & 0xFFFFFFULL) * (1.0f / 16777216.0f);
    }

private:
    uint64_t seed_;
    std::array<uint8_t, 512> perm_{};

    static inline int fast_floor(float x) {
        int i = static_cast<int>(x);
        return (x < static_cast<float>(i)) ? (i - 1) : i;
    }

    static inline float fade(float t) {
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }

    static inline float lerp(float a, float b, float t) {
        return a + (b - a) * t;
    }

    static inline float dot_grad2(int hash, float x, float y) {
        static constexpr float kGx[8] = {1.0f, -1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 0.0f, 0.0f};
        static constexpr float kGy[8] = {1.0f, 1.0f, -1.0f, -1.0f, 0.0f, 0.0f, 1.0f, -1.0f};
        int idx = hash & 7;
        return kGx[idx] * x + kGy[idx] * y;
    }

    static inline float dot_grad3(int hash, float x, float y, float z) {
        int h = hash & 15;
        float u = (h < 8) ? x : y;
        float v = (h < 4) ? y : ((h == 12 || h == 14) ? x : z);
        return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
    }
};

}  // namespace coverio

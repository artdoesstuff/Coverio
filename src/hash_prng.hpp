#pragma once

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace coverio {

// Fast, deterministic 64-bit FNV-1a hash.
inline uint64_t fnv1a_64(const void* data, size_t len, uint64_t basis = 14695981039346656037ULL) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint64_t h = basis;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(bytes[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

// Quantized PCM hash: downsamples PCM by stride and quantizes to int16 for stability.
inline uint64_t hash_pcm_64(const std::vector<float>& pcm, size_t target_samples = 8192) {
    if (pcm.empty()) return 0xC07E100000000001ULL;
    size_t stride = std::max<size_t>(1, pcm.size() / target_samples);
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < pcm.size(); i += stride) {
        float clamped = std::max(-1.0f, std::min(1.0f, pcm[i]));
        int16_t q = static_cast<int16_t>(std::lrint(clamped * 32767.0f));
        h = fnv1a_64(&q, sizeof(q), h);
    }
    // Mix total length to distinguish truncated vs full bounces.
    uint64_t n = static_cast<uint64_t>(pcm.size());
    h = fnv1a_64(&n, sizeof(n), h);
    return h;
}

inline uint64_t splitmix64_next(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

// Deterministic xoshiro256** seeded via SplitMix64.
class PRNG {
public:
    explicit PRNG(uint64_t seed) {
        uint64_t sm = seed;
        for (int i = 0; i < 4; ++i) {
            s_[i] = splitmix64_next(sm);
        }
    }

    uint64_t next_u64() {
        const uint64_t result = rotl(s_[1] * 5ULL, 7) * 9ULL;
        const uint64_t t = s_[1] << 17;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = rotl(s_[3], 45);
        return result;
    }

    // Uniform float in [0, 1)
    float next_f32() {
        return static_cast<float>((next_u64() >> 40) * (1.0 / 16777216.0));
    }

    float range(float lo, float hi) {
        return lo + (hi - lo) * next_f32();
    }

    int range_int(int lo, int hi_inclusive) {
        if (hi_inclusive <= lo) return lo;
        uint64_t span = static_cast<uint64_t>(hi_inclusive - lo + 1);
        return lo + static_cast<int>(next_u64() % span);
    }

private:
    uint64_t s_[4];

    static uint64_t rotl(uint64_t x, int k) {
        return (x << k) | (x >> (64 - k));
    }
};

inline std::string seed_short_hex(uint64_t seed) {
    std::ostringstream oss;
    oss << "0X" << std::uppercase << std::hex << std::setw(4) << std::setfill('0')
        << static_cast<uint32_t>((seed ^ (seed >> 32)) & 0xFFFFU);
    return oss.str();
}

}  // namespace coverio

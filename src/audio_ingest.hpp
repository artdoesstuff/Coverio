#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace coverio {

struct AudioBuffer {
    std::vector<float> samples;  // Mono 32-bit float PCM, normalized [-1, 1]
    int sample_rate = 44100;
    float original_duration_sec = 0.0f;
};

namespace detail {

inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
}

inline std::vector<float> resample_linear(const std::vector<float>& in, int src_sr, int dst_sr) {
    if (src_sr == dst_sr || in.empty()) return in;
    double ratio = static_cast<double>(dst_sr) / static_cast<double>(src_sr);
    size_t out_len = static_cast<size_t>(std::llround(in.size() * ratio));
    std::vector<float> out(out_len);
    for (size_t i = 0; i < out_len; ++i) {
        double src_pos = static_cast<double>(i) / ratio;
        size_t idx = static_cast<size_t>(src_pos);
        double frac = src_pos - static_cast<double>(idx);
        float a = in[std::min(idx, in.size() - 1)];
        float b = in[std::min(idx + 1, in.size() - 1)];
        out[i] = static_cast<float>(a + (b - a) * frac);
    }
    return out;
}

// Fast native RIFF/WAV decoder supporting PCM (16/24/32-bit) and IEEE float (32-bit).
inline bool try_decode_wav(const std::string& path, AudioBuffer& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;

    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)),
                              std::istreambuf_iterator<char>());
    if (data.size() < 44) return false;
    if (std::memcmp(data.data(), "RIFF", 4) != 0 ||
        std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    uint16_t audio_format = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint16_t bits_per_sample = 0;
    const uint8_t* pcm_ptr = nullptr;
    uint32_t pcm_size = 0;

    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const char* id = reinterpret_cast<const char*>(data.data() + pos);
        uint32_t chunk_size = read_le32(data.data() + pos + 4);
        pos += 8;
        if (pos + chunk_size > data.size()) {
            chunk_size = static_cast<uint32_t>(data.size() - pos);
        }

        if (std::memcmp(id, "fmt ", 4) == 0 && chunk_size >= 16) {
            audio_format = read_le16(data.data() + pos + 0);
            channels = read_le16(data.data() + pos + 2);
            sample_rate = read_le32(data.data() + pos + 4);
            bits_per_sample = read_le16(data.data() + pos + 14);
            if (audio_format == 0xFFFE && chunk_size >= 40) {
                // WAVE_FORMAT_EXTENSIBLE: subformat GUID first 2 bytes hold real format tag.
                audio_format = read_le16(data.data() + pos + 24);
            }
        } else if (std::memcmp(id, "data", 4) == 0) {
            pcm_ptr = data.data() + pos;
            pcm_size = chunk_size;
        }

        pos += chunk_size + (chunk_size & 1U);
    }

    if (!pcm_ptr || channels == 0 || sample_rate == 0) return false;
    if (audio_format != 1 && audio_format != 3) return false;

    const size_t bytes_per_sample = bits_per_sample / 8;
    if (bytes_per_sample == 0) return false;
    const size_t frame_bytes = bytes_per_sample * channels;
    const size_t num_frames = pcm_size / frame_bytes;
    if (num_frames == 0) return false;

    std::vector<float> mono(num_frames, 0.0f);
    for (size_t i = 0; i < num_frames; ++i) {
        double sum = 0.0;
        for (uint16_t ch = 0; ch < channels; ++ch) {
            const uint8_t* s = pcm_ptr + i * frame_bytes + ch * bytes_per_sample;
            double v = 0.0;
            if (audio_format == 1 && bits_per_sample == 16) {
                int16_t iv = static_cast<int16_t>(read_le16(s));
                v = static_cast<double>(iv) / 32768.0;
            } else if (audio_format == 1 && bits_per_sample == 24) {
                int32_t iv = static_cast<int32_t>(s[0]) |
                             (static_cast<int32_t>(s[1]) << 8) |
                             (static_cast<int32_t>(s[2]) << 16);
                if (iv & 0x800000) iv |= ~0xFFFFFF;
                v = static_cast<double>(iv) / 8388608.0;
            } else if (audio_format == 1 && bits_per_sample == 32) {
                int32_t iv = static_cast<int32_t>(read_le32(s));
                v = static_cast<double>(iv) / 2147483648.0;
            } else if (audio_format == 3 && bits_per_sample == 32) {
                float fv = 0.0f;
                std::memcpy(&fv, s, sizeof(float));
                v = static_cast<double>(fv);
            } else {
                return false;
            }
            sum += v;
        }
        mono[i] = static_cast<float>(sum / static_cast<double>(channels));
    }

    out.original_duration_sec = static_cast<float>(num_frames) / static_cast<float>(sample_rate);
    out.sample_rate = 44100;
    out.samples = resample_linear(mono, static_cast<int>(sample_rate), 44100);
    return true;
}

// Fallback decoder using ffmpeg for MP3, FLAC, OGG, M4A, Opus, etc.
inline bool decode_via_ffmpeg(const std::string& path, AudioBuffer& out) {
    std::string cmd = "ffmpeg -v error -i " + shell_quote(path) +
                      " -f f32le -acodec pcm_f32le -ac 1 -ar 44100 -";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) return false;

    std::vector<float> buf;
    float chunk[4096];
    while (true) {
        size_t n = std::fread(chunk, sizeof(float), 4096, pipe);
        if (n > 0) {
            buf.insert(buf.end(), chunk, chunk + n);
        }
        if (n < 4096) break;
    }
    int status = pclose(pipe);
    if (status != 0 || buf.empty()) return false;

    out.sample_rate = 44100;
    out.original_duration_sec = static_cast<float>(buf.size()) / 44100.0f;
    out.samples = std::move(buf);
    return true;
}

}  // namespace detail

// Decode any supported audio file to mono 44.1 kHz float32 PCM.
inline AudioBuffer load_audio_mono(const std::string& path) {
    AudioBuffer buf;
    if (!detail::try_decode_wav(path, buf)) {
        if (!detail::decode_via_ffmpeg(path, buf)) {
            throw std::runtime_error("Failed to decode audio file: " + path +
                                     " (tried native WAV and ffmpeg fallback)");
        }
    }
    return buf;
}

// Return a silence-trimmed view (copy) for deterministic hashing and global DSP stats.
inline std::vector<float> trim_silence(const std::vector<float>& pcm, float threshold = 1e-3f) {
    if (pcm.empty()) return {};
    size_t start = 0;
    while (start < pcm.size() && std::fabs(pcm[start]) < threshold) {
        ++start;
    }
    if (start >= pcm.size()) {
        return pcm;  // Entire signal is below threshold; keep as-is.
    }
    size_t end = pcm.size();
    while (end > start && std::fabs(pcm[end - 1]) < threshold) {
        --end;
    }
    return std::vector<float>(pcm.begin() + static_cast<std::ptrdiff_t>(start),
                              pcm.begin() + static_cast<std::ptrdiff_t>(end));
}

}  // namespace coverio

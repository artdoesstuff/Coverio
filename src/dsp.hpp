#pragma once

#include "hash_prng.hpp"
#include "types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numeric>
#include <vector>

namespace coverio {

namespace dsp_detail {

// In-place radix-2 Cooley-Tukey FFT (N must be a power of 2).
inline void fft_radix2(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    size_t j = 0;
    for (size_t i = 1; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -kTwoPi / static_cast<double>(len);
        std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k) {
                auto u = a[i + k];
                auto v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

struct BandBinRange {
    int lo = 1;
    int hi = 2;
};

inline std::array<BandBinRange, kNumBands> build_log_bands(int fft_size, int sample_rate) {
    std::array<BandBinRange, kNumBands> ranges{};
    const double f_min = 32.0;
    const double f_max = std::min(16000.0, sample_rate * 0.48);
    const double log_min = std::log(f_min);
    const double log_max = std::log(f_max);
    const double bin_hz = static_cast<double>(sample_rate) / static_cast<double>(fft_size);
    const int max_bin = fft_size / 2;

    for (int b = 0; b < kNumBands; ++b) {
        double t0 = static_cast<double>(b) / static_cast<double>(kNumBands);
        double t1 = static_cast<double>(b + 1) / static_cast<double>(kNumBands);
        double f0 = std::exp(log_min + (log_max - log_min) * t0);
        double f1 = std::exp(log_min + (log_max - log_min) * t1);
        int b0 = std::clamp(static_cast<int>(std::floor(f0 / bin_hz)), 1, max_bin - 1);
        int b1 = std::clamp(static_cast<int>(std::ceil(f1 / bin_hz)), b0 + 1, max_bin);
        ranges[b] = {b0, b1};
    }
    return ranges;
}

// Weighted onset autocorrelation for tempo estimation in [70, 185] BPM.
inline float estimate_bpm(const std::vector<float>& onset_flux, float hop_sec) {
    if (onset_flux.size() < 32 || hop_sec <= 0.0f) return 120.0f;

    // Normalize flux by subtracting local mean (half-wave rectified).
    std::vector<double> env(onset_flux.size(), 0.0);
    const int win = 8;
    for (size_t i = 0; i < onset_flux.size(); ++i) {
        double sum = 0.0;
        int cnt = 0;
        int lo = std::max(0, static_cast<int>(i) - win);
        int hi = std::min(static_cast<int>(onset_flux.size()) - 1, static_cast<int>(i) + win);
        for (int k = lo; k <= hi; ++k) {
            sum += onset_flux[k];
            ++cnt;
        }
        double mean = sum / std::max(1, cnt);
        env[i] = std::max(0.0, static_cast<double>(onset_flux[i]) - mean);
    }

    int min_lag = std::max(1, static_cast<int>(std::floor((60.0 / 185.0) / hop_sec)));
    int max_lag = std::min(static_cast<int>(env.size() / 2),
                           static_cast<int>(std::ceil((60.0 / 70.0) / hop_sec)));
    if (max_lag <= min_lag) return 120.0f;

    double best_score = -1.0;
    int best_lag = (min_lag + max_lag) / 2;

    for (int lag = min_lag; lag <= max_lag; ++lag) {
        double corr = 0.0;
        size_t limit = env.size() - static_cast<size_t>(lag);
        for (size_t i = 0; i < limit; ++i) {
            corr += env[i] * env[i + static_cast<size_t>(lag)];
        }
        corr /= static_cast<double>(std::max<size_t>(1, limit));

        // Mild Gaussian perceptual prior around 124 BPM to suppress half/double-time octave errors.
        double bpm_cand = 60.0 / (static_cast<double>(lag) * hop_sec);
        double log_dist = std::log2(bpm_cand / 124.0);
        double prior = std::exp(-0.5 * (log_dist / 0.55) * (log_dist / 0.55));
        double score = corr * (0.65 + 0.35 * prior);

        if (score > best_score) {
            best_score = score;
            best_lag = lag;
        }
    }

    if (best_score <= 1e-9) return 120.0f;
    float bpm = static_cast<float>(60.0 / (static_cast<double>(best_lag) * hop_sec));
    return std::clamp(bpm, 60.0f, 195.0f);
}

}  // namespace dsp_detail

struct AnalyzedTrack {
    TrackIdentity identity;
    FrameState cover_frame;
    std::vector<FrameState> video_frames;
};

// Perform single-pass DSP feature extraction over trimmed PCM (for TrackIdentity)
// and optional frame-aligned rolling FFT timeline (for Video Mode).
inline AnalyzedTrack analyze_audio(const std::vector<float>& raw_pcm,
                                   const std::vector<float>& trimmed_pcm,
                                   int sample_rate,
                                   const Config& cfg) {
    AnalyzedTrack result;
    TrackIdentity& id = result.identity;
    id.sample_rate = sample_rate;
    id.duration_sec = static_cast<float>(raw_pcm.size()) / static_cast<float>(sample_rate);

    constexpr int kFftSize = 2048;
    constexpr int kHopSize = 1024;  // 50% overlap
    const auto band_ranges = dsp_detail::build_log_bands(kFftSize, sample_rate);

    // Precompute Hann window.
    std::vector<double> hann(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
        hann[i] = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(kFftSize - 1)));
    }

    // 1. Global time-domain loudness & crest factor on trimmed PCM.
    double sq_sum = 0.0;
    float peak = 1e-6f;
    for (float s : trimmed_pcm) {
        sq_sum += static_cast<double>(s) * static_cast<double>(s);
        peak = std::max(peak, std::fabs(s));
    }
    id.global_rms = static_cast<float>(std::sqrt(sq_sum / std::max<size_t>(1, trimmed_pcm.size())));
    id.peak_amp = peak;
    id.crest_factor = peak / std::max(1e-5f, id.global_rms);

    // 16-bin macro RMS envelope across trimmed track.
    if (!trimmed_pcm.empty()) {
        size_t bin_len = std::max<size_t>(1, trimmed_pcm.size() / kMacroBins);
        float max_macro = 1e-5f;
        for (int b = 0; b < kMacroBins; ++b) {
            size_t s0 = static_cast<size_t>(b) * bin_len;
            size_t s1 = (b == kMacroBins - 1) ? trimmed_pcm.size() : std::min(trimmed_pcm.size(), s0 + bin_len);
            double acc = 0.0;
            for (size_t i = s0; i < s1; ++i) {
                acc += static_cast<double>(trimmed_pcm[i]) * static_cast<double>(trimmed_pcm[i]);
            }
            float r = static_cast<float>(std::sqrt(acc / std::max<size_t>(1, s1 - s0)));
            id.macro_rms[b] = r;
            max_macro = std::max(max_macro, r);
        }
        for (float& v : id.macro_rms) v = std::clamp(v / max_macro, 0.0f, 1.0f);
    }

    // 2. Windowed STFT pass over trimmed PCM for global spectral stats + BPM.
    const size_t n_frames = (trimmed_pcm.size() >= kFftSize)
                                ? ((trimmed_pcm.size() - kFftSize) / kHopSize + 1)
                                : 1;
    std::vector<std::complex<double>> fft_buf(kFftSize);
    std::vector<double> prev_mag(kFftSize / 2, 0.0);
    std::vector<float> onset_flux;
    onset_flux.reserve(n_frames);

    double centroid_acc = 0.0;
    double centroid_weight = 0.0;
    double flatness_acc = 0.0;
    std::array<double, kNumBands> band_sum{};
    std::array<float, kNumBands> band_peak{};
    std::vector<std::array<float, kNumBands>> all_stft_bands;
    all_stft_bands.reserve(n_frames);

    const double bin_hz = static_cast<double>(sample_rate) / static_cast<double>(kFftSize);

    for (size_t f = 0; f < n_frames; ++f) {
        size_t offset = f * kHopSize;
        for (int i = 0; i < kFftSize; ++i) {
            double s = (offset + i < trimmed_pcm.size()) ? static_cast<double>(trimmed_pcm[offset + i]) : 0.0;
            fft_buf[i] = {s * hann[i], 0.0};
        }
        dsp_detail::fft_radix2(fft_buf);

        double mag_sum = 0.0;
        double freq_mag_sum = 0.0;
        double log_mag_sum = 0.0;
        double flux = 0.0;
        const int half = kFftSize / 2;

        std::vector<double> mags(half, 0.0);
        for (int k = 1; k < half; ++k) {
            double m = std::abs(fft_buf[k]) / static_cast<double>(kFftSize);
            mags[k] = m;
            mag_sum += m;
            freq_mag_sum += (static_cast<double>(k) * bin_hz) * m;
            log_mag_sum += std::log(m + 1e-12);
            double diff = m - prev_mag[k];
            if (diff > 0.0) flux += diff;
            prev_mag[k] = m;
        }
        onset_flux.push_back(static_cast<float>(flux));

        if (mag_sum > 1e-8) {
            double c = freq_mag_sum / mag_sum;
            centroid_acc += c * mag_sum;
            centroid_weight += mag_sum;
            double geom = std::exp(log_mag_sum / static_cast<double>(half - 1));
            double arith = mag_sum / static_cast<double>(half - 1);
            flatness_acc += std::clamp(geom / std::max(1e-12, arith), 0.0, 1.0);
        }

        std::array<float, kNumBands> frame_bands{};
        for (int b = 0; b < kNumBands; ++b) {
            double bsum = 0.0;
            int cnt = 0;
            for (int k = band_ranges[b].lo; k < band_ranges[b].hi; ++k) {
                bsum += mags[k];
                ++cnt;
            }
            double avg = bsum / std::max(1, cnt);
            // Perceptual dB compression into [0, 1]
            double db = 20.0 * std::log10(avg + 1e-6);
            float norm = static_cast<float>(std::clamp((db + 72.0) / 56.0, 0.0, 1.0));
            frame_bands[b] = norm;
            band_sum[b] += norm;
            band_peak[b] = std::max(band_peak[b], norm);
        }
        all_stft_bands.push_back(frame_bands);
    }

    id.centroid_hz = (centroid_weight > 1e-9)
                         ? static_cast<float>(centroid_acc / centroid_weight)
                         : 1800.0f;
    id.flatness = static_cast<float>(flatness_acc / std::max<size_t>(1, n_frames));
    id.bpm = dsp_detail::estimate_bpm(onset_flux, static_cast<float>(kHopSize) / static_cast<float>(sample_rate));

    for (int b = 0; b < kNumBands; ++b) {
        id.mean_bands[b] = static_cast<float>(band_sum[b] / std::max<size_t>(1, n_frames));
        id.peak_bands[b] = band_peak[b];
    }

    // 3. Clamp and normalize each DSP metric into [0.0, 1.0] control signals.
    id.norm_tempo    = std::clamp((id.bpm - 70.0f) / 110.0f, 0.0f, 1.0f);
    id.norm_energy   = std::clamp((20.0f * std::log10(id.global_rms + 1e-5f) + 32.0f) / 26.0f, 0.0f, 1.0f);
    id.norm_centroid = std::clamp((std::log2(std::max(200.0f, id.centroid_hz)) - std::log2(900.0f)) /
                                      (std::log2(4200.0f) - std::log2(900.0f)),
                                  0.0f, 1.0f);
    id.norm_flatness = std::clamp(id.flatness * 2.2f, 0.0f, 1.0f);
    id.norm_dynamics = std::clamp((id.crest_factor - 2.0f) / 10.0f, 0.0f, 1.0f);

    // 4. Deterministic 64-bit seed (strict PCM hash or format-resilient perceptual feature hash).
    if (cfg.perceptual_hash) {
        std::array<uint8_t, kMacroBins + 6> feat{};
        for (int i = 0; i < kMacroBins; ++i) {
            feat[i] = static_cast<uint8_t>(std::lrint(id.macro_rms[i] * 255.0f));
        }
        feat[kMacroBins + 0] = static_cast<uint8_t>(std::lrint(id.norm_tempo * 255.0f));
        feat[kMacroBins + 1] = static_cast<uint8_t>(std::lrint(id.norm_energy * 255.0f));
        feat[kMacroBins + 2] = static_cast<uint8_t>(std::lrint(id.norm_centroid * 255.0f));
        feat[kMacroBins + 3] = static_cast<uint8_t>(std::lrint(id.norm_flatness * 255.0f));
        feat[kMacroBins + 4] = static_cast<uint8_t>(std::lrint(id.norm_dynamics * 255.0f));
        feat[kMacroBins + 5] = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(id.bpm), 0, 255));
        id.seed = fnv1a_64(feat.data(), feat.size());
    } else {
        id.seed = hash_pcm_64(trimmed_pcm);
    }

    // 5. Build Cover Mode snapshot FrameState (blending mean + peak bands for strong silhouette).
    result.cover_frame.time_sec = 0.0f;
    result.cover_frame.progress = 0.5f;
    result.cover_frame.rms = id.norm_energy;
    result.cover_frame.onset = 0.35f + 0.35f * id.norm_energy;
    result.cover_frame.centroid = id.norm_centroid;
    result.cover_frame.flatness = id.norm_flatness;
    for (int b = 0; b < kNumBands; ++b) {
        result.cover_frame.bands[b] = std::clamp(0.65f * id.mean_bands[b] + 0.35f * id.peak_bands[b], 0.0f, 1.0f);
    }
    // Sample 10 evenly spaced macro slices across the song for Topograph cover mode.
    constexpr int kCoverSlices = 10;
    result.cover_frame.history.resize(kCoverSlices);
    for (int s = 0; s < kCoverSlices; ++s) {
        size_t idx = (all_stft_bands.size() > 1)
                         ? (static_cast<size_t>(s) * (all_stft_bands.size() - 1) / (kCoverSlices - 1))
                         : 0;
        result.cover_frame.history[s] = all_stft_bands[idx];
    }

    // 6. If Video Mode, precompute smoothed frame-accurate live FFT timeline at cfg.fps.
    if (cfg.mode == RenderMode::Video) {
        const int total_frames = std::max(1, static_cast<int>(std::ceil(id.duration_sec * cfg.fps)));
        result.video_frames.resize(static_cast<size_t>(total_frames));

        std::array<float, kNumBands> smooth_bands{};
        float smooth_rms = 0.0f;
        float smooth_onset = 0.0f;
        float smooth_centroid = id.norm_centroid;
        float smooth_flatness = id.norm_flatness;
        std::array<float, kNumBands> prev_bands{};

        // Asymmetric attack/release coefficients scaled to FPS.
        const float dt = 1.0f / static_cast<float>(cfg.fps);
        const float attack_coeff = 1.0f - std::exp(-dt / 0.018f);   // ~18ms crisp attack
        const float release_coeff = 1.0f - std::exp(-dt / 0.165f);  // ~165ms smooth decay
        const float onset_decay = std::exp(-dt / 0.110f);

        constexpr int kHistLen = 10;
        std::vector<std::array<float, kNumBands>> rolling_hist(kHistLen, std::array<float, kNumBands>{});

        for (int f = 0; f < total_frames; ++f) {
            float t = static_cast<float>(f) / static_cast<float>(cfg.fps);
            size_t center = static_cast<size_t>(std::llround(t * sample_rate));
            size_t start = (center > kFftSize / 2) ? (center - kFftSize / 2) : 0;

            double frame_sq = 0.0;
            for (int i = 0; i < kFftSize; ++i) {
                double s = (start + i < raw_pcm.size()) ? static_cast<double>(raw_pcm[start + i]) : 0.0;
                frame_sq += s * s;
                fft_buf[i] = {s * hann[i], 0.0};
            }
            dsp_detail::fft_radix2(fft_buf);

            float inst_rms = static_cast<float>(std::sqrt(frame_sq / static_cast<double>(kFftSize)));
            float norm_rms = std::clamp((20.0f * std::log10(inst_rms + 1e-5f) + 36.0f) / 30.0f, 0.0f, 1.0f);
            float r_coeff = (norm_rms > smooth_rms) ? attack_coeff : release_coeff;
            smooth_rms += (norm_rms - smooth_rms) * r_coeff;

            const int half = kFftSize / 2;
            std::vector<double> mags(half, 0.0);
            double mag_sum = 0.0, freq_mag_sum = 0.0, log_mag_sum = 0.0;
            for (int k = 1; k < half; ++k) {
                double m = std::abs(fft_buf[k]) / static_cast<double>(kFftSize);
                mags[k] = m;
                mag_sum += m;
                freq_mag_sum += (static_cast<double>(k) * bin_hz) * m;
                log_mag_sum += std::log(m + 1e-12);
            }

            float inst_centroid = id.norm_centroid;
            float inst_flatness = id.norm_flatness;
            if (mag_sum > 1e-7) {
                float c_hz = static_cast<float>(freq_mag_sum / mag_sum);
                inst_centroid = std::clamp((std::log2(std::max(120.0f, c_hz)) - std::log2(300.0f)) /
                                               (std::log2(6500.0f) - std::log2(300.0f)),
                                           0.0f, 1.0f);
                double geom = std::exp(log_mag_sum / static_cast<double>(half - 1));
                double arith = mag_sum / static_cast<double>(half - 1);
                inst_flatness = std::clamp(static_cast<float>(geom / std::max(1e-12, arith)) * 2.2f, 0.0f, 1.0f);
            }
            smooth_centroid += (inst_centroid - smooth_centroid) * 0.15f;
            smooth_flatness += (inst_flatness - smooth_flatness) * 0.15f;

            float band_flux = 0.0f;
            for (int b = 0; b < kNumBands; ++b) {
                double bsum = 0.0;
                int cnt = 0;
                for (int k = band_ranges[b].lo; k < band_ranges[b].hi; ++k) {
                    bsum += mags[k];
                    ++cnt;
                }
                double avg = bsum / std::max(1, cnt);
                double db = 20.0 * std::log10(avg + 1e-6);
                float raw_val = static_cast<float>(std::clamp((db + 72.0) / 56.0, 0.0, 1.0));
                if (raw_val > prev_bands[b]) {
                    band_flux += (raw_val - prev_bands[b]);
                }
                prev_bands[b] = raw_val;

                float coeff = (raw_val > smooth_bands[b]) ? attack_coeff : release_coeff;
                smooth_bands[b] += (raw_val - smooth_bands[b]) * coeff;
            }

            float inst_onset = std::clamp(band_flux / 4.5f, 0.0f, 1.0f);
            smooth_onset = std::max(inst_onset, smooth_onset * onset_decay);

            // Push into rolling history every 2 frames (~33ms at 60fps) for smooth Topograph wave.
            if (f % 2 == 0) {
                for (int h = kHistLen - 1; h > 0; --h) {
                    rolling_hist[h] = rolling_hist[h - 1];
                }
                rolling_hist[0] = smooth_bands;
            }

            FrameState& fs = result.video_frames[static_cast<size_t>(f)];
            fs.time_sec = t;
            fs.progress = (total_frames > 1) ? static_cast<float>(f) / static_cast<float>(total_frames - 1) : 0.0f;
            fs.rms = smooth_rms;
            fs.onset = smooth_onset;
            fs.centroid = smooth_centroid;
            fs.flatness = smooth_flatness;
            fs.bands = smooth_bands;
            fs.history = rolling_hist;
        }
    }

    return result;
}

}  // namespace coverio

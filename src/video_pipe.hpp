#pragma once

#include "audio_ingest.hpp"
#include "grammar.hpp"
#include "types.hpp"

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace coverio {

// Multi-threaded stateless batch renderer that pipes raw RGBA8 frames into ffmpeg
// and muxes the original audio track cleanly into an H.264 MP4.
inline void render_video_mp4(const TrackIdentity& id,
                             const std::vector<FrameState>& frames,
                             const Config& cfg) {
    if (frames.empty()) {
        throw std::runtime_error("No video frames to render.");
    }

    std::string cmd = "ffmpeg -y -v error -f rawvideo -pix_fmt rgba -s " +
                      std::to_string(cfg.width) + "x" + std::to_string(cfg.height) +
                      " -r " + std::to_string(cfg.fps) +
                      " -i - -i " + detail::shell_quote(cfg.input_path) +
                      " -map 0:v:0 -map 1:a:0 -c:v libx264 -preset medium -crf 17"
                      " -pix_fmt yuv420p -c:a aac -b:a 192k -shortest -movflags +faststart " +
                      detail::shell_quote(cfg.output_path);

    FILE* pipe = popen(cmd.c_str(), "w");
    if (!pipe) {
        throw std::runtime_error("Failed to launch ffmpeg pipe. Is ffmpeg installed and in PATH?");
    }

    const unsigned int hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t num_threads = (cfg.threads > 0) ? static_cast<size_t>(cfg.threads) : static_cast<size_t>(hw);
    const size_t total = frames.size();
    const size_t batch_size = std::max<size_t>(1, num_threads * 2);
    const size_t frame_bytes = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height) * 4;

    std::vector<std::vector<uint8_t>> batch_rgba(batch_size);

    for (size_t base = 0; base < total; base += batch_size) {
        const size_t count = std::min(batch_size, total - base);

        std::vector<std::thread> workers;
        workers.reserve(std::min(num_threads, count));

        for (size_t t = 0; t < std::min(num_threads, count); ++t) {
            workers.emplace_back([&, t]() {
                for (size_t i = t; i < count; i += std::min(num_threads, count)) {
                    render_frame_rgba(batch_rgba[i], cfg.width, cfg.height, id, frames[base + i], cfg, 1);
                }
            });
        }
        for (auto& th : workers) th.join();

        for (size_t i = 0; i < count; ++i) {
            size_t written = std::fwrite(batch_rgba[i].data(), 1, frame_bytes, pipe);
            if (written != frame_bytes) {
                pclose(pipe);
                throw std::runtime_error("Broken pipe while writing video frames to ffmpeg.");
            }
        }

        int pct = static_cast<int>((100 * (base + count)) / total);
        std::cerr << "\r[coverio] Rendering video: " << (base + count) << "/" << total
                  << " frames (" << pct << "%)" << std::flush;
    }

    std::cerr << "\n";
    int status = pclose(pipe);
    if (status != 0) {
        throw std::runtime_error("ffmpeg exited with non-zero status: " + std::to_string(status));
    }
}

}  // namespace coverio

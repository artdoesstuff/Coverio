#include "audio_ingest.hpp"
#include "dsp.hpp"
#include "grammar.hpp"
#include "png_writer.hpp"
#include "types.hpp"
#include "video_pipe.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>

namespace {

void print_usage(const char* prog) {
    std::cout
        << "Coverio v0.2.0 (Wauvio Ecosystem) — Deterministic Audio-to-Visual Shader Engine\n\n"
        << "Usage:\n"
        << "  " << prog << " <input_audio> [options]\n\n"
        << "Options:\n"
        << "  --mode <cover|video>   Output mode (default: cover)\n"
        << "  --size <WxH>           Explicit pixel dimensions (default: 3000x3000 cover, 1280x720 video)\n"
        << "  --res <preset>         Preset: 480p, 720p, 1080p, cover (3000x3000), thumb (1080x1080)\n"
        << "  --fps <N>              Framerate for video mode (default: 60)\n"
        << "  --world <name>         Force world: nebula, vortex, caustics, aurora, eclipse,\n"
        << "                         supernova, topography, cellular, horizon, prism,\n"
        << "                         ripples, ember, fractal, singularity\n"
        << "  --motif <0..13>        Numeric alias for --world (0=Nebula..13=Singularity)\n"
        << "  --hue <0..360>         Override primary OKLCH hue in degrees\n"
        << "  --perceptual-hash      Seed from quantized DSP features instead of raw PCM\n"
        << "  --stamp                Show subtle corner technical telemetry stamp\n"
        << "  --threads <N>          Worker thread count (default: auto)\n"
        << "  -o, --output <path>    Output file path (.png for cover, .mp4 for video)\n"
        << "  -h, --help             Show this help message\n";
}

bool parse_size(const std::string& s, int& w, int& h) {
    auto x = s.find('x');
    if (x == std::string::npos) x = s.find('X');
    if (x == std::string::npos) return false;
    try {
        w = std::stoi(s.substr(0, x));
        h = std::stoi(s.substr(x + 1));
    } catch (...) {
        return false;
    }
    return w >= 64 && h >= 64 && w <= 8192 && h <= 8192;
}

bool apply_res_preset(const std::string& preset, int& w, int& h) {
    if (preset == "480p")  { w = 854;  h = 480;  return true; }
    if (preset == "720p")  { w = 1280; h = 720;  return true; }
    if (preset == "1080p") { w = 1920; h = 1080; return true; }
    if (preset == "cover") { w = 3000; h = 3000; return true; }
    if (preset == "thumb") { w = 1080; h = 1080; return true; }
    return false;
}

int parse_world_name(std::string name) {
    for (char& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (name == "nebula"      || name == "0")  return 0;
    if (name == "vortex"      || name == "1")  return 1;
    if (name == "caustics"    || name == "2")  return 2;
    if (name == "aurora"      || name == "3")  return 3;
    if (name == "eclipse"     || name == "4")  return 4;
    if (name == "supernova"   || name == "5")  return 5;
    if (name == "topography"  || name == "6")  return 6;
    if (name == "cellular"    || name == "7")  return 7;
    if (name == "horizon"     || name == "8")  return 8;
    if (name == "prism"       || name == "9")  return 9;
    if (name == "ripples"     || name == "10") return 10;
    if (name == "ember"       || name == "11") return 11;
    if (name == "fractal"     || name == "12") return 12;
    if (name == "singularity" || name == "13") return 13;
    return -1;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace coverio;

    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    Config cfg;
    bool size_set = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--mode" && i + 1 < argc) {
            std::string m = argv[++i];
            if (m == "cover") cfg.mode = RenderMode::Cover;
            else if (m == "video") cfg.mode = RenderMode::Video;
            else {
                std::cerr << "Error: unknown --mode '" << m << "' (expected cover or video)\n";
                return 1;
            }
        } else if (arg == "--size" && i + 1 < argc) {
            if (!parse_size(argv[++i], cfg.width, cfg.height)) {
                std::cerr << "Error: invalid --size (expected WxH between 64 and 8192)\n";
                return 1;
            }
            size_set = true;
        } else if (arg == "--res" && i + 1 < argc) {
            if (!apply_res_preset(argv[++i], cfg.width, cfg.height)) {
                std::cerr << "Error: unknown --res preset (use 480p, 720p, 1080p, cover, thumb)\n";
                return 1;
            }
            size_set = true;
        } else if (arg == "--fps" && i + 1 < argc) {
            cfg.fps = std::clamp(std::stoi(argv[++i]), 10, 120);
        } else if (arg == "--world" && i + 1 < argc) {
            int w_id = parse_world_name(argv[++i]);
            if (w_id < 0) {
                std::cerr << "Error: unknown --world (see --help for all 14 worlds)\n";
                return 1;
            }
            cfg.motif_override = w_id;
        } else if (arg == "--motif" && i + 1 < argc) {
            cfg.motif_override = std::stoi(argv[++i]);
        } else if (arg == "--hue" && i + 1 < argc) {
            cfg.hue_override = std::stof(argv[++i]);
        } else if (arg == "--threads" && i + 1 < argc) {
            cfg.threads = std::max(1, std::stoi(argv[++i]));
        } else if (arg == "--perceptual-hash") {
            cfg.perceptual_hash = true;
        } else if (arg == "--stamp") {
            cfg.show_stamp = true;
        } else if (arg == "--no-stamp") {
            cfg.show_stamp = false;
        } else if ((arg == "-o" || arg == "--output") && i + 1 < argc) {
            cfg.output_path = argv[++i];
        } else if (!arg.empty() && arg[0] != '-' && cfg.input_path.empty()) {
            cfg.input_path = arg;
        } else {
            std::cerr << "Error: unrecognized argument '" << arg << "'\n";
            return 1;
        }
    }

    if (cfg.input_path.empty()) {
        std::cerr << "Error: missing input audio path.\n";
        return 1;
    }

    if (!size_set) {
        if (cfg.mode == RenderMode::Video) {
            cfg.width = 1280;
            cfg.height = 720;
        } else {
            cfg.width = 3000;
            cfg.height = 3000;
        }
    }

    if (cfg.mode == RenderMode::Video) {
        cfg.width &= ~1;
        cfg.height &= ~1;
    }

    if (cfg.output_path.empty()) {
        cfg.output_path = (cfg.mode == RenderMode::Video) ? "coverio_show.mp4" : "coverio_cover.png";
    }

    try {
        std::cerr << "[coverio] Loading audio: " << cfg.input_path << "\n";
        AudioBuffer audio = load_audio_mono(cfg.input_path);
        std::vector<float> trimmed = trim_silence(audio.samples);

        std::cerr << "[coverio] Running DSP extraction (" << std::fixed << std::setprecision(2)
                  << audio.original_duration_sec << "s @ " << audio.sample_rate << " Hz)...\n";
        AnalyzedTrack analyzed = analyze_audio(audio.samples, trimmed, audio.sample_rate, cfg);
        build_visual_grammar(analyzed.identity, cfg.motif_override, cfg.hue_override);

        const auto& id = analyzed.identity;
        std::cerr << "[coverio] Seed: " << seed_short_hex(id.seed)
                  << " | World: " << motif_name(id.motif)
                  << " | Hue: " << std::lround(id.base_hue_deg) << " deg"
                  << " | BPM: " << std::lround(id.bpm)
                  << " | Centroid: " << std::fixed << std::setprecision(1) << (id.centroid_hz / 1000.0f) << " kHz"
                  << " | Crest: " << std::setprecision(2) << id.crest_factor << "\n";

        if (cfg.mode == RenderMode::Cover) {
            int nt = (cfg.threads > 0) ? cfg.threads : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
            std::cerr << "[coverio] Rendering " << cfg.width << "x" << cfg.height
                      << " atmospheric cover (" << nt << " threads)...\n";
            std::vector<uint8_t> rgba;
            render_frame_rgba(rgba, cfg.width, cfg.height, id, analyzed.cover_frame, cfg, nt);
            if (!PngWriter::write_rgba(cfg.output_path, cfg.width, cfg.height, rgba)) {
                std::cerr << "Error: failed to write PNG to " << cfg.output_path << "\n";
                return 1;
            }
            std::cerr << "[coverio] Saved cover: " << cfg.output_path << "\n";
        } else {
            std::cerr << "[coverio] Rendering " << cfg.width << "x" << cfg.height
                      << " @ " << cfg.fps << "fps procedural video...\n";
            render_video_mp4(id, analyzed.video_frames, cfg);
            std::cerr << "[coverio] Saved video: " << cfg.output_path << "\n";
        }
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }

    return 0;
}

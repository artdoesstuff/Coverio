# Coverio

**Part of the Wauvio ecosystem** — a zero-dependency C++20 deterministic album cover & live-FFT procedural video generator.

Same audio in, exact same dark-mode artwork out, with zero manual tweaking.

## Architecture

1. **Ingest & Seed (`src/audio_ingest.hpp`, `src/hash_prng.hpp`)**
   - Native RIFF/WAV decoder (16/24/32-bit PCM & 32-bit IEEE float) with automatic `ffmpeg` pipe fallback for MP3, FLAC, OGG, and M4A.
   - Trims leading/trailing silence and computes a deterministic 64-bit FNV-1a hash (or `--perceptual-hash` for lossy-format stability) to seed `SplitMix64` / `xoshiro256**`.
2. **DSP Feature Extraction (`src/dsp.hpp`)**
   - Self-contained radix-2 Cooley-Tukey FFT (2048-sample Hann window, 50% overlap), 48 log-spaced frequency bands, weighted onset autocorrelation BPM, spectral centroid, spectral flatness, and crest factor.
   - In Video Mode, precomputes a smoothed frame-accurate timeline with fast-attack / slow-release envelopes so every frame is stateless and parallelizable.
3. **Visual Grammar (`src/grammar.hpp`)**
   - Strictly enforces dark-mode guardrails: obsidian canvas (`#0A0B0F`–`#12141A`), slate structure (`#2B3144`), a single gamut-clamped OKLCH accent (`L = 0.64–0.74`) derived from spectral centroid, and crisp `#EAECEF` highlights.
   - Four curated deterministic motif families (`Interference`, `ModularGrid`, `Orbital`, `Topograph`) confined to the central 65% safe zone with 10% outer margins and an optional monospace telemetry stamp.
4. **Custom SDF Software Renderer (`src/renderer.hpp`, `src/png_writer.hpp`, `src/video_pipe.hpp`)**
   - Analytic signed-distance-field primitives (capsules, rings, arcs, Catmull-Rom curves, radial glow) blended in linear RGB with a built-in vector stroke monospace font.
   - Streams raw RGBA8 frames directly to `ffmpeg` across a thread pool for 480p / 720p / 1080p MP4 output with original audio muxed.

## Build

Requires a C++20 compiler (`g++` / `clang++`) and `zlib` (`-lz`). `ffmpeg` in `PATH` is used for video encoding and non-WAV audio decoding.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

## Usage

```bash
# 3000x3000 streaming album cover
./coverio track.wav --mode cover --res cover -o cover.png

# 1080x1080 thumbnail
./coverio track.wav --mode cover --res thumb -o thumb.png

# 1080p 60fps procedural live-FFT video
./coverio track.wav --mode video --res 1080p --fps 60 -o show.mp4

# 720p 30fps preview with forced motif (0..3) and perceptual hashing
./coverio track.mp3 --mode video --res 720p --fps 30 --motif 2 --perceptual-hash -o show_720p.mp4
```

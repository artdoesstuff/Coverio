# Coverio

**Part of the Wauvio ecosystem** — a zero-dependency C++20 deterministic audio-to-visual procedural shader engine for album covers and live-FFT videos.

Same audio in, exact same atmospheric dark-mode artwork out, with zero manual tweaking.

## Architecture

1. **Ingest & Seed (`src/audio_ingest.hpp`, `src/hash_prng.hpp`)**
   - Native RIFF/WAV decoder (16/24/32-bit PCM & 32-bit IEEE float) with automatic `ffmpeg` pipe fallback for MP3, FLAC, OGG, and M4A.
   - Trims leading/trailing silence and computes a deterministic 64-bit FNV-1a hash (or `--perceptual-hash` for lossy-format stability) to seed `SplitMix64` / `xoshiro256**` and the procedural noise permutation table.
2. **DSP Feature Extraction (`src/dsp.hpp`)**
   - Self-contained radix-2 Cooley-Tukey FFT (2048-sample Hann window, 50% overlap), 48 log-spaced frequency bands, weighted onset autocorrelation BPM, spectral centroid, spectral flatness, and crest factor.
   - In Video Mode, precomputes a smoothed frame-accurate timeline with fast-attack / slow-release envelopes so every frame is stateless and parallelizable.
3. **Atmospheric Shader Engine (`src/noise.hpp`, `src/grammar.hpp`)**
   - Multi-octave rotated fBm, 2-stage domain warping, ridged multifractal filaments, radial advection, multi-layer procedural stardust, ACES filmic tone mapping, and anti-banding dither.
   - Fourteen deterministic atmospheric worlds (`nebula`, `vortex`, `caustics`, `aurora`, `eclipse`, `supernova`, `topography`, `cellular`, `horizon`, `prism`, `ripples`, `ember`, `fractal`, `singularity`) colored by a painterly 5-stop hue-shifted OKLCH ramp derived from spectral centroid + audio hash.
4. **Output Pipeline (`src/png_writer.hpp`, `src/video_pipe.hpp`, `src/renderer.hpp`)**
   - Multithreaded CPU rendering for `3000×3000` PNG covers (via system `zlib`) and `480p` / `720p` / `1080p` MP4 procedural shows piped directly into `ffmpeg` with original audio muxed.

## Build

Requires a C++20 compiler (`g++` / `clang++`) and `zlib` (`-lz`). `ffmpeg` in `PATH` is used for video encoding and non-WAV audio decoding.

```bash
# Quick build with Make
make

# Or with CMake
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

## Usage

```bash
# Full-bleed 3000x3000 album cover
./coverio track.wav --mode cover --res cover -o cover.png

# 1080x1080 thumbnail with subtle corner telemetry stamp
./coverio track.wav --mode cover --res thumb --stamp -o thumb.png

# 1080p 60fps procedural live-FFT video
./coverio track.wav --mode video --res 1080p --fps 60 -o show.mp4

# Force a specific world and/or OKLCH hue (0..360 deg)
./coverio track.mp3 --mode cover --res thumb --world nebula --hue 125 -o nebula.png
```

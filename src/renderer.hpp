#pragma once

#include "types.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace coverio {

// Zero-dependency analytic SDF 2D software renderer with linear-space alpha blending
// and a built-in stroke-based vector monospace font.
class Canvas {
public:
    Canvas(int w, int h)
        : width_(w), height_(h), lin_rgb_(static_cast<size_t>(w) * static_cast<size_t>(h) * 3, 0.0f) {}

    int width() const { return width_; }
    int height() const { return height_; }

    // Fill obsidian radial vignette background (never pure #000000).
    void clear_obsidian(const Color& inner, const Color& outer) {
        const float ir = srgb_to_linear(inner.r);
        const float ig = srgb_to_linear(inner.g);
        const float ib = srgb_to_linear(inner.b);
        const float or_ = srgb_to_linear(outer.r);
        const float og = srgb_to_linear(outer.g);
        const float ob = srgb_to_linear(outer.b);

        const float cx = width_ * 0.5f;
        const float cy = height_ * 0.5f;
        const float inv_r = 1.0f / std::sqrt(cx * cx + cy * cy);

        for (int y = 0; y < height_; ++y) {
            float dy = (y + 0.5f - cy) * inv_r;
            float dy2 = dy * dy;
            float* row = lin_rgb_.data() + static_cast<size_t>(y) * static_cast<size_t>(width_) * 3;
            for (int x = 0; x < width_; ++x) {
                float dx = (x + 0.5f - cx) * inv_r;
                float d = std::min(1.0f, std::sqrt(dx * dx + dy2));
                float t = d * d;
                row[x * 3 + 0] = ir + (or_ - ir) * t;
                row[x * 3 + 1] = ig + (og - ig) * t;
                row[x * 3 + 2] = ib + (ob - ib) * t;
            }
        }
    }

    // Soft additive-ish radial glow for subtle accent depth.
    void draw_radial_glow(Vec2 center, float radius, const Color& col) {
        if (radius <= 0.5f || col.a <= 1e-4f) return;
        const float sr = srgb_to_linear(col.r);
        const float sg = srgb_to_linear(col.g);
        const float sb = srgb_to_linear(col.b);

        int x0 = std::max(0, static_cast<int>(std::floor(center.x - radius)));
        int x1 = std::min(width_ - 1, static_cast<int>(std::ceil(center.x + radius)));
        int y0 = std::max(0, static_cast<int>(std::floor(center.y - radius)));
        int y1 = std::min(height_ - 1, static_cast<int>(std::ceil(center.y + radius)));
        const float inv_r2 = 1.0f / (radius * radius);

        for (int y = y0; y <= y1; ++y) {
            float dy = (y + 0.5f) - center.y;
            for (int x = x0; x <= x1; ++x) {
                float dx = (x + 0.5f) - center.x;
                float u = (dx * dx + dy * dy) * inv_r2;
                if (u >= 1.0f) continue;
                float falloff = (1.0f - u);
                float a = col.a * falloff * falloff * falloff;
                blend_pixel_linear(x, y, sr, sg, sb, a);
            }
        }
    }

    // Anti-aliased line segment with rounded caps (exact capsule SDF).
    void draw_capsule(Vec2 a, Vec2 b, float thickness, const Color& col) {
        if (thickness <= 0.05f || col.a <= 1e-4f) return;
        const float half_w = thickness * 0.5f;
        const float pad = half_w + 1.5f;
        int x0 = std::max(0, static_cast<int>(std::floor(std::min(a.x, b.x) - pad)));
        int x1 = std::min(width_ - 1, static_cast<int>(std::ceil(std::max(a.x, b.x) + pad)));
        int y0 = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y) - pad)));
        int y1 = std::min(height_ - 1, static_cast<int>(std::ceil(std::max(a.y, b.y) + pad)));

        const float bax = b.x - a.x;
        const float bay = b.y - a.y;
        const float ba_dot = bax * bax + bay * bay;
        const float inv_ba = (ba_dot > 1e-6f) ? (1.0f / ba_dot) : 0.0f;

        const float sr = srgb_to_linear(col.r);
        const float sg = srgb_to_linear(col.g);
        const float sb = srgb_to_linear(col.b);

        for (int y = y0; y <= y1; ++y) {
            float py = (y + 0.5f) - a.y;
            for (int x = x0; x <= x1; ++x) {
                float px = (x + 0.5f) - a.x;
                float h = (ba_dot > 1e-6f) ? std::clamp((px * bax + py * bay) * inv_ba, 0.0f, 1.0f) : 0.0f;
                float dx = px - bax * h;
                float dy = py - bay * h;
                float dist = std::sqrt(dx * dx + dy * dy) - half_w;
                float cov = aa_coverage(dist);
                if (cov > 0.0f) {
                    blend_pixel_linear(x, y, sr, sg, sb, col.a * cov);
                }
            }
        }
    }

    // Anti-aliased filled circle.
    void draw_circle_filled(Vec2 c, float radius, const Color& col) {
        if (radius <= 0.1f || col.a <= 1e-4f) return;
        const float pad = radius + 1.5f;
        int x0 = std::max(0, static_cast<int>(std::floor(c.x - pad)));
        int x1 = std::min(width_ - 1, static_cast<int>(std::ceil(c.x + pad)));
        int y0 = std::max(0, static_cast<int>(std::floor(c.y - pad)));
        int y1 = std::min(height_ - 1, static_cast<int>(std::ceil(c.y + pad)));

        const float sr = srgb_to_linear(col.r);
        const float sg = srgb_to_linear(col.g);
        const float sb = srgb_to_linear(col.b);

        for (int y = y0; y <= y1; ++y) {
            float dy = (y + 0.5f) - c.y;
            for (int x = x0; x <= x1; ++x) {
                float dx = (x + 0.5f) - c.x;
                float dist = std::sqrt(dx * dx + dy * dy) - radius;
                float cov = aa_coverage(dist);
                if (cov > 0.0f) {
                    blend_pixel_linear(x, y, sr, sg, sb, col.a * cov);
                }
            }
        }
    }

    // Anti-aliased ring (circle outline).
    void draw_ring(Vec2 c, float radius, float thickness, const Color& col) {
        if (radius <= 0.1f || thickness <= 0.05f || col.a <= 1e-4f) return;
        const float half_w = thickness * 0.5f;
        const float outer_r = radius + half_w + 1.5f;
        const float inner_r = std::max(0.0f, radius - half_w - 1.5f);
        const float outer_r2 = outer_r * outer_r;
        const float inner_r2 = inner_r * inner_r;

        int x0 = std::max(0, static_cast<int>(std::floor(c.x - outer_r)));
        int x1 = std::min(width_ - 1, static_cast<int>(std::ceil(c.x + outer_r)));
        int y0 = std::max(0, static_cast<int>(std::floor(c.y - outer_r)));
        int y1 = std::min(height_ - 1, static_cast<int>(std::ceil(c.y + outer_r)));

        const float sr = srgb_to_linear(col.r);
        const float sg = srgb_to_linear(col.g);
        const float sb = srgb_to_linear(col.b);

        for (int y = y0; y <= y1; ++y) {
            float dy = (y + 0.5f) - c.y;
            float dy2 = dy * dy;
            for (int x = x0; x <= x1; ++x) {
                float dx = (x + 0.5f) - c.x;
                float d2 = dx * dx + dy2;
                if (d2 > outer_r2 || d2 < inner_r2) continue;
                float dist = std::fabs(std::sqrt(d2) - radius) - half_w;
                float cov = aa_coverage(dist);
                if (cov > 0.0f) {
                    blend_pixel_linear(x, y, sr, sg, sb, col.a * cov);
                }
            }
        }
    }

    // Anti-aliased circular arc drawn via smooth polyline capsules.
    void draw_arc(Vec2 c, float radius, float start_rad, float sweep_rad,
                  float thickness, const Color& col) {
        if (std::fabs(sweep_rad) < 1e-4f || radius <= 0.5f) return;
        float arc_len = std::fabs(sweep_rad) * radius;
        int segs = std::clamp(static_cast<int>(std::ceil(arc_len / 5.0f)), 6, 180);
        Vec2 prev = {c.x + std::cos(start_rad) * radius, c.y + std::sin(start_rad) * radius};
        for (int i = 1; i <= segs; ++i) {
            float a = start_rad + sweep_rad * (static_cast<float>(i) / static_cast<float>(segs));
            Vec2 cur = {c.x + std::cos(a) * radius, c.y + std::sin(a) * radius};
            draw_capsule(prev, cur, thickness, col);
            prev = cur;
        }
    }

    // Anti-aliased stroked rectangle.
    void draw_rect_stroke(Vec2 top_left, Vec2 size, float thickness, const Color& col) {
        Vec2 p0 = top_left;
        Vec2 p1 = {top_left.x + size.x, top_left.y};
        Vec2 p2 = {top_left.x + size.x, top_left.y + size.y};
        Vec2 p3 = {top_left.x, top_left.y + size.y};
        draw_capsule(p0, p1, thickness, col);
        draw_capsule(p1, p2, thickness, col);
        draw_capsule(p2, p3, thickness, col);
        draw_capsule(p3, p0, thickness, col);
    }

    // Anti-aliased filled rectangle.
    void draw_rect_filled(Vec2 top_left, Vec2 size, const Color& col) {
        if (size.x <= 0.1f || size.y <= 0.1f || col.a <= 1e-4f) return;
        int x0 = std::max(0, static_cast<int>(std::floor(top_left.x - 1.0f)));
        int x1 = std::min(width_ - 1, static_cast<int>(std::ceil(top_left.x + size.x + 1.0f)));
        int y0 = std::max(0, static_cast<int>(std::floor(top_left.y - 1.0f)));
        int y1 = std::min(height_ - 1, static_cast<int>(std::ceil(top_left.y + size.y + 1.0f)));

        const float cx = top_left.x + size.x * 0.5f;
        const float cy = top_left.y + size.y * 0.5f;
        const float hx = size.x * 0.5f;
        const float hy = size.y * 0.5f;
        const float sr = srgb_to_linear(col.r);
        const float sg = srgb_to_linear(col.g);
        const float sb = srgb_to_linear(col.b);

        for (int y = y0; y <= y1; ++y) {
            float qy = std::fabs((y + 0.5f) - cy) - hy;
            for (int x = x0; x <= x1; ++x) {
                float qx = std::fabs((x + 0.5f) - cx) - hx;
                float ox = std::max(qx, 0.0f);
                float oy = std::max(qy, 0.0f);
                float dist = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f);
                float cov = aa_coverage(dist);
                if (cov > 0.0f) {
                    blend_pixel_linear(x, y, sr, sg, sb, col.a * cov);
                }
            }
        }
    }

    // Smooth Catmull-Rom / polyline curve renderer (closed or open).
    void draw_polyline(const std::vector<Vec2>& pts, float thickness, const Color& col,
                       bool closed = false, bool smooth_bezier = true) {
        if (pts.size() < 2) return;
        if (!smooth_bezier || pts.size() < 3) {
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                draw_capsule(pts[i], pts[i + 1], thickness, col);
            }
            if (closed) draw_capsule(pts.back(), pts.front(), thickness, col);
            return;
        }

        const size_t n = pts.size();
        const size_t count = closed ? n : (n - 1);
        constexpr int kSteps = 6;

        for (size_t i = 0; i < count; ++i) {
            Vec2 p0 = pts[(i == 0) ? (closed ? n - 1 : 0) : (i - 1)];
            Vec2 p1 = pts[i];
            Vec2 p2 = pts[(i + 1) % n];
            Vec2 p3 = pts[(i + 2 < n) ? (i + 2) : (closed ? (i + 2) % n : n - 1)];

            Vec2 prev = p1;
            for (int s = 1; s <= kSteps; ++s) {
                float t = static_cast<float>(s) / static_cast<float>(kSteps);
                Vec2 cur = catmull_rom(p0, p1, p2, p3, t);
                draw_capsule(prev, cur, thickness, col);
                prev = cur;
            }
        }
    }

    // Minimalist vector stroke monospace font for crisp technical telemetry at any DPI.
    void draw_mono_text(Vec2 origin, const std::string& text, float char_height,
                        float thickness, const Color& col, bool align_right = false) {
        const float cw = char_height * 0.56f;
        const float advance = char_height * 0.82f;
        float start_x = origin.x;
        if (align_right) {
            start_x -= advance * static_cast<float>(text.size());
        }

        for (size_t i = 0; i < text.size(); ++i) {
            char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(text[i])));
            Vec2 pos = {start_x + static_cast<float>(i) * advance, origin.y};
            draw_glyph(pos, cw, char_height, ch, thickness, col);
        }
    }

    // Load packed RGBA8 bytes into the linear RGB framebuffer (for compositing optional stamps).
    void import_rgba8(const std::vector<uint8_t>& in) {
        const size_t n_pix = static_cast<size_t>(width_) * static_cast<size_t>(height_);
        if (in.size() < n_pix * 4) return;
        for (size_t i = 0; i < n_pix; ++i) {
            lin_rgb_[i * 3 + 0] = srgb_to_linear(static_cast<float>(in[i * 4 + 0]) / 255.0f);
            lin_rgb_[i * 3 + 1] = srgb_to_linear(static_cast<float>(in[i * 4 + 1]) / 255.0f);
            lin_rgb_[i * 3 + 2] = srgb_to_linear(static_cast<float>(in[i * 4 + 2]) / 255.0f);
        }
    }

    // Convert linear RGB framebuffer to packed RGBA8 bytes (for PNG or FFmpeg pipe).
    void export_rgba8(std::vector<uint8_t>& out) const {
        const size_t n_pix = static_cast<size_t>(width_) * static_cast<size_t>(height_);
        out.resize(n_pix * 4);
        for (size_t i = 0; i < n_pix; ++i) {
            float r = linear_to_srgb(lin_rgb_[i * 3 + 0]);
            float g = linear_to_srgb(lin_rgb_[i * 3 + 1]);
            float b = linear_to_srgb(lin_rgb_[i * 3 + 2]);
            out[i * 4 + 0] = static_cast<uint8_t>(std::clamp(static_cast<int>(r * 255.0f + 0.5f), 0, 255));
            out[i * 4 + 1] = static_cast<uint8_t>(std::clamp(static_cast<int>(g * 255.0f + 0.5f), 0, 255));
            out[i * 4 + 2] = static_cast<uint8_t>(std::clamp(static_cast<int>(b * 255.0f + 0.5f), 0, 255));
            out[i * 4 + 3] = 255;
        }
    }

private:
    int width_;
    int height_;
    std::vector<float> lin_rgb_;

    static inline float aa_coverage(float signed_dist) {
        // 1.15px smoothstep transition for crisp subpixel anti-aliasing.
        float t = std::clamp(0.5f - signed_dist / 1.15f, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    inline void blend_pixel_linear(int x, int y, float sr, float sg, float sb, float a) {
        if (a <= 1e-5f) return;
        float* dst = lin_rgb_.data() + (static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)) * 3;
        float inv = 1.0f - a;
        dst[0] = dst[0] * inv + sr * a;
        dst[1] = dst[1] * inv + sg * a;
        dst[2] = dst[2] * inv + sb * a;
    }

    static Vec2 catmull_rom(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t) {
        float t2 = t * t;
        float t3 = t2 * t;
        return {
            0.5f * ((2.0f * p1.x) + (-p0.x + p2.x) * t +
                    (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                    (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3),
            0.5f * ((2.0f * p1.y) + (-p0.y + p2.y) * t +
                    (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                    (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3)
        };
    }

    // Clean geometric stroke glyphs in normalized [0..1] x [0..1] cell.
    void draw_glyph(Vec2 o, float w, float h, char ch, float th, const Color& col) {
        auto seg = [&](float x0, float y0, float x1, float y1) {
            draw_capsule({o.x + x0 * w, o.y + y0 * h}, {o.x + x1 * w, o.y + y1 * h}, th, col);
        };
        switch (ch) {
            case '0': seg(0,0,1,0); seg(1,0,1,1); seg(1,1,0,1); seg(0,1,0,0); seg(0.15f,0.85f,0.85f,0.15f); break;
            case '1': seg(0.5f,0,0.5f,1); seg(0.25f,0.2f,0.5f,0); seg(0.2f,1,0.8f,1); break;
            case '2': seg(0,0,1,0); seg(1,0,1,0.5f); seg(1,0.5f,0,0.5f); seg(0,0.5f,0,1); seg(0,1,1,1); break;
            case '3': seg(0,0,1,0); seg(1,0,1,1); seg(0,1,1,1); seg(0.2f,0.5f,1,0.5f); break;
            case '4': seg(0,0,0,0.55f); seg(0,0.55f,1,0.55f); seg(0.8f,0,0.8f,1); break;
            case '5': seg(1,0,0,0); seg(0,0,0,0.5f); seg(0,0.5f,1,0.5f); seg(1,0.5f,1,1); seg(1,1,0,1); break;
            case '6': seg(1,0,0,0); seg(0,0,0,1); seg(0,1,1,1); seg(1,1,1,0.5f); seg(1,0.5f,0,0.5f); break;
            case '7': seg(0,0,1,0); seg(1,0,0.35f,1); break;
            case '8': seg(0,0,1,0); seg(1,0,1,1); seg(1,1,0,1); seg(0,1,0,0); seg(0,0.5f,1,0.5f); break;
            case '9': seg(0,0,1,0); seg(1,0,1,1); seg(0,1,1,1); seg(0,0,0,0.5f); seg(0,0.5f,1,0.5f); break;
            case 'A': seg(0,1,0.5f,0); seg(0.5f,0,1,1); seg(0.2f,0.65f,0.8f,0.65f); break;
            case 'B': seg(0,0,0,1); seg(0,0,0.8f,0); seg(0.8f,0,1,0.22f); seg(1,0.22f,0.8f,0.48f);
                      seg(0,0.48f,0.8f,0.48f); seg(0.8f,0.48f,1,0.72f); seg(1,0.72f,0.8f,1); seg(0.8f,1,0,1); break;
            case 'C': seg(1,0.12f,0.85f,0); seg(0.85f,0,0,0); seg(0,0,0,1); seg(0,1,0.85f,1); seg(0.85f,1,1,0.88f); break;
            case 'D': seg(0,0,0,1); seg(0,0,0.7f,0); seg(0.7f,0,1,0.25f); seg(1,0.25f,1,0.75f); seg(1,0.75f,0.7f,1); seg(0.7f,1,0,1); break;
            case 'E': seg(1,0,0,0); seg(0,0,0,1); seg(0,1,1,1); seg(0,0.5f,0.8f,0.5f); break;
            case 'F': seg(1,0,0,0); seg(0,0,0,1); seg(0,0.5f,0.8f,0.5f); break;
            case 'G': seg(1,0,0,0); seg(0,0,0,1); seg(0,1,1,1); seg(1,1,1,0.55f); seg(1,0.55f,0.5f,0.55f); break;
            case 'H': seg(0,0,0,1); seg(1,0,1,1); seg(0,0.5f,1,0.5f); break;
            case 'I': seg(0.2f,0,0.8f,0); seg(0.5f,0,0.5f,1); seg(0.2f,1,0.8f,1); break;
            case 'K': seg(0,0,0,1); seg(1,0,0,0.55f); seg(0.25f,0.42f,1,1); break;
            case 'L': seg(0,0,0,1); seg(0,1,1,1); break;
            case 'M': seg(0,1,0,0); seg(0,0,0.5f,0.55f); seg(0.5f,0.55f,1,0); seg(1,0,1,1); break;
            case 'N': seg(0,1,0,0); seg(0,0,1,1); seg(1,1,1,0); break;
            case 'O': seg(0,0,1,0); seg(1,0,1,1); seg(1,1,0,1); seg(0,1,0,0); break;
            case 'P': seg(0,1,0,0); seg(0,0,1,0); seg(1,0,1,0.5f); seg(1,0.5f,0,0.5f); break;
            case 'R': seg(0,1,0,0); seg(0,0,1,0); seg(1,0,1,0.5f); seg(1,0.5f,0,0.5f); seg(0.45f,0.5f,1,1); break;
            case 'S': seg(1,0,0,0); seg(0,0,0,0.5f); seg(0,0.5f,1,0.5f); seg(1,0.5f,1,1); seg(1,1,0,1); break;
            case 'T': seg(0,0,1,0); seg(0.5f,0,0.5f,1); break;
            case 'U': seg(0,0,0,1); seg(0,1,1,1); seg(1,1,1,0); break;
            case 'V': seg(0,0,0.5f,1); seg(0.5f,1,1,0); break;
            case 'W': seg(0,0,0.22f,1); seg(0.22f,1,0.5f,0.45f); seg(0.5f,0.45f,0.78f,1); seg(0.78f,1,1,0); break;
            case 'X': seg(0,0,1,1); seg(1,0,0,1); break;
            case 'Y': seg(0,0,0.5f,0.5f); seg(1,0,0.5f,0.5f); seg(0.5f,0.5f,0.5f,1); break;
            case 'Z': seg(0,0,1,0); seg(1,0,0,1); seg(0,1,1,1); break;
            case '/': seg(0.15f,1,0.85f,0); break;
            case '-': seg(0.15f,0.5f,0.85f,0.5f); break;
            case '.': draw_circle_filled({o.x + 0.5f * w, o.y + 0.92f * h}, th * 0.7f, col); break;
            case ':': draw_circle_filled({o.x + 0.5f * w, o.y + 0.30f * h}, th * 0.7f, col);
                      draw_circle_filled({o.x + 0.5f * w, o.y + 0.75f * h}, th * 0.7f, col); break;
            default: break;
        }
    }
};

}  // namespace coverio

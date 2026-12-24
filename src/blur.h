// Smears each pixel along its motion path, like a real camera shutter staying open.
#pragma once
#include "flow.h"
#include <algorithm>
#include <cmath>
#include <thread>
#include <type_traits>
#include <vector>

// Per-pixel shutter path (in flow-grid pixels): the pixel travels from x+back to x, then x to x+fwd.
struct Shutter {
    Flow back, fwd;
    int step = 1; // full-res pixels per flow pixel
    bool wrap = false; // 360 video: left and right edges are the same place
};

// Column index: wrapped around for 360 video, else held at the edge.
inline int edgeX(int x, int w, bool wrap) { return wrap ? ((x % w) + w) % w : std::clamp(x, 0, w - 1); }

// Pix is any struct with red/green/blue/alpha members (PF_Pixel8, PF_Pixel16).
// rowPix = row stride in pixels. Runs on all cores.
template <class Pix>
void smear(const Pix* src, size_t srcRowPix, Pix* dst, size_t dstRowPix, int w, int h, const Shutter& s)
{
    auto px = [&](int x, int y) -> const Pix& { return src[size_t(std::clamp(y, 0, h - 1)) * srcRowPix + edgeX(x, w, s.wrap)]; };
    auto rows = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                float gx = (x + 0.5f) / s.step - 0.5f, gy = (y + 0.5f) / s.step - 0.5f;
                float bu, bv, fu, fv;
                sampleFlow(s.back, gx, gy, bu, bv);
                sampleFlow(s.fwd, gx, gy, fu, fv);
                bu *= s.step; bv *= s.step; fu *= s.step; fv *= s.step;
                float len = std::hypot(bu, bv) + std::hypot(fu, fv);
                int n = std::clamp(int(std::ceil(len)) + 1, 1, 384); // ~1 sample per pixel travelled: a lower cap leaves ghost copies on long streaks
                float acc[4] = {0, 0, 0, 0};
                for (int i = 0; i < n; ++i) {
                    float t = n == 1 ? 0.f : -1.f + 2.f * i / (n - 1);
                    float sx = x + (t < 0 ? -t * bu : t * fu), sy = y + (t < 0 ? -t * bv : t * fv);
                    int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
                    float ax = sx - x0, ay = sy - y0;
                    const Pix *p00 = &px(x0, y0), *p10 = &px(x0 + 1, y0), *p01 = &px(x0, y0 + 1), *p11 = &px(x0 + 1, y0 + 1);
                    float k00 = (1 - ax) * (1 - ay), k10 = ax * (1 - ay), k01 = (1 - ax) * ay, k11 = ax * ay;
                    acc[0] += k00 * p00->red + k10 * p10->red + k01 * p01->red + k11 * p11->red;
                    acc[1] += k00 * p00->green + k10 * p10->green + k01 * p01->green + k11 * p11->green;
                    acc[2] += k00 * p00->blue + k10 * p10->blue + k01 * p01->blue + k11 * p11->blue;
                    acc[3] += k00 * p00->alpha + k10 * p10->alpha + k01 * p01->alpha + k11 * p11->alpha;
                }
                Pix& o = dst[size_t(y) * dstRowPix + x];
                using C = std::remove_reference_t<decltype(o.red)>;
                const float round = std::is_integral_v<C> ? 0.5f : 0.f;
                o.red = C(acc[0] / n + round);
                o.green = C(acc[1] / n + round);
                o.blue = C(acc[2] / n + round);
                o.alpha = C(acc[3] / n + round);
            }
    };
    int nt = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (int t = 0; t < nt; ++t) pool.emplace_back(rows, h * t / nt, h * (t + 1) / nt);
    for (auto& th : pool) th.join();
}

// Foreground/background mode. matte: full-res coverage, row-major w*h, 1 = foreground.
// The foreground is smeared along its own motion and laid over the background, which is smeared
// along the background motion using only background pixels. This lets a moving object's streak
// spread over a still background in both directions, instead of being cut off at its outline.
template <class Pix>
void smearMatte(const Pix* src, size_t srcRowPix, Pix* dst, size_t dstRowPix, int w, int h,
                const Shutter& fg, const Shutter& bg, const std::vector<float>& matte)
{
    // Bilinear lookup of the 4 pixel channels and the matte at a fractional position.
    auto sample = [&](float sx, float sy, float c[4], float& m) {
        int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
        float ax = sx - x0, ay = sy - y0;
        int xs[2] = {edgeX(x0, w, fg.wrap), edgeX(x0 + 1, w, fg.wrap)};
        int ys[2] = {std::clamp(y0, 0, h - 1), std::clamp(y0 + 1, 0, h - 1)};
        float k[4] = {(1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay};
        c[0] = c[1] = c[2] = c[3] = m = 0;
        for (int j = 0; j < 4; ++j) {
            const Pix& p = src[size_t(ys[j / 2]) * srcRowPix + xs[j % 2]];
            c[0] += k[j] * p.red; c[1] += k[j] * p.green; c[2] += k[j] * p.blue; c[3] += k[j] * p.alpha;
            m += k[j] * matte[size_t(ys[j / 2]) * w + xs[j % 2]];
        }
    };
    // Path through this pixel for one layer; calls visit(c, m) for each sample, returns sample count.
    auto walk = [&](const Shutter& s, int x, int y, auto&& visit) {
        float gx = (x + 0.5f) / s.step - 0.5f, gy = (y + 0.5f) / s.step - 0.5f, bu, bv, fu, fv;
        sampleFlow(s.back, gx, gy, bu, bv);
        sampleFlow(s.fwd, gx, gy, fu, fv);
        bu *= s.step; bv *= s.step; fu *= s.step; fv *= s.step;
        int n = std::clamp(int(std::ceil(std::hypot(bu, bv) + std::hypot(fu, fv))) + 1, 1, 384);
        float c[4], m;
        for (int i = 0; i < n; ++i) {
            float t = n == 1 ? 0.f : -1.f + 2.f * i / (n - 1);
            sample(x + (t < 0 ? -t * bu : t * fu), y + (t < 0 ? -t * bv : t * fv), c, m);
            visit(c, m);
        }
        return n;
    };
    auto rows = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                float f[4] = {0, 0, 0, 0}, fCov = 0, b[4] = {0, 0, 0, 0}, bCov = 0, plain[4] = {0, 0, 0, 0};
                int nf = walk(fg, x, y, [&](const float* c, float m) {
                    for (int k = 0; k < 4; ++k) f[k] += m * c[k];
                    fCov += m;
                });
                int nb = walk(bg, x, y, [&](const float* c, float m) {
                    for (int k = 0; k < 4; ++k) { b[k] += (1 - m) * c[k]; plain[k] += c[k]; }
                    bCov += 1 - m;
                });
                float aF = fCov / nf; // how much foreground passes over this pixel during the shutter
                bool bgSeen = bCov > 1e-3f * nb; // background hidden the whole time: fall back to plain smear
                Pix& o = dst[size_t(y) * dstRowPix + x];
                float out[4];
                for (int k = 0; k < 4; ++k) out[k] = f[k] / nf + (1 - aF) * (bgSeen ? b[k] / bCov : plain[k] / nb);
                using C = std::remove_reference_t<decltype(o.red)>;
                const float round = std::is_integral_v<C> ? 0.5f : 0.f;
                o.red = C(out[0] + round); o.green = C(out[1] + round); o.blue = C(out[2] + round); o.alpha = C(out[3] + round);
            }
    };
    int nt = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (int t = 0; t < nt; ++t) pool.emplace_back(rows, h * t / nt, h * (t + 1) / nt);
    for (auto& th : pool) th.join();
}

// Alpha Boost: makes semi-transparent streaks more solid. a' = 1 - (1 - a)^boost; boost 1 = no change.
template <class Pix>
void alphaBoost(Pix* dst, size_t dstRowPix, int w, int h, float boost, float maxChan)
{
    if (boost == 1.f) return;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            auto& a = dst[size_t(y) * dstRowPix + x].alpha;
            a = std::remove_reference_t<decltype(a)>(maxChan * (1 - std::pow(1 - std::min(1.f, a / maxChan), boost)) + 0.5f);
        }
}

// Blur removal: undoes motion blur already in the footage. s = the shutter that caused it.
// Finds the change z to the footage y that best explains it: min |blur(y + z) - y|^2 + damping |z|^2, by
// conjugate gradients (damped CGLS). Damping stops it inventing detail the blur fully erased (ringing),
// and keeps footage that was never blurred nearly unchanged. Assumes back = -fwd (blur is its own adjoint).
// gpuBlur (optional): runs the smear on packed float4 pixels; returns false to fall back to the CPU.
template <class Pix>
void deblur(const Pix* src, size_t srcRowPix, Pix* dst, size_t dstRowPix, int w, int h, const Shutter& s, int passes,
            float maxChan, float damping = 0.05f, bool (*gpuBlur)(const float*, float*, int, int, const Shutter&) = nullptr)
{
    struct F { float alpha, red, green, blue; };
    const size_t n = size_t(w) * h;
    std::vector<F> y(n), z(n, F{0, 0, 0, 0}), r(n), g(n), p(n), q(n);
    auto blur = [&](const std::vector<F>& in, std::vector<F>& out) {
        if (!(gpuBlur && gpuBlur(&in[0].alpha, &out[0].alpha, w, h, s))) smear(in.data(), w, out.data(), w, w, h, s);
    };
    auto fl = [](F& f) { return &f.alpha; }; // the 4 channels as an array
    auto dot = [&](std::vector<F>& a, std::vector<F>& b) {
        double d = 0;
        for (size_t i = 0; i < n; ++i) for (int c = 0; c < 4; ++c) d += double(fl(a[i])[c]) * fl(b[i])[c];
        return d;
    };
    auto axpy = [&](std::vector<F>& out, float k, std::vector<F>& in) { // out += k * in
        for (size_t i = 0; i < n; ++i) for (int c = 0; c < 4; ++c) fl(out[i])[c] += k * fl(in[i])[c];
    };
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const Pix& px = src[size_t(j) * srcRowPix + i];
            y[size_t(j) * w + i] = {float(px.alpha), float(px.red), float(px.green), float(px.blue)};
        }
    blur(y, q); r = y; axpy(r, -1, q);     // r = footage - blur(footage)
    blur(r, g); p = g;                     // g = adjoint(r) - damping * z, and z starts at 0
    double gamma = dot(g, g);
    for (int k = 0; k < passes && gamma > 1e-9; ++k) {
        blur(p, q);
        double denom = dot(q, q) + damping * dot(p, p);
        if (denom <= 0) break;
        float alpha = float(gamma / denom);
        axpy(z, alpha, p);
        axpy(r, -alpha, q);
        blur(r, g);
        axpy(g, -damping, z);
        double gNew = dot(g, g);
        float beta = float(gNew / gamma);
        for (size_t i = 0; i < n; ++i) for (int c = 0; c < 4; ++c) fl(p[i])[c] = fl(g[i])[c] + beta * fl(p[i])[c];
        gamma = gNew;
    }
    using C = std::remove_reference_t<decltype(dst->red)>;
    const float round = std::is_integral_v<C> ? 0.5f : 0.f;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            F& a = y[size_t(j) * w + i]; F& d = z[size_t(j) * w + i];
            Pix& o = dst[size_t(j) * dstRowPix + i];
            auto c = [&](float v) { return C(std::clamp(v, 0.f, maxChan) + round); };
            o.alpha = c(a.alpha + d.alpha); o.red = c(a.red + d.red); o.green = c(a.green + d.green); o.blue = c(a.blue + d.blue);
        }
}

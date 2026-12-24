#include "flow.h"
#include <algorithm>
#include <cmath>

static const float kMinEig = 1e-4;
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

float Gray::sample(float x, float y) const
{
    x = clampf(x, 0.f, w - 1.001f);
    y = clampf(y, 0.f, h - 1.001f);
    int x0 = int(x), y0 = int(y);
    float fx = x - x0, fy = y - y0;
    const float* r0 = &px[size_t(y0) * w + x0];
    const float* r1 = r0 + w;
    return (r0[0] * (1 - fx) + r0[1] * fx) * (1 - fy) + (r1[0] * (1 - fx) + r1[1] * fx) * fy;
}

void sampleFlow(const Flow& f, float x, float y, float& u, float& v)
{
    x = clampf(x, 0.f, f.w - 1.001f);
    y = clampf(y, 0.f, f.h - 1.001f);
    int x0 = int(x), y0 = int(y);
    float fx = x - x0, fy = y - y0;
    size_t i = size_t(y0) * f.w + x0;
    auto lerp2 = [&](const std::vector<float>& c) {
        return (c[i] * (1 - fx) + c[i + 1] * fx) * (1 - fy) + (c[i + f.w] * (1 - fx) + c[i + f.w + 1] * fx) * fy;
    };
    u = lerp2(f.u);
    v = lerp2(f.v);
}

// Blur with [1 2 1] then drop every other pixel; the blur stops fine detail aliasing into fake coarse motion.
static Gray half(const Gray& g)
{
    auto px = [&](int x, int y) { return g.at(std::clamp(x, 0, g.w - 1), std::clamp(y, 0, g.h - 1)); };
    Gray o(std::max(1, g.w / 2), std::max(1, g.h / 2));
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x) {
            int cx = 2 * x, cy = 2 * y;
            float s = 0;
            for (int dy = -1; dy <= 2; ++dy)
                for (int dx = -1; dx <= 2; ++dx) {
                    static const float k[4] = {1, 3, 3, 1}; // 4-tap binomial centred between the two source pixels
                    s += k[dx + 1] * k[dy + 1] * px(cx + dx, cy + dy);
                }
            o.at(x, y) = s / 64.f;
        }
    return o;
}

// Box-filter sum over a (2r+1)^2 window, edge-clamped, via separable running sums.
static void boxSum(std::vector<float>& a, int w, int h, int r)
{
    std::vector<float> tmp(a.size());
    for (int y = 0; y < h; ++y) {
        const float* row = &a[size_t(y) * w];
        float s = 0;
        for (int k = -r; k <= r; ++k) s += row[std::clamp(k, 0, w - 1)];
        for (int x = 0; x < w; ++x) {
            tmp[size_t(y) * w + x] = s;
            s += row[std::min(x + r + 1, w - 1)] - row[std::max(x - r, 0)];
        }
    }
    for (int x = 0; x < w; ++x) {
        float s = 0;
        for (int k = -r; k <= r; ++k) s += tmp[size_t(std::clamp(k, 0, h - 1)) * w + x];
        for (int y = 0; y < h; ++y) {
            a[size_t(y) * w + x] = s;
            s += tmp[size_t(std::min(y + r + 1, h - 1)) * w + x] - tmp[size_t(std::max(y - r, 0)) * w + x];
        }
    }
}

// 3x3 median of each flow channel: removes isolated bad vectors without blurring motion edges.
static void median3(std::vector<float>& c, int w, int h)
{
    std::vector<float> o(c.size());
    float n[9];
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int k = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    n[k++] = c[size_t(std::clamp(y + dy, 0, h - 1)) * w + std::clamp(x + dx, 0, w - 1)];
            std::nth_element(n, n + 4, n + 9);
            o[size_t(y) * w + x] = n[4];
        }
    c.swap(o);
}

// One pyramid level: refine `f` in place so that b(x+f) ~= a(x).
static void refineLevel(const Gray& a, const Gray& b, Flow& f, int iterations, int r, const Gray* mask)
{
    const int w = a.w, h = a.h;
    const size_t n = size_t(w) * h;
    // Gradients of `a` (fixed across iterations).
    std::vector<float> ix(n), iy(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            ix[size_t(y) * w + x] = 0.5f * (a.at(std::min(x + 1, w - 1), y) - a.at(std::max(x - 1, 0), y));
            iy[size_t(y) * w + x] = 0.5f * (a.at(x, std::min(y + 1, h - 1)) - a.at(x, std::max(y - 1, 0)));
        }
    if (mask) // only this layer's pixels vote on its motion
        for (size_t i = 0; i < n; ++i) { ix[i] *= mask->px[i]; iy[i] *= mask->px[i]; }
    std::vector<float> sxx(n), sxy(n), syy(n);
    for (size_t i = 0; i < n; ++i) {
        sxx[i] = ix[i] * ix[i];
        sxy[i] = ix[i] * iy[i];
        syy[i] = iy[i] * iy[i];
    }
    boxSum(sxx, w, h, r);
    boxSum(sxy, w, h, r);
    boxSum(syy, w, h, r);

    std::vector<float> sxt(n), syt(n);
    for (int it = 0; it < iterations; ++it) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                float dt = b.sample(x + f.u[i], y + f.v[i]) - a.at(x, y);
                sxt[i] = ix[i] * dt;
                syt[i] = iy[i] * dt;
            }
        boxSum(sxt, w, h, r);
        boxSum(syt, w, h, r);
        for (size_t i = 0; i < n; ++i) {
            // Solve [sxx sxy; sxy syy] d = -[sxt; syt]; small ridge keeps flat areas stable.
            const float eps = 1e-6f * (2 * r + 1) * (2 * r + 1); // tiny: larger values bias motion toward zero
            float A = sxx[i] + eps, B = sxy[i], C = syy[i] + eps;
            float det = A * C - B * B;
            // Flat or edge-only window: the solve is noise divided by ~0, which piles up across levels into
            // huge fake motion. Keep the coarser estimate there; smoothFlow fills it from textured neighbours.
            const float tr = A + C, lmin = 0.5f * tr - std::sqrt(std::max(0.f, 0.25f * (A - C) * (A - C) + B * B));
            if (lmin < kMinEig * (2 * r + 1) * (2 * r + 1)) continue;
            float du = -(C * sxt[i] - B * syt[i]) / det;
            float dv = -(A * syt[i] - B * sxt[i]) / det;
            f.u[i] += clampf(du, -2.f, 2.f); // per-step clamp: each pyramid level only fixes small residuals
            f.v[i] += clampf(dv, -2.f, 2.f);
        }
    }
    median3(f.u, w, h);
    median3(f.v, w, h);
}

// Coarsest level only: try every whole-pixel offset within +-search and keep the best-matching one.
// Lucas-Kanade alone can't lock onto big jumps (fast pans); this gives it a good starting point.
static Flow blockMatch(const Gray& a, const Gray& b, int search, int r, const Gray* mask)
{
    const int w = a.w, h = a.h;
    Flow f(w, h);
    std::vector<float> best(size_t(w) * h, 1e30f), cost(size_t(w) * h), maskSum;
    if (mask) { maskSum = mask->px; boxSum(maskSum, w, h, r); }
    for (int oy = -search; oy <= search; ++oy)
        for (int ox = -search; ox <= search; ++ox) {
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    float d = b.at(std::clamp(x + ox, 0, w - 1), std::clamp(y + oy, 0, h - 1)) - a.at(x, y);
                    cost[size_t(y) * w + x] = d * d * (mask ? mask->at(x, y) : 1.f);
                }
            boxSum(cost, w, h, r);
            if (mask)
                for (size_t i = 0; i < cost.size(); ++i) cost[i] /= maskSum[i] + 1e-3f; // average over the layer's pixels only
            float bias = 1e-4f * (ox * ox + oy * oy); // ties go to the smaller motion
            for (size_t i = 0; i < cost.size(); ++i)
                if (cost[i] + bias < best[i]) {
                    best[i] = cost[i] + bias;
                    f.u[i] = float(ox);
                    f.v[i] = float(oy);
                }
        }
    median3(f.u, w, h);
    median3(f.v, w, h);
    return f;
}

// Where "no motion" matches the pixels at least as well as the current guess, use no motion.
// Stops a wrong coarse guess on flat or flickering areas from doubling into huge fake motion level by level.
static void keepBetterThanZero(const Gray& a, const Gray& b, Flow& f, int r)
{
    const int w = a.w, h = a.h;
    const size_t n = size_t(w) * h;
    std::vector<float> cf(n), cz(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = size_t(y) * w + x;
            float df = b.sample(x + f.u[i], y + f.v[i]) - a.at(x, y), dz = b.at(x, y) - a.at(x, y);
            cf[i] = df * df; cz[i] = dz * dz;
        }
    boxSum(cf, w, h, r);
    boxSum(cz, w, h, r);
    for (size_t i = 0; i < n; ++i)
        if (cz[i] <= 1.3f * cf[i] + 2e-5f * (2 * r + 1) * (2 * r + 1)) f.u[i] = f.v[i] = 0.f;
}

// Stricter than keepBetterThanZero: on a fast pan, flat walls also match at zero, so only areas where
// standing still is clearly the better match (overlays) are frozen.
static void keepStill(const Gray& a, const Gray& b, Flow& f, int r)
{
    const int w = a.w, h = a.h;
    const size_t n = size_t(w) * h;
    std::vector<float> cf(n), cz(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = size_t(y) * w + x;
            float df = b.sample(x + f.u[i], y + f.v[i]) - a.at(x, y), dz = b.at(x, y) - a.at(x, y);
            cf[i] = df * df; cz[i] = dz * dz;
        }
    boxSum(cf, w, h, r);
    boxSum(cz, w, h, r);
    for (size_t i = 0; i < n; ++i)
        if (cz[i] < 0.5f * cf[i]) f.u[i] = f.v[i] = 0.f;
}

// Whole-frame shift by brute-force search (small copy, then refined at each finer size). Fast pans move
// further than the coarse-to-fine tracker can follow from zero; starting from this shift it can.
static void globalShift(const Gray& a, const Gray& b, const Gray* mask, int& gu, int& gv, int yDiv = 2)
{
    std::vector<Gray> pa{a}, pb{b}, pm;
    if (mask) pm.push_back(*mask);
    while (pa.back().w > 120) {
        pa.push_back(half(pa.back()));
        pb.push_back(half(pb.back()));
        if (mask) pm.push_back(half(pm.back()));
    }
    auto cost = [&](size_t lvl, int dx, int dy) {
        const Gray &A = pa[lvl], &B = pb[lvl];
        double s = 0, n = 0;
        for (int y = std::max(0, -dy); y < std::min(A.h, A.h - dy); ++y)
            for (int x = std::max(0, -dx); x < std::min(A.w, A.w - dx); ++x) {
                const float wgt = mask ? pm[lvl].at(x, y) : 1.f;
                s += wgt * std::fabs(B.at(x + dx, y + dy) - A.at(x, y));
                n += wgt;
            }
        double total = 0;
        if (mask) for (float m : pm[lvl].px) total += m; else total = double(A.w) * A.h;
        return n > 0.4 * total && n > 0 ? s / n : 1e9; // need a real overlap
    };
    size_t top = pa.size() - 1;
    const int R = std::max(4, pa[top].w / 4); // up to a quarter of the frame per frame
    int bx = 0, by = 0;
    double best = cost(top, 0, 0), zero = best;
    for (int dy = -R / yDiv; dy <= R / yDiv; ++dy)
        for (int dx = -R; dx <= R; ++dx) {
            double c = cost(top, dx, dy);
            if (c < best) { best = c; bx = dx; by = dy; }
        }
    if (best > 0.9 * zero) bx = by = 0; // no clear winner: a still camera (or a flat frame)
    for (int lvl = int(top) - 1; lvl >= 0 && (bx || by); --lvl) {
        bx *= 2; by *= 2;
        int cx = bx, cy = by; best = 1e18;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                double c = cost(size_t(lvl), cx + dx, cy + dy);
                if (c < best) { best = c; bx = cx + dx; by = cy + dy; }
            }
    }
    gu = bx; gv = by;
}

static Flow computeFlowLocal(const Gray& a, const Gray& b, const Gray* mask);

Flow computeFlow(const Gray& a, const Gray& b, const Gray* mask)
{
    int gu = 0, gv = 0;
    globalShift(a, b, mask, gu, gv);
    if (!gu && !gv) return computeFlowLocal(a, b, mask);
    Gray bw(b.w, b.h); // b moved back by the shift, so only the remaining (small) motion is left to track
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) bw.at(x, y) = b.at(std::clamp(x + gu, 0, b.w - 1), std::clamp(y + gv, 0, b.h - 1));
    Flow f = computeFlowLocal(a, bw, mask);
    for (size_t i = 0; i < f.u.size(); ++i) { f.u[i] += gu; f.v[i] += gv; }
    keepStill(a, b, f, 6); // screen overlays (HUD, gun) don't move with the camera
    return f;
}

static Flow computeFlowLocal(const Gray& a, const Gray& b, const Gray* mask)
{
    std::vector<Gray> pa{a}, pb{b}, pm;
    if (mask) pm.push_back(*mask);
    while (std::min(pa.back().w, pa.back().h) > 24) {
        pa.push_back(half(pa.back()));
        pb.push_back(half(pb.back()));
        if (mask) pm.push_back(half(pm.back()));
    }
    Flow f = blockMatch(pa.back(), pb.back(), 8, 2, mask ? &pm.back() : nullptr);
    for (int lvl = int(pa.size()) - 1; lvl >= 0; --lvl) {
        const Gray &la = pa[lvl], &lb = pb[lvl];
        if (f.w != la.w || f.h != la.h) { // upsample the coarser flow to this level, doubling vectors
            Flow up(la.w, la.h);
            float sx = float(f.w) / la.w, sy = float(f.h) / la.h;
            for (int y = 0; y < la.h; ++y)
                for (int x = 0; x < la.w; ++x) {
                    float u, v;
                    sampleFlow(f, (x + 0.5f) * sx - 0.5f, (y + 0.5f) * sy - 0.5f, u, v);
                    up.u[size_t(y) * la.w + x] = u / sx;
                    up.v[size_t(y) * la.w + x] = v / sy;
                }
            f = std::move(up);
        }
        keepBetterThanZero(la, lb, f, 6);
        refineLevel(la, lb, f, 5, 6, mask ? &pm[lvl] : nullptr);
    }
    return f;
}

void smoothFlow(Flow& f, const Gray& a, int r, const std::vector<float>* mask)
{
    const int w = f.w, h = f.h;
    const size_t n = size_t(w) * h;
    std::vector<float> sxx(n), sxy(n), syy(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float ix = 0.5f * (a.at(std::min(x + 1, w - 1), y) - a.at(std::max(x - 1, 0), y));
            float iy = 0.5f * (a.at(x, std::min(y + 1, h - 1)) - a.at(x, std::max(y - 1, 0)));
            size_t i = size_t(y) * w + x;
            sxx[i] = ix * ix; sxy[i] = ix * iy; syy[i] = iy * iy;
        }
    boxSum(sxx, w, h, 2);
    boxSum(sxy, w, h, 2);
    boxSum(syy, w, h, 2);
    // Weight = smaller eigenvalue: high on corners/texture (trustworthy), ~0 on flat sky or road.
    std::vector<float> wt(n), wu(n), wv(n);
    for (size_t i = 0; i < n; ++i) {
        float tr = sxx[i] + syy[i], d = std::sqrt(std::max(0.f, 0.25f * (sxx[i] - syy[i]) * (sxx[i] - syy[i]) + sxy[i] * sxy[i]));
        wt[i] = (std::max(0.f, 0.5f * tr - d) + 1e-7f) * (mask ? (*mask)[i] : 1.f);
        wu[i] = wt[i] * f.u[i];
        wv[i] = wt[i] * f.v[i];
    }
    std::vector<float> wt2, wu2, wv2;
    if (mask) { wt2 = wt; wu2 = wu; wv2 = wv; }
    boxSum(wt, w, h, r);
    boxSum(wu, w, h, r);
    boxSum(wv, w, h, r);
    const float minWt = 1e-6f; // below this the window holds none of the masked region
    for (size_t i = 0; i < n; ++i) {
        f.u[i] = wt[i] > minWt ? wu[i] / wt[i] : 0.f;
        f.v[i] = wt[i] > minWt ? wv[i] / wt[i] : 0.f;
    }
    if (!mask) return;
    // Outside the masked region, carry the region's motion outward (a wider window), so a moving
    // foreground's streak can reach the background pixels it passes over.
    const int R = std::max(4 * r, 24);
    boxSum(wt2, w, h, R);
    boxSum(wu2, w, h, R);
    boxSum(wv2, w, h, R);
    for (size_t i = 0; i < n; ++i)
        if (wt[i] <= minWt && wt2[i] > minWt) {
            f.u[i] = wu2[i] / wt2[i];
            f.v[i] = wv2[i] / wt2[i];
        }
}

void fitCameraMotion(Flow& f, const Gray& a, const Gray& b, const std::vector<float>* mask)
{
    const int w = f.w, h = f.h;
    const size_t n = size_t(w) * h;
    if (n < 64 || a.w != w || a.h != h) return;
    // Texture weight: gradient energy (flat areas carry no motion information).
    std::vector<float> wt(n);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float ix = a.at(std::min(x + 1, w - 1), y) - a.at(std::max(x - 1, 0), y);
            float iy = a.at(x, std::min(y + 1, h - 1)) - a.at(x, std::max(y - 1, 0));
            size_t i = size_t(y) * w + x;
            wt[i] = (ix * ix + iy * iy + 1e-6f) * (mask ? (*mask)[i] : 1.f);
        }
    const float cx = 0.5f * w, cy = 0.5f * h, sc = 1.f / w; // centred, scaled coordinates keep the solve well conditioned
    std::vector<float> rw(n, 1.f);
    // Camera model: quadratic in x,y (6 terms per axis). An affine fit can't follow the perspective of a
    // forward flight (near ground streaks faster than far rooftops), so those areas looked like "objects".
    constexpr int K = 6;
    double pu[K] = {}, pv[K] = {};
    auto basis = [&](int x, int y, double* r) {
        double X = (x - cx) * sc, Y = (y - cy) * sc;
        r[0] = 1; r[1] = X; r[2] = Y; r[3] = X * X; r[4] = X * Y; r[5] = Y * Y;
    };
    auto model = [&](int x, int y, float& mu, float& mv) {
        double r[K]; basis(x, y, r);
        double su = 0, sv = 0;
        for (int j = 0; j < K; ++j) { su += pu[j] * r[j]; sv += pv[j] * r[j]; }
        mu = float(su); mv = float(sv);
    };
    for (int it = 0; it < 5; ++it) {
        double A[K][K + 2] = {};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                double W = double(wt[i]) * rw[i], r[K];
                basis(x, y, r);
                for (int j = 0; j < K; ++j) {
                    for (int k = 0; k < K; ++k) A[j][k] += W * r[j] * r[k];
                    A[j][K] += W * r[j] * f.u[i];
                    A[j][K + 1] += W * r[j] * f.v[i];
                }
            }
        for (int c = 0; c < K; ++c) { // Gauss-Jordan with partial pivoting, both right-hand sides at once
            int p = c;
            for (int j = c + 1; j < K; ++j) if (std::fabs(A[j][c]) > std::fabs(A[p][c])) p = j;
            if (!(std::fabs(A[p][c]) > 1e-12)) return;
            for (int k = 0; k < K + 2; ++k) std::swap(A[c][k], A[p][k]);
            for (int j = 0; j < K; ++j) {
                if (j == c) continue;
                const double m = A[j][c] / A[c][c];
                for (int k = c; k < K + 2; ++k) A[j][k] -= m * A[c][k];
            }
        }
        for (int j = 0; j < K; ++j) { pu[j] = A[j][K] / A[j][j]; pv[j] = A[j][K + 1] / A[j][j]; }
        // Robust reweighting (Cauchy): points far from the camera move count less next round.
        std::vector<float> res; res.reserve(n / 4);
        for (int y = 0; y < h; y += 2)
            for (int x = 0; x < w; x += 2) {
                size_t i = size_t(y) * w + x;
                if (wt[i] < 1e-4f) continue;
                float mu, mv; model(x, y, mu, mv);
                res.push_back(std::hypot(f.u[i] - mu, f.v[i] - mv));
            }
        if (res.size() < 16) return;
        std::nth_element(res.begin(), res.begin() + res.size() / 2, res.end());
        const float s = std::max(0.5f, 1.4826f * res[res.size() / 2]);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                float mu, mv; model(x, y, mu, mv);
                float r = std::hypot(f.u[i] - mu, f.v[i] - mv) / (2 * s);
                rw[i] = 1 / (1 + r * r);
            }
    }
    // A big object moving against the camera (a player running past): its local flow is patchy because it moves
    // far and much of it is flat, so find one shift for the whole object by search, like the camera's.
    Gray region(w, h);
    int ou = 0, ov = 0;
    {
        std::vector<float> out(n, 0.f);
        size_t cnt = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                float mu, mv; model(x, y, mu, mv);
                if (wt[i] > 1e-3f && rw[i] < 0.3f && std::hypot(f.u[i] - mu, f.v[i] - mv) > 3.f) { out[i] = 1.f; ++cnt; }
            }
        const int dil = std::max(2, w / 18);
        boxSum(out, w, h, dil); // close the holes: grow, then shrink back
        for (size_t i = 0; i < n; ++i) out[i] = out[i] > 0.5f ? 0.f : 1.f;
        boxSum(out, w, h, dil);
        for (size_t i = 0; i < n; ++i) region.px[i] = out[i] < 0.5f ? 1.f : 0.f;
        if (cnt > n / 50) globalShift(a, b, &region, ou, ov, 1);
        if (ou || ov) { // keep the object only if its one shift explains its area clearly better than the camera
            double eo = 0, em = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    size_t i = size_t(y) * w + x;
                    if (region.px[i] < 0.5f) continue;
                    float mu, mv; model(x, y, mu, mv);
                    eo += std::fabs(b.at(std::clamp(x + ou, 0, w - 1), std::clamp(y + ov, 0, h - 1)) - a.at(x, y));
                    em += std::fabs(b.sample(x + mu, y + mv) - a.at(x, y));
                }
            if (eo > 0.7 * em) ou = ov = 0;
        }
    }
    // Per pixel: does the camera move or the local flow explain frame b better (averaged over a small window)?
    std::vector<float> eL(n), eM(n), eO(n), k(n), ko(n), one(n, 1.f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = size_t(y) * w + x;
            float mu, mv; model(x, y, mu, mv);
            eL[i] = std::fabs(b.sample(x + f.u[i], y + f.v[i]) - a.at(x, y));
            eM[i] = std::fabs(b.sample(x + mu, y + mv) - a.at(x, y));
            eO[i] = std::fabs(b.at(std::clamp(x + ou, 0, w - 1), std::clamp(y + ov, 0, h - 1)) - a.at(x, y));
        }
    boxSum(eL, w, h, 4);
    boxSum(eM, w, h, 4);
    boxSum(eO, w, h, 4);
    const bool obj = ou || ov;
    for (size_t i = 0; i < n; ++i) { // 1 = the object's shift: inside its area, unless something else clearly matches better
        const float mn = std::min(eM[i], eL[i]);
        ko[i] = obj ? region.px[i] * std::clamp((2.f * mn + 1.5f - eO[i]) / (0.5f * mn + 0.5f), 0.f, 1.f) : 0.f;
    }
    boxSum(ko, w, h, 3);
    for (size_t i = 0; i < n; ++i) // 1 = keep local flow: only when it matches clearly better
        k[i] = std::clamp(3.f * (eM[i] - 2.f * eL[i] - 0.03f) / (eM[i] + 1e-4f), 0.f, 1.f); // margin: flat areas match anything
    { // wide, soft transitions: hard-edged patches of extra blur read as random smudges
        const int rk = std::max(3, w / 30);
        std::vector<float> onek(n, 1.f);
        boxSum(k, w, h, rk);
        boxSum(onek, w, h, rk);
        for (size_t i = 0; i < n; ++i) k[i] /= onek[i];
    }
    boxSum(one, w, h, 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = size_t(y) * w + x;
            float mu, mv; model(x, y, mu, mv);
            float t = k[i];
            float du = t * (f.u[i] - mu), dv = t * (f.v[i] - mv);
            // Cap how far local flow may stray from the camera: a stray match far off gave huge streaks out of nowhere.
            const float cap = 1.f + 0.15f * std::hypot(mu, mv), dl = std::hypot(du, dv);
            if (dl > cap) { du *= cap / dl; dv *= cap / dl; }
            f.u[i] = mu + du;
            f.v[i] = mv + dv;
            const float to = ko[i] / one[i];
            f.u[i] += to * (ou - f.u[i]);
            f.v[i] += to * (ov - f.v[i]);
        }
}

float flowError(const Gray& a, const Gray& b, const Flow& f)
{
    double s = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            size_t i = size_t(y) * a.w + x;
            s += std::fabs(b.sample(x + f.u[i], y + f.v[i]) - a.at(x, y));
        }
    return float(s / (double(a.w) * a.h));
}

std::vector<float> erodeMask(const std::vector<float>& m, int w, int h, int r)
{
    std::vector<float> box = m;
    boxSum(box, w, h, r);
    const float full = 0.98f * (2 * r + 1) * (2 * r + 1);
    std::vector<float> out(m.size());
    for (size_t i = 0; i < m.size(); ++i) out[i] = box[i] >= full ? m[i] : 0.f;
    return out;
}

void applyGuides(Flow& f, const std::vector<Guide>& guides, float radius)
{
    if (guides.empty() || radius <= 0) return;
    const float k = 1 / (2 * (radius / 2) * (radius / 2)); // gaussian, sigma = radius / 2
    for (int y = 0; y < f.h; ++y)
        for (int x = 0; x < f.w; ++x) {
            float sw = 0, su = 0, sv = 0, wMax = 0;
            for (const Guide& g : guides) {
                float w = std::exp(-((x - g.x) * (x - g.x) + (y - g.y) * (y - g.y)) * k);
                sw += w; su += w * g.u; sv += w * g.v; wMax = std::max(wMax, w);
            }
            if (sw < 1e-6f) continue;
            size_t i = size_t(y) * f.w + x;
            f.u[i] += wMax * (su / sw - f.u[i]);
            f.v[i] += wMax * (sv / sw - f.v[i]);
        }
}

Flow decodeVectors(const std::vector<float>& r, const std::vector<float>& g, int w, int h, float maxDisp, bool flipY)
{
    Flow f(w, h);
    for (size_t i = 0; i < f.u.size(); ++i) {
        f.u[i] = (r[i] - 0.5f) * 2 * maxDisp;
        f.v[i] = (g[i] - 0.5f) * 2 * maxDisp * (flipY ? -1 : 1);
    }
    return f;
}

Gray padWrap(const Gray& g, int p)
{
    Gray o(g.w + 2 * p, g.h);
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < o.w; ++x) o.at(x, y) = g.at(((x - p) % g.w + g.w) % g.w, y);
    return o;
}

Flow cropWrap(const Flow& f, int p)
{
    Flow o(f.w - 2 * p, f.h);
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x) {
            o.u[size_t(y) * o.w + x] = f.u[size_t(y) * f.w + x + p];
            o.v[size_t(y) * o.w + x] = f.v[size_t(y) * f.w + x + p];
        }
    return o;
}

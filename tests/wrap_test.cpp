// 360 video: a pan that crosses the left/right seam.
// 1) Tracking on the wrap-padded copy finds the motion right at the seam.
// 2) The smear carries a bright column across the seam onto the other edge.
#include "../src/blur.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
struct Pix { float alpha, red, green, blue; };

int main()
{
    const int W = 240, H = 120; const float D = 12;
    Gray a(W, H);
    std::srand(3);
    for (float& p : a.px) p = std::rand() / float(RAND_MAX);
    for (int pass = 0; pass < 3; ++pass) { // blur with wrap so the texture is seamless
        Gray o(W, H);
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            float s = 0;
            for (int d = -2; d <= 2; ++d) s += a.at((x + d + W) % W, y) + a.at(x, std::clamp(y + d, 0, H - 1));
            o.at(x, y) = s / 10;
        }
        a = o;
    }
    Gray b(W, H);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) b.at(x, y) = a.at(((x - int(D)) % W + W) % W, y);

    auto seamError = [&](const Flow& f) {
        double e = 0; int n = 0;
        for (int y = 10; y < H - 10; ++y) for (int x : {0, 1, 2, 3, W - 4, W - 3, W - 2, W - 1}) {
            e += std::hypot(f.u[y * W + x] - D, f.v[y * W + x]); ++n;
        }
        return e / n;
    };
    const int P = 32;
    double plain = seamError(computeFlow(a, b)), wrapped = seamError(cropWrap(computeFlow(padWrap(a, P), padWrap(b, P)), P));
    Flow mid = computeFlow(a, b);
    double midErr = 0; int mn = 0;
    for (int y = 10; y < H - 10; ++y) for (int x = 100; x < 140; ++x) { midErr += std::hypot(mid.u[y * W + x] - D, mid.v[y * W + x]); ++mn; }
    midErr /= mn;
    std::printf("seam tracking error: plain %.2f px, wrapped %.2f px (frame centre %.2f px)\n", plain, wrapped, midErr);

    // Bright column at the right edge moving right by 8 px.
    std::vector<Pix> src(W * H, Pix{1, 0, 0, 0}), dst(W * H);
    for (int y = 0; y < H; ++y) src[y * W + W - 1].red = 1;
    Shutter s; s.back = Flow(W, H); s.fwd = Flow(W, H);
    for (float& u : s.back.u) u = 8;  // pixel came from 8 px to the right (across the seam)
    for (float& u : s.fwd.u) u = -8;
    auto leftRed = [&](bool wrap) { s.wrap = wrap; smear(src.data(), W, dst.data(), W, W, H, s); return dst[60 * W + 3].red; };
    float noWrap = leftRed(false), withWrap = leftRed(true);
    std::printf("smear at x=3: no wrap %.3f, wrap %.3f\n", noWrap, withWrap);

    bool ok = wrapped < 2 * midErr + 0.2 && wrapped < plain && withWrap > 0.03f && noWrap < 0.001f;
    std::printf(ok ? "PASS\n" : "FAIL\n");
    return !ok;
}

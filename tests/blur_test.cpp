// A texture slides 12 px/frame to the right. With Blur Amount 1 each pixel should become the
// average of the texture over the 12 px it travels during the frame.
#include "../src/blur.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>

struct Pix { float alpha, red, green, blue; };

static Gray noise = [] { // blurred random noise: detail in every direction, not periodic (like real footage)
    Gray g(800, 400);
    std::srand(3);
    for (float& p : g.px) p = std::rand() / float(RAND_MAX);
    for (int pass = 0; pass < 3; ++pass) {
        Gray o(g.w, g.h);
        for (int y = 0; y < g.h; ++y) for (int x = 0; x < g.w; ++x) {
            float sum = 0;
            for (int d = -2; d <= 2; ++d) sum += g.sample(x + d, y) + g.sample(x, y + d);
            o.at(x, y) = sum / 10;
        }
        g = o;
    }
    return g;
}();
static float tex(float x, float y) { return noise.sample(x + 60, y + 20); }

int main()
{
    const int W = 640, H = 360; const float D = 12;
    auto frame = [&](float shift) {
        Gray g(W, H);
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) g.at(x, y) = tex(x - shift, y);
        return g;
    };
    Gray prev = frame(-D), cur = frame(0), next = frame(D);
    auto t0 = std::chrono::steady_clock::now();
    Shutter s;
    s.back = computeFlow(cur, prev); smoothFlow(s.back, cur, 6);
    s.fwd = computeFlow(cur, next); smoothFlow(s.fwd, cur, 6);
    for (Flow* f : {&s.back, &s.fwd}) { for (float& u : f->u) u *= 0.5f; for (float& v : f->v) v *= 0.5f; } // amount 1
    float mu = 0; for (float u : s.fwd.u) mu += u; std::printf("mean forward flow %.2f px (want %.2f)\n", mu / s.fwd.u.size(), D / 2);
    std::vector<Pix> src(W * H), dst(W * H);
    for (int i = 0; i < W * H; ++i) src[i] = {1, cur.px[i], cur.px[i], cur.px[i]};
    smear(src.data(), W, dst.data(), W, W, H, s);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    double err = 0, changed = 0; int n = 0;
    for (int y = 40; y < H - 40; ++y)
        for (int x = 40; x < W - 40; ++x) {
            float want = 0; const int K = 64;
            for (int k = 0; k < K; ++k) want += tex(x - D * (-0.5f + (k + 0.5f) / K), y) / K;
            err += std::fabs(dst[y * W + x].red - want);
            changed += std::fabs(dst[y * W + x].red - cur.at(x, y));
            ++n;
        }
    err /= n; changed /= n;
    bool ok = err < 0.2 * changed; // result much closer to the true blur than to the sharp frame
    std::printf("%s blur: mean error %.4f (blur changed pixels by %.4f), %.0f ms for 2 flows + smear\n",
                ok ? "PASS" : "FAIL", err, changed, ms);
    return ok ? 0 : 1;
}

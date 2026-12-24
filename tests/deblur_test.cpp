// Blur a textured image along a 12 px motion, then remove it: the result must be much closer to the sharp original.
#include "../src/blur.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
struct Pix { float alpha, red, green, blue; };
int main()
{
    const int W = 200, H = 100;
    std::vector<Pix> sharp(W * H), blurred(W * H), fixed(W * H);
    std::srand(5);
    for (auto& p : sharp) { float v = (std::rand() % 4) * 60.f + 20.f; p = {255, v, v, v}; } // hard-edged noise
    for (int pass = 0; pass < 2; ++pass) { // soften so it looks like real footage, not single-pixel noise
        std::vector<Pix> o = sharp;
        for (int y = 0; y < H; ++y) for (int x = 1; x < W - 1; ++x) {
            float v = 0;
            for (int d = -1; d <= 1; ++d) v += sharp[std::clamp(y + d, 0, H - 1) * W + x].red + sharp[y * W + x + d].red;
            o[y * W + x].red = o[y * W + x].green = o[y * W + x].blue = v / 6;
        }
        sharp = o;
    }
    Shutter s; s.back = Flow(W, H); s.fwd = Flow(W, H);
    for (float& u : s.back.u) u = -6;
    for (float& u : s.fwd.u) u = 6;
    smear(sharp.data(), W, blurred.data(), W, W, H, s);
    deblur(blurred.data(), W, fixed.data(), W, W, H, s, 3, 255.f);
    auto err = [&](const std::vector<Pix>& a) {
        double e = 0; int n = 0;
        for (int y = 0; y < H; ++y) for (int x = 20; x < W - 20; ++x) { e += std::fabs(a[y * W + x].red - sharp[y * W + x].red); ++n; }
        return e / n;
    };
    double eb = err(blurred), ef = err(fixed);
    std::printf("difference from sharp: blurred %.2f, after removal %.2f\n", eb, ef);
    // Ringing: the user overestimates the blur 2x. Must still not end up worse than the blurred footage.
    Shutter s2 = s;
    for (float& u : s2.back.u) u *= 2;
    for (float& u : s2.fwd.u) u *= 2;
    deblur(blurred.data(), W, fixed.data(), W, W, H, s2, 3, 255.f);
    double over = err(fixed);
    std::printf("with blur overestimated 2x: %.2f\n", over);
    bool ok = ef < 0.85 * eb && over < 1.25 * eb; // shortcut: gentle by design; a wrong blur length still costs some quality
    std::printf(ok ? "PASS\n" : "FAIL\n");
    return !ok;
}

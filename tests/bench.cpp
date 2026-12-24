// Times one render's worth of work (2 flows + smoothing + smear) at real video sizes.
#include "../src/gpu_smear.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
struct Pix { unsigned char alpha, red, green, blue; };
static double ms(std::chrono::steady_clock::time_point a) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); }
int main()
{
    for (int W : {1920, 3840}) {
        int H = W * 9 / 16, step = (W + 479) / 480;
        Gray g(W / step, H / step), o(W / step, H / step);
        std::srand(1);
        for (size_t i = 0; i < g.px.size(); ++i) { g.px[i] = std::rand() / float(RAND_MAX); }
        for (int y = 0; y < g.h; ++y) for (int x = 0; x < g.w; ++x) o.at(x, y) = g.sample(x - 3.f, y);
        auto t = std::chrono::steady_clock::now();
        Shutter s; s.step = step;
        s.back = computeFlow(g, o); smoothFlow(s.back, g, 6);
        s.fwd = computeFlow(g, o); smoothFlow(s.fwd, g, 6);
        double tf = ms(t);
        for (Flow* f : {&s.back, &s.fwd}) for (float& u : f->u) u = 10; // 10 px * step motion: a fast pan
        for (Flow* f : {&s.back, &s.fwd}) for (size_t i = 0; i < f->v.size(); ++i) f->v[i] = 3 * std::sin(i * 0.001f); // varied, so bugs show
        std::vector<Pix> src(size_t(W) * H), dst(src.size()), gdst(src.size());
        for (auto& p : src) p = {(unsigned char)std::rand(), (unsigned char)std::rand(), (unsigned char)std::rand(), (unsigned char)std::rand()};
        t = std::chrono::steady_clock::now();
        smear(src.data(), W, dst.data(), W, W, H, s);
        double tc = ms(t);
        gpuSmear(src.data(), W * 4, gdst.data(), W * 4, W, H, false, s); // first call compiles the shader
        t = std::chrono::steady_clock::now();
        bool ok = gpuSmear(src.data(), W * 4, gdst.data(), W * 4, W, H, false, s);
        double tg = ms(t);
        int maxDiff = 0;
        for (size_t i = 0; i < src.size(); ++i)
            maxDiff = std::max({maxDiff, std::abs(dst[i].red - gdst[i].red), std::abs(dst[i].alpha - gdst[i].alpha), std::abs(dst[i].blue - gdst[i].blue)});
        std::printf("%s %dx%d: flows %.0f ms, smear (%d px streak) CPU %.0f ms, GPU %.0f ms, max diff %d\n",
                    ok && maxDiff <= 1 ? "PASS" : "FAIL", W, H, tf, int(20 * step), tc, tg, maxDiff);
    }
}

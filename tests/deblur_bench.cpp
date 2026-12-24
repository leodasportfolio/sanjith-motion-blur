// Blur removal at 1080p: GPU vs CPU speed, and they must give the same picture.
#include "../src/gpu_smear.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
struct Pix { unsigned char alpha, red, green, blue; };
int main()
{
    const int W = 1920, H = 1080, step = 4;
    std::vector<Pix> src(W * H), cpu(W * H), gpu(W * H);
    std::srand(1);
    for (auto& p : src) { unsigned char v = std::rand() % 256; p = {255, v, v, v}; }
    Shutter s; s.step = step; s.back = Flow(W / step, H / step); s.fwd = Flow(W / step, H / step);
    for (size_t i = 0; i < s.fwd.u.size(); ++i) { s.fwd.u[i] = 2 + (i % 7) * 0.3f; s.fwd.v[i] = 1; s.back.u[i] = -s.fwd.u[i]; s.back.v[i] = -1; }
    deblur(src.data(), W, gpu.data(), W, 64, 64, s, 1, 255.f, 0.05f, &gpuSmearFloat); // warm-up: compiles the GPU shader
    auto t0 = std::chrono::steady_clock::now();
    deblur(src.data(), W, cpu.data(), W, W, H, s, 3, 255.f);
    auto t1 = std::chrono::steady_clock::now();
    deblur(src.data(), W, gpu.data(), W, W, H, s, 3, 255.f, 0.05f, &gpuSmearFloat);
    auto t2 = std::chrono::steady_clock::now();
    int maxDiff = 0;
    for (size_t i = 0; i < src.size(); ++i) maxDiff = std::max(maxDiff, std::abs(cpu[i].red - gpu[i].red));
    auto ms = [](auto a, auto b) { return int(std::chrono::duration<double, std::milli>(b - a).count()); };
    std::printf("1920x1080 blur removal: CPU %d ms, GPU %d ms, max diff %d\n", ms(t0, t1), ms(t1, t2), maxDiff);
    bool ok = maxDiff <= 2;
    std::printf(ok ? "PASS\n" : "FAIL\n");
    return !ok;
}

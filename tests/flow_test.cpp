// Moves a textured image by a known amount and checks the engine measures that motion.
#include "../src/flow.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

// Blurred random noise: has detail in every direction, like real footage.
static Gray texture(int w, int h)
{
    Gray g(w, h);
    std::srand(7);
    for (float& p : g.px) p = std::rand() / float(RAND_MAX);
    for (int pass = 0; pass < 3; ++pass) {
        Gray o(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                float s = 0;
                for (int d = -2; d <= 2; ++d) s += g.at(std::clamp(x + d, 0, w - 1), std::clamp(y + d / 2, 0, h - 1));
                o.at(x, y) = s / 5;
            }
        g = o;
    }
    return g;
}

static Gray shifted(const Gray& g, float dx, float dy)
{
    Gray o(g.w, g.h);
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) o.at(x, y) = g.sample(x - dx, y - dy);
    return o;
}

static bool check(float dx, float dy)
{
    Gray a = texture(320, 180), b = shifted(a, dx, dy);
    Flow f = computeFlow(a, b);
    std::vector<float> err;
    for (int y = 30; y < f.h - 30; ++y) // skip borders, where content leaves the frame
        for (int x = 30; x < f.w - 30; ++x) {
            size_t i = size_t(y) * f.w + x;
            err.push_back(std::hypot(f.u[i] - dx, f.v[i] - dy));
        }
    std::nth_element(err.begin(), err.begin() + err.size() / 2, err.end());
    float med = err[err.size() / 2];
    bool ok = med < 0.25f;
    std::printf("%s shift (%5.1f, %5.1f): median error %.3f px\n", ok ? "PASS" : "FAIL", dx, dy, med);
    return ok;
}

int main()
{
    bool ok = check(0, 0) & check(1.5f, -0.5f) & check(6.3f, 2.2f) & check(-18.f, 9.f) & check(40.f, -25.f); // last one: a fast gameplay whip pan
    return ok ? 0 : 1;
}

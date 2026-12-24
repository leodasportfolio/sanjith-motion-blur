// Two track points on a still flow: motion at each point must match it, and fade to nothing far away.
#include "../src/flow.h"
#include <cmath>
#include <cstdio>
int main()
{
    Flow f(200, 100);
    applyGuides(f, {{50, 50, 6, 0}, {150, 50, 0, -4}}, 20);
    auto at = [&](int x, int y, float& u, float& v) { u = f.u[y * f.w + x]; v = f.v[y * f.w + x]; };
    float u1, v1, u2, v2, u3, v3, u4, v4;
    at(50, 50, u1, v1); at(150, 50, u2, v2); at(100, 50, u3, v3); at(50, 0, u4, v4);
    std::printf("p1 %.3f,%.3f  p2 %.3f,%.3f  mid %.3f,%.3f  far %.3f,%.3f\n", u1, v1, u2, v2, u3, v3, u4, v4);
    bool ok = std::fabs(u1 - 6) < 0.01f && std::fabs(v2 + 4) < 0.01f && std::fabs(u3) < 0.01f && std::fabs(u4) < 0.1f;
    std::printf(ok ? "PASS\n" : "FAIL\n");
    return !ok;
}

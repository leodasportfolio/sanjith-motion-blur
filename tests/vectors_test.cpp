// A vector pass decodes to the right motion: 0.5 = still, 1 = +max, 0 = -max, and Flip Y inverts green.
#include "../src/flow.h"
#include <cmath>
#include <cstdio>
int main()
{
    std::vector<float> r = {0.5f, 1.f, 0.f, 0.75f}, g = {0.5f, 0.f, 1.f, 0.25f};
    Flow f = decodeVectors(r, g, 2, 2, 10, false), fl = decodeVectors(r, g, 2, 2, 10, true);
    const float wantU[] = {0, 10, -10, 5}, wantV[] = {0, -10, 10, -5};
    bool ok = true;
    for (int i = 0; i < 4; ++i) {
        ok &= std::fabs(f.u[i] - wantU[i]) < 1e-5f && std::fabs(f.v[i] - wantV[i]) < 1e-5f && std::fabs(fl.v[i] + wantV[i]) < 1e-5f;
        std::printf("px%d: %.2f,%.2f (flipped v %.2f)\n", i, f.u[i], f.v[i], fl.v[i]);
    }
    std::printf(ok ? "PASS\n" : "FAIL\n");
    return !ok;
}

// Wrong vectors in one patch of a uniform pan should snap back to the pan.
#include "flow.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
int main() {
    const int w = 160, h = 90;
    Gray big(w, h), a(w, h), b(w, h);
    srand(7); // random texture, so no wrong shift can match by accident
    for (float& p : big.px) p = rand() / float(RAND_MAX);
    // Pan of (5, 3): a(x, y) sits at (x + 5, y + 3) in b.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) { a.at(x, y) = big.at(x, y); b.at(x, y) = big.at(std::max(x - 5, 0), std::max(y - 3, 0)); }
    Flow f(w, h);
    for (size_t i = 0; i < f.u.size(); ++i) { f.u[i] = 5; f.v[i] = 3; }
    for (int y = 30; y < 50; ++y) for (int x = 60; x < 90; ++x) { f.u[size_t(y) * w + x] = 40; f.v[size_t(y) * w + x] = -30; }
    fitCameraMotion(f, a, b);
    float e = std::hypot(f.u[40 * w + 75] - 5, f.v[40 * w + 75] - 3);
    printf("%s camera fit: bad patch error %.2f px\n", e < 1 ? "PASS" : "FAIL", e);
    return e < 1 ? 0 : 1;
}

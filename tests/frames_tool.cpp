// Runs the plugin's motion + smear on two real frames (P6 PPM): frames_tool prev.ppm cur.ppm out.ppm [amount]
#include "../src/blur.h"
#include <cstdio>
#include <cstdlib>
#include <string>
struct Px { float red, green, blue, alpha; };
static std::vector<Px> load(const char* p, int& w, int& h) {
    FILE* f = fopen(p, "rb"); int mx; if (!f || fscanf(f, "P6 %d %d %d", &w, &h, &mx) != 3) { fprintf(stderr, "bad %s\n", p); exit(1); }
    fgetc(f); std::vector<unsigned char> b(size_t(w) * h * 3); fread(b.data(), 1, b.size(), f); fclose(f);
    std::vector<Px> o(size_t(w) * h); for (size_t i = 0; i < o.size(); ++i) o[i] = {float(b[3*i]), float(b[3*i+1]), float(b[3*i+2]), 255.f}; return o;
}
static Gray gray(const std::vector<Px>& im, int w, int h, int step) {
    Gray g(w / step, h / step);
    for (int y = 0; y < g.h; ++y) for (int x = 0; x < g.w; ++x) { float s = 0;
        for (int dy = 0; dy < step; ++dy) for (int dx = 0; dx < step; ++dx) { const Px& p = im[size_t(y*step+dy)*w + x*step+dx]; s += (0.299f*p.red + 0.587f*p.green + 0.114f*p.blue) / 255.f; }
        g.at(x, y) = s / (step*step); }
    return g;
}
int main(int argc, char** argv) {
    int w, h, w2, h2; auto prev = load(argv[1], w, h); auto cur = load(argv[2], w2, h2);
    float amt = argc > 4 ? std::atof(argv[4]) : 0.5f;
    int step = std::max(1, (w + 479) / 480);
    Gray gc = gray(cur, w, h, step), gp = gray(prev, w, h, step);
    Flow f = computeFlow(gc, gp); if (!getenv("NOSMOOTH")) smoothFlow(f, gc, 6); if (!getenv("NOFIT")) fitCameraMotion(f, gc, gp);
    double m = 0, mxv = 0; for (size_t i = 0; i < f.u.size(); ++i) { double l = std::hypot(f.u[i], f.v[i]) * step; m += l; mxv = std::max(mxv, l); }
    printf("step=%d flow to prev: mean %.2f px, max %.2f px (full res of input)\n", step, m / f.u.size(), mxv);
    { std::vector<float> ls; for (size_t i = 0; i < f.u.size(); ++i) ls.push_back(std::hypot(f.u[i], f.v[i]) * step);
      std::sort(ls.begin(), ls.end()); printf("median %.2f px, 90th %.2f px\n", ls[ls.size()/2], ls[ls.size()*9/10]);
      FILE* m = fopen("/tmp/mag.pgm", "wb"); fprintf(m, "P5 %d %d 255\n", f.w, f.h);
      for (size_t i = 0; i < f.u.size(); ++i) fputc(int(std::min(255.0, double(std::hypot(f.u[i], f.v[i])) * step * 2)), m); fclose(m); }
    Shutter s; s.step = step; s.back = f; s.fwd = f;
    for (float& u : s.back.u) u *= amt / 2; for (float& v : s.back.v) v *= amt / 2;
    for (float& u : s.fwd.u) u *= -amt / 2; for (float& v : s.fwd.v) v *= -amt / 2;
    std::vector<Px> out(cur.size()); smear(cur.data(), w, out.data(), w, w, h, s);
    FILE* o = fopen(argv[3], "wb"); fprintf(o, "P6 %d %d 255\n", w, h);
    for (auto& p : out) { unsigned char c[3] = {(unsigned char)std::lround(p.red), (unsigned char)std::lround(p.green), (unsigned char)std::lround(p.blue)}; fwrite(c, 1, 3, o); }
    fclose(o);
}

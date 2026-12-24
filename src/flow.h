// Dense optical flow: for every pixel, how far it moved between two frames.
#pragma once
#include <vector>

struct Gray {
    int w = 0, h = 0;
    std::vector<float> px; // luminance 0..1, row-major
    Gray() = default;
    Gray(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * h_, 0.f) {}
    float& at(int x, int y) { return px[size_t(y) * w + x]; }
    float at(int x, int y) const { return px[size_t(y) * w + x]; }
    float sample(float x, float y) const; // bilinear, edge-clamped
};

struct Flow {
    int w = 0, h = 0;
    std::vector<float> u, v; // displacement in pixels: frame A pixel (x,y) is at (x+u, y+v) in frame B
    Flow() = default;
    Flow(int w_, int h_) : w(w_), h(h_), u(size_t(w_) * h_, 0.f), v(size_t(w_) * h_, 0.f) {}
};

// Coarse-to-fine Lucas-Kanade. Finds where each pixel of `a` went in `b`.
// mask (same size as a, 0..1): measure only the motion of the masked layer; elsewhere the result is
// unreliable, so follow with smoothFlow using the same mask.
Flow computeFlow(const Gray& a, const Gray& b, const Gray* mask = nullptr);

// Bilinear lookup of the flow at a fractional position (for using a low-res flow on a full-res frame).
void sampleFlow(const Flow& f, float x, float y, float& u, float& v);

// Replaces each vector with a texture-weighted average over a (2r+1)^2 window: fills flat areas
// (sky, road) from nearby detailed areas, removing blocky noise. Bigger r = smoother motion.
// mask (same size as f, 0..1): only average motion inside the mask, and spread it a little outside.
void smoothFlow(Flow& f, const Gray& a, int r, const std::vector<float>* mask = nullptr);

// Fits one smooth camera move (affine) to the flow, ignoring outliers, and uses it everywhere except
// where the local flow matches frame b clearly better (things moving on their own, like the gun).
// Removes the wavy "melted" look that noisy flow gives on fast pans. mask: fit only inside it.
void fitCameraMotion(Flow& f, const Gray& a, const Gray& b, const std::vector<float>* mask = nullptr);

// Mean brightness mismatch after following the flow (0..1). High = frames don't match (a cut).
float flowError(const Gray& a, const Gray& b, const Flow& f);

// Shrinks a 0..1 mask by r pixels. Motion measured right at a layer's outline mixes both layers,
// so each layer's motion is taken from a little inside it.
std::vector<float> erodeMask(const std::vector<float>& m, int w, int h, int r);

// A track point the user animated: at (x, y) it moves by (u, v) toward the neighbour frame. Flow-grid pixels.
struct Guide { float x, y, u, v; };

// Pulls the flow toward the track points' motion. Full strength at a point, fading out by ~radius pixels.
// Several points nearby are averaged by closeness.
void applyGuides(Flow& f, const std::vector<Guide>& guides, float radius);

// Motion from a 3D render's vector pass: red = horizontal, green = vertical, 0.5 = still,
// 0 / 1 = maxDisp pixels left / right (up / down). r, g are 0..1 on the flow grid. maxDisp in flow-grid pixels.
// Returns motion to the next frame. flipY for renderers whose green points up.
Flow decodeVectors(const std::vector<float>& r, const std::vector<float>& g, int w, int h, float maxDisp, bool flipY);

// 360 video: adds p columns on each side copied from the opposite edge, so motion across the seam
// can be tracked. cropWrap removes them again from the result.
Gray padWrap(const Gray& g, int p);
Flow cropWrap(const Flow& f, int p);

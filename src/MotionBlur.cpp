// Sanjith Motion Blur — Premiere Pro / After Effects effect.
// Measures motion between frames (optical flow) and smears each pixel along its path.

#include "AEConfig.h"
#include "entry.h"
#include "AE_Effect.h"
#include "AE_EffectCB.h"
#include "AE_Macros.h"
#include "Param_Utils.h"
#include "AE_EffectCBSuites.h"
#include "AEGP_SuiteHandler.h"
#include "flow.h"
#include "gpu_smear.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <tuple>

#define NAME "Sanjith Motion Blur"
#define MATCH_NAME "SNJT MotionBlur"
#define CATEGORY "Sanjith"
#define MAJOR_VERSION 0
#define MINOR_VERSION 1

// Same layout and order as RSMB Pro's controls. Each track point has 3 params: Use, Pos, Color.
enum { P_INPUT = 0,
       P_GPU_TOPIC, P_USE_GPU, P_LESS_GPU_MEM, P_GPU_END,
       P_DISPLAY, P_AMOUNT,
       P_TRACK_TOPIC, P_ALT_SRC, P_TRACK_FRAME, P_TRACK_ENHANCE, P_TRACK_RGBA, P_WRAP, P_TRACK_END,
       P_DRAW_GEOM,
       P_BG_TOPIC, P_SENSITIVITY, P_BG_IMAGE_TRACK, P_BG_END,
       P_FG_TOPIC, P_FG_AMOUNT, P_FG_SENSITIVITY, P_FG_IMAGE_TRACK, P_MATTE, P_MATTE_CHANNEL, P_MATTE_SHRINK, P_FG_END,
       P_ALPHA_BOOST,
       P_POINTS_TOPIC, P_POINT0, P_POINTS_END = P_POINT0 + 36,
       P_EXTRA_TOPIC, P_POINT_RADIUS, P_VECTORS, P_VECTOR_MAX, P_VECTOR_FLIP_Y, P_DEPTH_SPLIT, P_MIN_MOTION, P_EVEN_BLUR, P_EXTRA_END,
       P_NUM };
static const int N_POINTS = 12;
// Disk ids: never renumber. Retired: 4 (old Display), 6 (Track Channels popup), 7 (Use GPU checkbox),
// 9 (Matte Channel), 10 (Background Blur Amount), 12 (Track Points count).
enum { ID_AMOUNT = 1, ID_SENSITIVITY, ID_TRACK_FRAME, ID_TRACK_ENHANCE = 5, ID_MATTE = 8, ID_ALPHA_BOOST = 11,
       ID_POINT_RADIUS = 13, ID_POINT0, ID_VECTORS = ID_POINT0 + 12, ID_VECTOR_MAX, ID_VECTOR_FLIP_Y, ID_DEPTH_SPLIT, ID_WRAP,
       ID_DISPLAY, ID_USE_GPU, ID_LESS_GPU_MEM, ID_ALT_SRC, ID_TRACK_RGBA, ID_DRAW_GEOM, ID_BG_IMAGE_TRACK,
       ID_FG_AMOUNT, ID_FG_SENSITIVITY, ID_FG_IMAGE_TRACK, ID_MATTE_CHANNEL, ID_MATTE_SHRINK,
       ID_GPU_TOPIC, ID_GPU_END, ID_TRACK_TOPIC, ID_TRACK_END, ID_BG_TOPIC, ID_BG_END, ID_FG_TOPIC, ID_FG_END,
       ID_POINTS_TOPIC, ID_POINTS_END, ID_EXTRA_TOPIC, ID_EXTRA_END,
       ID_POINT_USE0, ID_POINT_COLOR0 = ID_POINT_USE0 + 12, ID_MIN_MOTION = ID_POINT_COLOR0 + 12, ID_EVEN_BLUR };
enum { TRACK_AUTO = 1, TRACK_PREVIOUS, TRACK_NEXT };
enum { DISPLAY_RESULT = 1, DISPLAY_UNBLURRED, DISPLAY_FG, DISPLAY_BG, DISPLAY_VECTORS };
enum { GEOM_NONE = 1, GEOM_ALL, GEOM_FG, GEOM_BG };
enum { USE_NONE = 1, USE_FG, USE_BG };
enum { GPU_OFF = 1, GPU_ON };
enum { ENHANCE_NONE = 1, ENHANCE_DELINEARIZE };
enum { MATTE_ALPHA = 1, MATTE_LUMA, CH_RED, CH_GREEN, CH_BLUE }; // readMatte channels
static const int kMatteChan[] = {CH_RED, CH_GREEN, CH_BLUE, MATTE_ALPHA}; // "FG1: Matte Chan" popup order
static const int FLOW_MAX_WIDTH = 480; // motion is measured on a downscaled copy for speed

static PF_Err About(PF_InData* in_data, PF_OutData* out_data)
{
    AEGP_SuiteHandler suites(in_data->pica_basicP);
    suites.ANSICallbacksSuite1()->sprintf(out_data->return_msg, "%s v%d.%d\rOptical-flow motion blur.",
                                          NAME, MAJOR_VERSION, MINOR_VERSION);
    return PF_Err_NONE;
}

static PF_Err GlobalSetup(PF_OutData* out_data)
{
    out_data->my_version = PF_VERSION(MAJOR_VERSION, MINOR_VERSION, 0, PF_Stage_DEVELOP, 1);
    out_data->out_flags = PF_OutFlag_DEEP_COLOR_AWARE | PF_OutFlag_NON_PARAM_VARY | PF_OutFlag_WIDE_TIME_INPUT; // reads neighbour frames: without WIDE_TIME, Premiere renders hand back a stale frame
    return PF_Err_NONE;
}

static PF_Err ParamsSetup(PF_InData* in_data, PF_OutData* out_data)
{
    PF_Err err = PF_Err_NONE;
    PF_ParamDef def;

    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("GPU Settings", ID_GPU_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Use GPU", 2, GPU_ON, "OFF|ON", ID_USE_GPU);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOXX("Less GPU Mem", TRUE, 0, ID_LESS_GPU_MEM); // shortcut: layout parity only, GPU path already holds one frame
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_GPU_END);

    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Display", 5, DISPLAY_RESULT, "Color Src Blurred|Color Src UnBlurred|FG 1 Blurred|BG Blurred|Motion Vectors", ID_DISPLAY);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Main_BG: Blur Amt", -2, 10, -2, 10, 0.5, PF_Precision_HUNDREDTHS, 0, 0, ID_AMOUNT);

    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("Track Settings", ID_TRACK_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_LAYER("Alt Motion Src", PF_LayerDefault_NONE, ID_ALT_SRC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Track Frame", 3, TRACK_AUTO, "Auto|Previous|Next", ID_TRACK_FRAME);
    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Track Enhance", 2, ENHANCE_NONE, "None|Delinearize", ID_TRACK_ENHANCE);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOXX("Track RGB+A", FALSE, 0, ID_TRACK_RGBA);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOXX("360 Video", FALSE, 0, ID_WRAP);
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_TRACK_END);

    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("Draw Geom", 4, GEOM_NONE, "None|All|FG1|Main_BG", ID_DRAW_GEOM);

    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("Main_BG Settings", ID_BG_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Main_BG: Sensitivity", 0, 100, 0, 100, 70, PF_Precision_HUNDREDTHS, 0, 0, ID_SENSITIVITY);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOXX("Main_BG: Image Track", TRUE, 0, ID_BG_IMAGE_TRACK);
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_BG_END);

    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("FG1 Settings", ID_FG_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("FG1: Blur Amt", -2, 10, -2, 10, 0.5, PF_Precision_HUNDREDTHS, 0, 0, ID_FG_AMOUNT);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("FG1: Sensitivity", 0, 100, 0, 100, 70, PF_Precision_HUNDREDTHS, 0, 0, ID_FG_SENSITIVITY);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOXX("FG1: Image Track", TRUE, 0, ID_FG_IMAGE_TRACK);
    AEFX_CLR_STRUCT(def);
    PF_ADD_LAYER("FG1: Matte", PF_LayerDefault_NONE, ID_MATTE);
    AEFX_CLR_STRUCT(def);
    PF_ADD_POPUP("FG1: Matte Chan", 4, 1, "Red|Green|Blue|Alpha", ID_MATTE_CHANNEL);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("FG1: Inv Matte Shrink", 0, 100, 0, 20, 0, PF_Precision_HUNDREDTHS, 0, 0, ID_MATTE_SHRINK);
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_FG_END);

    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Boost FG Alpha", 1, 8, 1, 4, 1, PF_Precision_HUNDREDTHS, 0, 0, ID_ALPHA_BOOST);

    // Track points: drag onto an object and keyframe it to follow; its motion guides the tracker for its layer.
    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("Track Points", ID_POINTS_TOPIC);
    static const PF_Pixel kPointColor[N_POINTS] = { // alpha, red, green, blue
        {255, 0, 255, 0}, {255, 0, 0, 255}, {255, 255, 255, 255}, {255, 255, 255, 0}, {255, 255, 0, 255}, {255, 0, 255, 255},
        {255, 250, 128, 114}, {255, 144, 238, 144}, {255, 173, 216, 230}, {255, 255, 165, 0}, {255, 191, 255, 0}, {255, 128, 0, 128}};
    for (int i = 0; i < N_POINTS; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "Pt %d: Use", i + 1);
        AEFX_CLR_STRUCT(def);
        PF_ADD_POPUP(name, 3, USE_NONE, "Don't Use|FG 1|Main_BG Layer", ID_POINT_USE0 + i);
        std::snprintf(name, sizeof name, "Pt %d: Pos", i + 1);
        AEFX_CLR_STRUCT(def);
        PF_ADD_POINT(name, 50, 50, FALSE, ID_POINT0 + i);
        std::snprintf(name, sizeof name, "Pt %d: Color", i + 1);
        AEFX_CLR_STRUCT(def);
        PF_ADD_COLOR(name, kPointColor[i].red, kPointColor[i].green, kPointColor[i].blue, ID_POINT_COLOR0 + i);
    }
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_POINTS_END);

    // Ours, not in RSMB: point reach, and vectors + depth from a 3D render (blue = depth, white = near).
    AEFX_CLR_STRUCT(def);
    PF_ADD_TOPIC("Extra", ID_EXTRA_TOPIC);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Track Point Radius", 1, 2000, 10, 500, 100, PF_Precision_INTEGER, 0, 0, ID_POINT_RADIUS);
    AEFX_CLR_STRUCT(def);
    PF_ADD_LAYER("Motion Vectors Layer", PF_LayerDefault_NONE, ID_VECTORS);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Vector Max Displacement", 1, 2000, 1, 256, 64, PF_Precision_TENTHS, 0, 0, ID_VECTOR_MAX);
    AEFX_CLR_STRUCT(def);
    PF_ADD_CHECKBOXX("Flip Vector Y", FALSE, 0, ID_VECTOR_FLIP_Y);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Depth Split", 0, 1, 0, 1, 0, PF_Precision_HUNDREDTHS, 0, 0, ID_DEPTH_SPLIT);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Min Motion (px)", 0, 200, 0, 50, 0, PF_Precision_TENTHS, 0, 0, ID_MIN_MOTION);
    AEFX_CLR_STRUCT(def);
    PF_ADD_FLOAT_SLIDERX("Even Blur", 0, 100, 0, 100, 0, PF_Precision_INTEGER, 0, 0, ID_EVEN_BLUR);
    AEFX_CLR_STRUCT(def);
    PF_END_TOPIC(ID_EXTRA_END);

    out_data->num_params = P_NUM;
    return err;
}

// Luminance of a frame, shrunk by an integer factor (block average).
// delinearize: lifts dark tones (gamma 2.2) so motion in shadows of linear/log footage gets tracked.
// withAlpha: mixes in the alpha channel so the outline of a transparent layer is tracked too.
static Gray toGray(const PF_EffectWorld& w, int step, bool delinearize, bool withAlpha)
{
    Gray g(std::max(1, w.width / step), std::max(1, w.height / step));
    const bool deep = PF_WORLD_IS_DEEP(&w);
    auto lum = [&](float r, float gr, float b, float a, float maxc) {
        float l = (0.299f * r + 0.587f * gr + 0.114f * b) / maxc;
        if (delinearize) l = std::pow(std::max(l, 0.f), 1 / 2.2f);
        return withAlpha ? 0.75f * l + 0.25f * a / maxc : l;
    };
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            float sum = 0;
            for (int dy = 0; dy < step; ++dy) {
                const char* row = (const char*)w.data + size_t(y * step + dy) * w.rowbytes;
                for (int dx = 0; dx < step; ++dx) {
                    int px = x * step + dx;
                    if (deep) {
                        const PF_Pixel16& p = ((const PF_Pixel16*)row)[px];
                        sum += lum(p.red, p.green, p.blue, p.alpha, float(PF_MAX_CHAN16));
                    } else {
                        const PF_Pixel8& p = ((const PF_Pixel8*)row)[px];
                        sum += lum(p.red, p.green, p.blue, p.alpha, float(PF_MAX_CHAN8));
                    }
                }
            }
            g.at(x, y) = sum / (step * step);
        }
    return g;
}

// Hue = direction, brightness = speed (full brightness at 40 px of motion per frame).
static void vectorColor(float u, float v, float& r, float& g, float& b)
{
    float mag = std::min(1.f, std::hypot(u, v) / 40.f);
    float hue = (std::atan2(v, u) / float(M_PI) + 1.f) * 3.f; // 0..6
    float x = 1.f - std::fabs(std::fmod(hue, 2.f) - 1.f);
    float c[6][3] = {{1, x, 0}, {x, 1, 0}, {0, 1, x}, {0, x, 1}, {x, 0, 1}, {1, 0, x}};
    int k = std::min(5, int(hue));
    r = c[k][0] * mag; g = c[k][1] * mag; b = c[k][2] * mag;
}

// Fetches the frame `dir` steps away (-1 previous, +1 next). False at clip ends or size mismatch.
static bool checkoutNeighbor(PF_InData* in_data, int layer, int dir, const PF_EffectWorld& cur, PF_ParamDef& p)
{
    AEFX_CLR_STRUCT(p);
    PF_Err err = PF_CHECKOUT_PARAM(in_data, layer, in_data->current_time + dir * in_data->time_step,
                                   in_data->time_step, in_data->time_scale, &p);
    if (err) return false;
    if (p.u.ld.data && p.u.ld.width == cur.width && p.u.ld.height == cur.height) return true;
    PF_CHECKIN_PARAM(in_data, &p);
    return false;
}

// Foreground coverage (0..1) at full frame size, read from the matte layer (which may be another size).
static std::vector<float> readMatte(const PF_EffectWorld& m, int w, int h, int channel)
{
    std::vector<float> out(size_t(w) * h);
    const bool deep = PF_WORLD_IS_DEEP(&m);
    for (int y = 0; y < h; ++y) {
        const char* row = (const char*)m.data + size_t(std::min(m.height - 1, y * m.height / h)) * m.rowbytes;
        for (int x = 0; x < w; ++x) {
            int mx = std::min(m.width - 1, x * m.width / w);
            float r, g, b, a, maxc;
            if (deep) { const PF_Pixel16& p = ((const PF_Pixel16*)row)[mx]; r = p.red; g = p.green; b = p.blue; a = p.alpha; maxc = PF_MAX_CHAN16; }
            else { const PF_Pixel8& p = ((const PF_Pixel8*)row)[mx]; r = p.red; g = p.green; b = p.blue; a = p.alpha; maxc = PF_MAX_CHAN8; }
            float c = channel == MATTE_LUMA ? 0.299f * r + 0.587f * g + 0.114f * b : channel == CH_RED ? r : channel == CH_GREEN ? g : channel == CH_BLUE ? b : a;
            out[size_t(y) * w + x] = std::min(1.f, c / maxc);
        }
    }
    return out;
}

// Block-average a full-size matte down to the motion grid.
static Gray shrinkMatte(const std::vector<float>& m, int w, int h, int step, int gw, int gh)
{
    Gray g(gw, gh);
    for (int y = 0; y < gh; ++y)
        for (int x = 0; x < gw; ++x) {
            float s = 0;
            for (int dy = 0; dy < step; ++dy)
                for (int dx = 0; dx < step; ++dx) s += m[size_t(std::min(h - 1, y * step + dy)) * w + std::min(w - 1, x * step + dx)];
            g.at(x, y) = s / (step * step);
        }
    return g;
}

static void scaleFlow(Flow& f, float k)
{
    for (float& u : f.u) u *= k;
    for (float& v : f.v) v *= k;
}

// One layer alone: the frame with alpha cut to the matte (or its inverse), then smeared. No matte: the whole frame
// is Main_BG, so FG 1 is empty. shortcut: straight alpha, so colour from the other layer can tint the streak edges.
template <class Pix>
static void smearLayer(const Pix* src, size_t srcRowPix, Pix* dst, size_t dstRowPix, int w, int h, const Shutter& s,
                       const std::vector<float>& matte, bool fgLayer)
{
    std::vector<Pix> cut(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            Pix p = src[size_t(y) * srcRowPix + x];
            const float m = matte.empty() ? 0.f : matte[size_t(y) * w + x];
            p.alpha = decltype(p.alpha)(p.alpha * (fgLayer ? m : 1 - m) + 0.5f);
            cut[size_t(y) * w + x] = p;
        }
    smear(cut.data(), size_t(w), dst, dstRowPix, w, h, s);
}

// Draw Geom: a ring in each point's colour where it sits now, for the points on the chosen layer.
static void drawGeom(PF_InData* in_data, PF_ParamDef* params[], PF_LayerDef* out, int geom)
{
    const bool deep = PF_WORLD_IS_DEEP(out);
    const int r = std::max(4, out->width / 200);
    for (int i = 0; i < N_POINTS; ++i) {
        const int use = params[P_POINT0 + 3 * i]->u.pd.value;
        if (use == USE_NONE || (geom == GEOM_FG && use != USE_FG) || (geom == GEOM_BG && use != USE_BG)) continue;
        const PF_PointDef& pt = params[P_POINT0 + 3 * i + 1]->u.td;
        const PF_Pixel c = params[P_POINT0 + 3 * i + 2]->u.cd.value;
        const int cx = int(FIX_2_FLOAT(pt.x_value)), cy = int(FIX_2_FLOAT(pt.y_value));
        for (int y = cy - r - 1; y <= cy + r + 1; ++y)
            for (int x = cx - r - 1; x <= cx + r + 1; ++x) {
                if (x < 0 || y < 0 || x >= out->width || y >= out->height) continue;
                const float d = std::hypot(float(x - cx), float(y - cy));
                if (std::fabs(d - r) > 1.f && d > 1.5f) continue; // ring plus a centre dot
                char* row = (char*)out->data + size_t(y) * out->rowbytes;
                if (deep) ((PF_Pixel16*)row)[x] = {PF_MAX_CHAN16, A_u_short(c.red * 128.5f), A_u_short(c.green * 128.5f), A_u_short(c.blue * 128.5f)};
                else ((PF_Pixel8*)row)[x] = {PF_MAX_CHAN8, c.red, c.green, c.blue};
            }
    }
    (void)in_data;
}

// Our own copy of recent frames (grey, tracking size). Premiere's full renders ("Render In to Out", export)
// answer every request for the input layer at another time with the clip's first frame, so neighbours
// come from here instead: frames are rendered in order, so the previous one is usually already cached.
// shortcut: keyed by time + size only, so two clips of the same size rendering at once could mix; key by clip if that happens.
using FrameKey = std::tuple<A_long, A_u_long, int, int>; // time, time scale, width, height
static std::mutex gFramesMu;
static std::condition_variable gFramesCv;
static std::map<FrameKey, Gray> gFrames;

static void rememberFrame(const FrameKey& k, const Gray& g)
{
    std::lock_guard<std::mutex> lock(gFramesMu);
    gFrames[k] = g;
    while (gFrames.size() > 48) { // drop the frame furthest in time from this one
        auto far = std::max_element(gFrames.begin(), gFrames.end(), [&](const auto& a, const auto& b) {
            return std::abs(std::get<0>(a.first) - std::get<0>(k)) < std::abs(std::get<0>(b.first) - std::get<0>(k)); });
        gFrames.erase(far);
    }
    gFramesCv.notify_all();
}

// Waits briefly for a frame another render thread may still be working on.
static bool recallFrame(const FrameKey& k, Gray& out, int waitMs)
{
    std::unique_lock<std::mutex> lock(gFramesMu);
    if (!gFramesCv.wait_for(lock, std::chrono::milliseconds(waitMs), [&] { return gFrames.count(k) > 0; })) return false;
    out = gFrames[k];
    return true;
}

static PF_Err Render(PF_InData* in_data, PF_ParamDef* params[], PF_LayerDef* output)
{
    AEGP_SuiteHandler suites(in_data->pica_basicP);
    const PF_EffectWorld& cur = params[P_INPUT]->u.ld;
    const float amount = float(params[P_AMOUNT]->u.fs_d.value);      // whole frame, or the background with a matte
    const float fgAmount = float(params[P_FG_AMOUNT]->u.fs_d.value);
    const int track = params[P_TRACK_FRAME]->u.pd.value;
    const int display = params[P_DISPLAY]->u.pd.value;
    const bool showVectors = display == DISPLAY_VECTORS;
    const int geom = params[P_DRAW_GEOM]->u.pd.value;
    const bool delinearize = params[P_TRACK_ENHANCE]->u.pd.value == ENHANCE_DELINEARIZE;
    const bool withAlpha = params[P_TRACK_RGBA]->u.bd.value != 0;
    const bool useGpu = params[P_USE_GPU]->u.pd.value == GPU_ON;
    const int matteChan = kMatteChan[std::clamp(int(params[P_MATTE_CHANNEL]->u.pd.value), 1, 4) - 1];
    const float boost = float(params[P_ALPHA_BOOST]->u.fs_d.value);
    const bool bgImageTrack = params[P_BG_IMAGE_TRACK]->u.bd.value != 0, fgImageTrack = params[P_FG_IMAGE_TRACK]->u.bd.value != 0;
    auto radiusOf = [](float sens) { return int(std::lround(2 + (100 - sens) * 0.14f)); }; // lower sensitivity = smoother motion
    const int smoothR = radiusOf(float(params[P_SENSITIVITY]->u.fs_d.value));
    const int fgSmoothR = radiusOf(float(params[P_FG_SENSITIVITY]->u.fs_d.value));
    // Plain row copy: Premiere's WorldTransform copy returned error 516 on adjustment layers.
    auto passThrough = [&] {
        const size_t bytes = size_t(std::min(cur.width, output->width)) * (PF_WORLD_IS_DEEP(output) ? sizeof(PF_Pixel16) : sizeof(PF_Pixel8));
        for (int y = 0; y < std::min(cur.height, output->height); ++y)
            std::memcpy((char*)output->data + size_t(y) * output->rowbytes, (const char*)cur.data + size_t(y) * cur.rowbytes, bytes);
        return PF_Err(PF_Err_NONE);
    };
    auto finish = [&](PF_Err e) { if (!e && geom != GEOM_NONE) drawGeom(in_data, params, output, geom); return e; };
    if (display == DISPLAY_UNBLURRED || (amount == 0 && fgAmount == 0 && !showVectors && boost == 1)) return finish(passThrough());

    // Track on the Alt Motion Src layer when one is set (same size only, so the motion lines up with this layer).
    int trackLayer = P_INPUT;
    PF_ParamDef alt;
    AEFX_CLR_STRUCT(alt);
    bool altOut = !PF_CHECKOUT_PARAM(in_data, P_ALT_SRC, in_data->current_time, in_data->time_step, in_data->time_scale, &alt);
    if (altOut && alt.u.ld.data && alt.u.ld.width == cur.width && alt.u.ld.height == cur.height) trackLayer = P_ALT_SRC;
    const PF_EffectWorld& src = trackLayer == P_ALT_SRC ? alt.u.ld : cur;

    // Measure motion toward the previous and/or next frame, on a downscaled grey copy.
    const int step = std::max(1, (cur.width + FLOW_MAX_WIDTH - 1) / FLOW_MAX_WIDTH);
    const Gray g = toGray(src, step, delinearize, withAlpha);
    if (altOut) PF_CHECKIN_PARAM(in_data, &alt);
    auto keyAt = [&](A_long t) { return FrameKey(t, in_data->time_scale, g.w, g.h); };
    rememberFrame(keyAt(in_data->current_time), g);
    // Does Premiere hand back the right frame when asked? Ask for this one and compare.
    bool hostFramesOk = false;
    {
        PF_ParamDef p;
        if (checkoutNeighbor(in_data, trackLayer, 0, cur, p)) {
            const Gray h = toGray(p.u.ld, step, delinearize, withAlpha);
            PF_CHECKIN_PARAM(in_data, &p);
            double diff = 0;
            for (size_t i = 0; i < g.px.size(); ++i) diff += std::fabs(g.px[i] - h.px[i]);
            hostFramesOk = diff / std::max<size_t>(1, g.px.size()) < 0.01;
        }
    }

    // Optional foreground matte: foreground and background get their own motion and blur.
    std::vector<float> matte;
    {
        PF_ParamDef mp;
        AEFX_CLR_STRUCT(mp);
        if (!PF_CHECKOUT_PARAM(in_data, P_MATTE, in_data->current_time, in_data->time_step, in_data->time_scale, &mp)) {
            if (mp.u.ld.data) matte = readMatte(mp.u.ld, cur.width, cur.height, matteChan);
            PF_CHECKIN_PARAM(in_data, &mp);
        }
    }
    // Optional vector pass: motion comes from the render instead of tracking.
    std::vector<float> vecR, vecG;
    {
        PF_ParamDef vp;
        AEFX_CLR_STRUCT(vp);
        if (!PF_CHECKOUT_PARAM(in_data, P_VECTORS, in_data->current_time, in_data->time_step, in_data->time_scale, &vp)) {
            if (vp.u.ld.data) {
                vecR = readMatte(vp.u.ld, g.w, g.h, CH_RED);
                vecG = readMatte(vp.u.ld, g.w, g.h, CH_GREEN);
                const float split = float(params[P_DEPTH_SPLIT]->u.fs_d.value);
                if (split > 0 && matte.empty()) { // depth at or above the split = foreground
                    matte = readMatte(vp.u.ld, cur.width, cur.height, CH_BLUE);
                    for (float& m : matte) m = m >= split ? 1.f : 0.f;
                }
            }
            PF_CHECKIN_PARAM(in_data, &vp);
        }
    }
    const bool hasVectors = !vecR.empty();
    const bool hasMatte = !matte.empty();
    Gray fgMask, bgMask; // on the motion grid, shrunk 2 px so outline pixels (a mix of both layers) don't vote
    if (hasMatte) {
        Gray gm = shrinkMatte(matte, cur.width, cur.height, step, g.w, g.h);
        std::vector<float> inv(gm.px.size());
        for (size_t i = 0; i < inv.size(); ++i) inv[i] = 1 - gm.px[i];
        fgMask = gm; bgMask = gm;
        fgMask.px = erodeMask(gm.px, g.w, g.h, 2);
        const int shrink = int(std::lround(params[P_MATTE_SHRINK]->u.fs_d.value / step)); // full-res pixels -> grid
        bgMask.px = erodeMask(inv, g.w, g.h, 2 + shrink);
    }

    Flow flow[2], fgFlow[2]; // [0] toward previous, [1] toward next. flow = whole frame, or background with a matte
    bool have[2] = {false, false};
    float error[2] = {0, 0};
    // 360: track on a copy padded with the opposite edge, so motion across the seam is found.
    const bool wrap = params[P_WRAP]->u.bd.value != 0;
    const int pad = wrap ? std::min(32, g.w / 4) : 0;
    auto padded = [&](const Gray& x) { return pad ? padWrap(x, pad) : x; };
    const Gray gT = padded(g), fgMaskT = hasMatte ? padded(fgMask) : Gray(), bgMaskT = hasMatte ? padded(bgMask) : Gray();
    auto crop = [&](const Flow& f) { return pad ? cropWrap(f, pad) : f; };
    const double kSameFrameDiff = 0.002; // mean grey difference (0..1) below which two frames count as the same
    auto measure = [&](int side) {
        // An exact copy carries no motion: Premiere adjustment layers return the current frame when asked for
        // the next one, and screen-recorded clips repeat frames. Look one frame further: the jump shows as one move.
        Gray o;
        int dist = 0;
        for (int d = 1; d <= 2 && !dist; ++d) {
            const int dir = (side ? 1 : -1) * d;
            if (hostFramesOk) {
                PF_ParamDef p;
                if (!checkoutNeighbor(in_data, trackLayer, dir, cur, p)) return;
                o = padded(toGray(p.u.ld, step, delinearize, withAlpha));
                PF_CHECKIN_PARAM(in_data, &p);
            } else { // previous frame: worth waiting for; next frame: only if already there
                Gray c;
                if (!recallFrame(keyAt(in_data->current_time + dir * in_data->time_step), c, side ? 0 : 3000)) return;
                o = padded(c);
            }
            // Premiere's "next" frame on an adjustment layer is a near copy, not bit-exact: compare with a tolerance.
            double diff = 0;
            for (size_t i = 0; i < gT.px.size(); ++i) diff += std::fabs(gT.px[i] - o.px[i]);
            diff /= std::max<size_t>(1, gT.px.size());
            if (diff > kSameFrameDiff) dist = d;
        }
        if (!dist) return;
        // Image Track off: no tracking for that layer, its motion comes from its track points only.
        flow[side] = fgFlow[side] = Flow(g.w, g.h);
        if (bgImageTrack) {
            const Gray* bgm = hasMatte ? &bgMaskT : nullptr;
            Flow f = computeFlow(gT, o, bgm);
            error[side] = flowError(gT, o, f);
            smoothFlow(f, gT, smoothR, bgm ? &bgm->px : nullptr);
            fitCameraMotion(f, gT, o, bgm ? &bgm->px : nullptr); // clean streaks on fast pans instead of wavy noise
            if (dist > 1) scaleFlow(f, 1.f / dist); // skipped a repeated frame: motion per frame
            flow[side] = crop(f);
        }
        if (hasMatte && fgImageTrack) {
            Flow ff = computeFlow(gT, o, &fgMaskT);
            smoothFlow(ff, gT, fgSmoothR, &fgMaskT.px);
            if (dist > 1) scaleFlow(ff, 1.f / dist);
            fgFlow[side] = crop(ff);
        }
        have[side] = true;
    };
    if (hasVectors) { // render's motion is to the next frame; assume the same speed coming from the previous one
        const float scale = float(params[P_VECTOR_MAX]->u.fs_d.value) / step // full-res pixels -> preview-res grid
            * float(in_data->downsample_x.num) / float(std::max(1, int(in_data->downsample_x.den)));
        flow[1] = fgFlow[1] = decodeVectors(vecR, vecG, g.w, g.h, scale, params[P_VECTOR_FLIP_Y]->u.bd.value != 0);
        flow[0] = flow[1];
        scaleFlow(flow[0], -1);
        fgFlow[0] = flow[0];
        have[0] = have[1] = true;
    }
    if (!hasVectors && track != TRACK_NEXT) measure(0);
    if (!hasVectors && track != TRACK_PREVIOUS) measure(1);
    if (!have[0] && !have[1]) measure(track == TRACK_NEXT ? 0 : 1); // clip end: use the other side
    if (!have[0] && !have[1]) return passThrough();

    // Track points pull their layer's motion (FG 1 or Main_BG) toward where the user's keyframed point goes.
    const float pointRadius = float(params[P_POINT_RADIUS]->u.fs_d.value) / step // full-res pixels -> preview-res grid
        * float(in_data->downsample_x.num) / float(std::max(1, int(in_data->downsample_x.den)));
    for (int side = 0; side < 2; ++side) {
        if (!have[side]) continue;
        std::vector<Guide> guides[2]; // [0] Main_BG, [1] FG 1
        for (int i = 0; i < N_POINTS; ++i) {
            const int use = params[P_POINT0 + 3 * i]->u.pd.value;
            if (use == USE_NONE) continue;
            PF_ParamDef q;
            AEFX_CLR_STRUCT(q);
            if (PF_CHECKOUT_PARAM(in_data, P_POINT0 + 3 * i + 1, in_data->current_time + (side ? 1 : -1) * in_data->time_step,
                                  in_data->time_step, in_data->time_scale, &q)) continue;
            const PF_PointDef& now = params[P_POINT0 + 3 * i + 1]->u.td;
            const float x = float(FIX_2_FLOAT(now.x_value)), y = float(FIX_2_FLOAT(now.y_value)); // render-buffer pixels
            const float nx = float(FIX_2_FLOAT(q.u.td.x_value)), ny = float(FIX_2_FLOAT(q.u.td.y_value));
            guides[use == USE_FG && hasMatte].push_back({(x + 0.5f) / step - 0.5f, (y + 0.5f) / step - 0.5f, (nx - x) / step, (ny - y) / step});
            PF_CHECKIN_PARAM(in_data, &q);
        }
        if (!guides[0].empty()) applyGuides(flow[side], guides[0], pointRadius);
        if (!guides[1].empty()) applyGuides(fgFlow[side], guides[1], pointRadius);
    }
    if (have[0] && have[1]) { // Auto across a cut: the frame on the far side of the cut doesn't match, so drop it
        if (error[0] > 2.5f * error[1] && error[0] > 0.05f) have[0] = false;
        else if (error[1] > 2.5f * error[0] && error[1] > 0.05f) have[1] = false;
    }
    // Auto: track the previous frame and mirror it. Premiere hands an adjustment layer the current frame for "+1"
    // and a frame several steps ahead for "+2", so the next side reads 2-3x too much motion and smears into blobs.
    if (track == TRACK_AUTO && have[0] && have[1] && !hasVectors) have[1] = false;

    // Min Motion: lift slow frames to a steady minimum (full-res px per frame), so a speed ramp blurs evenly.
    const float minMotion = float(params[P_MIN_MOTION]->u.fs_d.value) / step
        * float(in_data->downsample_x.num) / float(std::max(1, int(in_data->downsample_x.den)));
    if (minMotion > 0 && !hasVectors) {
        const Flow& f = flow[have[0] ? 0 : 1];
        std::vector<float> len(f.u.size());
        for (size_t i = 0; i < len.size(); ++i) len[i] = std::hypot(f.u[i], f.v[i]);
        if (!len.empty()) {
            std::nth_element(len.begin(), len.begin() + len.size() / 2, len.end());
            const float med = len[len.size() / 2];
            if (med > 0.05f && med < minMotion) { // still footage (med ~0) stays sharp; at most 6x so noise isn't blown up
                const float k = std::min(minMotion / med, 6.f);
                scaleFlow(flow[0], k);
                scaleFlow(flow[1], k);
            }
        }
    }

    // Even Blur: soft-limit streaks far longer than the frame's typical one (the corners of a forward flight),
    // so blur spreads evenly instead of piling up at the edges. 0 = off, 100 = at most ~1.5x the median.
    const float even = float(params[P_EVEN_BLUR]->u.fs_d.value) / 100.f;
    if (even > 0) {
        const Flow& f0 = flow[have[0] ? 0 : 1];
        std::vector<float> len(f0.u.size());
        for (size_t i = 0; i < len.size(); ++i) len[i] = std::hypot(f0.u[i], f0.v[i]);
        if (!len.empty()) {
            std::nth_element(len.begin(), len.begin() + len.size() / 2, len.end());
            const float L = len[len.size() / 2] * (8.f + (1.5f - 8.f) * even);
            if (L > 0.05f)
                for (Flow* f : {&flow[0], &flow[1]})
                    for (size_t i = 0; i < f->u.size(); ++i) {
                        const float l = std::hypot(f->u[i], f->v[i]);
                        if (l > 1e-6f) { const float k = L * std::tanh(l / L) / l; f->u[i] *= k; f->v[i] *= k; }
                    }
        }
    }

    // Shutter path, centred on this frame: half the shutter toward each neighbour. A missing side mirrors the other.
    auto makeShutter = [&](const Flow* f, float amt) {
        Shutter s;
        s.step = step;
        s.wrap = wrap;
        s.back = have[0] ? f[0] : f[1];
        s.fwd = have[1] ? f[1] : f[0];
        scaleFlow(s.back, (have[0] ? 1 : -1) * amt / 2); // Blur Amount 0.5 = 180-degree shutter, like a film camera
        scaleFlow(s.fwd, (have[1] ? 1 : -1) * amt / 2);
        return s;
    };

    const bool deep = PF_WORLD_IS_DEEP(output);
    if (showVectors) { // colour = where each pixel is going next
        const Shutter s = makeShutter(flow, 2), sf = hasMatte ? makeShutter(fgFlow, 2) : Shutter();
        for (int y = 0; y < output->height; ++y) {
            char* row = (char*)output->data + size_t(y) * output->rowbytes;
            for (int x = 0; x < output->width; ++x) {
                float u, v, r, gg, b;
                const bool fgPix = hasMatte && matte[size_t(std::min(y, cur.height - 1)) * cur.width + std::min(x, cur.width - 1)] > 0.5f;
                sampleFlow(fgPix ? sf.fwd : s.fwd, (x + 0.5f) / step - 0.5f, (y + 0.5f) / step - 0.5f, u, v);
                vectorColor(u * step, v * step, r, gg, b);
                if (deep) {
                    PF_Pixel16& p = ((PF_Pixel16*)row)[x];
                    p.alpha = PF_MAX_CHAN16; p.red = A_u_short(r * PF_MAX_CHAN16); p.green = A_u_short(gg * PF_MAX_CHAN16); p.blue = A_u_short(b * PF_MAX_CHAN16);
                } else {
                    PF_Pixel8& p = ((PF_Pixel8*)row)[x];
                    p.alpha = PF_MAX_CHAN8; p.red = A_u_char(r * 255); p.green = A_u_char(gg * 255); p.blue = A_u_char(b * 255);
                }
            }
        }
        return finish(PF_Err_NONE);
    }

    const int w = std::min(cur.width, output->width), h = std::min(cur.height, output->height);
    const size_t inRow16 = cur.rowbytes / sizeof(PF_Pixel16), outRow16 = output->rowbytes / sizeof(PF_Pixel16);
    const size_t inRow8 = cur.rowbytes / sizeof(PF_Pixel8), outRow8 = output->rowbytes / sizeof(PF_Pixel8);
    if (amount < 0) { // negative Blur Amount: remove the motion blur already in the footage
        const Shutter s = makeShutter(flow, -amount);
        auto gpu = useGpu ? &gpuSmearFloat : nullptr;
        if (deep) deblur((const PF_Pixel16*)cur.data, inRow16, (PF_Pixel16*)output->data, outRow16, w, h, s, 3, float(PF_MAX_CHAN16), 0.05f, gpu);
        else deblur((const PF_Pixel8*)cur.data, inRow8, (PF_Pixel8*)output->data, outRow8, w, h, s, 3, float(PF_MAX_CHAN8), 0.05f, gpu);
    } else if (display == DISPLAY_FG || display == DISPLAY_BG) { // one layer alone, blurred, the rest transparent
        const bool fgLayer = display == DISPLAY_FG;
        const Shutter s = fgLayer ? makeShutter(hasMatte ? fgFlow : flow, fgAmount) : makeShutter(flow, amount);
        if (deep) smearLayer((const PF_Pixel16*)cur.data, inRow16, (PF_Pixel16*)output->data, outRow16, w, h, s, matte, fgLayer);
        else smearLayer((const PF_Pixel8*)cur.data, inRow8, (PF_Pixel8*)output->data, outRow8, w, h, s, matte, fgLayer);
    } else if (hasMatte) { // shortcut: foreground/background mode runs on the CPU only; port smearMatte to Metal if it's too slow
        const Shutter fg = makeShutter(fgFlow, fgAmount), bg = makeShutter(flow, amount);
        if (deep) smearMatte((const PF_Pixel16*)cur.data, inRow16, (PF_Pixel16*)output->data, outRow16, w, h, fg, bg, matte);
        else smearMatte((const PF_Pixel8*)cur.data, inRow8, (PF_Pixel8*)output->data, outRow8, w, h, fg, bg, matte);
    } else {
        const Shutter s = makeShutter(flow, amount);
        if (!(useGpu && gpuSmear(cur.data, cur.rowbytes, output->data, output->rowbytes, w, h, deep, s))) {
            if (deep) smear((const PF_Pixel16*)cur.data, inRow16, (PF_Pixel16*)output->data, outRow16, w, h, s);
            else smear((const PF_Pixel8*)cur.data, inRow8, (PF_Pixel8*)output->data, outRow8, w, h, s);
        }
    }
    // shortcut: boosts alpha only, assuming straight (unpremultiplied) alpha as Premiere uses.
    if (deep) alphaBoost((PF_Pixel16*)output->data, outRow16, w, h, boost, float(PF_MAX_CHAN16));
    else alphaBoost((PF_Pixel8*)output->data, outRow8, w, h, boost, float(PF_MAX_CHAN8));
    return finish(PF_Err_NONE);
}

extern "C" DllExport PF_Err PluginDataEntryFunction2(PF_PluginDataPtr inPtr, PF_PluginDataCB2 cb,
                                                     SPBasicSuite*, const char*, const char*)
{
    PF_Err result = PF_Err_INVALID_CALLBACK; // the SDK macro assigns to "result"
    result = PF_REGISTER_EFFECT_EXT2(inPtr, cb, NAME, MATCH_NAME, CATEGORY, AE_RESERVED_INFO, "EffectMain", "");
    return result;
}

extern "C" DllExport PF_Err EffectMain(PF_Cmd cmd, PF_InData* in_data, PF_OutData* out_data,
                                       PF_ParamDef* params[], PF_LayerDef* output, void*)
{
    try {
        switch (cmd) {
        case PF_Cmd_ABOUT: return About(in_data, out_data);
        case PF_Cmd_GLOBAL_SETUP: return GlobalSetup(out_data);
        case PF_Cmd_PARAMS_SETUP: return ParamsSetup(in_data, out_data);
        case PF_Cmd_RENDER: return Render(in_data, params, output);
        }
    } catch (PF_Err& e) {
        return e;
    }
    return PF_Err_NONE;
}

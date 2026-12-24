// Same smear as blur.h, run on the GPU with Metal. Shader is compiled at runtime (no Xcode needed).
#import <Metal/Metal.h>
#include "gpu_smear.h"
#include <cstring>
#include <mutex>

static const char* kShader = R"(
#include <metal_stdlib>
using namespace metal;
struct Params { int w, h, srcRow, dstRow, fw, fh, step, wrap; };

static float2 flowAt(device const float2* f, int fw, int fh, float x, float y)
{
    x = clamp(x, 0.f, fw - 1.001f); y = clamp(y, 0.f, fh - 1.001f);
    int x0 = int(x), y0 = int(y); float ax = x - x0, ay = y - y0; int i = y0 * fw + x0;
    return mix(mix(f[i], f[i + 1], ax), mix(f[i + fw], f[i + fw + 1], ax), ay);
}

#define SMEAR(NAME, T, ROUND)                                                                            \
kernel void NAME(device const T* src [[buffer(0)]], device T* dst [[buffer(1)]],                   \
                 device const float2* back [[buffer(2)]], device const float2* fwd [[buffer(3)]],   \
                 constant Params& p [[buffer(4)]], uint2 gid [[thread_position_in_grid]])           \
{                                                                                                   \
    int x = gid.x, y = gid.y;                                                                       \
    if (x >= p.w || y >= p.h) return;                                                               \
    float gx = (x + 0.5f) / p.step - 0.5f, gy = (y + 0.5f) / p.step - 0.5f;                         \
    float2 b = flowAt(back, p.fw, p.fh, gx, gy) * p.step, f = flowAt(fwd, p.fw, p.fh, gx, gy) * p.step; \
    int n = clamp(int(ceil(length(b) + length(f))) + 1, 1, 384);                                     \
    float4 acc = 0;                                                                                 \
    for (int i = 0; i < n; ++i) {                                                                   \
        float t = n == 1 ? 0.f : -1.f + 2.f * i / (n - 1);                                          \
        float2 s = float2(x, y) + (t < 0 ? -t * b : t * f);                                         \
        int x0 = int(floor(s.x)), y0 = int(floor(s.y)); float ax = s.x - x0, ay = s.y - y0;         \
        int xa = p.wrap ? (x0 % p.w + p.w) % p.w : clamp(x0, 0, p.w - 1);                                \
        int xb = p.wrap ? ((x0 + 1) % p.w + p.w) % p.w : clamp(x0 + 1, 0, p.w - 1);                             \
        int ya = clamp(y0, 0, p.h - 1) * p.srcRow, yb = clamp(y0 + 1, 0, p.h - 1) * p.srcRow;       \
        acc += mix(mix(float4(src[ya + xa]), float4(src[ya + xb]), ax),                             \
                   mix(float4(src[yb + xa]), float4(src[yb + xb]), ax), ay);                        \
    }                                                                                               \
    dst[y * p.dstRow + x] = T(acc / n + ROUND);                                                     \
}
SMEAR(smear8, uchar4, 0.5f)
SMEAR(smear16, ushort4, 0.5f)
SMEAR(smearF, float4, 0.f)
)";

struct Params { int w, h, srcRow, dstRow, fw, fh, step, wrap; };

static id<MTLDevice> gDevice;
static id<MTLCommandQueue> gQueue;
static id<MTLComputePipelineState> gPipe8, gPipe16, gPipeF;

static bool setup()
{
    static std::once_flag once;
    std::call_once(once, [] {
        @autoreleasepool {
            gDevice = MTLCreateSystemDefaultDevice();
            if (!gDevice) return;
            NSError* e = nil;
            id<MTLLibrary> lib = [gDevice newLibraryWithSource:@(kShader) options:nil error:&e];
            if (!lib) { NSLog(@"Sanjith Motion Blur: shader failed: %@", e); return; }
            gPipe8 = [gDevice newComputePipelineStateWithFunction:[lib newFunctionWithName:@"smear8"] error:&e];
            gPipe16 = [gDevice newComputePipelineStateWithFunction:[lib newFunctionWithName:@"smear16"] error:&e];
            gPipeF = [gDevice newComputePipelineStateWithFunction:[lib newFunctionWithName:@"smearF"] error:&e];
            gQueue = [gDevice newCommandQueue];
        }
    });
    return gQueue && gPipe8 && gPipe16 && gPipeF;
}

static id<MTLBuffer> flowBuffer(const Flow& f)
{
    id<MTLBuffer> b = [gDevice newBufferWithLength:f.u.size() * 2 * sizeof(float) options:MTLResourceStorageModeShared];
    float* p = (float*)b.contents;
    for (size_t i = 0; i < f.u.size(); ++i) { p[2 * i] = f.u[i]; p[2 * i + 1] = f.v[i]; }
    return b;
}

static bool run(const void* src, size_t srcRowBytes, void* dst, size_t dstRowBytes, int w, int h, size_t pixBytes,
                id<MTLComputePipelineState> (*pick)(), const Shutter& s)
{
    if (!setup() || s.back.w != s.fwd.w || s.back.h != s.fwd.h) return false;
    @autoreleasepool {
        // shortcut: copies the frame in and out (~10 ms at 4K); wrapping Premiere's memory directly would skip it.
        id<MTLBuffer> in = [gDevice newBufferWithBytes:src length:srcRowBytes * h options:MTLResourceStorageModeShared];
        id<MTLBuffer> out = [gDevice newBufferWithLength:dstRowBytes * h options:MTLResourceStorageModeShared];
        if (!in || !out) return false;
        Params p = {w, h, int(srcRowBytes / pixBytes), int(dstRowBytes / pixBytes), s.back.w, s.back.h, s.step, s.wrap ? 1 : 0};

        id<MTLCommandBuffer> cb = [gQueue commandBuffer];
        id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
        id<MTLComputePipelineState> pipe = pick();
        [enc setComputePipelineState:pipe];
        [enc setBuffer:in offset:0 atIndex:0];
        [enc setBuffer:out offset:0 atIndex:1];
        [enc setBuffer:flowBuffer(s.back) offset:0 atIndex:2];
        [enc setBuffer:flowBuffer(s.fwd) offset:0 atIndex:3];
        [enc setBytes:&p length:sizeof(p) atIndex:4];
        [enc dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) return false;
        for (int y = 0; y < h; ++y) // only copy the w pixels of each row we wrote; leaves row padding alone
            std::memcpy((char*)dst + size_t(y) * dstRowBytes, (const char*)out.contents + size_t(y) * dstRowBytes, w * pixBytes);
    }
    return true;
}

bool gpuSmear(const void* src, size_t srcRowBytes, void* dst, size_t dstRowBytes, int w, int h, bool deep, const Shutter& s)
{
    return run(src, srcRowBytes, dst, dstRowBytes, w, h, deep ? 8 : 4, deep ? +[] { return gPipe16; } : +[] { return gPipe8; }, s);
}

bool gpuSmearFloat(const float* src, float* dst, int w, int h, const Shutter& s)
{
    const size_t row = size_t(w) * 4 * sizeof(float);
    return run(src, row, dst, row, w, h, 4 * sizeof(float), +[] { return gPipeF; }, s);
}

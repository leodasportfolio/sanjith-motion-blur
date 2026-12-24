#pragma once
#include "blur.h"

// GPU (Metal) version of smear() for 8-bit (deep=false) or 16-bit ARGB frames.
// Returns false if the GPU isn't usable; caller then falls back to the CPU smear.
bool gpuSmear(const void* src, size_t srcRowBytes, void* dst, size_t dstRowBytes, int w, int h, bool deep, const Shutter& s);

// Same smear on packed rows of 4 floats per pixel (used by blur removal).
bool gpuSmearFloat(const float* src, float* dst, int w, int h, const Shutter& s);

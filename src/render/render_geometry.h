#pragma once

// The renderer's geometry on the GPU (plan GG, docs/RENDERER.md): the VU1 programs' arithmetic done by compute shaders, bit for
// bit as the CPU does it (shaders/exact_float.hlsli), in one of two ways: "compatible" (whole-number arithmetic only) or
// "fast" (the card's float unit, its rounding corrected).

#include <cstddef>
#include <cstdint>

struct SDL_GPUDevice;

namespace mm::render::geometry
{
    // MMPC_GEOMETRY_FUZZ=<cases>[:<seed>]: exact_float.hlsli's operations on the GPU, both ways, against SSE on the CPU, `cases`
    // operand pairs of each kind for each operation. Logs what differs; returns the exit status (0: every result the same).
    int floatFuzz(SDL_GPUDevice *device, size_t cases, uint32_t seed);
}

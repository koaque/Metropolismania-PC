// The exact float operations (exact_float.hlsli) on given operands, for render_geometry.cpp's checks against the CPU: each case
// (op, a, b) gives one result word.
// variants: Compatible XF_FAST=0, Fast XF_FAST=1

#include "exact_float.hlsli"

// Byte-address buffers: SDL's Direct3D 12 backend gives storage buffers raw views, which a structured buffer cannot read.
ByteAddressBuffer Cases : register(t0, space0);   // uint4 a case
RWByteAddressBuffer Results : register(u0, space1); // a word a case

cbuffer CheckParams : register(b0, space2)
{
    uint CaseCount;
};

// The operation numbers: render_geometry.cpp's FloatOp.
uint run(uint op, uint a, uint b)
{
    switch (op)
    {
    case 0: return xf_mul(a, b);
    case 1: return xf_mulN(a, b);
    case 2: return xf_add(a, b);
    case 3: return xf_addN(a, b);
    case 4: return xf_sub(a, b);
    case 5: return xf_subN(a, b);
    case 6: return xf_div(a, b);
    case 7: return xf_divN(a, b);
    case 8: return xf_sqrt(a);
    case 9: return xf_fromInt((int)a);
    case 10: return xf_itof((int)a, XF_RN);
    case 11: return (uint)xf_ftoi(a);
    case 12: return xf_lt(a, b) ? 1u : 0u;
    case 13: return xf_eq(a, b) ? 1u : 0u;
    case 14: return xf_le(a, b) ? 1u : 0u;
    case 15: return xf_min(a, b);
    case 16: return xf_max(a, b);
    default: return 0u;
    }
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= CaseCount)
        return;
    const uint4 c = Cases.Load4(id.x * 16u);
    Results.Store(id.x * 4u, run(c.x, c.y, c.z));
}

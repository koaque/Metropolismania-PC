// The model programs' strips on the GPU (plan GG, render_geometry.h): each strip the VU1 programs put off comes with its
// constants and its batch as VU1 memory had it; its vertices go into the frame's strip vertex buffer, and for each vertex the
// triangle it ends into the index buffer, one vertex three times where the CPU would not draw it (it faces away, or a corner
// fails the clip test). A flat strip's triangles have three vertices each instead, with the last one's colour. The same
// arithmetic as the C++ (render_vu1_model.cpp, render_gs.cpp), bit for bit.
// variants: Compatible XF_FAST=0, Fast XF_FAST=1

#include "exact_float.hlsli"

// The frame's strip blocks, then the strip table (48 bytes each: StripRow in render_geometry.cpp), then the groups (the strip's
// row and the first vertex of each). Byte-address buffers: see render_float_check.hlsl.
ByteAddressBuffer Input : register(t0, space0);
ByteAddressBuffer Meshes : register(t1, space0); // the vertices of the meshes kept (render_mesh.h)

// the whole-number way
#define STRIP(name) strip_exact_##name
#define S_WORD(c, row, lane) Input.Load(c.at + 16u * (row) + 4u * (lane))
#define S_LOOP [loop]
#define S_MUL(a, b) xf_mulSoft(a, b, XF_RZ)
#define S_ADD(a, b) xf_addSoft(a, b, XF_RZ)
#define S_SUB(a, b) xf_addSoft(a, xf_minus(b), XF_RZ)
#define S_MULN(a, b) xf_mulSoft(a, b, XF_RN)
#define S_ADDN(a, b) xf_addSoft(a, b, XF_RN)
#define S_SUBN(a, b) xf_addSoft(a, xf_minus(b), XF_RN)
#include "strip_math.hlsli"

#if XF_FAST
// and the card's float unit, noting in xf_unsafe when that is not exact
#undef STRIP
#undef S_WORD
#undef S_LOOP
#undef S_MUL
#undef S_ADD
#undef S_SUB
#undef S_MULN
#undef S_ADDN
#undef S_SUBN
#define STRIP(name) strip_card_##name
#define S_WORD(c, row, lane) c.rows[row][lane]
#define S_LOOP [unroll]
#define S_MUL(a, b) xf_mulTry(a, b, XF_RZ)
#define S_ADD(a, b) xf_addTry(a, b, XF_RZ)
#define S_SUB(a, b) xf_addTry(a, xf_neg(b), XF_RZ)
#define S_MULN(a, b) xf_mulTry(a, b, XF_RN)
#define S_ADDN(a, b) xf_addTry(a, b, XF_RN)
#define S_SUBN(a, b) xf_addTry(a, xf_neg(b), XF_RN)
#include "strip_math.hlsli"
#endif

RWByteAddressBuffer Vertices : register(u0, space1);        // 32 bytes each (render_gs.h, Vertex)
RWByteAddressBuffer Indices : register(u1, space1);         // three words a triangle
RWByteAddressBuffer BetweenVertices : register(u2, space1); // MMPC_HIGH_REFRESH: the same vertices in the in-between picture

cbuffer StripParams : register(b0, space2)
{
    uint RowsAt, GroupsAt; // byte offsets in Input
    uint FirstGroup;       // of this dispatch
    uint WithBetween;      // 1: BetweenVertices are wanted
};

static const uint kGroup = 64u;
static const uint kOverlap = 4u; // render_geometry.cpp: a strip's next group starts that many vertices back
static const uint kNone = 0xFFFFFFFFu;
static const uint kFlat = 4u, kPacked = 8u, kSignedColour = 16u, kUntextured = 32u, kFromMesh = 64u; // beside STRIP_FOG and STRIP_UNLIT (render_vu1.h, StripJob)

StripConstants loadConstants(uint at)
{
    StripConstants c;
    c.at = at;
    [unroll] for (uint row = 0u; row < 16u; ++row)
        c.rows[row] = Input.Load4(at + 16u * row);
    c.rows[16] = uint4(Input.Load2(at + 256u), 0u, 0u);
    return c;
}

// Vertex j of a batch of `count` at `at`, four qwords as VU1 memory has them: from there, or from what its UNPACKs brought.
struct BatchVertex
{
    uint4 position, normal, colour, stq;
};
uint4 shorts(uint2 v) { return uint4((uint)((int)(v.x << 16) >> 16), (uint)((int)v.x >> 16), (uint)((int)(v.y << 16) >> 16), (uint)((int)v.y >> 16)); }
BatchVertex loadVertex(uint at, uint j, uint count, uint flags, uint packedQ)
{
    BatchVertex v;
    if ((flags & kPacked) == 0u)
    {
        const uint from = at + j * 64u;
        v.position = Input.Load4(from);
        v.normal = Input.Load4(from + 16u);
        v.colour = Input.Load4(from + 32u);
        v.stq = Input.Load4(from + 48u);
        return v;
    }
    uint2 p, n, st = uint2(0u, 0u);
    uint c;
    if ((flags & kFromMesh) != 0u)
    {
        p = Meshes.Load2(at + 8u * j);
        n = Meshes.Load2(at + 8u * (count + j));
        c = Meshes.Load(at + 16u * count + 4u * j);
        if ((flags & kUntextured) == 0u)
            st = Meshes.Load2(at + 20u * count + 8u * j);
    }
    else
    {
        p = Input.Load2(at + 8u * j);
        n = Input.Load2(at + 8u * (count + j));
        c = Input.Load(at + 16u * count + 4u * j);
        st = Input.Load2(at + 20u * count + 8u * j);
    }
    v.position = shorts(p);
    v.normal = shorts(n);
    v.colour = uint4(c & 0xFFu, (c >> 8) & 0xFFu, (c >> 16) & 0xFFu, c >> 24);
    if ((flags & kSignedColour) != 0u)
        v.colour = uint4((uint)((int)(c << 24) >> 24), (uint)((int)(c << 16) >> 24), (uint)((int)(c << 8) >> 24), (uint)((int)c >> 24));
    v.stq = uint4(st, packedQ, 0u);
    return v;
}

StripVertex stripVertex(StripConstants c, uint4 position, uint4 normal, uint4 colour, uint4 stq, uint flags, bool last, uint ofx, uint ofy)
{
#if XF_FAST
    xf_unsafe = false;
    const StripVertex v = strip_card_vertex(c, position, normal, colour, stq, flags, last, ofx, ofy);
    if (!xf_unsafe)
        return v;
#endif
    return strip_exact_vertex(c, position, normal, colour, stq, flags, last, ofx, ofy);
}

bool facing(uint2 a, uint2 b, uint2 c, int sign)
{
#if XF_FAST
    xf_unsafe = false;
    const bool faces = strip_card_facing(a.x, a.y, b.x, b.y, c.x, c.y, sign);
    if (!xf_unsafe)
        return faces;
#endif
    return strip_exact_facing(a.x, a.y, b.x, b.y, c.x, c.y, sign);
}

void store(RWByteAddressBuffer into, uint index, StripVertex v)
{
    into.Store4(index * 32u, uint4(v.x, v.y, v.z, v.rgba));
    into.Store4(index * 32u + 16u, uint4(v.s, v.t, v.q, v.fog));
}

groupshared uint2 s_screen[kGroup];
groupshared uint s_clip[kGroup];      // the in-between camera's bits from bit 8
groupshared StripVertex s_made[kGroup], s_between[kGroup]; // a flat strip's vertices, for the triangles that take them

// A group takes 64 vertices of a strip in a row. A longer strip has more groups; the first four vertices of each are the last
// of the one before and only serve its first triangles: two are a triangle's other corners, and each of those needs the two
// before it to know which vertex the in-between picture has there.
[numthreads(64, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const uint2 entry = Input.Load2(GroupsAt + (FirstGroup + group.x) * 8u);
    const uint row = RowsAt + entry.x * 48u;
    const uint4 r0 = Input.Load4(row);       // constants, batch, in-between constants (none: kNone), vertices and flags
    const uint4 r1 = Input.Load4(row + 16u); // the strip's first vertex, its first triangle, the GS's offset x and y
    const uint count = r0.w & 0xFFFFu, flags = r0.w >> 16;
    const bool flat_ = (flags & kFlat) != 0u;
    const uint j = entry.y + thread;
    const bool inside = j < count;
    StripVertex v = (StripVertex)0;
    StripVertex b = (StripVertex)0;
    int sign = 0;
    if (inside)
    {
        const BatchVertex from = loadVertex(r0.y, j, count, flags, Input.Load(row + 32u));
        const bool last = j + 1u == count;
        sign = (int)from.normal.w;
        const uint cameras = WithBetween != 0u && r0.z != kNone ? 2u : 1u; // the in-between picture's after the main one's
        [loop] for (uint camera = 0u; camera < cameras; ++camera)
        {
            const StripVertex made = stripVertex(loadConstants(camera == 0u ? r0.x : r0.z), from.position, from.normal, from.colour, from.stq, flags, last, r1.z, r1.w);
            if (camera == 0u)
                v = made;
            b = made;
        }
        s_screen[thread] = uint2(v.screenX, v.screenY);
        s_clip[thread] = v.clip | (b.clip << 8);
        if (flat_)
            s_made[thread] = v;
    }
    GroupMemoryBarrierWithGroupSync();
    bool drawn = false;
    if (inside && thread >= 2u)
    {
        const uint clip = s_clip[thread - 2u] | s_clip[thread - 1u] | s_clip[thread];
        drawn = (clip & 0x3Fu) == 0u && facing(s_screen[thread - 2u], s_screen[thread - 1u], s_screen[thread], sign);
        if (drawn && (clip >> 8) != 0u) // Gs::betweenOf: where the halfway camera's clip test fails a triangle drawn here, its last vertex stays
            b = v;
    }
    if (flat_ && WithBetween != 0u)
        s_between[thread] = b;
    GroupMemoryBarrierWithGroupSync();
    if (!inside || (entry.y != 0u && thread < kOverlap))
        return;
    const uint triangleAt = (r1.y + j) * 12u;
    if (!flat_)
    {
        const uint index = r1.x + j;
        store(Vertices, index, v);
        if (WithBetween != 0u)
            store(BetweenVertices, index, b);
        Indices.Store3(triangleAt, drawn ? uint3(index - 2u, index - 1u, index) : uint3(index, index, index));
        return;
    }
    const uint corner = r1.x + 3u * j;
    Indices.Store3(triangleAt, drawn ? uint3(corner, corner + 1u, corner + 2u) : uint3(corner, corner, corner));
    if (!drawn)
        return;
    [loop] for (uint k = 0u; k < 3u; ++k)
    {
        StripVertex c = s_made[thread - 2u + k];
        c.rgba = v.rgba;
        store(Vertices, corner + k, c);
        if (WithBetween != 0u)
        {
            c = s_between[thread - 2u + k];
            c.rgba = b.rgba;
            store(BetweenVertices, corner + k, c);
        }
    }
}

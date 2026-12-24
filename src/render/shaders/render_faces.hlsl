// The terrain programs' quads and triangles on the GPU (plan GG, render_geometry.h), beside the model strips (render_strips.hlsl):
// each face the programs put off, with its pass's constants, into the same vertex and index buffers. A quad has four vertices in
// strip order (its corners 0, 1, 3, 2) and two triangles, both drawn or neither; where a face is not drawn its triangles have one
// vertex three times. The same arithmetic as the C++ (render_vu1_terrain.cpp faceVertices, render_gs.cpp), bit for bit.
//
// In whole-number arithmetic only (exact_float.hlsli's compatible way): there are a few thousand faces a frame, and the shader
// stays short, so a driver compiles it quickly.

#include "exact_float.hlsli"

// The frame's blocks, the face rows (render_geometry.cpp, FaceRow) and one entry a face (FaceEntry).
ByteAddressBuffer Input : register(t0, space0);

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
#include "face_math.hlsli"

RWByteAddressBuffer Vertices : register(u0, space1);        // 32 bytes each (render_gs.h, Vertex)
RWByteAddressBuffer Indices : register(u1, space1);         // three words a triangle
RWByteAddressBuffer BetweenVertices : register(u2, space1); // MMPC_HIGH_REFRESH: the same vertices in the in-between picture

cbuffer FaceParams : register(b0, space2)
{
    uint FacesAt;    // byte offset of the entries
    uint FirstFace;  // of this dispatch
    uint FaceCount;  // of all
    uint WithBetween;
};

static const uint kNone = 0xFFFFFFFFu;

void store(RWByteAddressBuffer into, uint index, StripVertex v)
{
    into.Store4(index * 32u, uint4(v.x, v.y, v.z, v.rgba));
    into.Store4(index * 32u + 16u, uint4(v.s, v.t, v.q, v.fog));
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    const uint number = FirstFace + id.x;
    if (number >= FaceCount)
        return;
    const uint4 entry = Input.Load4(FacesAt + 16u * number); // its row, its corners, its first vertex and triangle
    const uint4 r0 = Input.Load4(entry.x);       // constants, in-between constants (none: kNone), sets, flags
    const uint4 r1 = Input.Load4(entry.x + 16u); // the GS's offset x and y, the constant colour, the height's scale
    const uint flags = r0.w & 0xFFu, corners = (flags & FACE_TRIANGLE) != 0u ? 3u : 4u;
    Face face;
    [unroll] for (uint k = 0u; k < 4u; ++k)
        face.at[k] = k < corners ? Input.Load4(entry.y + 16u * k) : uint4(0u, 0u, 0u, 0u);
    StripConstants c = (StripConstants)0;
    const uint triangles = corners - 2u;
    const bool ownBefore = (flags & FACE_OWN_BEFORE) != 0u && r0.y != kNone; // the in-between run has faces of its own, laid out alike
    uint set = r0.z + 16u * (face.at[1].w & 0xFFFFu);
    uint colours[2]; // of the first two vertices, and the others
    colours[0] = colours[1] = r1.z;
    uint fogs[4] = {0u, 0u, 0u, 0u};
    [loop] for (uint camera = 0u; camera < 1u + WithBetween; ++camera) // the main one, then the in-between picture's
    {
        c.at = camera == 0u || r0.y == kNone ? r0.x : r0.y;
        if (camera != 0u && ownBefore)
        {
            const uint further = r0.y - r0.x; // may wrap around, as the sums below do
            [loop] for (uint j = 0u; j < corners; ++j)
                face.at[j] = Input.Load4(entry.y + further + 16u * j);
            set += further;
        }
        const FaceView view = face_view(c, face, corners);
        bool drawn = view.clip == 0u;
        if (corners == 3u && face_away(view))
            drawn = false;
        if (camera == 0u)
        {
            [loop] for (uint t = 0u; t < triangles; ++t)
                Indices.Store3(12u * (entry.w + t), drawn ? uint3(entry.z + t, entry.z + t + 1u, entry.z + t + 2u) : uint3(entry.z, entry.z, entry.z));
            if (!drawn)
                return;
        }
        if (camera == 0u || ownBefore)
        {
            if ((flags & FACE_LIT) != 0u)
            {
                [loop] for (uint part = 0u; part < triangles; ++part)
                {
                    uint4 a0 = face.at[0], b0 = face.at[corners - 1u], b1 = face.at[0]; // (0 - 1) x (last - 0)
                    if (part != 0u)
                        a0 = face.at[3], b0 = face.at[2], b1 = face.at[1]; // (3 - 1) x (2 - 1)
                    colours[part] = face_colour(c, face_side(a0, face.at[1]), face_side(b0, b1));
                }
                if (corners == 3u)
                    colours[1] = colours[0];
            }
            if ((flags & FACE_FLAT) != 0u)
                colours[0] = colours[1];
        }
        [loop] for (uint slot = 0u; slot < corners; ++slot)
        {
            const uint corner = slot < 2u || corners == 3u ? slot : 5u - slot; // a quad's go out 0, 1, 3, 2
            uint3 st = Input.Load3(set + 16u * slot);
            if (corners == 3u)
                st.y = S_MUL(face.at[corner].y, r1.w);
            const uint w = view.q[(r0.w >> (8u + 2u * slot)) & 3u]; // the corner whose 1 / w the texture coordinates take
            StripVertex v = face_vertex(view, corner, st, w, colours[slot < 2u ? 0u : 1u], r1.x, r1.y);
            if (camera == 0u)
            {
                fogs[slot] = v.fog;
                store(Vertices, entry.z + slot, v);
                continue;
            }
            if (!drawn && slot >= 2u) // twinOf (render_gs.h): the program leaves no fog in the vertices that would draw
                v.fog = fogs[slot];
            store(BetweenVertices, entry.z + slot, v);
        }
    }
}

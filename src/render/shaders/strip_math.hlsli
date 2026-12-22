// What a model program's strip loop (render_vu1_model.cpp, ModelProgram::stripRun) and the GS stage after it (render_gs.cpp,
// Gs::makeVertex) do to one vertex and one triangle, operation for operation, on exact_float.hlsli's arithmetic. Included once
// for each way of doing the arithmetic, with these set:
//   STRIP(name)            the name of the functions and types of that way
//   S_MUL S_ADD S_SUB      toward zero (the VU programs')
//   S_MULN S_ADDN S_SUBN   to nearest (the GS stage's)
//   S_WORD(c, row, lane)   a word of the constants
//   S_LOOP                 how its loops are compiled: the whole-number way kept short, the card's unrolled
// C++ can include it too, as exact_float.hlsli (LOCAL-AI/tools/strip_fuzz.cpp holds it against the C++ code itself).

#ifndef STRIP_MATH_COMMON
#define STRIP_MATH_COMMON

// render_vu1.h, StripConstants, as rows of four words: the screen matrix (0), the clip matrix (4), the light matrix (8), the light
// colours (11) and the ambient (14), the batch's colour (15), the fog's a and b (16)
struct StripConstants
{
    uint4 rows[17];
    uint at; // where they lie in the shader's input
};
static const uint STRIP_LIGHT_COLOUR = 11u;
static const uint STRIP_AMBIENT = 14u;
static const uint STRIP_BATCH_COLOUR = 15u;
static const uint STRIP_FOG_ROW = 16u;

// The vertex as the frame has it (render_gs.h, Vertex), and what the triangles it belongs to need of it.
struct StripVertex
{
    uint x, y, z, rgba, s, t, q, fog;
    uint screenX, screenY; // before the GS's offset
    uint clip;             // the clip test's six bits
};

static const uint STRIP_FOG = 1u;   // the fog loop (else the no-fog one: F is w / w)
static const uint STRIP_UNLIT = 2u; // 0x1A8330: the vertex's own colour, but for the last vertex

static const uint STRIP_ONE = 0x3F800000u;
static const uint STRIP_TWO = 0x40000000u;
static const uint STRIP_255 = 0x437F0000u;
static const uint STRIP_2_M32 = 0x2F800000u; // 2^-32

// An integer to a float with 12 fraction bits (ITOF12): the power of two is exact.
uint strip_fixed12(int v)
{
    const uint f = xf_fromInt(v);
    return f == 0u ? 0u : f - (12u << 23);
}

// CLIPw.xyz's two bits of one lane: over |w|, under -|w|
uint strip_clipLane(uint v, uint absW) { return (xf_gt(v, absW) ? 1u : 0u) | (xf_lt(v, absW | XF_SIGN) ? 2u : 0u); }

// A colour lane at most 255, truncated, its low byte
uint strip_byte(uint f) { return (uint)xf_ftoi(xf_min(f, STRIP_255)) & 0xFFu; }

// F as the GS takes it: whole, over 255
uint strip_fog(uint f)
{
    if (xf_isnan(f))
        return xf_quiet(f);
    const uint clamped = xf_lt(f, 0u) ? 0u : (xf_lt(STRIP_255, f) ? STRIP_255 : f);
    return clamped == XF_SIGN ? XF_SIGN : xf_over255((uint)xf_ftoi(clamped)); // -0 stays
}
#endif

StripVertex STRIP(vertex)(StripConstants c, uint4 position, uint4 normal, uint4 colour, uint4 stq, uint flags, bool last, uint ofx,
                          uint ofy)
{
    StripVertex o;
    uint4 p = uint4(0u, 0u, 0u, 0u), n = p, own = p;
    S_LOOP for (uint i = 0u; i < 4u; ++i)
    {
        p[i] = strip_fixed12((int)position[i]);
        n[i] = strip_fixed12((int)normal[i]);
        own[i] = xf_fromInt((int)colour[i]);
    }

    // Four products with the constants' rows, ((row 0 x + row 1 y) + row 2 z) + row 3 w in the VU's MULA / MADDA order: the
    // position through the screen matrix and the clip matrix, the normal into light space (each term at least 0), and those
    // terms through the light colours (the ambient is added below).
    const bool lit = last || (flags & STRIP_UNLIT) == 0u; // in this order: exact_float.hlsli
    uint4 screen = uint4(0u, 0u, 0u, 0u), clip = screen, terms = screen, light = screen;
    S_LOOP for (uint product = 0u; product < 4u; ++product)
    {
        if (product < 2u || lit)
        {
            const uint first = product == 3u ? STRIP_LIGHT_COLOUR : product * 4u, rows = product < 2u ? 4u : 3u;
            uint4 v = p;
            if (product == 2u)
                v = n;
            if (product == 3u)
                v = terms;
            uint4 r = uint4(0u, 0u, 0u, 0u);
            S_LOOP for (uint lane = 0u; lane < 4u; ++lane)
            {
                uint sum = 0u;
                S_LOOP for (uint row = 0u; row < 4u; ++row)
                {
                    if (row < rows)
                    {
                        const uint part = S_MUL(S_WORD(c, first + row, lane), v[row]);
                        if (row == 0u)
                            sum = part;
                        else
                            sum = S_ADD(sum, part);
                    }
                }
                r[lane] = product == 2u ? xf_max(sum, 0u) : sum;
            }
            if (product == 0u)
                screen = r;
            if (product == 1u)
                clip = r;
            if (product == 2u)
                terms = r;
            if (product == 3u)
                light = r;
        }
    }

    const uint q = xf_rcp(screen.w);
    const bool fogged = (flags & STRIP_FOG) != 0u;
    uint4 there = uint4(0u, 0u, 0u, 0u), st = there; // on screen, and the texture coordinates, over w
    S_LOOP for (uint k = 0u; k < 4u; ++k)
    {
        if (k < 3u || !fogged)
            there[k] = S_MUL(screen[k], q);
        if (k < 3u)
            st[k] = S_MUL(stq[k], q);
    }
    o.screenX = there.x;
    o.screenY = there.y;

    const uint absW = xf_abs(clip.w);
    o.clip = 0u;
    S_LOOP for (uint side = 0u; side < 3u; ++side)
        o.clip |= strip_clipLane(clip[side], absW) << (2u * side);

    // the colour: the light at the vertex plus the ambient, times its own colour, times the batch's (0x1A8330 leaves the light
    // out, but for the strip's last vertex, and the batch's alpha)
    o.rgba = 0u;
    S_LOOP for (uint part = 0u; part < 4u; ++part)
    {
        uint f = own[part];
        if (lit)
            f = S_MUL(S_ADD(light[part], S_WORD(c, STRIP_AMBIENT, part)), f);
        if (part < 3u || (flags & STRIP_UNLIT) == 0u)
            f = S_MUL(f, S_WORD(c, STRIP_BATCH_COLOUR, part));
        o.rgba |= strip_byte(f) << (8u * part);
    }

    uint fog = there.w;
    if (fogged)
        fog = xf_max(xf_min(S_ADD(S_WORD(c, STRIP_FOG_ROW, 0u), S_MUL(S_WORD(c, STRIP_FOG_ROW, 1u), q)), STRIP_255), 0u);

    // the GS stage: the frame's pixels, Z over 2^32, Q never 0
    o.x = S_SUBN(there.x, ofx);
    o.y = S_MULN(S_SUBN(there.y, ofy), STRIP_TWO);
    o.z = S_MULN(xf_max(there.z, 0u), STRIP_2_M32);
    o.s = st.x;
    o.t = st.y;
    o.q = xf_abs(st.z) == 0u ? STRIP_ONE : st.z;
    o.fog = strip_fog(fog);
    return o;
}

// Whether the triangle a, b, c faces the camera: the cross product of its edges on screen, times the sign in its last vertex's
// normal w, is positive (and neither tiny nor past the largest number, as the VU's flags have it).
bool STRIP(facing)(uint ax, uint ay, uint bx, uint by, uint cx, uint cy, int sign)
{
    const uint4 from = uint4(ax, ay, cx, cy), to = uint4(bx, by, bx, by);
    uint4 e = uint4(0u, 0u, 0u, 0u);
    S_LOOP for (uint i = 0u; i < 4u; ++i)
        e[i] = S_SUB(from[i], to[i]);
    const uint cross = S_SUB(S_MUL(e.z, e.y), S_MUL(e.x, e.w));
    const uint product = S_MUL(cross, strip_fixed12(sign));
    return product >= 0x00800000u && product <= 0x7F7FFFFFu;
}

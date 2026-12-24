// What a terrain pass (render_vu1_terrain.cpp, faceVertices) and the GS stage after it do to one quad or triangle, operation for
// operation, on exact_float.hlsli's arithmetic. Included after strip_math.hlsli, with the same macros set (that file).

static const uint FACE_TRIANGLE = 1u; // three corners, T from the height, and none that turns away
static const uint FACE_LIT = 2u;      // a colour for each half from its normal, else one for all
static const uint FACE_FLAT = 4u;     // the GS gives a triangle its last vertex's colour
static const uint FACE_OWN_BEFORE = 64u; // the water: its waves and texture coordinates moved since the frame before

struct Face
{
    uint4 at[4]; // the corners as VU1 memory has them: a point and a word of the draw's data
};
// A face before one camera: its corners on screen, over w, 1 / w and fog; the clip test's bits of all of them.
struct FaceView
{
    uint x[4], y[4], z[4], q[4], fog[4];
    uint clip;
};

FaceView face_view(StripConstants c, Face face, uint corners)
{
    FaceView o;
    o.clip = 0u;
    S_LOOP for (uint k = 0u; k < 4u; ++k)
    {
        o.x[k] = o.y[k] = o.z[k] = o.q[k] = o.fog[k] = 0u;
        if (k < corners)
        {
            const uint4 p = uint4(face.at[k].x, face.at[k].y, face.at[k].z, STRIP_ONE);
            uint4 screen = uint4(0u, 0u, 0u, 0u), clip = screen;
            S_LOOP for (uint product = 0u; product < 2u; ++product) // the screen matrix, the clip matrix
            {
                uint4 r = uint4(0u, 0u, 0u, 0u);
                S_LOOP for (uint lane = 0u; lane < 4u; ++lane)
                {
                    uint sum = 0u;
                    S_LOOP for (uint row = 0u; row < 4u; ++row)
                    {
                        const uint part = S_MUL(S_WORD(c, product * 4u + row, lane), p[row]);
                        if (row == 0u)
                            sum = part;
                        else
                            sum = S_ADD(sum, part);
                    }
                    r[lane] = sum;
                }
                if (product == 0u)
                    screen = r;
                else
                    clip = r;
            }
            const uint q = xf_rcp(screen.w);
            o.q[k] = q;
            o.x[k] = S_MUL(screen.x, q);
            o.y[k] = S_MUL(screen.y, q);
            o.z[k] = S_MUL(screen.z, q);
            o.fog[k] = xf_max(xf_min(S_ADD(S_WORD(c, STRIP_FOG_ROW, 0u), S_MUL(S_WORD(c, STRIP_FOG_ROW, 1u), q)), STRIP_255), 0u);
            const uint absW = xf_abs(clip.w);
            S_LOOP for (uint side = 0u; side < 3u; ++side)
                o.clip |= strip_clipLane(clip[side], absW) << (2u * side);
        }
    }
    return o;
}

// Whether a triangle turns away: the cross product of its sides on screen below zero.
bool face_away(FaceView v)
{
    const uint e0x = S_SUB(v.x[0], v.x[1]), e0y = S_SUB(v.y[0], v.y[1]), e1x = S_SUB(v.x[0], v.x[2]), e1y = S_SUB(v.y[0], v.y[2]);
    return xf_lt(S_SUB(S_MUL(e0x, e1y), S_MUL(e1x, e0y)), 0u);
}

// The colour of the face with the sides a and b: its normal, over its length, into light space, each term at least 0, through the
// light colours plus the ambient, times the pass's colour scale.
uint face_colour(StripConstants c, uint3 a, uint3 b)
{
    const uint nx = S_SUB(S_MUL(a.y, b.z), S_MUL(b.y, a.z)), ny = S_SUB(S_MUL(a.z, b.x), S_MUL(b.z, a.x)), nz = S_SUB(S_MUL(a.x, b.y), S_MUL(b.x, a.y));
    const uint length2 = S_ADD(S_ADD(S_MUL(nx, nx), S_MUL(ny, ny)), S_MUL(nz, nz));
    const uint k = xf_rcp(xf_sqrt(length2));
    const uint4 n = uint4(S_MUL(nx, k), S_MUL(ny, k), S_MUL(nz, k), 0u);
    uint4 terms = uint4(0u, 0u, 0u, 0u);
    uint rgba = 0u;
    S_LOOP for (uint product = 0u; product < 2u; ++product) // the light matrix, then the light colours
    {
        S_LOOP for (uint lane = 0u; lane < 4u; ++lane)
        {
            const uint first = product == 0u ? 8u : STRIP_LIGHT_COLOUR;
            uint sum = 0u;
            S_LOOP for (uint row = 0u; row < 3u; ++row)
            {
                uint v = n[row];
                if (product != 0u)
                    v = terms[row];
                const uint part = S_MUL(S_WORD(c, first + row, lane), v);
                if (row == 0u)
                    sum = part;
                else
                    sum = S_ADD(sum, part);
            }
            if (product == 0u)
                terms[lane] = xf_max(sum, 0u);
            else
                rgba |= strip_byte(S_MUL(S_WORD(c, STRIP_BATCH_COLOUR, lane), S_ADD(sum, S_WORD(c, STRIP_AMBIENT, lane)))) << (8u * lane);
        }
    }
    return rgba;
}

uint3 face_side(uint4 a, uint4 b) { return uint3(S_SUB(a.x, b.x), S_SUB(a.y, b.y), S_SUB(a.z, b.z)); }

// The vertex a corner becomes: the frame's pixels, Z over 2^32, the texture coordinates `st` (S, T, Q) times w, Q never 0.
StripVertex face_vertex(FaceView v, uint k, uint3 st, uint w, uint rgba, uint ofx, uint ofy)
{
    StripVertex o;
    o.x = S_SUBN(v.x[k], ofx);
    o.y = S_MULN(S_SUBN(v.y[k], ofy), STRIP_TWO);
    o.z = S_MULN(xf_max(v.z[k], 0u), STRIP_2_M32);
    o.rgba = rgba;
    o.s = S_MUL(st.x, w);
    o.t = S_MUL(st.y, w);
    const uint q = S_MUL(st.z, w);
    o.q = xf_abs(q) == 0u ? STRIP_ONE : q;
    o.fog = strip_fog(v.fog[k]);
    o.screenX = v.x[k];
    o.screenY = v.y[k];
    o.clip = v.clip;
    return o;
}

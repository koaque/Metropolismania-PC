// The native renderer's one draw shader pair (plan N3): what the GS does per vertex and per pixel for the game's draws.
// Positions arrive in a progressive 640 x 448 frame; colours as the GS has them (0x80 is 1.0, so a byte b reads as b / 255
// here and the GS's "/ 128" becomes "* 255 / 128"). Bindings follow SDL GPU's convention: the fragment stage's texture and
// sampler in space2, its uniforms in space3.

struct VSInput
{
    float2 position : TEXCOORD0; // frame pixels
    float depth : TEXCOORD1;     // GS Z / 2^32
    float4 color : TEXCOORD2;    // RGBA bytes / 255
    float3 stq : TEXCOORD3;
    float fog : TEXCOORD4;
    // the same vertex as the frame before saw it (a picture between two frames, Moment below 1)
    float2 positionBefore : TEXCOORD5;
    float depthBefore : TEXCOORD6;
    float4 colorBefore : TEXCOORD7;
    float3 stqBefore : TEXCOORD8;
    float fogBefore : TEXCOORD9;
};

struct VSOutput
{
    float4 position : SV_Position;
    noperspective float4 color : TEXCOORD0;
    noperspective float3 stq : TEXCOORD1;
    noperspective float fog : TEXCOORD2;
};

// x in the frame -> x on the target: 1 and 0, except for the HUD on a widened frame (kept at its own proportions in the middle;
// with Extend, a point at or past the frame's edge goes to the target's edge, so a HUD model that covers the screen still does)
cbuffer VertexParams : register(b0, space1)
{
    float XScale;
    float XOffset;
    float Extend;
    float Moment; // of the picture, between the frame before (0) and the frame (1)
    // The camera turned by the mouse's newest movement (render_look.h)
    float Late;    // 0 not, 1 by the matrix, 2 the sky: by the shifts
    float ShiftS, ShiftY;
    float YOffset; // y in the frame -> y on the target, as XOffset
    float4 TurnX, TurnY, TurnZ, TurnW;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    float2 position = input.position;
    float depth = input.depth;
    output.color = input.color;
    output.stq = input.stq;
    output.fog = input.fog;
    // Between two frames a point moves in a straight line before the divide by its depth w. What the vertices hold is divided
    // already, and their Q is 1 / w (1 for 2D), so the divided values are blended with the frame before's weighed by w: exactly
    // where the camera moved from one place to the other would show it. A vertex that did not move gives itself, to the bit.
    if (Moment < 1.0)
    {
        const float before = (1.0 - Moment) * input.stq.z, now = Moment * input.stqBefore.z;
        const float k = before / (before + now);
        position += (input.positionBefore - input.position) * k;
        depth += (input.depthBefore - input.depth) * k;
        output.stq += (input.stqBefore - input.stq) * k;
        output.color += (input.colorBefore - input.color) * (1.0 - Moment);
        output.fog += (input.fogBefore - input.fog) * (1.0 - Moment);
    }
    if (Late == 1.0)
    {
        // back to before the divide by w (Q is 1 / w), and through the matrix; what comes to lie behind the camera is not drawn (the
        // corner far off with w below 0 is cut away to nothing)
        const float4 place = float4(position, depth, 1.0) / output.stq.z;
        const float w = dot(TurnW, place);
        if (!(w > 0.05))
        {
            output.position = float4(0.0, 0.0, 0.0, -1.0e6);
            return output;
        }
        position = float2(dot(TurnX, place), dot(TurnY, place)) / w;
        depth = max(dot(TurnZ, place) / w, 0.0);
        output.stq *= 1.0 / (w * output.stq.z);
    }
    else if (Late == 2.0)
    {
        output.stq.x += ShiftS;
        if (position.y < 447.5) // the lower band reaches the bottom all the same
            position.y += ShiftY;
    }
    float x = position.x * XScale + XOffset;
    if (Extend != 0.0 && position.x <= 0.5)
        x = min(x, 0.0);
    else if (Extend != 0.0 && position.x >= 639.5)
        x = max(x, 640.0);
    output.position = float4(x / 320.0 - 1.0, 1.0 - (position.y + YOffset) / 224.0, depth, 1.0);
    return output;
}

// Texels are read one by one (Load) so that the GS's wrap modes, region clamp included, and its bilinear filter can be
// followed exactly; the sampler is bound because SDL GPU binds textures with one, and is not used.
Texture2D<float4> Texture : register(t0, space2);
SamplerState Sampler : register(s0, space2);

cbuffer DrawParams : register(b0, space3)
{
    uint Flags;      // 1 textured, 2 texture alpha (TCC), 4 fog, 8 bilinear, 16/32 drawn one texel to one frame pixel in x/y;
                     // bits 8-9 the texture function (TFX), 12-13 and 14-15 the wrap modes (WMS, WMT), 16-17 how such 2D is
                     // enlarged (MMPC_RENDER_FILTER_2D: 0 sharp, 1 smooth, 2 ps2); 1 << 18 a draw that is not blended but
                     // tests its alpha, of a texture with holes (fences, railings); 19-22 the target's samples a pixel
    uint AlphaTest;  // ATST: 0 never, 1 always, 2 less, 3 lequal, 4 equal, 5 gequal, 6 greater, 7 notequal
    float AlphaRef;  // AREF, 0..255
    float Scale;     // render target pixels per frame pixel, down
    float4 FogColor; // FOGCOL / 255
    uint4 Region;    // CLAMP's MINU, MAXU, MINV, MAXV
    float4 SnapX;    // across: render target pixels per frame pixel of this draw, and where its frame x 0 and y 0 lie on the target
    uint4 TexRect;   // the texture's corner in the bound texture (a cell of an atlas page) and its size
    uint4 Mip;       // anisotropic filtering: the most samples (1: off) and the texture's mip levels
};

// One texel coordinate through the GS's wrap mode: 0 repeat, 1 clamp, 2 region clamp, 3 region repeat.
int wrap(int c, uint mode, int size, int lo, int hi)
{
    if (mode == 0u)
        return c & (size - 1);
    if (mode == 1u)
        return clamp(c, 0, size - 1);
    if (mode == 2u)
        return clamp(c, lo, hi);
    return (c & lo) | hi;
}

// A texture from GS memory has a power-of-two size, and the region modes can name texels past it (the GS reads on into
// memory; here they wrap within the texture, so as not to read a neighbour in the atlas). The previous frame (any size,
// 640 x 448 times the scale) is only ever clamped, so its coordinates are in range already and must not be masked.
int inside(int c, int size)
{
    return (size & (size - 1)) == 0 ? c & (size - 1) : clamp(c, 0, size - 1);
}

float4 fetch(int2 c, int2 size)
{
    const uint wms = (Flags >> 12) & 3u, wmt = (Flags >> 14) & 3u;
    const int x = wrap(c.x, wms, size.x, (int)Region.x, (int)Region.y);
    const int y = wrap(c.y, wmt, size.y, (int)Region.z, (int)Region.w);
    return Texture.Load(int3(int2(TexRect.xy) + int2(inside(x, size.x), inside(y, size.y)), 0));
}

// The same at mip level `level` (anisotropic filtering): the texture there is its size >> level, at its place >> level; the
// wrap modes act as at the first level (region bounds shifted down with it).
float4 fetchLevel(int2 c, int2 size0, int level)
{
    const int2 size = max(size0 >> level, int2(1, 1));
    const uint wms = (Flags >> 12) & 3u, wmt = (Flags >> 14) & 3u;
    int x, y;
    if (wms == 3u)
        x = (((c.x << level) & (int)Region.x) | (int)Region.y) >> level;
    else
        x = wrap(c.x, wms, size.x, (int)Region.x >> level, (int)Region.y >> level);
    if (wmt == 3u)
        y = (((c.y << level) & (int)Region.z) | (int)Region.w) >> level;
    else
        y = wrap(c.y, wmt, size.y, (int)Region.z >> level, (int)Region.w >> level);
    return Texture.Load(int3((int2(TexRect.xy) >> level) + int2(inside(x, size.x), inside(y, size.y)), level));
}

// The GS's bilinear filter (half a texel back, four texels) at a mip level; uv in texels of the first level.
float4 bilinearLevel(float2 uv, int2 size0, int level)
{
    const float2 p = uv / float(1u << (uint)level) - 0.5;
    const float2 base = floor(p);
    const float2 f = p - base;
    const int2 i = int2(base);
    const float4 a = fetchLevel(i, size0, level), b = fetchLevel(i + int2(1, 0), size0, level);
    const float4 c = fetchLevel(i + int2(0, 1), size0, level), d = fetchLevel(i + int2(1, 1), size0, level);
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// What a render pixel covers in the texture, from its texel steps across and down: an ellipse, whose axes these are (the singular
// values of the two steps). The steps' own lengths will not do: on a trim that reads a single row of its texture both go along
// that row, and taking the shorter for the ellipse's width reads a coarse mip level, the rows beside it mixed in.
float2 footprint(float2 axisX, float2 axisY, out float minor)
{
    const float a = axisX.x * axisX.x + axisY.x * axisY.x, b = axisX.x * axisX.y + axisY.x * axisY.y, c = axisX.y * axisX.y + axisY.y * axisY.y;
    const float mean = 0.5 * (a + c), apart = sqrt(0.25 * (a - c) * (a - c) + b * b);
    const float2 way = a >= c ? float2(0.5 * (a - c) + apart, b) : float2(b, 0.5 * (c - a) + apart);
    const float across = length(way);
    minor = max(sqrt(max(mean - apart, 0.0)), 1.0); // a sample is a texel wide at least
    return (across > 0.0 ? way / across : float2(1.0, 0.0)) * sqrt(mean + apart);
}

// Anisotropic filtering (an enhancement; the GS takes one sample a pixel however many texels the pixel covers, which is what
// makes distant and slanted textures shimmer): up to Mip.x bilinear samples spread along the long axis of the pixel's
// footprint in the texture, from the mip level that makes each sample cover about a texel across the short axis, blended
// with the next level down (trilinear). `axis` is the long axis (texels), `minor` the short one's length (footprint).
float4 anisotropic(float2 uv, float2 axis, float minor, int2 size0)
{
    const float major = length(axis);
    const float n = clamp(ceil(major / minor), 1.0, float(Mip.x));
    const float lod = clamp(log2(major / n), 0.0, float(Mip.y - 1u));
    const int l0 = int(floor(lod));
    const int l1 = min(l0 + 1, int(Mip.y) - 1);
    const float t = lod - float(l0);
    float4 sum = 0.0;
    for (int k = 0; k < 16; ++k)
    {
        if (float(k) >= n)
            break;
        const float2 at = uv + axis * ((float(k) + 0.5) / n - 0.5);
        float4 tap = bilinearLevel(at, size0, l0);
        if (l1 != l0 && t > 0.0)
            tap = lerp(tap, bilinearLevel(at, size0, l1), t);
        sum += tap;
    }
    return sum / n;
}

// The texel as the GS samples it: its bilinear filter (half a texel back, then the four texels around), or the nearest; there its
// fixed-point coordinates land exactly on texel edges, so a float a hair below one is lifted.
float4 plain(float2 uv, int2 size)
{
    if ((Flags & 8u) == 0u)
        return fetch(int2(floor(uv + 1.0 / 64.0)), size);
    const float2 p = uv - 0.5;
    const float2 base = floor(p);
    const float2 f = p - base;
    const int2 i = int2(base);
    const float4 a = fetch(i, size), b = fetch(i + int2(1, 0), size);
    const float4 c = fetch(i + int2(0, 1), size), d = fetch(i + int2(1, 1), size);
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// The GS's alpha test on the byte it has.
bool passes(float a)
{
    switch (AlphaTest)
    {
    case 0u: return false;
    case 2u: return a < AlphaRef;
    case 3u: return a <= AlphaRef;
    case 4u: return a == AlphaRef;
    case 5u: return a >= AlphaRef;
    case 6u: return a > AlphaRef;
    case 7u: return a != AlphaRef;
    default: return true;
    }
}

// The alpha the texture function makes of a texel's and the vertex's.
float alphaOf(float ta, float va)
{
    const uint tfx = (Flags >> 8) & 3u;
    if ((Flags & 2u) == 0u)
        return va;
    return min(tfx == 0u ? floor(ta * va / 128.0) : (tfx == 2u ? ta + va : ta), 255.0);
}

// Where the samples of a pixel lie, in 1/16 pixel from its centre: the standard places, the same on Direct3D and Vulkan.
static const int2 SAMPLES2[2] = {int2(4, 4), int2(-4, -4)};
static const int2 SAMPLES4[4] = {int2(-2, -6), int2(6, -2), int2(-6, 2), int2(2, 6)};
static const int2 SAMPLES8[8] = {int2(1, -3), int2(-1, 3), int2(5, 1), int2(-3, -5), int2(-5, 5), int2(-7, -1), int2(3, 7), int2(7, -7)};

float4 PSMain(VSOutput input, out uint coverage : SV_Coverage) : SV_Target0
{
    coverage = 0xFFFFFFFFu;
    // Colours as the GS computes them, in bytes: the vertex colour, the texture function (modulate is (texel x vertex) >> 7),
    // fog ((colour x F + FOGCOL x (255 - F)) >> 8), each truncated and clamped to 255 as the GS does.
    const float3 vrgb = round(input.color.rgb * 255.0);
    const float va = round(input.color.a * 255.0);
    float3 rgb = vrgb;
    float alpha = va;

    const int2 size = int2(TexRect.zw);
    // S, T and Q are linear across the screen (the divide is per pixel), so moving the point read is done on them before the
    // divide: exact under perspective too.
    const float3 dstqdx = ddx_fine(input.stq), dstqdy = ddy_fine(input.stq);
    float2 uv;
    float3 read; // the S, T and Q it comes from
    // Where the texture is read. The GS samples a pixel at its integer position, where the GPU takes the centre, so texture
    // coordinates are taken half a 1x pixel back (at 1x: the GS's texels exactly). A sprite drawn one texel to one frame pixel
    // instead takes, for each 1x pixel, the texel under the GS's sample point whole (read at the texel's centre), so that it
    // upscales exactly with no bleeding of the neighbouring texels into its edges. (The game draws its text bilinear from
    // texel edges, so on the GS each pixel is half of one texel and half of the next; the texel under the sample point is the
    // second, sharp. A sprite whose coordinates carry the half-texel offset already gets exactly the texel the GS reads.) That
    // is the "sharp" way of enlarging such 2D. "smooth" reads the 2D the GS filters bilinear (the text, pictures) as other
    // draws are read, at every render pixel's own place half a 1x pixel back: in between the GS's own sample points, so no
    // texel the GS does not read; 2D the GS reads nearest stays sharp. "ps2" reads it where the GS does, once a 1x pixel, with
    // the GS's own filter: the GS's 1x picture enlarged.
    const uint filter2d = (Flags >> 16) & 3u;
    const bool smooth = filter2d == 1u && (Flags & 8u) != 0u;
    {
        const float2 pos = input.position.xy;
        const float2 step = float2(SnapX.x, Scale), origin = float2(SnapX.y, SnapX.z);
        const float2 cell = floor((pos - origin) / step) * step + origin; // the 1x pixel's GS sample point
        const bool snapX = (Flags & 16u) != 0u && !smooth, snapY = (Flags & 32u) != 0u && !smooth;
        const float2 shift = float2(snapX ? cell.x - pos.x : -0.5 * step.x, snapY ? cell.y - pos.y : -0.5 * step.y);
        const float3 stq = input.stq + dstqdx * shift.x + dstqdy * shift.y;
        read = stq;
        uv = stq.xy / stq.z * float2(size);
        if (filter2d != 2u) // the texel under it, at its centre (the GS's coordinates land on texel edges: a hair lifted)
        {
            if (snapX)
                uv.x = floor(uv.x + 1.0 / 64.0) + 0.5;
            if (snapY)
                uv.y = floor(uv.y + 1.0 / 64.0) + 0.5;
        }
    }

    // The texel steps of a render pixel across and down, for anisotropic filtering: used where a texture with mip levels is
    // drawn smaller than its texels (more than one texel a pixel), but never for 2D drawn one texel to a pixel.
    const float2 axisX = ddx_fine(uv), axisY = ddy_fine(uv);
    float minor;
    const float2 axis = footprint(axisX, axisY, minor);
    const bool minified = Mip.x > 1u && Mip.y > 1u && (Flags & 48u) == 0u && length(axis) > 1.0;

    if (Flags & 1u)
    {
        float4 texel;
        if (minified)
        {
            texel = anisotropic(uv, axis, minor, size);
            // The mean over holes and bars is hardly ever 0, which is what the game's test leaves out, so a fence would fill up.
            // Without blending the hole is where the GS has it, and only the colour is the mean.
            if (Flags & (1u << 18))
                texel.a = plain(uv, size).a;
        }
        else
            texel = plain(uv, size);
        // With several samples a pixel each has its own say on a hole, as if the picture were drawn that much larger: the edges of
        // the bars come out smooth and the gaps stay open. The colour of a pixel not smoothed above is the mean of the samples that
        // stay, since its centre may lie in a hole, whose texels are often black.
        const uint samples = (Flags >> 19) & 15u;
        if ((Flags & (1u << 18)) && samples > 1u && (Flags & 48u) == 0u)
        {
            coverage = 0u;
            float4 stay = 0.0;
            for (uint k = 0u; k < 8u; ++k)
            {
                if (k >= samples)
                    break;
                const float2 to = float2(samples == 2u ? SAMPLES2[k & 1u] : samples == 4u ? SAMPLES4[k & 3u] : SAMPLES8[k]) / 16.0;
                const float3 stq = read + dstqdx * to.x + dstqdy * to.y;
                const float4 at = plain(stq.xy / stq.z * float2(size), size);
                if (passes(alphaOf(round(at.a * 255.0), va)))
                {
                    coverage |= 1u << k;
                    stay += float4(at.rgb, 1.0);
                }
            }
            if (coverage == 0u)
                discard;
            if (!minified)
                texel.rgb = stay.rgb / max(stay.a, 1.0);
        }
        const float4 t = round(texel * 255.0);
        const uint tfx = (Flags >> 8) & 3u;
        if (tfx == 0u) // modulate
        {
            rgb = floor(t.rgb * vrgb / 128.0);
        }
        else if (tfx == 1u) // decal
        {
            rgb = t.rgb;
        }
        else // highlight, highlight2
        {
            rgb = floor(t.rgb * vrgb / 128.0) + va;
        }
        alpha = alphaOf(t.a, va);
    }
    rgb = min(rgb, 255.0);
    alpha = min(alpha, 255.0);
    if (Flags & 4u)
    {
        const float f = round(saturate(input.fog) * 255.0);
        rgb = floor((rgb * f + round(FogColor.rgb * 255.0) * (255.0 - f)) / 256.0);
    }

    if (coverage == 0xFFFFFFFFu && !passes(alpha)) // else its samples were tested
        discard;
    // Blending reads alpha as the GS does (0x80 is 1.0); the target keeps the GS's byte (the pipelines store alpha x 128 / 255,
    // render_native.cpp), which a later frame reading this one back as a texture sees.
    return float4(rgb / 255.0, saturate(alpha / 128.0));
}

// The native renderer's float arithmetic on the GPU, bit for bit as the CPU does it (plan GG, docs/RENDERER.md). The VU1
// programs run under SSE rounding toward zero (render_vu1.cpp, runVuProgram); the GS stage's conversions round to nearest.
// Floats travel as their bits (uint), so the shader compiler never folds, fuses or reorders an operation.
//
// Two ways, picked by XF_FAST:
// - compatible (0): whole-number arithmetic only, each result rounded by hand (after Berkeley SoftFloat 3's f32 routines):
//   exact on any GPU;
// - fast (1): multiply, add and subtract on the card's own float unit, which rounds to nearest, then the result moved one step
//   toward zero when the exact error term (Knuth's TwoSum, Dekker's TwoProduct) shows it was rounded away from zero. Only for
//   operands where every step of that is exact (no tiny numbers, no overflow); the rest, division and square root take the
//   whole-number way.
// NaN results follow SSE: a NaN operand, quieted (the first one when both are), else the default NaN 0xFFC00000. Tiny
// (denormal) numbers are kept, as the CPU keeps them.
//
// C++ can include this too (a CPU test against SSE): it defines uint, uint2, asuint, asfloat, firstbithigh and an empty
// `precise`.
//
// Never write `x == constant || ...` on whole numbers here, the equality first: AMD's Vulkan compiler (driver 32.0.21025, Windows)
// then takes x for the constant in whatever comes after, true or not (2026-12-21: every product came out wrong). A test of its
// own, a range (`x - 1u > 251u`) or the equality last are all right. The self-check (render_geometry.cpp) would tell.

#ifndef XF_FAST
#define XF_FAST 0
#endif

static const uint XF_SIGN = 0x80000000u;
static const uint XF_DEFAULT_NAN = 0xFFC00000u;
static const uint XF_RN = 0u; // round to nearest, ties to even
static const uint XF_RZ = 1u; // round toward zero

bool xf_isnan(uint a) { return (a & 0x7FFFFFFFu) > 0x7F800000u; }
uint xf_quiet(uint a) { return a | 0x00400000u; }
// The NaN SSE returns when an operand is one: the first's if it is, else the second's.
uint xf_nan2(uint a, uint b) { return xf_isnan(a) ? xf_quiet(a) : xf_quiet(b); }
uint xf_abs(uint a) { return a & 0x7FFFFFFFu; }
uint xf_neg(uint a) { return a ^ XF_SIGN; }

// a >> dist with any bit shifted out kept as bit 0 (SoftFloat's shiftRightJam32)
uint xf_jam(uint a, uint dist)
{
    if (dist == 0u)
        return a;
    if (dist >= 31u)
        return a != 0u ? 1u : 0u;
    return (a >> dist) | ((a << (32u - dist)) != 0u ? 1u : 0u);
}

// The float of sign, exponent and significand, rounded: `sig` has its integer bit at bit 30 and seven rounding bits below,
// the value being sig x 2^(ex - 156) (SoftFloat's roundPackToF32). ex below 0 makes a tiny number.
uint xf_pack(uint sign, int ex, uint sig, uint rm)
{
    const uint increment = rm == XF_RN ? 0x40u : 0u;
    uint roundBits = sig & 0x7Fu;
    if (ex < 0)
    {
        sig = xf_jam(sig, (uint)(-ex));
        ex = 0;
        roundBits = sig & 0x7Fu;
    }
    else if (ex + (int)((sig + increment) >> 31) > 0xFD)
        return (sign << 31) | (rm == XF_RN ? 0x7F800000u : 0x7F7FFFFFu); // overflow: infinity, or the largest finite toward zero
    sig = (sig + increment) >> 7;
    if (rm == XF_RN && roundBits == 0x40u)
        sig &= ~1u; // a tie: to even
    if (sig == 0u)
        ex = 0;
    return (sign << 31) + ((uint)ex << 23) + sig; // + carries the integer bit into the exponent
}

// How far a tiny number's significand moves up to have its integer bit at 23 (its exponent becomes 1 - that).
uint xf_tinyShift(uint sig) { return 23u - firstbithigh(sig); }

// a x b as 64 bits (x the high word, y the low), from 16-bit pieces
uint2 xf_mul64(uint a, uint b)
{
    const uint a0 = a & 0xFFFFu, a1 = a >> 16, b0 = b & 0xFFFFu, b1 = b >> 16;
    const uint p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint mid = (p00 >> 16) + (p01 & 0xFFFFu) + (p10 & 0xFFFFu);
    return uint2(p11 + (p01 >> 16) + (p10 >> 16) + (mid >> 16), (p00 & 0xFFFFu) | (mid << 16));
}

// ---- the whole-number way ----

uint xf_mulSoft(uint a, uint b, uint rm)
{
    const uint sign = (a ^ b) >> 31;
    if (xf_isnan(a) || xf_isnan(b))
        return xf_nan2(a, b);
    const uint absA = xf_abs(a), absB = xf_abs(b);
    if (absA == 0x7F800000u)
        return absB == 0u ? XF_DEFAULT_NAN : (sign << 31) | 0x7F800000u;
    if (absB == 0x7F800000u)
        return absA == 0u ? XF_DEFAULT_NAN : (sign << 31) | 0x7F800000u;
    if (absA == 0u)
        return sign << 31;
    if (absB == 0u)
        return sign << 31;
    int expA = (int)(absA >> 23), expB = (int)(absB >> 23);
    uint sigA = absA & 0x7FFFFFu, sigB = absB & 0x7FFFFFu;
    if (expA == 0)
    {
        const uint shiftA = xf_tinyShift(sigA);
        sigA <<= shiftA;
        expA = 1 - (int)shiftA;
    }
    if (expB == 0)
    {
        const uint shiftB = xf_tinyShift(sigB);
        sigB <<= shiftB;
        expB = 1 - (int)shiftB;
    }
    sigA = (sigA | 0x800000u) << 7;
    sigB = (sigB | 0x800000u) << 8;
    const uint2 product = xf_mul64(sigA, sigB);
    uint sig = product.x | (product.y != 0u ? 1u : 0u);
    int ex = expA + expB - 0x7F;
    if (sig < 0x40000000u)
    {
        ex -= 1;
        sig <<= 1;
    }
    return xf_pack(sign, ex, sig, rm);
}

uint xf_addSoft(uint a, uint b, uint rm)
{
    if (xf_isnan(a) || xf_isnan(b))
        return xf_nan2(a, b);
    const uint absA = xf_abs(a), absB = xf_abs(b);
    if (absA == 0x7F800000u)
        return absB == 0x7F800000u && ((a ^ b) & XF_SIGN) != 0u ? XF_DEFAULT_NAN : a;
    if (absB == 0x7F800000u)
        return b;
    if (absA == 0u)
        return absB == 0u ? (a & b) : b; // two zeros: -0 only when both are
    if (absB == 0u)
        return a;
    const bool aBigger = absA >= absB;
    const uint big = aBigger ? a : b, small = aBigger ? b : a;
    const uint eBig = (big >> 23) & 0xFFu, eSmall = (small >> 23) & 0xFFu;
    const int expBig = eBig != 0u ? (int)eBig : 1, expSmall = eSmall != 0u ? (int)eSmall : 1;
    const uint sigBig = ((big & 0x7FFFFFu) | (eBig != 0u ? 0x800000u : 0u)) << 6; // integer bit at 29
    const uint sigSmall = xf_jam(((small & 0x7FFFFFu) | (eSmall != 0u ? 0x800000u : 0u)) << 6, (uint)(expBig - expSmall));
    uint sig = ((a ^ b) & XF_SIGN) == 0u ? sigBig + sigSmall : sigBig - sigSmall;
    if (sig == 0u)
        return 0u; // equal sizes, opposite signs: +0
    const uint shift = 30u - firstbithigh(sig);
    return xf_pack(big >> 31, expBig - (int)shift, sig << shift, rm);
}

uint xf_divSoft(uint a, uint b, uint rm)
{
    const uint sign = (a ^ b) >> 31;
    if (xf_isnan(a) || xf_isnan(b))
        return xf_nan2(a, b);
    const uint absA = xf_abs(a), absB = xf_abs(b);
    if (absA == 0x7F800000u)
        return absB == 0x7F800000u ? XF_DEFAULT_NAN : (sign << 31) | 0x7F800000u;
    if (absB == 0x7F800000u)
        return sign << 31;
    if (absB == 0u)
        return absA == 0u ? XF_DEFAULT_NAN : (sign << 31) | 0x7F800000u;
    if (absA == 0u)
        return sign << 31;
    int expA = (int)(absA >> 23), expB = (int)(absB >> 23);
    uint sigA = absA & 0x7FFFFFu, sigB = absB & 0x7FFFFFu;
    if (expA == 0)
    {
        const uint shiftA = xf_tinyShift(sigA);
        sigA <<= shiftA;
        expA = 1 - (int)shiftA;
    }
    if (expB == 0)
    {
        const uint shiftB = xf_tinyShift(sigB);
        sigB <<= shiftB;
        expB = 1 - (int)shiftB;
    }
    sigA |= 0x800000u;
    sigB |= 0x800000u;
    int ex = expA - expB + 0x7E;
    uint rem = sigA;
    if (sigA < sigB)
    {
        ex -= 1;
        rem = sigA << 1;
    }
    uint quotient = 0u; // 31 bits, the first always 1
    for (int i = 0; i < 31; ++i)
    {
        quotient <<= 1;
        if (rem >= sigB)
        {
            rem -= sigB;
            quotient |= 1u;
        }
        rem <<= 1;
    }
    return xf_pack(sign, ex, quotient | (rem != 0u ? 1u : 0u), rm);
}

uint xf_sqrtSoft(uint a, uint rm)
{
    if (xf_isnan(a))
        return xf_quiet(a);
    if (xf_abs(a) == 0u)
        return a; // +0 and -0
    if ((a & XF_SIGN) != 0u)
        return XF_DEFAULT_NAN;
    if (a == 0x7F800000u)
        return a;
    int ex = (int)(a >> 23);
    uint sig = a & 0x7FFFFFu;
    if (ex == 0)
    {
        const uint shift = xf_tinyShift(sig);
        sig <<= shift;
        ex = 1 - (int)shift;
    }
    sig |= 0x800000u;
    int power = ex - 127; // the value is sig x 2^(power - 23)
    if ((power & 1) != 0)
    {
        sig <<= 1;
        power -= 1;
    }
    // the square root of sig x 2^27 (52 bits), two radicand bits a step: 26 bits of root
    uint bits = sig << 7; // the radicand's top 32 bits; the 20 below them are 0
    uint root = 0u, rem = 0u;
    for (int i = 0; i < 26; ++i)
    {
        rem = (rem << 2) | (bits >> 30);
        bits <<= 2;
        const uint trial = (root << 2) | 1u;
        if (rem >= trial)
        {
            rem -= trial;
            root = (root << 1) | 1u;
        }
        else
            root <<= 1;
    }
    return xf_pack(0u, 126 + power / 2, (root << 5) | (rem != 0u ? 1u : 0u), rm);
}

// 1 / b, toward zero: the card's own quotient as a first guess, then the significand of the true one found from it with whole
// numbers (its product with b's against 2^47), so the guess only has to be near. Anything else takes the long division.
uint xf_rcp(uint b)
{
    const uint e = (b >> 23) & 0xFFu, mant = b & 0x7FFFFFu;
    if (mant == 0u && e - 1u <= 251u)
        return (b & XF_SIGN) | ((254u - e) << 23);
    const uint sigB = mant | 0x800000u;
    uint quotient = (asuint(1.0f / asfloat(0x3F800000u | mant)) & 0x7FFFFFu) | 0x800000u;
    const uint2 product = xf_mul64(quotient, sigB);
    int rem = (int)(0u - product.y); // 2^47 - product, when they are near
    const bool close = product.x + (product.y >> 31) == 0x8000u; // the product within 2^31 of 2^47
    for (int i = 0; i < 4; ++i)
    {
        if (rem < 0)
        {
            quotient -= 1u;
            rem += (int)sigB;
        }
        else if (rem >= (int)sigB)
        {
            quotient += 1u;
            rem -= (int)sigB;
        }
    }
    if (e - 1u <= 251u && close && rem >= 0 && rem < (int)sigB && (quotient >> 23) == 1u)
        return (b & XF_SIGN) | ((253u - e) << 23) | (quotient & 0x7FFFFFu);
    return xf_divSoft(0x3F800000u, b, XF_RZ); // b tiny, or its reciprocal, or no number
}

// k / 255 to nearest, k a whole number 0..255: its binary digits are k's eight over and over.
uint xf_over255(uint k)
{
    if (k == 0u)
        return 0u;
    if (k >= 255u)
        return 0x3F800000u;
    const uint digits = k * 0x01010101u; // k / 255 x 2^32, cut off
    const uint lead = firstbithigh(digits); // 24 at least: the significand and its rounding bit are among them
    const uint sig = lead > 30u ? xf_jam(digits, lead - 30u) : digits << (30u - lead);
    return xf_pack(0u, 94 + (int)lead, sig | 1u, XF_RN);
}

// ---- the operations the renderer uses ----

// IEEE comparisons: false with a NaN, -0 equal to +0.
uint xf_order(uint a) { return (a & XF_SIGN) != 0u ? ~a : a | XF_SIGN; }
bool xf_lt(uint a, uint b)
{
    if (xf_isnan(a) || xf_isnan(b) || xf_abs(a | b) == 0u)
        return false;
    return xf_order(a) < xf_order(b);
}
bool xf_eq(uint a, uint b)
{
    if (xf_isnan(a) || xf_isnan(b))
        return false;
    return xf_abs(a | b) != 0u ? a == b : true;
}
bool xf_gt(uint a, uint b) { return xf_lt(b, a); }
bool xf_le(uint a, uint b) { return xf_lt(a, b) || xf_eq(a, b); }
bool xf_ge(uint a, uint b) { return xf_le(b, a); }
// std::min(a, b) and std::max(a, b)
uint xf_min(uint a, uint b) { return xf_lt(b, a) ? b : a; }
uint xf_max(uint a, uint b) { return xf_lt(a, b) ? b : a; }

// An integer to a float (cvtsi2ss).
uint xf_itof(int x, uint rm)
{
    if (x == 0)
        return 0u;
    const uint sign = x < 0 ? 1u : 0u;
    const uint mag = sign != 0u ? 0u - (uint)x : (uint)x;
    const uint lead = firstbithigh(mag);
    if (lead == 31u)
        return xf_pack(sign, 157, xf_jam(mag, 1u), rm);
    return xf_pack(sign, 126 + (int)lead, mag << (30u - lead), rm);
}

// A float to an integer, truncated (cvttss2si): 0x80000000 for a NaN or anything outside the int range.
int xf_ftoi(uint a)
{
    const uint e = (a >> 23) & 0xFFu;
    if (e < 127u)
        return 0;
    if (e >= 127u + 31u)
        return (int)0x80000000u;
    uint mag = (a & 0x7FFFFFu) | 0x800000u;
    const uint power = e - 127u;
    mag = power >= 23u ? mag << (power - 23u) : mag >> (23u - power);
    return (a & XF_SIGN) != 0u ? -(int)mag : (int)mag;
}

#if XF_FAST
// Both operands of a product the card's float unit may take: each 0, or normal with its exponent within 2^-36 .. 2^36, so the
// product, its halves and its error term are all 0 or normal and nothing overflows.
bool xf_productSafe(uint a, uint b)
{
    const uint ea = (a >> 23) & 0xFFu, eb = (b >> 23) & 0xFFu;
    return (ea - 91u <= 72u || xf_abs(a) == 0u) && (eb - 91u <= 72u || xf_abs(b) == 0u);
}
// And of a sum: each 0 or normal within 2^-95 .. 2^126, so a sum that is not 0 is normal and the error term exact.
bool xf_sumSafe(uint a, uint b)
{
    const uint ea = (a >> 23) & 0xFFu, eb = (b >> 23) & 0xFFu;
    return (ea - 32u <= 220u || xf_abs(a) == 0u) && (eb - 32u <= 220u || xf_abs(b) == 0u);
}
// The result `r` rounded to nearest moved to the rounding toward zero: one step down in size when the exact error `e`
// (the true value minus r) has the other sign.
uint xf_towardZero(uint r, uint e)
{
    return xf_abs(e) != 0u && ((r ^ e) & XF_SIGN) != 0u ? r - 1u : r;
}

// The product and the sum on the card's float unit, for operands that are safe (or a zero times a safe one).
uint xf_mulCard(uint a, uint b, uint rm)
{
    precise float x = asfloat(a), y = asfloat(b);
    precise float p = x * y;
    if (rm == XF_RN)
        return asuint(p);
    // Dekker's TwoProduct: the halves of each operand (Veltkamp's split), and the product's exact error
    precise float cx = 4097.0f * x;
    precise float xh = cx - (cx - x);
    precise float xl = x - xh;
    precise float cy = 4097.0f * y;
    precise float yh = cy - (cy - y);
    precise float yl = y - yh;
    precise float e = xl * yl - (((p - xh * yh) - xl * yh) - xh * yl);
    return xf_towardZero(asuint(p), asuint(e));
}

uint xf_addCard(uint a, uint b, uint rm)
{
    precise float x = asfloat(a), y = asfloat(b);
    precise float s = x + y;
    if (rm == XF_RN)
        return asuint(s);
    // Knuth's TwoSum
    precise float yv = s - x;
    precise float xv = s - yv;
    precise float e = (x - xv) + (y - yv);
    return xf_towardZero(asuint(s), asuint(e));
}

uint xf_mulFast(uint a, uint b, uint rm)
{
    return xf_productSafe(a, b) ? xf_mulCard(a, b, rm) : xf_mulSoft(a, b, rm);
}
uint xf_addFast(uint a, uint b, uint rm)
{
    return xf_sumSafe(a, b) ? xf_addCard(a, b, rm) : xf_addSoft(a, b, rm);
}

// The same without a branch an operation: xf_unsafe is set when an operand was not safe, and what was worked out since it was
// last cleared is then to be done again with the whole-number way.
static bool xf_unsafe = false;
uint xf_mulTry(uint a, uint b, uint rm)
{
    if (!xf_productSafe(a, b))
        xf_unsafe = true;
    return xf_mulCard(a, b, rm);
}
uint xf_addTry(uint a, uint b, uint rm)
{
    if (!xf_sumSafe(a, b))
        xf_unsafe = true;
    return xf_addCard(a, b, rm);
}
#endif

uint xf_mulR(uint a, uint b, uint rm)
{
#if XF_FAST
    return xf_mulFast(a, b, rm);
#else
    return xf_mulSoft(a, b, rm);
#endif
}
uint xf_addR(uint a, uint b, uint rm)
{
#if XF_FAST
    return xf_addFast(a, b, rm);
#else
    return xf_addSoft(a, b, rm);
#endif
}
// a - b: b's sign turned (a NaN stays as it is, as SSE returns it)
uint xf_minus(uint b) { return xf_isnan(b) ? b : xf_neg(b); }
uint xf_subR(uint a, uint b, uint rm) { return xf_addR(a, xf_minus(b), rm); }

// The VU programs' arithmetic (rounding toward zero)
uint xf_mul(uint a, uint b) { return xf_mulR(a, b, XF_RZ); }
uint xf_add(uint a, uint b) { return xf_addR(a, b, XF_RZ); }
uint xf_sub(uint a, uint b) { return xf_subR(a, b, XF_RZ); }
uint xf_div(uint a, uint b) { return xf_divSoft(a, b, XF_RZ); }
uint xf_sqrt(uint a) { return xf_sqrtSoft(a, XF_RZ); }
uint xf_fromInt(int x) { return xf_itof(x, XF_RZ); }
// and the GS stage's (to nearest)
uint xf_mulN(uint a, uint b) { return xf_mulR(a, b, XF_RN); }
uint xf_addN(uint a, uint b) { return xf_addR(a, b, XF_RN); }
uint xf_subN(uint a, uint b) { return xf_subR(a, b, XF_RN); }
uint xf_divN(uint a, uint b) { return xf_divSoft(a, b, XF_RN); }

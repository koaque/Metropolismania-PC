#pragma once

// The vector arithmetic of the native VU1 programs (render_vu1_*.cpp), a lane at a time in the order the VU's MULA / MADDA
// chains add, so each lane's result is the scalar one bit for bit (under the programs' rounding toward zero). On x64 the
// four lanes go through SSE together (separate multiplies and adds, never fused); elsewhere a lane at a time.

#include "render_vu1.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#define MM_VU_SSE 1
#else
#define MM_VU_SSE 0
#endif

namespace mm::render::vumath
{
    struct Vec4
    {
        float x = 0, y = 0, z = 0, w = 0;
        float &operator[](int i) { return (&x)[i]; }
        float operator[](int i) const { return (&x)[i]; }
        Vec4 operator-(const Vec4 &o) const { return {x - o.x, y - o.y, z - o.z, w - o.w}; }
    };

#if MM_VU_SSE
    inline __m128 get(const Vec4 &v) { return _mm_loadu_ps(&v.x); }
    inline Vec4 put(__m128 r)
    {
        Vec4 o;
        _mm_storeu_ps(&o.x, r);
        return o;
    }
#endif

    // The VU's ITOF12 and ITOF0 of a qword's four integer lanes: with 12 fraction bits, or none.
    inline Vec4 fixed12(const uint32_t *lanes)
    {
#if MM_VU_SSE
        const __m128 f = _mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(lanes)));
        return put(_mm_mul_ps(f, _mm_set1_ps(1.0f / 4096.0f)));
#else
        const float k = 1.0f / 4096.0f;
        return {static_cast<int32_t>(lanes[0]) * k, static_cast<int32_t>(lanes[1]) * k, static_cast<int32_t>(lanes[2]) * k,
                static_cast<int32_t>(lanes[3]) * k};
#endif
    }

    inline Vec4 integers(const uint32_t *lanes)
    {
#if MM_VU_SSE
        return put(_mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(lanes))));
#else
        return {static_cast<float>(static_cast<int32_t>(lanes[0])), static_cast<float>(static_cast<int32_t>(lanes[1])),
                static_cast<float>(static_cast<int32_t>(lanes[2])), static_cast<float>(static_cast<int32_t>(lanes[3]))};
#endif
    }

    // v.x * m[0] + v.y * m[1] + v.z * m[2] + v.w * m[3], in the order the VU's MULA / MADDA chain adds them.
    inline Vec4 transform(const Vec4 &v, const Vec4 m[4])
    {
#if MM_VU_SSE
        __m128 r = _mm_add_ps(_mm_mul_ps(get(m[0]), _mm_set1_ps(v.x)), _mm_mul_ps(get(m[1]), _mm_set1_ps(v.y)));
        r = _mm_add_ps(r, _mm_mul_ps(get(m[2]), _mm_set1_ps(v.z)));
        return put(_mm_add_ps(r, _mm_mul_ps(get(m[3]), _mm_set1_ps(v.w))));
#else
        Vec4 r;
        for (int i = 0; i < 4; ++i)
            r[i] = ((m[0][i] * v.x + m[1][i] * v.y) + m[2][i] * v.z) + m[3][i] * v.w;
        return r;
#endif
    }

    inline Vec4 transform3(const Vec4 &v, const Vec4 m[3])
    {
#if MM_VU_SSE
        const __m128 r = _mm_add_ps(_mm_mul_ps(get(m[0]), _mm_set1_ps(v.x)), _mm_mul_ps(get(m[1]), _mm_set1_ps(v.y)));
        return put(_mm_add_ps(r, _mm_mul_ps(get(m[2]), _mm_set1_ps(v.z))));
#else
        Vec4 r;
        for (int i = 0; i < 4; ++i)
            r[i] = (m[0][i] * v.x + m[1][i] * v.y) + m[2][i] * v.z;
        return r;
#endif
    }

    // Each lane at least 0 as std::max(lane, 0.0f) has it (NaN and -0 kept).
    inline Vec4 atLeastZero(const Vec4 &v)
    {
#if MM_VU_SSE
        return put(_mm_max_ps(_mm_setzero_ps(), get(v)));
#else
        Vec4 r;
        for (int i = 0; i < 4; ++i)
            r[i] = std::max(v[i], 0.0f);
        return r;
#endif
    }

    // Four lanes kept in a register from step to step (a Vec4 goes through memory each time), with the arithmetic of the
    // functions above in the same order.
    struct Lanes
    {
#if MM_VU_SSE
        __m128 v;
#else
        Vec4 v;
#endif
    };
#if MM_VU_SSE
    inline Lanes lanes(const Vec4 &a) { return {get(a)}; }
    inline Lanes lanes(const float (&a)[4]) { return {_mm_loadu_ps(a)}; }
    inline Vec4 whole(Lanes a) { return put(a.v); }
    inline Lanes all(float f) { return {_mm_set1_ps(f)}; }
    template <int lane> inline Lanes spread(Lanes a) { return {_mm_shuffle_ps(a.v, a.v, _MM_SHUFFLE(lane, lane, lane, lane))}; }
    inline Lanes operator+(Lanes a, Lanes b) { return {_mm_add_ps(a.v, b.v)}; }
    inline Lanes operator*(Lanes a, Lanes b) { return {_mm_mul_ps(a.v, b.v)}; }
    inline Lanes fixed12Lanes(const uint32_t *q)
    {
        return {_mm_mul_ps(_mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(q))), _mm_set1_ps(1.0f / 4096.0f))};
    }
    inline Lanes integerLanes(const uint32_t *q) { return {_mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(q)))}; }
    inline Lanes notNegative(Lanes a) { return {_mm_max_ps(_mm_setzero_ps(), a.v)}; }
#else
    inline Lanes lanes(const Vec4 &a) { return {a}; }
    inline Lanes lanes(const float (&a)[4]) { return {{a[0], a[1], a[2], a[3]}}; }
    inline Vec4 whole(Lanes a) { return a.v; }
    inline Lanes all(float f) { return {{f, f, f, f}}; }
    template <int lane> inline Lanes spread(Lanes a) { return all(a.v[lane]); }
    inline Lanes operator+(Lanes a, Lanes b) { return {{a.v.x + b.v.x, a.v.y + b.v.y, a.v.z + b.v.z, a.v.w + b.v.w}}; }
    inline Lanes operator*(Lanes a, Lanes b) { return {{a.v.x * b.v.x, a.v.y * b.v.y, a.v.z * b.v.z, a.v.w * b.v.w}}; }
    inline Lanes fixed12Lanes(const uint32_t *q) { return {fixed12(q)}; }
    inline Lanes integerLanes(const uint32_t *q) { return {integers(q)}; }
    inline Lanes notNegative(Lanes a) { return {atLeastZero(a.v)}; }
#endif
    // CLIPw.xyz: six bits (+x, -x, +y, -y, +z, -z), set when x, y or z lies outside -|w| .. +|w|.
    inline uint32_t clipBits(Lanes a)
    {
#if MM_VU_SSE
        const __m128 sign = _mm_set1_ps(-0.0f), w = _mm_andnot_ps(sign, _mm_shuffle_ps(a.v, a.v, _MM_SHUFFLE(3, 3, 3, 3)));
        const int over = _mm_movemask_ps(_mm_cmpgt_ps(a.v, w)) & 7, under = _mm_movemask_ps(_mm_cmplt_ps(a.v, _mm_or_ps(w, sign))) & 7;
        constexpr uint8_t kEveryOther[8] = {0, 1, 4, 5, 16, 17, 20, 21}; // bits 0, 1, 2 to bits 0, 2, 4
        return kEveryOther[over] | static_cast<uint32_t>(kEveryOther[under]) << 1;
#else
        const float w = std::fabs(a.v.w);
        uint32_t bits = 0;
        for (int i = 0; i < 3; ++i)
            bits |= (a.v[i] > w ? 1u : 0u) << (2 * i) | (a.v[i] < -w ? 2u : 0u) << (2 * i);
        return bits;
#endif
    }

    // Each lane, at most 255, truncated to an integer (the VU's FTOI0) and its low byte kept: a vertex's colour.
    inline void colourBytes(Lanes a, uint8_t out[4])
    {
#if MM_VU_SSE
        const __m128i whole = _mm_cvttps_epi32(_mm_min_ps(_mm_set1_ps(255.0f), a.v)); // a lane below the range or NaN: 0x80000000
        const __m128i low = _mm_and_si128(whole, _mm_set1_epi32(0xFF));
        const int bytes = _mm_cvtsi128_si32(_mm_packus_epi16(_mm_packs_epi32(low, low), low));
        std::memcpy(out, &bytes, 4);
#else
        for (int i = 0; i < 4; ++i)
            out[i] = static_cast<uint8_t>(vuFtoi0(std::min(a.v[i], 255.0f)));
#endif
    }

    inline Lanes transform(Lanes p, const Lanes m[4])
    {
        return ((m[0] * spread<0>(p) + m[1] * spread<1>(p)) + m[2] * spread<2>(p)) + m[3] * spread<3>(p);
    }
    inline Lanes transform3(Lanes p, const Lanes m[3]) { return (m[0] * spread<0>(p) + m[1] * spread<1>(p)) + m[2] * spread<2>(p); }
    inline Lanes lightSum(Lanes t, const Lanes c[4])
    {
        return ((c[0] * spread<0>(t) + c[1] * spread<1>(t)) + c[2] * spread<2>(t)) + c[3];
    }

    // ((c[0] * t.x + c[1] * t.y) + c[2] * t.z) + c[3]: three light colours by their terms, plus the ambient.
    inline Vec4 lightSum(const Vec4 &t, const Vec4 c[4])
    {
#if MM_VU_SSE
        __m128 r = _mm_add_ps(_mm_mul_ps(get(c[0]), _mm_set1_ps(t.x)), _mm_mul_ps(get(c[1]), _mm_set1_ps(t.y)));
        r = _mm_add_ps(r, _mm_mul_ps(get(c[2]), _mm_set1_ps(t.z)));
        return put(_mm_add_ps(r, get(c[3])));
#else
        Vec4 r;
        for (int i = 0; i < 4; ++i)
            r[i] = ((c[0][i] * t.x + c[1][i] * t.y) + c[2][i] * t.z) + c[3][i];
        return r;
#endif
    }
}

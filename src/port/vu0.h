// VU0 macro mode for ported code: the registers of the running guest context and the runtime's own vector
// operations, so ported VU0 code computes exactly what the recompiled code computes and leaves the registers
// the same way. That matters: some game code reads lanes it never wrote (see README.md, "VU0 registers").
//
// Each helper mirrors one instruction form: the operation runs on all four lanes, then only the destination
// lanes are written, as in the generated code. The MAC and status flags are not kept (nothing reads them
// across functions).

#pragma once

#include "abi.h"

#include <algorithm>
#include <cmath>
#include <immintrin.h>

namespace mm::vu0
{
    // Destination lanes, as in an instruction's .xyzw field.
    enum Lanes : uint32_t
    {
        X = 1,
        Y = 2,
        Z = 4,
        W = 8,
        XYZ = X | Y | Z,
        XYZW = X | Y | Z | W,
    };

    inline R5900Context &context() { return *port::g_call.ctx; }
    inline __m128 &vf(int index) { return context().vu0_vf[index]; }
    inline __m128 &acc() { return context().vu0_acc; }
    inline float &q() { return context().vu0_q; }

    // dest.lanes = value.lanes; the other lanes keep their value.
    inline void set(__m128 &dest, __m128 value, uint32_t lanes)
    {
        const __m128 mask = _mm_castsi128_ps(_mm_set_epi32((lanes & W) ? -1 : 0, (lanes & Z) ? -1 : 0, (lanes & Y) ? -1 : 0,
                                                           (lanes & X) ? -1 : 0));
        dest = _mm_blendv_ps(dest, value, mask);
    }

    // One lane in all four (the bc field of vaddx, vmulay ...): 0 = x, 1 = y, 2 = z, 3 = w.
    inline __m128 lane(__m128 v, int index)
    {
        switch (index)
        {
        case 0: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 0, 0, 0));
        case 1: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 1, 1, 1));
        case 2: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 2, 2, 2));
        default: return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 3, 3, 3));
        }
    }

    inline __m128 add(__m128 a, __m128 b) { return ps2_vadd(a, b); }
    inline __m128 sub(__m128 a, __m128 b) { return ps2_vsub(a, b); }
    inline __m128 mul(__m128 a, __m128 b) { return ps2_vmul(a, b); }

    // vopmula / vopmsub operand orders (the cross product): (y, z, x) and (z, x, y).
    inline __m128 yzx(__m128 v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1)); }
    inline __m128 zxy(__m128 v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 1, 0, 2)); }

    // Q results as the runtime evaluates them: vsqrt, vrsqrt (fs = vf0w = 1), vdiv.
    inline float sqrtQ(float ft) { return sqrtf(std::max(0.0f, ft)); }
    inline float rsqrt(float ft) { return ft > 0.0f ? 1.0f / sqrtf(ft) : 0.0f; }
    inline float divQ(float fs, float ft) { return ft != 0.0f ? fs / ft : 0.0f; }

    // vitof0 and vftoi4 (4 fraction bits), lane by lane.
    inline __m128 itof0(__m128 v) { return _mm_mul_ps(_mm_cvtepi32_ps(_mm_castps_si128(v)), _mm_set1_ps(1.0f)); }
    inline __m128 ftoi4(__m128 v) { return _mm_castsi128_ps(_mm_cvttps_epi32(_mm_mul_ps(v, _mm_set1_ps(16.0f)))); }

    inline float x(__m128 v) { return _mm_cvtss_f32(v); }

    // vclipw.xyz vf<reg>, vf<reg>w: whether x, y and z lie outside plus or minus the register's own w, as six bits
    // pushed into the clipping flag (which holds the last four results of six bits each).
    inline void clipw(int reg)
    {
        const __m128 fs = vf(reg);
        const __m128 ft = _mm_and_ps(lane(fs, 3), _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)));
        const __m128 negFt = _mm_xor_ps(ft, _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u))));
        const uint32_t gt = static_cast<uint32_t>(_mm_movemask_ps(_mm_cmpgt_ps(fs, ft)));
        const uint32_t lt = static_cast<uint32_t>(_mm_movemask_ps(_mm_cmplt_ps(fs, negFt)));
        const uint32_t flags = ((gt & 0x1u) << 0) | ((lt & 0x1u) << 1) | ((gt & 0x2u) << 1) | ((lt & 0x2u) << 2) | ((gt & 0x4u) << 2) |
                               ((lt & 0x4u) << 3);
        context().vu0_clip_flags = ((context().vu0_clip_flags << 6) | (flags & 0x3Fu)) & 0xFFFFFFu;
    }
    // cfc2 vi18: the clipping flag.
    inline uint32_t clipFlags() { return context().vu0_clip_flags & 0xFFFFFFu; }

    // A point against two views, the view itself and then one 200 pixels wider (the clipping flags, six bits a test): what must be 0 for
    // the point to lie in the view, and in the wider one, whose +y side does not count.
    namespace clip_test
    {
        inline constexpr uint32_t kView = 0xFC0, kWiderView = 0x3B;
    }

    // lqc2 / sqc2.
    inline __m128 load(GuestPtr<Vec4> p)
    {
        __m128 v;
        std::memcpy(&v, p.get(), sizeof(v));
        return v;
    }
    inline void store(GuestPtr<Vec4> p, __m128 v) { std::memcpy(p.get(), &v, sizeof(v)); }

    // What the compiler wrote out in line for the game's vector functions. Each leaves the registers it used as they were left there.
    // out = a + b, out = a - b (in vf4).
    inline void addVectors(GuestPtr<Vec4> out, GuestPtr<Vec4> a, GuestPtr<Vec4> b)
    {
        vf(4) = load(a);
        vf(5) = load(b);
        set(vf(4), add(vf(4), vf(5)), XYZW);
        store(out, vf(4));
    }
    inline void subtractVectors(GuestPtr<Vec4> out, GuestPtr<Vec4> a, GuestPtr<Vec4> b)
    {
        vf(4) = load(a);
        vf(5) = load(b);
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(out, vf(4));
    }

    // a . b (in vf4's x; its other lanes keep the products, w what vf4 held).
    inline ps2f dotProduct(__m128 a, __m128 b)
    {
        vf(4) = a;
        vf(5) = b;
        set(vf(4), mul(vf(4), vf(5)), XYZ);
        set(vf(4), add(vf(4), lane(vf(4), 1)), X);
        set(vf(4), add(vf(4), lane(vf(4), 2)), X);
        return x(vf(4));
    }

    // out = v with length 1 (in vf2); its w is what vf2 held.
    inline void unitVector(GuestPtr<Vec4> out, __m128 v)
    {
        vf(1) = v;
        set(vf(2), mul(vf(1), vf(1)), XYZW);
        set(vf(2), add(vf(2), lane(vf(2), 1)), X);
        set(vf(2), add(vf(2), lane(vf(2), 2)), X);
        q() = rsqrt(x(vf(2)));
        set(vf(2), mul(vf(1), _mm_set1_ps(q())), XYZ);
        store(out, vf(2));
    }

    // The distance between two points, and the one in the ground plane (x and z); it ends up in every lane of vf9, and of `out`.
    inline ps2f distanceFromSquares()
    {
        q() = sqrtQ(x(vf(8)));
        set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
        return x(vf(9));
    }
    inline ps2f distanceBetween(GuestPtr<Vec4> a, GuestPtr<Vec4> b)
    {
        vf(4) = load(a);
        vf(5) = load(b);
        set(vf(6), sub(vf(5), vf(4)), XYZW);
        set(vf(7), mul(vf(6), vf(6)), XYZ);
        set(vf(8), add(vf(7), lane(vf(7), 1)), X);
        set(vf(8), add(vf(8), lane(vf(7), 2)), X);
        return distanceFromSquares();
    }
    inline ps2f groundDistance(GuestPtr<Vec4> a, GuestPtr<Vec4> b)
    {
        vf(4) = load(a);
        vf(5) = load(b);
        set(vf(6), sub(vf(5), vf(4)), XYZW);
        set(vf(7), mul(vf(6), vf(6)), XYZ);
        set(vf(8), add(vf(7), lane(vf(7), 2)), X);
        return distanceFromSquares();
    }
    inline void distanceBetween(GuestPtr<Vec4> out, GuestPtr<Vec4> a, GuestPtr<Vec4> b)
    {
        distanceBetween(a, b);
        store(out, vf(9));
    }
    inline void groundDistance(GuestPtr<Vec4> out, GuestPtr<Vec4> a, GuestPtr<Vec4> b)
    {
        groundDistance(a, b);
        store(out, vf(9));
    }

    // A point through a matrix as the game does it in macro mode: the four rows in vf1 to vf4, the point in vf5,
    // the sum of the first three products in the accumulator and the result (plus row 4 times w) in vf9.
    inline void applyMatrix(GuestPtr<Vec4> matrix, GuestPtr<Vec4> point, GuestPtr<Vec4> out)
    {
        vf(1) = load(matrix);
        vf(2) = load(GuestPtr<Vec4>{matrix.address + 0x10u});
        vf(3) = load(GuestPtr<Vec4>{matrix.address + 0x20u});
        vf(4) = load(GuestPtr<Vec4>{matrix.address + 0x30u});
        vf(5) = load(point);
        set(acc(), mul(vf(1), lane(vf(5), 0)), XYZW);
        set(acc(), add(acc(), mul(vf(2), lane(vf(5), 1))), XYZW);
        set(acc(), add(acc(), mul(vf(3), lane(vf(5), 2))), XYZW);
        set(vf(9), add(acc(), mul(vf(4), lane(vf(5), 3))), XYZW);
        store(out, vf(9));
    }
}

/* local: the particle loop of jobmod_d46637430ef9 (w0), written by hand. native.h hooks it at 0x69F0.
 *
 * One call handles one emitter: `count` 32-byte particles at `pool` (big-endian, in the job's local store) are aged,
 * moved and compacted in place; the visible ones become 32-byte vertices at `verts`, and the box around them is kept.
 *
 *   particle: 0 pos xyz (f32)  12 birth tick (i32)  16 life  18 velocity xyz  24 size  26 angle / direction bytes (f16)
 *             28 spin random   29 phase random      30 colour track   (u8)
 *   vertex:   0 pos xyz  12 phase (f32)  16 orientation xyz  22 size (f16)  24 rgba (u8)  28 scale  30 blend (f16)
 *
 * The results are bit-identical to the lifted loop, so the arithmetic keeps its order: every mul / add / fused op
 * below is one SPU float op. The SPU has no Inf or NaN; the lift clamps each operand, here only values that can
 * carry such a pattern are clamped (raw floats from memory or registers, and the 1/x and 1/sqrt estimates): under
 * the SPU float mode (round toward zero, FTZ, DAZ) an op on finite operands never overflows to Inf.
 * Not handled (returns 0, nothing changed, the lifted loop runs): emitters with force fields (+0x322) or the fade
 * texture (+0x7C), and unaligned or overlapping buffers.
 */
#pragma once
#include <immintrin.h>
#include <string.h>

#define D4_INL static inline __attribute__((always_inline))

/* ---- bits and memory ---- */
D4_INL float    d4_f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
D4_INL uint32_t d4_u(float f)    { uint32_t u; memcpy(&u, &f, 4); return u; }
D4_INL uint32_t d4_r32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
D4_INL uint32_t d4_r16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
D4_INL void     d4_w16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
#define D4_BSWAP _mm_setr_epi8(3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12)
D4_INL __m128i d4_rq(const uint8_t* p) { return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)p), D4_BSWAP); }
D4_INL void    d4_wq(uint8_t* p, __m128i v) { _mm_storeu_si128((__m128i*)p, _mm_shuffle_epi8(v, D4_BSWAP)); }

/* ---- float ops: one SPU op each (separate functions, so the compiler never fuses a mul with an add) ---- */
/* a constant the compiler must not see: it would fold ops on it rounding to nearest, the SPU rounds toward zero */
D4_INL float d4_opaque(float a) { __m128 v = _mm_set_ss(a); __asm__("" : "+x"(v)); return _mm_cvtss_f32(v); }
D4_INL float d4_mul(float a, float b) { return a * b; }
D4_INL float d4_add(float a, float b) { return a + b; }
D4_INL float d4_sub(float a, float b) { return a - b; }
D4_INL float d4_fma(float a, float b, float c)  { return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c))); }    /* a*b + c */
D4_INL float d4_fnms(float a, float b, float c) { return _mm_cvtss_f32(_mm_fnmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c))); }  /* c - a*b */
D4_INL int32_t d4_int(float a) { return _mm_cvttss_si32(_mm_set_ss(a)); }       /* |a| < 2^31 */
D4_INL float d4_flt(int32_t i) { return _mm_cvtss_f32(_mm_cvtsi32_ss(_mm_setzero_ps(), i)); }
D4_INL float d4_abs(float a)   { return d4_f(d4_u(a) & 0x7FFFFFFFu); }
D4_INL float d4_neg(float a)   { return d4_f(d4_u(a) ^ 0x80000000u); }
D4_INL float d4_clamp01(float x) { x = x > 1.0f ? 1.0f : x; return x > 0.0f ? x : 0.0f; }
D4_INL __m128 d4_sp(float a)   { return _mm_set1_ps(a); }
D4_INL float d4_l0(__m128 v)   { return _mm_cvtss_f32(v); }
D4_INL float d4_lane(__m128 v, const int i) { return i == 0 ? _mm_cvtss_f32(v) : i == 1 ? _mm_cvtss_f32(_mm_movehdup_ps(v)) : _mm_cvtss_f32(_mm_shuffle_ps(v, v, 0xAA)); }

/* Inf / NaN patterns -> the largest finite value of that sign, what the lift does to every operand */
D4_INL __m128 d4_finq(__m128i x)
{
    return _mm_castsi128_ps(_mm_min_epi32(_mm_min_epu32(x, _mm_set1_epi32((int)0xFF7FFFFFu)), _mm_set1_epi32(0x7F7FFFFF)));
}
D4_INL float d4_fin(uint32_t u) { u = u < 0xFF7FFFFFu ? u : 0xFF7FFFFFu; return d4_f((int32_t)u < 0x7F7FFFFF ? u : 0x7F7FFFFFu); }
D4_INL float d4_rf(const uint8_t* p) { return d4_fin(d4_r32(p)); }

D4_INL float d4_dot3(__m128 p)   /* (x + y) + z of a lane-wise product */
{
    return d4_add(d4_add(d4_lane(p, 0), d4_lane(p, 1)), d4_lane(p, 2));
}

/* ---- half floats: SPU style (no Inf; a zero exponent keeps its mantissa, which the float ops read as 0) ---- */
D4_INL float d4_h2f(uint32_t h)
{
    uint32_t em = (h & 0x7FFFu) << 13;
    if (em & 0x0F800000u) em += 0x38000000u;
    return d4_f(em | (h & 0x8000u) << 16);
}
D4_INL uint32_t d4_f2h(float f)
{
    const uint32_t b = d4_u(f); int32_t e = (int32_t)(b >> 23 & 0xFFu);
    if (e) { e -= 112; e = e < 1 ? 1 : e > 31 ? 31 : e; }
    return (b >> 16 & 0x8000u) | (uint32_t)e << 10 | (b >> 13 & 0x3FFu);
}
D4_INL __m128 d4_h2f3(const uint8_t* p)   /* three halves at p -> lanes 0..2, lane 3 = 0 */
{
    const __m128i h = _mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)p), _mm_setr_epi8(1,0,-1,-1, 3,2,-1,-1, 5,4,-1,-1, -1,-1,-1,-1));
    const __m128i em = _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x7FFF)), 13);
    const __m128i nz = _mm_cmpgt_epi32(_mm_and_si128(em, _mm_set1_epi32(0x0F800000)), _mm_setzero_si128());
    const __m128i sg = _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x8000)), 16);
    return _mm_castsi128_ps(_mm_or_si128(_mm_add_epi32(em, _mm_and_si128(nz, _mm_set1_epi32(0x38000000))), sg));
}
D4_INL uint64_t d4_f2h3(__m128 f)   /* lanes 0..2 -> three big-endian halves in the low 6 bytes */
{
    const __m128i b = _mm_castps_si128(f);
    const __m128i ex = _mm_and_si128(_mm_srli_epi32(b, 13), _mm_set1_epi32(0xFF << 10));
    __m128i e = _mm_sub_epi32(ex, _mm_set1_epi32(112 << 10));
    e = _mm_min_epi32(_mm_max_epi32(e, _mm_set1_epi32(0x400)), _mm_set1_epi32(0x7C00));
    e = _mm_andnot_si128(_mm_cmpeq_epi32(ex, _mm_setzero_si128()), e);
    const __m128i h = _mm_or_si128(_mm_or_si128(e, _mm_and_si128(_mm_srli_epi32(b, 16), _mm_set1_epi32(0x8000))),
                                   _mm_and_si128(_mm_srli_epi32(b, 13), _mm_set1_epi32(0x3FF)));
    return (uint64_t)_mm_cvtsi128_si64(_mm_shuffle_epi8(h, _mm_setr_epi8(1,0, 5,4, 9,8, -1,-1, -1,-1,-1,-1,-1,-1,-1,-1)));
}

/* ---- 1/x and 1/sqrt(x): the SPU's table estimate, its interpolation step (fi), then one Newton step ---- */
static __attribute__((noinline, cold)) float d4_fi_small(uint32_t x, uint32_t est)
{
    u128 a, b; for (int i = 0; i < 4; i++) { a._u32[i] = x; b._u32[i] = est; }
    return d4_fin((spu_fi)(a, b)._u32[0]);
}
D4_INL float d4_fi(uint32_t x, uint32_t est)
{
    const uint32_t e = est >> 23 & 0xFFu;
    if (__builtin_expect(e < 14, 0)) return d4_fi_small(x, est);
    const uint32_t base = est & 0xFFFFFC00u;
    float step = d4_mul(d4_flt((int32_t)(est & 0x3FFu)), d4_f((e - 13) << 23));
    step = d4_f(d4_u(step) ^ (e == 255 ? 0 : est & 0x80000000u));
    const float y = d4_mul(d4_flt((int32_t)(x & 0x7FFFFu)), 1.0f / 524288.0f);
    return d4_fin(d4_u(d4_fnms(step, y, d4_f(base))));
}
D4_INL float d4_rcp_est(float x)
{
    const uint32_t b = d4_u(x), s = b & 0x80000000u, e = b >> 23 & 0xFFu;
    return d4_fi(b, e == 0 ? s | 0x7FFFFFFFu : s | (e >= 253 ? 0u : 253u - e) << 23 | (spu_frest_fraction_lut[b >> 18 & 0x1F] & 0x7FFFFFu));
}
D4_INL float d4_rcp(float x)
{
    const float e = d4_rcp_est(x);
    return d4_fma(d4_fnms(e, x, 1.0f), e, e);
}
D4_INL float d4_rsqrt(float x)
{
    const uint32_t b = d4_u(x), ex = b >> 23 & 0xFFu;
    const float e = d4_fi(b, (ex == 0 ? 0xFFu : 190u - (ex + 1) / 2) << 23 | (spu_frsqest_fraction_lut[b >> 18 & 0x3F] & 0x7FFFFFu));
    return d4_fma(d4_fnms(x, d4_mul(e, e), 1.0f), d4_mul(e, 0.5f), e);
}
D4_INL float d4_length(__m128 v)   /* 0 when the square is denormal or 0 */
{
    const float q = d4_dot3(_mm_mul_ps(v, v));
    return q > d4_f(0x00800000u) ? d4_mul(d4_rsqrt(q), q) : 0.0f;
}

/* c0 + c1 t + c2 t^2 */
typedef struct { float c0, c1, c2; } d4_poly;
D4_INL float d4_eval(d4_poly c, float t, float t2) { return d4_add(d4_add(c.c0, d4_mul(t, c.c1)), d4_mul(t2, c.c2)); }
D4_INL d4_poly d4_rpoly(const uint8_t* a, const uint8_t* b, const uint8_t* c) { d4_poly p = { d4_rf(a), d4_rf(b), d4_rf(c) }; return p; }

/* x modulo m, result in [0, m); est = the estimate of 1/m. 0 for |x| that is too large (quotient >= 2^20) */
D4_INL float d4_mod(float x, float m, float est)
{
    const float ax = d4_abs(x), am = d4_abs(m), ax2 = d4_add(ax, ax);
    const float xe = d4_mul(x, est);
    const float q = d4_fma(d4_fnms(m, est, d4_f(0x3F800001u)), xe, xe), aq = d4_abs(q);
    if (!(d4_f(0x49800000u) > aq) || !(d4_f(0x7F7FFFFFu) > ax)) return 0.0f;
    const int32_t k = d4_int(aq);
    const float k0 = d4_flt(k), k1 = d4_flt(k + 1);
    float n = k1;                                              /* the largest k with k * m <= |x| */
    if (ax > d4_fnms(k1, am, ax2)) n = ax > d4_fnms(k0, am, ax2) ? d4_flt(k - 1) : k0;
    n = d4_f(d4_u(n) | (d4_u(q) & 0x80000000u));
    const float r = d4_fnms(n, m, x);
    return 0.0f > r ? d4_add(r, m) : r;
}

/* rotate v about the axis (lanes 0..2) by the angle: rows of the rotation matrix, then row0*x + row1*y + row2*z */
D4_INL __m128 d4_rotate(__m128 axis, float ang, __m128 v)
{
    const float s0 = d4_mul(ang, d4_f(0x3F22F983u));   /* 2/pi */
    const int32_t k = d4_int(d4_add(s0, d4_f(0x3F000000u | (d4_u(s0) & 0x80000000u))));
    const float fk = d4_flt(k);
    const float z = d4_fnms(fk, d4_f(0x33A22168u), d4_fnms(fk, d4_f(0x3FC90FD9u), ang)), z2 = d4_mul(z, z);
    const float c = d4_fma(d4_fma(d4_fma(z2, d4_f(0xBAB24992u), d4_f(0x3D2AA035u)), z2, d4_f(0xBEFFFFDFu)), z2, 1.0f);
    const float s = d4_fma(d4_fma(d4_fma(z2, d4_f(0xB94C8C6Du), d4_f(0x3C088342u)), z2, d4_f(0xBE2AAAA1u)), d4_mul(z2, z), z);
    const uint32_t odd = (uint32_t)k & 1u;
    const float sn = d4_f(d4_u(odd ? c : s) ^ ((uint32_t)k & 2u) << 30);
    const float cs = d4_f(d4_u(odd ? s : c) ^ ((uint32_t)(k + 1) & 2u) << 30);
    const __m128 omc = d4_sp(d4_sub(1.0f, cs));
    const __m128 as = _mm_mul_ps(axis, d4_sp(sn)), an = _mm_xor_ps(as, _mm_set1_ps(-0.0f));
    /* the skew part with cos on the diagonal */
    const __m128 ac = _mm_blend_ps(as, d4_sp(cs), 8), nc = _mm_blend_ps(an, d4_sp(cs), 8);   /* lane 3 = cos */
    const __m128 k0 = _mm_shuffle_ps(ac, nc, _MM_SHUFFLE(3, 1, 2, 3));                        /* c  sz -sy */
    const __m128 k1 = _mm_shuffle_ps(_mm_shuffle_ps(nc, nc, _MM_SHUFFLE(3, 3, 3, 2)), ac, _MM_SHUFFLE(3, 0, 1, 0));   /* -sz c  sx */
    const __m128 k2 = _mm_shuffle_ps(_mm_shuffle_ps(ac, nc, _MM_SHUFFLE(3, 0, 1, 1)), nc, _MM_SHUFFLE(3, 3, 2, 0));   /* sy -sx  c */
    const __m128 ax = _mm_shuffle_ps(axis, axis, 0x00), ay = _mm_shuffle_ps(axis, axis, 0x55), az = _mm_shuffle_ps(axis, axis, 0xAA);
    const __m128 r0 = _mm_fmadd_ps(_mm_mul_ps(axis, ax), omc, k0);
    const __m128 r1 = _mm_fmadd_ps(_mm_mul_ps(axis, ay), omc, k1);
    const __m128 r2 = _mm_fmadd_ps(_mm_mul_ps(axis, az), omc, k2);
    return _mm_fmadd_ps(r2, _mm_shuffle_ps(v, v, 0xAA), _mm_fmadd_ps(r1, _mm_shuffle_ps(v, v, 0x55), _mm_mul_ps(r0, _mm_shuffle_ps(v, v, 0x00))));
}

/* colour track: 4 keys of { f32 time, rgba } ; holds the first / last key outside, blends bytes between */
D4_INL uint32_t d4_colour(const uint8_t* key, float t)
{
    if (d4_rf(key) > t) return d4_r32(key + 4);
    if (!(d4_rf(key + 24) > t)) return d4_r32(key + 28);
    const uint8_t* k = key + 8;
    while (!(d4_rf(k) > t)) k += 8;
    const float t0 = d4_rf(k - 8), f = d4_mul(d4_rcp(d4_sub(d4_rf(k), t0)), d4_sub(t, t0));
    uint32_t wa, wb; memcpy(&wa, k - 4, 4); memcpy(&wb, k + 4, 4);
    if (wa == wb) return __builtin_bswap32(wa);
    const __m128i ia = _mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)wa)), ib = _mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)wb));
    const __m128 a = _mm_cvtepi32_ps(ia), b = _mm_cvtepi32_ps(ib), e = _mm_set1_ps(d4_f(0x3F7FBE76u));
    /* always up from the smaller byte: rising a + f*(b+e-a), falling b + (1-f)*(a+e-b) */
    const __m128i up = _mm_add_epi32(ia, _mm_cvttps_epi32(_mm_mul_ps(d4_sp(f), _mm_sub_ps(_mm_add_ps(b, e), a))));
    const __m128i dn = _mm_add_epi32(ib, _mm_cvttps_epi32(_mm_mul_ps(d4_sp(d4_sub(1.0f, f)), _mm_sub_ps(_mm_add_ps(a, e), b))));
    __m128i r = _mm_blendv_epi8(dn, up, _mm_cmpgt_epi32(ib, ia));
    r = _mm_blendv_epi8(r, ia, _mm_cmpeq_epi32(ia, ib));
    return (uint32_t)_mm_cvtsi128_si32(_mm_shuffle_epi8(r, _mm_setr_epi8(12,8,4,0, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1)));
}

/* fade by height along the emitter's axis (0x8700), +0x80..0x94 */
static float d4_height_fade(const uint8_t* E, __m128 d)
{
    const float h = d4_dot3(_mm_mul_ps(d, d4_finq(d4_rq(E))));
    const float u = d4_mul(d4_clamp01(d4_fma(h, d4_rf(E + 0x84), d4_rf(E + 0x80))), d4_rf(E + 0x88));
    return d4_clamp01(d4_eval(d4_rpoly(E + 0x8C, E + 0x90, E + 0x94), u, d4_mul(u, u)));
}

D4_INL int d4_apart(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) { return a + an <= b || b + bn <= a; }

static int d466_particles(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    u128* const g = ctx->gpr;
    const uint32_t sp = g[1]._u32[0], ea = g[85]._u32[0], pool = g[88]._u32[0], verts = d4_r32(ls + ((sp + 0x170) & SPU_LS_MASK));
    const uint32_t count = g[105]._u32[0], nv0 = d4_r32(ls + ((sp + 0x150) & SPU_LS_MASK));
    if (((sp | ea | pool | verts) & 15) || count - 1 >= 4096 || nv0 >= 4096 || g[112]._u32[0] != 0 || g[84]._u32[0] != pool) return 0;
    const uint32_t vat = verts + nv0 * 32, bytes = count * 32;
    if (sp >= SPU_LS_SIZE - 0x480 || sp < 0x800 || ea >= SPU_LS_SIZE - 0x400 || (uint64_t)pool + bytes > SPU_LS_SIZE
        || (uint64_t)vat + bytes > SPU_LS_SIZE) return 0;
    if (!d4_apart(pool, bytes, vat, bytes) || !d4_apart(pool, bytes, ea, 0x330) || !d4_apart(vat, bytes, ea, 0x330)
        || !d4_apart(pool, bytes, sp - 0x800, 0xC80) || !d4_apart(vat, bytes, sp - 0x800, 0xC80)
        || !d4_apart(pool, bytes, 0x4000, 0x6460) || !d4_apart(vat, bytes, 0x4000, 0x6460)) return 0;
    const uint8_t* const E = ls + ea;
    if (E[0x322] || E[0x7C]) return 0;
    /* the 0.7071 (sphere around a quad) the job keeps in a static, set on first use */
    float diag = d4_f(0x3F3504F3u);
    const int diag_set = ls[0xA440] != 0;
    if (diag_set) {
        const __m128i q = d4_rq(ls + 0xA450);
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(q, _mm_shuffle_epi32(q, 0))) != 0xFFFF) return 0;
        diag = d4_fin((uint32_t)_mm_cvtsi128_si32(q));
    }

    const __m128 m0 = d4_finq(spu__vi(g[120])), m1 = d4_finq(spu__vi(g[119])), m2 = d4_finq(spu__vi(g[118])), m3 = d4_finq(spu__vi(g[117]));
    const __m128 dtv = d4_finq(spu__vi(g[111]));
    const int32_t now = (int32_t)d4_r32(E + 0x120);
    const float dt = d4_rf(E + 0x124);
    const uint32_t mode = d4_r32(E + 0x264);
    const __m128 velaxis = d4_finq(spu__vi(g[125])), axis = d4_finq(spu__vi(g[126]));
    const __m128 rotaxis = _mm_and_ps(d4_finq(d4_rq(ls + sp + 0x130)), _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0)));
    const __m128 side = d4_finq(d4_rq(ls + sp + 0x140));
    const float spin0 = d4_rf(E + 0x1D0), spin1 = d4_rf(E + 0x1D4); const int mirror = d4_r32(E + 0x1D8) == 0;
    const d4_poly psize = d4_rpoly(E + 0x164, E + 0x168, E + 0x16C), palpha = d4_rpoly(E + 0x170, E + 0x174, E + 0x178);
    const d4_poly pscale = d4_rpoly(E + 0x270, E + 0x274, E + 0x278), pblend = d4_rpoly(E + 0x27C, E + 0x280, E + 0x284);
    const d4_poly pdir = d4_rpoly(E + 0x1D0, E + 0x1D4, E + 0x1D8);
    const float rate = d4_rf(E + 0x260);
    const float fadeend = d4_fin(g[124]._u32[0]), fadeinv = d4_fin(g[127]._u32[0]);
    const __m128 cam = d4_finq(d4_rq(E + 0x110));
    __m128 px = d4_finq(d4_rq(E + 0xA0)), py = d4_finq(d4_rq(E + 0xB0)), pz = d4_finq(d4_rq(E + 0xC0)), pw = d4_finq(d4_rq(E + 0xD0));
    _MM_TRANSPOSE4_PS(px, py, pz, pw);
    const float one = d4_opaque(1.0f), one_est = d4_rcp_est(one), pi = d4_f(0x40490FDAu), twopi = d4_opaque(d4_f(0x40C90FDAu)), twopi_est = d4_rcp_est(twopi);
    __m128 bmin = _mm_castsi128_ps(spu__vi(g[100])), bmax = _mm_castsi128_ps(spu__vi(g[101]));
    const int hfade = E[0x7D] != 0;

    uint32_t n = 0, nv = nv0; int reached = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* const P = ls + pool + i * 32;
        const int32_t birth = (int32_t)d4_r32(P + 12);
        const int32_t life_ticks = d4_int(d4_fma(d4_h2f(d4_r16(P + 16)), 1440.0f, 0.5f));
        if ((int32_t)((uint32_t)life_ticks + (uint32_t)birth) <= now) continue;

        /* keep it: move, and pack it to the front of the pool */
        uint8_t* const O = ls + pool + n++ * 32;
        const __m128i q0 = _mm_loadu_si128((const __m128i*)P), q1 = _mm_loadu_si128((const __m128i*)(P + 16));
        const __m128 lv = d4_h2f3(P + 18);
        const __m128 v = _mm_add_ps(_mm_fmadd_ps(m2, _mm_shuffle_ps(lv, lv, 0xAA), _mm_fmadd_ps(m1, _mm_shuffle_ps(lv, lv, 0x55),
                                    _mm_mul_ps(m0, _mm_shuffle_ps(lv, lv, 0x00)))), m3);
        const __m128 pos = _mm_fmadd_ps(v, dtv, d4_finq(_mm_shuffle_epi8(q0, D4_BSWAP)));   /* lane 3 unused */
        const __m128i posb = _mm_shuffle_epi8(_mm_castps_si128(pos), D4_BSWAP);
        _mm_storeu_si128((__m128i*)O, _mm_blend_epi16(posb, q0, 0xC0));
        _mm_storeu_si128((__m128i*)(O + 16), q1);
        const uint64_t hv = d4_f2h3(v);
        memcpy(O + 18, &hv, 6);
        if (birth > now) continue;

        const float age = d4_mul(d4_flt((int32_t)((uint32_t)now - (uint32_t)birth)), d4_f(0x3A360B60u));   /* ticks / 1440 */
        const float t = d4_mul(d4_rcp(d4_h2f(d4_r16(O + 16))), age), t2 = d4_mul(t, t);
        const float size = d4_mul(d4_h2f(d4_r16(O + 24)), d4_eval(psize, t, t2));

        float radius = size;
        __m128 orient = _mm_setzero_ps();
        switch (mode) {
        case 0: orient = _mm_mul_ps(d4_sp(size), axis); break;
        case 1: orient = _mm_mul_ps(velaxis, v); radius = d4_length(orient); break;
        case 2: {
            const float ang = d4_h2f(d4_r16(O + 26));
            const int flip = mirror && d4_dot3(_mm_mul_ps(side, v)) > 0.0f;
            orient = d4_rotate(rotaxis, flip ? d4_neg(ang) : ang, _mm_mul_ps(d4_sp(size), axis));
            const float rnd = d4_mul(d4_flt(O[28]), d4_f(0x3B808080u));
            float a = d4_fma(d4_fma(rnd, d4_sub(spin1, spin0), spin0), dt, ang);
            if (d4_neg(pi) > a || a > pi) a = d4_sub(d4_mod(d4_add(a, pi), twopi, twopi_est), pi);
            d4_w16(O + 26, d4_f2h(a));
            break; }
        case 3: {
            const float q = d4_dot3(_mm_mul_ps(v, v));
            const __m128 dir = q > d4_f(0x0DA2425Fu) ? _mm_mul_ps(v, d4_sp(d4_rsqrt(q))) : axis;
            radius = d4_mul(d4_h2f(d4_r16(O + 26)), d4_eval(pdir, t, t2));
            orient = _mm_mul_ps(d4_sp(radius), dir);
            break; }
        case 4: {
            uint32_t w; memcpy(&w, O + 26, 4);
            const __m128 b = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)w)));
            orient = _mm_mul_ps(_mm_fmsub_ps(b, d4_sp(d4_f(0x3C008080u)), d4_sp(1.0f)), d4_sp(d4_neg(size)));
            break; }
        default: radius = 0.0f; break;
        }
        reached = 1;

        /* culled when fully outside any of the 4 planes */
        const float r = d4_mul(radius, diag);
        const __m128 rv = d4_sp(r);
        const __m128 pd = _mm_add_ps(_mm_add_ps(_mm_mul_ps(px, _mm_shuffle_ps(pos, pos, 0x00)), _mm_mul_ps(py, _mm_shuffle_ps(pos, pos, 0x55))),
                                     _mm_mul_ps(pz, _mm_shuffle_ps(pos, pos, 0xAA)));
        if (_mm_movemask_ps(_mm_cmpgt_ps(_mm_setzero_ps(), _mm_add_ps(_mm_sub_ps(pd, pw), rv)))) continue;

        const uint32_t rgba = d4_colour(E + 0x1E0 + O[30] * 32u, t);
        const __m128 tocam = _mm_sub_ps(cam, pos);
        float scale = d4_eval(pscale, t, t2);
        scale = d4_add(0.0f > scale ? 0.0f : scale, 1.0f);
        float alpha = d4_mul(d4_clamp01(d4_eval(palpha, t, t2)), d4_clamp01(d4_mul(d4_sub(fadeend, d4_length(tocam)), fadeinv)));
        if (__builtin_expect(hfade, 0)) {
            const float k = d4_sub(1.0f, d4_height_fade(E, _mm_sub_ps(pos, cam)));
            scale = d4_mul(scale, k); alpha = d4_mul(alpha, k);
        }
        const uint32_t a8 = (uint32_t)d4_int(d4_fma(d4_flt((int32_t)(rgba & 0xFFu)), d4_mul(alpha, d4_f(0x3F7FFFFFu)), 0.5f)) & 0xFFu;
        if (!a8) continue;

        const __m128 p1 = _mm_blend_ps(pos, _mm_set1_ps(1.0f), 8);
        const __m128 hi = _mm_add_ps(p1, rv), lo = _mm_sub_ps(p1, rv);
        bmax = _mm_blendv_ps(hi, bmax, _mm_cmpgt_ps(d4_finq(_mm_castps_si128(bmax)), hi));
        bmin = _mm_blendv_ps(bmin, lo, _mm_cmpgt_ps(d4_finq(_mm_castps_si128(bmin)), lo));

        const float phase = d4_mod(d4_fma(age, rate, d4_mul(d4_flt(O[29]), d4_f(0x3B800000u))), one, one_est);
        uint8_t* const V = ls + verts + nv++ * 32;
        _mm_storeu_si128((__m128i*)V, _mm_blend_epi16(posb, _mm_set1_epi32((int)__builtin_bswap32(d4_u(phase))), 0xC0));
        const uint64_t lo8 = d4_f2h3(orient) | (uint64_t)__builtin_bswap16((uint16_t)d4_f2h(size)) << 48;
        const uint32_t tail = d4_f2h(scale) << 16 | d4_f2h(d4_clamp01(d4_eval(pblend, t, t2)));
        const uint64_t hi8 = (uint64_t)__builtin_bswap32(tail) << 32 | __builtin_bswap32((rgba & 0xFFFFFF00u) | a8);
        memcpy(V + 16, &lo8, 8); memcpy(V + 24, &hi8, 8);
    }

    if (reached && !diag_set) {
        ls[0xA440] = 1;
        for (int i = 0; i < 4; i++) { ls[0xA450 + 4 * i] = 0x3F; ls[0xA451 + 4 * i] = 0x35; ls[0xA452 + 4 * i] = 0x04; ls[0xA453 + 4 * i] = 0xF3; }
    }
    g[100] = spu__fst(bmin); g[101] = spu__fst(bmax);
    g[112] = spu__vo(_mm_cvtsi32_si128((int)n));
    const uint32_t nvb = __builtin_bswap32(nv);
    memcpy(ls + sp + 0x150, &nvb, 4);
    return 1;
}

/* 0 = same: everything the code at 0x72D8 reads, and all local store but the dead part of the stack */
static int d466_diff(const u128* g, const uint8_t* ls, const u128* ng, const uint8_t* nls, int show)
{
    int bad = 0;
    const uint32_t sp = g[1]._u32[0];
#define D4_CMP(r, l) do { if (g[r]._u32[l] != ng[r]._u32[l]) { if (show) fprintf(stderr, "[NATIVE] d466_loop MISMATCH r%d.%d native %08X original %08X\n", r, l, ng[r]._u32[l], g[r]._u32[l]); bad++; } } while (0)
    D4_CMP(1, 0); D4_CMP(85, 0); D4_CMP(112, 0);
    for (int l = 0; l < 3; l++) { D4_CMP(100, l); D4_CMP(101, l); }
#undef D4_CMP
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 4) {
        if (a - (sp - 0x800) < 0x8F0 || a - (sp + 0x154) < 12 || !memcmp(ls + a, nls + a, 4)) continue;
        if (show && bad < 8) fprintf(stderr, "[NATIVE] d466_loop MISMATCH LS 0x%05X native %08X original %08X (pool %05X, emitter %05X)\n", a, d4_r32(nls + a), d4_r32(ls + a), g[88]._u32[0], g[85]._u32[0]);
        bad++;
    }
    return bad;
}

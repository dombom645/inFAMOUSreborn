/* local: the lightning / scan effect of jobmod_153e826b5ad3 (w0), written by hand. native.h hooks it at 0x8438.
 *
 * One call draws one emitter: it spawns the new bolts it was asked for, with their branches, then for every live bolt
 * finds the curve it follows, walks a random path along it and writes that path as 28-byte ribbon vertices.
 *
 *   bolt (112 bytes):  00 start xyz  0C end xyz  18 start tangent  24 end tangent (f32)
 *                      30 wobble rates, 6 x u16 (start, end of: angle, swirl, length)   3C random id
 *                      40 birth tick  44 expiry tick  48 size  4A phase  4C phase rate (f16)
 *                      4E child bolt at each segment (FF = none)  63 segments  64 FF = main bolt, 0 = branch
 *                      65 place in the colour track where a branch starts  66 fixed colour  67 vertices drawn
 *   vertex:            00 pos xyz  0C half width (f32)  10 direction xyz  16 phase (f16)  18 rgba
 *
 * The result is bit-identical to the lifted code, so every mul / add / fused op is one SPU float op, in its order
 * (see d466_loop.h on the float mode and on where values are clamped). What is faster: the points of a bolt go eight
 * at a time, the curve weights are constants, and the random table is refilled in one step instead of 40.
 * Not handled (returns 0, nothing changed, the lifted code runs): emitters with odd buffers.
 */
#pragma once
#include "../jobmod_d46637430ef9_e5BB8/d466_loop.h"

#define LT_SEGS 256
#define LT_BOLT 112u
#define LT_MAXBOLTS 64

D4_INL void     lt_w32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
D4_INL void     lt_wf(uint8_t* p, float f)     { lt_w32(p, d4_u(f)); }
D4_INL __m128   lt_rv(const uint8_t* p)        { return d4_finq(d4_rq(p)); }
D4_INL void     lt_w3(uint8_t* p, __m128 v)    /* xyz, 12 bytes */
{
    const __m128i b = _mm_shuffle_epi8(_mm_castps_si128(v), D4_BSWAP);
    _mm_storel_epi64((__m128i*)p, b); const int z = _mm_extract_epi32(b, 2); memcpy(p + 8, &z, 4);
}
D4_INL __m128   lt_sp(__m128 v, const int i)   { return i == 0 ? _mm_shuffle_ps(v, v, 0x00) : i == 1 ? _mm_shuffle_ps(v, v, 0x55) : _mm_shuffle_ps(v, v, 0xAA); }
D4_INL __m128   lt_yzx(__m128 v)               { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 0, 2, 1)); }
D4_INL float    lt_dot(__m128 a, __m128 b)     { return d4_dot3(_mm_mul_ps(a, b)); }
D4_INL __m128   lt_cross(__m128 a, __m128 b)   { return lt_yzx(_mm_fnmadd_ps(b, lt_yzx(a), _mm_mul_ps(a, lt_yzx(b)))); }   /* a * b.yzx - b * a.yzx, turned */
D4_INL __m128   lt_unit(const int i)           { return _mm_castsi128_ps(_mm_setr_epi32(i == 0 ? 0x3F800000 : 0, i == 1 ? 0x3F800000 : 0, i == 2 ? 0x3F800000 : 0, 0)); }
/* float -> integer like the SPU: saturates */
D4_INL int32_t  lt_int(float f)   { return f >= 2147483648.0f ? 0x7FFFFFFF : d4_int(f); }
D4_INL uint32_t lt_uint(float f)  { return !(f > 0.0f) ? 0u : f >= 4294967296.0f ? 0xFFFFFFFFu : (uint32_t)_mm_cvttss_si64(_mm_set_ss(f)); }
#define LT_EPS  d4_f(0x0DA2425Fu)      /* 1e-30: shorter vectors are not normalised */
#define LT_TINY d4_f(0x00800000u)
#define LT_1E4  d4_f(0x38D1B717u)      /* 0.0001 */
#define LT_U30  d4_f(0x30800000u)      /* 2^-30 */
#define LT_U255 d4_f(0x3B808080u)      /* 1 / 255 */
#define LT_TICK d4_f(0x3A360B60u)      /* 1 / 1440 */
#define LT_MAPH 36.0f                  /* rows of the light picture (lt_lit) */

/* ---- 1/x and 1/sqrt(x). The SPU estimate only depends on the mantissa (and the exponent's parity): tables hold its
 * start and slope for one exponent, the exponent is put back with an integer add. Odd inputs go to d466_loop.h. ---- */
typedef struct {
    SPU_ALIGN16 float rcp0[32], rcp1[32], rsq0[64], rsq1[64];
    float curve[4][40];      /* Hermite weights of start, start tangent, end tangent, end at i / 31, i = 1..31 */
    float frac[LT_SEGS];     /* 1 / i */
} lt_tables;
static lt_tables s_lt; static volatile int s_lt_ready;

D4_INL float lt_rcp(float x)
{
    const uint32_t b = d4_u(x), e = b >> 23 & 0xFFu;
    if (__builtin_expect(e - 1 > 238, 0)) return d4_rcp(x);
    const uint32_t i = b >> 18 & 31;
    const float f = d4_fnms(s_lt.rcp1[i], d4_mul(d4_flt((int32_t)(b & 0x7FFFFu)), 1.0f / 524288.0f), s_lt.rcp0[i]);
    const float r = d4_f((d4_u(f) + ((127u - e) << 23)) | (b & 0x80000000u));
    return d4_fma(d4_fnms(r, x, 1.0f), r, r);
}
D4_INL float lt_rsqrt(float x)
{
    const uint32_t b = d4_u(x), e = b >> 23;
    if (__builtin_expect(e - 1 > 253, 0)) return d4_rsqrt(x);
    const uint32_t i = b >> 18 & 63;
    const float f = d4_fnms(s_lt.rsq1[i], d4_mul(d4_flt((int32_t)(b & 0x7FFFFu)), 1.0f / 524288.0f), s_lt.rsq0[i]);
    const float r = d4_f(d4_u(f) + ((63u - (e + 1) / 2) << 23));
    return d4_fma(d4_fnms(x, d4_mul(r, r), 1.0f), d4_mul(r, 0.5f), r);
}
static __attribute__((noinline, cold)) __m256 lt_each8(__m256 x, float (*fn)(float))
{
    float a[8]; _mm256_storeu_ps(a, x);
    for (int i = 0; i < 8; i++) a[i] = fn(a[i]);
    return _mm256_loadu_ps(a);
}
static float lt_rcp_slow(float x) { return d4_rcp(x); }
static float lt_rsqrt_slow(float x) { return d4_rsqrt(x); }
#define LT_S8(f) _mm256_set1_ps(f)
D4_INL __m256 lt_rcp8(__m256 x)
{
    const __m256i b = _mm256_castps_si256(x), e = _mm256_and_si256(_mm256_srli_epi32(b, 23), _mm256_set1_epi32(255));
    if (__builtin_expect(_mm256_movemask_epi8(_mm256_or_si256(_mm256_cmpgt_epi32(_mm256_set1_epi32(1), e), _mm256_cmpgt_epi32(e, _mm256_set1_epi32(239)))), 0))
        return lt_each8(x, lt_rcp_slow);
    const __m256i i = _mm256_and_si256(_mm256_srli_epi32(b, 18), _mm256_set1_epi32(31));
    const __m256 y = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(b, _mm256_set1_epi32(0x7FFFF))), LT_S8(1.0f / 524288.0f));
    const __m256 f = _mm256_fnmadd_ps(_mm256_i32gather_ps(s_lt.rcp1, i, 4), y, _mm256_i32gather_ps(s_lt.rcp0, i, 4));
    const __m256i rb = _mm256_add_epi32(_mm256_castps_si256(f), _mm256_slli_epi32(_mm256_sub_epi32(_mm256_set1_epi32(127), e), 23));
    const __m256 r = _mm256_castsi256_ps(_mm256_or_si256(rb, _mm256_and_si256(b, _mm256_set1_epi32((int)0x80000000u))));
    return _mm256_fmadd_ps(_mm256_fnmadd_ps(r, x, LT_S8(1.0f)), r, r);
}
D4_INL __m256 lt_rsqrt8(__m256 x)
{
    const __m256i b = _mm256_castps_si256(x), e = _mm256_srli_epi32(b, 23);
    if (__builtin_expect(_mm256_movemask_epi8(_mm256_or_si256(_mm256_cmpgt_epi32(_mm256_set1_epi32(1), e), _mm256_cmpgt_epi32(e, _mm256_set1_epi32(254)))), 0))
        return lt_each8(x, lt_rsqrt_slow);
    const __m256i i = _mm256_and_si256(_mm256_srli_epi32(b, 18), _mm256_set1_epi32(63));
    const __m256 y = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(b, _mm256_set1_epi32(0x7FFFF))), LT_S8(1.0f / 524288.0f));
    const __m256 f = _mm256_fnmadd_ps(_mm256_i32gather_ps(s_lt.rsq1, i, 4), y, _mm256_i32gather_ps(s_lt.rsq0, i, 4));
    const __m256i k = _mm256_srli_epi32(_mm256_add_epi32(e, _mm256_set1_epi32(1)), 1);
    const __m256 r = _mm256_castsi256_ps(_mm256_add_epi32(_mm256_castps_si256(f), _mm256_slli_epi32(_mm256_sub_epi32(_mm256_set1_epi32(63), k), 23)));
    return _mm256_fmadd_ps(_mm256_fnmadd_ps(x, _mm256_mul_ps(r, r), LT_S8(1.0f)), _mm256_mul_ps(r, LT_S8(0.5f)), r);
}

/* Hermite curve at u: weights of (start, start tangent, end tangent, end); the tangent weights of (start tangent, delta, end tangent) */
D4_INL void lt_curve_w(float u, float w[4])
{
    const float v = d4_sub(d4_opaque(1.0f), u), vv = d4_mul(v, v), uv = d4_mul(u, v), uu = d4_mul(u, u);
    const float b0 = d4_mul(v, vv), b1 = d4_mul(v, uv), b2 = d4_mul(v, uu), b3 = d4_mul(u, uu);
    w[0] = d4_fma(b1, 3.0f, b0); w[1] = b1; w[2] = d4_neg(b2); w[3] = d4_fma(b2, 3.0f, b3);
}
static __attribute__((noinline, cold)) void lt_init(void)   /* same values whoever runs it: two threads at once is fine */
{
    for (uint32_t i = 0; i < 32; i++) {
        const uint32_t est = 126u << 23 | (spu_frest_fraction_lut[i] & 0x7FFFFFu);
        s_lt.rcp0[i] = d4_f(est & 0xFFFFFC00u); s_lt.rcp1[i] = d4_mul(d4_flt((int32_t)(est & 0x3FFu)), d4_f((126u - 13) << 23));
    }
    for (uint32_t i = 0; i < 64; i++) {
        const uint32_t est = 127u << 23 | (spu_frsqest_fraction_lut[i] & 0x7FFFFFu);
        s_lt.rsq0[i] = d4_f(est & 0xFFFFFC00u); s_lt.rsq1[i] = d4_mul(d4_flt((int32_t)(est & 0x3FFu)), d4_f((127u - 13) << 23));
    }
    const float h = d4_f(0x3D042108u);   /* 1 / 31 */
    float u = d4_opaque(h);
    for (int i = 1; i < 32; i++) {
        float w[4]; lt_curve_w(u, w);
        for (int k = 0; k < 4; k++) s_lt.curve[k][i] = w[k];
        u = d4_add(u, h);
    }
    for (int i = 1; i < LT_SEGS; i++) s_lt.frac[i] = d4_rcp(d4_flt(i));
    __asm__ __volatile__("" ::: "memory");
    s_lt_ready = 1;
}

/* ---- random numbers: 0xA6C8 / 0xA818. An LCG shuffled through a 32-word table, refilled on the first draw after a
 * seed (8 steps thrown away, 32 kept). The job keeps the state in local store; here it lives in lt_rng and goes back
 * at the end. Only lane 0 of the seed is ever used; the other lanes step along and are written back too. ---- */
static const uint32_t s_lt_a[32] __attribute__((aligned(32))) = {   /* a^k and c(a^k - 1)/(a - 1), k = 9..40 */
    0x823B27ADu,0x0EB4F1C9u,0x74275D35u,0xAF4FD9B1u,0xFA1393FDu,0xF3AA51D9u,0x3A739E05u,0x77520441u,0x27351D4Du,0x03E42AE9u,0x4C7003D5u,
    0xE3040FD1u,0xB0EB139Du,0x90158CF9u,0xAB945EA5u,0x125B8C61u,0x1E0DC6EDu,0x711A8809u,0x996D7E75u,0xC45F09F1u,0xCF52873Du,0x9E082C19u,
    0x966D3345u,0x27B61881u,0xF69BA48Du,0x9B3C8929u,0x65BA4D15u,0xEC394811u,0xDB486EDDu,0xD26EAF39u,0xE6009BE5u,0x258228A1u };
static const uint32_t s_lt_c[32] __attribute__((aligned(32))) = {
    0x81FDBEE7u,0x94F0AF1Au,0xCBF633B1u,0xBCD1195Cu,0x9D23E50Bu,0xE296F6EEu,0x01BA5175u,0x83C6B450u,0xB52DFB6Fu,0x4FC9F202u,0x624F0979u,
    0xA509A484u,0x865CE613u,0x8AAD3456u,0x667ADFBDu,0x3F469DF8u,0x032DC8F7u,0x43F391EAu,0xFBCA9841u,0x9CBB94ACu,0x73FE081Bu,0x22331EBEu,
    0x57D53705u,0x05ABBCA0u,0x5EEF477Fu,0x60792ED2u,0xFDC00009u,0xA01389D4u,0x9C0B6B23u,0x2C1E5626u,0xFA02774Du,0x909CB048u };
typedef struct { uint32_t tab[32] __attribute__((aligned(32))); uint32_t s, last, slot, steps, seed[4]; int full; } lt_rng;

D4_INL void lt_seed(lt_rng* R, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { R->seed[0] = a; R->seed[1] = b; R->seed[2] = c; R->seed[3] = d; R->steps = 0; R->full = 0; }
D4_INL void lt_fill(lt_rng* R)
{
    const __m256i s = _mm256_set1_epi32((int)R->seed[0]);
    for (int k = 0; k < 32; k += 8)
        _mm256_store_si256((__m256i*)(R->tab + k), _mm256_add_epi32(_mm256_mullo_epi32(s, _mm256_load_si256((const __m256i*)(s_lt_a + k))), _mm256_load_si256((const __m256i*)(s_lt_c + k))));
    R->s = R->last = R->seed[0] * s_lt_a[31] + s_lt_c[31];
    R->steps = 40; R->full = 1;
}
D4_INL int32_t lt_rand(lt_rng* R)
{
    if (__builtin_expect(!R->full, 0)) lt_fill(R);
    const uint32_t j = R->last & 31, q = R->tab[j];
    R->tab[j] = R->s = R->s * 1664525u + 1013904223u;
    R->last = q; R->slot = j; R->steps++;
    return (int32_t)(q & 0x3FFFFFFFu);
}
D4_INL float lt_rand01(lt_rng* R) { return d4_mul(d4_flt(lt_rand(R)), LT_U30); }
D4_INL float lt_between(lt_rng* R, float lo, float hi) { return d4_fma(d4_sub(hi, lo), lt_rand01(R), lo); }
static void lt_rng_store(const lt_rng* R, uint8_t* ls)
{
    uint32_t a = 1, c = 0, pa = 1664525u, pc = 1013904223u;   /* `steps` steps at once */
    for (uint32_t k = R->steps; k; k >>= 1) { if (k & 1) { c = c * pa + pc; a *= pa; } pc = pc * pa + pc; pa *= pa; }
    for (int i = 0; i < 4; i++) { lt_w32(ls + 0xAA60 + 4 * i, R->seed[i] * a + c); lt_w32(ls + 0xB2E0 + 4 * i, R->full ? 0x01000000u : 0u); }
    for (uint32_t i = 0; i < 4; i++) {   /* the last draw: the table's quad from that slot on, as it was */
        const uint32_t k = (R->slot & ~3u) + ((i + R->slot) & 3);
        lt_w32(ls + 0xB2F0 + 4 * i, k == R->slot ? R->last : R->tab[k]);
    }
    for (int i = 0; i < 32; i += 4) d4_wq(ls + 0xB300 + 4 * i, _mm_load_si128((const __m128i*)(R->tab + i)));
}

/* ---- small geometry ---- */
D4_INL void lt_sincos4(__m128 a, __m128* sn, __m128* cs)
{
    const __m128 sign = _mm_set1_ps(-0.0f);
    const __m128 s0 = _mm_mul_ps(a, d4_sp(d4_f(0x3F22F983u)));   /* 2/pi */
    const __m128i k = _mm_cvttps_epi32(_mm_add_ps(s0, _mm_or_ps(_mm_and_ps(s0, sign), d4_sp(0.5f))));
    const __m128 fk = _mm_cvtepi32_ps(k);
    const __m128 z = _mm_fnmadd_ps(fk, d4_sp(d4_f(0x33A22168u)), _mm_fnmadd_ps(fk, d4_sp(d4_f(0x3FC90FD9u)), a)), z2 = _mm_mul_ps(z, z);
    const __m128 c = _mm_fmadd_ps(_mm_fmadd_ps(_mm_fmadd_ps(z2, d4_sp(d4_f(0xBAB24992u)), d4_sp(d4_f(0x3D2AA035u))), z2, d4_sp(d4_f(0xBEFFFFDFu))), z2, d4_sp(1.0f));
    const __m128 s = _mm_fmadd_ps(_mm_fmadd_ps(_mm_fmadd_ps(z2, d4_sp(d4_f(0xB94C8C6Du)), d4_sp(d4_f(0x3C088342u))), z2, d4_sp(d4_f(0xBE2AAAA1u))), _mm_mul_ps(z2, z), z);
    const __m128 odd = _mm_castsi128_ps(_mm_slli_epi32(k, 31));   /* sign bit = k odd */
    const __m128i k1 = _mm_add_epi32(k, _mm_set1_epi32(1));
    *sn = _mm_xor_ps(_mm_blendv_ps(s, c, odd), _mm_and_ps(_mm_castsi128_ps(_mm_slli_epi32(k, 30)), sign));
    *cs = _mm_xor_ps(_mm_blendv_ps(c, s, odd), _mm_and_ps(_mm_castsi128_ps(_mm_slli_epi32(k1, 30)), sign));
}
/* v turned about the axis (xyz used), as d4_rotate */
D4_INL __m128 lt_turn(__m128 axis, float sn, float cs, __m128 v)
{
    const __m128 omc = d4_sp(d4_sub(1.0f, cs));
    axis = _mm_blend_ps(axis, _mm_setzero_ps(), 8);
    const __m128 as = _mm_mul_ps(axis, d4_sp(sn)), an = _mm_xor_ps(as, _mm_set1_ps(-0.0f));
    const __m128 ac = _mm_blend_ps(as, d4_sp(cs), 8), nc = _mm_blend_ps(an, d4_sp(cs), 8);
    const __m128 k0 = _mm_shuffle_ps(ac, nc, _MM_SHUFFLE(3, 1, 2, 3));
    const __m128 k1 = _mm_shuffle_ps(_mm_shuffle_ps(nc, nc, _MM_SHUFFLE(3, 3, 3, 2)), ac, _MM_SHUFFLE(3, 0, 1, 0));
    const __m128 k2 = _mm_shuffle_ps(_mm_shuffle_ps(ac, nc, _MM_SHUFFLE(3, 0, 1, 1)), nc, _MM_SHUFFLE(3, 3, 2, 0));
    const __m128 r0 = _mm_fmadd_ps(_mm_mul_ps(axis, lt_sp(axis, 0)), omc, k0);
    const __m128 r1 = _mm_fmadd_ps(_mm_mul_ps(axis, lt_sp(axis, 1)), omc, k1);
    const __m128 r2 = _mm_fmadd_ps(_mm_mul_ps(axis, lt_sp(axis, 2)), omc, k2);
    return _mm_fmadd_ps(r2, lt_sp(v, 2), _mm_fmadd_ps(r1, lt_sp(v, 1), _mm_mul_ps(r0, lt_sp(v, 0))));
}
D4_INL __m128 lt_norm(__m128 v, __m128 other)   /* unit v, or `other` when v is ~0 */
{
    const float q = lt_dot(v, v);
    return q > LT_EPS ? _mm_mul_ps(v, d4_sp(lt_rsqrt(q))) : other;
}
D4_INL float lt_len(__m128 v) { const float q = lt_dot(v, v); return q > LT_TINY ? d4_mul(lt_rsqrt(q), q) : 0.0f; }

/* 0xA050: a unit vector across v (v x the axis-swap of its two larger parts) */
static __m128 lt_across(__m128 v)
{
    float f[4]; _mm_storeu_ps(f, v);
    const float x = d4_abs(f[0]), y = d4_abs(f[1]), z = d4_abs(f[2]);
    __m128 p;
    if (x > y ? y > z : x > z) p = _mm_setr_ps(f[1], d4_neg(f[0]), 0.0f, 0.0f);
    else if (x > y)            p = _mm_setr_ps(f[2], 0.0f, d4_neg(f[0]), 0.0f);
    else                       p = _mm_setr_ps(0.0f, f[2], d4_neg(f[1]), 0.0f);
    const __m128 c = lt_cross(v, p);
    return _mm_mul_ps(c, d4_sp(lt_rsqrt(lt_dot(c, c))));
}

/* x without its whole part, sign kept; 0 for |x| >= 2^20 */
static float lt_rem1(float x)
{
    const float one = d4_opaque(1.0f), est = d4_rcp_est(one), ax = d4_abs(x), ax2 = d4_add(ax, ax), xe = d4_mul(x, est);
    const float q = d4_fma(d4_fnms(one, est, d4_f(0x3F800001u)), xe, xe), aq = d4_abs(q);
    if (!(d4_f(0x49800000u) > aq)) return 0.0f;
    const int32_t k = d4_int(aq);
    const float k0 = d4_flt(k), k1 = d4_flt(k + 1);
    float n = k1;
    if (ax > d4_fnms(k1, one, ax2)) n = ax > d4_fnms(k0, one, ax2) ? d4_flt(k - 1) : k0;
    return d4_fnms(d4_f(d4_u(n) | (d4_u(q) & 0x80000000u)), one, x);
}

/* 0x41C8: from direction a towards b until the cosine between them is t, unit length again */
D4_INL __m128 lt_steer(__m128 a, __m128 b, float t)
{
    const float c = lt_dot(b, a);
    float x = d4_sub(1.0f, c); x = LT_1E4 > x ? LT_1E4 : x;
    const float u = d4_clamp01(d4_mul(lt_rcp(x), d4_sub(t, c)));
    return lt_norm(_mm_fmadd_ps(_mm_sub_ps(b, a), d4_sp(u), a), b);
}

/* 0x42A0: wobble of a tangent v at time t: it swings out by an angle in [a0, a1], about v by a steady spin, its length
 * scales in [l0, l1], each at its own rate (u16, 1/1000 Hz), and it drifts up */
static __m128 lt_wobble(float t, __m128 v, float a0, float a1, float l0, float l1, uint32_t ra, uint32_t rspin, uint32_t rl, float drift)
{
    const float len = lt_len(v);
    if (LT_1E4 > len) return v;
    if (!(ra | rspin | rl) && !(d4_abs(drift) > LT_1E4)) return v;
    const __m128 u = _mm_mul_ps(d4_sp(lt_rcp(len)), v);
    const __m128 side = lt_across(u);
    const float t2pi = d4_mul(t, d4_f(0x40C90FDAu));
    const __m128 rates = _mm_cvtepi32_ps(_mm_setr_epi32((int)rspin, (int)ra, (int)rl, 0));
    __m128 sn, cs; lt_sincos4(_mm_mul_ps(d4_sp(t2pi), _mm_mul_ps(rates, d4_sp(d4_f(0x3A83126Eu)))), &sn, &cs);
    const __m128 out = lt_turn(u, d4_lane(sn, 0), d4_lane(cs, 0), side);
    const float ang = d4_fma(d4_sub(a1, a0), d4_fma(d4_lane(sn, 1), 0.5f, 0.5f), a0);
    const float lng = d4_fma(d4_sub(l1, l0), d4_fma(d4_lane(sn, 2), 0.5f, 0.5f), l0);
    lt_sincos4(d4_sp(ang), &sn, &cs);
    const __m128 d = _mm_fmadd_ps(cs, u, _mm_mul_ps(sn, out));
    return _mm_mul_ps(d4_sp(d4_mul(lng, len)), _mm_fmadd_ps(d4_sp(d4_mul(drift, t)), lt_unit(2), d));
}

/* both tangents; rates = 6 x u16: spin, angle, length, each for start and end */
static void lt_wobble2(const uint8_t* E, float age, const uint8_t* rates, __m128* ta, __m128* tb)
{
    const float a0 = d4_rf(E + 0x1DC), a1 = d4_rf(E + 0x1E0), l0 = d4_rf(E + 0x1E4), l1 = d4_rf(E + 0x1E8), up = d4_rf(E + 0x270);
    *ta = lt_wobble(age, *ta, a0, a1, l0, l1, d4_r16(rates + 4), d4_r16(rates), d4_r16(rates + 8), up);
    *tb = lt_wobble(d4_add(age, d4_rf(E + 0x268)), *tb, a0, a1, l0, l1, d4_r16(rates + 6), d4_r16(rates + 2), d4_r16(rates + 10), d4_neg(up));
}

/* ---- the curve a bolt follows ---- */
typedef struct {
    float far_[40];                  /* main bolts: length of the curve up to i / 31, i = 0..31 */
    __m128 a, b, ta, tb, d;          /* ends, tangents, b - a */
    __m128 dir, side;                /* where the frame along it starts */
    float len; int branch;           /* |d|; branches run straight from a to b */
} lt_path;

D4_INL void lt_points(const uint8_t* p, __m128* a, __m128* b, __m128* ta, __m128* tb)   /* 12 floats */
{
    const __m128 q0 = lt_rv(p), q1 = lt_rv(p + 16), q2 = lt_rv(p + 32);
    *a = q0;
    *b = _mm_shuffle_ps(_mm_shuffle_ps(q0, q1, _MM_SHUFFLE(0, 0, 3, 3)), q1, _MM_SHUFFLE(1, 1, 2, 0));
    *ta = _mm_shuffle_ps(q1, q2, _MM_SHUFFLE(0, 0, 3, 2));
    *tb = _mm_shuffle_ps(q2, q2, _MM_SHUFFLE(3, 3, 2, 1));
}
D4_INL __m128 lt_mix(__m128 c0, __m128 c1, __m128 c2, __m128 v) { return _mm_fmadd_ps(c2, lt_sp(v, 2), _mm_fmadd_ps(c1, lt_sp(v, 1), _mm_mul_ps(c0, lt_sp(v, 0)))); }

/* the curve at u */
D4_INL __m128 lt_curve_at(const lt_path* S, const float w[4])
{
    return _mm_fmadd_ps(S->b, d4_sp(w[3]), _mm_fmadd_ps(S->tb, d4_sp(w[2]), _mm_fmadd_ps(S->a, d4_sp(w[0]), _mm_mul_ps(S->ta, d4_sp(w[1])))));
}

/* 0x5E28 */
static void lt_path_of(const uint8_t* E, const uint8_t* B, const uint8_t* ends, lt_path* S)
{
    S->branch = B[0x64] != 0xFF;
    if (S->branch || E[0x36A]) {
        lt_points(B, &S->a, &S->b, &S->ta, &S->tb);
        __m128 c0 = lt_unit(0), c1 = lt_unit(1), c2 = lt_unit(2), c3 = _mm_setzero_ps();
        S->ta = lt_mix(c0, c1, c2, S->ta); S->tb = lt_mix(c0, c1, c2, S->tb);
        if (E[0x36A]) { c0 = lt_rv(E + 0x2B0); c1 = lt_rv(E + 0x2C0); c2 = lt_rv(E + 0x2D0); _MM_TRANSPOSE4_PS(c0, c1, c2, c3); }
        S->a = _mm_add_ps(lt_mix(c0, c1, c2, S->a), c3); S->b = _mm_add_ps(lt_mix(c0, c1, c2, S->b), c3);
    } else lt_points(ends, &S->a, &S->b, &S->ta, &S->tb);

    if (E[0x2A0]) lt_wobble2(E, d4_mul(d4_flt((int32_t)(d4_r32(E + 0x120) - d4_r32(B + 0x40))), LT_TICK), B + 0x30, &S->ta, &S->tb);

    S->d = _mm_sub_ps(S->b, S->a);
    S->len = lt_len(S->d);
    S->dir = LT_1E4 > S->len ? lt_unit(0) : _mm_mul_ps(d4_sp(lt_rcp(S->len)), S->d);
    if (!S->branch) {
        S->dir = lt_norm(S->ta, S->dir);
        float x[40], y[40], z[40], l[40];
        x[0] = d4_lane(S->a, 0); y[0] = d4_lane(S->a, 1); z[0] = d4_lane(S->a, 2);
#define LT_AX(out, i)                                                                                                        \
        {   const __m256 a = _mm256_broadcastss_ps(lt_sp(S->a, i)), b = _mm256_broadcastss_ps(lt_sp(S->b, i));                \
            const __m256 ta = _mm256_broadcastss_ps(lt_sp(S->ta, i)), tb = _mm256_broadcastss_ps(lt_sp(S->tb, i));            \
            for (int k = 1; k < 32; k += 8)                                                                                  \
                _mm256_storeu_ps(out + k, _mm256_fmadd_ps(b, _mm256_loadu_ps(s_lt.curve[3] + k), _mm256_fmadd_ps(tb, _mm256_loadu_ps(s_lt.curve[2] + k), \
                    _mm256_fmadd_ps(a, _mm256_loadu_ps(s_lt.curve[0] + k), _mm256_mul_ps(ta, _mm256_loadu_ps(s_lt.curve[1] + k)))))); }
        LT_AX(x, 0) LT_AX(y, 1) LT_AX(z, 2)
#undef LT_AX
        x[32] = x[31]; y[32] = y[31]; z[32] = z[31];   /* the spare lane */
        for (int k = 1; k < 32; k += 8) {
            const __m256 dx = _mm256_sub_ps(_mm256_loadu_ps(x + k), _mm256_loadu_ps(x + k - 1)), dy = _mm256_sub_ps(_mm256_loadu_ps(y + k), _mm256_loadu_ps(y + k - 1));
            const __m256 dz = _mm256_sub_ps(_mm256_loadu_ps(z + k), _mm256_loadu_ps(z + k - 1));
            const __m256 q = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(dx, dx), _mm256_mul_ps(dy, dy)), _mm256_mul_ps(dz, dz));
            const __m256 ok = _mm256_cmp_ps(q, LT_S8(LT_TINY), _CMP_GT_OQ);
            _mm256_storeu_ps(l + k, _mm256_and_ps(ok, _mm256_mul_ps(lt_rsqrt8(_mm256_blendv_ps(LT_S8(1.0f), q, ok)), q)));
        }
        float sum = 0.0f;
        S->far_[0] = 0.0f;
        for (int i = 1; i < 32; i++) S->far_[i] = sum = d4_add(sum, l[i]);
    }
    S->side = lt_across(S->dir);
}

/* 0x66F0: a random walk of n segments, n * average step = 100 along x. Branches wander freely, main bolts are drawn
 * back to the end point. sx, sy, sz = the steps. */
static void lt_walk(const uint8_t* E, uint8_t* B, int branch, lt_rng* R, float* sx, float* sy, float* sz)
{
    const uint32_t n = B[0x63];
    lt_seed(R, d4_r32(B + 0x3C), d4_r32(B + 0x30), d4_r32(B + 0x34), d4_r32(B + 0x38));
    if (n) {
        __m128 sn, cs; lt_sincos4(d4_sp(d4_rf(E + 0x260)), &sn, &cs);
        const float cosa = d4_l0(cs), e0 = d4_rf(E + 0x250), e1 = d4_rf(E + 0x254), de = d4_sub(e1, e0);
        int32_t rx[LT_SEGS], ry[LT_SEGS], rz[LT_SEGS], rl[LT_SEGS];
        float dx[LT_SEGS + 8], dy[LT_SEGS + 8], dz[LT_SEGS + 8], lg[LT_SEGS + 8];
        for (uint32_t i = 0; i < n; i++) { rx[i] = lt_rand(R); ry[i] = lt_rand(R); rz[i] = lt_rand(R); rl[i] = lt_rand(R); }
        for (uint32_t i = n; i & 7; i++) rx[i] = ry[i] = rz[i] = rl[i] = 0;
        for (uint32_t i = 0; i < n; i += 8) {   /* random directions in the half space of +x, random lengths */
            const __m256 u = LT_S8(LT_U30), two = LT_S8(2.0f), m1 = LT_S8(-1.0f);
            const __m256 x = _mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_loadu_si256((const __m256i*)(rx + i))), u, LT_S8(LT_1E4));
            const __m256 y = _mm256_fmadd_ps(two, _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_loadu_si256((const __m256i*)(ry + i))), u), m1);
            const __m256 z = _mm256_fmadd_ps(two, _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_loadu_si256((const __m256i*)(rz + i))), u), m1);
            const __m256 l = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_loadu_si256((const __m256i*)(rl + i))), u);
            const __m256 r = lt_rsqrt8(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(x, x), _mm256_mul_ps(y, y)), _mm256_mul_ps(z, z)));
            _mm256_storeu_ps(dx + i, _mm256_mul_ps(x, r)); _mm256_storeu_ps(dy + i, _mm256_mul_ps(y, r)); _mm256_storeu_ps(dz + i, _mm256_mul_ps(z, r));
            _mm256_storeu_ps(lg + i, _mm256_fmadd_ps(LT_S8(de), l, LT_S8(e0)));
        }
        const __m128 goal = _mm_setr_ps(100.0f, 0.0f, 0.0f, 0.0f);
        __m128 step = _mm_mul_ps(d4_sp(d4_mul(s_lt.frac[n], d4_opaque(100.0f))), lt_unit(0)), dir = lt_unit(0), pos = _mm_setzero_ps();
        float len = 0.0f; __m128 ahead = step;
        if (branch) { len = lt_len(step); ahead = _mm_mul_ps(d4_sp(lt_rcp(len)), step); }
        for (uint32_t i = 0; i < n; i++) {
            if (!branch) {
                step = _mm_mul_ps(d4_sp(s_lt.frac[n - i]), _mm_sub_ps(goal, pos));
                len = lt_len(step); ahead = _mm_mul_ps(d4_sp(lt_rcp(len)), step);
            }
            dir = lt_steer(lt_steer(_mm_setr_ps(dx[i], dy[i], dz[i], 0.0f), ahead, cosa), dir, cosa);
            const __m128 s = _mm_mul_ps(_mm_mul_ps(d4_sp(len), dir), d4_sp(lg[i]));
            pos = _mm_add_ps(pos, s);
            sx[i] = d4_lane(s, 0); sy[i] = d4_lane(s, 1); sz[i] = d4_lane(s, 2);
        }
    }
    /* the phase moves on, within (-1, 1) */
    const float ph = d4_fnms(d4_h2f(d4_r16(B + 0x4C)), d4_rf(E + 0x124), d4_h2f(d4_r16(B + 0x4A)));
    d4_w16(B + 0x4A, d4_f2h(lt_rem1(ph)));
}

/* ---- drawing ---- */
typedef struct { __m128 lo, hi; } lt_box;
D4_INL __m256 lt_min1(__m256 x) { return _mm256_min_ps(x, LT_S8(1.0f)); }
D4_INL __m256 lt_eval8(d4_poly c, __m256 t, __m256 t2) { return _mm256_add_ps(_mm256_add_ps(LT_S8(c.c0), _mm256_mul_ps(t, LT_S8(c.c1))), _mm256_mul_ps(t2, LT_S8(c.c2))); }
D4_INL __m256i lt_f2h8(__m256 f)   /* halves, as d4_f2h3 */
{
    const __m256i b = _mm256_castps_si256(f), ex = _mm256_and_si256(_mm256_srli_epi32(b, 13), _mm256_set1_epi32(0xFF << 10));
    __m256i e = _mm256_sub_epi32(ex, _mm256_set1_epi32(112 << 10));
    e = _mm256_min_epi32(_mm256_max_epi32(e, _mm256_set1_epi32(0x400)), _mm256_set1_epi32(0x7C00));
    e = _mm256_andnot_si256(_mm256_cmpeq_epi32(ex, _mm256_setzero_si256()), e);
    return _mm256_or_si256(_mm256_or_si256(e, _mm256_and_si256(_mm256_srli_epi32(b, 16), _mm256_set1_epi32(0x8000))), _mm256_and_si256(_mm256_srli_epi32(b, 13), _mm256_set1_epi32(0x3FF)));
}
/* one colour channel: a -> b by f, counted up from the smaller byte (as d4_colour) */
D4_INL __m256i lt_blend8(__m256i a, __m256i b, __m256 f, __m256 g)
{
    const __m256 fa = _mm256_cvtepi32_ps(a), fb = _mm256_cvtepi32_ps(b), e = LT_S8(d4_f(0x3F7FBE76u));
    const __m256i up = _mm256_add_epi32(a, _mm256_cvttps_epi32(_mm256_mul_ps(f, _mm256_sub_ps(_mm256_add_ps(fb, e), fa))));
    const __m256i dn = _mm256_add_epi32(b, _mm256_cvttps_epi32(_mm256_mul_ps(g, _mm256_sub_ps(_mm256_add_ps(fa, e), fb))));
    const __m256i r = _mm256_blendv_epi8(dn, up, _mm256_cmpgt_epi32(b, a));
    return _mm256_and_si256(_mm256_blendv_epi8(r, a, _mm256_cmpeq_epi32(a, b)), _mm256_set1_epi32(255));
}
D4_INL float lt_hmin(__m256 v) { __m128 m = _mm_min_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1)); m = _mm_min_ps(m, _mm_movehl_ps(m, m)); return d4_l0(_mm_min_ss(m, _mm_movehdup_ps(m))); }
D4_INL float lt_hmax(__m256 v) { __m128 m = _mm_max_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1)); m = _mm_max_ps(m, _mm_movehl_ps(m, m)); return d4_l0(_mm_max_ss(m, _mm_movehdup_ps(m))); }

/* a branch hangs on this point: move its start here, and lift its end by as much as the start rose */
static void lt_attach(uint8_t* C, __m128 at)
{
    const float dz = d4_sub(d4_lane(at, 2), d4_rf(C + 8)), up = 0.0f > dz ? 0.0f : dz;
    const __m128 end = d4_finq(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(C + 12)), D4_BSWAP));
    lt_w3(C, at);
    lt_w3(C + 12, _mm_fmadd_ps(lt_unit(2), d4_sp(up), end));
}

/* 0x97B8 (+0x7C): how much of the light of a projected picture falls on the point v (from the eye): the picture at
 * `map` is 64 texels wide, 4 bytes each; each channel times a ramp over the depth, summed, then through a curve */
static float lt_lit(const uint8_t* ls, const uint8_t* E, uint32_t map, __m128 v)
{
    const float depth = lt_dot(v, lt_rv(E));
    const __m128 p = _mm_fmadd_ps(lt_rv(E + 0x40), _mm_setzero_ps(), _mm_fmadd_ps(lt_rv(E + 0x30), lt_sp(v, 2),
                     _mm_fmadd_ps(lt_rv(E + 0x20), lt_sp(v, 1), _mm_mul_ps(lt_rv(E + 0x10), lt_sp(v, 0)))));
    const __m128 q = _mm_mul_ps(d4_sp(d4_rcp(d4_l0(_mm_shuffle_ps(p, p, 0xFF)))), p);
    float x = d4_fma(d4_lane(q, 0), 0.5f, 0.5f), y = d4_fma(d4_lane(q, 1), -0.5f, 0.5f);
    const float x1 = d4_f(0x3F7E0000u), x0 = d4_f(0x3C000000u), y1 = d4_f(0x3F7C71C7u), y0 = d4_f(0x3C638E38u);   /* half a texel in */
    x = x > x1 ? x1 : x; x = x > x0 ? x : x0; y = y > y1 ? y1 : y; y = y > y0 ? y : y0;
    const uint32_t at = map + (((uint32_t)d4_int(d4_mul(y, LT_MAPH)) << 6) + (uint32_t)d4_int(d4_mul(x, 64.0f))) * 4;
    const __m128 c = _mm_mul_ps(_mm_cvtepi32_ps(_mm_setr_epi32(ls[at & SPU_LS_MASK], ls[(at + 1) & SPU_LS_MASK], ls[(at + 2) & SPU_LS_MASK], ls[(at + 3) & SPU_LS_MASK])), d4_sp(LT_U255));
    __m128 w = _mm_mul_ps(_mm_sub_ps(d4_sp(depth), lt_rv(E + 0x50)), lt_rv(E + 0x60));
    w = _mm_max_ps(_mm_min_ps(w, d4_sp(1.0f)), _mm_setzero_ps());
    const __m128 m = _mm_mul_ps(c, w);
    const float g = d4_clamp01(d4_add(d4_dot3(m), d4_l0(_mm_shuffle_ps(m, m, 0xFF))));
    return d4_clamp01(d4_eval(d4_rpoly(E + 0x70, E + 0x74, E + 0x78), g, d4_mul(g, g)));
}
/* 0x9920 (+0x7D): the same from the depth alone */
static float lt_deep(const uint8_t* E, __m128 v)
{
    const float g = d4_mul(d4_clamp01(d4_fma(lt_dot(v, lt_rv(E)), d4_rf(E + 0x84), d4_rf(E + 0x80))), d4_rf(E + 0x88));
    return d4_clamp01(d4_eval(d4_rpoly(E + 0x8C, E + 0x90, E + 0x94), g, d4_mul(g, g)));
}

/* 0x4848: the vertices of one bolt, segments + 1 of them at V. Returns whether it is on screen; *box is its box. */
static int lt_draw(uint8_t* ls, uint8_t* E, uint8_t* bolts, uint8_t* B, __m128i Bq, float t, const lt_path* S, lt_rng* R,
                   const float* sx, const float* sy, const float* sz, uint8_t* V, lt_box* box, uint32_t map)
{
    const float t2 = d4_mul(t, t);
    const float size = d4_mul(d4_eval(d4_rpoly(E + 0x164, E + 0x168, E + 0x16C), t, t2), d4_h2f(d4_r16(B + 0x48)));
    /* fades with distance and age */
    const float f0 = d4_rf(E + 0x17C), f1 = d4_rf(E + 0x180), range = d4_sub(f1, f0);
    const __m128 seen = _mm_fmsub_ps(_mm_add_ps(S->a, S->b), d4_sp(0.5f), lt_rv(E + 0x110));
    const float dist = lt_len(seen);
    const float near_ = d4_clamp01(d4_mul(lt_rcp(1.0f > range ? 1.0f : range), d4_sub(f1, dist)));
    const float aged = 0.0f > t ? 0.0f : d4_clamp01(d4_eval(d4_rpoly(E + 0x170, E + 0x174, E + 0x178), t, t2));
    float alpha = d4_mul(aged, near_);
    if (E[0x7C]) alpha = d4_mul(alpha, d4_sub(1.0f, lt_lit(ls, E, map, seen)));
    if (E[0x7D]) alpha = d4_mul(alpha, d4_sub(1.0f, lt_deep(E, seen)));
    if (LT_U255 > alpha) return 0;

    const uint32_t n = B[0x63], m = n + 1;
    const int branch = S->branch;
    /* how far the walk may leave the curve: grows from the start over a0, shrinks towards the end from a1 (main bolts) */
    const float a0 = d4_rf(E + 0x258), r1 = d4_sub(d4_opaque(1.0f), d4_rf(E + 0x25C));
    float in0 = 1.0f, in1 = 0.0f, out0 = 1.0f, out1 = 0.0f;
    if (!(LT_1E4 > d4_abs(a0))) { in0 = 0.0f; in1 = lt_rcp(a0); }
    if (!branch && !(LT_1E4 > d4_abs(r1))) { out0 = lt_rcp(r1); out1 = d4_neg(out0); }
    const float reach = d4_mul(lt_rcp(d4_opaque(100.0f)), branch ? S->len : S->far_[31]);   /* walks are 100 long */

    float wx[LT_SEGS + 8], wy[LT_SEGS + 8], wz[LT_SEGS + 8];   /* where the walk is at each point */
    { float x = 0.0f, y = 0.0f, z = 0.0f; wx[0] = wy[0] = wz[0] = 0.0f;
      for (uint32_t i = 0; i < n; i++) { wx[i + 1] = x = d4_add(x, sx[i]); wy[i + 1] = y = d4_add(y, sy[i]); wz[i + 1] = z = d4_add(z, sz[i]); } }
    for (uint32_t i = m; i & 7; i++) { wx[i] = wx[n]; wy[i] = wy[n]; wz[i] = wz[n]; }
    const float whole = lt_rcp(wx[n]);

    const float c0 = d4_mul(d4_flt(B[0x65]), LT_U255), c1 = d4_sub(1.0f, c0);
    const float ph0 = d4_h2f(d4_r16(B + 0x4A)), dph = d4_sub(d4_fma(d4_rf(E + 0x26C), c1, ph0), ph0);
    const __m128i sd = _mm_add_epi32(Bq, _mm_shuffle_epi32(d4_rq(E + 0x350), _MM_SHUFFLE(1, 0, 3, 2)));
    lt_seed(R, (uint32_t)_mm_cvtsi128_si32(sd), (uint32_t)_mm_extract_epi32(sd, 1), (uint32_t)_mm_extract_epi32(sd, 2), (uint32_t)_mm_extract_epi32(sd, 3));
    int32_t jx[LT_SEGS + 8], jy[LT_SEGS + 8], jz[LT_SEGS + 8];
    for (uint32_t i = 0; i < m; i++) { jx[i] = lt_rand(R); jy[i] = lt_rand(R); jz[i] = lt_rand(R); }
    for (uint32_t i = m; i & 7; i++) jx[i] = jy[i] = jz[i] = 0;

    /* along the curve: share s of its length, point, direction */
    float s_[LT_SEGS + 8], px[LT_SEGS + 8], py[LT_SEGS + 8], pz[LT_SEGS + 8], dx[LT_SEGS + 8], dy[LT_SEGS + 8], dz[LT_SEGS + 8];
    float ox[LT_SEGS + 8], oy[LT_SEGS + 8], oz[LT_SEGS + 8], off[LT_SEGS + 8];
#define LT_B(v, i) _mm256_broadcastss_ps(lt_sp(v, i))
    const __m256 ax = LT_B(S->a, 0), ay = LT_B(S->a, 1), az = LT_B(S->a, 2), ex = LT_B(S->d, 0), ey = LT_B(S->d, 1), ez = LT_B(S->d, 2);
    const __m256 one = LT_S8(1.0f);
    const float per31 = lt_rcp(d4_opaque(31.0f));
    uint32_t flat = 0;
    for (uint32_t i = 0; i < m; i += 8) {
        __m256 s = _mm256_mul_ps(LT_S8(whole), _mm256_loadu_ps(wx + i));
        s = _mm256_max_ps(_mm256_min_ps(s, one), _mm256_setzero_ps());
        _mm256_storeu_ps(s_ + i, s);
        const __m256 in = lt_min1(_mm256_fmadd_ps(s, LT_S8(in1), LT_S8(in0))), out = lt_min1(_mm256_fmadd_ps(s, LT_S8(out1), LT_S8(out0)));
        _mm256_storeu_ps(off + i, _mm256_mul_ps(_mm256_mul_ps(in, out), LT_S8(reach)));
        if (branch) {
            _mm256_storeu_ps(px + i, _mm256_fmadd_ps(s, ex, ax)); _mm256_storeu_ps(py + i, _mm256_fmadd_ps(s, ey, ay)); _mm256_storeu_ps(pz + i, _mm256_fmadd_ps(s, ez, az));
            _mm256_storeu_ps(dx + i, LT_B(S->dir, 0)); _mm256_storeu_ps(dy + i, LT_B(S->dir, 1)); _mm256_storeu_ps(dz + i, LT_B(S->dir, 2));
            continue;
        }
        /* the piece of the length table this length falls in; on a tie, the one nearer the first guess */
        const __m256 x = _mm256_mul_ps(s, LT_S8(S->far_[31]));
        __m256i k = _mm256_cvttps_epi32(_mm256_mul_ps(s, LT_S8(31.0f))), lt = _mm256_setzero_si256(), le = lt;
        for (int j = 1; j < 31; j++) {
            const __m256 f = _mm256_broadcast_ss(S->far_ + j);
            lt = _mm256_sub_epi32(lt, _mm256_castps_si256(_mm256_cmp_ps(f, x, _CMP_LT_OQ)));
            le = _mm256_sub_epi32(le, _mm256_castps_si256(_mm256_cmp_ps(f, x, _CMP_LE_OQ)));
        }
        k = _mm256_min_epi32(_mm256_max_epi32(k, lt), le);
        const __m256 f0_ = _mm256_i32gather_ps(S->far_, k, 4), f1_ = _mm256_i32gather_ps(S->far_ + 1, k, 4);
        const __m256 u = _mm256_mul_ps(LT_S8(per31), _mm256_fmadd_ps(lt_rcp8(_mm256_sub_ps(f1_, f0_)), _mm256_sub_ps(x, f0_), _mm256_cvtepi32_ps(k)));
        const __m256 v = _mm256_sub_ps(one, u), uu = _mm256_mul_ps(u, u), uv = _mm256_mul_ps(u, v), vv = _mm256_mul_ps(v, v), three = LT_S8(3.0f);
        const __m256 b0 = _mm256_mul_ps(v, vv), b1 = _mm256_mul_ps(v, uv), b2 = _mm256_mul_ps(v, uu), b3 = _mm256_mul_ps(u, uu);
        const __m256 w0 = _mm256_fmadd_ps(b1, three, b0), w2 = _mm256_xor_ps(b2, LT_S8(-0.0f)), w3 = _mm256_fmadd_ps(b2, three, b3);
        const __m256 uu3 = _mm256_mul_ps(uu, three);
        const __m256 g0 = _mm256_add_ps(_mm256_fnmadd_ps(u, LT_S8(4.0f), one), uu3), g1 = _mm256_mul_ps(_mm256_sub_ps(u, uu), LT_S8(6.0f)), g2 = _mm256_fmadd_ps(u, LT_S8(-2.0f), uu3);
#define LT_AX(P, G, j, e, a)                                                                                                        \
        _mm256_storeu_ps(P + i, _mm256_fmadd_ps(LT_B(S->b, j), w3, _mm256_fmadd_ps(LT_B(S->tb, j), w2, _mm256_fmadd_ps(a, w0, _mm256_mul_ps(LT_B(S->ta, j), b1))))); \
        const __m256 G = _mm256_fmadd_ps(LT_B(S->tb, j), g2, _mm256_fmadd_ps(e, g1, _mm256_mul_ps(LT_B(S->ta, j), g0)));
        LT_AX(px, gx, 0, ex, ax) LT_AX(py, gy, 1, ey, ay) LT_AX(pz, gz, 2, ez, az)
#undef LT_AX
        const __m256 q = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(gx, gx), _mm256_mul_ps(gy, gy)), _mm256_mul_ps(gz, gz));
        const __m256 r = lt_rsqrt8(q);
        flat |= (uint32_t)_mm256_movemask_ps(_mm256_cmp_ps(q, LT_S8(LT_EPS), _CMP_NGT_UQ));
        _mm256_storeu_ps(dx + i, _mm256_mul_ps(gx, r)); _mm256_storeu_ps(dy + i, _mm256_mul_ps(gy, r)); _mm256_storeu_ps(dz + i, _mm256_mul_ps(gz, r));
        _mm256_storeu_ps(ox + i, q);
    }
    if (__builtin_expect(flat != 0, 0)) {   /* no direction there: keep the one before */
        float lx = d4_lane(S->dir, 0), ly = d4_lane(S->dir, 1), lz = d4_lane(S->dir, 2);
        for (uint32_t i = 0; i < m; i++) {
            if (ox[i] > LT_EPS) { lx = dx[i]; ly = dy[i]; lz = dz[i]; } else { dx[i] = lx; dy[i] = ly; dz[i] = lz; }
        }
    }

    /* the frame around the curve, carried from point to point: the walk's y and z go along it */
    {
        __m128 side = S->side;
        if (branch) {
            const __m128 up = lt_cross(side, S->dir);
            for (uint32_t i = 0; i < m; i++) {
                const __m128 o = _mm_fmadd_ps(d4_sp(wy[i]), up, _mm_mul_ps(d4_sp(wz[i]), side));
                ox[i] = d4_lane(o, 0); oy[i] = d4_lane(o, 1); oz[i] = d4_lane(o, 2);
            }
        } else for (uint32_t i = 0; i < m; i++) {
            const __m128 dir = _mm_setr_ps(dx[i], dy[i], dz[i], 0.0f);
            const __m128 up = lt_norm(lt_cross(side, dir), lt_unit(1));
            side = lt_cross(dir, up);
            const __m128 o = _mm_fmadd_ps(d4_sp(wy[i]), up, _mm_mul_ps(d4_sp(wz[i]), side));
            ox[i] = d4_lane(o, 0); oy[i] = d4_lane(o, 1); oz[i] = d4_lane(o, 2);
        }
        for (uint32_t i = m; i & 7; i++) ox[i] = oy[i] = oz[i] = 0.0f;
    }

    const d4_poly shake = d4_rpoly(E + 0x274, E + 0x278, E + 0x27C);
    d4_poly width = { 1.0f, -1.0f, 0.0f };
    if (!branch) width = d4_rpoly(E + 0x1D0, E + 0x1D4, E + 0x1D8);
    const int keys = E[0x2A1], fixed = E[0x2A2] != 0;
    uint32_t plain; memcpy(&plain, E + 0x280 + 4 * B[0x66], 4);
    const __m256i bs = _mm256_broadcastsi128_si256(D4_BSWAP);
    __m256 lox = LT_S8(d4_f(0x7F7FFFFFu)), loy = lox, loz = lox, hix = LT_S8(d4_f(0xFF7FFFFFu)), hiy = hix, hiz = hix;
    for (uint32_t i = 0; i < m; i += 8) {
        const __m256 s = _mm256_loadu_ps(s_ + i), s2 = _mm256_mul_ps(s, s), o = _mm256_loadu_ps(off + i), j = lt_eval8(shake, s, s2);
        const __m256 half = _mm256_mul_ps(lt_eval8(width, s, s2), LT_S8(size));
        const uint32_t left = m - i;
        const __m256 live = left >= 8 ? _mm256_castsi256_ps(_mm256_set1_epi32(-1))
            : _mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_set1_epi32((int)left), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7)));
#define LT_AX(X, P, O, J, lo, hi)                                                                                                   \
        const __m256 X = _mm256_fmadd_ps(j, _mm256_fmadd_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_loadu_si256((const __m256i*)(J + i))), LT_S8(LT_U30)), LT_S8(2.0f), LT_S8(-1.0f)), \
                                         _mm256_fmadd_ps(o, _mm256_loadu_ps(O + i), _mm256_loadu_ps(P + i)));                       \
        lo = _mm256_blendv_ps(lo, _mm256_min_ps(lo, _mm256_sub_ps(X, half)), live); hi = _mm256_blendv_ps(hi, _mm256_max_ps(hi, _mm256_add_ps(X, half)), live);
        LT_AX(x, px, ox, jx, lox, hix) LT_AX(y, py, oy, jy, loy, hiy) LT_AX(z, pz, oz, jz, loz, hiz)
#undef LT_AX
        const __m256i hx = lt_f2h8(_mm256_loadu_ps(dx + i)), hy = lt_f2h8(_mm256_loadu_ps(dy + i)), hz = lt_f2h8(_mm256_loadu_ps(dz + i));
        const __m256i hp = lt_f2h8(_mm256_fmadd_ps(LT_S8(dph), s, LT_S8(ph0)));
        const __m256i w4 = _mm256_shuffle_epi8(_mm256_or_si256(_mm256_slli_epi32(hx, 16), hy), bs), w5 = _mm256_shuffle_epi8(_mm256_or_si256(_mm256_slli_epi32(hz, 16), hp), bs);
        /* colour track, or one fixed colour */
        __m256i rgb, a8;
        if (fixed) { rgb = _mm256_set1_epi32((int)(plain & 0xFFFFFFu)); a8 = _mm256_set1_epi32((int)(plain >> 24)); }
        else {
            const __m256 q = _mm256_mul_ps(_mm256_fmadd_ps(LT_S8(c1), s, LT_S8(c0)), LT_S8(d4_flt(keys)));
            const __m256i k = _mm256_cvttps_epi32(q), last = _mm256_set1_epi32(keys - 1), m8 = _mm256_set1_epi32(255);
            const __m256i up = _mm256_castps_si256(_mm256_cmp_ps(q, _mm256_cvtepi32_ps(k), _CMP_GT_OQ));
            const __m256i ia = _mm256_min_epi32(k, last), ib = _mm256_min_epi32(_mm256_sub_epi32(k, up), last);
            const __m256 f = _mm256_sub_ps(q, _mm256_cvtepi32_ps(ia)), g = _mm256_sub_ps(one, f);
            const __m256i ca = _mm256_i32gather_epi32((const int*)(E + 0x280), ia, 4), cb = _mm256_i32gather_epi32((const int*)(E + 0x280), ib, 4);
#define LT_CH(n) lt_blend8(_mm256_and_si256(_mm256_srli_epi32(ca, n), m8), _mm256_and_si256(_mm256_srli_epi32(cb, n), m8), f, g)
            rgb = _mm256_or_si256(LT_CH(0), _mm256_or_si256(_mm256_slli_epi32(LT_CH(8), 8), _mm256_slli_epi32(LT_CH(16), 16)));
            a8 = LT_CH(24);
#undef LT_CH
        }
        const __m256 af = _mm256_fmadd_ps(LT_S8(alpha), _mm256_mul_ps(_mm256_cvtepi32_ps(a8), LT_S8(d4_f(0x3F7FFFFFu))), LT_S8(0.5f));
        const __m256i w6 = _mm256_or_si256(rgb, _mm256_slli_epi32(_mm256_cvttps_epi32(af), 24));

        /* eight vertices of seven words */
        const __m256i bx = _mm256_shuffle_epi8(_mm256_castps_si256(x), bs), by = _mm256_shuffle_epi8(_mm256_castps_si256(y), bs);
        const __m256i bz = _mm256_shuffle_epi8(_mm256_castps_si256(z), bs), bh = _mm256_shuffle_epi8(_mm256_castps_si256(half), bs);
        const __m256i xy0 = _mm256_unpacklo_epi32(bx, by), xy1 = _mm256_unpackhi_epi32(bx, by), zh0 = _mm256_unpacklo_epi32(bz, bh), zh1 = _mm256_unpackhi_epi32(bz, bh);
        const __m256i t0 = _mm256_unpacklo_epi32(w4, w5), t1 = _mm256_unpackhi_epi32(w4, w5);
        __m256i head[4] = { _mm256_unpacklo_epi64(xy0, zh0), _mm256_unpackhi_epi64(xy0, zh0), _mm256_unpacklo_epi64(xy1, zh1), _mm256_unpackhi_epi64(xy1, zh1) };
        __m256i tail[2] = { t0, t1 };
        uint32_t w6s[8]; _mm256_storeu_si256((__m256i*)w6s, w6);
        uint64_t ts[8]; _mm256_storeu_si256((__m256i*)ts, tail[0]); _mm256_storeu_si256((__m256i*)(ts + 4), tail[1]);
        static const uint8_t at[8] = { 0, 1, 4, 5, 2, 3, 6, 7 };
        const uint32_t c = left < 8 ? left : 8;
        for (uint32_t k = 0; k < c; k++) {
            uint8_t* const o_ = V + (i + k) * 28;
            _mm_storeu_si128((__m128i*)o_, k < 4 ? _mm256_castsi256_si128(head[k]) : _mm256_extracti128_si256(head[k - 4], 1));
            memcpy(o_ + 16, &ts[at[k]], 8); memcpy(o_ + 24, &w6s[k], 4);
        }
    }
#undef LT_B
    for (uint32_t i = 0; i < n; i++)
        if (B[0x4E + i] != 0xFF) lt_attach(bolts + B[0x4E + i] * LT_BOLT, d4_finq(d4_rq(V + i * 28)));
    box->lo = _mm_setr_ps(lt_hmin(lox), lt_hmin(loy), lt_hmin(loz), 1.0f);
    box->hi = _mm_setr_ps(lt_hmax(hix), lt_hmax(hiy), lt_hmax(hiz), 1.0f);

    if (!branch) {   /* for the light the bolt casts: the mean of these points, and their brightness */
        const float share = d4_f(0x3F5EB851u);   /* 0.87; the job keeps it in a static, set on first use */
        if (!ls[0xABB0]) { for (int i = 0; i < 4; i++) lt_wf(ls + 0xACD0 + 4 * i, share); ls[0xABB0] = 1; }
        const uint8_t* const P = V + (lt_uint(d4_mul(d4_flt((int32_t)n), share)) & 0xFFu) * 28;
        for (int i = 0; i < 3; i++) lt_wf(E + 0x33C + 4 * i, d4_add(d4_rf(E + 0x33C + 4 * i), d4_rf(P + 4 * i)));
        lt_wf(E + 0x348, d4_add(d4_rf(E + 0x348), alpha));
        E[0x368]++;
    }
    /* on screen unless fully outside one of the 4 planes */
    int in = 1;
    for (int i = 0; i < 4; i++) {
        const __m128 p = lt_rv(E + 0xA0 + 16 * i), f = _mm_max_ps(_mm_mul_ps(p, box->lo), _mm_mul_ps(p, box->hi));
        in &= !(0.0f > d4_sub(d4_dot3(f), d4_l0(_mm_shuffle_ps(p, p, 0xFF))));
    }
    return in;
}

/* ---- new bolts ---- */
/* 0x6C88: a branch of bolt P from its segment i, unless all bolts are in use or it would be too thin to see */
static void lt_branch(uint8_t* E, uint8_t* bolts, const lt_path* S, uint8_t* P, uint32_t i, uint32_t id, lt_rng* R)
{
    const float s = d4_mul(s_lt.frac[P[0x63]], d4_flt((int32_t)i)), s2 = d4_mul(s, s);
    const float here = d4_mul(d4_h2f(d4_r16(P + 0x48)), d4_eval(d4_rpoly(E + 0x1D0, E + 0x1D4, E + 0x1D8), s, s2));
    const float size = d4_mul(here, lt_between(R, d4_rf(E + 0x200), d4_rf(E + 0x204)));
    const uint32_t k = E[0x366];
    if (k == LT_MAXBOLTS || d4_rf(E + 0x264) > d4_mul(size, d4_rf(E + 0x164))) return;
    P[0x4E + i] = (uint8_t)k; E[0x366] = (uint8_t)(k + 1);
    uint8_t* const C = bolts + k * LT_BOLT;
    lt_w32(C + 0x3C, id);
    const float lng = lt_between(R, d4_rf(E + 0x208), d4_rf(E + 0x20C));
    d4_w16(C + 0x48, d4_f2h(size));
    memcpy(C + 0x40, P + 0x40, 4);
    const uint32_t now = d4_r32(E + 0x120);
    const float life = lt_between(R, d4_rf(E + 0x210), d4_rf(E + 0x214)), rest = d4_mul(d4_flt((int32_t)(d4_r32(P + 0x44) - now)), LT_TICK);
    float l = life > rest ? rest : life; l = l > 0.0f ? l : 0.0f;
    lt_w32(C + 0x44, now + (uint32_t)lt_int(d4_fma(l, 1440.0f, 0.5f)));
    C[0x63] = 7;
    memset(C + 0x4E, 0xFF, 7);

    __m128 at, dir;
    if (S->branch) { at = _mm_fmadd_ps(d4_sp(s), S->d, S->a); dir = S->dir; }
    else {
        float w[4]; lt_curve_w(s, w); at = lt_curve_at(S, w);
        const float s3 = d4_mul(s2, 3.0f);
        dir = _mm_fmadd_ps(S->tb, d4_sp(d4_fma(s, -2.0f, s3)), _mm_fmadd_ps(S->d, d4_sp(d4_mul(d4_sub(s, s2), 6.0f)),
                           _mm_mul_ps(S->ta, d4_sp(d4_add(d4_fnms(s, 4.0f, 1.0f), s3)))));
    }
    dir = lt_norm(dir, lt_unit(0));
    /* a random direction, brought to between two angles from the bolt's */
    float r[3]; for (int j = 0; j < 3; j++) r[j] = d4_fma(lt_rand01(R), 200.0f, -100.0f);
    __m128 way = lt_norm(_mm_setr_ps(r[0], r[1], r[2], 0.0f), dir);
    const float c = lt_dot(dir, way);
    const float cmin = d4_rf(E + 0x31C), cmax = d4_rf(E + 0x320);
    if (c > cmin || cmax > c) {
        const __m128 axis = lt_norm(lt_cross(dir, way), lt_across(dir));
        __m128 sn, cs; lt_sincos4(d4_sp(c > cmin ? d4_rf(E + 0x1F8) : d4_rf(E + 0x1FC)), &sn, &cs);
        way = lt_turn(axis, d4_l0(sn), d4_l0(cs), _mm_blend_ps(dir, _mm_setzero_ps(), 8));
    }
    lt_w3(C, at);
    lt_w3(C + 12, _mm_fmadd_ps(d4_sp(d4_mul(lng, S->len)), way, at));
    memset(C + 0x30, 0, 12);
    C[0x64] = 0;
    const float p0 = d4_mul(d4_flt(P[0x65]), LT_U255), p = d4_fma(d4_sub(1.0f, p0), s, p0);
    C[0x65] = (uint8_t)lt_uint(d4_fma(p, 255.0f, 0.5f));
    d4_w16(C + 0x4A, d4_f2h(lt_rem1(d4_add(d4_h2f(d4_r16(P + 0x4A)), p))));
    memcpy(C + 0x4C, P + 0x4C, 2);
    C[0x66] = P[0x66];
}

/* 0x78C8: the new bolts asked for at +0x369, then their branches */
static void lt_spawn(uint8_t* ls, uint8_t* E, uint8_t* bolts, const uint8_t* ends, const uint8_t* odds, uint32_t points, uint32_t pairs, lt_rng* R)
{
    const uint32_t fresh = E[0x369];
    uint32_t id = (uint32_t)lt_rand(R);
    E[0x369] = 0;
    if (!fresh) return;
    uint8_t* const first = bolts + E[0x366] * LT_BOLT;
    const d4_poly chance = d4_rpoly(E + 0x1EC, E + 0x1F0, E + 0x1F4);
    const int placed = d4_r32(E + 0x1AC) == 2;
    for (uint32_t i = 0; i < fresh; i++) {
        uint8_t* const B = first + i * LT_BOLT;
        lt_w32(B + 0x3C, id++);
        d4_w16(B + 0x48, 0x3C00);   /* 1.0 */
        B[0x64] = 0xFF; B[0x65] = 0;
        const uint32_t now = d4_r32(E + 0x120);
        const float life = lt_between(R, d4_rf(E + 0x19C), d4_rf(E + 0x1A0));
        lt_w32(B + 0x40, now);
        lt_w32(B + 0x44, now + (uint32_t)lt_int(d4_fma(0.0f > life ? 0.0f : life, 1440.0f, 0.5f)));
        d4_w16(B + 0x4A, d4_f2h(lt_between(R, d4_rf(E + 0x240), d4_rf(E + 0x244))));
        d4_w16(B + 0x4C, d4_f2h(lt_between(R, d4_rf(E + 0x248), d4_rf(E + 0x24C))));
        B[0x63] = 21;
        const uint32_t pick = (uint32_t)lt_rand(R) % 255 + 1;
        B[0x66] = pick > odds[0] ? pick > odds[1] ? 2 : 1 : 0;
        if (placed) {   /* between two of the given points */
            const uint8_t* const pr = ls + ((pairs + (uint32_t)lt_rand(R) % d4_r16(E + 0x1C8) * 4) & SPU_LS_MASK);
            const __m128 a = lt_rv(ls + ((points + d4_r16(pr) * 16) & SPU_LS_MASK)), b = lt_rv(ls + ((points + d4_r16(pr + 2) * 16) & SPU_LS_MASK));
            const __m128 tg = _mm_mul_ps(_mm_sub_ps(b, a), d4_sp(d4_f(0x3EA8F5C2u)));
            memcpy(B, ls + ((points + d4_r16(pr) * 16) & SPU_LS_MASK), 12); memcpy(B + 12, ls + ((points + d4_r16(pr + 2) * 16) & SPU_LS_MASK), 12);
            lt_w3(B + 0x18, tg); lt_w3(B + 0x24, tg);
        }
        static const uint16_t from[3] = { 0x230, 0x228, 0x238 };
        for (int j = 0; j < 6; j++) {
            const uint8_t* const p = E + from[j >> 1];
            d4_w16(B + 0x30 + 2 * j, lt_uint(d4_mul(lt_between(R, d4_rf(p), d4_rf(p + 4)), 1000.0f)));
        }
    }
    E[0x366] = (uint8_t)(E[0x366] + fresh);
    for (uint32_t i = 0; i < fresh; i++) {
        uint8_t* const B = first + i * LT_BOLT;
        lt_path S; lt_path_of(E, B, ends, &S);
        for (uint32_t k = 0; k < B[0x63]; k++) {
            B[0x4E + k] = 0xFF;
            const float r = lt_rand01(R);
            const uint32_t n = B[0x63];
            const float fk = d4_flt((int32_t)k), fn = d4_flt((int32_t)n), est = d4_rcp_est(fn), q0 = d4_mul(fk, est);
            const float s = d4_fma(d4_fnms(q0, fn, fk), est, q0);
            if (d4_eval(chance, s, d4_mul(s, s)) > r) lt_branch(E, bolts, &S, B, k, id++, R);
        }
    }
}

/* flicker: all bolts share one age, that of the running cycle (period +0x354, started at tick +0x350). When it is over
 * a pause in [+0x220, +0x224] counts too, whole cycles are skipped and the next period is drawn from [+0x218, +0x21C] */
static float lt_flicker(uint8_t* E, lt_rng* R)
{
    float per = d4_rf(E + 0x354);
    const uint32_t start = d4_r32(E + 0x350);
    float at = d4_mul(d4_flt((int32_t)(d4_r32(E + 0x120) - start)), LT_TICK);
    if (at > per) {
        const float over = d4_sub(at, per), cycle = d4_add(per, lt_between(R, d4_rf(E + 0x220), d4_rf(E + 0x224)));
        per = lt_between(R, d4_rf(E + 0x218), d4_rf(E + 0x21C));
        lt_wf(E + 0x354, per);
        const float q = d4_mul(d4_rcp(cycle), over);
        float k = q;   /* rounded down */
        if (8388608.0f > d4_abs(q)) { const int32_t n = d4_int(q); k = d4_flt(n); if (k > q) k = d4_flt(n - 1); }
        const float skip = d4_mul(d4_add(k, 1.0f), cycle);
        lt_w32(E + 0x350, start + (uint32_t)lt_int(d4_fma(skip, 1440.0f, 0.5f)));
        at = d4_sub(over, skip);
    }
    return d4_mul(d4_rcp(per), at);
}

/* 0x8438 */
static int lt_run(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls; u128* const g = ctx->gpr;
    const uint32_t sp = g[1]._u32[0], ea = g[3]._u32[0], ba = g[8]._u32[0], va = g[9]._u32[0], oa = g[5]._u32[0];
    if (((sp | ea | ba | va) & 15) || sp >= SPU_LS_SIZE - 0x20 || sp < 0x2800 || ea >= SPU_LS_SIZE - 0x800 || ba >= SPU_LS_SIZE - 0x100 * LT_BOLT || va >= SPU_LS_SIZE) return 0;
    uint8_t* const E = ls + ea; uint8_t* const bolts = ls + ba;
    const uint32_t old = E[0x366], fresh = E[0x369];
    if (old + fresh > LT_MAXBOLTS) return 0;
    if (fresh && d4_r32(E + 0x1AC) == 2 && !d4_r16(E + 0x1C8)) return 0;
    uint32_t most = fresh * 22 + (fresh ? (LT_MAXBOLTS - old - fresh) * 8 : 0);   /* vertices */
    for (uint32_t i = 0; i < old; i++) most += bolts[i * LT_BOLT + 0x63] + 1u;
    most = most * 28 + 16;
    if ((uint64_t)va + most > SPU_LS_SIZE || !d4_apart(va, most, sp - 0x2800, 0x2820) || !d4_apart(va, most, ea, 0x370) || !d4_apart(va, most, ba, LT_MAXBOLTS * LT_BOLT)
        || !d4_apart(va, most, 0x4000, 0x7380) || !d4_apart(ba, LT_MAXBOLTS * LT_BOLT, sp - 0x2800, 0x2820) || !d4_apart(ba, LT_MAXBOLTS * LT_BOLT, ea, 0x370)
        || !d4_apart(ba, LT_MAXBOLTS * LT_BOLT, 0x4000, 0x7380) || !d4_apart(ea, 0x370, 0x4000, 0x7380)) return 0;
    if (__builtin_expect(!s_lt_ready, 0)) lt_init();

    d4_wq(ls + sp + 0x10, spu__vi(g[0]));   /* the caller's link slot */
    lt_rng R; memset(&R, 0, sizeof R);
    lt_seed(&R, d4_r32(E + 0x358), d4_r32(E + 0x35C), d4_r32(E + 0x350), d4_r32(E + 0x354));
    uint8_t ends[48]; memcpy(ends, E + 0x2E0, 48);
    if (!E[0x2A0]) {   /* the bolts do not wobble one by one: the emitter's own curve does, for all of them */
        __m128 a, b, ta, tb; lt_points(ends, &a, &b, &ta, &tb);
        lt_wobble2(E, d4_mul(d4_flt((int32_t)(d4_r32(E + 0x34C) - d4_r32(E + 0x120))), LT_TICK), E + 0x310, &ta, &tb);
        lt_w3(ends + 0x18, ta); lt_w3(ends + 0x24, tb);
    }
    lt_spawn(ls, E, bolts, ends, ls + (oa & SPU_LS_MASK & ~15u), g[6]._u32[0], g[7]._u32[0], &R);

    const int beat = d4_rf(E + 0x21C) > LT_1E4;
    const float phase = beat ? lt_flicker(E, &R) : 0.0f;
    memset(E + 0x33C, 0, 16);   /* sums */
    E[0x364] = E[0x365] = 0; E[0x367] = E[0x368] = 0;
    uint8_t* V = ls + va;
    uint32_t drawn = 0;
    __m128 lo = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)), hi = _mm_castsi128_ps(_mm_set1_epi32(-1));   /* as the job leaves them when nothing shows */
    int any = 0;
    const __m128i bq = spu__vi(g[8]);
    const uint32_t now = d4_r32(E + 0x120);
    for (uint32_t i = 0; i < E[0x366]; i++) {
        uint8_t* const B = bolts + i * LT_BOLT;
        B[0x67] = 0;
        if (!((int32_t)d4_r32(B + 0x44) > (int32_t)now)) continue;
        E[0x367]++;
        const uint32_t birth = d4_r32(B + 0x40);
        const float life = d4_mul(d4_flt((int32_t)(d4_r32(B + 0x44) - birth)), LT_TICK);
        const float t = beat ? phase : d4_mul(lt_rcp(life), d4_mul(d4_flt((int32_t)(now - birth)), LT_TICK));
        lt_path S; lt_path_of(E, B, ends, &S);
        float sx[LT_SEGS], sy[LT_SEGS], sz[LT_SEGS];
        lt_walk(E, B, S.branch, &R, sx, sy, sz);
        lt_box box;
        if (!lt_draw(ls, E, bolts, B, _mm_add_epi32(bq, _mm_set1_epi32((int)(i * LT_BOLT))), t, &S, &R, sx, sy, sz, V, &box, g[4]._u32[0])) continue;
        lo = any ? _mm_min_ps(lo, box.lo) : box.lo; hi = any ? _mm_max_ps(hi, box.hi) : box.hi; any = 1;
        if (B[0x63]) { const uint32_t v = B[0x63] + 1u; B[0x67] = (uint8_t)v; drawn += v; V += v * 28; }
    }
    d4_w16(E + 0x364, drawn);
    lt_w3(E + 0x324, lo); lt_w3(E + 0x330, hi);
    lt_rng_store(&R, ls);
    return 1;
}

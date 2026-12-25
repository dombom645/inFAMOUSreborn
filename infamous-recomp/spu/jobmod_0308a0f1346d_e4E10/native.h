/* native.h -- local (2026-12-24): the ocean surface of module 200, written by hand.
 * INJECT 0x000043B0 OCEAN_RUN
 *
 * Once per frame the job turns a 64 x 32 wave spectrum into a 64 x 64 normal map:
 *   1. every wave's phase moves on by its speed (50 sqrt(|k|)) and wraps at pi (0x4498 .. 0x44B8, 0x8C20),
 *   2. two inverse real 2D FFTs, 64 x 64: the slopes along z and along x (0x8670: columns radix 4 x 3, rows 4 x 4 x 2),
 *   3. slope -> normal, packed to two 16-bit values in the texture's swizzled order (0x4830 .. 0x4844).
 * The translated code did all of that one value at a time (~650 us). This does eight at a time in the same order of
 * operations -- one SPU float op per _mm256 op, under the SPU float mode (round toward zero, FTZ, DAZ) -- so the phases
 * and the texture come out bit-identical. The last texel and everything after it (transfers, the smaller mips) stay
 * with the translated code: it is entered with the loop's registers as they are before texel 4095.
 * The slope maps in the work area (r92 + 0 .. 0x7FFF) are scratch that nobody reads later: only that texel's are written.
 * OCEAN_NATIVE=0: off. */
#pragma once
#include <stdlib.h>
#include "../hand8.h"

typedef __m256 oc_v;
#define OC_ADD(a, b) _mm256_add_ps(a, b)
#define OC_SUB(a, b) _mm256_sub_ps(a, b)
#define OC_MUL(a, b) _mm256_mul_ps(a, b)
#define OC_FMA(a, b, c) _mm256_fmadd_ps(a, b, c)     /* a b + c */
#define OC_FMS(a, b, c) _mm256_fmsub_ps(a, b, c)     /* a b - c */
#define OC_FNMS(a, b, c) _mm256_fnmadd_ps(a, b, c)   /* c - a b */
#define OC_GT(a, b) _mm256_cmp_ps(a, b, _CMP_GT_OQ)
#define OC_SEL(a, b, m) _mm256_blendv_ps(a, b, m)    /* m ? b : a */

/* the transform's cosine tables as the job's makewt / makect compute them (32 and 16 values) */
static uint32_t s_oc_w[32] = { 0 }, s_oc_c[16] = { 0 };
static uint16_t s_oc_swz[4096]; static uint8_t s_oc_p64[64], s_oc_p32[32], s_oc_id[64]; static volatile int s_oc_state;   /* 0 not set up, 1 ready, -1 off */
#include "ocean_tab.h"
static __attribute__((noinline, cold)) void oc_init(void)
{
    const char* e = getenv("OCEAN_NATIVE");
    if (!s_h8_ready) h8_init();
    memcpy(s_oc_w, s_oc_w0, sizeof s_oc_w); memcpy(s_oc_c, s_oc_c0, sizeof s_oc_c);
    for (uint32_t i = 0; i < 4096; i++) { uint32_t x = 0, y = 0; for (int b = 0; b < 6; b++) { x |= (i >> (2 * b) & 1u) << b; y |= (i >> (2 * b + 1) & 1u) << b; } s_oc_swz[i] = (uint16_t)(y * 64 + x); }
    /* the bit-reversal swaps, played once on the identity: position -> where its value is */
    static const uint8_t r8[8] = { 0, 32, 16, 48, 8, 40, 24, 56 }, r4[4] = { 0, 16, 8, 24 };
    uint8_t p[64], q[32]; for (int i = 0; i < 64; i++) { p[i] = (uint8_t)i; s_oc_id[i] = (uint8_t)i; if (i < 32) q[i] = (uint8_t)i; }
    for (int k = 1; k < 8; k++) for (int j = 0; j < k; j++) { const int a = j + r8[k], b = k + r8[j]; const uint8_t t = p[a]; p[a] = p[b]; p[b] = t; }
    for (int k = 1; k < 4; k++) for (int j = 0; j < k; j++) for (int m = 0; m < 8; m += 4) { const int a = j + r4[k] + m, b = k + r4[j] + m; const uint8_t t = q[a]; q[a] = q[b]; q[b] = t; }
    memcpy(s_oc_p64, p, 64); memcpy(s_oc_p32, q, 32);
    __asm__ __volatile__("" ::: "memory");
    s_oc_state = e && *e == '0' ? -1 : 1;
}

/* ---- the three radix-4 steps (backward) ---- */
#define OC_X oc_v x0r = OC_ADD(*r0, *r1), x1r = OC_SUB(*r0, *r1), x2r = OC_ADD(*r2, *r3), x3r = OC_SUB(*r2, *r3), \
                  x0i = OC_ADD(*i0, *i1), x1i = OC_SUB(*i0, *i1), x2i = OC_ADD(*i2, *i3), x3i = OC_SUB(*i2, *i3)
#define OC_8 oc_v* r0, oc_v* i0, oc_v* r1, oc_v* i1, oc_v* r2, oc_v* i2, oc_v* r3, oc_v* i3
D4_INL void oc_step0(OC_8)   /* no twiddle */
{
    OC_X;
    *r0 = OC_ADD(x0r, x2r); *i0 = OC_ADD(x0i, x2i); *r2 = OC_SUB(x0r, x2r); *i2 = OC_SUB(x0i, x2i);
    *r1 = OC_ADD(x1r, x3i); *i1 = OC_SUB(x1i, x3r); *r3 = OC_SUB(x1r, x3i); *i3 = OC_ADD(x1i, x3r);
}
D4_INL void oc_step1(OC_8, const oc_v w)   /* by the eighth root */
{
    OC_X;
    const oc_v p = OC_ADD(x1r, x3i), q = OC_SUB(x1i, x3r), s = OC_SUB(x3i, x1r), t = OC_ADD(x1i, x3r);
    *r0 = OC_ADD(x0r, x2r); *i0 = OC_ADD(x0i, x2i); *r2 = OC_SUB(x0i, x2i); *i2 = OC_SUB(x2r, x0r);
    *r1 = OC_MUL(w, OC_ADD(p, q)); *i1 = OC_MUL(w, OC_SUB(q, p)); *r3 = OC_MUL(w, OC_ADD(s, t)); *i3 = OC_MUL(w, OC_SUB(s, t));
}
D4_INL void oc_step2(OC_8, const oc_v* w)   /* w1, w2, w3 (r, i) */
{
    OC_X;
    const oc_v a = OC_SUB(x0r, x2r), b = OC_SUB(x0i, x2i), c = OC_ADD(x1r, x3i), d = OC_SUB(x1i, x3r), e = OC_SUB(x1r, x3i), f = OC_ADD(x1i, x3r);
    *r0 = OC_ADD(x0r, x2r); *i0 = OC_ADD(x0i, x2i);
    *r2 = OC_FMA(w[3], a, OC_MUL(w[2], b)); *i2 = OC_FMS(w[3], b, OC_MUL(w[2], a));
    *r1 = OC_FMA(w[0], c, OC_MUL(w[1], d)); *i1 = OC_FMS(w[0], d, OC_MUL(w[1], c));
    *r3 = OC_FMA(w[4], e, OC_MUL(w[5], f)); *i3 = OC_FMS(w[4], f, OC_MUL(w[5], e));
}
/* n points (numbered through P), each of them nv vectors wide */
D4_INL void oc_fft(oc_v* re, oc_v* im, const uint8_t* P, const int n, const int nv, const float* W)
{
    int l = 1;
#define OC_AT(x) re + (size_t)P[x] * nv + v, im + (size_t)P[x] * nv + v
    for (; n > 2 * l; l *= 4) {
        const int m = 4 * l;
        for (int i = 0; i < l; i++) for (int v = 0; v < nv; v++) oc_step0(OC_AT(i), OC_AT(i + l), OC_AT(i + 2 * l), OC_AT(i + 3 * l));
        if (n > m) { const oc_v w = _mm256_set1_ps(W[2]); for (int i = m; i < m + l; i++) for (int v = 0; v < nv; v++) oc_step1(OC_AT(i), OC_AT(i + l), OC_AT(i + 2 * l), OC_AT(i + 3 * l), w); }
        int k1 = 1, ks = -1;
        for (int k = 2 * m; k <= n - m; k += m) {
            k1++; ks = -ks;
            const float w1r = W[2 * k1], w1i = W[2 * k1 + 1], w2r = W[k1 + ks], w2i = d4_mul((float)ks, W[k1]);
            const float w3i = _mm_cvtss_f32(_mm_fmsub_ss(_mm_set_ss(w2r), _mm_set_ss(d4_add(w1r, w1r)), _mm_set_ss(w1i))), w3r = d4_fma(w1i, d4_mul(w2r, -2.0f), w1r);
            const oc_v w[6] = { _mm256_set1_ps(w1r), _mm256_set1_ps(w1i), _mm256_set1_ps(w2r), _mm256_set1_ps(w2i), _mm256_set1_ps(w3r), _mm256_set1_ps(w3i) };
            for (int i = k; i < k + l; i++) for (int v = 0; v < nv; v++) oc_step2(OC_AT(i), OC_AT(i + l), OC_AT(i + 2 * l), OC_AT(i + 3 * l), w);
        }
    }
    if (n > l) for (int i = 0; i < l; i++) for (int v = 0; v < nv; v++) {
        oc_v* const r0 = re + (size_t)P[i] * nv + v, * const i0 = im + (size_t)P[i] * nv + v, * const r1 = re + (size_t)P[i + l] * nv + v, * const i1 = im + (size_t)P[i + l] * nv + v;
        const oc_v a = *r0, b = *r1, c = *i0, d = *i1; *r0 = OC_ADD(a, b); *r1 = OC_SUB(a, b); *i0 = OC_ADD(c, d); *i1 = OC_SUB(c, d);
    }
#undef OC_AT
}
/* the 64 rows (complex columns side by side): real-transform split, then the columns' transform */
static __attribute__((noinline)) void oc_columns(oc_v (*re)[4], oc_v (*im)[4], const float* W)
{
    for (int i = 1; i < 32; i++) {   /* only column 0 */
        float* const pr = (float*)re[i], * const pi = (float*)im[i], * const qr = (float*)re[64 - i], * const qi = (float*)im[64 - i];
        const float a = pr[0], b = qr[0], c = pi[0], d = qi[0];
        pr[0] = d4_add(a, b); qr[0] = d4_sub(a, b); pi[0] = d4_add(d, c); qi[0] = d4_sub(d, c);
    }
    oc_fft(&re[0][0], &im[0][0], s_oc_p64, 64, 4, W);
}
D4_INL void oc_t8(oc_v* v)   /* 8 x 8 transpose */
{
    h8_transpose(&v[0], &v[1], &v[2], &v[3]); h8_transpose(&v[4], &v[5], &v[6], &v[7]);
    for (int i = 0; i < 4; i++) { const oc_v a = v[i], b = v[i + 4]; v[i] = _mm256_permute2f128_ps(a, b, 0x20); v[i + 4] = _mm256_permute2f128_ps(a, b, 0x31); }
}
/* eight rows at once: re / im[c] = complex column c of rows r .. r + 7 */
D4_INL void oc_rows(oc_v (*sr)[4], oc_v (*si)[4], int r, oc_v* re, oc_v* im, const float* W, const float* C)
{
    for (int g = 0; g < 4; g++) {
        for (int i = 0; i < 8; i++) { const int p = s_oc_p64[r + i]; re[8 * g + i] = sr[p][g]; im[8 * g + i] = si[p][g]; }
        oc_t8(re + 8 * g); oc_t8(im + 8 * g);
    }
    const oc_v half = _mm256_set1_ps(0.5f);
    { const oc_v t = OC_MUL(OC_SUB(re[0], im[0]), half); im[0] = t; re[0] = OC_SUB(re[0], t); }
    for (int t = 0; t < 15; t++) {
        const int j = 15 - t, k = 17 + t; const oc_v kr = OC_SUB(half, _mm256_set1_ps(C[1 + t])), ki = _mm256_set1_ps(C[15 - t]);
        const oc_v xr = OC_SUB(re[j], re[k]), xi = OC_ADD(im[j], im[k]), yr = OC_FMA(kr, xr, OC_MUL(ki, xi)), yi = OC_FMS(kr, xi, OC_MUL(ki, xr));
        re[j] = OC_SUB(re[j], yr); im[j] = OC_SUB(im[j], yi); re[k] = OC_ADD(re[k], yr); im[k] = OC_SUB(im[k], yi);
    }
    oc_fft(re, im, s_oc_p32, 32, 1, W);
}

/* x in (-pi .. pi], as 0x8C20 (and its remainder, 0x8B80) does it */
D4_INL oc_v oc_wrap(oc_v x, const oc_v pi, const oc_v mpi, const oc_v tau, const oc_v est, const oc_v corr)
{
    const oc_v far_ = _mm256_or_ps(OC_GT(mpi, x), OC_GT(x, pi));
    if (!_mm256_movemask_ps(far_)) return x;
    const oc_v sg = _mm256_castsi256_ps(H8_I(0x80000000u)), y = OC_ADD(x, pi), q0 = OC_MUL(y, est), q = OC_FMA(corr, q0, q0);
    const oc_v ay = _mm256_andnot_ps(sg, y), aq = _mm256_andnot_ps(sg, q); const __m256i n = h8_int(aq);
    const oc_v f0 = _mm256_cvtepi32_ps(n), f1 = _mm256_cvtepi32_ps(_mm256_add_epi32(n, H8_I(1))), fm = _mm256_cvtepi32_ps(_mm256_sub_epi32(n, H8_I(1)));
    const oc_v two = OC_ADD(ay, ay), lo = OC_FNMS(f0, tau, two), hi = OC_FNMS(f1, tau, two);
    const oc_v c = OC_SEL(f1, OC_SEL(f0, fm, OC_GT(ay, lo)), OC_GT(ay, hi)), sc = _mm256_or_ps(_mm256_andnot_ps(sg, c), _mm256_and_ps(sg, q));
    const oc_v ok = _mm256_castsi256_ps(_mm256_cmpgt_epi32(H8_I(0x49800000), _mm256_castps_si256(aq)));
    oc_v m = _mm256_and_ps(OC_FNMS(sc, tau, y), ok);
    m = OC_SEL(m, OC_ADD(m, tau), OC_GT(_mm256_setzero_ps(), m));
    return OC_SEL(x, OC_SUB(m, pi), far_);
}
D4_INL oc_v oc_sqrt(oc_v x)   /* 0 for a denormal or 0 */
{
    const oc_v e = h8_rsqrt_est(x), half = _mm256_set1_ps(0.5f), one = _mm256_set1_ps(1.0f);
    const oc_v r = OC_MUL(OC_FMA(OC_FNMS(x, OC_MUL(e, e), one), OC_MUL(e, half), e), x);
    return _mm256_and_ps(r, OC_GT(x, _mm256_castsi256_ps(H8_I(0x00800000))));
}
D4_INL oc_v oc_k(uint32_t bits) { return _mm256_set1_ps(d4_opaque(d4_f(bits))); }   /* a constant the compiler may not fold with */

typedef struct { oc_v zr[64][4], zi[64][4], xr[64][4], xi[64][4]; uint32_t tex[4096] __attribute__((aligned(32))); } oc_work;
/* the waves: move the phases on, spectrum of both slopes */
static __attribute__((noinline)) void oc_waves(uint8_t* wave, oc_work* o)
{
    const oc_v dt = _mm256_set1_ps(d4_rf(wave + 0x4004)), sg = _mm256_castsi256_ps(H8_I(0x80000000u));
    const oc_v pi = oc_k(0x40490FDAu), mpi = oc_k(0xC0490FDAu), tau = oc_k(0x40C90FDAu), est = _mm256_set1_ps(d4_rcp_est(d4_opaque(d4_f(0x40C90FDAu))));
    const oc_v corr = OC_FNMS(tau, est, oc_k(0x3F800001u)), step = oc_k(0x3BCDE32Cu), half = oc_k(0x3F000000u), one = oc_k(0x3F800000u), speed = oc_k(0x42480000u);
    const oc_v tpi = oc_k(0x3F22F983u), p1 = oc_k(0x3FC90FD9u), p2 = oc_k(0x33A22168u);
    const oc_v c3 = oc_k(0xBAB24992u), c2 = oc_k(0x3D2AA035u), c1 = oc_k(0xBEFFFFDFu), s3 = oc_k(0xB94C8C6Du), s2 = oc_k(0x3C088342u), s1 = oc_k(0xBE2AAAA1u);
    oc_v kx[4], kx2[4];
    for (int g = 0; g < 4; g++) { kx[g] = OC_MUL(_mm256_cvtepi32_ps(_mm256_add_epi32(_mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7), H8_I(8 * g))), step); kx2[g] = OC_MUL(kx[g], kx[g]); }
    for (int k = 0; k < 64; k++) {
        const oc_v kz = OC_MUL(_mm256_cvtepi32_ps(H8_I(k > 31 ? k - 64 : k)), step);
        const oc_v sign = _mm256_xor_ps(half, _mm256_castsi256_ps(k & 1 ? _mm256_setr_epi32(0, (int)0x80000000u, 0, (int)0x80000000u, 0, (int)0x80000000u, 0, (int)0x80000000u)
                                                                         : _mm256_setr_epi32((int)0x80000000u, 0, (int)0x80000000u, 0, (int)0x80000000u, 0, (int)0x80000000u, 0)));
        for (int g = 0; g < 4; g++) {
            uint8_t* const pp = wave + 128 * k + 32 * g;
            const oc_v ph = h8_finq(h8_rq2(pp, pp + 16)), amp = h8_finq(h8_rq2(pp + 0x2000, pp + 0x2010));
            const oc_v len = oc_sqrt(OC_FMA(kz, kz, kx2[g]));
            const oc_v x = oc_wrap(OC_FMA(dt, OC_MUL(OC_MUL(oc_sqrt(len), speed), sign), ph), pi, mpi, tau, est, corr);
            h8_wq2(pp, pp + 16, _mm256_castps_si256(x));
            const oc_v t = OC_MUL(x, tpi); const __m256i q = _mm256_cvttps_epi32(OC_ADD(t, _mm256_or_ps(half, _mm256_and_ps(sg, t))));
            const oc_v f = _mm256_cvtepi32_ps(q), r = OC_FNMS(f, p2, OC_FNMS(f, p1, x)), r2 = OC_MUL(r, r);
            const oc_v cs = OC_FMA(OC_FMA(OC_FMA(r2, c3, c2), r2, c1), r2, one), sn = OC_FMA(OC_FMA(OC_FMA(r2, s3, s2), r2, s1), OC_MUL(r2, r), r);
            const oc_v odd = _mm256_castsi256_ps(_mm256_slli_epi32(q, 31));
            const oc_v s = _mm256_xor_ps(OC_SEL(sn, cs, odd), _mm256_and_ps(sg, _mm256_castsi256_ps(_mm256_slli_epi32(q, 30))));
            const oc_v c = _mm256_xor_ps(OC_SEL(cs, sn, odd), _mm256_and_ps(sg, _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_add_epi32(q, H8_I(1)), 30))));
            const oc_v as = OC_MUL(amp, s), ac = _mm256_xor_ps(OC_MUL(amp, c), sg);
            o->zr[k][g] = OC_MUL(as, kz); o->zi[k][g] = OC_MUL(kz, ac); o->xr[k][g] = OC_MUL(as, kx[g]); o->xi[k][g] = OC_MUL(kx[g], ac);
        }
    }
}
D4_INL void oc_normals(const oc_v z, const oc_v x, uint32_t* out)
{
    const oc_v one = _mm256_set1_ps(1.0f), sg = _mm256_castsi256_ps(H8_I(0x80000000u)), a = _mm256_set1_ps(32767.0f), b = _mm256_set1_ps(32768.0f);
    const oc_v len = oc_sqrt(OC_FMA(x, x, OC_FMA(z, z, one))), e = h8_rcp_est(len), inv = OC_FMA(OC_FNMS(e, len, one), e, e);
    const __m256i u = _mm256_cvttps_epi32(OC_FMA(OC_MUL(inv, _mm256_xor_ps(x, sg)), a, b)), v = _mm256_cvttps_epi32(OC_FMA(OC_MUL(inv, _mm256_xor_ps(z, sg)), a, b));
    const __m256i p = _mm256_or_si256(_mm256_slli_epi32(u, 16), _mm256_and_si256(v, H8_I(0xFFFF)));
    _mm256_store_si256((__m256i*)out, _mm256_shuffle_epi8(p, H8_BSWAP));
}
/* 0 = not one for us (nothing changed) */
static __attribute__((noinline)) int oc_run(spu_context* ctx)
{
    if (__builtin_expect(g_lab_sw & 8, 0)) return 0;   /* LIVE_AB */
    if (__builtin_expect(s_oc_state <= 0, 0)) { if (s_oc_state < 0) return 0; oc_init(); if (s_oc_state < 0) return 0; }
    uint8_t *const ls = ctx->ls, *const spu_rc_ls = ls;
    const uint32_t in = ctx->gpr[3]._u32[0], par = ctx->gpr[4]._u32[0], w = ctx->gpr[5]._u32[0], sp = ctx->gpr[1]._u32[0];
    if (((w | in | sp) & 15u) || sp < 0x1000u || sp > SPU_LS_SIZE - 32u || (par & 3u) || w > SPU_LS_SIZE - 0xE000u || in > SPU_LS_SIZE - 0x4010u || par > SPU_LS_SIZE - 16u) return 0;
    const uint32_t tag = d4_r32(ls + par), out = d4_r32(ls + par + 4);
    if ((out & 15u) || out > SPU_LS_SIZE - 0x8000u || (out < w + 0xE000u && w < out + 0x8000u) || (in < w + 0xE000u && w < in + 0x4010u) || (in < out + 0x8000u && out < in + 0x4010u)) return 0;
    static SPU_THREAD_LOCAL oc_work* t_o; oc_work* o = t_o; if (!o) { o = t_o = (oc_work*)_mm_malloc(sizeof *o, 64); if (!o) return 0; }
    const float *W = (const float*)s_oc_w, *C = (const float*)s_oc_c; __asm__("" : "+r"(W), "+r"(C));
    oc_waves(ls + in, o);
    oc_columns(o->zr, o->zi, W); oc_columns(o->xr, o->xi, W);
    float last[2] = { 0, 0 };
    for (int r = 0; r < 64; r += 8) {
        oc_v zr[32], zi[32], xr[32], xi[32];
        oc_rows(o->zr, o->zi, r, zr, zi, W, C); oc_rows(o->xr, o->xi, r, xr, xi, W, C);
        for (int c = 0; c < 32; c++) { const int p = s_oc_p32[c]; oc_normals(zr[p], xr[p], o->tex + (2 * c) * 64 + r); oc_normals(zi[p], xi[p], o->tex + (2 * c + 1) * 64 + r); }
        if (r == 56) { last[0] = ((const float*)&zi[s_oc_p32[31]])[7]; last[1] = ((const float*)&xi[s_oc_p32[31]])[7]; }
    }
    uint32_t *d0 = (uint32_t*)(ls + w + 0x82E8u), *d1 = (uint32_t*)(ls + out);
    for (uint32_t i = 0; i < 4096; i += 4) {
        const __m128i v = _mm_setr_epi32((int)o->tex[s_oc_swz[i]], (int)o->tex[s_oc_swz[i + 1]], (int)o->tex[s_oc_swz[i + 2]], (int)o->tex[s_oc_swz[i + 3]]);
        _mm_storeu_si128((__m128i*)(d0 + i), v); _mm_storeu_si128((__m128i*)(d1 + i), v);
    }
    /* as the translated loop finds things at its last texel (63, 63) */
#define OC_W(a, v) do { const uint32_t x_ = __builtin_bswap32(v); memcpy(ls + (a), &x_, 4); } while (0)
    OC_W(w + 0x8000u + 63 * 4, w + 63 * 256); OC_W(w + 0x8100u + 63 * 4, w + 0x4000u + 63 * 256);
    OC_W(w + 63 * 256 + 63 * 4, d4_u(last[0])); OC_W(w + 0x4000u + 63 * 256 + 63 * 4, d4_u(last[1]));
#undef OC_W
    /* the function's prologue: link, r80 .. r95, the frame */
    spu_ls_write128(ctx, sp + 0x10, ctx->gpr[0]);
    for (uint32_t i = 0; i < 16; i++) spu_ls_write128(ctx, sp - 0x10 * (i + 1), ctx->gpr[80 + i]);
    spu_ls_write128(ctx, sp - 0x120, ctx->gpr[1]); ctx->gpr[1] = spu_ai(ctx->gpr[1], -288);
    ctx->gpr[92] = ctx->gpr[5]; ctx->gpr[94] = ctx->gpr[3]; ctx->gpr[95] = ctx->gpr[4];
    ctx->gpr[90] = spu_make_preferred_u32(tag); ctx->gpr[93] = spu_make_preferred_u32(out); ctx->gpr[91] = ctx->gpr[93];
    ctx->gpr[87] = spu_ls_read128(ctx, in + 0x4000u); ctx->gpr[80] = ctx->gpr[87];
    ctx->gpr[20] = spu_make_preferred_u32(4095); ctx->gpr[21] = spu_make_preferred_u32(w + 0x82E8u + 4095 * 4); ctx->gpr[22] = spu_make_preferred_u32(out + 4095 * 4);
    ctx->gpr[23] = spu_make_preferred_u32(63); ctx->gpr[24] = spu_make_preferred_u32(out + 0x3F00u); ctx->gpr[25] = spu_make_preferred_u32(4096 - 64);
    return 1;
}
#define OCEAN_RUN(ctx) do { if (oc_run(ctx)) { (ctx)->pc = 0x4830; SPU_XFER(ctx, jobmod_0308a0f1346d_e4E10_rc_spu_func_00004830); } } while (0)


/* local (2026-12-24): the last step of the MP3 decoder (0xCAF8), written by hand.
 *
 * For each of a frame's 18 time slots and each channel: a 32-point cosine transform (0xC550) of the slot's 32 subbands
 * into the channel's ring of 16 rows, then 32 samples out, each the dot product of a row with a stretch of the window
 * (0xE100). Both channels always stand at the same place of their rings, so they run here side by side, one in each half
 * of a 256-bit register, in the original's order of operations: bit-identical.
 *
 *   st: +0 rings (channel c: +0x1200 + 0x900 c, two halves of 0x480; the ring position at +0x2600)   +4 tables
 *   tables: +64 window   +0x880 the transform's factors
 * Unusual layouts (unaligned, overlapping) go to the original code. SPU_NATIVE_OFF=4437_synth: off. */
#pragma once
#include "../hand8.h"

typedef __m256 sy_v;
#define SY_ADD(a, b) _mm256_add_ps(a, b)
#define SY_SUB(a, b) _mm256_sub_ps(a, b)
#define SY_MUL(a, b) _mm256_mul_ps(a, b)
#define SY_REV(a) _mm256_permute_ps(a, 0x1B)
#define SY_AT(a, i) _mm256_permute_ps(a, (i) * 0x55)
D4_INL sy_v sy_both(const uint8_t* p) { return h8_finq(_mm256_shuffle_epi8(_mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)p)), H8_BSWAP)); }
D4_INL sy_v sy_pair(const uint8_t* a, const uint8_t* b) { return h8_finq(h8_rq2(a, b)); }
/* one word of each channel */
D4_INL void sy_out(uint8_t* a, uint8_t* b, sy_v v)
{
    const __m256i x = _mm256_shuffle_epi8(_mm256_castps_si256(v), H8_BSWAP);
    const uint32_t p = (uint32_t)_mm_cvtsi128_si32(_mm256_castsi256_si128(x)), q = (uint32_t)_mm_cvtsi128_si32(_mm256_extracti128_si256(x, 1));
    memcpy(a, &p, 4); memcpy(b, &q, 4);
}
/* x + reversed x and x - reversed x: (+0 +1 -2 -3), as shuffled by the original's insert-double mask, and (+0 +1 -1 -0) */
D4_INL sy_v sy_fold_a(sy_v x) { const sy_v r = SY_REV(x); return _mm256_blend_ps(SY_ADD(x, r), SY_SUB(x, r), 0xCC); }
D4_INL sy_v sy_fold_b(sy_v x) { const sy_v r = SY_REV(x); return _mm256_shuffle_ps(SY_ADD(x, r), SY_SUB(x, r), 0x14); }
D4_INL sy_v sy_fold_2(sy_v x)   /* (x0 + x1, x0 - x1, x3 + x2, x3 - x2) */
{
    const sy_v q = _mm256_permute_ps(x, 0x95), p = SY_ADD(x, q), m = SY_SUB(x, q);
    return _mm256_permute_ps(_mm256_shuffle_ps(p, m, 0xCC), 0xD8);
}
/* 0xC550: 32 subbands of both channels -> 17 words of ring half a, 16 of ring half b (64 bytes apart) */
D4_INL void sy_dct(const uint8_t* const in[2], uint8_t* const a[2], uint8_t* const b[2], const sy_v* k)
{
    sy_v x[8]; for (int i = 0; i < 8; i++) x[i] = sy_pair(in[0] + 16 * i, in[1] + 16 * i);
    const sy_v p0 = SY_ADD(x[0], SY_REV(x[7])), p1 = SY_ADD(x[1], SY_REV(x[6])), p2 = SY_ADD(x[2], SY_REV(x[5])), p3 = SY_ADD(x[3], SY_REV(x[4]));
    const sy_v m0 = SY_MUL(SY_SUB(SY_REV(x[0]), x[7]), k[3]), m1 = SY_MUL(SY_SUB(SY_REV(x[1]), x[6]), k[2]);
    const sy_v m2 = SY_MUL(SY_SUB(SY_REV(x[2]), x[5]), k[1]), m3 = SY_MUL(SY_SUB(SY_REV(x[3]), x[4]), k[0]);
    const sy_v q0 = SY_ADD(p0, SY_REV(p3)), q1 = SY_ADD(p1, SY_REV(p2)), q2 = SY_ADD(m3, SY_REV(m0)), q3 = SY_ADD(m2, SY_REV(m1));
    const sy_v r0 = SY_MUL(SY_SUB(SY_REV(p0), p3), k[5]), r1 = SY_MUL(SY_SUB(SY_REV(p1), p2), k[4]);
    const sy_v r2 = SY_MUL(SY_SUB(m0, SY_REV(m3)), k[5]), r3 = SY_MUL(SY_SUB(m1, SY_REV(m2)), k[4]);
    const sy_v t0 = SY_ADD(q0, SY_REV(q1)), t1 = SY_MUL(SY_SUB(SY_REV(q0), q1), k[6]), t2 = SY_ADD(r1, SY_REV(r0)), t3 = SY_MUL(SY_SUB(r0, SY_REV(r1)), k[6]);
    const sy_v t4 = SY_ADD(q2, SY_REV(q3)), t5 = SY_MUL(SY_SUB(SY_REV(q2), q3), k[6]), t6 = SY_ADD(r3, SY_REV(r2)), t7 = SY_MUL(SY_SUB(r2, SY_REV(r3)), k[6]);
#define SY_END(f, t) SY_MUL(sy_fold_2(SY_MUL(f(t), k[7])), k[8])
    const sy_v A = SY_END(sy_fold_a, t7), B = SY_END(sy_fold_a, t3), C = SY_END(sy_fold_a, t5), D = SY_END(sy_fold_b, t6);
    const sy_v E = SY_END(sy_fold_b, t4), F = SY_END(sy_fold_b, t2), G = SY_END(sy_fold_a, t1), H = SY_END(sy_fold_b, t0);
#undef SY_END
#define SY_L(v) v##1 = SY_AT(v, 1), v##2 = SY_AT(v, 2), v##3 = SY_AT(v, 3)
    const sy_v SY_L(A), SY_L(B), SY_L(C), SY_L(D), SY_L(E), SY_L(F), SY_L(G), SY_L(H);
#undef SY_L
    const sy_v a23 = SY_ADD(A2, A3), b23 = SY_ADD(B2, B3), c23 = SY_ADD(C2, C3), d23 = SY_ADD(D2, D3), e23 = SY_ADD(E2, E3), f23 = SY_ADD(F2, F3), g23 = SY_ADD(G2, G3);
    const sy_v a0 = SY_ADD(A, a23), a1 = SY_ADD(a23, A1), b0 = SY_ADD(B, b23), b1 = SY_ADD(b23, B1), c0 = SY_ADD(C, c23), c1 = SY_ADD(c23, C1);
    const sy_v ad = SY_ADD(a0, d23), da = SY_ADD(d23, a1), d1 = SY_ADD(a1, D1), d0 = SY_ADD(D, a0);
#define SY_A(o, v) sy_out(a[0] + (o), a[1] + (o), v)
#define SY_B(o, v) sy_out(b[0] + (o), b[1] + (o), v)
    SY_A(0x000, H1); SY_A(0x040, SY_ADD(d1, E1)); SY_A(0x080, SY_ADD(b1, F1)); SY_A(0x0C0, SY_ADD(d1, c1));
    SY_A(0x100, SY_ADD(g23, G1)); SY_A(0x140, SY_ADD(da, c1)); SY_A(0x180, SY_ADD(f23, b1)); SY_A(0x1C0, SY_ADD(da, e23));
    SY_A(0x200, SY_ADD(H2, H3)); SY_A(0x240, SY_ADD(ad, e23)); SY_A(0x280, SY_ADD(b0, f23)); SY_A(0x2C0, SY_ADD(ad, c0));
    SY_A(0x300, SY_ADD(G, g23)); SY_A(0x340, SY_ADD(d0, c0)); SY_A(0x380, SY_ADD(F, b0)); SY_A(0x3C0, SY_ADD(d0, E)); SY_A(0x400, H);
    const sy_v a13 = SY_ADD(A1, A3), b13 = SY_ADD(B1, B3), c13 = SY_ADD(C1, C3), a3d3 = SY_ADD(D3, A3), a13d3 = SY_ADD(a13, D3), a13d1 = SY_ADD(D1, a13);
    SY_B(0x000, H1); SY_B(0x040, SY_ADD(a13d1, E1)); SY_B(0x080, SY_ADD(F1, b13)); SY_B(0x0C0, SY_ADD(a13d1, c13));
    SY_B(0x100, SY_ADD(G1, G3)); SY_B(0x140, SY_ADD(a13d3, c13)); SY_B(0x180, SY_ADD(b13, F3)); SY_B(0x1C0, SY_ADD(a13d3, E3));
    SY_B(0x200, H3); SY_B(0x240, SY_ADD(a3d3, E3)); SY_B(0x280, SY_ADD(F3, B3)); SY_B(0x2C0, SY_ADD(a3d3, C3));
    SY_B(0x300, G3); SY_B(0x340, SY_ADD(C3, A3)); SY_B(0x380, B3); SY_B(0x3C0, A3);
#undef SY_A
#undef SY_B
}
/* 0xE100: ring half r (16 rows of 16) x window -> 32 samples per channel; at = position in the ring */
D4_INL void sy_window(const uint8_t* const r[2], const uint8_t* win, uint32_t at, uint8_t* const out[2])
{
    const uint8_t* w = win + 64 - 4 * (size_t)at; const sy_v alt = _mm256_castsi256_ps(_mm256_set1_epi64x((long long)0x8000000000000000ull));
    sy_v t[4], s16;
#define SY_ROW(i, j) sy_pair(r[0] + 64 * (i) + 16 * (j), r[1] + 64 * (i) + 16 * (j))
#define SY_SUM(t) _mm256_hadd_ps(_mm256_hadd_ps((t)[0], (t)[1]), _mm256_hadd_ps((t)[2], (t)[3]))   /* four rows: (0 + 1) + (2 + 3) of each */
    for (int i = 0; i < 16; i++) {
        const uint8_t* q = w + 128 * i;
        sy_v s = SY_MUL(_mm256_xor_ps(SY_ROW(i, 0), alt), sy_both(q));
        for (int j = 1; j < 4; j++) s = _mm256_fmadd_ps(_mm256_xor_ps(SY_ROW(i, j), alt), sy_both(q + 16 * j), s);
        t[i & 3] = s;
        if ((i & 3) == 3) { const sy_v v = SY_SUM(t); h8_wq2(out[0] + 4 * (i - 3), out[1] + 4 * (i - 3), _mm256_castps_si256(v)); }
    }
    {   const uint8_t* q = w + 128 * 16;
        const sy_v x = _mm256_shuffle_ps(SY_ROW(16, 0), SY_ROW(16, 1), 0x88), y = _mm256_shuffle_ps(SY_ROW(16, 2), SY_ROW(16, 3), 0x88);
        const sy_v u = _mm256_shuffle_ps(sy_both(q), sy_both(q + 16), 0x88), v = _mm256_shuffle_ps(sy_both(q + 32), sy_both(q + 48), 0x88);
        s16 = _mm256_fmadd_ps(y, v, SY_MUL(x, u)); }
    t[0] = s16;
    w += 128 * 15 + 8 * (size_t)at;
    for (int i = 15; i >= 1; i--, w -= 128) {
        sy_v s = _mm256_setzero_ps();
        for (int j = 0; j < 4; j++) s = _mm256_fnmadd_ps(SY_REV(sy_both(w - 16 * (j + 1))), SY_ROW(i, j), s);
        const int n = 16 - i; t[n & 3] = s;
        if ((n & 3) == 3) { const sy_v v = SY_SUM(t); h8_wq2(out[0] + 64 + 4 * (n - 3), out[1] + 64 + 4 * (n - 3), _mm256_castps_si256(v)); }
    }
#undef SY_ROW
#undef SY_SUM
}
D4_INL int sy_apart(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) { return a + an <= b || b + bn <= a; }
void jobmod_44377568bd76_e0080_rc_spu_func_0000CAF8(spu_context* ctx);
static __attribute__((noinline)) int sy_run(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t st = ctx->gpr[3]._u32[0], outs = ctx->gpr[4]._u32[0], ins = ctx->gpr[5]._u32[0], nch = ctx->gpr[6]._u32[0], sp = ctx->gpr[1]._u32[0];
    if (nch - 1 > 1 || ((st | outs | ins) & 3u) || (sp & 15u) || sp > SPU_LS_SIZE - 32u || st > SPU_LS_SIZE - 16u || outs > SPU_LS_SIZE - 16u || ins > SPU_LS_SIZE - 16u) return 0;
    const uint32_t ring = d4_r32(ls + st), tab = d4_r32(ls + st + 4);
    uint32_t in[2], out[2]; for (int c = 0; c < 2; c++) { const uint32_t k = nch == 2 ? 4u * (uint32_t)c : 0; in[c] = d4_r32(ls + ins + k); out[c] = d4_r32(ls + outs + k); }
    if (((ring | tab | in[0] | in[1] | out[0] | out[1]) & 15u) || ring > SPU_LS_SIZE - 0x2610u || tab > SPU_LS_SIZE - 0x1000u) return 0;
    for (int c = 0; c < 2; c++) {
        if (in[c] > SPU_LS_SIZE - 0x900u || out[c] > SPU_LS_SIZE - 0x900u) return 0;
        const uint32_t o = out[c];
        if (!sy_apart(o, 0x900, ring, 0x2610) || !sy_apart(o, 0x900, tab, 0x1000) || !sy_apart(o, 0x900, st, 16) || !sy_apart(o, 0x900, outs, 16) || !sy_apart(o, 0x900, ins, 16)) return 0;
        for (int d = 0; d < 2; d++) if (!(in[d] == o && (c == d || nch == 1)) && !sy_apart(o, 0x900, in[d], 0x900)) return 0;
        if (nch == 2 && !sy_apart(out[0], 0x900, out[1], 0x900)) return 0;
        if (!sy_apart(ring, 0x2610, in[c], 0x900)) return 0;
    }
    if (!sy_apart(ring, 0x2610, tab, 0x1000) || !sy_apart(ring, 0x2610, st, 16) || !sy_apart(ring, 0x2610, outs, 16) || !sy_apart(ring, 0x2610, ins, 16)) return 0;
    const sy_v one = _mm256_set1_ps(1.0f), f = sy_both(ls + tab + 0x8F0);
    sy_v k[9]; for (int i = 0; i < 7; i++) k[i] = sy_both(ls + tab + 0x880 + 16 * i);
    k[7] = _mm256_blend_ps(one, _mm256_permute_ps(f, 0x10), 0xCC); k[8] = _mm256_blend_ps(one, SY_AT(f, 2), 0xAA);   /* (1, 1, f1, f0) and (1, f2, 1, f2) */
    const uint32_t c1 = nch == 2 ? 0x900u : 0; uint32_t pos = d4_r32(ls + ring + 0x2600);
    for (uint32_t j = 0; j < 18; j++) {
        pos = (pos - 1) & 15u; const uint32_t odd = pos & 1u, at = pos + (odd ^ 1u);
        uint8_t* const ch[2] = { ls + ring + 0x1200, ls + ring + 0x1200 + c1 };
        const uint32_t oa = 4 * (odd * 288 + ((odd + pos) & 15u)), half = (odd ^ 1u) * 0x480u;
        const uint8_t* const x[2] = { ls + in[0] + 128 * j, ls + in[1] + 128 * j };
        uint8_t* const a[2] = { ch[0] + oa, ch[1] + oa }; uint8_t* const b[2] = { ch[0] + half + 4 * at, ch[1] + half + 4 * at };
        uint8_t* const o[2] = { ls + out[0] + 128 * j, ls + out[1] + 128 * j }; const uint8_t* const r[2] = { ch[0] + half, ch[1] + half };
        sy_dct(x, a, b, k);
        sy_window(r, ls + tab, at, o);
    }
#define SY_W(a, v) do { const uint32_t x_ = __builtin_bswap32(v); memcpy(ls + (a), &x_, 4); } while (0)
    SY_W(ring + 0x2600, pos); for (uint32_t c = 0; c < nch; c++) SY_W(outs + 4 * c, out[c] + 18 * 128);
#undef SY_W
    for (int i = 0; i < 4; i++) { const uint32_t x = __builtin_bswap32(ctx->gpr[0]._u32[i]); memcpy(ls + sp + 0x10 + 4 * i, &x, 4); }   /* the link, in the caller's frame */
    return 1;
}
static void nat_4437_synth(spu_context* ctx)
{
    s_spu_nat_void = 1;   /* no result */
    if (__builtin_expect(sy_run(ctx), 1)) return;
    const uint32_t ret = ctx->gpr[0]._u32[0]; const int b = s_spu_nat_busy;   /* the original, as a nested call */
    s_spu_nat_busy = 1; ctx->host_depth++; jobmod_44377568bd76_e0080_rc_spu_func_0000CAF8(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; s_spu_nat_busy = b;
}

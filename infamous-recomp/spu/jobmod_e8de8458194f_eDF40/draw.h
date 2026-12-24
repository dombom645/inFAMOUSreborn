/* local: the two procedures every draw of w6's command writer goes through (jobmod_e8de8458194f, image 220), by hand.
 *
 *   0xB2C8  one draw: the matrix and the light directions when they changed, then the state and index commands
 *   0x5348  the attribute table of an object: ten words for each of its entries
 *
 * Commands are written straight into the buffer (descriptor: word 1 end, word 2 put). When it is short, 0x10A18 makes
 * room or says no, and then the block is left out. The generated twins (natp_*) take calls of an unusual shape. */
#pragma once
#include "../hand8.h"

/* room for `bytes` at put: the address, or 0 when the flush says no */
static __attribute__((noinline, cold)) uint32_t e8_flush(spu_context* ctx, u128 vB, u128 vsp, uint32_t bytes, uint32_t ret)
{
    ctx->gpr[0] = spu_link(ret); ctx->gpr[1] = vsp; ctx->gpr[3] = vB; ctx->gpr[4] = spu_il((int32_t)(bytes >> 2));
    s_spu_ext_args = 2; s_spu_ext_frame = 400;
    spu_native_ext_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00010A18, 0x10A18, ret);
    s_spu_ext_args = 8; s_spu_ext_frame = 0;
    return ctx->gpr[3]._u32[0] & 0xFF ? 0 : d4_r32(ctx->ls + E8_Q(vB._u32[0]) + 8);
}
D4_INL uint32_t e8_space(spu_context* ctx, u128 vB, u128 vsp, uint32_t bytes, uint32_t ret)
{
    const uint8_t* b = ctx->ls + E8_Q(vB._u32[0]);
    const uint32_t P = d4_r32(b + 8);
    return __builtin_expect(P + bytes <= d4_r32(b + 4), 1) ? P : e8_flush(ctx, vB, vsp, bytes, ret);
}
D4_INL void e8_w32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
/* a constant block of n rows for register `reg` */
D4_INL void e8_rows(uint8_t* ls, uint32_t qb, uint32_t P, uint32_t reg, const __m128* r, const int n)
{
    uint8_t* p = ls + (P & SPU_LS_MASK & ~3u);
    e8_w32(p, (uint32_t)(n * 16 + 4) << 16 | 0x1EFCu); e8_w32(p + 4, reg);
    for (int i = 0; i < n; i++) d4_wq(p + 8 + i * 16, _mm_castps_si128(r[i]));
    e8_w32(ls + qb + 8, P + 8u + (uint32_t)n * 16u);
}
D4_INL __m128 e8_fq(const uint8_t* p) { return d4_finq(d4_rq(p)); }
D4_INL __m128 e8_sp(__m128 v, const int i) { return i == 0 ? _mm_shuffle_ps(v, v, 0) : i == 1 ? _mm_shuffle_ps(v, v, 0x55) : i == 2 ? _mm_shuffle_ps(v, v, 0xAA) : _mm_shuffle_ps(v, v, 0xFF); }
D4_INL __m128 e8_yzx(__m128 v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1)); }
D4_INL __m128 e8_cross(__m128 a, __m128 b) { return e8_yzx(_mm_fnmadd_ps(b, e8_yzx(a), _mm_mul_ps(a, e8_yzx(b)))); }
D4_INL __m128 e8_xyz(__m128 v, const float w) { return _mm_blend_ps(v, _mm_set1_ps(w), 8); }
D4_INL __m128 e8_mix3(const __m128* c, __m128 v) { return _mm_fmadd_ps(c[2], e8_sp(v, 2), _mm_fmadd_ps(c[1], e8_sp(v, 1), _mm_mul_ps(c[0], e8_sp(v, 0)))); }
D4_INL __m128 e8_mix4(const __m128* c, __m128 v) { return _mm_fmadd_ps(c[3], e8_sp(v, 3), e8_mix3(c, v)); }
D4_INL float e8_rcp(float x)
{
    const uint32_t b = d4_u(x), e = b >> 23 & 0xFFu;
    if (__builtin_expect(e - 1 > 238, 0)) return d4_rcp(x);
    const uint32_t i = b >> 18 & 31;
    const float f = d4_fnms(s_h8.rcp1[i], d4_mul(d4_flt((int32_t)(b & 0x7FFFFu)), 1.0f / 524288.0f), s_h8.rcp0[i]);
    const float r = d4_f((d4_u(f) + ((127u - e) << 23)) | (b & 0x80000000u));
    return d4_fma(d4_fnms(r, x, 1.0f), r, r);
}

/* xyz of the four rows, against the copy kept from the draw before */
D4_INL int e8_same_matrix(const uint8_t* m, const uint8_t* c)
{
    const __m256i xyz = _mm256_setr_epi32(-1, -1, -1, 0, -1, -1, -1, 0);
    const __m256i a = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)m), _mm256_loadu_si256((const __m256i*)c));
    const __m256i b = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(m + 32)), _mm256_loadu_si256((const __m256i*)(c + 32)));
    if (_mm256_testz_si256(_mm256_or_si256(a, b), xyz)) return 1;
    int same = 7;   /* other bits: still the same when they differ in the sign of a zero */
    for (int i = 0; i < 64; i += 16) same &= _mm_movemask_ps(_mm_cmpeq_ps(e8_fq(m + i), e8_fq(c + i)));
    return same == 7;
}

/* LIVE_AB off=prev_e8de: the natives from before the hand rewrite, to measure against */
static int s_e8_prev = -1;
static __attribute__((noinline, cold)) void e8_prev_init(void) { s_e8_prev = spu_native_offmask("prev_e8de"); }
#define E8_PREV() __builtin_expect((s_e8_prev < 0 ? e8_prev_init() : (void)0, SPU_NATIVE_OFF_NOW(s_e8_prev)), 0)

/* 0xB2C8: r3 globals G (G + 0x480: the registers Q to set), r4 matrix M, r5 draw D, r6 flags F, r7 tile T, r8 buffer B,
 * r9 state cache S, r10 passed on, r11 counters C */
static void nat_hand_e8de_B2C8(spu_context* ctx)
{
    if (E8_PREV()) { natp_e8de_B2C8(ctx); return; }
    const u128 vsp0 = ctx->gpr[1], vG = ctx->gpr[3], vM = ctx->gpr[4], vD = ctx->gpr[5], vF = ctx->gpr[6], vT = ctx->gpr[7];
    const u128 vB = ctx->gpr[8], vS = ctx->gpr[9], v10 = ctx->gpr[10];
    const uint32_t sp0 = vsp0._u32[0], G = vG._u32[0], M = vM._u32[0], D = vD._u32[0], F = vF._u32[0], T = vT._u32[0];
    const uint32_t S = vS._u32[0], B = vB._u32[0], C = ctx->gpr[11]._u32[0];
    uint8_t* ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
    if (__builtin_expect(((sp0 | G | M | D | F | T | S | B | C) & 15) != 0 || (sp0 | G | M | D | F | T | S | B | C) > 0x3FFFF ||
                         S > 0x3A000 || !s_h8_ready, 0)) {
        if (!s_h8_ready) h8_init();
        natp_e8de_B2C8(ctx); return;
    }
    const u128 r0in = ctx->gpr[0];
    spu_ls_write128(ctx, sp0 + 0x10, r0in);
    if ((ls[F] & 64) || ls[T]) { ctx->gpr[3] = spu_rotqbyi(spu_ls_read128(ctx, F), 13); return; }
    const uint32_t Q = G + 1152;
    const u128 vsp = spu_ai(vsp0, -352);
    uint8_t* const cache = ls + S + 21616;
    if (!e8_same_matrix(ls + M, cache)) {
        memcpy(cache, ls + M, 64);
        const __m128 m0 = e8_fq(ls + M), m1 = e8_fq(ls + M + 16), m2 = e8_fq(ls + M + 32), m3 = e8_fq(ls + M + 48);
        uint32_t P;
        {   /* the matrix times the projection */
            __m128 p[4], o[4];
            for (int i = 0; i < 4; i++) p[i] = e8_fq(ls + G + 112 + i * 16);
            o[0] = e8_mix4(p, e8_xyz(m0, 0.0f)); o[1] = e8_mix4(p, e8_xyz(m1, 0.0f)); o[2] = e8_mix4(p, e8_xyz(m2, 0.0f)); o[3] = e8_mix4(p, e8_xyz(m3, 1.0f));
            if (ls[Q + 0x17] & ls[F] & 32) {   /* pulled towards the viewer: z += w * 0.0015 */
                __m128 b[4];
                for (int i = 0; i < 4; i++) b[i] = e8_fq(ls + 0x121D0 + i * 16);
                b[3] = _mm_blend_ps(b[3], _mm_set1_ps(d4_f(0x3AC49BA5u)), 4);
                for (int i = 0; i < 4; i++) o[i] = e8_mix4(b, o[i]);
            }
            if ((P = e8_space(ctx, vB, vsp, 72, 0xBD98)) != 0) { ls = ctx->ls; e8_rows(ls, B, P, d4_r32(ls + Q + 0x1C), o, 4); }
        }
        const uint32_t reg = d4_r32(ls + Q + 0x30);
        if ((int32_t)reg > -1) {   /* light directions: turned into the object, made unit length again */
            const __m128 c0 = e8_cross(m1, m2), c1 = e8_cross(m2, m0), c2 = e8_cross(m0, m1), z = _mm_setzero_ps();
            const __m128 k = e8_xyz(d4_sp(e8_rcp(d4_dot3(_mm_mul_ps(c2, m2)))), 0.0f);
            const __m128 lo = _mm_unpacklo_ps(c0, c2), hi = _mm_unpackhi_ps(c0, c2), l1 = _mm_unpacklo_ps(c1, z), h1 = _mm_unpackhi_ps(c1, z);
            const __m128 inv[3] = { _mm_mul_ps(_mm_unpacklo_ps(lo, l1), k), _mm_mul_ps(_mm_unpackhi_ps(lo, l1), k), _mm_mul_ps(_mm_unpacklo_ps(hi, h1), k) };
            __m128 t[3]; float q[8] __attribute__((aligned(32))) = { 1, 1, 1, 1, 1, 1, 1, 1 };
            for (int i = 0; i < 3; i++) { t[i] = e8_mix3(inv, e8_fq(ls + G + 0xC0 + i * 16)); q[i] = d4_dot3(_mm_mul_ps(t[i], t[i])); }
            const __m256 l = _mm256_load_ps(q), e = h8_rsqrt_est(l);
            const __m256 n = _mm256_fmadd_ps(_mm256_fnmadd_ps(l, _mm256_mul_ps(e, e), H8_S(1.0f)), _mm256_mul_ps(e, H8_S(0.5f)), e);
            const __m128 u = _mm256_castps256_ps128(n);
            const __m128 big = _mm_cmpgt_ps(_mm256_castps256_ps128(l), d4_sp(d4_f(0x0DA2425Fu)));
            const __m128 scale = d4_sp(d4_rf(ls + Q + 0xB8));
            __m128 o[3];
            for (int i = 0; i < 3; i++) {
                const __m128 ui = i == 0 ? e8_sp(u, 0) : i == 1 ? e8_sp(u, 1) : e8_sp(u, 2);
                const __m128 gi = i == 0 ? e8_sp(big, 0) : i == 1 ? e8_sp(big, 1) : e8_sp(big, 2);
                __m128 d = _mm_and_ps(gi, _mm_mul_ps(t[i], ui));
                if (i < 2) d = _mm_mul_ps(scale, d);
                o[i] = e8_xyz(d, 0.0f);
            }
            if ((P = e8_space(ctx, vB, vsp, 56, 0xBD70)) != 0) { ls = ctx->ls; e8_rows(ls, B, P, reg, o, 3); }
        }
    }
    ctx->gpr[1] = vsp; ctx->gpr[0] = spu_link(0xB4B0);
    ctx->gpr[3] = vS; ctx->gpr[4] = spu_ai(vG, 1152); ctx->gpr[5] = vD; ctx->gpr[6] = vB; ctx->gpr[7] = spu_ai(vsp, 32);
    s_spu_ext_frame = 352;
    nat_e8de_5DE8(ctx);
    s_spu_ext_frame = 0;
    ls = ctx->ls;
    e8_w32(ls + C + 8, d4_r32(ls + C + 8) + 1);
    e8_w32(ls + C + 20, d4_r32(ls + C + 20) + d4_r16(ls + D + 4));
    if (ls[F] & 24) {
        ctx->gpr[3] = vG; ctx->gpr[4] = vM; ctx->gpr[5] = vD; ctx->gpr[6] = vF; ctx->gpr[7] = vT; ctx->gpr[8] = vS;
        ctx->gpr[9] = v10; ctx->gpr[10] = spu_ls_read128(ctx, vsp._u32[0] + 0x20);
        ctx->gpr[0] = spu_link(0xB52C); ctx->gpr[1] = vsp;
        s_spu_ext_frame = 352;
        spu_native_ext_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00009450, 0x9450, 0xB52C);
        s_spu_ext_frame = 0;
    }
    ctx->gpr[0] = r0in; ctx->gpr[1] = vsp0;
}

/* 0x5348: r3 globals G, r4 object O, r5 not used, r6 buffer B. G + 780: pairs (register, entry of the object), G + 860: how many */
static void nat_hand_e8de_5348(spu_context* ctx)
{
    if (E8_PREV()) { natp_e8de_5348(ctx); return; }
    const u128 vsp0 = ctx->gpr[1], vB = ctx->gpr[6];
    const uint32_t G = ctx->gpr[3]._u32[0], O = ctx->gpr[4]._u32[0], B = vB._u32[0], sp0 = vsp0._u32[0];
    if (__builtin_expect(((sp0 | B) & 15) != 0 || ((G | O) & 3) != 0 || (sp0 | G | O | B) > 0x3FFFF, 0)) { natp_e8de_5348(ctx); return; }
    uint8_t* ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
    const u128 r0in = ctx->gpr[0];
    spu_ls_write128(ctx, sp0 + 0x10, r0in);
    u128 r3 = spu_ls_read128(ctx, G + 860);
    for (int32_t i = 0; i < (int32_t)d4_r32(ls + ((G + 860) & SPU_LS_MASK)); i++) {
        const uint8_t* pair = ls + ((G + 780 + 8u * (uint32_t)i) & SPU_LS_MASK);
        const uint32_t reg = d4_r32(pair);
        const uint8_t* e = ls + ((O + 4 + 44u * d4_r32(pair + 4)) & SPU_LS_MASK);
        const __m128i a = _mm_loadu_si128((const __m128i*)e), b = _mm_loadl_epi64((const __m128i*)(e + 16));
        uint32_t c, d; memcpy(&c, e + 24, 4); memcpy(&d, e + 32, 4);
        uint32_t P = d4_r32(ls + B + 8);
        if (__builtin_expect(P + 40 > d4_r32(ls + B + 4), 0)) {
            P = e8_flush(ctx, vB, spu_ai(vsp0, -400), 40, 0x55A0); ls = ctx->ls; r3 = ctx->gpr[3];
            if (!P) continue;
        }
        uint8_t* p = ls + (P & SPU_LS_MASK & ~3u);
        e8_w32(p, (reg * 32 + 6656) | 0x1C0000u);
        _mm_storeu_si128((__m128i*)(p + 4), a); _mm_storel_epi64((__m128i*)(p + 20), b); memcpy(p + 28, &c, 4);
        e8_w32(p + 32, (reg * 4 + 6208) | 0x40000u); memcpy(p + 36, &d, 4);
        e8_w32(ls + B + 8, P + 40);
    }
    ctx->gpr[0] = r0in; ctx->gpr[1] = vsp0; ctx->gpr[3] = r3;
}

/* a native hands this call back to the lifted function */
static __attribute__((noinline, cold)) void e8_lifted(spu_context* ctx, void (*fn)(spu_context*))
{
    const uint32_t ret = ctx->gpr[0]._u32[0]; const int was = s_spu_nat_busy;
    s_spu_nat_busy = 1; ctx->host_depth++; fn(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; s_spu_nat_busy = was;
}
void jobmod_e8de8458194f_eDF40_rc_spu_func_00008140(spu_context* ctx);

/* 0x8140: the material constants of an object, those that differ from the object before. r3 list L, r5 object, r6 the
 * object before or 0, r7 buffer. L + 80: entries of 12 bytes, kind at + 4, register at + 8, place in the object at + 12;
 * L + 312: how many. Returns 1 when a constant of another sort (kinds 3, 5..9, 11: not seen, left to the lifted code) says so. */
static void nat_hand_e8de_8140(spu_context* ctx)
{
    if (E8_PREV()) { e8_lifted(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00008140); return; }
    const u128 vsp0 = ctx->gpr[1], vB = ctx->gpr[7], r0in = ctx->gpr[0];
    const uint32_t L = ctx->gpr[3]._u32[0], now = ctx->gpr[5]._u32[0], before = ctx->gpr[6]._u32[0], B = vB._u32[0], sp0 = vsp0._u32[0];
    uint8_t* ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
    const uint32_t n = L <= 0x3F000 ? d4_r32(ls + L + 312) : 99, at = L <= 0x3F000 ? 44 * d4_r32(ls + L + 336) + 4 : 0;
    int ok = n <= 19 && ((sp0 | B) & 15) == 0 && ((L | now | before) & 3) == 0 && (now | before | B | sp0) <= 0x3FFFF;
    for (uint32_t i = 0; ok && i < n; i++) { const uint32_t k = d4_r32(ls + L + 84 + 12 * i); ok = k > 11 || (0x417u >> k & 1); }
    if (__builtin_expect(!ok, 0)) { e8_lifted(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00008140); return; }
    spu_ls_write128(ctx, sp0 + 0x10, r0in);
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* e = ls + L + 84 + 12 * i;
        const uint32_t kind = d4_r32(e), place = at + 4 * d4_r32(e + 8);
        if (kind > 4) continue;
        const uint8_t* a = ls + ((now + place) & SPU_LS_MASK);
        const __m128i raw = _mm_loadu_si128((const __m128i*)a);
        if (before) {
            static const uint8_t lanes[5] = { 1, 3, 7, 0, 15 };
            const uint8_t* b = ls + ((before + place) & SPU_LS_MASK);
            const int m = lanes[kind];
            const int same = _mm_movemask_ps(_mm_cmpeq_ps(d4_finq(_mm_shuffle_epi8(raw, D4_BSWAP)), e8_fq(b)));
            if ((same & m) == m) continue;
        }
        if (kind == 4) {   /* two pairs, through a pair of vectors whose second halves never change */
            _mm_storel_epi64((__m128i*)(ls + 0x12500), raw); _mm_storeh_pd((double*)(ls + 0x12510), _mm_castsi128_pd(raw));
        }
        const uint32_t bytes = kind == 4 ? 40 : 24;
        const uint32_t P = e8_space(ctx, vB, spu_ai(vsp0, -304), bytes, kind == 4 ? 0x93B8 : kind == 2 ? 0x9400 : 0x93D8);
        if (!P) continue;
        uint8_t* p = ls + (P & SPU_LS_MASK & ~3u);
        e8_w32(p, (bytes - 4) << 16 | 0x1EFCu); memcpy(p + 4, e + 4, 4);
        if (kind == 4) { memcpy(p + 8, ls + 0x12500, 32); }
        else _mm_storeu_si128((__m128i*)(p + 8), raw);
        e8_w32(ls + B + 8, P + bytes);
    }
    ctx->gpr[0] = r0in; ctx->gpr[1] = vsp0; ctx->gpr[3] = spu_il(0);
}

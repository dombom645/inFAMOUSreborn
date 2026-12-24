/* local: second hand rewrite of w6's command writer (jobmod_e8de8458194f, image 220): what the item loop and the two
 * common draw writers need, sharing one copy of the maths and keeping the write position in a register.
 *
 *   0x5DE8  state and index commands of one draw      0x9838  a draw with its constants      0xB2C8  a draw, depth only
 *
 * A block is written where the buffer descriptor B says (word 1 end, word 2 put). `e8_buf` holds both; put goes back to
 * local store before anything outside is called and at the end. When the buffer is short, 0x10A18 makes room or says
 * no, and then that block is left out. Calls of an unusual shape go to the versions before (draw.h, native.h), and so
 * does everything under LIVE_AB off=prev2_e8de. */
#pragma once

static int s_e8_prev2 = -1;
static __attribute__((noinline, cold)) void e8_prev2_init(void) { s_e8_prev2 = spu_native_offmask("prev2_e8de") | spu_native_offmask("prev_e8de"); }
#define E8_PREV2() __builtin_expect((s_e8_prev2 < 0 ? e8_prev2_init() : (void)0, SPU_NATIVE_OFF_NOW(s_e8_prev2)), 0)

typedef struct { uint32_t P, E, B; } e8_buf;
typedef struct { spu_context* ctx; u128 vB, vsp; uint32_t frame; e8_buf b; } e8_out;
D4_INL void e8_sync(e8_out* o) { e8_w32(o->ctx->ls + o->b.B + 8, o->b.P); }
D4_INL void e8_load(e8_out* o) { o->b.P = d4_r32(o->ctx->ls + o->b.B + 8); o->b.E = d4_r32(o->ctx->ls + o->b.B + 4); }
static __attribute__((noinline, cold)) int e8_more(e8_out* o, uint32_t bytes, uint32_t ret)
{
    spu_context* ctx = o->ctx;
    e8_sync(o);
    ctx->gpr[0] = spu_link(ret); ctx->gpr[1] = o->vsp; ctx->gpr[3] = o->vB; ctx->gpr[4] = spu_il((int32_t)(bytes >> 2));
    s_spu_ext_args = 2; s_spu_ext_frame = o->frame;
    spu_native_ext_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00010A18, 0x10A18, ret);
    s_spu_ext_args = 8; s_spu_ext_frame = 0;
    e8_load(o);
    return (ctx->gpr[3]._u32[0] & 0xFF) == 0;
}
/* the place of a block of `bytes`, or NULL: leave it out */
D4_INL uint8_t* e8_open(e8_out* o, uint32_t bytes, uint32_t ret)
{
    if (__builtin_expect(o->b.P + bytes > o->b.E, 0) && !e8_more(o, bytes, ret)) return 0;
    uint8_t* p = o->ctx->ls + (o->b.P & SPU_LS_MASK & ~3u);
    o->b.P += bytes;
    return p;
}
D4_INL void e8_w64(uint8_t* p, uint32_t a, uint32_t b) { const uint64_t v = __builtin_bswap64((uint64_t)a << 32 | b); memcpy(p, &v, 8); }
D4_INL void e8_head(uint8_t* p, uint32_t reg, const int rows) { e8_w64(p, (uint32_t)(rows * 16 + 4) << 16 | 0x1EFCu, reg); }
D4_INL void e8_row(uint8_t* p, __m128 r) { d4_wq(p, _mm_castps_si128(r)); }

/* ---- 0x5DE8 ---- 1 = done, 0 = the buffer is short (nothing written) */
D4_INL int e8_state(uint8_t* ls, uint32_t S, uint32_t Q, uint32_t D, e8_buf* b)
{
    uint8_t* const c = ls + S + 0x54B0; const uint8_t* const d = ls + D; const uint8_t* const q8 = ls + Q;
    uint32_t c0, c1, c2, d0, d1, d2;
    memcpy(&c0, c, 4); memcpy(&c1, c + 4, 4); memcpy(&c2, c + 8, 4);
    memcpy(&d0, d + 0x38, 4); memcpy(&d1, d + 0x40, 4); memcpy(&d2, d + 0x48, 4);
    const int changed = ((c0 ^ d0) | (c1 ^ d1) | (c2 ^ d2)) != 0;
    const uint32_t N = 3u * d4_r16(d + 4), q = (N + 255) >> 8;
    uint32_t P = b->P;
    const uint32_t P2 = changed ? P + 8u * q8[0] : P;
    if (__builtin_expect((changed && P + 48 > b->E) || (N && P2 + 4u * (q + 8) > b->E) || b->E > SPU_LS_SIZE || (P & 3), 0)) return 0;
    if (changed) {
        uint8_t* p = ls + P;
        for (int k = 0; k < 6; k++)
            e8_w64(p + 8 * k, (0x1680u + 4u * q8[1 + k]) | 0x40000u, q8[13 + k] + d4_r32(d + 56 + 8u * q8[7 + k]));
        memcpy(c, &d0, 4); memcpy(c + 4, &d1, 4); memcpy(c + 8, &d2, 4);
        P = P2;
    }
    if (N) {
        uint8_t* p = ls + P;
        const uint32_t ib = d4_r32(d + 0x50), M = N >> 8;
        e8_w64(p, 0x0008181Cu, ib & 0x7FFFFFFFu); e8_w64(p + 8, (ib >> 31) | 16u, 0x00041808u); e8_w64(p + 16, 5u, (q << 18) | 0x40001824u);
        p += 24;
        for (uint32_t k = 0; k < M; k++) e8_w32(p + 4 * k, 0xFF000000u + 256u * k);
        if (N & 255) e8_w32(p + 4 * M, ((N & 255) - 1) << 24 | (256u * M & 0x00FFFF00u));
        e8_w64(p + 4 * q, 0x00041808u, 0u);
        P += 4u * q + 32;
    }
    b->P = P;
    return 1;
}
/* what 0x5DE8 returns: where the index words of this draw lie, as 0x40E0 turns it into an address */
D4_INL u128 e8_state_at(spu_context* ctx, uint32_t B, uint32_t D)
{
    uint8_t* const spu_rc_ls = ctx->ls;
    const u128 r5 = spu_rotqbyi(spu_ls_read128(ctx, D), 2);
    const u128 r31 = spu_shli(spu_ai(spu_rotmi(spu_ai(spu_mpyui(r5, 3), 255), -8), 8), 2);
    const u128 r4 = spu_sf(r31, spu_rotqbyi(spu_ls_read128(ctx, B), 8));
    const u128 r12 = spu_ls_read128(ctx, B + 0x20);
    const uint32_t a = B + (spu_rotqbyi(r12, 8)._u32[0] << 2) + 44;
    return spu_a(spu_sf(spu_rotqby(spu_ls_read128(ctx, a), spu_pref_u32(a)), r4), r12);
}
static void nat_hand2_e8de_5DE8(spu_context* ctx)
{
    const uint32_t S = ctx->gpr[3]._u32[0], Q = ctx->gpr[4]._u32[0], D = ctx->gpr[5]._u32[0], B = ctx->gpr[6]._u32[0];
    const uint32_t R = ctx->gpr[7]._u32[0], sp0 = ctx->gpr[1]._u32[0];
    uint8_t* const ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
    if (__builtin_expect(((S | Q | D | B | sp0) & 15) != 0 || (R & 3) != 0 || (S | Q | D | B | R | sp0) > 0x3FFFF || S > 0x3A000 || D > 0x3F000 || E8_PREV2(), 0)) { nat_e8de_5DE8(ctx); return; }
    e8_buf b = { d4_r32(ls + B + 8), d4_r32(ls + B + 4), B };
    if (__builtin_expect(!e8_state(ls, S, Q, D, &b), 0)) { natp_e8de_5DE8(ctx); return; }
    e8_w32(ls + B + 8, b.P);
    spu_ls_write128(ctx, sp0 + 0x10, ctx->gpr[0]);
    const u128 r3 = e8_state_at(ctx, B, D);
    e8_w32(ls + R, r3._u32[0]);
    ctx->gpr[3] = r3;
}

/* the end of both writers: state and index commands, the counters, and the copy of the draw (0x9450) when F asks */
D4_INL void e8_finish(e8_out* o, u128 vG, u128 vM, u128 vD, u128 vF, u128 vT, u128 vS, u128 v10, uint32_t C, const uint32_t at,
                      const uint32_t ret_state, const uint32_t ret_copy)
{
    spu_context* ctx = o->ctx; uint8_t* ls = ctx->ls;
    const uint32_t S = vS._u32[0], Q = vG._u32[0] + 1152, D = vD._u32[0], F = vF._u32[0], B = o->b.B, sp = o->vsp._u32[0];
    u128 r3;
    if (__builtin_expect(e8_state(ls, S, Q, D, &o->b), 1)) { e8_sync(o); r3 = e8_state_at(ctx, B, D); e8_w32(ls + sp + at, r3._u32[0]); }
    else {
        e8_sync(o);
        ctx->gpr[0] = spu_link(ret_state); ctx->gpr[1] = o->vsp;
        ctx->gpr[3] = vS; ctx->gpr[4] = spu_ai(vG, 1152); ctx->gpr[5] = vD; ctx->gpr[6] = o->vB; ctx->gpr[7] = spu_ai(o->vsp, (int32_t)at);
        s_spu_ext_frame = o->frame; ctx->host_depth++; natp_e8de_5DE8(ctx); ctx->host_depth--; s_spu_ext_frame = 0;
        r3 = ctx->gpr[3]; ls = ctx->ls;
    }
    e8_w32(ls + C + 8, d4_r32(ls + C + 8) + 1);
    e8_w32(ls + C + 20, d4_r32(ls + C + 20) + d4_r16(ls + D + 4));
    ctx->gpr[3] = r3;
    if (ls[F] & 24) {
        uint8_t* const spu_rc_ls = ls;
        ctx->gpr[3] = vG; ctx->gpr[4] = vM; ctx->gpr[5] = vD; ctx->gpr[6] = vF; ctx->gpr[7] = vT; ctx->gpr[8] = vS;
        ctx->gpr[9] = v10; ctx->gpr[10] = spu_ls_read128(ctx, sp + at);
        ctx->gpr[0] = spu_link(ret_copy); ctx->gpr[1] = o->vsp;
        s_spu_ext_frame = o->frame;
        spu_native_ext_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00009450, 0x9450, ret_copy);
        s_spu_ext_frame = 0;
    }
}

/* ---- the maths both writers share ---- */
/* matrix times projection */
D4_INL void e8_project(const uint8_t* ls, uint32_t G, const __m128* m, __m128* o)
{
    __m128 p[4];
    for (int i = 0; i < 4; i++) p[i] = e8_fq(ls + G + 112 + i * 16);
    for (int i = 0; i < 4; i++) o[i] = e8_mix4(p, e8_xyz(m[i], i == 3 ? 1.0f : 0.0f));
}
/* inverse of the 3 x 3 part: inv[] its rows (w = 0), raw[] the same before the division, *k one over the determinant */
D4_INL void e8_inverse(const __m128* m, __m128* raw, __m128* inv, __m128* k)
{
    const __m128 c0 = e8_cross(m[1], m[2]), c1 = e8_cross(m[2], m[0]), c2 = e8_cross(m[0], m[1]), z = _mm_setzero_ps();
    const __m128 lo = _mm_unpacklo_ps(c0, c2), hi = _mm_unpackhi_ps(c0, c2), l1 = _mm_unpacklo_ps(c1, z), h1 = _mm_unpackhi_ps(c1, z);
    *k = e8_xyz(d4_sp(e8_rcp(d4_dot3(_mm_mul_ps(c2, m[2])))), 0.0f);
    raw[0] = _mm_unpacklo_ps(lo, l1); raw[1] = _mm_unpackhi_ps(lo, l1); raw[2] = _mm_unpacklo_ps(hi, h1);
    for (int i = 0; i < 3; i++) inv[i] = _mm_mul_ps(raw[i], *k);
}
/* the three light directions turned into the object and made unit length (0 when too short) */
D4_INL void e8_lights_at(const uint8_t* dir, const float by, const __m128* inv, __m128* o)
{
    __m128 t[3]; float q[8] __attribute__((aligned(32))) = { 1, 1, 1, 1, 1, 1, 1, 1 };
    for (int i = 0; i < 3; i++) { t[i] = e8_mix3(inv, e8_fq(dir + i * 16)); q[i] = d4_dot3(_mm_mul_ps(t[i], t[i])); }
    const __m256 l = _mm256_load_ps(q), e = h8_rsqrt_est(l);
    const __m256 n = _mm256_fmadd_ps(_mm256_fnmadd_ps(l, _mm256_mul_ps(e, e), H8_S(1.0f)), _mm256_mul_ps(e, H8_S(0.5f)), e);
    const __m128 u = _mm256_castps256_ps128(n);
    const __m128 big = _mm_cmpgt_ps(_mm256_castps256_ps128(l), d4_sp(d4_f(0x0DA2425Fu)));
    const __m128 scale = d4_sp(by);
    for (int i = 0; i < 3; i++) {
        const __m128 ui = i == 0 ? e8_sp(u, 0) : i == 1 ? e8_sp(u, 1) : e8_sp(u, 2);
        const __m128 gi = i == 0 ? e8_sp(big, 0) : i == 1 ? e8_sp(big, 1) : e8_sp(big, 2);
        __m128 d = _mm_and_ps(gi, _mm_mul_ps(t[i], ui));
        if (i < 2) d = _mm_mul_ps(scale, d);
        o[i] = e8_xyz(d, 0.0f);
    }
}

D4_INL void e8_lights(const uint8_t* ls, uint32_t G, uint32_t Q, const __m128* inv, __m128* o) { e8_lights_at(ls + G + 0xC0, d4_rf(ls + Q + 0xB8), inv, o); }

/* ---- 0xB2C8 ---- (registers: draw.h) */
static void nat_hand2_e8de_B2C8(spu_context* ctx)
{
    const u128 vsp0 = ctx->gpr[1], vG = ctx->gpr[3], vM = ctx->gpr[4], vD = ctx->gpr[5], vF = ctx->gpr[6], vT = ctx->gpr[7];
    const u128 vB = ctx->gpr[8], vS = ctx->gpr[9], v10 = ctx->gpr[10];
    const uint32_t sp0 = vsp0._u32[0], G = vG._u32[0], M = vM._u32[0], D = vD._u32[0], F = vF._u32[0], T = vT._u32[0];
    const uint32_t S = vS._u32[0], B = vB._u32[0], C = ctx->gpr[11]._u32[0];
    uint8_t* ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
    if (__builtin_expect(((sp0 | G | M | D | F | T | S | B | C) & 15) != 0 || (sp0 | G | M | D | F | T | S | B | C) > 0x3FFFF ||
                         S > 0x3A000 || D > 0x3F000 || G > 0x3F000 || sp0 < 0x2000 || !s_h8_ready || E8_PREV2(), 0)) { nat_hand_e8de_B2C8(ctx); return; }
    const u128 r0in = ctx->gpr[0];
    spu_ls_write128(ctx, sp0 + 0x10, r0in);
    if ((ls[F] & 64) || ls[T]) { ctx->gpr[3] = spu_rotqbyi(spu_ls_read128(ctx, F), 13); return; }
    const uint32_t Q = G + 1152;
    e8_out out = { ctx, vB, spu_ai(vsp0, -352), 400, { 0, 0, B } };
    e8_load(&out);
    uint8_t* const cache = ls + S + 21616;
    if (!e8_same_matrix(ls + M, cache)) {
        memcpy(cache, ls + M, 64);
        const __m128 m[4] = { e8_fq(ls + M), e8_fq(ls + M + 16), e8_fq(ls + M + 32), e8_fq(ls + M + 48) };
        __m128 o[4]; uint8_t* p;
        e8_project(ls, G, m, o);
        if (ls[Q + 0x17] & ls[F] & 32) {   /* pulled towards the viewer: z += w * 0.0015 */
            __m128 b[4];
            for (int i = 0; i < 4; i++) b[i] = e8_fq(ls + 0x121D0 + i * 16);
            b[3] = _mm_blend_ps(b[3], _mm_set1_ps(d4_f(0x3AC49BA5u)), 4);
            for (int i = 0; i < 4; i++) o[i] = e8_mix4(b, o[i]);
        }
        if ((p = e8_open(&out, 72, 0xBD98)) != 0) { e8_head(p, d4_r32(ls + Q + 0x1C), 4); for (int i = 0; i < 4; i++) e8_row(p + 8 + 16 * i, o[i]); }
        const uint32_t reg = d4_r32(ls + Q + 0x30);
        if ((int32_t)reg > -1) {
            __m128 raw[3], inv[3], k;
            e8_inverse(m, raw, inv, &k); e8_lights(ls, G, Q, inv, o);
            if ((p = e8_open(&out, 56, 0xBD70)) != 0) { e8_head(p, reg, 3); for (int i = 0; i < 3; i++) e8_row(p + 8 + 16 * i, o[i]); }
        }
    }
    e8_finish(&out, vG, vM, vD, vF, vT, vS, v10, C, 32, 0xB4B0, 0xB52C);
    ctx->gpr[0] = r0in; ctx->gpr[1] = vsp0;
}

/* ---- 0x9838 ---- r3 globals G (G + 0x480: the registers Q to set, < 0 = none), r4 matrix M, r5 draw D, r6 flags F,
 * r7 tile T, r8 buffer B, r9 state cache S, r10 passed on, r11 counters C */
/* G[775]: the draw's box on screen against the one kept at S + 0x54D0; apart = a wait goes into the buffer first */
static __attribute__((noinline)) void e8_boxes(e8_out* o, u128 vM, uint32_t D, u128 vS, uint32_t C)
{
    spu_context* ctx = o->ctx; uint8_t* ls = ctx->ls; const u128 vsp = o->vsp; const uint32_t sp = vsp._u32[0], S = vS._u32[0];
    uint32_t w[8]; memcpy(w, ls + D + 0x10, 24);   /* words at D + 16, 20, 24, 28, 32, 36 */
    const uint32_t lo[4] = { w[0], w[1], w[2], w[2] }, hi[4] = { w[3], w[4], w[5], w[5] };
    memcpy(ls + sp + 0xE0, hi, 16); memcpy(ls + sp + 0xD0, lo, 16);
    e8_sync(o);
    ctx->gpr[3] = spu_ai(vsp, 176); ctx->gpr[4] = spu_ai(vsp, 208); ctx->gpr[5] = vM;
    E8_CALL(natp_e8de_10D90, 0xB118);
    ctx->gpr[4] = spu_a(vS, spu_il(21712)); ctx->gpr[3] = spu_ai(vsp, 176);
    E8_CALL(natp_e8de_10FC8, 0xB124);
    if (ctx->gpr[3]._u32[0] & 0xFF) {
        ctx->gpr[3] = o->vB; s_spu_ext_frame = o->frame;
        E8_CALL(natp_e8de_5860, 0xB2B0);
        s_spu_ext_frame = 0;
        e8_w32(ls + C + 0x18, d4_r32(ls + C + 0x18) + 1);
    }
    e8_load(o);
    memcpy(ls + S + 21712, ls + sp + 0xB0, 32);
}
static void nat_hand2_e8de_9838(spu_context* ctx)
{
    const u128 vsp0 = ctx->gpr[1], vG = ctx->gpr[3], vM = ctx->gpr[4], vD = ctx->gpr[5], vF = ctx->gpr[6], vT = ctx->gpr[7];
    const u128 vB = ctx->gpr[8], vS = ctx->gpr[9], v10 = ctx->gpr[10];
    const uint32_t sp0 = vsp0._u32[0], G = vG._u32[0], M = vM._u32[0], D = vD._u32[0], F = vF._u32[0], T = vT._u32[0];
    const uint32_t S = vS._u32[0], B = vB._u32[0], C = ctx->gpr[11]._u32[0];
    uint8_t* ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
    if (__builtin_expect(((sp0 | G | M | D | F | T | S | B | C) & 15) != 0 || (sp0 | G | M | D | F | T | S | B | C) > 0x3FFFF ||
                         S > 0x3A000 || D > 0x3F000 || G > 0x3F000 || sp0 < 0x2000 || !s_h8_ready || E8_PREV2(), 0)) {
        if (!s_h8_ready) h8_init();
        nat_e8de_9838(ctx); return;
    }
    const uint32_t Q = G + 1152, sp = sp0 - 848;
    const u128 r0in = ctx->gpr[0];
    if (__builtin_expect((int32_t)d4_r32(ls + Q + 0x3C) > -1 && d4_r32(ls + G + 0x1D0) * d4_r32(ls + G + 468) == 0, 0)) { nat_e8de_9838(ctx); return; }   /* halts there */
    spu_ls_write128(ctx, sp0 + 0x10, r0in);
    if ((ls[F] & 64) || ls[T]) { ctx->gpr[3] = spu_rotqbyi(spu_ls_read128(ctx, F), 13); return; }
    e8_out out = { ctx, vB, spu_ai(vsp0, -848), 848, { 0, 0, B } };
    e8_load(&out);
    uint8_t* const cache = ls + S + 21616; uint8_t* p;
    uint32_t reg;
    if (!e8_same_matrix(ls + M, cache)) {
        memcpy(cache, ls + M, 64);
        const __m128 m[4] = { e8_fq(ls + M), e8_fq(ls + M + 16), e8_fq(ls + M + 32), e8_fq(ls + M + 48) };
        __m128 o[4];
        if ((int32_t)(reg = d4_r32(ls + Q + 0x18)) > -1 && (p = e8_open(&out, 72, 0xB1C8)) != 0) { e8_head(p, reg, 4); memcpy(p + 8, ls + M, 64); }
        if ((int32_t)(reg = d4_r32(ls + Q + 0x1C)) > -1) {
            e8_project(ls, G, m, o);
            if ((p = e8_open(&out, 72, 0xB240)) != 0) { e8_head(p, reg, 4); for (int i = 0; i < 4; i++) e8_row(p + 8 + 16 * i, o[i]); }
        }
        const uint32_t r20 = d4_r32(ls + Q + 0x20), r2c = d4_r32(ls + Q + 0x2C), r30 = d4_r32(ls + Q + 0x30);
        if ((int32_t)(r20 & r2c & r30) > -1) {
            const __m128 flip = _mm_castsi128_ps(_mm_set1_epi32((int)0x80000000u));
            __m128 raw[3], inv[3], k;
            e8_inverse(m, raw, inv, &k);
            if ((int32_t)r20 > -1) {   /* that inverse, by columns */
                const __m128 t = _mm_fmadd_ps(e8_mix3(raw, _mm_xor_ps(e8_fq(ls + 0x121A0), flip)), k, e8_fq(ls + 0x12200));
                const __m128 lo = _mm_unpacklo_ps(inv[0], inv[2]), hi = _mm_unpackhi_ps(inv[0], inv[2]), l1 = _mm_unpacklo_ps(inv[1], t), h1 = _mm_unpackhi_ps(inv[1], t);
                o[0] = _mm_unpacklo_ps(lo, l1); o[1] = _mm_unpackhi_ps(lo, l1); o[2] = _mm_unpacklo_ps(hi, h1);
                if ((p = e8_open(&out, 56, 0xB290)) != 0) { e8_head(p, r20, 3); for (int i = 0; i < 3; i++) e8_row(p + 8 + 16 * i, o[i]); }
            }
            if ((int32_t)r2c > -1) {   /* the eye in the object's space */
                const __m128 back = _mm_fmadd_ps(e8_mix3(raw, _mm_xor_ps(m[3], flip)), k, e8_fq(ls + 0x12200));
                const __m128 e = _mm_add_ps(e8_mix3(inv, e8_fq(ls + G + 0x100)), back);
                if ((p = e8_open(&out, 24, 0xB268)) != 0) { e8_head(p, r2c, 1); e8_row(p + 8, e); }
            }
            if ((int32_t)r30 > -1) {
                e8_lights(ls, G, Q, inv, o);
                if ((p = e8_open(&out, 56, 0xB218)) != 0) { e8_head(p, r30, 3); for (int i = 0; i < 3; i++) e8_row(p + 8 + 16 * i, o[i]); }
            }
        }
    }
    if (__builtin_expect(ls[G + 775] != 0, 0)) { e8_boxes(&out, vM, D, vS, C); ls = ctx->ls; }
    /* one value each; words 1..3 are what the stack holds there, as in the original */
    if ((int32_t)(reg = d4_r32(ls + Q + 0x28)) > -1) {
        e8_w32(ls + sp + 0x90, d4_u(d4_mul(d4_flt(ls[F + 3] & 31), d4_opaque(d4_f(0x3D042108u)))));
        if ((p = e8_open(&out, 24, 0xB058)) != 0) { e8_head(p, reg, 1); memcpy(p + 8, ls + sp + 0x90, 16); }
    }
    if ((int32_t)(reg = d4_r32(ls + Q + 0x34)) > -1) {   /* three packed vectors: byte / 255 * 4 - 2 */
        const __m128 k = d4_sp(d4_f(0x3B808080u)), four = d4_sp(4.0f), two = d4_sp(2.0f);
        __m128 o[3];
        for (int i = 0; i < 3; i++) {
            const __m128i c = _mm_shuffle_epi8(_mm_cvtsi32_si128((int)d4_r32(ls + F + 0x14 + 4 * i)), _mm_setr_epi8(3, -1, -1, -1, 2, -1, -1, -1, 1, -1, -1, -1, 1, -1, -1, -1));
            o[i] = e8_xyz(_mm_fmsub_ps(_mm_mul_ps(_mm_cvtepi32_ps(c), k), four, two), 0.0f);
        }
        if ((p = e8_open(&out, 56, 0xB178)) != 0) { e8_head(p, reg, 3); for (int i = 0; i < 3; i++) e8_row(p + 8 + 16 * i, o[i]); }
    }
    if ((int32_t)(reg = d4_r32(ls + Q + 0x38)) > -1) {
        e8_w32(ls + sp + 0x90, d4_u(d4_mul(d4_flt(ls[F + 2]), d4_opaque(1.0f / 64.0f))));
        if ((p = e8_open(&out, 24, 0xB030)) != 0) { e8_head(p, reg, 1); memcpy(p + 8, ls + sp + 0x90, 16); }
    }
    if ((int32_t)(reg = d4_r32(ls + Q + 0x4C)) > -1) {
        const __m128 f = d4_sp(d4_mul(d4_flt(ls[F + 1]), d4_opaque(1.0f / 256.0f)));
        if ((p = e8_open(&out, 24, 0xB1A0)) != 0) { e8_head(p, reg, 1); e8_row(p + 8, f); }
    }
    if ((int32_t)(reg = d4_r32(ls + Q + 0x3C)) > -1) {   /* the tile's place in an a x b grid */
        if ((p = e8_open(&out, 24, 0xB008)) != 0) {
            const uint32_t a = d4_r32(ls + G + 0x1D0), b = d4_r32(ls + G + 468), rem = d4_r32(ls + T + 8) % (a * b);
            const float ia = e8_rcp(d4_flt((int32_t)a)), ib = e8_rcp(d4_flt((int32_t)b));
            e8_head(p, reg, 1);
            e8_w64(p + 8, d4_u(d4_mul(ia, _mm_cvtss_f32(_mm_cvtsi64_ss(_mm_setzero_ps(), rem % a)))), d4_u(d4_mul(ib, _mm_cvtss_f32(_mm_cvtsi64_ss(_mm_setzero_ps(), rem / a)))));
            e8_w64(p + 16, d4_u(ia), d4_u(ib));
        }
        if ((int32_t)(reg = d4_r32(ls + Q + 0x40)) > -1 && (p = e8_open(&out, 24, 0xB150)) != 0) {   /* only with the grid */
            e8_head(p, reg, 1); memcpy(p + 8, ls + G + 472, 4); memcpy(p + 12, ls + T + 4, 4); memset(p + 16, 0, 8);
        }
    }
    if (d4_r32(ls + Q + 0x14) & 7) {   /* the stencil reference */
        const uint32_t f = ls[F] & 7u;
        if (d4_r32(ls + S + 21692) != f) {
            if ((p = e8_open(&out, 32, 0xB1F0)) != 0) { e8_w64(p, 0x000C0330u, 519); e8_w64(p + 8, f, 255); e8_w64(p + 16, 0x000C0350u, 519); e8_w64(p + 24, f, 255); }
            e8_w32(ls + S + 21692, f);
        }
    }
    e8_finish(&out, vG, vM, vD, vF, vT, vS, v10, C, 64, 0xAF78, 0xAFF4);
    ctx->gpr[0] = r0in; ctx->gpr[1] = vsp0;
}

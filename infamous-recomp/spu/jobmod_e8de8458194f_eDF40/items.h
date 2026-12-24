/* local: the item loop of w6's command writer (jobmod_e8de8458194f, image 220: LS 0xFBA8..0x10318), by hand.
 *
 * The list holds 12 bytes an item: an object, a draw record, a tile record (all in main memory). While one item is
 * worked on, the next one's records are already being fetched, so every buffer exists two or three times:
 *
 *     records at R + 21760 + 32 * rec      objects at R + 21888 + 512 * obj      tiles at R + 23424 + 32 * tile
 *
 * An object or tile that stays the same is not fetched again. A draw record names three more blocks (matrix 48, draw 112,
 * placement 64 bytes), fetched at its turn. With a new object, the attribute tables are written first (0x5348, 0x8140).
 * Then the object-to-view matrix is built and one of three writers takes the draw.
 *
 * Enters at the top of an item (0xFBA8) and leaves after the last one (0x101DC), or at the top of an item when the SPU has
 * an interrupt or a debug hook waiting. Registers on the way out: the preferred words of r83..r103 that the lifted code
 * still reads; r80..r82 are scratch there. */
#pragma once
#include "draw.h"

D4_INL u128 e8_v(uint32_t w) { u128 v; _mm_storeu_si128((__m128i*)&v, _mm_set1_epi32((int)w)); return v; }
/* chk: the item is run a second time to be checked; what it fetched is then taken from the first run's local store */
D4_INL void e8_get(spu_context* ctx, const int chk, uint32_t tag, uint32_t lsa, uint32_t ea, uint32_t size)
{
    if (__builtin_expect(chk, 0)) { memcpy(ctx->ls + lsa, s_spu_loop_pend->ls_ref + lsa, size); return; }
    ctx->int_enable = 0;
    spu_wrch(ctx, MFC_LSA, spu_make_preferred_u32(lsa)); spu_wrch(ctx, MFC_EAL, spu_make_preferred_u32(ea));
    spu_wrch(ctx, MFC_Size, spu_make_preferred_u32(size)); spu_wrch(ctx, MFC_TagID, spu_make_preferred_u32(tag));
    spu_wrch(ctx, MFC_Cmd, spu_make_preferred_u32(0x40));
    ctx->int_enable = 1;
}
D4_INL void e8_wait(spu_context* ctx, uint32_t tag)
{
    const uint32_t bit = 1u << (tag & 31);
    do {
        ctx->int_enable = 0;
        spu_wrch(ctx, MFC_WrTagMask, spu_make_preferred_u32(bit)); spu_wrch(ctx, MFC_WrTagUpdate, spu_make_preferred_u32(1));
        const uint32_t got = spu_rdch(ctx, MFC_RdTagStat)._u32[0];
        ctx->int_enable = 1;
        if (__builtin_expect(got == bit, 1)) return;
    } while (1);
}
D4_INL void e8_call(spu_context* ctx, spu_native_fn fn, uint32_t pc, uint32_t ret, u128 vsp, const int args)
{
    ctx->gpr[0] = spu_link(ret); ctx->gpr[1] = vsp;
    s_spu_ext_args = args;
    spu_loop_call(ctx, fn, pc, ret);
    s_spu_ext_args = 8;
}

static uint32_t nat_hand_e8de_loop(spu_context* ctx, int step)
{
    if (E8_PREV()) return nat_e8de_loop(ctx, step);
    if (!SPU_LOOP_ENTRY_OK(ctx)) return 0xFBA8;
    const u128 vsp = ctx->gpr[1], vG = ctx->gpr[84], vR = ctx->gpr[87], v101 = ctx->gpr[101], vB = ctx->gpr[102], v105 = ctx->gpr[105];
    const uint32_t sp = vsp._u32[0], G = vG._u32[0], R = vR._u32[0];
    uint32_t cur = ctx->gpr[83]._u32[0], next = ctx->gpr[90]._u32[0], list = ctx->gpr[91]._u32[0];
    uint32_t rec = ctx->gpr[86]._u32[0] >> 5, rec1 = ctx->gpr[88]._u32[0];          /* this item's record buffer, the next one's */
    uint32_t obj = ctx->gpr[89]._u32[0], obj1 = ctx->gpr[94]._u32[0], tile = ctx->gpr[93]._u32[0], tile1 = ctx->gpr[92]._u32[0];
    const uint32_t n = ctx->gpr[95]._u32[0]; uint32_t i = ctx->gpr[96]._u32[0];
    if (__builtin_expect(((sp | G | R) & 15) != 0 || ((cur | next | list) & 3) != 0 || (sp | G | R | cur | next | list) > 0x3FFFF ||
                         (rec | rec1 | tile | tile1) > 1 || (obj | obj1) > 3 || R > 0x3A000 || !e8_hand(), 0)) return nat_e8de_loop(ctx, step);
    s_spu_loop_abi = 1;
    u128 v99 = ctx->gpr[99], v100 = ctx->gpr[100];   /* the object last written, and its address in main memory */
    const __m128 row3 = d4_finq(_mm_loadu_si128((const __m128i*)&ctx->gpr[103]));   /* 0 0 0 1 */
    uint32_t pc;
    for (;;) {
        uint8_t* ls = ctx->ls; uint8_t* const spu_rc_ls = ls;
        uint32_t tag = d4_r32(ls + sp + 432 + 4 * rec);
        if (!step) e8_wait(ctx, tag);
        const uint32_t D = R + 21760 + 32 * rec;
        if (ls[G + 776] == 0 || d4_r32(ls + D) << 24 >> 29 == d4_r32(ls + G + 1412)) {
            const uint32_t O = R + 21888 + 512 * obj, T = R + 23424 + 32 * tile;
            const u128 vD = e8_v(D), vO = e8_v(O), vT = e8_v(T);
            e8_get(ctx, step, tag, 0x12840, d4_r32(ls + D + 4) & ~15u, 112);
            e8_get(ctx, step, tag, 0x12810, d4_r32(ls + D + 8), 48);
            e8_get(ctx, step, tag, 0x127D0, d4_r32(ls + D + 12), 64);
            uint32_t fresh = 0;
            if (d4_r32(ls + cur) != v100._u32[0]) {
                ctx->gpr[3] = vG; ctx->gpr[4] = vO; ctx->gpr[5] = v99; ctx->gpr[6] = vB;
                e8_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00005348, 0x5348, 0xFECC, vsp, 4);
                ctx->gpr[3] = spu_ai(vG, 780); ctx->gpr[4] = vG; ctx->gpr[5] = vO; ctx->gpr[6] = v99; ctx->gpr[7] = vB;
                e8_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00008140, 0x8140, 0xFEF8, vsp, 5);
                ls = ctx->ls;
                fresh = (ctx->gpr[3]._u32[0] & 255) != 0;
                if (ls[G + 776] == 0) { v100 = e8_v(d4_r32(ls + cur)); v99 = vO; }
            }
            if ((int32_t)d4_r32(ls + G + 1128) > 0) {
                const u128 q = spu_ls_read128(ctx, D);
                ctx->gpr[3] = spu_ai(vG, 768); ctx->gpr[4] = vO; ctx->gpr[5] = spu_rotqbyi(q, 14); ctx->gpr[6] = spu_andi(spu_rotqbyi(q, 4), 15);
                ctx->gpr[7] = vT; ctx->gpr[8] = vG; ctx->gpr[9] = spu_a(vR, spu_il(21696)); ctx->gpr[10] = vB;
                e8_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_000063D8, 0x63D8, 0xFFA8, vsp, 8);
            }
            if (!step) e8_wait(ctx, tag);
            ls = ctx->ls;
            {   /* the object's 3 x 4 matrix (rows) after the view's, moved to the eye */
                __m128 c[4] = { e8_fq(ls + 0x12810), e8_fq(ls + 0x12820), e8_fq(ls + 0x12830), row3 }, v[4], o[4];
                _MM_TRANSPOSE4_PS(c[0], c[1], c[2], c[3]);
                for (int k = 0; k < 4; k++) v[k] = e8_fq(ls + 0x127D0 + k * 16);
                for (int k = 0; k < 4; k++) o[k] = e8_mix3(v, c[k]);
                const __m128 p = d4_finq(d4_rq(ls + 0x12868));
                const __m128 at = _mm_fmadd_ps(o[2], e8_sp(p, 2), _mm_fmadd_ps(o[1], e8_sp(p, 1), _mm_mul_ps(o[0], e8_sp(p, 0))));
                const __m128 w = _mm_sub_ps(_mm_add_ps(_mm_add_ps(o[3], v[3]), at), e8_fq(ls + G + 0xB0));
                uint8_t* m = ls + sp + 0x240;
                for (int k = 0; k < 3; k++) d4_wq(m + k * 16, _mm_castps_si128(o[k]));
                d4_wq(m + 48, _mm_castps_si128(e8_xyz(w, 1.0f)));
            }
            ctx->gpr[3] = vG; ctx->gpr[4] = spu_ai(spu_ai(vsp, 32), 544); ctx->gpr[5] = spu_ila(0x12840); ctx->gpr[6] = vD; ctx->gpr[7] = vT;
            ctx->gpr[8] = vB; ctx->gpr[9] = vR;
            if (ls[G + 772] != 0) {
                ctx->gpr[10] = v105; ctx->gpr[11] = v101;
                e8_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_0000B2C8, 0xB2C8, 0x1034C, vsp, 8);
            } else if (ls[G + 773] == 0) {
                ctx->gpr[10] = v105; ctx->gpr[11] = v101;
                e8_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_00009838, 0x9838, 0x10314, vsp, 8);
            } else {
                ctx->gpr[10] = e8_v(fresh); ctx->gpr[11] = v105; ctx->gpr[12] = v101;
                e8_call(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_0000C2F8, 0xC2F8, 0x101B4, vsp, 8);
            }
            ls = ctx->ls;
        }
        ctx->steps += 8;
        /* the next item */
        cur = next; list += 12; obj = obj1; tile = tile1;
        if (i == n) { next = rec1; i = 0xFFFFFFFFu; pc = 0x101DC; break; }
        i++;
        rec = rec1; rec1 = 1 - rec; next = list;
        if ((int32_t)n > (int32_t)i) {   /* start on the one after */
            tag = d4_r32(ls + sp + 432 + 4 * rec1);
            e8_get(ctx, step, tag, R + 21760 + 32 * rec1, d4_r32(ls + list + 4), 32);
            if (d4_r32(ls + list) != d4_r32(ls + cur)) {
                obj1 = (obj + 1) % 3;
                e8_get(ctx, step, tag, R + 21888 + 512 * obj1, d4_r32(ls + list), (d4_r32(ls + G + 1124) + 15) & ~15u);
            }
            if (d4_r32(ls + list + 8) != d4_r32(ls + cur + 8)) {
                tile1 = 1 - tile;
                e8_get(ctx, step, tag, R + 23424 + 32 * tile1, d4_r32(ls + list + 8), 32);
            }
        }
        if (step || SPU_LOOP_HOP_STOP(ctx)) { pc = 0xFBA8; break; }
    }
    ctx->gpr[1] = vsp;
    ctx->gpr[83] = e8_v(cur); ctx->gpr[90] = e8_v(next); ctx->gpr[91] = e8_v(list);
    ctx->gpr[85] = e8_v(rec << 2); ctx->gpr[86] = e8_v(rec << 5); ctx->gpr[88] = e8_v(rec1);
    ctx->gpr[89] = e8_v(obj); ctx->gpr[94] = e8_v(obj1); ctx->gpr[93] = e8_v(tile); ctx->gpr[92] = e8_v(tile1);
    ctx->gpr[96] = e8_v(i); ctx->gpr[99] = v99; ctx->gpr[100] = v100;
    return pc;
}

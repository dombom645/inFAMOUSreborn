/* local: native replacements for hot functions of jobmod_8be4e1baa334 (a mesh job: its visible-triangle compaction).
 * Hooked by ps3recomp/tools/spu_natives_apply.py; checked in game with SPU_NATIVE=2 (runtime/spu/spu_native.h).
 *
 * NATIVE 0x00004030 nat_8be4_4030 0
 */
#include "spu_native.h"

/* 0x4030 (leaf, no stack frame), r3 = base of the job's work area:
 *   n     = word at base+0x211B4        (index count; triangles = n / 3, by the multiply-high below)
 *   M     = quad at base+0x21180        (a 64-bit class mask in its first two words)
 *   class = byte at base+0x20000+i      (triangle i's class)
 *   index list (halfwords) at base+0x18000
 * For each triangle i: copy its three indices (halfwords 3i..3i+2) to halfwords k..k+2, one after the other (the
 * lists overlap, k <= 3i), then k += 3 if bit `class` of M (counted from the low end of its first 64 bits) is set.
 * Then the word at base+0x211B4 = k (the slot the lifted cwx picks from r1: slot 1 for an aligned r1).
 * Every LS access masks its address exactly as the lifted quadword accesses do; the halfword moves take the same
 * bytes the lifted rotate / insert sequence moves. r2..r12 (r3 = the result register) are computed by the same
 * helper calls as the lifted prologue; the loop temporaries (r13..r67, volatile) are not written back. */
static void nat_8be4_4030(spu_context* ctx)
{
    uint8_t* const spu_rc_ls = ctx->ls;
    const u128 r1 = ctx->gpr[1], r3in = ctx->gpr[3];
    const uint32_t base = r3in._u32[0];
    /* the lifted prologue: the count and the returned registers */
    const u128 r18 = spu_ls_read128(ctx, base + 0x211B4u);
    const u128 r17 = spu_iohl(spu_ilhu(0xAAAB), 0xAAAA), r16 = spu_iohl(spu_ilhu(0xAAAA), 0xAAAB);
    const u128 r23 = spu_ls_read128(ctx, base + 0x21180u);
    const u128 r15 = spu_rotqbyi(r18, 20);
    const u128 r12 = spu_mpyu(r15, r17), r11 = spu_mpyhhu(r15, r17), r10 = spu_mpyu(r15, r16), r4 = spu_mpyhhu(r15, r16);
    const u128 r8 = spu_shli(r12, 16), r7 = spu_rotmi(r12, -16), r6 = spu_shli(r11, 16), r5 = spu_rotmi(r11, -16);
    u128 r3 = spu_cg(r10, r8);
    const u128 r9 = spu_a(r10, r8);
    r3 = spu_addx(r4, r7, r3);
    u128 r2 = spu_cg(r9, r6);
    r2 = spu_addx(r3, r5, r2);
    const uint32_t cnt = spu_rotmi(r2, -1)._u32[0];

    uint32_t k = 0;
    if (cnt) {
        const uint64_t mask = ((uint64_t)r23._u32[0] << 32) | r23._u32[1];
        uint32_t p = base + 0x18000u;
        const uint32_t cls = base + 0x20000u, dst = base + 0x18000u;
        if (!(base & 1) && base < 0x10000u && cnt <= 0x1555u && base + 0x20000u + cnt <= SPU_LS_SIZE) {
            /* the usual case, nothing wraps: no branch in the loop. A triangle's slot never lies past the triangle itself
             * and is either that very place or a whole triangle before it, so reading all of it first is the same copy */
            uint8_t* const at = spu_rc_ls + dst; const uint8_t *q = at, *const c = spu_rc_ls + cls; size_t o = 0;
            for (uint32_t i = 0; i != cnt; i++, q += 6) {
                const uint32_t f = c[i]; uint32_t a; uint16_t b; memcpy(&a, q, 4); memcpy(&b, q + 4, 2);
                memcpy(at + o, &a, 4); memcpy(at + o + 4, &b, 2);
                o += 6u * (size_t)((mask >> (f & 63)) & (f < 64));
            }
            k = (uint32_t)(o / 2);
        } else if (!(base & 1)) {   /* every halfword even: plain 2-byte moves */
            for (uint32_t i = 0; i != cnt; i++, p += 6) {
                const uint32_t f = spu_rc_ls[(cls + i) & SPU_LS_MASK];
                const uint32_t d = dst + 2 * k;
                for (uint32_t j = 0; j < 6; j += 2) {
                    uint16_t h; memcpy(&h, spu_rc_ls + ((p + j) & SPU_LS_MASK), 2);
                    memcpy(spu_rc_ls + ((d + j) & SPU_LS_MASK), &h, 2);
                }
                if (f < 64 && ((mask >> f) & 1)) k += 3;
            }
        } else {                    /* odd base: the bytes the rotate (wrapping in its quad) and the even insert move */
            for (uint32_t i = 0; i != cnt; i++, p += 6) {
                const uint32_t f = spu_rc_ls[(cls + i) & SPU_LS_MASK];
                const uint32_t d = dst + 2 * k;
                for (uint32_t j = 0; j < 6; j += 2) {
                    const uint32_t a = (p + j) & SPU_LS_MASK, qa = a & ~0xFu;
                    const uint8_t b0 = spu_rc_ls[qa | (a & 15)], b1 = spu_rc_ls[qa | ((a + 1) & 15)];
                    const uint32_t b = (d + j) & SPU_LS_MASK, qb = (b & ~0xFu) | (b & 14);
                    spu_rc_ls[qb] = b0; spu_rc_ls[qb + 1] = b1;
                }
                if (f < 64 && ((mask >> f) & 1)) k += 3;
            }
        }
    }
    {   const uint32_t q = (base + 0x211B4u) & SPU_LS_MASK & ~0xFu, w = (r1._u32[0] + 0x211B4u) & 0xC;
        spu_rc_ls[q + w] = (uint8_t)(k >> 24); spu_rc_ls[q + w + 1] = (uint8_t)(k >> 16);
        spu_rc_ls[q + w + 2] = (uint8_t)(k >> 8); spu_rc_ls[q + w + 3] = (uint8_t)k; }
    ctx->gpr[2] = r2; ctx->gpr[3] = r3; ctx->gpr[4] = r4; ctx->gpr[5] = r5; ctx->gpr[6] = r6; ctx->gpr[7] = r7;
    ctx->gpr[8] = r8; ctx->gpr[9] = r9; ctx->gpr[10] = r10; ctx->gpr[11] = r11; ctx->gpr[12] = r12;
}

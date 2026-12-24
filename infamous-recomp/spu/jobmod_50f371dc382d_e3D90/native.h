/* local: native replacements for hot functions of the world-cull job (jobmod_50f371dc382d, image 205).
 * Hooked by ps3recomp/tools/spu_natives_apply.py; checked in game with SPU_NATIVE=2 (runtime/spu/spu_native.h).
 *
 * NATIVE 0x00004778 nat_50f3_4778 0x120
 * REGION 0x00004D70 nat_hand_50f3 0x4DF8 0x4E00
 *   (the command-stream loop: walk.h, by hand; SPU_NATIVE_OFF=hand_50f3 = the generated one in native_gen.h)
 */
#include "spu_native.h"
#include "lodx_v252.h"   /* v252 FADE: lodx252_step at the loop dispatch */

/* 0x4778: does the box r4 = {min @+0, max @+16} (w forced to 1) survive the plane tree at r3?
 * Nodes are 32 bytes: plane (nx, ny, nz, d) at +0, words W0 at +16 and W1 at +20 = forward offsets in 32-byte units
 * (0 = none). The first four nodes of the W1 chain must each have d <= max over the box of n.p (otherwise -> 0).
 * Then a walk from the fifth: box fully in front (min n.p - d > 0) -> follow W1 (none -> 1); straddling ->
 * remember W0 on a stack (if any) and follow W1 (none -> 1); fully behind -> follow W0, or pop (empty -> 0).
 * Float operations are the lifted ones, in the same order (same rounding, same SPU float rules). */
static inline int nat_50f3_4778_core(uint8_t* spu_rc_ls, uint32_t a3, uint32_t a4)
{
    const u128 ONE = spu_ilhu(0x3F80), M = spu_fsmbi(0xF), SPL = spu_ila(0x10203), Z = spu_il(0);
    const u128 bmax = spu_selb(spu_ls_read128(ctx, a4 + 0x10), ONE, M);
    const u128 bmin = spu_selb(spu_ls_read128(ctx, a4), ONE, M);
    uint32_t n = a3;
    int res = 1;
    for (int k = 0; k < 4; k++) {
        const u128 p = spu_ls_read128(ctx, n);
        const u128 pmax = spu_fm(p, bmax), pmin = spu_fm(p, bmin);
        const u128 hi = spu_selb(pmax, pmin, spu_fcgt(pmin, pmax));
        const u128 s = spu_fa(spu_fa(spu_shufb(hi, hi, SPL), spu_shufb(spu_rotqbyi(hi, 4), spu_rotqbyi(hi, 4), SPL)),
                              spu_shufb(spu_rotqbyi(hi, 8), spu_rotqbyi(hi, 8), SPL));
        const u128 d = spu_shufb(spu_rotqbyi(p, 12), spu_rotqbyi(p, 12), SPL);
        if (spu_fcgt(d, s)._u32[0]) res = 0;
        n += spu_ls_read128(ctx, n + 0x10)._u32[1] << 5;
    }
    if (res) {
        uint32_t stk[1024]; uint32_t sn = 0;
        for (;;) {
            const u128 p = spu_ls_read128(ctx, n);
            const u128 pmax = spu_fm(p, bmax), pmin = spu_fm(p, bmin);
            const u128 c = spu_fcgt(pmin, pmax);
            const u128 lo = spu_selb(pmin, pmax, c), hi = spu_selb(pmax, pmin, c);
            const u128 pw = spu_shufb(spu_rotqbyi(p, 12), spu_rotqbyi(p, 12), SPL);
            const u128 mind = spu_fa(spu_fa(spu_shufb(lo, lo, SPL), spu_shufb(spu_rotqbyi(lo, 4), spu_rotqbyi(lo, 4), SPL)),
                                     spu_shufb(spu_rotqbyi(lo, 8), spu_rotqbyi(lo, 8), SPL));
            const u128 maxd = spu_fa(spu_fa(spu_shufb(hi, hi, SPL), spu_shufb(spu_rotqbyi(hi, 4), spu_rotqbyi(hi, 4), SPL)),
                                     spu_shufb(spu_rotqbyi(hi, 8), spu_rotqbyi(hi, 8), SPL));
            const u128 dmin = spu_fs(mind, pw), dmax = spu_fs(maxd, pw);
            const u128 w = spu_ls_read128(ctx, n + 0x10);
            int front = spu_fcgt(dmin, Z)._u32[0] != 0;
            if (!front) {
                if (spu_fcgt(Z, dmax)._u32[0] == 0) {          /* straddling */
                    if (w._u32[0] != 0) stk[sn++ & 1023] = n + (w._u32[0] << 5);
                    front = 1;                                   /* then as in front: follow W1 */
                } else {                                         /* fully behind */
                    if (w._u32[0] != 0) { n += w._u32[0] << 5; continue; }
                    if (sn == 0) { res = 0; break; }
                    n = stk[--sn & 1023]; continue;
                }
            }
            if (w._u32[1] == 0) { res = 1; break; }
            n += w._u32[1] << 5;
        }
    }
    return res;
}
static void nat_50f3_4778(spu_context* ctx)
{
    ctx->gpr[3] = spu_il(nat_50f3_4778_core(ctx->ls, ctx->gpr[3]._u32[0], ctx->gpr[4]._u32[0]));
}

#include "native_gen.h"
#include "walk.h"

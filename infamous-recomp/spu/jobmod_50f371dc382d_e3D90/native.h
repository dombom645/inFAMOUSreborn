/* local: native replacements for hot functions of the world-cull job (jobmod_50f371dc382d, image 205).
 * Hooked by ps3recomp/tools/spu_natives_apply.py; checked in game with SPU_NATIVE=2 (runtime/spu/spu_native.h).
 *
 * NATIVE 0x00004778 nat_50f3_4778 0x120
 * INJECT 0x00004320 SORT_COPY
 * REGION 0x00004D70 nat_hand_50f3 0x4DF8 0x4E00
 *   (the command-stream loop: walk.h, by hand; SPU_NATIVE_OFF=hand_50f3 = the generated one in native_gen.h)
 */
#include "spu_native.h"
/* 0x4320, the end of the draw sort: item i (16 bytes: a key byte, then three words) goes to slot pos[key]++ of the
 * output, 12 bytes each. Every load and store in the original's order. SORT_COPY=0: off */
static __attribute__((noinline)) int sort_copy(spu_context* ctx)
{
    static int on = -1; if (__builtin_expect(on < 0, 0)) { const char* e = getenv("SORT_COPY"); on = !(e && *e == '0') && !(getenv("SPU_NATIVE") && atoi(getenv("SPU_NATIVE")) == 0); }
    uint8_t* const ls = ctx->ls;
    const uint32_t src = ctx->gpr[17]._u32[0] + ctx->gpr[21]._u32[0], pos = ctx->gpr[16]._u32[0], dst = ctx->gpr[18]._u32[0], n = ctx->gpr[20]._u32[0] - ctx->gpr[19]._u32[0];
    if (!on || (g_lab_sw & 16) || ((src | dst) & 3u) || (pos & 1u) || n - 1 >= 0x4000u || src > SPU_LS_SIZE - 16 * n || pos > SPU_LS_SIZE - 512u || dst >= SPU_LS_SIZE) return 0;
    const uint8_t* p = ls + src; uint8_t* const at = ls + pos;
    for (uint32_t i = 0; i < n; i++, p += 16) {
        uint16_t h; memcpy(&h, at + 2 * (size_t)p[0], 2); h = __builtin_bswap16(h);
        const uint32_t d = dst + 12u * h; const uint16_t h1 = __builtin_bswap16((uint16_t)(h + 1)); memcpy(at + 2 * (size_t)p[0], &h1, 2);
        uint32_t w;
        memcpy(&w, p + 8, 4);  memcpy(ls + ((d + 4) & SPU_LS_MASK), &w, 4);
        memcpy(&w, p + 4, 4);  memcpy(ls + (d & SPU_LS_MASK), &w, 4);
        memcpy(&w, p + 12, 4); memcpy(ls + ((d + 8) & SPU_LS_MASK), &w, 4);
    }
    return 1;
}
#define SORT_COPY(ctx) do { if (sort_copy(ctx)) { (ctx)->pc = 0x43D4; SPU_XFER(ctx, jobmod_50f371dc382d_e3D90_rc_spu_func_000043D4); } } while (0)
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

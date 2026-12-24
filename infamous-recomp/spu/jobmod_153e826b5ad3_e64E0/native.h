/* local: the lightning / scan job of jobmod_153e826b5ad3 (w0). 0x8438 draws one emitter; scan spam in traffic makes
 * ~210 calls a frame. lightning.h is that whole call written by hand in C, bit-identical to the lifted code
 * (s153_bench.c: 200 captured calls; s153_fuzz.c: altered ones; SPU_NATIVE=2: in game). The few kinds of emitter it
 * does not handle run the lifted code. Off with SPU_NATIVE_OFF=natc_153e.
 *
 * S153_CAP=<dir>:<skip>:<count> writes, for <count> calls after the first <skip>, the registers and local store before
 * and after each call to <dir>/cap_NNN.bin. Off by default: one getenv per run.
 *
 * NATIVE 0x00008438 natc_153e_8438 0x5B0
 */
#include "spu_native.h"
#include "lightning.h"

void jobmod_153e826b5ad3_e64E0_rc_spu_func_00008438(spu_context* ctx);

static __attribute__((noinline, cold)) void s153_lifted(spu_context* ctx)
{
    static long n;
    const long k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    if ((k & (k - 1)) == 0) fprintf(stderr, "[NATIVE] lightning: %ld emitters left to the lifted code\n", k);
    const uint32_t ret = ctx->gpr[0]._u32[0]; const int busy = s_spu_nat_busy;
    s_spu_nat_busy = 1;
    ctx->host_depth++; jobmod_153e826b5ad3_e64E0_rc_spu_func_00008438(ctx); spu_drain_call(ctx, ret); ctx->host_depth--;
    s_spu_nat_busy = busy;
}

static __attribute__((noinline, cold)) void s153_capture(spu_context* ctx, const char* dir, long k)
{
    uint8_t* in = (uint8_t*)malloc(SPU_LS_SIZE + sizeof ctx->gpr);
    memcpy(in, ctx->gpr, sizeof ctx->gpr); memcpy(in + sizeof ctx->gpr, ctx->ls, SPU_LS_SIZE);
    s153_lifted(ctx);
    char fn[300]; snprintf(fn, sizeof fn, "%s/cap_%03ld.bin", dir, k);
    FILE* f = fopen(fn, "wb");
    if (f) { fwrite(in, 1, SPU_LS_SIZE + sizeof ctx->gpr, f); fwrite(ctx->gpr, 1, sizeof ctx->gpr, f); fwrite(ctx->ls, 1, SPU_LS_SIZE, f); fclose(f); }
    free(in);
}

static void natc_153e_8438(spu_context* ctx)
{
    static int s_on = -1; static char s_dir[260]; static long s_skip, s_count; static volatile long s_n;
    if (__builtin_expect(s_on < 0, 0)) {
        const char* e = getenv("S153_CAP");
        int on = 0;   /* <dir> may hold a drive colon: split at the last two */
        const char* c2 = e ? strrchr(e, ':') : NULL; const char* c1 = c2 ? c2 - 1 : NULL;
        while (c1 && c1 > e && *c1 != ':') c1--;
        if (c2 && c1 > e && c1 - e < (long)sizeof s_dir) {
            memcpy(s_dir, e, c1 - e); s_dir[c1 - e] = 0; s_skip = atol(c1 + 1); s_count = atol(c2 + 1); on = 1;
            fprintf(stderr, "[S153] capturing %ld calls after %ld to %s\n", s_count, s_skip, s_dir);
        }
        s_on = on;
    }
    if (__builtin_expect(s_on, 0)) {
        const long k = __atomic_fetch_add(&s_n, 1, __ATOMIC_RELAXED) - s_skip;
        if (k >= 0 && k < s_count) { s153_capture(ctx, s_dir, k); return; }
    }
    s_spu_nat_void = 1;   /* r3 is a leftover there; the caller overwrites it unread */
    if (__builtin_expect(!lt_run(ctx), 0)) s153_lifted(ctx);
}

/* local: hand-written spark-trail loop for jobmod_885c18ea5ccd (w0: shockwave sparks on cars, debris in fights).
 * Same scheme as jobmod_d46637430ef9/native.h: hooks at the loop's head (first particle only) and at the code after it; SPU_NATIVE=2 compares,
 * TR885_CAP=<dir>:<every>:<count> captures inputs, SPU_NATIVE_OFF=trail_loop runs the lifted loop.
 *
 * INJECT 0x000064E0 TR885_ENTER
 * INJECT 0x00006F38 TR885_EXIT
 * INJECT_LABEL 0x000064E0 TR885_ENTER_M
 * INJECT_LABEL 0x00006F38 TR885_EXIT_M
 */
#pragma once
#include "spu_native.h"
#include "trail_loop.h"

void jobmod_tr88537430ef9_e5BB8_rc_spu_func_00006F38(spu_context* ctx);

typedef struct { uint8_t* ls; u128 g[128]; int pending, cap; long n; } tr885_pend;
static SPU_THREAD_LOCAL tr885_pend* s_tr885_p;
static int s_tr885_cap = -1; static char s_tr885_dir[260]; static long s_tr885_every, s_tr885_count; static volatile long s_tr885_n;
static int s_tr885_off;         /* bit i: off in LIVE_AB setting i */
static int s_tr885_mode = -1;   /* 0 lifted, 1 native, 2 check, 3 (TR885_CHECK=1 with SPU_NATIVE=1) native, with one call in SPU_NATIVE_EVERY run by the original and compared */

static __attribute__((noinline, cold)) void tr885_init(void)
{
    const char* e = getenv("TR885_CAP"); int cap = 0;
    const char* c2 = e ? strrchr(e, ':') : NULL; const char* c1 = c2 ? c2 - 1 : NULL;   /* <dir> may hold a drive colon */
    while (c1 && c1 > e && *c1 != ':') c1--;
    if (c2 && c1 > e && c1 - e < (long)sizeof s_tr885_dir) {
        memcpy(s_tr885_dir, e, c1 - e); s_tr885_dir[c1 - e] = 0; s_tr885_every = atol(c1 + 1); s_tr885_count = atol(c2 + 1); cap = 1;
        if (s_tr885_every < 1) s_tr885_every = 1;
        fprintf(stderr, "[TR885] capturing %ld calls, one in %ld, to %s\n", s_tr885_count, s_tr885_every, s_tr885_dir);
    }
    s_tr885_cap = cap;
    s_tr885_off = spu_native_offmask("trail_loop");
    { const int m = spu_native_mode(); s_tr885_mode = m == 1 && getenv("TR885_CHECK") ? 3 : m; }
}

static __attribute__((noinline, cold)) void tr885_stash(spu_context* ctx, int cap, long n)
{
    tr885_pend* P = s_tr885_p;
    if (!P) { P = (tr885_pend*)calloc(1, sizeof *P); if (!P) return; P->ls = (uint8_t*)malloc(2u * SPU_LS_SIZE); if (!P->ls) return; s_tr885_p = P; }
    memcpy(P->ls, ctx->ls, SPU_LS_SIZE); memcpy(P->g, ctx->gpr, sizeof P->g);
    if (!cap) {   /* check: run the native now, keep its result, put the input back */
        uint8_t* in = P->ls + SPU_LS_SIZE; SPU_ALIGN16 u128 gin[128];
        memcpy(in, P->ls, SPU_LS_SIZE); memcpy(gin, P->g, sizeof gin);
        const int ok = trail_particles(ctx);
        memcpy(P->ls, ctx->ls, SPU_LS_SIZE); memcpy(P->g, ctx->gpr, sizeof P->g);
        memcpy(ctx->ls, in, SPU_LS_SIZE); memcpy(ctx->gpr, gin, sizeof gin);
        if (!ok) return;
    }
    P->cap = cap; P->n = n; P->pending = 1;
}

static __attribute__((noinline, cold)) void tr885_compare(spu_context* ctx)
{
    static long nc, nb;
    tr885_pend* P = s_tr885_p; P->pending = 0;
    if (P->cap) {
        char fn[300]; snprintf(fn, sizeof fn, "%s/cap_%03ld.bin", s_tr885_dir, P->n);
        FILE* f = fopen(fn, "wb");
        if (f) { fwrite(P->g, 1, sizeof P->g, f); fwrite(P->ls, 1, SPU_LS_SIZE, f); fwrite(ctx->gpr, 1, sizeof P->g, f); fwrite(ctx->ls, 1, SPU_LS_SIZE, f); fclose(f); }
        return;
    }
    const int bad = trail_diff(ctx->gpr, ctx->ls, P->g, P->ls, nb < 20);
    const long c = __atomic_add_fetch(&nc, 1, __ATOMIC_RELAXED);
    if (bad) __atomic_add_fetch(&nb, 1, __ATOMIC_RELAXED);
    if ((c & 1023) == 0 || (c < 1024 && (c & (c - 1)) == 0)) fprintf(stderr, "[NATIVE] trail_loop: %ld calls checked, %ld mismatched\n", c, nb);
}

/* at the loop head on the first particle: 1 = the batch is done, go on at 0x6F38 */
static inline __attribute__((always_inline)) int tr885_enter(spu_context* ctx)
{
    static long k;
    if (__builtin_expect(s_tr885_mode < 0, 0)) tr885_init();
    if (__builtin_expect(s_tr885_cap, 0)) {
        if (s_tr885_n < s_tr885_every * s_tr885_count) {
            const long n = __atomic_fetch_add(&s_tr885_n, 1, __ATOMIC_RELAXED);
            if (n % s_tr885_every == 0) tr885_stash(ctx, 1, n / s_tr885_every); }
        return 0;
    }
    if (__builtin_expect(SPU_NATIVE_OFF_NOW(s_tr885_off), 0)) return 0;
    if (__builtin_expect(s_tr885_mode == 1, 1)) return trail_particles(ctx);
    if (s_tr885_mode >= 2 && (++k & (s_spu_nat_every - 1)) == 0) { tr885_stash(ctx, 0, 0); return 0; }
    return s_tr885_mode == 3 ? trail_particles(ctx) : 0;
}

/* r96 = particle index: 0 only on the first arrival at the loop head */
#define TR885_ENTER(ctx) do { if (spu__p32((ctx)->gpr[96]) == 0 && tr885_enter(ctx)) {                           \
        (ctx)->pc = 0x6F38; SPU_XFER(ctx, jobmod_885c18ea5ccd_e4AE8_rc_spu_func_00006F38); } } while (0)
#define TR885_EXIT(ctx) do { if (__builtin_expect(s_tr885_p && s_tr885_p->pending, 0)) tr885_compare(ctx); } while (0)
#define TR885_ENTER_M(ctx) do { if (spu__p32(r96) == 0) { u128* const _g = (ctx)->gpr;                           \
        _g[1] = r1; _g[82] = r82; _g[93] = r93; _g[94] = r94; _g[96] = r96; _g[97] = r97; _g[98] = r98; _g[99] = r99;  \
        _g[117] = r117; _g[118] = r118; _g[120] = r120; _g[125] = r125; TR885_CAPREGS                            \
        if (tr885_enter(ctx)) { r98 = _g[98]; r99 = _g[99]; r105 = _g[105]; r119 = _g[119]; goto loc_00006F38; } } } while (0)
#define TR885_CAPREGS _g[81] = r81; _g[85] = r85; _g[100] = r100; _g[102] = r102; _g[104] = r104; _g[108] = r108; _g[113] = r113; _g[95] = r95; _g[105] = r105; _g[119] = r119;
#define TR885_EXIT_M(ctx) do { if (__builtin_expect(s_tr885_p && s_tr885_p->pending, 0)) { u128* const _g = (ctx)->gpr; \
        _g[1] = r1; _g[82] = r82; _g[97] = r97; _g[98] = r98; _g[99] = r99; _g[105] = r105; _g[119] = r119; _g[125] = r125; tr885_compare(ctx); } } while (0)

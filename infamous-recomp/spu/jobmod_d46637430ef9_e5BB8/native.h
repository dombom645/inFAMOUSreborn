/* local: hand-written particle loop for jobmod_d46637430ef9 (w0: ages, moves, culls and draws one emitter's
 * particles; the biggest particle job in fights and scan spam next to the lightning job 153e).
 *
 * The loop is 0x69F0..0x69DC inside the function 0x6118. The hooks sit at its head, in the separate function and in the
 * copy merged into 0x6118 (the usual way in; registers are locals there, the _M macros save and reload them): on the
 * first particle of a call they run d466_particles() (d466_loop.h, plain C) for the whole batch and continues at 0x72D8, the code after
 * the loop. Anything the C version does not handle (d466_loop.h says what) runs the lifted loop instead.
 * Off with SPU_NATIVE_OFF=d466_loop (or SPU_NATIVE=0).
 *
 * SPU_NATIVE=2, every SPU_NATIVE_EVERY-th call: the C version runs on a copy, the lifted loop then runs for real, and
 * at 0x72D8 everything the code after the loop reads and all local store (the dead stack frame aside) is compared.
 * D466_CAP=<dir>:<every>:<count> writes each <every>-th call's registers and local store at the loop's entry and
 * exit (lifted loop) to <dir>/cap_NNN.bin for d466_bench.c.
 *
 * INJECT 0x000069F0 D466_ENTER
 * INJECT 0x000072D8 D466_EXIT
 * INJECT_LABEL 0x000069F0 D466_ENTER_M
 * INJECT_LABEL 0x000072D8 D466_EXIT_M
 */
#pragma once
#include "spu_native.h"
#include "d466_loop.h"

void jobmod_d46637430ef9_e5BB8_rc_spu_func_000072D8(spu_context* ctx);

typedef struct { uint8_t* ls; u128 g[128]; int pending, cap; long n; } d466_pend;
static SPU_THREAD_LOCAL d466_pend* s_d466_p;
static int s_d466_cap = -1; static char s_d466_dir[260]; static long s_d466_every, s_d466_count; static volatile long s_d466_n;
static int s_d466_off;         /* bit i: off in LIVE_AB setting i */
static int s_d466_mode = -1;   /* 0 lifted, 1 native, 2 check */

static __attribute__((noinline, cold)) void d466_init(void)
{
    const char* e = getenv("D466_CAP"); int cap = 0;
    const char* c2 = e ? strrchr(e, ':') : NULL; const char* c1 = c2 ? c2 - 1 : NULL;   /* <dir> may hold a drive colon */
    while (c1 && c1 > e && *c1 != ':') c1--;
    if (c2 && c1 > e && c1 - e < (long)sizeof s_d466_dir) {
        memcpy(s_d466_dir, e, c1 - e); s_d466_dir[c1 - e] = 0; s_d466_every = atol(c1 + 1); s_d466_count = atol(c2 + 1); cap = 1;
        if (s_d466_every < 1) s_d466_every = 1;
        fprintf(stderr, "[D466] capturing %ld calls, one in %ld, to %s\n", s_d466_count, s_d466_every, s_d466_dir);
    }
    s_d466_cap = cap;
    s_d466_off = spu_native_offmask("d466_loop");
    s_d466_mode = spu_native_mode();
}

static __attribute__((noinline, cold)) void d466_stash(spu_context* ctx, int cap, long n)
{
    d466_pend* P = s_d466_p;
    if (!P) { P = (d466_pend*)calloc(1, sizeof *P); if (!P) return; P->ls = (uint8_t*)malloc(2u * SPU_LS_SIZE); if (!P->ls) return; s_d466_p = P; }
    memcpy(P->ls, ctx->ls, SPU_LS_SIZE); memcpy(P->g, ctx->gpr, sizeof P->g);
    if (!cap) {   /* check: run the native now, keep its result, put the input back */
        uint8_t* in = P->ls + SPU_LS_SIZE; SPU_ALIGN16 u128 gin[128];
        memcpy(in, P->ls, SPU_LS_SIZE); memcpy(gin, P->g, sizeof gin);
        const int ok = d466_particles(ctx);
        memcpy(P->ls, ctx->ls, SPU_LS_SIZE); memcpy(P->g, ctx->gpr, sizeof P->g);
        memcpy(ctx->ls, in, SPU_LS_SIZE); memcpy(ctx->gpr, gin, sizeof gin);
        if (!ok) return;
    }
    P->cap = cap; P->n = n; P->pending = 1;
}

static __attribute__((noinline, cold)) void d466_compare(spu_context* ctx)
{
    static long nc, nb;
    d466_pend* P = s_d466_p; P->pending = 0;
    if (P->cap) {
        char fn[300]; snprintf(fn, sizeof fn, "%s/cap_%03ld.bin", s_d466_dir, P->n);
        FILE* f = fopen(fn, "wb");
        if (f) { fwrite(P->g, 1, sizeof P->g, f); fwrite(P->ls, 1, SPU_LS_SIZE, f); fwrite(ctx->gpr, 1, sizeof P->g, f); fwrite(ctx->ls, 1, SPU_LS_SIZE, f); fclose(f); }
        return;
    }
    const int bad = d466_diff(ctx->gpr, ctx->ls, P->g, P->ls, nb < 20);
    const long c = __atomic_add_fetch(&nc, 1, __ATOMIC_RELAXED);
    if (bad) __atomic_add_fetch(&nb, 1, __ATOMIC_RELAXED);
    if ((c & 1023) == 0 || (c < 1024 && (c & (c - 1)) == 0)) fprintf(stderr, "[NATIVE] d466_loop: %ld calls checked, %ld mismatched\n", c, nb);
}

/* at the loop head on the first particle: 1 = the batch is done, go on at 0x72D8 */
static inline __attribute__((always_inline)) int d466_enter(spu_context* ctx)
{
    static long k;
    if (__builtin_expect(s_d466_mode < 0, 0)) d466_init();
    if (__builtin_expect(s_d466_cap, 0)) {
        if (s_d466_n < s_d466_every * s_d466_count) {
            const long n = __atomic_fetch_add(&s_d466_n, 1, __ATOMIC_RELAXED);
            if (n % s_d466_every == 0) d466_stash(ctx, 1, n / s_d466_every); }
        return 0;
    }
    if (__builtin_expect(SPU_NATIVE_OFF_NOW(s_d466_off), 0)) return 0;
    if (__builtin_expect(s_d466_mode == 1, 1)) return d466_particles(ctx);
    if (s_d466_mode == 2 && (++k & (s_spu_nat_every - 1)) == 0) d466_stash(ctx, 0, 0);
    return 0;
}

/* r89 = particle index: 0 only on the first arrival at the loop head */
#define D466_ENTER(ctx) do { if (spu__p32((ctx)->gpr[89]) == 0 && d466_enter(ctx)) {                            \
        (ctx)->pc = 0x72D8; SPU_XFER(ctx, jobmod_d46637430ef9_e5BB8_rc_spu_func_000072D8); } } while (0)
#define D466_EXIT(ctx) do { if (__builtin_expect(s_d466_p && s_d466_p->pending, 0)) d466_compare(ctx); } while (0)
#define D466_ENTER_M(ctx) do { if (spu__p32(r89) == 0) { u128* const _g = (ctx)->gpr;                            \
        _g[1] = r1; _g[84] = r84; _g[85] = r85; _g[88] = r88; _g[89] = r89; _g[100] = r100; _g[101] = r101;      \
        _g[105] = r105; _g[111] = r111; _g[112] = r112; _g[117] = r117; _g[118] = r118; _g[119] = r119;          \
        _g[120] = r120; _g[124] = r124; _g[125] = r125; _g[126] = r126; _g[127] = r127;                          \
        if (d466_enter(ctx)) { r100 = _g[100]; r101 = _g[101]; r112 = _g[112]; goto loc_000072D8; } } } while (0)
#define D466_EXIT_M(ctx) do { if (__builtin_expect(s_d466_p && s_d466_p->pending, 0)) { u128* const _g = (ctx)->gpr; \
        _g[1] = r1; _g[85] = r85; _g[88] = r88; _g[100] = r100; _g[101] = r101; _g[112] = r112; d466_compare(ctx); } } while (0)

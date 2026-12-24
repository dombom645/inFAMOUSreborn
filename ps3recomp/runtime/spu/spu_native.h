/* spu_native.h -- local: hand-written native replacements for hot lifted SPU functions, with an in-game checker.
 *
 * A module's native.h defines `static void nat_XXXX(spu_context*)` functions and lists them as
 *     NATIVE <addr> <native fn> <stack frame bytes>
 * lines; ps3recomp/tools/spu_natives_apply.py includes it in the module's spu_recomp_rc.c / spu_recomp_mg.c and puts
 * SPU_NATIVE_HOOK(...) at the top of each listed function. Only PURE functions qualify: they read and write local
 * store and registers, nothing else (no channels, DMA, calls into the runtime).
 *
 * A native does what the function does, up to its return: it sets the result registers the SPU ABI returns (r3) and
 * writes what the function writes to local store, except its own stack frame below the caller's r1. The hook then
 * returns exactly as the lifted SPU_RET would.
 *
 * SPU_NATIVE=0 (default) original code only; 1 natives; 2 check: every SPU_NATIVE_EVERY-th call (power of two,
 * default 64) runs the original AND the native on the same input, compares r1, r3 and all local store outside the
 * stack frame, logs mismatches as [NATIVE] lines, and keeps the ORIGINAL's result (the game is unaffected); the
 * other calls run the original. A summary per native is logged every 1024 checks.
 *
 * Probes (any hooked function, and functions listed as `PROBE <addr> <name>` lines, which get only this):
 *   SPU_PROBE=1                time every call of every hooked function, whatever version runs (the native under
 *                              SPU_NATIVE=1, else the original, called as a nested SPU call), callees included; logs
 *                              [PROBE] lines every 10 s: calls, ms, us per call.
 *   SPU_PROBE_SLOW=<name>:<pct> after every call of the functions whose name contains <name>, spin <pct>% of that
 *                              call's own measured time (implies SPU_PROBE=1). The critical-path test: if making a
 *                              function slower costs no fps, making it faster gains none. */
#ifndef SPU_NATIVE_H
#define SPU_NATIVE_H
#include "spu_context.h"
#include "ps3emu/ps3_lab.h"   /* LIVE_AB: natives switched off in some settings */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*spu_native_fn)(spu_context*);

static int s_spu_nat_mode = -1, s_spu_nat_every = 64;
static SPU_THREAD_LOCAL int s_spu_nat_busy;
static SPU_THREAD_LOCAL int s_spu_nat_void;   /* a native sets it: no result in r3, the check skips r3 (for that call) */
static SPU_THREAD_LOCAL uint32_t s_spu_nat_skip, s_spu_nat_skipn;   /* a native sets them: local store the check leaves out (a spare slot the original scribbles on), for that call */
static int s_spu_probe;                 /* SPU_PROBE / SPU_PROBE_SLOW set (read with the mode) */
static char s_spu_probe_slow[64];       /* SPU_PROBE_SLOW name part */
static uint32_t s_spu_probe_pct;
static double s_spu_probe_hz = 1e9;
static void spu_probe_init(void);

static inline int spu_native_mode(void)
{
    if (__builtin_expect(s_spu_nat_mode < 0, 0)) {
        const char* e = getenv("SPU_NATIVE"); const char* v = getenv("SPU_NATIVE_EVERY");
        int ev = v ? atoi(v) : 64; if (ev < 1) ev = 1;
        while (ev & (ev - 1)) ev &= ev - 1;
        s_spu_nat_every = ev;
        s_spu_nat_mode = e ? atoi(e) : 0;
        fprintf(stderr, "[NATIVE] SPU natives mode %d (0 original, 1 native, 2 check 1 in %d)\n", s_spu_nat_mode, ev);
        spu_probe_init();
    }
    return s_spu_nat_mode;
}

/* ---- outside calls of generated procedures (ps3recomp/tools/spu_procgen.py) ----
 * A natp_* procedure calls lifted functions that are not native (DMA helpers, callbacks) through
 * spu_native_ext_call(). The module's native.h lists them as `EXTERN <addr>` lines; spu_natives_apply.py puts
 * SPU_NATIVE_EXTERN first in each. Check mode (spu_native_check) must not run them twice (a second DMA PUT or a
 * callback would act on the game twice), so: while the original runs, each outside call at the top level is made
 * for real and its exit state (registers, local store) is recorded; while the native then runs on the same input,
 * each outside call compares its entry state (registers and local store) with the original's and replays the
 * recorded exit state instead of calling. */
#define SPU_EXT_MAX 24
typedef struct { uint32_t pc; SPU_ALIGN16 u128 gin[128]; SPU_ALIGN16 u128 gout[128]; uint8_t* lsin; uint8_t* lsout; } spu_ext_rec;
typedef struct { int mode, n, i, bad, over, depth; uint32_t fb; spu_ext_rec r[SPU_EXT_MAX]; } spu_ext_log;   /* fb: bottom of the checked native's frame */   /* mode 1 record, 2 replay */
static SPU_THREAD_LOCAL spu_ext_log* s_spu_ext;
/* What the check compares, by the SPU calling convention: hand-written natives (stage 2b) do not reproduce the
 * original's scratch registers or the dead stack below r1, and nothing may depend on them. At an outside call:
 * r0, r1 and the argument registers r3..r10, and
 * local store except up to SPU_DEAD_STACK bytes below r1; at return, local store likewise below the frame. The
 * callee-saved registers are not inputs (a callee only saves and restores them) and are not compared. A hand-written
 * native sets s_spu_ext_args to the callee's argument count for one call (0x10A18 takes 2). */
#define SPU_DEAD_STACK 0x2000u
static SPU_THREAD_LOCAL int s_spu_ext_args = 8;
/* a hand-written loop native sets this: only the preferred words of argument and live registers are compared */
static SPU_THREAD_LOCAL int s_spu_loop_abi;
/* a hand-written native that does not keep its locals in its SPU frame sets the frame's size for an outside call */
static SPU_THREAD_LOCAL uint32_t s_spu_ext_frame;
static inline int spu_ext_cmp_reg(int r) { return r < 2 || (r >= 3 && r < 3 + s_spu_ext_args); }

static __attribute__((noinline, cold)) void spu_ext_record_lr(spu_ext_log* L, spu_context* ctx, spu_native_fn self, uint32_t pc, int lr);
static inline void spu_ext_record_l(spu_ext_log* L, spu_context* ctx, spu_native_fn self, uint32_t pc) { spu_ext_record_lr(L, ctx, self, pc, 0); }
/* lr: the register the caller put the return address in (brsl $lr) */
static __attribute__((noinline, cold)) void spu_ext_record_lr(spu_ext_log* L, spu_context* ctx, spu_native_fn self, uint32_t pc, int lr)
{
    spu_ext_rec* R = L->n < SPU_EXT_MAX ? &L->r[L->n] : NULL;
    if (R) {
        if (!R->lsin) { R->lsin = (uint8_t*)malloc(SPU_LS_SIZE); R->lsout = (uint8_t*)malloc(SPU_LS_SIZE); }
        R->pc = pc; memcpy(R->gin, ctx->gpr, sizeof R->gin); memcpy(R->lsin, ctx->ls, SPU_LS_SIZE);
    } else L->over = 1;
    const uint32_t ret = ctx->gpr[lr]._u32[0];
    L->depth++;
    ctx->host_depth++; self(ctx); spu_drain_call(ctx, ret); ctx->host_depth--;
    L->depth--;
    if (R) { memcpy(R->gout, ctx->gpr, sizeof R->gout); memcpy(R->lsout, ctx->ls, SPU_LS_SIZE); L->n++; }
}
static inline void spu_ext_record(spu_context* ctx, spu_native_fn self, uint32_t pc) { spu_ext_record_l(s_spu_ext, ctx, self, pc); }
/* first in each EXTERN function: while the original runs in check mode, a top-level call is recorded */
#define SPU_NATIVE_EXTERN(ctx, SELF, PC) do {                                                               \
        if (__builtin_expect(s_spu_ext != NULL, 0) && s_spu_ext->mode == 1 && s_spu_ext->depth == 0) {     \
            spu_ext_record((ctx), (SELF), (PC)); SPU_RET(ctx); }                                            \
    } while (0)

static __attribute__((noinline, cold)) void spu_ext_replay_l(spu_ext_log* L, spu_context* ctx, uint32_t pc)
{
    if (L->i >= L->n) { if (L->bad++ < 1) fprintf(stderr, "[NATIVE] outside call to 0x%X #%d: the original made only %d\n", pc, L->i, L->n); L->i++; return; }
    spu_ext_rec* R = &L->r[L->i++];
    int nb = 0;
    if (R->pc != pc) { fprintf(stderr, "[NATIVE] outside call #%d: native calls 0x%X, original called 0x%X\n", L->i - 1, pc, R->pc); nb++; }
    for (int r = 0; r < 128; r++)
        if (spu_ext_cmp_reg(r) && memcmp(&ctx->gpr[r], &R->gin[r], s_spu_loop_abi ? 4 : 16)) {
            if (nb < 4) fprintf(stderr, "[NATIVE] outside call #%d to 0x%X: r%d native %08X %08X %08X %08X original %08X %08X %08X %08X\n",
                L->i - 1, pc, r, ctx->gpr[r]._u32[0], ctx->gpr[r]._u32[1], ctx->gpr[r]._u32[2], ctx->gpr[r]._u32[3],
                R->gin[r]._u32[0], R->gin[r]._u32[1], R->gin[r]._u32[2], R->gin[r]._u32[3]);
            nb++;
        }
    /* skipped: the dead stack below r1 and, for a call from deeper down, the frames between it and the checked
     * native's own (a callee's frame slots it has not written yet hold leftovers, and the outside call gets no
     * pointer into them) */
    const uint32_t r1 = ctx->gpr[1]._u32[0] & SPU_LS_MASK;
    const uint32_t dlo = (r1 - SPU_DEAD_STACK) & SPU_LS_MASK;
    const uint32_t dn = SPU_DEAD_STACK + (L->fb > r1 ? L->fb - r1 : 0) + s_spu_ext_frame;
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16)
        if (((a - dlo) & SPU_LS_MASK) >= dn && memcmp(ctx->ls + a, R->lsin + a, 16)) { if (nb < 6) { const uint32_t* x = (const uint32_t*)(ctx->ls + a); const uint32_t* y = (const uint32_t*)(R->lsin + a);
              fprintf(stderr, "[NATIVE] outside call #%d to 0x%X: LS 0x%05X differs (ret %05X sp %05X) native %08X %08X %08X %08X original %08X %08X %08X %08X\n", L->i - 1, pc, a,
                      ctx->gpr[0]._u32[0], ctx->gpr[1]._u32[0], x[0], x[1], x[2], x[3], y[0], y[1], y[2], y[3]); } nb++; }
    if (nb) L->bad++;
    memcpy(ctx->gpr, R->gout, sizeof R->gout); memcpy(ctx->ls, R->lsout, SPU_LS_SIZE);   /* the original's exit state */
}
static inline void spu_ext_replay(spu_context* ctx, uint32_t pc) { spu_ext_replay_l(s_spu_ext, ctx, pc); }
/* a generated procedure's call of a lifted function (the lift's own call sequence, or a replay in check mode) */
static inline void spu_native_ext_call(spu_context* ctx, spu_native_fn fn, uint32_t pc, uint32_t ret)
{
    if (__builtin_expect(s_spu_ext != NULL, 0) && s_spu_ext->mode == 2) { spu_ext_replay(ctx, pc); return; }
    int32_t si = (int32_t)ctx->image_id;
    ctx->host_depth++; fn(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; spu_img_restore(ctx, si);
}

/* SPU_NATIVE_FUZZ=<n> with SPU_NATIVE=2: each checked call is repeated n times on changed inputs (numbers in local store
 * that look like floats are flipped, scaled, zeroed...; a module can add its own changes: s_spu_nat_fuzzer), original
 * against native. Only for natives without outside calls. SPU_NATIVE_SEED picks other changes; SPU_NATIVE_POISON=1:
 * the ranges a native leaves out of the check (s_spu_nat_skip) are filled with junk, to show that nothing reads them. */
extern SPU_THREAD_LOCAL uint32_t g_spu_frag_delta;
static SPU_THREAD_LOCAL const uint8_t* s_spu_nat_fuzz_in; static SPU_THREAD_LOCAL char s_spu_nat_fuzz_note[120];
static void (*s_spu_nat_fuzzer)(spu_context* ctx, const char* name, uint32_t (*rnd)(void));
static SPU_THREAD_LOCAL uint32_t s_spu_rnd = 0;
static uint32_t spu_nat_rnd(void) { uint32_t x = s_spu_rnd; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return s_spu_rnd = x; }
static uint32_t spu_nat_fuzz_word(uint32_t w)
{
    const uint32_t r = spu_nat_rnd();
    switch (r & 7) {
    case 0: return w ^ 0x80000000u;
    case 1: return r & 8 ? 0 : 0x80000000u;
    case 2: return w ^ (r >> 9 & 0x7FFFFF);                     /* another number of the same size */
    case 3: return w + 0x01000000u; case 4: return w - 0x01000000u;    /* times, over 4 */
    case 5: return (w & 0x80000000u) | 0x3F800000u;
    case 6: return w ^ (r >> 8 & 7);                            /* the last bits */
    default: return (w & 0x80000000u) | (0x3E000000u + (r >> 7)); /* somewhere from 0.1 to 8 */
    }
}
static __attribute__((noinline, cold)) void spu_native_fuzz(spu_context* ctx, spu_native_fn nat, spu_native_fn self, uint32_t frame, const char* name, const uint8_t* ls_in, const u128* g_in)
{
    static int n_fuzz = -1; static uint32_t seed;
    if (n_fuzz < 0) { const char* e = getenv("SPU_NATIVE_FUZZ"); const char* d = getenv("SPU_NATIVE_SEED"); seed = d ? (uint32_t)atoi(d) : 1; n_fuzz = e ? atoi(e) : 0; }
    if (!n_fuzz) return;
    if (!s_spu_rnd) s_spu_rnd = seed * 2654435761u | 1;
    static SPU_THREAD_LOCAL uint8_t* buf; if (!buf && !(buf = (uint8_t*)malloc(2u * SPU_LS_SIZE))) return;
    static struct { const char* name; long n, bad; } st[64]; int k = 0;
    while (k < 63 && st[k].name && strcmp(st[k].name, name)) k++;
    st[k].name = name;
    uint8_t *in = buf, *ref = buf + SPU_LS_SIZE; SPU_ALIGN16 u128 g0[128], g1[128];
    const uint32_t ret = g_in[0]._u32[0], sp = g_in[1]._u32[0] & SPU_LS_MASK, code = g_spu_frag_delta & SPU_LS_MASK;
    for (int it = 0; it < n_fuzz; it++) {
        memcpy(ctx->ls, ls_in, SPU_LS_SIZE); memcpy(ctx->gpr, g_in, sizeof g0);
        const uint32_t odds = (const uint32_t[]){ 3, 15, 63, 0xFFFFFFFFu }[it & 3];
        if (odds != 0xFFFFFFFFu) for (uint32_t a = 0xEC00; a < SPU_LS_SIZE; a += 4) {
            uint32_t w; memcpy(&w, ctx->ls + a, 4); w = __builtin_bswap32(w); const uint32_t m = w & 0x7FFFFFFFu;
            if (m < 0x36000000u || m > 0x49000000u || ((a - code) & SPU_LS_MASK) < 0x8000u) continue;
            if (spu_nat_rnd() >> 7 & odds) continue;
            w = __builtin_bswap32(spu_nat_fuzz_word(w)); memcpy(ctx->ls + a, &w, 4);
        }
        s_spu_nat_fuzz_in = ls_in; if (s_spu_nat_fuzzer) s_spu_nat_fuzzer(ctx, name, spu_nat_rnd);
        memcpy(in, ctx->ls, SPU_LS_SIZE); memcpy(g0, ctx->gpr, sizeof g0);
        s_spu_nat_busy = 1; ctx->host_depth++; self(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; s_spu_nat_busy = 0;
        memcpy(ref, ctx->ls, SPU_LS_SIZE); memcpy(g1, ctx->gpr, sizeof g1);
        memcpy(ctx->ls, in, SPU_LS_SIZE); memcpy(ctx->gpr, g0, sizeof g0);
        s_spu_nat_void = 0; s_spu_nat_skipn = 0; nat(ctx);
        int nb = memcmp(&ctx->gpr[1], &g1[1], 16) != 0 || (!s_spu_nat_void && memcmp(&ctx->gpr[3], &g1[3], 16) != 0);
        const uint32_t lo = (sp - frame - SPU_DEAD_STACK) & SPU_LS_MASK;
        for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16) {
            if (((a - lo) & SPU_LS_MASK) < frame + SPU_DEAD_STACK || ((a - s_spu_nat_skip) & SPU_LS_MASK) < s_spu_nat_skipn || !memcmp(ctx->ls + a, ref + a, 16)) continue;
            if (nb++ < 2 && st[k].bad < 6) { char t[120]; int n = 0; const uint8_t* v[3] = { in + a, ref + a, ctx->ls + a };
                for (int j = 0; j < 3; j++) for (int q = 0; q < 16; q++) n += snprintf(t + n, sizeof t - (size_t)n, "%02X%s", v[j][q], q == 15 ? " " : (q & 3) == 3 ? "." : "");
                fprintf(stderr, "[FUZZ] %s differs at %05X (r3 %08X %08X, kind %d): before / original / native: %s%s\n", name, a, g0[3]._u32[0], g0[3]._u32[1], it & 3, t, s_spu_nat_fuzz_note); }
        }
        st[k].n++; st[k].bad += nb != 0;
    }
    if ((st[k].n & 1023) < (long)n_fuzz) fprintf(stderr, "[FUZZ] %s: %ld changed inputs, %ld mismatched\n", name, st[k].n, st[k].bad);
}

static __attribute__((noinline, cold)) int spu_native_check(spu_context* ctx, spu_native_fn nat, spu_native_fn self,
                                                            uint32_t frame, const char* name, long* checked, long* bad)
{
    static SPU_THREAD_LOCAL uint8_t* buf;
    if (!buf) { buf = (uint8_t*)malloc(2u * SPU_LS_SIZE); if (!buf) return 0; }
    uint8_t* ls_in = buf; uint8_t* ls_ref = buf + SPU_LS_SIZE;
    SPU_ALIGN16 u128 g_in[128], g_ref[128];
    memcpy(ls_in, ctx->ls, SPU_LS_SIZE); memcpy(g_in, ctx->gpr, sizeof g_in);
    const uint32_t ret = ctx->gpr[0]._u32[0], sp = ctx->gpr[1]._u32[0] & SPU_LS_MASK;
    /* the original, as a call from here */
    if (!s_spu_ext) s_spu_ext = (spu_ext_log*)calloc(1, sizeof *s_spu_ext);
    spu_ext_log* L = s_spu_ext;
    L->mode = 1; L->n = L->i = L->bad = L->over = L->depth = 0;
    s_spu_nat_busy = 1;
    ctx->host_depth++; self(ctx); spu_drain_call(ctx, ret); ctx->host_depth--;
    s_spu_nat_busy = 0;
    L->mode = 0;
    const uint32_t pc_ref = ctx->pc;
    memcpy(ls_ref, ctx->ls, SPU_LS_SIZE); memcpy(g_ref, ctx->gpr, sizeof g_ref);
    /* the native, on the same input */
    memcpy(ctx->ls, ls_in, SPU_LS_SIZE); memcpy(ctx->gpr, g_in, sizeof g_in);
    int nbad = 0;
    if (L->over) {   /* too many outside calls to replay: not checked */
        memcpy(ctx->ls, ls_ref, SPU_LS_SIZE); memcpy(ctx->gpr, g_ref, sizeof g_ref); ctx->pc = pc_ref;
        return 1;
    }
    L->mode = 2; L->fb = (sp - frame) & SPU_LS_MASK;
    s_spu_nat_void = 0; s_spu_nat_skipn = 0;
    nat(ctx);
    L->mode = 0;
    if (L->i != L->n) { if (*bad < 20) fprintf(stderr, "[NATIVE] %s: native made %d outside calls, original %d\n", name, L->i, L->n); nbad++; }
    if (L->bad) nbad++;
    for (int r = 1; r <= (s_spu_nat_void ? 1 : 3); r += 2)
        if (memcmp(&ctx->gpr[r], &g_ref[r], 16)) {
            if (*bad < 20) fprintf(stderr, "[NATIVE] %s MISMATCH r%d: native %08X %08X %08X %08X original %08X %08X %08X %08X (in r3 %08X r4 %08X)\n",
                name, r, ctx->gpr[r]._u32[0], ctx->gpr[r]._u32[1], ctx->gpr[r]._u32[2], ctx->gpr[r]._u32[3],
                g_ref[r]._u32[0], g_ref[r]._u32[1], g_ref[r]._u32[2], g_ref[r]._u32[3], g_in[3]._u32[0], g_in[4]._u32[0]);
            nbad++;
        }
    const uint32_t lo = (sp - frame - SPU_DEAD_STACK) & SPU_LS_MASK;
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16) {
        if (((a - lo) & SPU_LS_MASK) < frame + SPU_DEAD_STACK) continue;   /* its own frame and the dead stack below */
        if (((a - s_spu_nat_skip) & SPU_LS_MASK) < s_spu_nat_skipn) continue;
        if (memcmp(ctx->ls + a, ls_ref + a, 16)) {
            if (*bad < 20 && nbad < 4) fprintf(stderr, "[NATIVE] %s MISMATCH LS 0x%05X (in r3 %08X r4 %08X)\n", name, a, g_in[3]._u32[0], g_in[4]._u32[0]);
            if (*bad < 20 && nbad < 4) { char t[120]; int n = 0; const uint8_t* v[3] = { ls_in + a, ls_ref + a, ctx->ls + a };
                for (int j = 0; j < 3; j++) for (int k = 0; k < 16; k++) n += snprintf(t + n, sizeof t - (size_t)n, "%02X%s", v[j][k], k == 15 ? " " : (k & 3) == 3 ? "." : "");
                fprintf(stderr, "[NATIVE]     before / original / native: %s (more in r3: %08X %08X %08X)\n", t, g_in[3]._u32[1], g_in[3]._u32[2], g_in[3]._u32[3]); }
            nbad++;
        }
    }
    if (!L->n) spu_native_fuzz(ctx, nat, self, frame, name, ls_in, g_in);
    /* keep the original's result */
    memcpy(ctx->ls, ls_ref, SPU_LS_SIZE); memcpy(ctx->gpr, g_ref, sizeof g_ref); ctx->pc = pc_ref;
    long c = __atomic_add_fetch(checked, 1, __ATOMIC_RELAXED);
    if (nbad) __atomic_add_fetch(bad, 1, __ATOMIC_RELAXED);
    if ((c & 1023) == 0 || (c < 1024 && (c & (c - 1)) == 0)) fprintf(stderr, "[NATIVE] %s: %ld checked, %ld mismatched\n", name, c, *bad);
    return 1;
}

#include <time.h>
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#include <immintrin.h>
typedef struct { long calls; uint64_t ticks; int64_t next; int slow; } spu_probe_stat;   /* next: report tsc; slow -1 = unresolved */

static double spu_probe_wall(void) { struct timespec t; timespec_get(&t, TIME_UTC); return (double)t.tv_sec + t.tv_nsec * 1e-9; }
static void spu_probe_init(void)
{
    const char* p = getenv("SPU_PROBE"); const char* sl = getenv("SPU_PROBE_SLOW");
    s_spu_probe = (p && atoi(p)) || (sl && *sl);
    if (sl && *sl) {
        const char* c = strchr(sl, ':'); size_t n = c ? (size_t)(c - sl) : strlen(sl);
        if (n >= sizeof s_spu_probe_slow) n = sizeof s_spu_probe_slow - 1;
        memcpy(s_spu_probe_slow, sl, n); s_spu_probe_slow[n] = 0;
        s_spu_probe_pct = c ? (uint32_t)atoi(c + 1) : 100;
    }
    if (!s_spu_probe) return;
    {   const double w0 = spu_probe_wall(); const uint64_t t0 = __rdtsc(); double w;
        do w = spu_probe_wall(); while (w - w0 < 0.02);               /* 20 ms, once per module: the tsc rate */
        s_spu_probe_hz = (double)(__rdtsc() - t0) / (w - w0); }
    if (s_spu_probe_slow[0]) fprintf(stderr, "[PROBE] timing hooked SPU functions, slowing '%s' by %u%% (tsc %.0f MHz)\n", s_spu_probe_slow, s_spu_probe_pct, s_spu_probe_hz * 1e-6);
    else fprintf(stderr, "[PROBE] timing hooked SPU functions (tsc %.0f MHz)\n", s_spu_probe_hz * 1e-6);
}

/* runs the native (nat != NULL) or the original as a nested call, timed; then the optional slowdown and the report */
static __attribute__((noinline)) void spu_probe_call(spu_context* ctx, spu_native_fn nat, spu_native_fn self,
                                                     spu_probe_stat* st, const char* name)
{
    if (__builtin_expect(st->slow < 0, 0))
        st->slow = (s_spu_probe_slow[0] && strstr(name, s_spu_probe_slow)) ? (int)s_spu_probe_pct : 0;
    const uint64_t t0 = __rdtsc();
    if (nat) nat(ctx);
    else { const uint32_t ret = ctx->gpr[0]._u32[0]; ctx->host_depth++; self(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; }
    const uint64_t t1 = __rdtsc(), dt = t1 - t0;
    if (st->slow) { const uint64_t end = t1 + dt * (uint64_t)st->slow / 100u; while (__rdtsc() < end) _mm_pause(); }
    __atomic_add_fetch(&st->calls, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&st->ticks, dt, __ATOMIC_RELAXED);
    int64_t nx = __atomic_load_n(&st->next, __ATOMIC_RELAXED);
    const int64_t want = (int64_t)t1 + (int64_t)(s_spu_probe_hz * 10.0);
    if (nx == 0) { __atomic_compare_exchange_n(&st->next, &nx, want, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED); return; }
    if ((int64_t)t1 < nx || !__atomic_compare_exchange_n(&st->next, &nx, want, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    const long c0 = __atomic_exchange_n(&st->calls, 0, __ATOMIC_RELAXED);
    const uint64_t k0 = __atomic_exchange_n(&st->ticks, 0, __ATOMIC_RELAXED);
    const double ms = k0 * 1e3 / s_spu_probe_hz;
    if (st->slow) fprintf(stderr, "[PROBE] %s %s: %ld calls, %.1f ms (%.2f us/call), slowed +%d%%\n", name, nat ? "native" : "original",
                          c0, ms, c0 ? ms * 1e3 / c0 : 0.0, st->slow);
    else fprintf(stderr, "[PROBE] %s %s: %ld calls, %.1f ms (%.2f us/call)\n", name, nat ? "native" : "original",
                 c0, ms, c0 ? ms * 1e3 / c0 : 0.0);
}
#define SPU__PROBE(ctx, NAT, SELF, NAME) do {                                                               \
        static spu_probe_stat _ps = {0, 0, 0, -1}; static SPU_THREAD_LOCAL int _pin;                        \
        if (!_pin && !s_spu_nat_busy) { _pin = 1; spu_probe_call((ctx), (NAT), (SELF), &_ps, (NAME)); _pin = 0; SPU_RET(ctx); } \
    } while (0)
/* a PROBE line: timing / slowdown only */
#define SPU_NATIVE_PROBE(ctx, SELF, NAME) do {                                                              \
        spu_native_mode();                                                                                  \
        if (__builtin_expect(s_spu_probe != 0, 0)) SPU__PROBE(ctx, NULL, SELF, NAME);                      \
    } while (0)

/* SPU_NATIVE_OFF=<s1>,<s2>,...: natives whose name contains one of these run the original (A/B per module) */
static __attribute__((noinline, cold)) int spu_native_off(const char* name)
{
    const char* e = getenv("SPU_NATIVE_OFF");
    if (!e || !*e) return 0;
    while (*e) {   /* no strtok: several SPU threads may get here at once */
        char t[64]; size_t n = strcspn(e, ",");
        if (n && n < sizeof t) { memcpy(t, e, n); t[n] = 0;
            if (strstr(name, t)) { fprintf(stderr, "[NATIVE] %s off (SPU_NATIVE_OFF)\n", name); return 1; } }
        e += n; if (*e) e++;
    }
    return 0;
}
/* bit i: off in LIVE_AB setting i (bit 0 alone counts without LIVE_AB) */
static __attribute__((noinline, cold)) int spu_native_offmask(const char* name)
{
    return spu_native_off(name) ? 0x7FFFFFFF : ps3_lab_offmask(name);
}
#define SPU_NATIVE_OFF_NOW(mask) (((mask) >> g_lab_arm) & 1)
#define SPU_NATIVE_HOOK(ctx, NAT, SELF, FRAME) do {                                                        \
        static int _noff = -1;                                                                              \
        if (__builtin_expect(_noff < 0, 0)) _noff = spu_native_offmask(#NAT);                                   \
        const int _nm = SPU_NATIVE_OFF_NOW(_noff) ? 0 : spu_native_mode();                                                      \
        if (__builtin_expect(s_spu_probe != 0, 0)) SPU__PROBE(ctx, _nm == 1 ? NAT : NULL, SELF, #NAT);     \
        if (_nm && !s_spu_nat_busy) {                                                                       \
            if (_nm == 1) { NAT(ctx); SPU_RET(ctx); }                                                       \
            static long _nn, _nc, _nb;                                                                      \
            if (_nm == 2 && (++_nn & (s_spu_nat_every - 1)) == 0 &&                                         \
                spu_native_check((ctx), NAT, SELF, (FRAME), #NAT, &_nc, &_nb)) SPU_RET(ctx);                \
        }                                                                                                   \
    } while (0)

/* ---- regions (ps3recomp/tools/spu_natgen.py): a native for a lifted loop, entered at a chunk ----
 * NAT(ctx, step) runs the region from its entry chunk and returns the pc where the lifted code continues (the entry
 * itself = "this one is not native, run the lifted chunk"). step = 1 stops after one trip, at the region's STOP pc.
 * The hook goes first in the entry chunk's rc function; spu_natives_apply.py adds an XFER for each exit pc.
 * Check mode, every SPU_NATIVE_EVERY-th entry: one native trip runs on a copy and its result is kept aside; the
 * lifted code then runs the same trip for real, and the hook at the STOP chunk compares r1, r80..r127 and local
 * store (except up to 2 KB below r1: callee frames) against it. */
typedef uint32_t (*spu_native_region_fn)(spu_context*, int);
typedef struct { uint8_t* ls; u128 g[128]; int pending; uint32_t sp, op, a82; const char* name; long* nc; long* nb; } spu_nat_pend;
static SPU_THREAD_LOCAL spu_nat_pend* s_spu_nat_pend;
/* a hand-written region says here (each checked trip) what it leaves out on purpose: registers the code after the
 * region never reads (dead) or reads only word 0 of (word0), bit i = r80+i; and a scratch area of local store */
typedef struct { uint64_t dead, word0; uint32_t ls_lo, ls_n; } spu_nat_loose;
static SPU_THREAD_LOCAL spu_nat_loose s_spu_nat_loose;

static __attribute__((noinline, cold)) void spu_native_region_check(spu_context* ctx, spu_native_region_fn nat,
                                                                   uint32_t self, uint32_t stop, const char* name,
                                                                   long* checked, long* bad, long* other)
{
    spu_nat_pend* P = s_spu_nat_pend;
    if (!P) { P = (spu_nat_pend*)calloc(1, sizeof *P); if (!P) return; P->ls = (uint8_t*)malloc(2u * SPU_LS_SIZE); if (!P->ls) return; s_spu_nat_pend = P; }
    if (P->pending) { fprintf(stderr, "[NATIVE] %s: a checked trip never reached 0x%X (op %u at 0x%05X)\n", P->name, stop, P->op, P->a82); P->pending = 0; }
    uint8_t* ls_in = P->ls + SPU_LS_SIZE;
    SPU_ALIGN16 u128 g_in[128];
    memcpy(ls_in, ctx->ls, SPU_LS_SIZE); memcpy(g_in, ctx->gpr, sizeof g_in);
    memset(&s_spu_nat_loose, 0, sizeof s_spu_nat_loose);
    const uint32_t pc = nat(ctx, 1);
    if (pc != stop) {   /* not a native trip (the entry = not handled): nothing to compare */
        if (pc != self) fprintf(stderr, "[NATIVE] %s: step left the region at 0x%X\n", name, pc);
        memcpy(ctx->ls, ls_in, SPU_LS_SIZE); memcpy(ctx->gpr, g_in, sizeof g_in);
        __atomic_add_fetch(other, 1, __ATOMIC_RELAXED);
        return;
    }
    memcpy(P->ls, ctx->ls, SPU_LS_SIZE); memcpy(P->g, ctx->gpr, sizeof P->g);
    memcpy(ctx->ls, ls_in, SPU_LS_SIZE); memcpy(ctx->gpr, g_in, sizeof g_in);
    P->pending = 1; P->sp = g_in[1]._u32[0] & SPU_LS_MASK; P->name = name; P->nc = checked; P->nb = bad;
    P->a82 = g_in[82]._u32[0] & SPU_LS_MASK; P->op = ctx->ls[P->a82];
}

static __attribute__((noinline, cold)) void spu_native_region_compare(spu_context* ctx)
{
    spu_nat_pend* P = s_spu_nat_pend;
    P->pending = 0;
    int nbad = 0;
    const spu_nat_loose L = s_spu_nat_loose;
    for (int r = 1; r < 128; r = (r == 1 ? 80 : r + 1))
        if (!(r >= 80 && (L.dead >> (r - 80) & 1u)) &&
            memcmp(&ctx->gpr[r]._u32[0], &P->g[r]._u32[0], r >= 80 && (L.word0 >> (r - 80) & 1u) ? 4 : 16)) {
            if (*P->nb < 30) fprintf(stderr, "[NATIVE] %s MISMATCH op %u at 0x%05X: r%d native %08X %08X %08X %08X original %08X %08X %08X %08X\n",
                P->name, P->op, P->a82, r, P->g[r]._u32[0], P->g[r]._u32[1], P->g[r]._u32[2], P->g[r]._u32[3],
                ctx->gpr[r]._u32[0], ctx->gpr[r]._u32[1], ctx->gpr[r]._u32[2], ctx->gpr[r]._u32[3]);
            nbad++;
        }
    const uint32_t lo = (P->sp - 0x800u) & SPU_LS_MASK;
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16) {
        if (((a - lo) & SPU_LS_MASK) < 0x800u || ((a - L.ls_lo) & SPU_LS_MASK) < L.ls_n) continue;
        if (memcmp(ctx->ls + a, P->ls + a, 16)) {
            if (*P->nb < 30 && nbad < 6) fprintf(stderr, "[NATIVE] %s MISMATCH op %u at 0x%05X: LS 0x%05X\n", P->name, P->op, P->a82, a);
            nbad++;
        }
    }
    long c = __atomic_add_fetch(P->nc, 1, __ATOMIC_RELAXED);
    if (nbad) __atomic_add_fetch(P->nb, 1, __ATOMIC_RELAXED);
    if ((c & 1023) == 0) fprintf(stderr, "[NATIVE] %s: %ld trips checked, %ld mismatched\n", P->name, c, *P->nb);
}

/* first in the entry chunk: in mode 1 leaves the macro only when the lifted chunk must run (pc == SELF); the caller
 * (spu_natives_apply.py) follows it with the exit switch on _nat_pc */
#define SPU_NATIVE_REGION_ENTER(ctx, NAT, SELF, STOP)                                                       \
    uint32_t _nat_pc = (SELF);                                                                              \
    { const int _nm = spu_native_mode();                                                                    \
      if (_nm == 1) _nat_pc = NAT(ctx, 0);                                                                  \
      else if (_nm == 2 && !s_spu_nat_busy) {                                                               \
          static long _nn, _nc, _nb, _no;                                                                   \
          if ((++_nn & (s_spu_nat_every - 1)) == 0)                                                        \
              spu_native_region_check((ctx), NAT, (SELF), (STOP), #NAT, &_nc, &_nb, &_no);                  \
      } }
/* first in the STOP chunk */
#define SPU_NATIVE_REGION_STOP(ctx)                                                                         \
    { if (__builtin_expect(s_spu_nat_mode == 2, 0) && s_spu_nat_pend && s_spu_nat_pend->pending)            \
          spu_native_region_compare(ctx); }


/* ---- loops (ps3recomp/tools/spu_loopgen.py): a native for a job's main loop, entered at its head chunk ----
 * Unlike a region, a loop issues DMA, waits on tags and calls lifted procedures (spu_loop_call). NAT(ctx, step) runs
 * from the head and returns the pc where the lifted code continues (the head itself = not handled; SPU_NATIVE_HALTED
 * = the SPU halted); step = 1 returns at the next hop back to the head (one item). The hook (SPU_NATIVE_LOOP_ENTER)
 * goes first in the head chunk's function; spu_natives_apply.py adds an XFER for each exit pc (`LOOP` lines).
 * Every hop makes SPU_XFER's checks: a pending SPU interrupt or the slow per-hop hook ends the native there.
 * Check mode (SPU_NATIVE=2), every SPU_NATIVE_EVERY-th entry: the LIFTED item runs for real while the top-level calls
 * of the functions listed as `LOOPCALL <addr>` (SPU_NATIVE_LOOPCALL) are recorded; at the next entry of the head its
 * result is put aside, the input restored and one native item run, replaying the recorded calls (each call's entry
 * state compared) instead of making them, so nothing acts on the game twice; then all registers and local store
 * (except the dead stack below r1) are compared and the lifted result is kept. The native's own DMA GETs do run
 * again (they only copy into local store). */
#define SPU_NATIVE_HALTED 0xFFFFFFFFu
#define SPU_LOOP_HOP_STOP(ctx)                                                                              \
    (((g_spu_tlc_slow | (int)g_spu_stack_reset_n) != 0) | (g_yz_lockstep_on != 0) |                          \
     ((ctx)->int_enable && ((ctx)->event_status & (ctx)->event_mask)))
#define SPU_LOOP_ENTRY_OK(ctx) (!SPU_LOOP_HOP_STOP(ctx))
static SPU_THREAD_LOCAL spu_ext_log* s_spu_loop_ext;
/* a native loop's call of a lifted function: the lift's own call sequence, or a replay in check mode */
static inline void spu_loop_call(spu_context* ctx, spu_native_fn fn, uint32_t pc, uint32_t ret)
{
    spu_ext_log* L = s_spu_loop_ext;
    if (__builtin_expect(L != NULL, 0) && L->mode == 2) { spu_ext_replay_l(L, ctx, pc); return; }
    int32_t si = (int32_t)ctx->image_id;
    ctx->host_depth++; fn(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; spu_img_restore(ctx, si);
}
/* first in each LOOPCALL function: while a checked lifted item runs, a top-level call is recorded */
#define SPU_NATIVE_LOOPCALL(ctx, SELF, PC) SPU_NATIVE_LOOPCALL_LR(ctx, SELF, PC, 0)
#define SPU_NATIVE_LOOPCALL_LR(ctx, SELF, PC, LR) do {   /* LR: the callers' link register */                 \
        spu_ext_log* _L = s_spu_loop_ext;                                                                   \
        if (__builtin_expect(_L != NULL, 0) && _L->mode == 1 && _L->depth == 0) {                           \
            spu_ext_record_lr(_L, (ctx), (SELF), (PC), (LR)); SPU_RET_REG(ctx, LR); }                       \
    } while (0)
typedef struct { uint8_t* ls_in; uint8_t* ls_ref; SPU_ALIGN16 u128 g_in[128]; SPU_ALIGN16 u128 g_ref[128];
                 int pending; uint32_t ie_in; } spu_loop_pend;
static SPU_THREAD_LOCAL spu_loop_pend* s_spu_loop_pend;
static __attribute__((noinline, cold)) void spu_native_loop_check(spu_context* ctx, spu_native_region_fn nat, uint32_t self,
                                                                 const char* name, long* nn, long* checked, long* bad, long* other)
{
    spu_loop_pend* P = s_spu_loop_pend;
    if (!P) {
        P = (spu_loop_pend*)calloc(1, sizeof *P); if (!P) return;
        P->ls_in = (uint8_t*)malloc(2u * SPU_LS_SIZE); if (!P->ls_in) return; P->ls_ref = P->ls_in + SPU_LS_SIZE;
        s_spu_loop_pend = P;
    }
    if (!s_spu_loop_ext) { s_spu_loop_ext = (spu_ext_log*)calloc(1, sizeof *s_spu_loop_ext); if (!s_spu_loop_ext) return; }
    spu_ext_log* L = s_spu_loop_ext;
    if (P->pending) {   /* this entry ends the checked lifted item */
        P->pending = 0; L->mode = 0; s_spu_nat_busy = 0;
        if (L->over) { __atomic_add_fetch(other, 1, __ATOMIC_RELAXED); goto start; }
        memcpy(P->ls_ref, ctx->ls, SPU_LS_SIZE); memcpy(P->g_ref, ctx->gpr, sizeof P->g_ref);
        const uint32_t ie_ref = ctx->int_enable;
        memcpy(ctx->ls, P->ls_in, SPU_LS_SIZE); memcpy(ctx->gpr, P->g_in, sizeof P->g_in); ctx->int_enable = P->ie_in;
        const uint32_t sp = P->g_in[1]._u32[0] & SPU_LS_MASK;
        L->mode = 2; L->i = 0; L->bad = 0; L->fb = sp;
        s_spu_nat_busy = 1; s_spu_loop_abi = 0;
        const uint32_t pc = nat(ctx, 1);
        const int abi = s_spu_loop_abi;   /* by the calling convention: r1 and r83..r127, preferred words */
        s_spu_nat_busy = 0; L->mode = 0; s_spu_loop_abi = 0;
        if (pc != self) {   /* the native item left the loop (so did the lifted one): not compared */
            __atomic_add_fetch(other, 1, __ATOMIC_RELAXED);
        } else {
            int nb = 0;
            if (L->i != L->n) { if (*bad < 20) fprintf(stderr, "[NATIVE] %s: native made %d calls, original %d\n", name, L->i, L->n); nb++; }
            if (L->bad) nb++;
            for (int r = abi; r < 128; r = abi && r == 1 ? 83 : r + 1)
                if (memcmp(&ctx->gpr[r], &P->g_ref[r], abi ? 4 : 16)) {
                    if (*bad < 20) fprintf(stderr, "[NATIVE] %s MISMATCH r%d: native %08X %08X %08X %08X original %08X %08X %08X %08X\n", name, r,
                        ctx->gpr[r]._u32[0], ctx->gpr[r]._u32[1], ctx->gpr[r]._u32[2], ctx->gpr[r]._u32[3],
                        P->g_ref[r]._u32[0], P->g_ref[r]._u32[1], P->g_ref[r]._u32[2], P->g_ref[r]._u32[3]);
                    nb++;
                }
            if (ctx->int_enable != ie_ref) { if (*bad < 20) fprintf(stderr, "[NATIVE] %s MISMATCH int_enable\n", name); nb++; }
            const uint32_t lo = (sp - SPU_DEAD_STACK) & SPU_LS_MASK;
            for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16) {
                if (((a - lo) & SPU_LS_MASK) < SPU_DEAD_STACK) continue;
                if (memcmp(ctx->ls + a, P->ls_ref + a, 16)) {
                    if (*bad < 20 && nb < 6) fprintf(stderr, "[NATIVE] %s MISMATCH LS 0x%05X\n", name, a);
                    nb++;
                }
            }
            const long c = __atomic_add_fetch(checked, 1, __ATOMIC_RELAXED);
            if (nb) __atomic_add_fetch(bad, 1, __ATOMIC_RELAXED);
            if ((c & 1023) == 0 || (c < 1024 && (c & (c - 1)) == 0))
                fprintf(stderr, "[NATIVE] %s: %ld items checked, %ld mismatched, %ld not compared\n", name, c, *bad, *other);
        }
        memcpy(ctx->ls, P->ls_ref, SPU_LS_SIZE); memcpy(ctx->gpr, P->g_ref, sizeof P->g_ref); ctx->int_enable = ie_ref;
    }
start:
    if (s_spu_nat_busy || (++*nn & (s_spu_nat_every - 1)) != 0) return;
    memcpy(P->ls_in, ctx->ls, SPU_LS_SIZE); memcpy(P->g_in, ctx->gpr, sizeof P->g_in); P->ie_in = ctx->int_enable;
    L->mode = 1; L->n = L->i = L->bad = L->over = L->depth = 0;
    s_spu_nat_busy = 1;   /* the item's own natives run their originals: the reference is the lift */
    P->pending = 1;
}
#define SPU_NATIVE_LOOP_ENTER(ctx, NAT, SELF)                                                               \
    uint32_t _nat_pc = (SELF);                                                                              \
    { static int _noff = -1;                                                                                \
      if (__builtin_expect(_noff < 0, 0)) _noff = spu_native_offmask(#NAT);                                     \
      const int _nm = SPU_NATIVE_OFF_NOW(_noff) ? 0 : spu_native_mode();                                                        \
      if (_nm == 1) _nat_pc = NAT(ctx, 0);                                                                  \
      else if (_nm == 2) { static long _nn, _nc, _nb, _no;                                                  \
          spu_native_loop_check((ctx), NAT, (SELF), #NAT, &_nn, &_nc, &_nb, &_no); } }

/* ---- lock-line natives (local 2026-12-15) ----
 * Handwritten natives for functions that issue GETLLAR / PUTLLC (and plain DMA). A module's native.h lists them as
 *     ATOMIC <addr> <native fn> <link register>
 * and spu_natives_apply.py puts SPU_NATIVE_HOOK_LL(ctx, fn, self, lr) at the top of the function. NAT(ctx, dry)
 * returns 1 when it ran the function up to its return (`bi $r<lr>`), 0 when it declines (nothing changed; the
 * original runs). Plain DMA goes through the same inline channel calls the lifted code makes (spu_wrch / spu_rdch).
 * The line ops go through the spu_ll_* helpers below: what spu_mfc_atomic does in PS3_FAST_RUNTIME with its
 * diagnostics off (spu_ll_native_ok), with the same stripe lock, reservation, coherency registry, word-wise commit,
 * notify, commit hook and spin backoff, minus the channel calls and checks on the way. spu_ll_gate declines under
 * every switch that changes that path (PS3_AB, LANEPROF runs, lockstep, FTL / sync watches, SPURS_PM_SLOW, ...).
 *
 * spu_ll_rmw runs a GETLLAR .. PUTLLC retry loop on ONE line with only local-store work in between (F) while
 * holding the line's stripe lock from the read to the commit. PPU stores into a reserved line and the other SPUs'
 * line ops take that lock too, so the line cannot change in between and no reservation needs to be registered: the
 * PUTLLC cannot fail, and the other lanes' reservations on the line are broken once (at the commit) instead of by
 * every half-done GETLLAR of the line. The exception is a GETLLAR that the spin backoff would count as an identical
 * re-poll (it may yield or sleep there, on its reservation): that one goes the two-step way like the original.
 *
 * Check mode (SPU_NATIVE=2), every SPU_NATIVE_EVERY-th call: the original runs for real with its GETLLARs / PUTLLCs
 * recorded (spu_llrec.h). The native then runs dry on the same registers, local store and MFC registers, taking each
 * line and status from the record instead of guest memory (its plain GETs too: spu_llrec_get),
 * and must issue the same line ops and end with the same 128 registers, MFC registers and local store (except the
 * dead stack below r1). The original's result is kept. */
#include "spu_llrec.h"
#include "spu_laneprof.h"
#include "spu_coherency.h"   /* stripe locks, reservation registry */
/* (vm_base, g_vm_page_bitmap, s_coh_bitmap / s_coh_armed, g_ftl_line, g_spu_async_task_tls: spu_dmalane.h) */
extern volatile int g_abx;
extern uint32_t g_barrier_sync_watch;
extern void (*g_spu_line_commit_hook)(uint32_t line);
extern volatile long g_spu_putllc_conflicts;

static int s_spu_ll_ok = -1;
/* 1 = the line-op natives may run now (everything here is a global or ctx flag; read once per call) */
static inline int spu_ll_gate(const spu_context* ctx)
{
    if (__builtin_expect(s_spu_ll_ok < 0, 0)) s_spu_ll_ok = spu_ll_native_ok();
    return s_spu_ll_ok && !g_ab_mask && !(g_abx & 0x400000) && !g_yz_lockstep_on && !g_spu_lp.on && !g_spu_pmslow_pct &&
           g_ftl_line + 1u <= 1u && !g_barrier_sync_watch && !g_spu_async_task_tls && g_spu_wrch_fast_pub > 0 &&
           !g_spu_tlc_slow && !ctx->int_enable && vm_base;
}
/* 1 = line ea (128-aligned) is one the runtime has reserved before (so the PPU stores into it under its stripe lock)
 * and its page is committed; otherwise the original runs and does the first-time work. */
static inline int spu_ll_line_ok(uint32_t ea)
{
    const uint32_t l = ea >> 7, pg = ea >> 16;
    return s_coh_armed && ((s_coh_bitmap[l >> 3] >> (l & 7)) & 1u) && ((g_vm_page_bitmap[pg >> 3] >> (pg & 7)) & 1u);
}

/* check mode: the next recorded line op, which must be `cmd` on line ea (else the log is marked bad, NULL) */
static inline const spu_llrec* spu_ll_pop(uint32_t cmd, uint32_t ea)
{
    spu_llrec_log* L = g_spu_llrec;
    if (!L || L->mode != 2) return 0;
    if (L->i >= L->n) { L->bad |= 1; return 0; }
    const spu_llrec* r = &L->r[L->i++];
    if (r->cmd != cmd || r->ea != ea) { L->bad |= 2; return 0; }
    return r;
}

/* LLSTAT=1: counters (spu_llrec.h); one global test when off */
#define SPU_LLS_ADD(k, n) do { if (__builtin_expect(g_spu_llstat_on, 0)) spu_llstat_slot()->v[(k)] += (n); } while (0)
static inline __attribute__((always_inline)) void spu_ll_lock(uint32_t ea)
{
    if (__builtin_expect(!g_spu_llstat_on, 1)) { spu_lockline_lock_ea(ea); return; }
    const unsigned long long t0 = __rdtsc();
    spu_lockline_lock_ea(ea);
    const unsigned long long d = __rdtsc() - t0;
    spu_llstat* s = spu_llstat_slot();
    s->v[LLS_T_LOCK] += d; s->v[LLS_N_LOCK]++;
    if (d > 2000) s->v[LLS_T_LOCK_SLOW] += d;   /* waited (an uncontended take is ~50-100 cycles) */
}
static inline __attribute__((always_inline)) void spu_ll_bo(spu_context* ctx, uint32_t ea, const uint8_t* line)
{
    if (__builtin_expect(!g_spu_llstat_on, 1)) { spu_ll_backoff(ctx, ea, line); return; }
    const unsigned long long t0 = __rdtsc();
    spu_ll_backoff(ctx, ea, line);
    spu_llstat_slot()->v[LLS_T_BACKOFF] += __rdtsc() - t0;
}

/* GETLLAR of line ea into LS lsa (spu_mfc_atomic: the v215 re-poll, else lock, reserve, read, snapshot, backoff).
 * 0 = done (atomic_stat 4), -1 = dry run off the record. */
static inline int spu_ll_getllar(spu_context* ctx, uint32_t ea, uint32_t lsa, int dry)
{
    uint8_t* const ls = ctx->ls + (lsa & SPU_LS_MASK);
    if (dry) {
        const spu_llrec* r = spu_ll_pop(MFC_GETLLAR_CMD, ea);
        if (!r) return -1;
        memcpy(ls, r->line, MFC_ATOMIC_LINE); ctx->atomic_stat = r->stat;
        return 0;
    }
    const uint8_t* const mem = vm_base + ea;
    if (ctx->resv_valid && ctx->resv_ea == ea && memcmp(mem, ctx->resv_line, MFC_ATOMIC_LINE) == 0) {
        memcpy(ls, ctx->resv_line, MFC_ATOMIC_LINE); ctx->atomic_stat = 4;
        SPU_LLS_ADD(LLS_N_LLAR_REPOLL, 1);
        return 0;
    }
    SPU_LLS_ADD(LLS_N_LLAR_FULL, 1);
    spu_ll_lock(ea);
    spu_coh_reserve(ctx, ea);
    memcpy(ls, mem, MFC_ATOMIC_LINE);
    memcpy(ctx->resv_line, ls, MFC_ATOMIC_LINE);
    ctx->resv_ea = ea; ctx->resv_valid = 1; ctx->atomic_stat = 4;
    spu_lockline_unlock_ea(ea);
    spu_ll_bo(ctx, ea, ctx->resv_line);
    return 0;
}

/* spu_putllc_commit (PUTLLC_DIFF on): CAS each word the SPU changed (ls vs old) from old to new; on a conflict roll
 * back the words already written and fail. 1 = committed. */
static inline int spu_ll_commit(uint8_t* mem, const uint8_t* ls, const uint8_t* old)
{
    uint32_t chg = 0;
    for (int q = 0; q < 8; q++) {
        const __m128i a = _mm_loadu_si128((const __m128i*)(ls + q * 16)), b = _mm_loadu_si128((const __m128i*)(old + q * 16));
        chg |= (uint32_t)(~_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(a, b))) & 15) << (q * 4);
    }
    uint32_t* const m = (uint32_t*)mem;
    uint32_t done = 0;
    for (uint32_t c = chg; c; c &= c - 1) {
        const int i = __builtin_ctz(c);
        uint32_t nw, ow; memcpy(&nw, ls + i * 4, 4); memcpy(&ow, old + i * 4, 4);
        if (__atomic_compare_exchange_n(&m[i], &ow, nw, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) { done |= 1u << i; continue; }
        for (uint32_t d = done; d; d &= d - 1) {
            const int k = __builtin_ctz(d);
            uint32_t n2, o2; memcpy(&n2, ls + k * 4, 4); memcpy(&o2, old + k * 4, 4);
            __atomic_compare_exchange_n(&m[k], &n2, o2, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        }
        __atomic_add_fetch(&g_spu_putllc_conflicts, 1, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}

/* PUTLLC of LS lsa to line ea (spu_mfc_atomic). Returns the status: 0 success, 1 failure; -1 = dry run off the record. */
static inline int spu_ll_putllc(spu_context* ctx, uint32_t ea, uint32_t lsa, int dry)
{
    const uint8_t* const ls = ctx->ls + (lsa & SPU_LS_MASK);
    if (dry) {
        const spu_llrec* r = spu_ll_pop(MFC_PUTLLC_CMD, ea);
        if (!r) return -1;
        if (memcmp(r->line, ls, MFC_ATOMIC_LINE)) g_spu_llrec->bad |= 4;   /* offered a different line */
        ctx->atomic_stat = r->stat;
        return (int)r->stat;
    }
    uint8_t* const mem = vm_base + ea;
    spu_ll_lock(ea);
    uint32_t st = 1;
    if (ctx->resv_valid && ctx->resv_ea == ea && memcmp(mem, ctx->resv_line, MFC_ATOMIC_LINE) == 0) {
        if (spu_ll_commit(mem, ls, ctx->resv_line)) { ctx->resv_valid = 0; spu_coh_notify_write(ea); st = 0; }
        else ctx->resv_valid = 0;
    }
    ctx->atomic_stat = st;
    ctx->resv_valid = 0;
    spu_coh_release(ctx);
    spu_lockline_unlock_ea(ea);
    SPU_LLS_ADD(st ? LLS_N_PUT_FAIL : LLS_N_PUT_OK, 1);
    if (st == 0 && g_spu_line_commit_hook) g_spu_line_commit_hook(ea);
    return (int)st;
}

/* GETLLAR .. PUTLLC retry loop on line ea <-> LS lsa around F. F sees the GETLLAR's line in local store and
 * ctx->atomic_stat = 4, does the function's local-store and register work, and returns 1 = PUTLLC the line (from the
 * GETLLAR again while that fails) or 0 = no PUTLLC (return keeping the GETLLAR's reservation). *put_st gets each
 * PUTLLC's status (0 / 1) as it completes. Returns 0, or -1 when a dry run went off the record. See the block comment
 * above for the single-hold path. */
typedef int (*spu_ll_fn)(spu_context* ctx, void* a);
static inline __attribute__((always_inline)) int spu_ll_rmw(spu_context* ctx, uint32_t ea, uint32_t lsa, int dry,
                                                            spu_ll_fn F, void* a, uint32_t* put_st)
{
    if (dry) for (;;) {
        if (spu_ll_getllar(ctx, ea, lsa, 1)) return -1;
        if (!F(ctx, a)) return 0;
        const int st = spu_ll_putllc(ctx, ea, lsa, 1);
        if (st < 0) return -1;
        *put_st = (uint32_t)st;
        if (st == 0) return 0;
    }
    uint8_t* const ls = ctx->ls + (lsa & SPU_LS_MASK);
    uint8_t* const mem = vm_base + ea;
    SPU_ALIGN16 uint8_t old[MFC_ATOMIC_LINE];
    for (;;) {
        spu_ll_lock(ea);
        const int had = ctx->resv_valid;
        /* the original's GETLLAR: the v215 re-poll (no lock, no backoff) or the full one (backoff after it) */
        const int repoll = had && ctx->resv_ea == ea && memcmp(mem, ctx->resv_line, MFC_ATOMIC_LINE) == 0;
        memcpy(old, mem, MFC_ATOMIC_LINE);
        if (!repoll && spu_ll_backoff_same(ea, old)) {
            /* an identical re-poll: the backoff may wait between the GETLLAR and the PUTLLC, on a reservation that a
             * write to the line breaks (waking it). Take the reservation and do it the original's way. */
            spu_coh_reserve(ctx, ea);
            memcpy(ls, old, MFC_ATOMIC_LINE); memcpy(ctx->resv_line, old, MFC_ATOMIC_LINE);
            ctx->resv_ea = ea; ctx->resv_valid = 1; ctx->atomic_stat = 4;
            spu_lockline_unlock_ea(ea);
            SPU_LLS_ADD(LLS_N_RMW_SLOW, 1);
            spu_ll_bo(ctx, ea, ctx->resv_line);
            if (!F(ctx, a)) return 0;
            *put_st = (uint32_t)spu_ll_putllc(ctx, ea, lsa, 0);
            if (*put_st == 0) return 0;
            continue;
        }
        memcpy(ls, old, MFC_ATOMIC_LINE);
        ctx->atomic_stat = 4;
        if (!F(ctx, a)) {   /* no PUTLLC: the GETLLAR's reservation stays, as the original leaves it */
            if (!repoll) {
                spu_coh_reserve(ctx, ea);
                memcpy(ctx->resv_line, old, MFC_ATOMIC_LINE);
                ctx->resv_ea = ea; ctx->resv_valid = 1;
            }
            spu_lockline_unlock_ea(ea);
            if (!repoll) spu_ll_bo(ctx, ea, ctx->resv_line);
            return 0;
        }
        /* the PUTLLC, still under the lock: nothing has changed the line since the read */
        const int ok = spu_ll_commit(mem, ls, old);
        ctx->resv_valid = 0;                 /* the GETLLAR replaced any earlier reservation, the PUTLLC consumes it */
        if (ok) spu_coh_notify_write(ea);
        ctx->resv_ea = ea; ctx->atomic_stat = *put_st = ok ? 0u : 1u;
        if (had) spu_coh_release(ctx);
        spu_lockline_unlock_ea(ea);
        SPU_LLS_ADD(ok ? LLS_N_RMW_OK : LLS_N_RMW_FAIL, 1);
        if (!repoll) spu_ll_bo(ctx, ea, old);   /* the GETLLAR's backoff step: not a re-poll, so it only starts over */
        if (!ok) continue;                           /* a racing store under the commit (rolled back): retry */
        if (g_spu_line_commit_hook) g_spu_line_commit_hook(ea);
        return 0;
    }
}

/* check mode for a lock-line native: see the block comment above */
typedef int (*spu_native_ll_fn)(spu_context*, int);
static __attribute__((noinline, cold)) void spu_native_check_ll(spu_context* ctx, spu_native_ll_fn nat, spu_native_fn self,
                                                                int lr, const char* name, long* checked, long* bad, long* other)
{
    static SPU_THREAD_LOCAL uint8_t* buf;
    static SPU_THREAD_LOCAL spu_llrec_log* L;
    const uint32_t ret = ctx->gpr[lr]._u32[0], sp = ctx->gpr[1]._u32[0] & SPU_LS_MASK;
    if (!buf) buf = (uint8_t*)malloc(2u * SPU_LS_SIZE);
    if (!L) L = (spu_llrec_log*)calloc(1, sizeof *L);
    if (!buf || !L) {   /* no memory for the check: just the original */
        s_spu_nat_busy = 1; ctx->host_depth++; self(ctx); spu_drain_call(ctx, ret); ctx->host_depth--; s_spu_nat_busy = 0;
        return;
    }
    if (!g_spu_llrec_on) g_spu_llrec_on = 1;
    uint8_t* ls_in = buf; uint8_t* ls_ref = buf + SPU_LS_SIZE;
    SPU_ALIGN16 u128 g_in[128], g_ref[128];
    uint32_t m_in[8], m_ref[8];
#define SPU_LL_MFC_SAVE(m) do { (m)[0] = ctx->mfc_lsa; (m)[1] = ctx->mfc_eah; (m)[2] = ctx->mfc_eal; (m)[3] = ctx->mfc_size; \
        (m)[4] = ctx->mfc_tag; (m)[5] = ctx->mfc_tag_mask; (m)[6] = ctx->mfc_tag_status; (m)[7] = ctx->atomic_stat; } while (0)
#define SPU_LL_MFC_LOAD(m) do { ctx->mfc_lsa = (m)[0]; ctx->mfc_eah = (m)[1]; ctx->mfc_eal = (m)[2]; ctx->mfc_size = (m)[3]; \
        ctx->mfc_tag = (m)[4]; ctx->mfc_tag_mask = (m)[5]; ctx->mfc_tag_status = (m)[6]; ctx->atomic_stat = (m)[7]; } while (0)
    memcpy(ls_in, ctx->ls, SPU_LS_SIZE); memcpy(g_in, ctx->gpr, sizeof g_in); SPU_LL_MFC_SAVE(m_in);
    /* the original, for real, with its line ops recorded */
    L->mode = 1; L->n = L->i = L->bad = L->over = 0;
    g_spu_llrec = L; s_spu_nat_busy = 1;
    ctx->host_depth++; self(ctx); spu_drain_call(ctx, ret); ctx->host_depth--;
    s_spu_nat_busy = 0; L->mode = 0;
    const uint32_t pc_ref = ctx->pc;
    memcpy(ls_ref, ctx->ls, SPU_LS_SIZE); memcpy(g_ref, ctx->gpr, sizeof g_ref); SPU_LL_MFC_SAVE(m_ref);
    /* the native, dry, on the same input */
    memcpy(ctx->ls, ls_in, SPU_LS_SIZE); memcpy(ctx->gpr, g_in, sizeof g_in); SPU_LL_MFC_LOAD(m_in);
    int ran = 0, nbad = 0;
    if (!L->over) { L->mode = 2; ran = nat(ctx, 1); L->mode = 0; }
    g_spu_llrec = 0;
    if (ran) {
        if (L->bad || L->i != L->n) {
            if (*bad < 20) fprintf(stderr, "[NATIVE] %s: line ops off the record (bad %d, used %d of %d)\n", name, L->bad, L->i, L->n);
            nbad++;
        }
        for (int r = 0; r < 128; r++)
            if (memcmp(&ctx->gpr[r], &g_ref[r], 16)) {
                if (*bad < 20 && nbad < 4) fprintf(stderr, "[NATIVE] %s MISMATCH r%d: native %08X %08X %08X %08X original %08X %08X %08X %08X\n",
                    name, r, ctx->gpr[r]._u32[0], ctx->gpr[r]._u32[1], ctx->gpr[r]._u32[2], ctx->gpr[r]._u32[3],
                    g_ref[r]._u32[0], g_ref[r]._u32[1], g_ref[r]._u32[2], g_ref[r]._u32[3]);
                nbad++;
            }
        uint32_t m_nat[8]; SPU_LL_MFC_SAVE(m_nat);
        for (int k = 0; k < 8; k++)
            if (m_nat[k] != m_ref[k]) {
                if (*bad < 20 && nbad < 4) fprintf(stderr, "[NATIVE] %s MISMATCH mfc[%d]: native %08X original %08X\n", name, k, m_nat[k], m_ref[k]);
                nbad++;
            }
        const uint32_t lo = (sp - SPU_DEAD_STACK) & SPU_LS_MASK;
        for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16) {
            if (((a - lo) & SPU_LS_MASK) < SPU_DEAD_STACK) continue;
            if (memcmp(ctx->ls + a, ls_ref + a, 16)) {
                if (*bad < 20 && nbad < 4) fprintf(stderr, "[NATIVE] %s MISMATCH LS 0x%05X\n", name, a);
                nbad++;
            }
        }
    }
#undef SPU_LL_MFC_SAVE
#undef SPU_LL_MFC_LOAD
    /* keep the original's result */
    memcpy(ctx->ls, ls_ref, SPU_LS_SIZE); memcpy(ctx->gpr, g_ref, sizeof g_ref);
    ctx->mfc_lsa = m_ref[0]; ctx->mfc_eah = m_ref[1]; ctx->mfc_eal = m_ref[2]; ctx->mfc_size = m_ref[3];
    ctx->mfc_tag = m_ref[4]; ctx->mfc_tag_mask = m_ref[5]; ctx->mfc_tag_status = m_ref[6]; ctx->atomic_stat = m_ref[7];
    ctx->pc = pc_ref;
    if (!ran) { __atomic_add_fetch(other, 1, __ATOMIC_RELAXED); return; }
    const long c = __atomic_add_fetch(checked, 1, __ATOMIC_RELAXED);
    if (nbad) __atomic_add_fetch(bad, 1, __ATOMIC_RELAXED);
    if ((c & 1023) == 0 || (c < 1024 && (c & (c - 1)) == 0))
        fprintf(stderr, "[NATIVE] %s: %ld checked, %ld mismatched, %ld not compared\n", name, c, *bad, *other);
}
/* The hook. Mode 1: the native, or the original where it declines. Mode 2: the check every SPU_NATIVE_EVERY-th
 * call, the original otherwise. (No SPU_PROBE timing for these.) */
#define SPU_NATIVE_HOOK_LL(ctx, NAT, SELF, LR) do {                                                        \
        static int _noff = -1;                                                                              \
        if (__builtin_expect(_noff < 0, 0)) _noff = spu_native_offmask(#NAT);                                   \
        const int _nm = SPU_NATIVE_OFF_NOW(_noff) ? 0 : spu_native_mode();                                                      \
        if (_nm && !s_spu_nat_busy) {                                                                       \
            if (_nm == 1) { if (NAT((ctx), 0)) SPU_RET_REG(ctx, LR); }                                      \
            else if (_nm == 2) { static long _nn, _nc, _nb, _no;                                            \
                if ((++_nn & (s_spu_nat_every - 1)) == 0) {                                                 \
                    spu_native_check_ll((ctx), NAT, SELF, (LR), #NAT, &_nc, &_nb, &_no);                    \
                    SPU_RET_REG(ctx, LR); } }                                                               \
        }                                                                                                   \
    } while (0)

#endif

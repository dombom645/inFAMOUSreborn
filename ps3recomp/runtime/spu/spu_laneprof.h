/* spu_laneprof.h -- v96a [LANEPROF]: where SPURS lane time goes.
 *
 * Cheap per-thread accumulators (rdtsc) for the host time a SPURS policy-module
 * run (spu_run_policy_module, every lane of every workload) spends in runtime
 * helpers: MFC DMA, atomic line ops (GETLLAR/PUTLLC), other channel ops, the
 * SPU interpreter, spin backoff (yield/sleep) and the halt longjmp. The
 * remainder of the run is lifted SPU code + dispatch. spurs_policy.c folds each
 * run into per-workload totals and prints "[LANEPROF]" every 10 s.
 * LANEPROF=0 disables it (default on; it costs two rdtsc per helper call).
 * Must be included after spu_context.h (SPU_THREAD_LOCAL). */
#ifndef SPU_LANEPROF_H
#define SPU_LANEPROF_H
#include <stdint.h>
#if defined(_MSC_VER)
#  include <intrin.h>
#else
#  include <x86intrin.h>
#endif
#include <immintrin.h>

enum { LP_DMA = 0, LP_ATOM, LP_RDCH, LP_WRCH, LP_INTERP, LP_BACKOFF, LP_HALT, LP_NCAT };

typedef struct spu_laneprof_tls {
    uint64_t t[LP_NCAT];     /* rdtsc ticks per category (this run) */
    uint64_t n[LP_NCAT];     /* calls per category (this run)       */
    int      on;             /* inside a policy-module run          */
    int      depth;          /* nesting guard: outermost helper only */
    uint64_t halt_t0;        /* spu_halt -> setjmp return            */
    uint64_t llar, llar_rep; /* GETLLARs / ones that saw a line this thread already
                              * saw unchanged at its previous GETLLAR of it (polling) */
} spu_laneprof_tls;

extern SPU_THREAD_LOCAL spu_laneprof_tls g_spu_lp;

/* local PMPROF=1 (diagnostic, default off): where the WWS job policy module's runs (image 1) spend their time, in
 * three states, tracked by address at every dispatch point (indirect branch, drain-loop trampoline, call return):
 *   0 dispatcher: code below LS 0x4000 with no job active (selecting, loading, storing jobs; polling)
 *   1 job code:   LS >= 0x4000
 *   2 services:   code below 0x4000 called while a job is active (the job's DMA / buffer helpers live there)
 * A job starts when state 0 enters job code (its link register = where the dispatcher resumes) and ends when
 * execution reaches that address again. The LANEPROF helper ticks (LANEPROF=1, scaled by LANEPROF_SAMPLE) are
 * split the same way. spurs_policy.c folds and reports [PMPROF] about once a second (PMPROF_MS) with that window's frames. */
enum { PMP_B = 16, PMP_PCB = 0x4000 / 32 };   /* LS buckets of 16 KB; dispatcher-image address buckets of 32 bytes */
typedef struct spu_pmprof_acc {
    uint64_t runs, run_t, side_t[3], flips, same_mod, empty_n, empty_t, start_job, jobs, job_open_end, job_t;
    uint64_t lp_t[3][LP_NCAT], lp_n[3][LP_NCAT];            /* [state] */
    uint64_t get_n[3][PMP_B], get_b[3][PMP_B], get_smp[3][PMP_B], get_same[3][PMP_B], put_n[3][PMP_B], put_b[3][PMP_B];
    uint64_t ib[3], ngt, ngt_t, rfo, rfo_t;
    uint64_t rd[3][32], wr[3][32], wrun[16], wrun_t[16], wside[16][3], wjobs[16];
    uint64_t pc_t[PMP_PCB + 1], pc_svc[PMP_PCB + 1];        /* time by the last dispatch point's LS address (32-byte buckets below 0x4000; [PMP_PCB] = job code) */
} spu_pmprof_acc;
typedef struct spu_pmprof_tls { int on, in_job, last_ovl, smp; uint32_t pm_ret, last_pcb; uint64_t fold_t, t_last, job_t0, t_pc; spu_pmprof_acc a; } spu_pmprof_tls;
extern int g_spu_pmprof;   /* 0 off, 1 on (set at the first policy run) */
#define SPU_PMP_ON() (__builtin_expect(g_spu_pmprof > 0, 0) && g_spu_pmp.on)
extern SPU_THREAD_LOCAL spu_pmprof_tls g_spu_pmp;
void spu_pmprof_hook(uint32_t pc, int ovl, uint32_t lr);
/* The code about to run starts at pc: book the time so far to the state and address that were running. */
static inline __attribute__((always_inline)) void spu_pmp_region(uint32_t pc, int ovl, uint32_t lr)
{
    if (SPU_PMP_ON()) spu_pmprof_hook(pc, ovl, lr);
}

/* local: SPURS_WKL_SLOW=<wid>:<pct> -- the critical-path test for a whole workload. Every lane run of workload
 * <wid> is made <pct>% slower: at each MFC command (DMA or atomic, i.e. before anything the run publishes) and at
 * the end of the run, the lane spins <pct>% of the time since its previous such point. If slowing a workload costs
 * no fps, speeding it up gains none. Set per run by spurs_policy.c. */
typedef struct { uint64_t pct, t; } spu_wslow_tls;
extern SPU_THREAD_LOCAL spu_wslow_tls g_spu_wslow;
static inline void spu_wslow_point(void)
{
    if (__builtin_expect(g_spu_wslow.pct == 0, 1)) return;
    const uint64_t now = __rdtsc(), end = now + (now - g_spu_wslow.t) * g_spu_wslow.pct / 100u;
    while (__rdtsc() < end) _mm_pause();
    { extern volatile long long g_spu_wslow_spun; __atomic_add_fetch(&g_spu_wslow_spun, (long long)(end - now), __ATOMIC_RELAXED); }
    g_spu_wslow.t = __rdtsc();
}
/* local: SPU_RT_SLOW=<pct> -- slow the shared SPU runtime paths every job uses: DMA/tag-update commands (spu_wrch_rts in
 * spurs_policy.c) and the indirect-branch lookup (spu_indirect_branch's lean path). Each spins pct% of its own time. */
static inline void spu_rts_spin(uint64_t t0)
{
    const uint64_t now = __rdtsc(), end = now + (now - t0) * g_spu_rtslow_pct / 100u;
    while (__rdtsc() < end) _mm_pause();
    { extern volatile long long g_spu_wslow_spun; __atomic_add_fetch(&g_spu_wslow_spun, (long long)(end - now), __ATOMIC_RELAXED); }
}
/* local: SPURS_PM_SLOW=<pct> -- slow only the WWS job policy module (the dispatcher between jobs, image 1 code below
 * LS 0x4000): set for policy runs in spurs_policy.c, paused by spu_indirect_branch while a call into job code runs. */
extern unsigned g_spu_pmslow_pct;
extern SPU_THREAD_LOCAL int t_spu_pmslow_in_job;

static inline uint64_t spu_lp_begin(void)
{
    if (!g_spu_lp.on) return 0;
    if (g_spu_lp.depth++) return 0;
    return __rdtsc();
}
static inline void spu_lp_end(uint64_t t0, int cat)
{
    if (!g_spu_lp.on) return;
    if (g_spu_lp.depth > 0) g_spu_lp.depth--;
    if (t0) { const uint64_t d = __rdtsc() - t0; g_spu_lp.t[cat] += d; g_spu_lp.n[cat]++;
              if (__builtin_expect(g_spu_pmp.on, 0)) { const int j = g_spu_pmp.in_job; g_spu_pmp.a.lp_t[j][cat] += d; g_spu_pmp.a.lp_n[j][cat]++; } }
}
/* Time a region that cannot nest (backoff sleeps): always counted when on. */
static inline uint64_t spu_lp_raw_begin(void) { return g_spu_lp.on ? __rdtsc() : 0; }
static inline void spu_lp_raw_end(uint64_t t0, int cat)
{
    if (t0 && g_spu_lp.on) { const uint64_t d = __rdtsc() - t0; g_spu_lp.t[cat] += d; g_spu_lp.n[cat]++;
                             if (__builtin_expect(g_spu_pmp.on, 0)) { const int j = g_spu_pmp.in_job; g_spu_pmp.a.lp_t[j][cat] += d; g_spu_pmp.a.lp_n[j][cat]++; } }
}
#endif

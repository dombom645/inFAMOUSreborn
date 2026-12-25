/* spurs_policy.c — run a SPURS workload's policy module on a lifted SPU.
 *
 * The real SPURS kernel dispatches a workload by loading its policy module
 * (a raw SPU binary) at LS 0xA00 and entering it with the ABI of
 * cellSpursModuleEntry(uintptr_t context, uint64_t ea):
 *
 *   r0 = return-to-kernel address     r3 = kernel context LS address (0x100)
 *   r1 = stack (the PM re-loads its   r4 = the workload's u64 data (preferred
 *        own initial stack)                doubleword) — e.g. a joblist EA
 *                                     r5 = poll status
 *
 * The SpursKernelContext fields this fills, per the layout RPCS3 documents
 * (Emu/Cell/Modules/cellSpurs.h, struct SpursKernelContext) and the lifted
 * wwsjob PM verifiably reads. NOTE both pointers are 64-BIT:
 *   0x1C0 be u64 spurs EA           0x1D8 be u32 wklCurrentUniqueId
 *   0x1C8 be u32 spuNum             0x1DC be u32 wklCurrentId
 *   0x1CC be u32 dmaTagId           0x1E0 be u32 exitToKernelAddr
 *   0x1D0 be u64 wklCurrentAddr     0x1E4 be u32 selectWorkloadAddr
 *        (PM base 0xA00, in the LOW word at 0x1D4)
 *
 * exitToKernel/selectWorkload point at two reserved LS addresses below the PM
 * base; spu_indirect_branch intercepts them (ctx->policy_mode) and HLEs the
 * kernel side: select = "no contention, keep running", exit = end of run.
 */
#include "../../libs/video/rsx_getenv_cache.h"   /* cached getenv(): SPU hot paths called getenv per PM run (2026-10-04) */
#include "spu_context.h"
#include "spu_workload.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_laneprof.h"   /* v96a [LANEPROF] */
#include "ps3emu/ps3_ftrace.h"   /* PS3_FTRACE */
#include "ps3emu/ps3_lab.h"      /* LIVE_AB */
#include "spu_jobrec.h"
extern volatile long long g_lab_mod[PS3_LAB_ARMS][64][2];
int spurs_cur_wid(void);
/* PS3_FTRACE per-job spans (kind 18): within a policy run, the time each WWS job module (overlay id) is resident.
 * who = SPURS wid, a = overlay id (0 = none / job manager), b = SPU slot. */
static SPU_THREAD_LOCAL uint64_t t_ftj_t0; static SPU_THREAD_LOCAL int t_ftj_img, t_ftj_wid, t_ftj_slot;
static void ftj_close(uint64_t now)
{
    if (t_ftj_t0 && now > t_ftj_t0) ps3_ft_span(18, (uint32_t)t_ftj_wid, (uint32_t)t_ftj_img, (uint32_t)t_ftj_slot, t_ftj_t0, now);
}
/* local: SPURS_JOB_SLOW=<overlay id>:<pct> -- slow ONE WWS job module (jobmods_manifest.json index + 200) by pct,
 * through the same delay points as SPURS_WKL_SLOW (MFC commands + run end). A critical-path test, default off. */
static int s_js_ovl = -2; static unsigned s_js_pct;
static inline int job_slow_on(void)
{
    if (__builtin_expect(s_js_ovl == -2, 0)) {
        const char* e = getenv("SPURS_JOB_SLOW"); int o = -1; unsigned p = 0;
        if (e && *e) { o = atoi(e); const char* c = strchr(e, ':'); p = c ? (unsigned)atoi(c + 1) : 100; }
        s_js_pct = p; s_js_ovl = (o > 0 && p) ? o : -1;
        if (s_js_ovl > 0) fprintf(stderr, "[JOB-SLOW] job overlay %d runs slowed by %u%%\n", s_js_ovl, s_js_pct);
    }
    return s_js_ovl > 0;
}
static inline void job_slow_set(int img)
{
    spu_wslow_point();   /* charge the time so far at the old rate */
    g_spu_wslow.pct = (img == s_js_ovl) ? s_js_pct : 0; g_spu_wslow.t = __rdtsc();
}
void ps3_ft_job_switch(int img)
{
    if (job_slow_on()) job_slow_set(img);
    if (!t_ftj_t0 || img == t_ftj_img) return;
    const uint64_t now = ps3_ft_now();
    ftj_close(now);
    t_ftj_img = img; t_ftj_t0 = now;
}
/* PS3_FTRACE_JOBS: exact job spans. Called around the dispatcher's one job call (pm_wwsjob LS 0x3250, returns to
 * 0x3258); the call site drains the job's trampolines first, so begin..end is the whole job. Out of line on purpose:
 * no new branches in the callers, so their PGO profiles keep matching. */
static SPU_THREAD_LOCAL uint64_t t_ftjob_t0; static SPU_THREAD_LOCAL uint32_t t_ftjob_b;
/* LIVE_AB: the job this lane runs. A job may never come back to its call (w2's leave through the dispatcher's own
 * stack reset): the next job or the end of the lane's run closes it. */
typedef struct { uint64_t t0, last; int wid, mod, arm; const spu_context* ctx; } lab_job;
static SPU_THREAD_LOCAL lab_job t_lab;
/* pm:<pct>: the dispatcher's time between its jobs, charged at its DMA commands, before each job and at the run's end.
 * A piece counts as 10 us at most: longer ones are waits. */
static SPU_THREAD_LOCAL uint64_t t_lab_pm; static SPU_THREAD_LOCAL int t_lab_pm_wid;
static __attribute__((noinline, cold)) void lab_pm_charge(void)
{
    const int pct = g_lab_pm;
    if (pct > 0) {
        const uint64_t now = __rdtsc(); uint64_t d = now - t_lab_pm; if (d > 30000u) d = 30000u;
        const uint64_t end = now + d * (uint64_t)pct / 100u;
        while (__rdtsc() < end) _mm_pause();
        ps3_lab_add(t_lab_pm_wid, end - now);
    }
    t_lab_pm = __rdtsc();
}
__attribute__((noinline)) void ps3_lab_point_slow(void)
{
    if (!t_lab.t0) { if (t_lab_pm) lab_pm_charge(); return; }
    const int pct = g_lab_wid[t_lab.wid] + (g_lab_job && t_lab.ctx->resident_ovl == g_lab_job ? g_lab_job_pct : 0);
    if (pct > 0) {
        const uint64_t now = __rdtsc(), end = now + (now - t_lab.last) * (uint64_t)pct / 100u;
        while (__rdtsc() < end) _mm_pause();
        ps3_lab_add(t_lab.wid, end - now);
    }
    t_lab.last = __rdtsc();
}
static __attribute__((noinline, cold)) void lab_job_close(int how)   /* 0 returned, 1 next job, 2 run end */
{
    ps3_lab_point_slow();
    if (t_spu_jobrec) spu_jobrec_end((spu_context*)t_lab.ctx, how);
    if ((unsigned)t_lab.mod < 64u) { __atomic_fetch_add(&g_lab_mod[t_lab.arm][t_lab.mod][0], (long long)(t_lab.last - t_lab.t0), __ATOMIC_RELAXED);
                                     __atomic_fetch_add(&g_lab_mod[t_lab.arm][t_lab.mod][1], 1, __ATOMIC_RELAXED); }
    __atomic_fetch_add(&g_lab_ticks[t_lab.wid], (long long)(t_lab.last - t_lab.t0), __ATOMIC_RELAXED);
    if (how) __atomic_fetch_add(&g_lab_jobs[t_lab.wid][how], 1, __ATOMIC_RELAXED);
    t_lab.t0 = 0; if (t_lab_pm) t_lab_pm = __rdtsc();
}
static __attribute__((noinline, cold)) void lab_job_open(const spu_context* ctx)
{
    if (t_lab.t0) lab_job_close(1);
    if (t_lab_pm) lab_pm_charge();
    t_lab.wid = spurs_cur_wid() & 15; t_lab.mod = ctx->resident_ovl - 200; t_lab.arm = g_lab_arm; t_lab.ctx = ctx;
    if (g_spu_jobrec_on) spu_jobrec_begin((spu_context*)ctx, t_lab.wid);
    t_lab.t0 = t_lab.last = __rdtsc();
    __atomic_fetch_add(&g_lab_jobs[t_lab.wid][0], 1, __ATOMIC_RELAXED);
}
/* STALL_WATCH=<us>: a lane whose job has run that long is stopped for a moment every 0.5 ms and its host stack and share
 * of CPU time noted ("[STALL]" lines: addresses are offsets in the exe; tools/bench/stalls.py names them). Also who
 * holds a lock-line stripe right then. Off by default; costs nothing then. */
typedef struct { volatile LONG64 t0; volatile LONG img, wid; HANDLE h; DWORD tid; char pad[32]; } stall_lane;
static stall_lane s_stl[16]; static volatile LONG s_stl_n; static int s_stl_us = -1; static SPU_THREAD_LOCAL stall_lane* t_stl;
extern unsigned long spu_ll_holders(unsigned long* tid, int max);
static int stall_walk(HANDLE h, DWORD64* pc, int max)
{
    CONTEXT c; memset(&c, 0, sizeof c); c.ContextFlags = CONTEXT_FULL; int n = 0;
    if (SuspendThread(h) == (DWORD)-1) return 0;
    if (GetThreadContext(h, &c))
        while (n < max && c.Rip) {
            pc[n++] = c.Rip; DWORD64 base = 0; PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
            if (!f) { MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery((void*)c.Rsp, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
                      c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8; continue; }
            void* hd; DWORD64 ef; RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &hd, &ef, NULL);
        }
    ResumeThread(h); return n;
}
static void stall_print(const DWORD64* pc, int n)
{
    char b[900]; int p = 0; const DWORD64 exe = (DWORD64)GetModuleHandleA(NULL);
    for (int i = 0; i < n && p < 850; i++) {
        HMODULE m = NULL; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)pc[i], &m);
        if ((DWORD64)m == exe) p += snprintf(b + p, sizeof b - p, " %llX", pc[i] - exe);
        else { char nm[MAX_PATH] = "?"; if (m) GetModuleFileNameA(m, nm, sizeof nm); const char* q = strrchr(nm, '\\'); p += snprintf(b + p, sizeof b - p, " %s+%llX", q ? q + 1 : nm, pc[i] - (DWORD64)m); }
    }
    fprintf(stderr, "%s\n", b);
}
static DWORD WINAPI stall_thread(void* u)
{
    (void)u; struct { LONG64 t0; ULONG64 cyc, at; int n; } L[16]; memset(L, 0, sizeof L);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); SetThreadDescription(GetCurrentThread(), L"stall watch");
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, 2, TIMER_ALL_ACCESS);
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); const ULONG64 c0 = __rdtsc(); Sleep(100); QueryPerformanceCounter(&b);
    const double tpu = (double)(__rdtsc() - c0) * (double)f.QuadPart / 1e6 / (double)(b.QuadPart - a.QuadPart);
    unsigned total = 0;
    for (;;) {
        LARGE_INTEGER d; d.QuadPart = -5000; if (tm) { SetWaitableTimer(tm, &d, 0, NULL, NULL, 0); WaitForSingleObject(tm, INFINITE); } else Sleep(1);
        for (int i = 0; i < s_stl_n && i < 16; i++) {
            stall_lane* s = &s_stl[i]; const LONG64 t0 = s->t0; if (!t0 || !s->h) { continue; }
            const ULONG64 now = __rdtsc(); ULONG64 cyc = 0; QueryThreadCycleTime(s->h, &cyc);
            if (L[i].t0 != t0) { L[i].t0 = t0; L[i].n = 0; L[i].cyc = cyc; L[i].at = now; }
            const double us = (double)(now - (ULONG64)t0) / tpu;
            if (us < s_stl_us || L[i].n >= 4 || total > 60000) continue;
            if (s->wid == 2 && s->img == 209) continue;   /* the idle wait of w2 is a job to us */
            DWORD64 pc[24]; unsigned long hold[8]; const unsigned long nh = spu_ll_holders(hold, 8);
            const int n = stall_walk(s->h, pc, 24); if (s->t0 != t0) continue;   /* it has ended meanwhile */
            L[i].n++; total++;
            fprintf(stderr, "[STALL] t %.3f ms lane %d tid %lu img %ld w%ld for %.0f us, cpu %.0f%%, locks", (double)ps3_ft_now() / 1e6, i, (unsigned long)s->tid, s->img, s->wid, us,
                    now > L[i].at ? 100.0 * (double)(cyc - L[i].cyc) / (double)(now - L[i].at) : 0.0);
            for (unsigned long k = 0; k < nh; k++) fprintf(stderr, " %lu", hold[k]);
            fprintf(stderr, " :"); stall_print(pc, n);
            for (unsigned long k = 0; k < nh; k++) {   /* the holder, if it is not a lane */
                int lane = 0; for (int q = 0; q < s_stl_n; q++) lane |= s_stl[q].tid == hold[k];
                if (lane || hold[k] == GetCurrentThreadId()) continue;
                HANDLE h = OpenThread(THREAD_ALL_ACCESS, FALSE, hold[k]); if (!h) continue;
                const int m = stall_walk(h, pc, 24); CloseHandle(h); fprintf(stderr, "[STALL-HOLDER] tid %lu :", hold[k]); stall_print(pc, m);
            }
        }
    }
}
static __attribute__((noinline, cold)) void stall_begin(const spu_context* ctx)
{
    if (s_stl_us < 0) { const char* e = getenv("STALL_WATCH"); const int v = e ? atoi(e) : 0; s_stl_us = v;
                        if (v > 0) { HANDLE h = CreateThread(NULL, 0, stall_thread, NULL, 0, NULL); if (h) CloseHandle(h); } }
    if (s_stl_us <= 0) return;
    if (!t_stl) { const LONG i = InterlockedIncrement(&s_stl_n) - 1; if (i >= 16) { s_stl_n = 16; return; }
                  t_stl = &s_stl[i]; t_stl->tid = GetCurrentThreadId(); t_stl->h = OpenThread(THREAD_ALL_ACCESS, FALSE, GetCurrentThreadId()); }
    t_stl->img = ctx->resident_ovl; t_stl->wid = spurs_cur_wid() & 15; t_stl->t0 = (LONG64)__rdtsc();
}
__attribute__((noinline)) void ps3_ft_job_begin(spu_context* ctx)
{
    const uint32_t j = g_ps3_ft.jobs;
    t_ftjob_t0 = 0;
    if (__builtin_expect(s_stl_us != 0, 0)) stall_begin(ctx);
    if (__builtin_expect(g_lab_on, 0)) lab_job_open(ctx);
    if (__builtin_expect(j == 0, 1) || !t_ftj_t0 || g_lab_quiet || ((uint32_t)t_ftj_wid + 1u != j && j != 100u)) return;   /* PS3_FTRACE_JOBS=99: all */
    const uint8_t* p = ctx->ls + 0x13A8;   /* list entry of this job, saved by the dispatcher at 0x13A0 */
    t_ftjob_b = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    t_ftjob_t0 = ps3_ft_now();
}
__attribute__((noinline)) void ps3_ft_job_end(spu_context* ctx)
{
    if (__builtin_expect(t_stl != 0, 0)) t_stl->t0 = 0;
    if (__builtin_expect(t_lab.t0 != 0, 0)) lab_job_close(0);
    if (__builtin_expect(t_ftjob_t0 == 0, 1)) return;
    if (g_ps3_ft.jobs == 100u) ps3_ft_span_min(PS3_FT_JOB, (uint32_t)t_ftj_slot, (uint32_t)ctx->resident_ovl, (uint32_t)t_ftj_wid, t_ftjob_t0, ps3_ft_now());
    else ps3_ft_span(PS3_FT_JOB, (uint32_t)t_ftj_slot, (uint32_t)ctx->resident_ovl, t_ftjob_b, t_ftjob_t0, ps3_ft_now());
    t_ftjob_t0 = 0;
}
static __attribute__((noinline)) void ftj_busy(uint32_t slot, uint32_t wid, uint32_t work, uint64_t t0, uint64_t t1)
{
    if (g_lab_quiet) return;
    if (g_ps3_ft.jobs && (!work || t1 - t0 < (wid + 1u == g_ps3_ft.jobs || g_ps3_ft.jobs == 100u ? 20000u : 200000u))) return;
    ps3_ft_span(PS3_FT_SPU_BUSY, slot, wid, work, t0, t1);
}
unsigned long long w6tl_qpc(void);   /* v246 W6TL */
#include <time.h>

/* ---------------------------------------------------------------------------
 * v96a [LANEPROF] (LANEPROF=0 off): per-workload breakdown of SPURS lane time.
 * Every policy-module run (kernel-thread lane or lane-pool worker) is timed with
 * rdtsc; the runtime helpers it calls (spu_laneprof.h) are timed inside it. Each
 * thread folds its runs into thread-local per-wid sums and publishes them about
 * every 50 ms; the first thread past the 10 s mark prints one line per workload.
 * cellSpurs.c adds the lane-pool wake latency and the kernel's join wait.
 * -------------------------------------------------------------------------*/
enum { LPA_TOT = LP_NCAT, LPA_BUSYT, LPA_RUNS, LPA_BUSY, LPA_TW, LPA_LLAR, LPA_LLREP, LPA_N };
static volatile long long s_lpa[16][LPA_N];
static volatile long long s_lpa_n[16][LP_NCAT];
volatile long long g_lp_pool[16][4];   /* wake ticks, wakes, join-wait ticks, joins (cellSpurs.c) */
static SPU_THREAD_LOCAL long long t_lpa[16][LPA_N];
static SPU_THREAD_LOCAL long long t_lpa_n[16][LP_NCAT];
static SPU_THREAD_LOCAL unsigned long long t_lpa_next;
static SPU_THREAD_LOCAL int t_lpa_dirty;
static volatile unsigned long long s_lp_next_chk;
static volatile long s_lp_rep_busy;
static unsigned long long s_lp_win_tsc, s_lp_win_ns;
int spu_laneprof_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("LANEPROF"); on = (e && *e == '0') ? 0 : 1;
        fprintf(stderr, "[LANEPROF] v96a lane-time profiler %s (LANEPROF=0 off)\n", on ? "ON" : "off"); }
    return on;
}
static unsigned long long lp_now_ns(void)
{
    struct timespec ts; timespec_get(&ts, TIME_UTC);   /* C11; precise on UCRT and glibc */
    return (unsigned long long)ts.tv_sec * 1000000000ull + (unsigned long long)ts.tv_nsec;
}
static void lp_flush(void)
{
    if (!t_lpa_dirty) return;
    for (int w = 0; w < 16; w++) {
        if (!t_lpa[w][LPA_RUNS]) continue;
        for (int c = 0; c < LPA_N; c++) if (t_lpa[w][c]) { __atomic_add_fetch(&s_lpa[w][c], t_lpa[w][c], __ATOMIC_RELAXED); t_lpa[w][c] = 0; }
        for (int c = 0; c < LP_NCAT; c++) if (t_lpa_n[w][c]) { __atomic_add_fetch(&s_lpa_n[w][c], t_lpa_n[w][c], __ATOMIC_RELAXED); t_lpa_n[w][c] = 0; }
    }
    t_lpa_dirty = 0;
}
/* v147 [LANECONC] (on with LANEPROF, LANECONC=0 off): how many lanes of each workload are inside a
 * policy-module run at the same time, sampled every ~1 ms by a helper thread, split by "the PPU is waiting on this
 * workload" (g_tw_wid_n, cellSpurs.c; hidden w16 waits count for TASKWAIT_W16_WID) vs not. Answers whether a waited
 * list (w2 BatchJobList = the hidden w16 wait) runs serially on one lane, in parallel, or not at all while the main
 * thread waits for it -- i.e. whether the next lever is lane speed or scheduling. Printed after [LANEPROF]. */
static volatile long s_lc_active[16];
static volatile long long s_lc_hist[16][2][8];
static volatile long s_lc_seen;
static void lc_start(void);
static void lc_report(void);
/* v221A [LANECPU] (LANECPU=1, with LANEPROF; default off): for 1 in 16 policy-module runs per thread, the thread's own
 * cycle count (QueryThreadCycleTime) vs the run's wall rdtsc, and whether the run started on an E-core (CPU-set
 * EfficiencyClass) or moved CPUs. Busy runs only. "on-CPU" < 100 % = the lane was preempted / waiting for a CPU
 * inside its run; "E-core" = the job ran on the slow cores. Decides between "lanes need better cores" and code speed. */
static int lcpu_on(void);
static void lcpu_begin(unsigned long long* c0, unsigned long long* t0, int* cpu0);
static void lcpu_end(uint32_t wid, int busy, unsigned long long c0, unsigned long long t0, int cpu0);
static void lcpu_report(void);
/* v147 PS3_PROF_WID (ppu_loader.cpp): the profiler sets this hook; every PM run tells it which wid this thread runs. */
void (*volatile g_prof_spu_wid_hook)(int wid) = 0;
/* local: DRAW_REPEAT origin survey -- which workload/job image this lane thread is running (for the GCM put hook) */
static __declspec(thread) int t_spurs_cur_wid = -1; static __declspec(thread) const int* t_spurs_cur_ovl = 0;
int spurs_cur_wid(void) { return t_spurs_cur_wid; }   /* local W0WP */
void w0wp_module_exit(void);
int spurs_cur_put_tag(void) { return t_spurs_cur_wid < 0 ? -1 : ((t_spurs_cur_wid & 0xFF) << 16) | ((t_spurs_cur_ovl ? *t_spurs_cur_ovl : 0) & 0xFFFF); }
static void lp_report(unsigned long long tsc)
{
    if (__atomic_exchange_n(&s_lp_rep_busy, 1, __ATOMIC_ACQUIRE)) return;
    unsigned long long ns = lp_now_ns();
    if (!s_lp_win_ns) { s_lp_win_ns = ns; s_lp_win_tsc = tsc; }
    else if (ns - s_lp_win_ns >= 10000000000ull) {
        const double win_s = (double)(ns - s_lp_win_ns) * 1e-9;
        const double tps = (double)(tsc - s_lp_win_tsc) / win_s;   /* rdtsc ticks per second */
        extern volatile int g_ab_mask;
        static const char* nm[LP_NCAT] = { "dma", "atom", "rdch", "wrch", "interp", "backoff", "halt" };
        for (int w = 0; w < 16; w++) {
            long long v[LPA_N], n[LP_NCAT];
            for (int c = 0; c < LPA_N; c++) v[c] = __atomic_exchange_n(&s_lpa[w][c], 0, __ATOMIC_RELAXED);
            for (int c = 0; c < LP_NCAT; c++) n[c] = __atomic_exchange_n(&s_lpa_n[w][c], 0, __ATOMIC_RELAXED);
            long long pw = __atomic_exchange_n(&g_lp_pool[w][0], 0, __ATOMIC_RELAXED), pwn = __atomic_exchange_n(&g_lp_pool[w][1], 0, __ATOMIC_RELAXED);
            long long pj = __atomic_exchange_n(&g_lp_pool[w][2], 0, __ATOMIC_RELAXED), pjn = __atomic_exchange_n(&g_lp_pool[w][3], 0, __ATOMIC_RELAXED);
            if (!v[LPA_RUNS] || v[LPA_TOT] <= 0) continue;
            const double tot = (double)v[LPA_TOT];
            double helpers = 0;
            char buf[1024]; int p = 0;
            p += snprintf(buf + p, sizeof buf - p, "[LANEPROF] w%d: %lld runs (%lld busy), lane time %.0f ms (busy runs %.0f ms, %.0f us/busy run) |",
                          w, v[LPA_RUNS], v[LPA_BUSY], 1000.0 * tot / tps, 1000.0 * v[LPA_BUSYT] / tps,
                          v[LPA_BUSY] ? 1e6 * v[LPA_BUSYT] / tps / (double)v[LPA_BUSY] : 0.0);
            for (int c = 0; c < LP_NCAT; c++) {
                if (c != LP_BACKOFF) helpers += (double)v[c];   /* backoff runs inside atom */
                p += snprintf(buf + p, sizeof buf - p, " %s %.1f%%/%lldk", nm[c], 100.0 * v[c] / tot, n[c] / 1000);
            }
            p += snprintf(buf + p, sizeof buf - p, " | lifted+dispatch %.1f%% | during PPU taskwait %.0f ms | getllar %lldk (%.0f%% re-polls of an unchanged line)",
                          100.0 * (tot - helpers) / tot, 1000.0 * v[LPA_TW] / tps, v[LPA_LLAR] / 1000,
                          v[LPA_LLAR] ? 100.0 * v[LPA_LLREP] / (double)v[LPA_LLAR] : 0.0);
            if (pwn) p += snprintf(buf + p, sizeof buf - p, " | pool wake %.1f us x%lld", 1e6 * pw / tps / (double)pwn, pwn);
            if (pjn) p += snprintf(buf + p, sizeof buf - p, ", join wait %.1f us x%lld", 1e6 * pj / tps / (double)pjn, pjn);
            fprintf(stderr, "%s (ab %d)\n", buf, g_ab_mask);
        }
        lc_report();   /* v147 */
        lcpu_report(); /* v221A */
        s_lp_win_ns = ns; s_lp_win_tsc = tsc;
    }
    __atomic_store_n(&s_lp_rep_busy, 0, __ATOMIC_RELEASE);
}
/* v98f: the per-helper timing (two rdtsc around every channel op / DMA / atomic / interpreter
 * call, plus the GETLLAR re-poll compare) cost ~8% of a w6/w10 lane run at 30-50M helper calls per
 * 10 s. Run totals (runs, busy, lane time, taskwait share) stay exact on every run; the helper
 * breakdown is taken on 1 run in LANEPROF_SAMPLE (default 8, per thread) and scaled by that factor.
 * LANEPROF_SAMPLE=1 = every run (v96a behaviour, also forced in PS3_AB phase 1). The re-poll %
 * then compares against the lane's previous SAMPLED GETLLAR of a line. */
static SPU_THREAD_LOCAL unsigned t_lp_ctr;
static SPU_THREAD_LOCAL long long t_lp_w;   /* weight of the current run's helper sums (0 = not sampled) */
static int spu_lp_detail_this_run(void)
{
    static int k = -1;
    if (k < 0) { const char* e = getenv("LANEPROF_SAMPLE"); int v = e ? atoi(e) : 8; if (v < 1) v = 1; if (v > 1024) v = 1024;
        k = v; fprintf(stderr, "[LANEPROF] v98f helper timing on 1 of %d runs per thread (LANEPROF_SAMPLE; PS3_AB phase 1 = every run)\n", k); }
    extern volatile int g_ab_mask;
    int kk = (g_ab_mask & 1) ? 1 : k;
    if (kk == 1) return 1;
    if ((++t_lp_ctr % (unsigned)kk) == 0) return kk;
    return 0;
}
/* local PMPROF=1 (spu_laneprof.h): fold each lane's sums about every 15 ms of ticks; report one line per window
 * (PMPROF_MS, default 1000) with that window's frames, so fast and slow stretches of the route can be told apart. */
static volatile long s_pmp_lock;
static spu_pmprof_acc s_pmp_g;
static unsigned long long s_pmp_win_ns, s_pmp_win_tsc; static unsigned s_pmp_win_flips;
static void pmp_report_locked(unsigned long long tsc)
{
    extern unsigned cellGcm_flip_request_count(void);
    static unsigned long long s_ms; static double s_lpk;
    if (!s_ms) { const char* e = getenv("PMPROF_MS"); s_ms = (e && atoi(e) > 0) ? (unsigned long long)atoi(e) : 1000ull;
                 const char* k = getenv("LANEPROF_SAMPLE"); int v = k ? atoi(k) : 8; if (v < 1) v = 1; s_lpk = v; }
    const unsigned long long ns = lp_now_ns(); const unsigned flips = cellGcm_flip_request_count();
    if (!s_pmp_win_ns) { s_pmp_win_ns = ns; s_pmp_win_tsc = tsc; s_pmp_win_flips = flips; memset(&s_pmp_g, 0, sizeof s_pmp_g); return; }
    if (ns - s_pmp_win_ns < s_ms * 1000000ull) return;
    const double win_s = (double)(ns - s_pmp_win_ns) * 1e-9, tpms = (double)(tsc - s_pmp_win_tsc) / win_s / 1000.0;
    const unsigned fr = flips - s_pmp_win_flips;
    const spu_pmprof_acc* a = &s_pmp_g;
    if (fr && a->runs) {
        const double F = (double)fr, ms = 1.0 / tpms / F;   /* ticks -> ms per frame */
        const double nj = (double)a->jobs;
        char b[6144]; int p = 0;
        p += snprintf(b + p, sizeof b - p, "[PMPROF] %.1f s %u frames %.1f fps | per frame: %.0f runs, lane %.2f ms = dispatcher %.2f + job code %.2f + services %.2f; "
                      "%.0f empty runs %.2f ms; %.0f jobs (dispatcher %.1f us between jobs, job %.1f us start to end), %.0f entries into job code, same module as previous job %.0f%%, "
                      "jobs open at run end %.0f, runs starting in job code %.0f",
                      win_s, fr, F / win_s, (double)a->runs / F, (double)a->run_t * ms, (double)a->side_t[0] * ms, (double)a->side_t[1] * ms, (double)a->side_t[2] * ms,
                      (double)a->empty_n / F, (double)a->empty_t * ms, nj / F,
                      nj ? 1000.0 * (double)a->side_t[0] / tpms / nj : 0.0, nj ? 1000.0 * (double)a->job_t / tpms / nj : 0.0,
                      (double)a->flips / F, nj ? 100.0 * (double)a->same_mod / nj : 0.0, (double)a->job_open_end / F, (double)a->start_job / F);
        p += snprintf(b + p, sizeof b - p, " | overlay check %.0f calls %.3f ms, module id %.0f calls %.3f ms",
                      (double)a->ngt / F, (double)a->ngt_t * ms, (double)a->rfo / F, (double)a->rfo_t * ms);
        static const char* snm[3] = { "dispatcher", "job code", "services" };
        for (int j = 0; j < 3; j++) {
            double pn = 0, pb = 0;
            for (int k = 0; k < PMP_B; k++) { pn += (double)a->put_n[j][k]; pb += (double)a->put_b[j][k]; }
            p += snprintf(b + p, sizeof b - p, " | %s: GET by LS 16K block (n x KB, %% unchanged):", snm[j]);
            for (int k = 0; k < PMP_B; k++) if (a->get_n[j][k] / F >= 1)
                p += snprintf(b + p, sizeof b - p, " %X:%.0fx%.0f,%.0f%%", k, (double)a->get_n[j][k] / F, (double)a->get_b[j][k] / F / 1024,
                              a->get_smp[j][k] ? 100.0 * (double)a->get_same[j][k] / (double)a->get_smp[j][k] : 0.0);
            p += snprintf(b + p, sizeof b - p, "; PUT %.0f x %.1f KB, ib %.0f, ch", pn / F, pb / F / 1024, (double)a->ib[j] / F);
            for (int c = 0; c < 32; c++) {
                if (a->rd[j][c] / F >= 1) p += snprintf(b + p, sizeof b - p, " rd%d:%.0f", c, (double)a->rd[j][c] / F);
                if (a->wr[j][c] / F >= 1) p += snprintf(b + p, sizeof b - p, " wr%d:%.0f", c, (double)a->wr[j][c] / F);
            }
            static const char* nm[LP_NCAT] = { "dma", "atom", "rdch", "wrch", "interp", "backoff", "halt" };
            int any = 0; for (int c = 0; c < LP_NCAT; c++) any |= a->lp_n[j][c] != 0;
            if (any) { p += snprintf(b + p, sizeof b - p, ", helpers (x%.0f)", s_lpk);
                for (int c = 0; c < LP_NCAT; c++) if (a->lp_n[j][c])
                    p += snprintf(b + p, sizeof b - p, " %s %.3f ms/%.0f", nm[c], (double)a->lp_t[j][c] * ms * s_lpk, (double)a->lp_n[j][c] * s_lpk / F); }
        }
        p += snprintf(b + p, sizeof b - p, " | by workload (runs, dispatcher ms, job ms, services ms, jobs):");
        for (int w = 0; w < 16; w++) if (a->wrun[w])
            p += snprintf(b + p, sizeof b - p, " w%d %.0f %.2f %.2f %.2f %.0f", w, (double)a->wrun[w] / F, (double)a->wside[w][0] * ms,
                          (double)a->wside[w][1] * ms, (double)a->wside[w][2] * ms, (double)a->wjobs[w] / F);
        fprintf(stderr, "%s\n", b);
        /* address profile: the 24 hottest 32-byte buckets below 0x4000 (time from a dispatch point there to the next) */
        int top[24]; int nt = 0;
        for (int k = 0; k < PMP_PCB; k++) {
            if (!a->pc_t[k]) continue;
            int i;
            if (nt == 24) { if (a->pc_t[k] <= a->pc_t[top[23]]) continue; i = 23; } else i = nt++;
            top[i] = k;
            while (i > 0 && a->pc_t[top[i]] > a->pc_t[top[i - 1]]) { const int t = top[i]; top[i] = top[i - 1]; top[i - 1] = t; i--; }
        }
        p = 0;
        p += snprintf(b + p, sizeof b - p, "[PMPROF-PC] %u frames | job code %.2f ms | dispatcher-image addresses (ms/frame, services part):", fr, (double)a->pc_t[PMP_PCB] * ms);
        for (int i = 0; i < nt; i++)
            p += snprintf(b + p, sizeof b - p, " %04X %.2f(%.2f)", top[i] << 5, (double)a->pc_t[top[i]] * ms, (double)a->pc_svc[top[i]] * ms);
        fprintf(stderr, "%s\n", b);
    }
    memset(&s_pmp_g, 0, sizeof s_pmp_g);
    s_pmp_win_ns = ns; s_pmp_win_tsc = tsc; s_pmp_win_flips = flips;
}
/* local PMPROF=2: statistical profile of image-1 policy runs by guest pc. Lifted code stores ctx->pc at every block
 * transfer and call return, so a sampler thread that reads each active lane's ctx->pc about every 100 us and books the
 * time since its last sweep to that address sees where lane time goes, with no hook on any hot path (call returns
 * take an inline fast path and block hops are tail calls, which PMPROF=1's hooks cannot see). */
enum { PMS_MAXL = 64 };
static spu_context* volatile s_pms_ctx[PMS_MAXL];
static volatile int s_pms_on[PMS_MAXL]; static volatile int s_pms_wid[PMS_MAXL];
static volatile long s_pms_nl;
static SPU_THREAD_LOCAL int t_pms_slot = -1;
static void pms_start(void);
static int pms_enter(spu_context* ctx)
{
    int s = t_pms_slot;
    if (s < 0) { s = (int)__atomic_fetch_add(&s_pms_nl, 1, __ATOMIC_ACQ_REL); if (s >= PMS_MAXL) { t_pms_slot = PMS_MAXL; return -1; } t_pms_slot = s; }
    if (s >= PMS_MAXL) return -1;
    s_pms_ctx[s] = ctx; s_pms_wid[s] = spurs_cur_wid() & 15;
    __atomic_store_n(&s_pms_on[s], 1, __ATOMIC_RELEASE);
    return s;
}
static void pms_leave(int s) { __atomic_store_n(&s_pms_on[s], 0, __ATOMIC_RELEASE); }
/* local PMSLOW_NS=n: spin n ns at every function entry of the lifted WWS job policy module (pm_wwsjob
 * spu_recomp_rc.c SPU_PMSLOW_FN, a temporary edit of the generated file) -- slows the dispatcher image and nothing
 * else, for a clean critical-path test. Reports entries and injected lane time per frame every 5 s. */
volatile unsigned long long g_pmslow_fn_ticks;
SPU_THREAD_LOCAL unsigned long long t_pmslow_fn_n;
static volatile long long s_pmslow_fn_n;
static int s_pmslow_ns;
static void pmslow_fn_init(void)
{
    const char* e = getenv("PMSLOW_NS"); const int ns = e ? atoi(e) : 0;
    if (ns <= 0) return;
    s_pmslow_ns = ns;
    const unsigned long long n0 = lp_now_ns(), t0 = __rdtsc(); unsigned long long n1;
    while ((n1 = lp_now_ns()) - n0 < 5000000ull) _mm_pause();
    const double tpns = (double)(__rdtsc() - t0) / (double)(n1 - n0);
    g_pmslow_fn_ticks = (unsigned long long)(ns * tpns + 0.5);
    fprintf(stderr, "[PMSLOW-FN] %d ns (%llu ticks, %.3f ticks/ns) spin at every WWS policy module function entry\n", ns, g_pmslow_fn_ticks, tpns);
}
static void pmslow_fn_fold(void)
{
    if (!t_pmslow_fn_n) return;
    __atomic_add_fetch(&s_pmslow_fn_n, (long long)t_pmslow_fn_n, __ATOMIC_RELAXED); t_pmslow_fn_n = 0;
    extern unsigned long long ps3_ms_now(void); extern unsigned cellGcm_flip_request_count(void);
    static volatile long long s_t, s_n; static volatile unsigned s_f; static volatile long s_lk;
    const long long now = (long long)ps3_ms_now();
    if (now - s_t < 5000 || __atomic_exchange_n(&s_lk, 1, __ATOMIC_ACQUIRE)) return;
    if (now - s_t >= 5000) {
        const long long n = s_pmslow_fn_n; const unsigned f = cellGcm_flip_request_count();
        if (s_t && f != s_f) {
            const double fr = (double)(f - s_f), per = (double)(n - s_n) / fr;
            fprintf(stderr, "[PMSLOW-FN] %.1f fps, %.0f entries/frame, injected %.2f lane ms/frame\n",
                    fr * 1000.0 / (double)(now - s_t), per, per * (double)s_pmslow_ns * 1e-6);
        }
        s_t = now; s_n = n; s_f = f;
    }
    __atomic_store_n(&s_lk, 0, __ATOMIC_RELEASE);
}
typedef struct { unsigned long long t0, s[3], j0; } pmp_run_t;
static void pmp_run_begin(pmp_run_t* r, uint32_t pc)
{
    spu_pmprof_tls* p = &g_spu_pmp;
    p->on = 1; p->in_job = (pc & SPU_LS_MASK) >= 0x4000u; p->pm_ret = 0xFFFFFFFFu;
    if (p->in_job) p->a.start_job++;
    for (int i = 0; i < 3; i++) r->s[i] = p->a.side_t[i];
    r->j0 = p->a.jobs;
    r->t0 = p->t_last = p->job_t0 = p->t_pc = __rdtsc();
    p->last_pcb = p->in_job ? (uint32_t)PMP_PCB : (pc & SPU_LS_MASK) >> 5;
}
static void pmp_run_done(uint32_t wid, const pmp_run_t* r)
{
    spu_pmprof_tls* p = &g_spu_pmp;
    const unsigned long long now = __rdtsc(), d = now - r->t0;
    p->a.side_t[p->in_job] += now - p->t_last; p->t_last = now;
    { const uint64_t dpc = now - p->t_pc; p->a.pc_t[p->last_pcb] += dpc; if (p->in_job == 2) p->a.pc_svc[p->last_pcb] += dpc; }
    if (p->in_job) { p->a.job_open_end++; p->a.job_t += now - p->job_t0; }
    p->on = 0; p->in_job = 0; p->pm_ret = 0xFFFFFFFFu;
    const unsigned w = wid & 15;
    p->a.runs++; p->a.run_t += d; p->a.wrun[w]++; p->a.wrun_t[w] += d;
    for (int i = 0; i < 3; i++) p->a.wside[w][i] += p->a.side_t[i] - r->s[i];
    p->a.wjobs[w] += p->a.jobs - r->j0;
    if (p->a.jobs == r->j0 && p->a.side_t[1] == r->s[1] && p->a.side_t[2] == r->s[2]) { p->a.empty_n++; p->a.empty_t += d; }
    if (now - p->fold_t < 50000000ull) return;
    p->fold_t = now;
    while (__atomic_exchange_n(&s_pmp_lock, 1, __ATOMIC_ACQUIRE)) _mm_pause();
    uint64_t* g = (uint64_t*)&s_pmp_g; const uint64_t* l = (const uint64_t*)&p->a;
    for (size_t i = 0; i < sizeof(spu_pmprof_acc) / 8; i++) g[i] += l[i];
    memset(&p->a, 0, sizeof p->a);
    pmp_report_locked(now);
    __atomic_store_n(&s_pmp_lock, 0, __ATOMIC_RELEASE);
}
/* Fold one finished policy-module run (ticks t0..now) into this thread's sums. */
static void lp_run_done(uint32_t wid, unsigned long long t0, int busy, int tw)
{
    unsigned long long now = __rdtsc(), d = now - t0;
    long long* a = t_lpa[wid & 15];
    a[LPA_TOT] += (long long)d; a[LPA_RUNS]++;
    if (tw) a[LPA_TW] += (long long)d;
    const long long w = t_lp_w;   /* v98f sampling weight */
    a[LPA_LLAR] += (long long)g_spu_lp.llar * w; a[LPA_LLREP] += (long long)g_spu_lp.llar_rep * w;
    if (busy) { a[LPA_BUSYT] += (long long)d; a[LPA_BUSY]++; }
    if (w) for (int c = 0; c < LP_NCAT; c++) { a[c] += (long long)g_spu_lp.t[c] * w; t_lpa_n[wid & 15][c] += (long long)g_spu_lp.n[c] * w; }
    t_lpa_dirty = 1;
    if (now >= t_lpa_next) {
        t_lpa_next = now + 100000000ull;   /* ~25-50 ms at 2-4 GHz */
        lp_flush();
        if (now >= s_lp_next_chk) { s_lp_next_chk = now + 400000000ull; lp_report(now); }
    }
}

extern int spu_run_with_halt(void (*)(spu_context*), spu_context*);

/* Counters the intercepts in spu_channels.c maintain for the CURRENT run
 * (single writer per run; reads are diagnostic). */
/* Thread-local since 2026-10-04: several SPURS kernel threads per instance
 * (SPURS_WKL_THREADS) run policy modules concurrently; each reads its own run's
 * counts right after the run. */
#ifndef SPU_PM_TLS
#ifdef _MSC_VER
#define SPU_PM_TLS __declspec(thread)
#else
#define SPU_PM_TLS _Thread_local
#endif
#endif
SPU_PM_TLS volatile unsigned g_spurs_pm_polls = 0;   /* selectWorkload calls this run */
SPU_PM_TLS volatile unsigned g_spurs_pm_exited = 0;  /* set when exitToKernel was taken */
/* v31: one-shot hook called on the FIRST selectWorkload poll of a run (= the module
 * found work). cellSpurs.c arms it for rotate-mode runs of SPURS_PAR_LANES workloads so
 * the other lanes start helping while this lane drains the batch. */
SPU_PM_TLS void (*g_spurs_pm_poll_hook)(void) = 0;
/* local: the handwritten dispatcher (spu/pm_wwsjob/pm_main.h) asks this at the end of a run that found work: 1 = go
 * round again inside the same run, with everything the kernel does between two runs already done. Set by the lane chain
 * (cellSpurs.c); 0 = leave, as the original does. */
SPU_PM_TLS int (*g_spurs_pm_again)(void) = 0;
/* -1 = not decided yet, 0 = the translated dispatcher, 1 = the handwritten one */
int g_pm_native = -1;
volatile unsigned g_wws_batch_gets = 0;   /* loadCommands (LS 0xC00) fetch count, spu_dma.h */

/* v31d stall breaker: per (wid, lane) "start fresh on the next run" requests from the
 * SPURS kernel (cellSpurs.c). A fresh context = the same reset a workload-data change
 * does (zeroed LS, PM image reloaded, full attach->claim cycle; SPURS_PM_FRESH=1 ran
 * every dispatch that way). */
static volatile unsigned char s_pm_force_fresh[16][8];
void spurs_pm_force_fresh(uint32_t wid)
{
    if (wid < 16) for (int i = 0; i < 8; i++) s_pm_force_fresh[wid][i] = 1;
}

static spu_context* volatile s_pm_ctx_pub[16][8];   /* v31h: mirror of s_pm_ctx for the hang dump */
static volatile uint64_t s_pm_data_pub[16][8];
/* v31h: hang-dump view of every lane's persistent PM context of one workload. */
void spurs_pm_dump_lanes(uint32_t wid)
{
    if (wid >= 16) return;
    for (int l = 0; l < 8; l++) {
        spu_context* c = s_pm_ctx_pub[wid][l];
        if (!c) continue;
        fprintf(stderr, "[lanes] w%u lane %d ctx=%p data=0x%llX pc=0x%05X status=0x%X\n", wid, l, (void*)c,
                (unsigned long long)s_pm_data_pub[wid][l], (unsigned)c->pc, (unsigned)c->status);
        for (uint32_t o = 0x1260; o < 0x1300; o += 32) {
            fprintf(stderr, "[lanes]   LS %05X:", o);
            for (int w = 0; w < 8; w++) {
                const uint8_t* p = c->ls + o + w * 4;
                fprintf(stderr, " %02X%02X%02X%02X", p[0], p[1], p[2], p[3]);
            }
            fprintf(stderr, "\n");
        }
        { const uint8_t* p = c->ls + 0x14B0;
          fprintf(stderr, "[lanes]   LS 014B0:");
          for (int w = 0; w < 8; w++) fprintf(stderr, " %02X%02X%02X%02X", p[w*4], p[w*4+1], p[w*4+2], p[w*4+3]);
          fprintf(stderr, "\n"); }
    }
}

/* v103B [FREEZE-SPURS]: one compact entry per lane of a workload for the F8 dump: pc, status, the data the
 * context was last run with, and the WWS job pipeline words (LS 0x12A0 loadJobState / 0x12C0 nextLoad /
 * 0x12D0 load / 0x12E0 run / 0x12F0 store, first word of each quad) + the cached queue line head (0x14B0). */
void spurs_pm_lane_brief(uint32_t wid, char* b, int cap)
{
    int p = 0;
    if (!b || cap < 2) return;
    b[0] = 0;
    if (wid >= 16) return;
    for (int l = 0; l < 8 && p < cap - 160; l++) {
        spu_context* c = s_pm_ctx_pub[wid][l];
        if (!c) continue;
        const uint8_t* ls = *(const uint8_t* volatile*)&c->ls;
        if (!ls) continue;   /* lane being reset right now (memset + init) */
        #define LW(o) ((unsigned)ls[(o)] << 24 | (unsigned)ls[(o)+1] << 16 | (unsigned)ls[(o)+2] << 8 | (unsigned)ls[(o)+3])
        p += snprintf(b + p, (size_t)(cap - p), " | l%d pc %05X st %X data %llX ff %u pipe %08X %08X %08X %08X %08X q %08X %08X",
                      l, (unsigned)c->pc, (unsigned)c->status, (unsigned long long)s_pm_data_pub[wid][l],
                      (unsigned)s_pm_force_fresh[wid][l], LW(0x12A0), LW(0x12C0), LW(0x12D0), LW(0x12E0), LW(0x12F0), LW(0x14B0), LW(0x14B4));
        #undef LW
    }
}

#include <windows.h>
/* PIPE (2026-12-16): per lane "policy module running" flag and exit count, for ps3_pipe_wait_wid. */
static volatile long s_pm_busy[16][8], s_pm_gen[16][8];
/* local: the end of a run and the start of the next in one go (g_spurs_pm_again). 0 = the next one has to start fresh. */
int spurs_pm_run_boundary(uint32_t wid, uint32_t lane)
{
    if (wid >= 16 || lane >= 8 || s_pm_force_fresh[wid][lane]) return 0;
    s_pm_gen[wid][lane]++;
    return 1;
}
/* Wait until every lane of wid that is running now has left its policy module once (the job manager returns
 * when its queue is empty), so jobs started before the call are done. Gives up after max_ms. 1 = done, 0 = gave up. */
int ps3_pipe_wait_wid(int wid, double max_ms)
{
    if (wid < 0 || wid >= 16) return 1;
    long g0[8]; int any = 0;
    for (int l = 0; l < 8; l++) { g0[l] = s_pm_gen[wid][l]; any |= s_pm_busy[wid][l] != 0; }
    if (!any) return 1;
    LARGE_INTEGER f, t0, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    for (unsigned spin = 0;; spin++) {
        int busy = 0;
        for (int l = 0; l < 8; l++) if (s_pm_busy[wid][l] && s_pm_gen[wid][l] == g0[l]) busy = 1;
        if (!busy) return 1;
        QueryPerformanceCounter(&t);
        if ((double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart > max_ms) return 0;
        if (spin < 64) YieldProcessor(); else SwitchToThread();
    }
}

/* DFREE (local): snapshot of the particle (w0) lanes for the delayed free in cellSpurs.c. mask = lanes running now. */
unsigned ps3_w0_snap(long gen[8])
{
    unsigned m = 0;
    for (int l = 0; l < 8; l++) { gen[l] = s_pm_gen[0][l]; if (s_pm_busy[0][l]) m |= 1u << l; }
    return m;
}
/* 1 = every lane in mask has left its policy module since the snapshot (or is idle now). */
int ps3_w0_passed(const long gen[8], unsigned m)
{
    for (int l = 0; l < 8; l++) if ((m >> l & 1) && s_pm_busy[0][l] && s_pm_gen[0][l] == gen[l]) return 0;
    return 1;
}

int spu_run_policy_module(spu_lifted_entry_fn entry, int image_id,
                          const uint8_t* pm_host, uint32_t pm_size,
                          uint64_t wkl_data, uint32_t wid, uint32_t spurs_ea,
                          uint32_t spu_num)
{
    if (!entry || !pm_host || !pm_size || pm_size > SPU_LS_SIZE - 0xA00)
        return -1;

    /* Reuse one context per thread: this runs per policy dispatch (thousands
     * per second with the SPURS workload churn live), and a fresh 260KB
     * calloc/free each time was allocator + page-zeroing churn. The explicit
     * memset preserves the exact fresh-zero semantics calloc provided. */
    /* PERSISTENT context per (workload, virtual SPU): a real policy module
     * stays RESIDENT on its SPU -- its LS carries continuation state between
     * scheduling quanta (the wwsjob PM caches the last-seen queue line at LS
     * 0x14B0 and its staging rings at 0x12xx; a freshly zeroed context every
     * dispatch made it treat every re-entry as first contact and it could
     * never progress its claim/stage pipeline). Image + context init happen
     * once; re-entries keep LS and only refresh the entry registers and the
     * (possibly game-updated) kernel-context fields. */
    enum { SPURS_PM_MAX_WKL = 16 };
    static spu_context* s_pm_ctx[SPURS_PM_MAX_WKL][8];
    if (wid >= SPURS_PM_MAX_WKL || spu_num >= 8) return -1;
    spu_context* ctx = s_pm_ctx[wid][spu_num];
    int first = 0;
    /* SPURS_PM_FRESH=1: treat EVERY dispatch as first contact (zeroed LS, image
     * reloaded). A/B against the persistent default: with persistence, the wwsjob
     * PM's first entry attaches + claims exactly ONE ticket then yields, and every
     * RE-entry takes a stale-state path that does NOTHING (LS 0x12A0/0x12C0/0x12F0
     * job-pipeline slots persist; entry only partially re-inits them) -- LBP's
     * 10-ticket loading queue stalls at lanes {1,2} forever. Fresh contexts make
     * each dispatch run the full attach->claim->yield cycle, so repeated kernel
     * dispatches drain the queue one ticket at a time (the persistent-LS claim
     * that motivated the cache predates the r4 word0/word1 layout fix). */
    static int s_fresh = -1;
    if (s_fresh < 0) s_fresh = getenv("SPURS_PM_FRESH") ? 1 : 0;
    /* Reset the persistent context when the workload's DATA (queue EA)
     * changes: the game re-points a wid at a NEW job queue once the old one
     * drains, and a real SPURS kernel reloads the policy module fresh on a
     * workload switch. Carrying queue A's LS (header cache 0x14B0, busy
     * masks 0x1270/0x1280, records) into queue B made the PM see stale
     * state and claim nothing (observed: LBP's second loading queue sat at
     * lanes {0,...} while the first drained fine). */
    static uint64_t s_pm_data[SPURS_PM_MAX_WKL][8];
    if (!ctx) {
        ctx = (spu_context*)malloc(sizeof(spu_context));
        if (!ctx) return -1;
        s_pm_ctx[wid][spu_num] = ctx;
        first = 1;
        s_pm_force_fresh[wid][spu_num] = 0;   /* v102: a brand-new context is fresh; a pending request (AddWorkload) must not reset it again on the next run */
        /* SPU_CTX_LOG=1: policy-module contexts are PERSISTENT and there is one
         * per (workload, spu_num) -- a workload with readyCount 8 legitimately
         * runs on several simulated SPUs, which then contend its lock lines
         * exactly as real SPUs would. Counting only the job contexts in
         * spu_lifted_job.h reports "two contexts" for a run that has five, and
         * makes correct multi-SPU execution look like duplicated state. */
        { static int s_cl = -1;
          if (s_cl < 0) s_cl = getenv("SPU_CTX_LOG") ? 1 : 0;
          if (s_cl) fprintf(stderr, "[spu-ctx] new POLICY context %p wid=%u spu_num=%u\n",
                            (void*)ctx, wid, spu_num); }
        memset(ctx, 0, sizeof(*ctx));
        spu_context_init(ctx, 0);
    } else if (s_pm_force_fresh[wid][spu_num]) {
        s_pm_force_fresh[wid][spu_num] = 0;
        first = 1;
        memset(ctx, 0, sizeof(*ctx));
        spu_context_init(ctx, 0);
    } else if (s_fresh || s_pm_data[wid][spu_num] != wkl_data) {
        if (!s_fresh) {
            static int _n = 0;
            if ((_n < 400 && _n++ < 400))   /* v31c: was 8 -- need every list switch near a freeze */
                fprintf(stderr, "[spurs-pm] wid=%u spu=%u workload data changed "
                        "0x%llX -> 0x%llX: fresh PM context\n", wid, spu_num,
                        (unsigned long long)s_pm_data[wid][spu_num],
                        (unsigned long long)wkl_data);
        }
        first = 1;
        memset(ctx, 0, sizeof(*ctx));
        spu_context_init(ctx, 0);
    }
    s_pm_data[wid][spu_num] = wkl_data;
    s_pm_ctx_pub[wid][spu_num] = ctx; s_pm_data_pub[wid][spu_num] = wkl_data;
    ctx->image_id    = image_id;
    ctx->policy_mode = 1;

    /* PM image at its load base (first entry only -- LS persists). */
    if (first)
        memcpy(ctx->ls + 0xA00, pm_host, pm_size);

    /* SpursKernelContext at LS 0x100 (fields big-endian, like all guest data). */
    uint8_t* ls = ctx->ls;
#define KBE32(off, v) do { uint32_t _v = (v); ls[(off)] = (uint8_t)(_v >> 24); \
        ls[(off)+1] = (uint8_t)(_v >> 16); ls[(off)+2] = (uint8_t)(_v >> 8);   \
        ls[(off)+3] = (uint8_t)_v; } while (0)
    /* wklCurrentAddr is a 64-BIT pointer (vm::bcptr<void,u64>), so it occupies
     * 0x1D0..0x1D7 and everything after it sits 4 bytes higher than a u32 would
     * put it. Writing it as a u32 shifted the whole tail of the struct:
     * exitToKernelAddr landed on selectWorkloadAddr's slot and selectWorkloadAddr
     * fell off into moduleId, leaving 0x1E4 zero. The wwsjob PM reads both --
     * `lqa $2,0x1e0; bisl $0,$2` at LS 0x3588 calls exitToKernel, and
     * `lqa $7,0x1e0; rotqbyi $6,$7,4; bisl $0,$6` at LS 0x35A0 calls
     * selectWorkload -- so it called our exit intercept for every poll and
     * branched to 0 for every select. It also tests wklCurrentId (0x1DC) against
     * 1, which only reads sensibly at the correct offset. */
    KBE32(0x1C0, 0);                    /* spurs EA hi32 (u64 ptr)  */
    KBE32(0x1C4, spurs_ea);             /* spurs EA lo32            */
    KBE32(0x1C8, spu_num);              /* spuNum (virtual SPU / lane row) */
    KBE32(0x1CC, 8);                    /* dmaTagId (kernel's tag)  */
    KBE32(0x1D0, 0);                    /* wklCurrentAddr hi32 (u64 ptr) */
    KBE32(0x1D4, 0xA00);                /* wklCurrentAddr lo32 = PM load base */
    KBE32(0x1D8, wid);                  /* wklCurrentUniqueId       */
    KBE32(0x1DC, wid);                  /* wklCurrentId             */
    KBE32(0x1E0, SPURS_PM_EXIT_TO_KERNEL_LS);
    KBE32(0x1E4, SPURS_PM_SELECT_WORKLOAD_LS);
#undef KBE32

    /* Entry registers per cellSpursModuleEntry. */
    ctx->gpr[0]._u32[0] = SPURS_PM_EXIT_TO_KERNEL_LS;  /* return-to-kernel link */
    ctx->gpr[1]._u32[0] = 0x3FFB0;                     /* stack (PM reloads its own) */
    /* ...except it does NOT: the PM's real entry is LS 0xA00, whose prologue
     * is `lqa $1,<stack slot>; ai $2,$1,32; il $5,0; stqd $2,0($1);
     * stqd $5,0x10($1); stqd $5,0x20($1); br <main>`. The lifted entry is
     * <main> (0x2BF0), so that prologue never ran and the PM -- and every job
     * it calls -- ran on 0x3FFB0, i.e. INSIDE the interrupt handler's register
     * save area (0x3FA00..0x3FFF0: stub at 0x3FEC0, r76-r79 at 0x3FE80). Each
     * stall-notify interrupt taken while a job ran overwrote the job's stack
     * frames (inFamous BatchJobList: garbage buffer pointers, output written
     * over its own command stream, `stop 0` trap). Emulate the prologue: find
     * `lqa $1,X` in the first 8 words of the PM and take its stack from LS X
     * (inFamous: 0x1540 -> 0x3F990). SPURS_PM_STACK=0 restores 0x3FFB0. */
    {   static int s_ps = -1;
        if (s_ps < 0) { const char* e = getenv("SPURS_PM_STACK"); s_ps = (e && *e == '0') ? 0 : 1; }
        uint32_t slot = 0xFFFFFFFFu, prologue = 0;
        if (s_ps) {
            for (uint32_t a = 0xA00; a < 0xA20; a += 4) {
                uint32_t w = ((uint32_t)ls[a] << 24) | ((uint32_t)ls[a+1] << 16) | ((uint32_t)ls[a+2] << 8) | ls[a+3];
                if ((w >> 23) == 0x061 && (w & 0x7F) == 1) {   /* lqa $1, i16<<2 */
                    slot = (((w >> 7) & 0xFFFF) << 2) & 0x3FFF0;
                    prologue = a;
                    break;
                }
            }
        }
        if (s_ps && slot != 0xFFFFFFFFu) {
            uint32_t sp = (((uint32_t)ls[slot] << 24) | ((uint32_t)ls[slot+1] << 16) |
                           ((uint32_t)ls[slot+2] << 8) | ls[slot+3]) & 0x3FFF0;
            if (sp >= 0x10000 && sp < 0x3FFF0) {
                ctx->gpr[1] = spu_ls_read128(ctx, slot);   /* BE LS quad -> host register layout */
                /* the backchain stores the prologue makes */
                memset(ls + sp, 0, 48);
                for (int k = 0; k < 4; k++) {               /* stqd ($1 + 32) */
                    uint32_t v = (((uint32_t)ls[slot+4*k] << 24) | ((uint32_t)ls[slot+4*k+1] << 16) |
                                  ((uint32_t)ls[slot+4*k+2] << 8) | ls[slot+4*k+3]) + 32u;
                    ls[sp+4*k] = (uint8_t)(v >> 24); ls[sp+4*k+1] = (uint8_t)(v >> 16);
                    ls[sp+4*k+2] = (uint8_t)(v >> 8); ls[sp+4*k+3] = (uint8_t)v;
                }
                static int _n = 0;
                if ((_n < 2 && _n++ < 2)) fprintf(stderr, "[spurs-pm] PM stack from LS 0x%05X: r1=0x%05X (reg %08X) (prologue at 0x%05X)\n", slot, sp, ctx->gpr[1]._u32[0], prologue);
            }
        }
    }
    ctx->gpr[3]._u32[0] = 0x100;                       /* context */
    /* r4 layout is LO-WORD-IN-PREFERRED, not a big-endian u64: verified
     * against the authentic wwsjob PM bytes (entry 0x2BF0 `stqa r4,0x14E0`,
     * attach 0x2720 `brz r4`/`wrch MFC_EAL, r4` -- it treats r4's PREFERRED
     * WORD as the 32-bit queue EA, and `shlqbyi r4,4`'s next word as the aux
     * half). Passing {hi,lo} put 0 in the preferred slot, so the queue attach
     * early-returned on every run: tickets got claimed via the shifted copy
     * but the job-list header never DMA'd in, and the PM wedged forever in
     * its staged-job wait (LBP's post-intro loading freeze). */
    /* ...and the CLAIM path reads the EA from the shlqbyi(r4,4) copy (LS
     * 0x13F0, via func_3038 -> 2418), i.e. r4's SECOND word. Both word 0
     * (attach) and word 1 (claim) must carry the 32-bit EA; the hi half
     * rides in words 2-3. */
    /* 2026-10-04 (inFamous): the REAL kernel passes the 64-bit workload arg in
     * r4's preferred DOUBLEWORD (RPCS3 spursKernelDispatchWorkload:
     * gpr[4]._u64[1] = arg), i.e. word0 = arg>>32, word1 = arg & 0xFFFFFFFF.
     * The wwsjob PM's word-0 path (0x2C38 -> 0x2720) is an OPTIONAL per-SPU
     * audit/stat attach: it is skipped (`biz r4`) when the hi word is 0, which
     * it is for every 32-bit EA. With the EA in word 0 the PM treated the job
     * list header as an audit header and on EVERY PM entry PUT two quads to
     * hdr + 0x40 + 16*(spuNum + hdr[0x20]) -- for BatchJobList (hdr[0x20]=0xF)
     * that is 0x48C001B0..0x48C001FF, i.e. INSIDE job list 1. The PM then
     * walked list 1 past its end (row1 = 22) and list 2 never completed:
     * the ~30 s loading-screen/black-screen stall. The claim path reads
     * word 1 (shlqbyi r4,4 -> LS 0x13F0) and is unaffected.
     * SPURS_PM_R4_LEGACY=1 restores the old {lo,lo,hi,hi} layout (it was
     * introduced for LBP; re-test LBP with the real layout before relying on it). */
    static int s_r4_legacy = -1;
    if (s_r4_legacy < 0) { const char* e = getenv("SPURS_PM_R4_LEGACY"); s_r4_legacy = (e && *e == '1') ? 1 : 0;
        fprintf(stderr, "[spurs-pm] r4 layout: %s\n", s_r4_legacy ? "LEGACY {lo,lo,hi,hi}" : "real {hi,lo} (u64 in preferred dword)"); }
    if (s_r4_legacy) {
        ctx->gpr[4]._u32[0] = (uint32_t)wkl_data;          /* attach reads word0  */
        ctx->gpr[4]._u32[1] = (uint32_t)wkl_data;          /* claim reads word1   */
        ctx->gpr[4]._u32[2] = (uint32_t)(wkl_data >> 32);
        ctx->gpr[4]._u32[3] = (uint32_t)(wkl_data >> 32);
    } else {
        ctx->gpr[4]._u32[0] = (uint32_t)(wkl_data >> 32);  /* attach: 0 -> skipped */
        ctx->gpr[4]._u32[1] = (uint32_t)wkl_data;          /* claim reads word1   */
        ctx->gpr[4]._u32[2] = 0;
        ctx->gpr[4]._u32[3] = 0;
    }
    ctx->gpr[5]._u32[0] = 0;                           /* poll status */

    g_spurs_pm_polls  = 0;
    g_spurs_pm_exited = 0;

    /* RUN/END tracing: thousands of policy dispatches per second made these
     * unconditional fprintf+fflush pairs a real fraction of movie playback.
     * Default off; SPURS_PM_TRACE=1 restores them (first 64 + every 4096th
     * so an enabled trace can't flood either). */
    static int s_trace = -1;
    if (s_trace < 0) s_trace = getenv("SPURS_PM_TRACE") ? 1 : 0;
    static unsigned long s_runs = 0;
    unsigned long runno = s_trace ? ++s_runs : 0;
    int log_this = s_trace && (runno <= 64 || (runno & 0xFFF) == 0);
    if (log_this) {
        fprintf(stderr, "[spurs-pm] RUN#%lu wid=%u data=0x%llX spurs=0x%08X image=%d entry=0xA00 size=%u\n",
                runno, wid, (unsigned long long)wkl_data, spurs_ea, image_id, pm_size);
        fflush(stderr);
    }

    /* SPURS_PM_FLOW=1: capture this run's cross-function transfer trail (drain
     * hook in spu_drain.c) and dump it IF the run performed a PUTLLC (= a queue
     * claim) -- reconstructs the post-claim decision path that ends in a bare
     * exit-to-kernel instead of job staging. Only spu_num 0 is traced (the
     * concurrent lanes would interleave the buffer). */
    extern uint32_t g_pm_flow_buf[]; extern volatile unsigned g_pm_flow_n;
    extern void* volatile g_pm_flow_ctx;
    extern volatile unsigned g_spu_putllc_count;
    extern volatile unsigned g_spu_putllc_sync_hit;
    extern uint32_t g_barrier_sync_watch;
    static int s_flow = -1;
    if (s_flow < 0) s_flow = getenv("SPURS_PM_FLOW") ? 1 : 0;
    unsigned putllc_before = s_flow ? g_spu_putllc_sync_hit : 0;
    (void)g_spu_putllc_count;
    /* Trace ONLY the stalled queue's own runs: wkl_data == the sync EA the PPU
     * barrier/ticket probes armed (ticket-pub arms it at first publish, before
     * the PM's first work pass). Idle re-runs of this wid matter as much as the
     * claim run -- the empty-cursor path returns without any PUTLLC. */
    /* SPURS_PM_FLOW_ALL=1: trace EVERY spu_num-0 run of this workload without
     * requiring the PPU-side barrier probe to have armed g_barrier_sync_watch.
     * Needed to answer "does the job's buffer-binding routine (pm 0x3098, the
     * only writer of logicalToBufferNumArray@0x11B0 + jobState@0x12C0) ever
     * execute?" on a run that never reaches the barrier at all -- the RPCS3
     * guest dump shows a working SPU has 0x11B0 bound and runJobNum=0, ours
     * has 0x11B0 == 0 and runJobNum == -1. */
    static int s_flow_all = -1;
    if (s_flow_all < 0) s_flow_all = getenv("SPURS_PM_FLOW_ALL") ? 1 : 0;
    int tracing = (s_flow && spu_num == 0 && g_pm_flow_ctx == 0 &&
                   (s_flow_all ||
                    (g_barrier_sync_watch &&
                     (uint32_t)wkl_data == g_barrier_sync_watch)));
    static volatile unsigned long long s_flow_arm_ms;
    extern unsigned long long ps3_ms_now(void);
    if (tracing) {
        g_pm_flow_n = 0; g_pm_flow_ctx = ctx;
        s_flow_arm_ms = ps3_ms_now();
        { static int _a = 0; if ((_a < 8 && _a++ < 8)) {
            fprintf(stderr, "[pm-flow] ARM wid=%u spu=%u (watch=0x%08X)\n",
                    wid, spu_num, g_barrier_sync_watch); fflush(stderr); } }
        /* Watchdog: the traced run has been observed to HANG the jobmanager
         * kernel thread (the claim run never returns -> no later dispatch can
         * report). A detached thread dumps the partial trail after 5s; the
         * trail's LAST pc names the looping lifted function. */
        { static int s_wd_started = 0;
          if (!s_wd_started) { s_wd_started = 1;
            extern void spurs_pm_flow_watchdog_start(void);
            spurs_pm_flow_watchdog_start(); } }
    }

    /* SPURS_PM_PIPE=1: trace how the WWS job PIPELINE state evolves across
     * kernel dispatches. Prints the pipeline counters (loadJobState@0x12A0
     * preferred hword, nextLoadJobNum@0x12C0, loadJobNum@0x12D0, runJobNum@
     * 0x12E0, storeJobNum@0x12F0) before and after each PM run, plus the pc
     * spu_run_with_halt halted at. Answers: does re-entry advance the pipeline
     * or reset/stall it? Only wid<=1 (jobmanager) traced, first 4000 runs. */
    static int s_pipe = -1;
    if (s_pipe < 0) s_pipe = getenv("SPURS_PM_PIPE") ? 1 : 0;
    /* trace ALL workloads (the jobmanager is wid=12, not <=1); 4000-run cap bounds volume */
    int pipe_this = s_pipe && spu_num == 0;
    uint32_t st_before = 0;
    if (pipe_this) {
        const uint8_t* L = ctx->ls;
        #define HW(o) ((L[(o)+2]<<8)|L[(o)+3])   /* preferred hword (bytes 2-3) */
        st_before = HW(0x12A0);
        (void)st_before;
        #undef HW
    }

    /* SPURS_PM_CLAIMLOG=1: per-run claim-vs-stage summary for BOTH lanes.
     * The loading freeze's signature is a dispatch that CLAIMS a ticket
     * (sync-PUTLLC hit) but never STAGES its job (no loadCommands GET): the
     * claimed ticket is eaten and the batch's barrier can never release
     * (observed: 4-job batch, counter=4, lanes {2,1}). Diffing the sync-PUTLLC
     * and 0xC00-GET counters across each run names that dispatch and shows the
     * LS pipeline state it left behind. */
    static int s_claimlog = -1;
    if (s_claimlog < 0) s_claimlog = getenv("SPURS_PM_CLAIMLOG") ? 1 : 0;
    unsigned batch_before = g_wws_batch_gets;
    unsigned claim_before = g_spu_putllc_sync_hit;

    /* WWS_LATE=<sec>[:<wid>]: after <sec> seconds, log the first 80 PM runs
     * (of <wid>, default any) with the job-list sync row 0..1 of the workload's
     * data before/after, the LS pipeline state and the stall/interrupt state.
     * For hangs that only start late (inFamous' BatchJobList, ~30 s in). */
    static long long s_late = -2; static int s_late_wid = -1; static unsigned long long s_late_t0;
    if (s_late == -2) { const char* e = getenv("WWS_LATE"); s_late = e ? atoll(e) : -1;
        if (e && strchr(e, ':')) s_late_wid = atoi(strchr(e, ':') + 1);
        extern unsigned long long ps3_ms_now(void); s_late_t0 = ps3_ms_now(); }
    int late_this = 0; uint8_t late_row_before[32];
    if (s_late >= 0 && (s_late_wid < 0 || (int)wid == s_late_wid)) {
        extern unsigned long long ps3_ms_now(void);
        static volatile long s_late_n;
        (void)s_late_n;
        if (ps3_ms_now() - s_late_t0 >= (unsigned long long)s_late * 1000ull) {
            late_this = 1;
            extern uint8_t* vm_base;
            memcpy(late_row_before, vm_base + (uint32_t)wkl_data + 0x40, 32);
        }
    }
    /* WWS_RUNWATCH=<ms>: a PM run that has not returned after <ms> is sampled
     * once a second by a watchdog thread (pc, link, depth, status, events,
     * interrupt/stall state, pipeline words) -- names the loop a stuck SPURS
     * kernel quantum is spinning in. */
    extern int spurs_runwatch_begin(void* ctx, unsigned wid, unsigned sn);
    extern void spurs_runwatch_end(void* ctx);
    int runwatched = spurs_runwatch_begin(ctx, wid, spu_num);
    { extern spu_lifted_entry_fn spu_rc_select(spu_lifted_entry_fn f);   /* v95: register-cached twin */
      entry = spu_rc_select(entry); }
    /* v96a [LANEPROF]: time this run and the helpers inside it (nest-safe). */
    spu_laneprof_tls lp_saved; unsigned long long lp_t0 = 0; int lp_w = 0;
    const int lp_on = spu_laneprof_on();
    extern volatile long g_spurs_ppu_tw;   /* cellSpurs.c: > 0 while the PPU spins in a CTaskMgr wait */
    const int lp_tw = lp_on && g_spurs_ppu_tw > 0;
    if (lp_on) { lp_saved = g_spu_lp; memset(&g_spu_lp, 0, sizeof g_spu_lp); lp_w = spu_lp_detail_this_run(); g_spu_lp.on = lp_w != 0; lp_t0 = __rdtsc(); }
    if (lp_on) { lc_start(); if (!((s_lc_seen >> (wid & 15)) & 1)) __atomic_or_fetch(&s_lc_seen, 1L << (wid & 15), __ATOMIC_RELAXED);
                 __atomic_add_fetch(&s_lc_active[wid & 15], 1, __ATOMIC_RELAXED); }   /* v147 [LANECONC] */
    { void (*ph)(int) = g_prof_spu_wid_hook; if (ph) ph((int)wid); }                  /* v147 PS3_PROF_WID */
    const int put_tag_wid0 = t_spurs_cur_wid; const int* put_tag_ovl0 = t_spurs_cur_ovl;
    t_spurs_cur_wid = (int)wid; t_spurs_cur_ovl = &ctx->resident_ovl;
    unsigned long long lcpu_c0 = 0, lcpu_t0 = 0; int lcpu_cpu0 = -1;                  /* v221A [LANECPU] */
    if (lp_on && lcpu_on()) lcpu_begin(&lcpu_c0, &lcpu_t0, &lcpu_cpu0);
    extern int w6tl_wid; extern void w6tl_run(int lane, unsigned long long t0, int busy);   /* v246 W6TL diagnostic */
    const unsigned long long w6tl_t0 = ((int)wid == w6tl_wid) ? w6tl_qpc() : 0;
    extern SPU_THREAD_LOCAL unsigned long long g_w6tl_ovl;
    if (w6tl_t0) g_w6tl_ovl = (ctx->resident_ovl >= 200 && ctx->resident_ovl < 264) ? 1ull << (ctx->resident_ovl - 200) : 0;
    /* local: SPURS_WKL_SLOW=<wid>:<pct> (spu_laneprof.h) */
    static int s_ws_wid = -2; static unsigned s_ws_pct;
    if (__builtin_expect(s_ws_wid == -2, 0)) {
        const char* e = getenv("SPURS_WKL_SLOW"); int w = -1; unsigned p = 0;
        if (e && *e) { w = atoi(e); const char* c = strchr(e, ':'); p = c ? (unsigned)atoi(c + 1) : 100; }
        s_ws_pct = p; s_ws_wid = (w >= 0 && p) ? w : -1;
        if (s_ws_wid >= 0) fprintf(stderr, "[WKL-SLOW] workload w%d runs slowed by %u%%\n", s_ws_wid, s_ws_pct);
    }
    const spu_wslow_tls ws_saved = g_spu_wslow;
    { extern SPU_THREAD_LOCAL int t_jobov_wid; t_jobov_wid = (int)wid; }   /* local JOBOV */
    g_spu_wslow.pct = ((int)wid == s_ws_wid) ? s_ws_pct : 0; g_spu_wslow.t = __rdtsc();
    if (job_slow_on() && ctx->resident_ovl == s_js_ovl) g_spu_wslow.pct = s_js_pct;   /* local: SPURS_JOB_SLOW */
    { static int s_pm = -1;   /* local: SPURS_PM_SLOW=<pct> (spu_laneprof.h) */
      if (__builtin_expect(s_pm < 0, 0)) { const char* e = getenv("SPURS_PM_SLOW"); g_spu_pmslow_pct = e ? (unsigned)atoi(e) : 0; s_pm = 1;
          if (g_spu_pmslow_pct) fprintf(stderr, "[PM-SLOW] WWS job policy module runs slowed by %u%%\n", g_spu_pmslow_pct); }
      if (g_spu_pmslow_pct) { t_spu_pmslow_in_job = 0;
          if (ctx->image_id == 1 && ctx->policy_mode && ((uint32_t)ctx->pc & SPU_LS_MASK) < 0x4000) g_spu_wslow.pct = g_spu_pmslow_pct;
          extern unsigned long long ps3_ms_now(void); extern volatile long long g_spu_wslow_spun;
          static volatile long long s_rep, s_rep_spun; const long long now = (long long)ps3_ms_now();
          if (now - s_rep > 5000) { const long long sp = g_spu_wslow_spun;
              if (s_rep) fprintf(stderr, "[PM-SLOW] spin %.2f Mticks per ms of wall time (all lanes)\n", (double)(sp - s_rep_spun) / 1e6 / (double)(now - s_rep));
              s_rep = now; s_rep_spun = sp; } } }
    pmp_run_t pmp_r; int pmp_on = 0, pms_slot = -1;   /* local PMPROF=1 (spu_laneprof.h); PMPROF=2 pc sampler */
    { static int s_pmp = -1;
      if (__builtin_expect(s_pmp < 0, 0)) { const char* e = getenv("PMPROF"); s_pmp = (e && *e && *e != '0') ? (atoi(e) == 2 ? 2 : 1) : 0; g_spu_pmprof = s_pmp == 1;
          if (s_pmp == 1) fprintf(stderr, "[PMPROF] WWS job dispatcher profile on (image-1 policy runs: dispatcher vs job code)\n");
          if (s_pmp == 2) pms_start();
          pmslow_fn_init(); }
      if (s_pmp == 1 && ctx->image_id == 1 && ctx->policy_mode && !g_spu_pmp.on) { pmp_run_begin(&pmp_r, (uint32_t)ctx->pc); pmp_on = 1; }
      if (s_pmp == 2 && ctx->image_id == 1 && ctx->policy_mode) pms_slot = pms_enter(ctx); }
    const uint64_t ft_t0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    if (ft_t0) { t_ftj_t0 = ft_t0; t_ftj_img = ctx->resident_ovl; t_ftj_wid = (int)wid; t_ftj_slot = (int)spu_num; }
    s_pm_busy[wid][spu_num] = 1;
    const lab_job lab_saved = t_lab; const uint64_t lab_t0 = g_lab_on ? __rdtsc() : 0; t_lab.t0 = 0;   /* LIVE_AB */
    const uint64_t lab_pm_saved = t_lab_pm; const int lab_pm_wid = t_lab_pm_wid;
    t_lab_pm = lab_t0 && ctx->image_id == 1 && ctx->policy_mode ? lab_t0 : 0; t_lab_pm_wid = (int)(wid & 15);
    const int pm_halted = spu_run_with_halt(entry, ctx);
    if (t_lab.t0) lab_job_close(2);
    if (__builtin_expect(t_stl != 0, 0)) t_stl->t0 = 0;   /* a job that ended the run without returning */
    if (t_lab_pm) lab_pm_charge();
    t_lab_pm = lab_pm_saved; t_lab_pm_wid = lab_pm_wid;
    if (lab_t0 && g_spurs_pm_polls) __atomic_fetch_add(&g_lab_run[wid & 15], (long long)(__rdtsc() - lab_t0), __ATOMIC_RELAXED);
    t_lab = lab_saved;
    s_pm_busy[wid][spu_num] = 0; s_pm_gen[wid][spu_num]++;
    if (wid == 0) w0wp_module_exit();   /* local W0WP: unlock the pages this lane locked */
    if (pmp_on) pmp_run_done(wid, &pmp_r);
    if (pms_slot >= 0) pms_leave(pms_slot);
    if (__builtin_expect(g_pmslow_fn_ticks != 0, 0)) pmslow_fn_fold();
    if (ft_t0) { ftj_close(ps3_ft_now()); t_ftj_t0 = 0; }
    if (ft_t0) { const uint64_t ft_t1 = ps3_ft_now();
        ftj_busy((uint32_t)spu_num, (uint32_t)wid, g_spurs_pm_polls != 0, ft_t0, ft_t1);
        ps3_ft_lane_add((uint32_t)wid, g_spurs_pm_polls != 0, ft_t1 - ft_t0); }
    spu_wslow_point();
    g_spu_wslow = ws_saved; g_spu_wslow.t = __rdtsc();
    { extern SPU_THREAD_LOCAL int t_jobov_wid; t_jobov_wid = -1; }   /* local JOBOV */
    if (w6tl_t0) { if (ctx->resident_ovl >= 200 && ctx->resident_ovl < 264) g_w6tl_ovl |= 1ull << (ctx->resident_ovl - 200);
                   w6tl_run((int)spu_num, w6tl_t0, g_spurs_pm_polls != 0); }
    if (lcpu_t0) lcpu_end(wid, g_spurs_pm_polls != 0, lcpu_c0, lcpu_t0, lcpu_cpu0);
    { void (*ph)(int) = g_prof_spu_wid_hook; if (ph) ph(-1); }
    t_spurs_cur_wid = put_tag_wid0; t_spurs_cur_ovl = put_tag_ovl0;
    if (lp_on) __atomic_sub_fetch(&s_lc_active[wid & 15], 1, __ATOMIC_RELAXED);
    if (lp_on) { g_spu_lp.on = 0; t_lp_w = lp_w; lp_run_done(wid, lp_t0, g_spurs_pm_polls != 0, lp_tw); g_spu_lp = lp_saved; }
    if (runwatched) spurs_runwatch_end(ctx);
    if (late_this) {
        extern uint8_t* vm_base;
        const uint8_t* a = vm_base + (uint32_t)wkl_data + 0x40; const uint8_t* b = late_row_before;
        const uint8_t* L = ctx->ls;
        /* Only log INTERESTING runs (row changed, row non-idle, pipeline busy,
         * claimed/staged something, or didn't exit to kernel) + a heartbeat
         * every 4096 idle runs; cap 300 lines. */
        static const uint8_t idle_row[16] = {0,0,0,0,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
        static volatile long s_late_idle, s_late_log;
        int interesting = memcmp(a, b, 32) != 0 || (first && memcmp(a, idle_row, 16) != 0) ||
            L[0x12E0] != 0xFF || L[0x12D0] != 0xFF || L[0x12F0] != 0xFF ||
            g_spu_putllc_sync_hit != claim_before || g_wws_batch_gets != batch_before ||
            ((uint32_t)ctx->pc & SPU_LS_MASK) != SPURS_PM_EXIT_TO_KERNEL_LS || ctx->list_stall_stat;
        if (!interesting && (__atomic_add_fetch(&s_late_idle, 1, __ATOMIC_RELAXED) & 4095) != 1) late_this = 0;
        if (late_this && __atomic_add_fetch(&s_late_log, 1, __ATOMIC_RELAXED) > 300) late_this = 0;
    }
    if (late_this) {
        extern uint8_t* vm_base;
        const uint8_t* a = vm_base + (uint32_t)wkl_data + 0x40; const uint8_t* b = late_row_before;
        const uint8_t* L = ctx->ls;
        #define W(p,o) (((uint32_t)(p)[(o)]<<24)|((uint32_t)(p)[(o)+1]<<16)|((uint32_t)(p)[(o)+2]<<8)|(p)[(o)+3])
        fprintf(stderr, "[wws-late] t=%llu wid=%u spu=%u first=%d halted=%d pc=0x%05X status=0x%X ev=0x%X/0x%X ie=%d "
                "stallmask=0x%X stallstat=0x%X | row0 %08X %08X %08X %08X -> %08X %08X %08X %08X"
                " | row1 %08X %08X -> %08X %08X | loadState=%08X nextLoad=%08X loadJob=%08X runJob=%08X storeJob=%08X\n",
                (unsigned long long)(ps3_ms_now() - s_late_t0), wid, spu_num, first, pm_halted, (uint32_t)ctx->pc & SPU_LS_MASK, ctx->status,
                ctx->event_status, ctx->event_mask, ctx->int_enable,
                ctx->list_stall_mask, ctx->list_stall_stat,
                W(b,0), W(b,4), W(b,8), W(b,12), W(a,0), W(a,4), W(a,8), W(a,12),
                W(b,16), W(b,20), W(a,16), W(a,20),
                W(L,0x12A0), W(L,0x12C0), W(L,0x12D0), W(L,0x12E0), W(L,0x12F0));
        #undef W
        fflush(stderr);
    }
    /* A lane's run should only end through exitToKernel. Anything else strands
     * the jobs it had claimed (GH3's once-per-~10-songs freeze): say how. */
    if (((uint32_t)ctx->pc & SPU_LS_MASK) != SPURS_PM_EXIT_TO_KERNEL_LS) {
        extern unsigned spu_recent_pcs(uint32_t*, unsigned);
        uint32_t r[32]; unsigned n = spu_recent_pcs(r, 32);
        static volatile long s_pe; if (__atomic_add_fetch(&s_pe, 1, __ATOMIC_RELAXED) <= 64) {
            fprintf(stderr, "[pm-end] lane %u ctx=%p halted=%d status=0x%X pc=0x%05X lr=0x%05X r3=0x%08X depth=%u recent:",
                    spu_num, (void*)ctx, pm_halted, ctx->status, (uint32_t)ctx->pc & SPU_LS_MASK,
                    ctx->gpr[0]._u32[0] & SPU_LS_MASK, ctx->gpr[3]._u32[0], ctx->host_depth);
            for (unsigned k = 0; k < n; k++) fprintf(stderr, " %05X", r[k]);
            fprintf(stderr, "\n"); fflush(stderr); } }

    if (s_claimlog) {
        unsigned claims = g_spu_putllc_sync_hit - claim_before;
        unsigned stages = g_wws_batch_gets - batch_before;
        if (claims || stages) {
            static unsigned s_cl = 0;
            if ((s_cl < 64 && s_cl++ < 64)) {
                const uint8_t* L = ctx->ls;
                #define W(o)  ((L[(o)]<<24)|(L[(o)+1]<<16)|(L[(o)+2]<<8)|L[(o)+3])
                fprintf(stderr, "[pm-claim] wid=%u spu=%u first=%d claims=%u stages=%u%s halt_pc=0x%05X "
                        "nextLoad=0x%X loadJob=0x%X runJob=0x%X storeJob=0x%X q13F0=%08X q14E0=%08X\n",
                        wid, spu_num, first, claims, stages,
                        (claims && !stages) ? " <-- CLAIM EATEN" : "",
                        ctx->pc & SPU_LS_MASK,
                        W(0x12C0), W(0x12D0), W(0x12E0), W(0x12F0),
                        W(0x13F0), W(0x14E0));
                fflush(stderr);
                #undef W
            }
        }
    }

    if (pipe_this) {
        /* PER-WID cap: a shared cap gets exhausted by idle wid=0/1 before the
         * jobmanager (wid=12) ever runs in a long/good run. Give each wid its
         * own budget so wid=12's pipeline is always captured. */
        static unsigned long s_pn_wid[16] = {0};
        unsigned long s_pn = ++s_pn_wid[wid & 15];
        if (s_pn < 300) {
            const uint8_t* L = ctx->ls;
            #define HW(o) ((L[(o)+2]<<8)|L[(o)+3])
            #define W(o)  ((L[(o)]<<24)|(L[(o)+1]<<16)|(L[(o)+2]<<8)|L[(o)+3])
            fprintf(stderr, "[pm-pipe] wid=%u run#%lu first=%d halt_pc=0x%05X "
                    "loadState=%u->%u nextLoad=0x%X loadJob=0x%X runJob=0x%X storeJob=0x%X "
                    "lastStore=0x%X\n",
                    wid, s_pn, first, ctx->pc & SPU_LS_MASK,
                    st_before, HW(0x12A0), W(0x12C0), W(0x12D0), W(0x12E0),
                    W(0x12F0), W(0x1300));
            /* WHY-NO-JOB1 probe: AllocateJob (via TryChangeFreeToLoadJob) stores
             * its result at g_WwsJob_jobHeader(0x1420) + g_WwsJob_jobIndex(0x1410).
             * jobHeader low-hword: 0=none(PPU hasn't published)/1=exists/3=nop.
             * Also dump the joblist header in RAM (eaWorkLoad@0x13F0) to see the
             * PPU-published numJobs + claimed jobIndex -- decides whether the PM
             * stops because the header is unpublished (PPU-side) or because our
             * load path bails after claiming. */
            {
                extern uint8_t* vm_base;
                uint32_t eaWL = W(0x13F0);
                fprintf(stderr, "         jobIndex=0x%X jobHeader=0x%08X(cmd=%u) eaWL=0x%08X\n",
                        W(0x1410), W(0x1420), HW(0x1420), eaWL);
                /* Dump the joblist header region eaWL+0x00..0x9F so we can see the
                 * ticket/counter rows AND where the PPU actually wrote the job
                 * headers (ref AllocateJob reads eaWL+0x20; oracle layout puts
                 * jobHeaders at +0x80). If +0x20 is 0 but +0x80 has 0x00xx0001
                 * entries, our AllocateJob reads the WRONG offset. */
                if (vm_base && eaWL) {
                    for (uint32_t o = 0; o < 0xA0; o += 0x10) {
                        const uint8_t* r = vm_base + eaWL + o;
                        #define RW(i) ((r[i]<<24)|(r[i+1]<<16)|(r[i+2]<<8)|r[i+3])
                        fprintf(stderr, "         jl+%02X: %08X %08X %08X %08X\n",
                                o, RW(0), RW(4), RW(8), RW(12));
                        #undef RW
                    }
                }
            }
            fflush(stderr);
            #undef HW
            #undef W
        }
    }

    if (tracing) {
        g_pm_flow_ctx = 0;
        static int s_dumps = 0;
        /* Only dump once the PPU is actually spinning on a job barrier
         * (g_barrier_sync_watch armed by the barrier probe): boot-time idle
         * runs also PUTLLC (queue-check protocol) and would burn the cap. */
        /* Only dump runs that actually had a JOB STAGED. A boot-time idle run
         * has empty loadCommands(0xC00)/bufferSetArray(0xDF0) and its trail says
         * nothing about the Load->Run gate -- with SPURS_PM_FLOW_ALL tracing
         * every run, the dump budget was being spent entirely on idle runs. */
        int has_job = 0;
        for (uint32_t _i = 0xDF0; _i < 0xE10 && !has_job; _i++)
            if (ctx->ls[_i]) has_job = 1;
        for (uint32_t _i = 0xC00; _i < 0xC60 && !has_job; _i++)
            if (ctx->ls[_i]) has_job = 1;
        if (has_job && s_dumps < 6) {
            s_dumps++;
            unsigned n = g_pm_flow_n; if (n > 8192) n = 8192;
            fprintf(stderr, "[pm-flow] dump#%d wid=%u %u transfers (sync-PUTLLC delta %u):",
                    s_dumps, wid, n, g_spu_putllc_sync_hit - putllc_before);
            uint32_t last = 0xFFFFFFFFu; unsigned rep = 0;
            for (unsigned i = 0; i < n; i++) {
                uint32_t pc = g_pm_flow_buf[i] & SPU_LS_MASK;
                if (pc == last) { rep++; continue; }
                if (rep) { fprintf(stderr, "*%u", rep + 1); rep = 0; }
                fprintf(stderr, "%s%05X", (i % 16) ? " " : "\n  ", pc);
                last = pc;
            }
            if (rep) fprintf(stderr, "*%u", rep + 1);
            fprintf(stderr, "\n");
            /* Pipeline LS state right after this traced run: same regions the
             * hung-run watchdog dumps -- shows what the 5 type-1 passes built
             * (records/ring) and why the type-2 loads never dispatch. */
            { static const struct { uint32_t a, len; const char* tag; } R[] = {
                  { 0xC00, 0x60, "cmds" }, { 0xDF0, 0x40, "rec" },
                  { 0xEB0, 0x60, "ring" }, { 0x11B0, 0x20, "mark" },
                  { 0x1270, 0x20, "busy" }, { 0x12A0, 0x10, "st12A0" },
                  { 0x12C0, 0x40, "state" } };
              for (unsigned r = 0; r < sizeof R / sizeof R[0]; r++) {
                  fprintf(stderr, "[pm-ls] %-6s 0x%04X:", R[r].tag, R[r].a);
                  for (uint32_t o = 0; o < R[r].len; o += 4) {
                      if (o && (o & 15) == 0) fprintf(stderr, " |");
                      fprintf(stderr, " %02X%02X%02X%02X",
                              ctx->ls[R[r].a+o], ctx->ls[R[r].a+o+1],
                              ctx->ls[R[r].a+o+2], ctx->ls[R[r].a+o+3]);
                  }
                  fprintf(stderr, "\n");
              } }
            fflush(stderr);
        }
    }

    if (log_this) {
        fprintf(stderr, "[spurs-pm] END wid=%u status=0x%X pc=0x%05X polls=%u exited=%u\n",
                wid, ctx->status, ctx->pc, g_spurs_pm_polls, g_spurs_pm_exited);
        fflush(stderr);
    }

    return g_spurs_pm_exited ? 0 : -2;
}

/* ---------------------------------------------------------------------------
 * Real taskset-policy probe (Option 2, A/B vs spurs_pm_build_context).
 *
 * Runs the REAL lifted SPURS taskset policy (tsp_spu_func_00000A00, extracted
 * from libsre vaddr 0x23680) far enough to build the SpursTasksetContext at LS
 * 0x2700, then copies that region out for comparison against the C reimpl. The
 * policy's raw bytes (its data tables at LS 0x27B0-0x2840, read via lqr) come
 * from the embedded array so there is no dependency on libsre's guest load
 * address. The policy will eventually `bi` to the selected task's entry (an
 * address in the task image's LS range, unregistered under image id 100) and
 * halt as branch-to-0 -- by then LS 0x2700 holds the authentic context.
 *
 * image_id 100 is reserved for the policy's own indirect-branch table (the
 * lifted policy registers its 130 funcs there via tsp_spu_recomp_register()
 * under spu_begin_image(100)).  Returns the SPU status at halt.
 * ------------------------------------------------------------------------- */
extern const unsigned char g_taskset_policy_bytes[];
extern const unsigned g_taskset_policy_size;
extern void tsp_spu_func_00000A00(spu_context*);

/* pm-flow hang watchdog: dump the traced run's partial transfer trail + live
 * ctx state 5s after arm if the run hasn't returned (g_pm_flow_ctx still set).
 * Reads of the running ctx are racy by design -- diagnostic only. */
#ifdef _WIN32
#include <windows.h>
static DWORD WINAPI spurs_pm_flow_watchdog(LPVOID p)
{
    (void)p;
    extern uint32_t g_pm_flow_buf[]; extern volatile unsigned g_pm_flow_n;
    extern void* volatile g_pm_flow_ctx;
    Sleep(5000);
    spu_context* ctx = (spu_context*)g_pm_flow_ctx;
    if (!ctx) { fprintf(stderr, "[pm-flow] watchdog: run returned (no hang)\n"); return 0; }
    unsigned n = g_pm_flow_n; if (n > 8192) n = 8192;
    fprintf(stderr, "[pm-flow] HUNG-RUN PARTIAL: %u transfers, live pc=0x%05X "
            "LS12A0=%02X%02X LS12C0=%02X%02X LS12F0=%02X%02X%02X%02X LS1300=%02X%02X:",
            n, ctx->pc & SPU_LS_MASK,
            ctx->ls[0x12A0], ctx->ls[0x12A1],
            ctx->ls[0x12C0], ctx->ls[0x12C1],
            ctx->ls[0x12F0], ctx->ls[0x12F1], ctx->ls[0x12F2], ctx->ls[0x12F3],
            ctx->ls[0x1300], ctx->ls[0x1301]);
    /* Pipeline-state hex dump: batch commands (0xC00), per-slot records (0xDF0),
     * staging ring (0xEB0), FFFF markers (0x11B0), scheduler vars (0x1270-0x1340),
     * queue caches (0x13B0-0x1520). One shot -- everything the state-2 cycle's
     * stage decision reads, so the divergent condition can be hand-simulated. */
    { static const struct { uint32_t a, len; const char* tag; } R[] = {
          { 0xC00, 0x60, "cmds" }, { 0xDF0, 0x40, "rec" }, { 0xEB0, 0x40, "ring" },
          { 0x11B0, 0x20, "mark" }, { 0x1270, 0x40, "sched" }, { 0x12C0, 0x50, "state" },
          { 0x13B0, 0x30, "qvar" }, { 0x14A0, 0x30, "qcache" }, { 0x1440, 0x40, "batchrec" } };
      for (unsigned r = 0; r < sizeof R / sizeof R[0]; r++) {
          fprintf(stderr, "\n[pm-ls] %-8s 0x%04X:", R[r].tag, R[r].a);
          for (uint32_t o = 0; o < R[r].len; o += 4) {
              if (o && (o & 15) == 0) fprintf(stderr, " |");
              fprintf(stderr, " %02X%02X%02X%02X",
                      ctx->ls[R[r].a+o], ctx->ls[R[r].a+o+1],
                      ctx->ls[R[r].a+o+2], ctx->ls[R[r].a+o+3]);
          }
      }
      fprintf(stderr, "\n"); }
    uint32_t last = 0xFFFFFFFFu; unsigned rep = 0; unsigned col = 0;
    for (unsigned i = 0; i < n; i++) {
        uint32_t pc = g_pm_flow_buf[i] & SPU_LS_MASK;
        if (pc == last) { rep++; continue; }
        if (rep) { fprintf(stderr, "*%u", rep + 1); rep = 0; }
        fprintf(stderr, "%s%05X", (col++ % 16) ? " " : "\n  ", pc);
        last = pc;
    }
    if (rep) fprintf(stderr, "*%u", rep + 1);
    fprintf(stderr, "\n"); fflush(stderr);
    return 0;
}
void spurs_pm_flow_watchdog_start(void)
{
    HANDLE h = CreateThread(NULL, 0, spurs_pm_flow_watchdog, NULL, 0, NULL);
    if (h) CloseHandle(h);
}
#else
void spurs_pm_flow_watchdog_start(void) {}
#endif

int spurs_run_taskset_policy_probe(uint32_t taskset_ea, uint32_t taskid,
                                   uint32_t spurs_ea, uint64_t wkl_data,
                                   uint32_t wid, uint8_t* out_2700, uint32_t out_len)
{
    spu_context* ctx = (spu_context*)calloc(1, sizeof(spu_context));
    if (!ctx) return -1;
    spu_context_init(ctx, 0);
    ctx->image_id    = 100;      /* policy's own indirect-branch table */
    ctx->policy_mode = 1;

    /* Policy module image at its load base LS 0xA00 (code + data tables). */
    /* size 0 = this port linked the default stub blob (spurs_policy_blob_weak.c),
     * i.e. it has no lifted taskset policy image -- don't run an empty LS. */
    if (!g_taskset_policy_size ||
        g_taskset_policy_size > SPU_LS_SIZE - 0xA00) { free(ctx); return -1; }
    memcpy(ctx->ls + 0xA00, g_taskset_policy_bytes, g_taskset_policy_size);

    /* SpursKernelContext at LS 0x100 (same layout as spu_run_policy_module). */
    uint8_t* ls = ctx->ls;
#define KBE32(off, v) do { uint32_t _v = (v); ls[(off)] = (uint8_t)(_v >> 24); \
        ls[(off)+1] = (uint8_t)(_v >> 16); ls[(off)+2] = (uint8_t)(_v >> 8);   \
        ls[(off)+3] = (uint8_t)_v; } while (0)
    KBE32(0x1C0, 0);                    KBE32(0x1C4, spurs_ea);
    KBE32(0x1C8, 0);                    KBE32(0x1CC, 8);
    KBE32(0x1D0, 0);                    KBE32(0x1D4, 0xA00);
    KBE32(0x1D8, wid);                  KBE32(0x1DC, wid);
    KBE32(0x1E0, SPURS_PM_EXIT_TO_KERNEL_LS);
    KBE32(0x1E4, SPURS_PM_SELECT_WORKLOAD_LS);
    /* taskset EA also planted at the SpursKernelContext taskset slot the policy
     * reads for its taskset DMA (mirrors the cri-r4 injection at LS 0x27B8). */
#undef KBE32

    ctx->gpr[0]._u32[0] = SPURS_PM_EXIT_TO_KERNEL_LS;
    ctx->gpr[1]._u32[0] = 0x3FFB0;
    ctx->gpr[3]._u32[0] = 0x100;
    ctx->gpr[4]._u32[0] = (uint32_t)(wkl_data >> 32);
    ctx->gpr[4]._u32[1] = (uint32_t)wkl_data;
    ctx->gpr[5]._u32[0] = 0;

    g_spurs_pm_polls = 0; g_spurs_pm_exited = 0;
    { extern volatile int g_abx; extern SPU_THREAD_LOCAL int g_spu_bo_reset; if (g_abx & 0x80) g_spu_bo_reset = 1; }   /* v132 */

    fprintf(stderr, "[real-pm] RUN taskset=0x%08X task=%u spurs=0x%08X wkl=0x%llX wid=%u\n",
            taskset_ea, taskid, spurs_ea, (unsigned long long)wkl_data, wid);
    fflush(stderr);

    spu_run_with_halt(tsp_spu_func_00000A00, ctx);

    fprintf(stderr, "[real-pm] END status=0x%X pc=0x%05X polls=%u exited=%u\n",
            ctx->status, ctx->pc, g_spurs_pm_polls, g_spurs_pm_exited);
    fflush(stderr);

    if (out_2700 && out_len) {
        uint32_t n = out_len;
        if ((uint32_t)0x2700 + n > SPU_LS_SIZE) n = SPU_LS_SIZE - 0x2700;
        memcpy(out_2700, ctx->ls + 0x2700, n);
    }
    int st = (int)ctx->status;
    { extern void spu_coh_unregister(spu_context*); spu_coh_unregister(ctx); }
    free(ctx);
    return st;
}


/* ---- WWS_RUNWATCH: stuck policy-module run sampler ---- */
#ifdef _WIN32
#include <windows.h>
#else
#include "../platform/win32_compat.h"
#endif
#define RUNWATCH_N 16
static struct { void* volatile ctx; unsigned wid, sn; unsigned long long t0; int samples; } s_rw[RUNWATCH_N];
static unsigned long long s_rw_ms = 0;
static DWORD WINAPI spurs_runwatch_thread(LPVOID p)
{
    (void)p;
    extern unsigned long long ps3_ms_now(void);
    for (;;) {
        Sleep(1000);
        unsigned long long now = ps3_ms_now();
        for (int i = 0; i < RUNWATCH_N; i++) {
            spu_context* c = (spu_context*)s_rw[i].ctx;
            if (!c || now - s_rw[i].t0 < s_rw_ms || s_rw[i].samples >= 30) continue;
            s_rw[i].samples++;
            const uint8_t* L = c->ls;
            #define W(o) (((uint32_t)L[(o)]<<24)|((uint32_t)L[(o)+1]<<16)|((uint32_t)L[(o)+2]<<8)|L[(o)+3])
            fprintf(stderr, "[runwatch] wid=%u spu=%u stuck %llums: pc=0x%05X r0=0x%05X r3=%08X depth=%u status=0x%X "
                    "ev=0x%X/0x%X ie=%d srr0=0x%05X stallmask=0x%X stallstat=0x%X | loadState=%08X nextLoad=%08X "
                    "load=%08X run=%08X store=%08X LS0=%08X\n",
                    s_rw[i].wid, s_rw[i].sn, now - s_rw[i].t0, (uint32_t)c->pc & SPU_LS_MASK,
                    c->gpr[0]._u32[0] & SPU_LS_MASK, c->gpr[3]._u32[0], c->host_depth, c->status,
                    c->event_status, c->event_mask, c->int_enable, c->srr0 & SPU_LS_MASK,
                    c->list_stall_mask, c->list_stall_stat,
                    W(0x12A0), W(0x12C0), W(0x12D0), W(0x12E0), W(0x12F0), W(0));
            #undef W
            fflush(stderr);
        }
    }
    return 0;
}
int spurs_runwatch_begin(void* ctx, unsigned wid, unsigned sn)
{
    static int s_on = -1;
    if (s_on < 0) {
        const char* e = getenv("WWS_RUNWATCH");
        s_rw_ms = e ? strtoull(e, 0, 0) : 0;
        s_on = s_rw_ms ? 1 : 0;
        if (s_on) { HANDLE h = CreateThread(NULL, 0, spurs_runwatch_thread, NULL, 0, NULL); if (h) CloseHandle(h); }
    }
    if (!s_on) return 0;
    extern unsigned long long ps3_ms_now(void);
    for (int i = 0; i < RUNWATCH_N; i++)
        if (!s_rw[i].ctx) { s_rw[i].wid = wid; s_rw[i].sn = sn; s_rw[i].t0 = ps3_ms_now(); s_rw[i].samples = 0;
                            s_rw[i].ctx = ctx; return 1; }
    return 0;
}
void spurs_runwatch_end(void* ctx)
{
    for (int i = 0; i < RUNWATCH_N; i++) if (s_rw[i].ctx == ctx) { s_rw[i].ctx = 0; return; }
}

/* ---- v147 [LANECONC] sampler (see the declarations above lp_report) ---- */
extern volatile long g_tw_wid_n[17];   /* cellSpurs.c: open PPU task waits per waited wid ([16] = not attributed) */
static DWORD WINAPI lc_thread(LPVOID p)
{
    (void)p;
    int w16 = -1; { const char* e = getenv("TASKWAIT_W16_WID"); if (e && *e) w16 = atoi(e); }
    for (;;) {
        Sleep(1);
        const long seen = s_lc_seen;
        for (int w = 0; w < 16; w++) {
            if (!((seen >> w) & 1)) continue;
            long a = s_lc_active[w]; if (a < 0) a = 0; if (a > 7) a = 7;
            const int waited = g_tw_wid_n[w] > 0 || (w == w16 && g_tw_wid_n[16] > 0);
            __atomic_add_fetch(&s_lc_hist[w][waited][a], 1, __ATOMIC_RELAXED);
        }
    }
    return 0;
}
static void lc_start(void)
{
    static volatile long s_once = 0;
    if (s_once) return;
    if (__atomic_exchange_n(&s_once, 1, __ATOMIC_ACQ_REL)) return;
    const char* e = getenv("LANECONC");
    if (e && *e == '0') return;
    HANDLE h = CreateThread(NULL, 0, lc_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    fprintf(stderr, "[LANECONC] v147 lane concurrency sampler on (1 ms; LANECONC=0 off)\n");
}
static void lc_report(void)
{
    extern volatile int g_ab_mask; extern volatile int g_abx;
    for (int w = 0; w < 16; w++) {
        long long h[2][8], t[2] = { 0, 0 };
        for (int k = 0; k < 2; k++) for (int a = 0; a < 8; a++) { h[k][a] = __atomic_exchange_n(&s_lc_hist[w][k][a], 0, __ATOMIC_RELAXED); t[k] += h[k][a]; }
        if (t[0] + t[1] == 0) continue;
        char buf[512]; int p = 0;
        p += snprintf(buf + p, sizeof buf - p, "[LANECONC] w%d: PPU waits on it in %.1f%% of %lld samples -> lanes in a run", w,
                      100.0 * t[1] / (double)(t[0] + t[1]), t[0] + t[1]);
        for (int k = 1; k >= 0; k--) {
            if (k == 0) p += snprintf(buf + p, sizeof buf - p, " | not waited ->");
            if (!t[k]) { p += snprintf(buf + p, sizeof buf - p, " -"); continue; }
            double avg = 0; for (int a = 0; a < 8; a++) avg += (double)a * h[k][a];
            for (int a = 0; a < 6; a++) {
                long long v = h[k][a]; if (a == 5) for (int b = 6; b < 8; b++) v += h[k][b];
                p += snprintf(buf + p, sizeof buf - p, " %d%s:%.0f%%", a, a == 5 ? "+" : "", 100.0 * v / (double)t[k]);
            }
            p += snprintf(buf + p, sizeof buf - p, " (avg %.2f)", avg / (double)t[k]);
        }
        fprintf(stderr, "%s (ab %d abx 0x%02X)\n", buf, g_ab_mask, g_abx);
    }
}

/* ---- v221A [LANECPU] (see the declarations above lp_report) ---- */
static volatile long long s_lcpu[16][6];   /* sampled busy runs, wall ticks, own cycles, runs started on an E-core, their wall, migrated */
static unsigned char s_lcpu_cls[1024];     /* EfficiencyClass per (group * 64 + logical index) */
static unsigned char s_lcpu_pcls;          /* the P-core class (max); 0 everywhere on a non-hybrid CPU */
static SPU_THREAD_LOCAL unsigned t_lcpu_ctr;
static int lcpu_on(void)
{
    static volatile long s_on = -1;
    if (__builtin_expect(s_on >= 0, 1)) return (int)s_on;
    const char* e = getenv("LANECPU");
    int on = (e && *e == '1') ? 1 : 0;
#ifdef _WIN32
    if (on) {
        typedef BOOL (WINAPI *GSCSI)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
        HMODULE k = GetModuleHandleA("kernel32.dll");
        GSCSI gs = k ? (GSCSI)GetProcAddress(k, "GetSystemCpuSetInformation") : NULL;
        ULONG len = 0;
        if (gs) gs(NULL, 0, &len, GetCurrentProcess(), 0);
        unsigned char* buf = (unsigned char*)malloc(len ? len : 1);
        if (gs && buf && gs((PSYSTEM_CPU_SET_INFORMATION)buf, len, &len, GetCurrentProcess(), 0)) {
            for (ULONG o = 0; o < len; ) {
                PSYSTEM_CPU_SET_INFORMATION c = (PSYSTEM_CPU_SET_INFORMATION)(buf + o);
                if (c->Type == CpuSetInformation) {
                    const unsigned idx = (unsigned)c->CpuSet.Group * 64u + c->CpuSet.LogicalProcessorIndex;
                    if (idx < 1024) s_lcpu_cls[idx] = c->CpuSet.EfficiencyClass;
                    if (c->CpuSet.EfficiencyClass > s_lcpu_pcls) s_lcpu_pcls = c->CpuSet.EfficiencyClass;
                }
                o += c->Size;
            }
        }
        free(buf);
    }
#else
    on = 0;
#endif
    if (__atomic_exchange_n(&s_on, on, __ATOMIC_ACQ_REL) < 0 && on)
        fprintf(stderr, "[LANECPU] v221A lane CPU placement sampler ON (1 of 16 runs; P-core efficiency class %u)\n", s_lcpu_pcls);
    return on;
}
static void lcpu_begin(unsigned long long* c0, unsigned long long* t0, int* cpu0)
{
#ifdef _WIN32
    if ((++t_lcpu_ctr & 15u) != 0) return;
    ULONG64 c = 0; QueryThreadCycleTime(GetCurrentThread(), &c);
    PROCESSOR_NUMBER pn; GetCurrentProcessorNumberEx(&pn);
    *cpu0 = (int)((unsigned)pn.Group * 64u + pn.Number);
    *c0 = c; *t0 = __rdtsc();
#else
    (void)c0; (void)t0; (void)cpu0;
#endif
}
static void lcpu_end(uint32_t wid, int busy, unsigned long long c0, unsigned long long t0, int cpu0)
{
#ifdef _WIN32
    if (!busy) return;
    const unsigned long long t1 = __rdtsc();
    ULONG64 c1 = 0; QueryThreadCycleTime(GetCurrentThread(), &c1);
    PROCESSOR_NUMBER pn; GetCurrentProcessorNumberEx(&pn);
    const int cpu1 = (int)((unsigned)pn.Group * 64u + pn.Number);
    const long long wall = (long long)(t1 - t0), own = (long long)(c1 - c0);
    const int ecore = s_lcpu_pcls && cpu0 >= 0 && cpu0 < 1024 && s_lcpu_cls[cpu0] != s_lcpu_pcls;
    volatile long long* a = s_lcpu[wid & 15];
    __atomic_add_fetch(&a[0], 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&a[1], wall, __ATOMIC_RELAXED);
    __atomic_add_fetch(&a[2], own, __ATOMIC_RELAXED);
    if (ecore) { __atomic_add_fetch(&a[3], 1, __ATOMIC_RELAXED); __atomic_add_fetch(&a[4], wall, __ATOMIC_RELAXED); }
    if (cpu1 != cpu0) __atomic_add_fetch(&a[5], 1, __ATOMIC_RELAXED);
#else
    (void)wid; (void)busy; (void)c0; (void)t0; (void)cpu0;
#endif
}
static void lcpu_report(void)
{
    if (!lcpu_on()) return;
    extern volatile int g_abx;
    for (int w = 0; w < 16; w++) {
        long long v[6];
        for (int k = 0; k < 6; k++) v[k] = __atomic_exchange_n(&s_lcpu[w][k], 0, __ATOMIC_RELAXED);
        if (!v[0] || v[1] <= 0) continue;
        fprintf(stderr, "[LANECPU] w%d: %lld sampled busy runs, on-CPU %.1f%% of their wall time, started on an E-core %.1f%% (%.1f%% of the wall), moved CPU %.1f%% (abx 0x%X)\n",
                w, v[0], 100.0 * (double)v[2] / (double)v[1], 100.0 * (double)v[3] / (double)v[0],
                100.0 * (double)v[4] / (double)v[1], 100.0 * (double)v[5] / (double)v[0], (unsigned)g_abx);
    }
}

/* ---- v246 W6TL=<wid> (diagnostic, default off): timeline of the PPU's waits on ONE workload (meant for w6 = world
 * cull, ~15 % of the main thread idle in b1014). Records every policy-module run of that wid (lane, QPC start/end,
 * busy = it polled work) and every PPU task wait attributed to it (cellSpurs.c ps3_taskwait_end -> w6tl_wait). Every
 * 10 s prints [W6TL]: per wait third (early / middle / late) the share of wait time with 0..6 busy lanes, the delay from
 * wait start to the first busy run, the gap from the last busy run's end to the wait end, run lengths, plus a few
 * example timelines. Observation only: nothing about scheduling changes. */
#ifdef _WIN32
#include <windows.h>
#endif
int w6tl_wid = -2;   /* -2 = not initialised (first wait reads W6TL), -1 = off */
static double s_w6tl_us_per_tick = 0;
unsigned long long w6tl_qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (unsigned long long)t.QuadPart; }
#define W6TL_RN 262144
#define W6TL_WN 8192
struct w6tl_run_ev { unsigned long long t0, t1; int lane, busy; unsigned long long ovl; };
SPU_THREAD_LOCAL unsigned long long g_w6tl_ovl;   /* local: overlays (bit = id - 200) entered in this run (spu_channels.c) */
static struct w6tl_run_ev s_w6tl_r[W6TL_RN];
static unsigned long long s_w6tl_w[W6TL_WN][2];
static volatile long s_w6tl_ri = 0, s_w6tl_wi = 0;
void w6tl_run(int lane, unsigned long long t0, int busy)
{
    const long i = __atomic_fetch_add(&s_w6tl_ri, 1, __ATOMIC_RELAXED) & (W6TL_RN - 1);
    s_w6tl_r[i].t1 = w6tl_qpc(); s_w6tl_r[i].lane = lane; s_w6tl_r[i].busy = busy; s_w6tl_r[i].t0 = t0; s_w6tl_r[i].ovl = g_w6tl_ovl;
}
static void w6tl_report(void)
{
    static long r_done = 0, w_done = 0;
    long r1 = s_w6tl_ri, w1 = s_w6tl_wi, r0 = r_done, w0 = w_done;
    if (r1 - r0 > W6TL_RN - 1024) r0 = r1 - (W6TL_RN - 1024);
    if (w1 - w0 > W6TL_WN - 16) w0 = w1 - (W6TL_WN - 16);
    r_done = r1; w_done = w1;
    if (r1 <= r0 || w1 <= w0) return;
    const double k = s_w6tl_us_per_tick; const unsigned long long m = (unsigned long long)(20000.0 / k);   /* runs are logged at their END: scan 20 ms past the wait */
    double third[3][8] = {{0}}, tot_us = 0, first_sum = 0, tail_sum = 0, busy_us = 0; long nw = 0, nfirst = 0, nbusy = 0, nlong = 0;
    unsigned long long s1m[16] = {0}; double s1u[16] = {0}, s1t[16][3] = {{0}};
    long hist[6] = {0}; static const double lim[5] = {300, 1000, 2000, 4000, 8000};
    int shown = 0;
    /* runs are roughly time-ordered in the ring; for each wait scan a window of runs around it */
    long rs = r0;
    for (long wi = w0; wi < w1; wi++) {
        const unsigned long long a = s_w6tl_w[wi & (W6TL_WN - 1)][0], b = s_w6tl_w[wi & (W6TL_WN - 1)][1];
        if (b <= a) continue;
        const double wus = (double)(b - a) * k;
        int hb = 0; while (hb < 5 && wus >= lim[hb]) hb++; hist[hb]++;
        if (wus < 100.0) continue;
        nw++; tot_us += wus; if (wus >= 1000.0) nlong++;
        /* advance rs to the first run that could overlap (runs end after a - 20 ms) */
        while (rs < r1 && s_w6tl_r[rs & (W6TL_RN - 1)].t1 + (unsigned long long)(20000.0 / k) < a) rs++;
        /* sweep: sample the wait at 64 points per third, count busy lanes at each point */
        unsigned long long fb = 0, lb = 0;
        for (int t = 0; t < 3; t++) for (int s = 0; s < 64; s++) {
            const unsigned long long x = a + (unsigned long long)(((double)(b - a)) * ((t * 64 + s) + 0.5) / 192.0);
            int busy = 0; unsigned lanes = 0; unsigned long long one = 0;
            for (long i = rs; i < r1; i++) { const struct w6tl_run_ev* e = &s_w6tl_r[i & (W6TL_RN - 1)];
                if (e->t0 > b + m) break; if (e->t0 > b) continue;
                if (e->busy && e->t0 <= x && e->t1 >= x && !((lanes >> (e->lane & 31)) & 1)) { lanes |= 1u << (e->lane & 31); busy++; one = e->ovl; } }
            if (busy == 1) { int j = 0; while (j < 16 && s1m[j] != one && s1m[j]) j++; if (j < 16) { s1m[j] = one; s1u[j] += wus / 192.0; s1t[j][t] += wus / 192.0; } }
            if (busy > 7) busy = 7;
            third[t][busy] += wus / 192.0;
        }
        for (long i = rs; i < r1; i++) { const struct w6tl_run_ev* e = &s_w6tl_r[i & (W6TL_RN - 1)];
            if (e->t0 > b + m) break; if (e->t0 > b) continue;
            if (!e->busy || e->t1 < a) continue;
            if (!fb || e->t0 < fb) fb = e->t0; if (e->t1 > lb) lb = e->t1;
            busy_us += (double)(e->t1 - e->t0) * k; nbusy++; }
        if (fb) { first_sum += fb > a ? (double)(fb - a) * k : 0; tail_sum += b > lb ? (double)(b - lb) * k : 0; nfirst++; }
        if (shown < 3 && wus >= 1500.0) {
            char line[2048]; int lp = snprintf(line, sizeof line, "[W6TL] example wait %.0f us:", wus);
            for (long i = rs; i < r1 && lp < (int)sizeof line - 48; i++) { const struct w6tl_run_ev* e = &s_w6tl_r[i & (W6TL_RN - 1)];
                if (e->t0 > b + m) break; if (e->t0 > b) continue;
                if (!e->busy || e->t1 < a) continue;
                lp += snprintf(line + lp, sizeof line - lp, " L%d %.0f..%.0f[%llx]", e->lane, ((double)e->t0 - (double)a) * k, ((double)e->t1 - (double)a) * k, e->ovl); }
            fprintf(stderr, "%s\n", line); shown++;
            {   /* v248: idle (nothing found) runs per lane in each 250 us slice of the wait's first 2 ms */
                int ni[8][8] = {{0}};
                for (long i = rs; i < r1; i++) { const struct w6tl_run_ev* e = &s_w6tl_r[i & (W6TL_RN - 1)];
                    if (e->t0 > b + m) break;
                    if (e->busy || e->t0 < a || e->t0 > b) continue;
                    const int sl = (int)(((double)e->t0 - (double)a) * k / 250.0);
                    if (sl >= 0 && sl < 8 && e->lane >= 0 && e->lane < 8) ni[sl][e->lane]++; }
                char l2[512]; int q = snprintf(l2, sizeof l2, "[W6TL]   idle runs per 250 us slice (lanes 0..4):");
                for (int sl = 0; sl < 8; sl++) q += snprintf(l2 + q, sizeof l2 - q, " %d/%d/%d/%d/%d", ni[sl][0], ni[sl][1], ni[sl][2], ni[sl][3], ni[sl][4]);
                fprintf(stderr, "%s\n", l2); }
        }
    }
    if (!nw) return;
    fprintf(stderr, "[W6TL] w%d 10s: %ld waits >= 100 us = %.0f ms (%ld >= 1 ms; all waits <0.3/<1/<2/<4/<8/>=8 ms: %ld/%ld/%ld/%ld/%ld/%ld) | "
            "first busy run starts %.0f us after the wait starts, last busy run ends %.0f us before the wait ends (avg) | "
            "busy runs %ld, avg %.0f us\n", w6tl_wid, nw, tot_us / 1000.0, nlong, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5],
            nfirst ? first_sum / nfirst : 0.0, nfirst ? tail_sum / nfirst : 0.0, nbusy, nbusy ? busy_us / nbusy : 0.0);
    for (int j = 0; j < 16 && s1m[j]; j++) if (s1u[j] >= 20000.0)
        fprintf(stderr, "[W6TL]   only ONE lane busy, running overlays mask %llx (bit = id-200): %.0f ms (early %.0f / middle %.0f / late %.0f)\n",
                s1m[j], s1u[j] / 1000.0, s1t[j][0] / 1000.0, s1t[j][1] / 1000.0, s1t[j][2] / 1000.0);
    static const char* nm[3] = { "early", "middle", "late" };
    for (int t = 0; t < 3; t++) { double s3 = 0; for (int b2 = 0; b2 < 8; b2++) s3 += third[t][b2]; if (s3 <= 0) continue;
        fprintf(stderr, "[W6TL]   %-6s third of the waits (%.0f ms): busy lanes 0:%.0f%% 1:%.0f%% 2:%.0f%% 3:%.0f%% 4:%.0f%% 5:%.0f%% 6+:%.0f%%\n",
                nm[t], s3 / 1000.0, 100 * third[t][0] / s3, 100 * third[t][1] / s3, 100 * third[t][2] / s3, 100 * third[t][3] / s3,
                100 * third[t][4] / s3, 100 * third[t][5] / s3, 100 * (third[t][6] + third[t][7]) / s3); }
}
void w6tl_wait(int wid, long long dur_us)
{
    if (__builtin_expect(w6tl_wid == -2, 0)) {
        LARGE_INTEGER f; QueryPerformanceFrequency(&f); s_w6tl_us_per_tick = 1e6 / (double)f.QuadPart;
        const char* e = getenv("W6TL"); w6tl_wid = (e && *e) ? atoi(e) : -1;
        if (w6tl_wid >= 0) fprintf(stderr, "[W6TL] v246 wait timeline for wid %d on (diagnostic)\n", w6tl_wid);
    }
    if (w6tl_wid < 0) return;
    static unsigned long long s_last = 0;
    const unsigned long long now = w6tl_qpc();
    if (wid == w6tl_wid && dur_us > 0) {
        const long i = __atomic_fetch_add(&s_w6tl_wi, 1, __ATOMIC_RELAXED) & (W6TL_WN - 1);
        s_w6tl_w[i][0] = now - (unsigned long long)((double)dur_us / s_w6tl_us_per_tick); s_w6tl_w[i][1] = now;
    }
    if (!s_last) s_last = now;
    else if ((double)(now - s_last) * s_w6tl_us_per_tick >= 10e6) { s_last = now; w6tl_report(); }
}

/* local PMPROF=2 sampler thread (see pms_enter). One [PMSAMP] line per PMPROF_MS window: lane time per frame in
 * job code (pc >= 0x4000) and below 0x4000, then the hottest exact pcs below 0x4000. */
#ifdef _WIN32
#include <windows.h>
#include "spu_llrec.h"
/* LLSTAT=1: the lock-line natives' counters over the window, per frame (ms = cycles -> ms/frame) */
static void pms_llstat(double ms, unsigned fr)
{
    static unsigned long long prev[LLS_N];
    unsigned long long cur[LLS_N] = {0}, d[LLS_N];
    for (int i = 0; i < SPU_LLSTAT_SLOTS; i++) for (int k = 0; k < LLS_N; k++) cur[k] += g_spu_llstat[i].v[k];
    for (int k = 0; k < LLS_N; k++) { d[k] = cur[k] - prev[k]; prev[k] = cur[k]; }
    const double f = 1.0 / (double)fr;
    fprintf(stderr, "[LLSTAT] ms/frame: claim %.2f xchg8 %.2f cas8 %.2f | lock %.2f (waited %.2f) backoff %.2f |"
                    " per frame: claim %.0f (job %.0f none %.0f, GETs %.0f) xchg8 %.0f cas8 %.0f | locks %.0f llar full %.0f repoll %.0f"
                    " put ok %.0f fail %.0f | rmw ok %.0f fail %.0f slow %.0f\n",
            d[LLS_T_CLAIM] * ms, d[LLS_T_XCHG8] * ms, d[LLS_T_CAS8] * ms, d[LLS_T_LOCK] * ms, d[LLS_T_LOCK_SLOW] * ms, d[LLS_T_BACKOFF] * ms,
            d[LLS_N_CLAIM] * f, d[LLS_N_CLAIM_JOB] * f, d[LLS_N_CLAIM_NONE] * f, d[LLS_N_GET] * f, d[LLS_N_XCHG8] * f, d[LLS_N_CAS8] * f,
            d[LLS_N_LOCK] * f, d[LLS_N_LLAR_FULL] * f, d[LLS_N_LLAR_REPOLL] * f, d[LLS_N_PUT_OK] * f, d[LLS_N_PUT_FAIL] * f,
            d[LLS_N_RMW_OK] * f, d[LLS_N_RMW_FAIL] * f, d[LLS_N_RMW_SLOW] * f);
}
static DWORD WINAPI pms_main(LPVOID unused)
{
    (void)unused;
    extern unsigned cellGcm_flip_request_count(void);
    static unsigned long long pc_t[0x4000 / 4], ovl_t[32];
    unsigned long long tot = 0, job = 0, sweeps = 0, busy_sweeps = 0;
    const char* e = getenv("PMPROF_MS"); const unsigned long long win_ms = (e && atoi(e) > 0) ? (unsigned long long)atoi(e) : 1000ull;
    const char* pe = getenv("PMSAMP_US"); const int per_us = (pe && atoi(pe) > 0) ? atoi(pe) : 100;
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    fprintf(stderr, "[PMSAMP] pc sampler on: every %d us (%s timer)\n", per_us, tm ? "high-resolution" : "Sleep(1)");
    /* PMSAMP_WAIT=<wid>: where that workload's lanes are while the main thread waits in a task wait, by overlay and pc */
    extern volatile long long g_spurs_tw_open_us; const char* we = getenv("PMSAMP_WAIT"); const int w_wid = we ? atoi(we) : -1;
    static struct { uint32_t k; unsigned long long t; } wh[1 << 15]; unsigned long long w_tot = 0, w_none = 0, w_all = 0; unsigned w_win = 0, w_f0 = cellGcm_flip_request_count();
    unsigned long long w_ns = lp_now_ns(), w_tsc = __rdtsc(), last = w_tsc; unsigned w_fl = cellGcm_flip_request_count();
    for (;;) {
        if (tm) { LARGE_INTEGER due; due.QuadPart = -(LONGLONG)per_us * 10; SetWaitableTimer(tm, &due, 0, NULL, NULL, FALSE); WaitForSingleObject(tm, INFINITE); }
        else Sleep(1);
        const unsigned long long now = __rdtsc(), d = now - last; last = now;
        const int n = (int)(s_pms_nl < PMS_MAXL ? s_pms_nl : PMS_MAXL);
        int any = 0;
        for (int i = 0; i < n; i++) {
            if (!__atomic_load_n(&s_pms_on[i], __ATOMIC_ACQUIRE)) continue;
            spu_context* c = s_pms_ctx[i]; if (!c) continue;
            const uint32_t pc = *(volatile uint32_t*)&c->pc & 0x3FFFFu;
            any = 1; tot += d;
            if (pc >= 0x4000u) { job += d; ovl_t[*(volatile int*)&c->resident_ovl & 31] += d; }
            else pc_t[pc >> 2] += d;
        }
        if (w_wid >= 0 && g_spurs_tw_open_us) {
            int hit = 0; w_all += d;
            for (int i = 0; i < n; i++) if (s_pms_on[i] && s_pms_wid[i] == w_wid && s_pms_ctx[i]) {
                const uint32_t pc = *(volatile uint32_t*)&s_pms_ctx[i]->pc & 0x3FFFFu, k = ((uint32_t)*(volatile int*)&s_pms_ctx[i]->resident_ovl << 18 | pc) + 1u;
                uint32_t h = (k * 0x9E3779B1u) >> 17; int q = 0; while (wh[h].k && wh[h].k != k && q < 64) { h = (h + 1) & 0x7FFF; q++; }
                if (q < 64) { wh[h].k = k; wh[h].t += d; w_tot += d; } hit = 1; }
            if (!hit) w_none += d;
        }
        sweeps++; busy_sweeps += any;
        const unsigned long long ns = lp_now_ns();
        if (ns - w_ns < win_ms * 1000000ull) continue;
        const unsigned fl = cellGcm_flip_request_count(), fr = fl - w_fl;
        const double win_s = (double)(ns - w_ns) * 1e-9, tpms = (double)(now - w_tsc) / win_s / 1000.0;
        if (w_wid >= 0 && ++w_win % 30 == 0 && fl != w_f0) {
            const double wm = 1.0 / tpms / (double)(fl - w_f0);
            fprintf(stderr, "[PMSAMP-WAIT] w%d while main waits: %u frames, waits %.2f ms/frame, lanes in all %.2f, none active %.2f\n", w_wid, fl - w_f0, w_all * wm, w_tot * wm, w_none * wm);
            for (int h = 0; h < 1 << 15; h++) if (wh[h].k && wh[h].t * wm > 0.004) fprintf(stderr, "[PMSW] %u %05X %.4f\n", (wh[h].k - 1) >> 18, (wh[h].k - 1) & 0x3FFFFu, wh[h].t * wm);
        }
        if (fr) {
            const double ms = 1.0 / tpms / (double)fr;
            int top[60]; int nt = 0;
            for (int k = 0; k < 0x4000 / 4; k++) {
                if (!pc_t[k]) continue;
                int j;
                if (nt == 60) { if (pc_t[k] <= pc_t[top[59]]) continue; j = 59; } else j = nt++;
                top[j] = k;
                while (j > 0 && pc_t[top[j]] > pc_t[top[j - 1]]) { const int t = top[j]; top[j] = top[j - 1]; top[j - 1] = t; j--; }
            }
            char b[4096]; int p = 0;
            p += snprintf(b + p, sizeof b - p, "[PMSAMP] %.1f s %u frames %.1f fps | %.0f sweeps/s, lanes %d | lane ms/frame: total %.2f = job code %.2f + below 0x4000 %.2f | job code by overlay:",
                          win_s, fr, fr / win_s, (double)sweeps / win_s, n, tot * ms, job * ms, (tot - job) * ms);
            for (int k = 0; k < 32; k++) if (ovl_t[k] * ms >= 0.3) p += snprintf(b + p, sizeof b - p, " %d:%.2f", k, ovl_t[k] * ms);
            p += snprintf(b + p, sizeof b - p, " | pcs:");
            for (int j = 0; j < nt; j++) p += snprintf(b + p, sizeof b - p, " %04X:%.2f", top[j] << 2, pc_t[top[j]] * ms);
            fprintf(stderr, "%s\n", b);
            if (g_spu_llstat_on) pms_llstat(ms, fr);
        }
        memset(pc_t, 0, sizeof pc_t); memset(ovl_t, 0, sizeof ovl_t); tot = job = sweeps = busy_sweeps = 0;
        w_ns = ns; w_tsc = now; w_fl = fl;
    }
    return 0;
}
static void pms_start(void) { HANDLE h = CreateThread(NULL, 0, pms_main, NULL, 0, NULL); if (h) CloseHandle(h); }
#else
static void pms_start(void) { fprintf(stderr, "[PMSAMP] pc sampler needs _WIN32\n"); }
#endif

/* local: SPU_RT_SLOW -- the inline spu_wrch sends MFC_Cmd / MFC_WrTagUpdate here when the knob is set. */
#pragma push_macro("spu_wrch")
#undef spu_wrch
void spu_wrch_rts(spu_context* ctx, uint32_t channel, u128 value)
{
    const uint64_t t0 = __rdtsc();
    int done = 0;
    if (g_spu_dma_lane > 0)
        done = channel == MFC_Cmd ? spu_dmalane_cmd(ctx, value._u32[0]) : spu_dmalane_tagupd(ctx, value._u32[0]);
    if (!done) spu_wrch(ctx, channel, value);
    spu_rts_spin(t0);
}
#pragma pop_macro("spu_wrch")

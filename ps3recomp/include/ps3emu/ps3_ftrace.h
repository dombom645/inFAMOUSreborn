/*
 * ps3_ftrace -- a timeline of who waits for whom, frame by frame.
 * Ported from the inFAMOUS 2 port's engine (SamiEnazi/infamous2-port, engine/include/ps3emu/ps3_ftrace.h,
 * MIT, the ps3recomp contributors), with the span kinds cut to the hooks this engine has.
 *
 * PS3_FTRACE=<start s>:<seconds>:<path> records timestamped spans for <seconds> starting <start s> after the
 * first hook ran (~boot), then writes them to <path> as text:
 *   # ps3_ftrace start_us=<n> end_us=<n> spans=<n> dropped=<n>
 *   <kind> <who> <a hex> <b hex> <t0 us> <t1 us>
 * Off (the default), every hook is a load and a predictable branch. PS3_FTRACE_MIN_US (shortest span kept,
 * default 20), PS3_FTRACE_MERGE_US (usleep merge, default 300), PS3_FTRACE_CAP, PS3_FTRACE_KINDS.
 */
#ifndef PS3EMU_PS3_FTRACE_H
#define PS3EMU_PS3_FTRACE_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  include <windows.h>
#else
#  include <time.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum ps3_ft_kind {
    PS3_FT_SYSCALL   = 1,  /* who = PPU thread id, a = lv2 syscall number (HLE call: the NID, b = 1)      */
    PS3_FT_USLEEP    = 2,  /* who = PPU thread id, a = usleep calls merged, b = guest lr                  */
    PS3_FT_SPU_BUSY  = 4,  /* who = SPU slot, a = SPURS wid, b = 1 if the run did work (g_spurs_pm_polls)  */
    PS3_FT_FLIP_REQ  = 9,  /* instant: the guest asked for a flip, a = buffer, who = PPU thread id        */
    PS3_FT_PRESENT   = 10, /* the host presented a guest frame (Present + next-frame fence wait)          */
    PS3_FT_GPU_WAIT  = 12, /* the render thread waits for the GPU's frame fence                           */
    PS3_FT_MAIN_WAIT = 26, /* a PPU CTaskMgr task wait (ps3_taskwait_begin/end): who = PPU thread id, a = wid (16 = unknown) */
    PS3_FT_WAIT_STACK = 28, /* same span as a MAIN_WAIT: a, b = guest return addresses 2 and 3 levels up (MAIN_WAIT b = 1 level) */
    PS3_FT_KICKWAIT  = 27, /* the FIFO walker waits for the title's next commands (cellGcm_fifo_kick_wait) */
    PS3_FT_RAIL      = 30, /* instant: a frame the rail bench counts (cellPad.c), a = key, b = route point, who = LIVE_AB setting */
    PS3_FT_RF_EXEC   = 31, /* the render thread runs one batch (render_frame_exec): who = presents (0/1), a = draw records, b = frame no */
    PS3_FT_LANE      = 32, /* instant at each guest flip: SPU lane time per SPURS wid since the last flip:
                            * who = wid, a = us in policy runs that did work, b = us in all policy runs (incl. idle polls) */
    PS3_FT_JOB       = 35, /* one WWS job of workload PS3_FTRACE_JOBS, dispatcher call to return (spurs_policy.c):
                            * who = SPU slot, a = job module overlay id (manifest index + 200), b = 3rd word of its list entry */
    PS3_FT_GPU       = 36, /* one frame on the GPU, first to last timestamp on the host clock (needs GPUPROF=1)     */
    PS3_FT_THR       = 37, /* instant per counted rail frame: CPU time of one host thread since the last one:
                            * who = thread index ("[THR]" lines in the log name them), a = us                       */
    PS3_FT_MEM       = 38, /* instant per counted rail frame: a = page faults of the process, b = CPU ms all other processes used */
    PS3_FT_RF_IDLEWAIT = 33, /* the FIFO walker waits for the render thread to finish the previous batch (rf_wait_idle) */
    PS3_FT_CP_WAIT   = 34, /* the FIFO walker waits for the chunk decode workers (cp_wait_all, CHUNK_PAR) */
};
/* Session capture (local, 2026-12-17): with PS3_FTRACE_KINDS leaving out 4 and 18 (per-run/per-job spans), a whole
 * play session fits: lane time is folded into one PS3_FT_LANE record per wid per flip. A full buffer is written out
 * at once (then recording stops), and main.cpp writes it on quit (the window-close path skips atexit). */

#if defined(_MSC_VER)
#  define PS3_FT_SHARED __declspec(selectany)
#else
#  define PS3_FT_SHARED __attribute__((weak))
#endif

typedef struct { uint64_t t0, t1; uint32_t a, b, who, kind; } ps3_ft_rec;

enum { PS3_FT_TIDS = 256 };

typedef struct {
    int on;              /* 0 unknown, 1 initialising, 2 recording, 3 off/done */
    int dumped;
    volatile int writing;   /* a background write (ps3_ft_dump_bg) is running */
    uint32_t n, cap, dropped;
    uint64_t base, start, end, min, merge;
    uint32_t jobs;       /* PS3_FTRACE_JOBS=<wid>: 1 + wid whose jobs get PS3_FT_JOB spans; 0 = off. Also thins the
                          * trace so a session still fits: policy runs (kind 4) only if they worked, for 20 us or more
                          * (200 us for other workloads), and
                          * main's waits on that wid only from 5 us (hundreds a frame return at once) */
    uint64_t kinds;      /* bit k: keep spans of kind k (PS3_FTRACE_KINDS; (jw) 64 kinds) */
    ps3_ft_rec* buf;
    char path[1024];
    struct { uint64_t t0, t1; uint32_t lr, n; } us[PS3_FT_TIDS];   /* usleep run being merged */
    char names[PS3_FT_TIDS][28];
} ps3_ft_state;

PS3_FT_SHARED ps3_ft_state g_ps3_ft = { 0 };
/* PS3_FT_LANE accumulators: [wid] = { work ns, all ns }, one cache line per wid (lanes add from many threads). */
enum { PS3_FT_WIDS = 32 };
typedef struct { uint64_t work, all, pad[6]; } ps3_ft_lane_acc;
PS3_FT_SHARED ps3_ft_lane_acc g_ps3_ft_lane[PS3_FT_WIDS] = { { 0 } };

static inline uint64_t ps3_ft_now(void)
{
#ifdef _WIN32
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f);
    return (uint64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static inline void ps3_ft_write(void);
static inline void ps3_ft_dump(void)
{
    ps3_ft_state* s = &g_ps3_ft;
    if (__atomic_exchange_n(&s->dumped, 1, __ATOMIC_ACQ_REL)) {
#ifdef _WIN32
        while (s->writing) Sleep(50);   /* quit during a background write: let it finish */
#endif
        return;
    }
    __atomic_store_n(&s->on, 3, __ATOMIC_RELEASE);
    ps3_ft_write();
}
#ifdef _WIN32
static DWORD WINAPI ps3_ft_write_thread(LPVOID p) { (void)p; ps3_ft_write(); g_ps3_ft.writing = 0; return 0; }
#endif
/* From a hook (window end, buffer full): stop recording now, write on a thread of its own, so the game thread that
 * noticed doesn't stall for the seconds a session-sized file takes. */
static inline void ps3_ft_dump_bg(void)
{
    ps3_ft_state* s = &g_ps3_ft;
    if (__atomic_exchange_n(&s->dumped, 1, __ATOMIC_ACQ_REL)) return;
#ifdef _WIN32
    s->writing = 1;   /* before on = 3: ps3_ft_live_state never sees "done" before the write */
#endif
    __atomic_store_n(&s->on, 3, __ATOMIC_RELEASE);
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, ps3_ft_write_thread, NULL, 0, NULL);
    if (h) { CloseHandle(h); return; }
    s->writing = 0;
#endif
    ps3_ft_write();
}
static inline void ps3_ft_write(void)
{
    ps3_ft_state* s = &g_ps3_ft;
#ifdef _WIN32
    Sleep(20);   /* let hooks that passed the on-check before it flipped finish their record */
#endif
    /* Close the open usleep runs; their threads may still be in them. */
    for (uint32_t t = 0; t < PS3_FT_TIDS; t++) {
        if (!s->us[t].n) continue;
        const uint32_t i = __atomic_fetch_add(&s->n, 1, __ATOMIC_RELAXED);
        if (i >= s->cap) break;
        ps3_ft_rec r = { s->us[t].t0, s->us[t].t1, s->us[t].n, s->us[t].lr, t, PS3_FT_USLEEP };
        s->buf[i] = r;
    }
    uint32_t n = __atomic_load_n(&s->n, __ATOMIC_ACQUIRE);
    if (n > s->cap) n = s->cap;
    FILE* f = fopen(s->path, "w");
    if (!f) { fprintf(stderr, "[ftrace] cannot write %s\n", s->path); return; }
    fprintf(f, "# ps3_ftrace start_us=%.3f end_us=%.3f spans=%u dropped=%u\n",
            (double)(s->start - s->base) / 1e3, (double)(s->end - s->base) / 1e3, n, s->dropped);
    for (uint32_t t = 0; t < PS3_FT_TIDS; t++)
        if (s->names[t][0]) fprintf(f, "T %u %s\n", t, s->names[t]);
    for (uint32_t i = 0; i < n; i++) {
        const ps3_ft_rec* r = &s->buf[i];
        if (!r->kind) continue;   /* claimed but never filled: a writer raced the dump */
        fprintf(f, "%u %u %x %x %.3f %.3f\n", r->kind, r->who, r->a, r->b,
                (double)(r->t0 - s->base) / 1e3, (double)(r->t1 - s->base) / 1e3);
    }
    fclose(f);
    fprintf(stderr, "[ftrace] wrote %u spans (%u dropped) to %s\n", n, s->dropped, s->path);
}

static inline void ps3_ft_dump_atexit(void) { ps3_ft_dump(); }

/* First hook: read PS3_FTRACE once. Hooks see "off" while another thread is
 * still setting up, which only loses spans before the window anyway. */
static inline int ps3_ft_init(void)
{
    ps3_ft_state* s = &g_ps3_ft;
    int expect = 0;
    if (!__atomic_compare_exchange_n(&s->on, &expect, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return expect == 2;
    int on = 3;
    const char* e = getenv("PS3_FTRACE");
    double start = 0, secs = 0;
    int used = 0;
    if (e && *e) {
        if (sscanf(e, "%lf:%lf:%n", &start, &secs, &used) < 2 || !used || secs <= 0) {
            fprintf(stderr, "[ftrace] PS3_FTRACE=<start s>:<seconds>:<path>, got '%s'\n", e);
        } else {
            snprintf(s->path, sizeof s->path, "%s", e + used);
            const char* m = getenv("PS3_FTRACE_MIN_US");
            s->min = (m ? strtoull(m, 0, 10) : 20ull) * 1000ull;
            const char* g = getenv("PS3_FTRACE_MERGE_US");
            s->merge = (g ? strtoull(g, 0, 10) : 300ull) * 1000ull;
            const char* kl = getenv("PS3_FTRACE_KINDS");
            s->kinds = ~0ull;
            if (kl && *kl) {
                s->kinds = 0;
                for (const char* q = kl; *q;) {
                    char* qe; const long k = strtol(q, &qe, 10);
                    if (qe == q) break;
                    if (k >= 0 && k < 64) s->kinds |= 1ull << k;
                    q = *qe == ',' ? qe + 1 : qe;
                }
            }
            const char* jw = getenv("PS3_FTRACE_JOBS");
            s->jobs = jw && *jw ? 1u + (uint32_t)strtoul(jw, 0, 10) : 0u;
            const char* c = getenv("PS3_FTRACE_CAP");
            s->cap = c ? (uint32_t)strtoul(c, 0, 10) : 4u << 20;
            s->buf = (ps3_ft_rec*)calloc(s->cap, sizeof(ps3_ft_rec));
            if (!s->buf) {
                fprintf(stderr, "[ftrace] no memory for %u spans\n", s->cap);
            } else {
                s->base = ps3_ft_now();
                s->start = s->base + (uint64_t)(start * 1e9);
                s->end = s->start + (uint64_t)(secs * 1e9);
                atexit(ps3_ft_dump_atexit);
                fprintf(stderr, "[ftrace] recording %.1f s from t=%.1f s into %s\n", secs, start, s->path);
                on = 2;
            }
        }
    }
    __atomic_store_n(&s->on, on, __ATOMIC_RELEASE);
    return on == 2;
}

static inline int ps3_ft_init_once(void) { return __atomic_load_n(&g_ps3_ft.on, __ATOMIC_ACQUIRE) == 0 ? ps3_ft_init() : 0; }
/* local (2026-12-20): REC key -- start a recording mid-game (rsx_ui_overlay.c), same contents as "Profile inFamous.cmd".
 * Off costs what it always did: the hooks see on == 3. Returns 1 when recording started. */
static inline int ps3_ft_live_start(const char* path, double secs, uint32_t cap)
{
    ps3_ft_state* s = &g_ps3_ft;
    (void)ps3_ft_init_once();   /* finish a first init (PS3_FTRACE unset -> on = 3) */
    if (__atomic_load_n(&s->on, __ATOMIC_ACQUIRE) != 3 || s->writing) return 0;
    if (s->buf && s->cap < cap) { free(s->buf); s->buf = NULL; }
    if (!s->buf) { s->buf = (ps3_ft_rec*)calloc(cap, sizeof(ps3_ft_rec)); s->cap = cap; }
    if (!s->buf) { fprintf(stderr, "[ftrace] REC: no memory for %u spans\n", cap); return 0; }
    static int s_atexit = 0;
    if (!s_atexit) { s_atexit = 1; atexit(ps3_ft_dump_atexit); }
    snprintf(s->path, sizeof s->path, "%s", path);
    s->min = 20000ull; s->merge = 300000ull; s->jobs = 100u;   /* PS3_FTRACE_JOBS=99: every job */
    s->kinds = 0;
    { static const int k[] = { 1,2,4,9,10,12,26,27,28,30,31,32,33,34,35,36,37,38 };
      for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) s->kinds |= 1ull << k[i]; }
    s->n = 0; s->dropped = 0;
    memset(s->us, 0, sizeof s->us);
    s->base = ps3_ft_now(); s->start = s->base; s->end = s->start + (uint64_t)(secs * 1e9);
    __atomic_store_n(&s->dumped, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s->on, 2, __ATOMIC_RELEASE);
    fprintf(stderr, "[ftrace] REC: recording up to %.0f s into %s\n", secs, s->path);
    return 1;
}
/* 1 while recording, 2 while the file is still being written, 0 when done */
static inline int ps3_ft_live_state(void)
{
    if (__atomic_load_n(&g_ps3_ft.on, __ATOMIC_ACQUIRE) == 2) return 1;
    return g_ps3_ft.writing ? 2 : 0;
}

/* The hook guard: one load when off. */
static inline int ps3_ft_on(void)
{
    const int on = __atomic_load_n(&g_ps3_ft.on, __ATOMIC_RELAXED);
    if (__builtin_expect(on == 2, 0)) return 1;
    if (__builtin_expect(on != 0, 1)) return 0;
    return ps3_ft_init();
}
#define PS3_FT_ON() ps3_ft_on()

static inline uint64_t ps3_ft_min_ns(void) { return g_ps3_ft.min; }

static inline void ps3_ft_span(int kind, uint32_t who, uint32_t a, uint32_t b,
                               uint64_t t0, uint64_t t1)
{
    ps3_ft_state* s = &g_ps3_ft;
    if (__atomic_load_n(&s->on, __ATOMIC_RELAXED) != 2) return;
    if (t1 < s->start || t0 < s->base) return;   /* t0 < base: begun while off (hooks pass 0), REC key start */
    if (t0 > s->end) { ps3_ft_dump_bg(); return; }
    if (!(s->kinds >> (kind & 63) & 1u)) return;
    const uint32_t i = __atomic_fetch_add(&s->n, 1, __ATOMIC_RELAXED);
    if (i >= s->cap) {
        if (!__atomic_fetch_add(&s->dropped, 1, __ATOMIC_RELAXED)) {
            s->end = t0;   /* buffer full: write what we have now rather than lose it to a kill */
            ps3_ft_dump_bg();
        }
        return;
    }
    ps3_ft_rec r = { t0, t1, a, b, who, (uint32_t)kind };
    s->buf[i] = r;
}

/* Lane time of one policy run (spurs_policy.c), folded per wid; ps3_ft_lane_flush writes them at a flip. */
static inline void ps3_ft_lane_add(uint32_t wid, int did_work, uint64_t ns)
{
    if (wid >= PS3_FT_WIDS || __atomic_load_n(&g_ps3_ft.on, __ATOMIC_RELAXED) != 2) return;
    if (!(g_ps3_ft.kinds >> PS3_FT_LANE & 1u)) return;
    __atomic_fetch_add(&g_ps3_ft_lane[wid].all, ns, __ATOMIC_RELAXED);
    if (did_work) __atomic_fetch_add(&g_ps3_ft_lane[wid].work, ns, __ATOMIC_RELAXED);
}
static inline void ps3_ft_lane_flush(uint64_t t)
{
    if (!(g_ps3_ft.kinds >> PS3_FT_LANE & 1u)) return;
    for (uint32_t w = 0; w < PS3_FT_WIDS; w++) {
        if (!__atomic_load_n(&g_ps3_ft_lane[w].all, __ATOMIC_RELAXED)) continue;
        const uint64_t all = __atomic_exchange_n(&g_ps3_ft_lane[w].all, 0, __ATOMIC_RELAXED);
        const uint64_t work = __atomic_exchange_n(&g_ps3_ft_lane[w].work, 0, __ATOMIC_RELAXED);
        ps3_ft_span(PS3_FT_LANE, w, (uint32_t)(work / 1000u), (uint32_t)(all / 1000u), t, t);
    }
}

/* sys_timer_usleep polls come tens of thousands a second; consecutive sleeps of
 * one thread from one call site within PS3_FTRACE_MERGE_US become one span.
 * Only the sleeping thread touches its slot. */
static inline void ps3_ft_usleep(uint32_t tid, uint32_t lr, uint64_t t0, uint64_t t1)
{
    ps3_ft_state* s = &g_ps3_ft;
    if (tid >= PS3_FT_TIDS || __atomic_load_n(&s->on, __ATOMIC_RELAXED) != 2) return;
    if (s->us[tid].n && s->us[tid].lr == lr && t0 - s->us[tid].t1 <= s->merge) {
        s->us[tid].t1 = t1; s->us[tid].n++;
        return;
    }
    if (s->us[tid].n)
        ps3_ft_span(PS3_FT_USLEEP, tid, s->us[tid].n, s->us[tid].lr, s->us[tid].t0, s->us[tid].t1);
    s->us[tid].t0 = t0; s->us[tid].t1 = t1; s->us[tid].lr = lr; s->us[tid].n = 1;
}

/* A span kept only if it lasted at least PS3_FTRACE_MIN_US. */
static inline void ps3_ft_span_min(int kind, uint32_t who, uint32_t a, uint32_t b, uint64_t t0, uint64_t t1)
{
    if (t1 - t0 >= g_ps3_ft.min) ps3_ft_span(kind, who, a, b, t0, t1);
}

/* A PPU thread's name, for the report's labels. */
static inline void ps3_ft_name(uint32_t tid, const char* name)
{
    if (tid >= PS3_FT_TIDS || !name || !PS3_FT_ON()) return;
    snprintf(g_ps3_ft.names[tid], sizeof g_ps3_ft.names[tid], "%s", name);
}

#ifdef __cplusplus
}
#endif

#endif

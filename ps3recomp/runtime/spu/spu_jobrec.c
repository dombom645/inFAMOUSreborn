/* spu_jobrec.c -- local: job recorder and offline replay (include/ps3emu/ps3_jobrec.h).
 *
 * .sjr file: records one after another, little-endian headers, guest bytes as they are in local store.
 *   jr_head            magic "SJR1", sizes, module id, workload, how it ended, entry pc
 *   ctx_bytes          spu_context without its local store: [0, offsetof ls_store) = registers (host u128), then the rest
 *   256 KB             local store at the entry
 *   ev_bytes           events: jr_ev, then ev.n bytes of data padded to 16
 *       JR_GET / JR_PUT   data as it landed in / left local store
 *       JR_LIST           data = the list elements, then the local-store span of the transferred part
 *       JR_ATOM           data = the 128-byte line in local store; stat = the atomic status
 *       JR_ACK            list stall acknowledge: as JR_LIST for the resumed part (n = 0 if nothing was parked)
 *       JR_RD / JR_CNT    channel read / count: stat = the value
 *       JR_OTHER          another MFC command or channel write
 *   end_regs           128 registers at the end
 *   end_n * (4 + 128)  local-store lines that changed over the job: address, data */
#include "../platform/win32_compat.h"
#include "spu_jobrec.h"
#include <stddef.h>
#include <math.h>
#include <immintrin.h>
#undef spu_wrch
#undef spu_rdch
void spu_halt(spu_context* ctx);

enum { JR_GET = 1, JR_PUT, JR_LIST, JR_ATOM, JR_ACK, JR_RD, JR_CNT, JR_OTHER };
typedef struct { uint32_t magic, head_bytes, ctx_bytes, ls_off, module, wid, how, entry, n_ev, ev_bytes, end_n, tagc, link, irq, pad[2]; } jr_head;
typedef struct { uint32_t kind, cmd, lsa, ea, size, tag, stat, n; uint32_t ovl, event_status, stall_stat, stall_mask; } jr_ev;
struct spu_jobrec_run {
    int replay, async, over;                    /* over: buffer full, the job is dropped */
    spu_context* ctx;
    jr_head h;
    uint8_t *buf, *ev; size_t evn, evcap;        /* record */
    uint8_t* ls0;
    jr_ev cur; uint32_t l_elem, l_n, l_dest;     /* pre -> post */
    const uint8_t *p, *pe; int i, bad; const char* why;   /* replay */
    int sim; uint32_t sim_n;                                 /* SPU_JOBSIM: DMA against a memory of its own */
};
#define JR_MODS 64
#define JR_CTX_A offsetof(spu_context, ls_store)
#define JR_CTX_B (JR_CTX_A + SPU_LS_SIZE)
volatile int g_spu_jobrec_on;
SPU_THREAD_LOCAL spu_jobrec_run* t_spu_jobrec;
static SPU_THREAD_LOCAL spu_jobrec_run* t_run;
extern SPU_THREAD_LOCAL int g_spu_async_task_tls;       /* set: the inline DMA lane and the lock-line natives step aside */
static volatile int s_arm; static volatile long s_live;  /* recordings under way */
static volatile long s_seen[JR_MODS], s_round[JR_MODS], s_total[JR_MODS]; static long s_stride[JR_MODS];
static int s_per_round = 6, s_max = 300; static const char* s_dir; static int s_init;
static volatile long s_flock[JR_MODS]; static long s_bytes_k;
static int s_open, s_only;   /* SPU_JOBREC_OPEN=<events>: also keep jobs that never return to their call, cut after that many events; SPU_JOBREC_ONLY=<module> */
static SPU_THREAD_LOCAL uint64_t t_jr_t0;

/* the draw-distance margin remembers objects between jobs (lodx_v233.h): off while recording, or 50f3 could not be
 * replayed from its own inputs */
extern float g_l253_hyst; static float s_hyst;
void ps3_jobrec_arm(int on)
{
    if (!s_init) { s_init = 1; s_dir = getenv("SPU_JOBREC"); const char* e = getenv("SPU_JOBREC_ROUND"); if (e && atoi(e) > 0) s_per_round = atoi(e);
        e = getenv("SPU_JOBREC_MAX"); if (e && atoi(e) > 0) s_max = atoi(e);
        for (int i = 0; i < JR_MODS; i++) s_stride[i] = 1;
        e = getenv("SPU_JOBREC_OPEN"); s_open = e ? atoi(e) : 0; e = getenv("SPU_JOBREC_ONLY"); s_only = e ? atoi(e) : 0;
        if (on) fprintf(stderr, "[JOBREC] %s: %d jobs per module and round, %d in all\n", s_dir ? s_dir : "SPU_JOBREC not set: off", s_per_round, s_max); }
    if (!s_dir || !*s_dir || on == s_arm) return;
    if (on) { for (int i = 0; i < JR_MODS; i++) s_seen[i] = s_round[i] = 0; s_hyst = g_l253_hyst; g_l253_hyst = 0.f; s_arm = 1; g_spu_jobrec_on = 1; return; }
    s_arm = 0; g_l253_hyst = s_hyst;
    for (int i = 0; i < JR_MODS; i++) if (s_seen[i]) { const long k = s_seen[i] / (s_per_round + s_per_round / 2 + 1); s_stride[i] = k > 1 ? k : 1; }
}
static uint8_t* jr_room(spu_jobrec_run* r, size_t n)
{
    n = (n + 15) & ~(size_t)15;
    if (r->evn + n > r->evcap) {
        size_t c = r->evcap * 2; while (c < r->evn + n) c *= 2;
        uint8_t* q = c > (64u << 20) ? NULL : (uint8_t*)realloc(r->ev, c);
        if (!q) { r->over = 1; return NULL; }
        r->ev = q; r->evcap = c; }
    uint8_t* p = r->ev + r->evn; r->evn += n; return p;
}
static void jr_put(spu_jobrec_run* r, spu_context* ctx, const uint8_t* a, size_t na, const uint8_t* b, size_t nb)
{
    if (r->over) return;
    if (s_open && (int)r->h.n_ev >= s_open) { if (!r->h.pad[1]) { r->h.pad[1] = 1; r->h.pad[0] = (uint32_t)((__rdtsc() - t_jr_t0) >> 10); } return; }   /* full: kept as cut */
    r->cur.n = (uint32_t)(na + nb); r->cur.ovl = (uint32_t)ctx->resident_ovl; r->cur.event_status = ctx->event_status;
    r->cur.stall_stat = ctx->list_stall_stat; r->cur.stall_mask = ctx->list_stall_mask;
    uint8_t* p = jr_room(r, sizeof(jr_ev) + na + nb); if (!p) return;
    memcpy(p, &r->cur, sizeof(jr_ev)); p += sizeof(jr_ev);
    if (na) memcpy(p, a, na);
    if (nb) memcpy(p + na, b, nb);
    r->h.n_ev++;
}
/* the part of a list that runs now (up to a stall element): bytes of local store it covers, elements used */
static uint32_t jr_span(const uint8_t* ls, uint32_t elem, uint32_t n, uint32_t* used)
{
    uint32_t span = 0, i = 0;
    while (i < n) { const uint8_t* e = ls + ((elem + i * 8) & SPU_LS_MASK); i++;
        span += ((((uint32_t)(e[2] & 0x7F) << 8) | e[3]) + 15u) & ~15u;
        if (e[0] & 0x80) break; }
    *used = i; return span;
}
/* SPU_JOBRING=<dir>: keep the last jobs of the sound programs (203 sampler, 204 mp3 sampler, 206 master, 208 output) in
 * memory; ps3_jobring_dump (cellAudio.c, when it hears a chirp) writes them to <dir>/ring<n>.sjr, oldest first. */
#define JR_RING 900
static uint8_t* s_ring[JR_RING]; static size_t s_ring_n[JR_RING]; static volatile long s_ring_at, s_ring_lock; static const char* s_ring_dir; static int s_ringing;
int ps3_jobring_on(void)
{
    static int init; if (!init) { init = 1; s_ring_dir = getenv("SPU_JOBRING"); if (s_ring_dir && *s_ring_dir) { extern volatile int g_lab_on; s_ringing = 1; SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); g_spu_jobrec_on = 1; g_lab_on = 1; fprintf(stderr, "[JOBRING] keeping the last %d sound jobs\n", JR_RING); } }
    return s_ringing;
}
static void jr_ring_add(spu_jobrec_run* r, spu_context* ctx, const uint8_t* d, size_t dn)
{
    const size_t n = sizeof r->h + JR_CTX_A + (sizeof(spu_context) - JR_CTX_B) + SPU_LS_SIZE + r->evn + 2048 + dn; uint8_t* q = (uint8_t*)malloc(n); if (!q) return;
    uint8_t* o = q;
    memcpy(o, &r->h, sizeof r->h); o += sizeof r->h; memcpy(o, r->buf, JR_CTX_A); o += JR_CTX_A; memcpy(o, r->buf + JR_CTX_B, sizeof(spu_context) - JR_CTX_B); o += sizeof(spu_context) - JR_CTX_B;
    memcpy(o, r->ls0, SPU_LS_SIZE); o += SPU_LS_SIZE; memcpy(o, r->ev, r->evn); o += r->evn; memcpy(o, ctx->gpr, 2048); o += 2048; memcpy(o, d, dn);
    while (__atomic_exchange_n(&s_ring_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0);
    const long i = s_ring_at++ % JR_RING; uint8_t* old = s_ring[i]; s_ring[i] = q; s_ring_n[i] = n;
    __atomic_store_n(&s_ring_lock, 0, __ATOMIC_RELEASE); free(old);
}
void ps3_jobring_dump(int k)
{
    char fn[512]; snprintf(fn, sizeof fn, "%s/ring%d.sjr", s_ring_dir, k);
    while (__atomic_exchange_n(&s_ring_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0);
    FILE* f = fopen(fn, "wb"); int c = 0;
    if (f) { for (long i = 0; i < JR_RING; i++) { const long j = (s_ring_at + i) % JR_RING; if (s_ring[j]) { fwrite(s_ring[j], 1, s_ring_n[j], f); c++; } } fclose(f); }
    __atomic_store_n(&s_ring_lock, 0, __ATOMIC_RELEASE);
    fprintf(stderr, "[JOBRING] %s: %d jobs\n", fn, c);
}
/* SND_TRACE=<dir>: the same for play: only the state areas and the transfers of the sound jobs of the last ~3 s are kept
 * (about 50 MB/s to copy instead of 1.5 GB/s). ps3_sndtrace_dump writes <dir>/snd<n>.sjl, oldest first; per job: jr_head
 * (magic "SJL1", ls_off = bytes of the state copy), local store 1C700..1D300 and 20000..21600 at the entry, the events. */
#define ST_RING 24000
#define ST_LS (0xC00 + 0x1600)
static uint8_t** s_st; static uint32_t* s_st_n; static volatile long s_st_at, s_st_lock; static const char* s_st_dir; static int s_st_on;
int ps3_sndtrace_on(void)
{
    static int init; if (!init) { init = 1; s_st_dir = getenv("SND_TRACE"); if (s_st_dir && *s_st_dir) {
        s_st = (uint8_t**)calloc(ST_RING, sizeof *s_st); s_st_n = (uint32_t*)calloc(ST_RING, sizeof *s_st_n);
        if (s_st && s_st_n) { extern volatile int g_lab_on; s_st_on = 1; g_spu_jobrec_on = 1; g_lab_on = 1; fprintf(stderr, "[SNDTRACE] on: the last %d sound jobs\n", ST_RING); } } }
    return s_st_on;
}
static void st_add(spu_jobrec_run* r)
{
    const size_t n = sizeof r->h + ST_LS + r->evn; uint8_t* q = (uint8_t*)malloc(n); if (!q) return;
    r->h.magic = 0x314C4A53u; r->h.ls_off = ST_LS; r->h.ev_bytes = (uint32_t)r->evn;
    memcpy(q, &r->h, sizeof r->h); memcpy(q + sizeof r->h, r->ls0, ST_LS); memcpy(q + sizeof r->h + ST_LS, r->ev, r->evn);
    while (__atomic_exchange_n(&s_st_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0);
    const long i = s_st_at++ % ST_RING; uint8_t* old = s_st[i]; s_st[i] = q; s_st_n[i] = (uint32_t)n;
    __atomic_store_n(&s_st_lock, 0, __ATOMIC_RELEASE); free(old);
}
static DWORD WINAPI st_write(void* a)
{
    const int k = (int)(intptr_t)a; char fn[512]; snprintf(fn, sizeof fn, "%s/snd%d.sjl", s_st_dir, k);
    uint8_t** q = (uint8_t**)calloc(ST_RING, sizeof *q); uint32_t* m = (uint32_t*)calloc(ST_RING, sizeof *m); if (!q || !m) return 0;
    while (__atomic_exchange_n(&s_st_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0);
    const long at = s_st_at; for (long i = 0; i < ST_RING; i++) { const long j = (at + i) % ST_RING; q[i] = s_st[j]; m[i] = s_st_n[j]; s_st[j] = NULL; }   /* taken over: the ring starts anew */
    __atomic_store_n(&s_st_lock, 0, __ATOMIC_RELEASE);
    FILE* f = fopen(fn, "wb"); int c = 0; double mb = 0;
    for (long i = 0; i < ST_RING; i++) if (q[i]) { if (f) { fwrite(q[i], 1, m[i], f); c++; mb += m[i] / 1048576.0; } free(q[i]); }
    if (f) fclose(f); free(q); free(m); fprintf(stderr, "[SNDTRACE] %s: %d jobs, %.0f MB\n", fn, c, mb); return 0;
}
/* after a dump: the next ST_FULL jobs of module 203 (sampler for .xvag music, submix) with their whole local store, as
 * <dir>/full<n>.sjr (the format of the replay). They never return to their call, so they end with how != 0. */
#define ST_FULL 700
static volatile long s_full_left, s_full_lock; static FILE* s_full_f; static uint8_t* s_full_buf; static size_t s_full_n, s_full_cap;
static DWORD WINAPI st_full_write(void* a)
{
    char fn[512]; snprintf(fn, sizeof fn, "%s/full%d.sjr", s_st_dir, (int)(intptr_t)a);
    for (int i = 0; i < 100 && s_full_left > 0; i++) Sleep(100);     /* at most 10 s */
    while (__atomic_exchange_n(&s_full_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0);
    uint8_t* b = s_full_buf; const size_t n = s_full_n; s_full_buf = NULL; s_full_n = s_full_cap = 0; s_full_left = 0;
    __atomic_store_n(&s_full_lock, 0, __ATOMIC_RELEASE);
    s_full_f = fopen(fn, "wb"); if (s_full_f) { if (n) fwrite(b, 1, n, s_full_f); fclose(s_full_f); }
    free(b); fprintf(stderr, "[SNDTRACE] %s: %.0f MB\n", fn, (double)n / 1048576.0); return 0;
}
static void st_full_add(spu_jobrec_run* r)
{
    const size_t a = JR_CTX_A, c = sizeof(spu_context) - JR_CTX_B, n = sizeof r->h + a + c + SPU_LS_SIZE + r->evn + 2048;
    while (__atomic_exchange_n(&s_full_lock, 1, __ATOMIC_ACQUIRE)) Sleep(0);
    if (s_full_left > 0) {
        if (!s_full_buf) { s_full_cap = (size_t)ST_FULL * (300u << 10); s_full_buf = (uint8_t*)malloc(s_full_cap); s_full_n = 0; }
        if (s_full_buf && s_full_n + n <= s_full_cap) { uint8_t* o = s_full_buf + s_full_n; r->h.end_n = 0; r->h.irq = 0;
            memcpy(o, &r->h, sizeof r->h); o += sizeof r->h; memcpy(o, r->buf, a); o += a; memcpy(o, r->buf + JR_CTX_B, c); o += c;
            memcpy(o, r->ls0, SPU_LS_SIZE); o += SPU_LS_SIZE; memcpy(o, r->ev, r->evn); o += r->evn; memset(o, 0, 2048); s_full_n += n; s_full_left--; }
        else s_full_left = 0; }
    __atomic_store_n(&s_full_lock, 0, __ATOMIC_RELEASE);
}
void ps3_sndtrace_dump(int k) { HANDLE h = CreateThread(NULL, 0, st_write, (void*)(intptr_t)k, 0, NULL); if (h) CloseHandle(h);
    if (s_full_left <= 0 && !s_full_buf) { s_full_left = ST_FULL; h = CreateThread(NULL, 0, st_full_write, (void*)(intptr_t)k, 0, NULL); if (h) CloseHandle(h); } }
void spu_jobrec_begin(spu_context* ctx, int wid)
{
    const int m = ctx->resident_ovl - 200;
    const int ring = s_ringing && (m == 3 || m == 4 || m == 6 || m == 8) && !t_spu_jobrec;
    const int light = s_st_on && !ring && (m == 3 || m == 4 || m == 6 || m == 8) && !t_spu_jobrec;
    if (ring || light) goto keep;
    if (!s_arm || m < 0 || m >= JR_MODS || t_spu_jobrec || (s_only && m != s_only - 200)) return;
    const long seen = __atomic_fetch_add(&s_seen[m], 1, __ATOMIC_RELAXED);
    if (s_stride[m] > 1) { uint64_t x = __rdtsc(); x ^= x >> 13; x *= 0x9E3779B97F4A7C15ull; x ^= (uint64_t)seen << 40; if ((x >> 33) % (uint64_t)s_stride[m]) return; }
    if (s_total[m] >= s_max || __atomic_add_fetch(&s_round[m], 1, __ATOMIC_RELAXED) > s_per_round) return;
keep:;
    spu_jobrec_run* r = t_run;
    if (!r) { r = (spu_jobrec_run*)calloc(1, sizeof *r); if (!r) return;
              r->buf = (uint8_t*)malloc(sizeof(spu_context)); r->evcap = 1u << 20; r->ev = (uint8_t*)malloc(r->evcap);
              if (!r->buf || !r->ev) return;
              t_run = r; }
    r->over = 0; r->evn = 0; r->ctx = ctx; memset(&r->h, 0, sizeof r->h);
    r->h.magic = 0x31524A53u; r->h.head_bytes = sizeof(jr_head); r->h.ctx_bytes = (uint32_t)(sizeof(spu_context) - SPU_LS_SIZE); r->h.ls_off = (uint32_t)JR_CTX_A;
    r->h.module = (uint32_t)ctx->resident_ovl; r->h.wid = (uint32_t)wid; r->h.entry = (uint32_t)ctx->pc & SPU_LS_MASK; r->h.link = ctx->gpr[0]._u32[0] & SPU_LS_MASK;
    r->h.tagc = ctx->mfc_tagc && ctx->mfc_tagc_owner == (const void*)ctx ? *ctx->mfc_tagc : 0xFFFFFFFFu;
    if (light && m == 3 && s_full_left > 0) { r->h.irq = 2; }
    else if (light) { r->h.pad[1] = 0; r->h.irq = 1; r->ls0 = r->buf; memcpy(r->ls0, ctx->ls + 0x1C700, 0xC00); memcpy(r->ls0 + 0xC00, ctx->ls + 0x20000, 0x1600); goto open; }
    memcpy(r->buf, ctx, JR_CTX_A); r->ls0 = r->buf + JR_CTX_A; memcpy(r->ls0, ctx->ls, SPU_LS_SIZE);
    memcpy(r->buf + JR_CTX_B, (const uint8_t*)ctx + JR_CTX_B, sizeof(spu_context) - JR_CTX_B);
open:
    __atomic_add_fetch(&s_live, 1, __ATOMIC_SEQ_CST); g_spu_jobrec_on = 1;
    t_jr_t0 = __rdtsc(); r->async = g_spu_async_task_tls; g_spu_async_task_tls = 1; t_spu_jobrec = r;
}
void spu_jobrec_end(spu_context* ctx, int how)
{
    spu_jobrec_run* r = t_spu_jobrec;
    if (!r || r->replay) return;
    t_spu_jobrec = NULL; g_spu_async_task_tls = r->async;
    if (__atomic_sub_fetch(&s_live, 1, __ATOMIC_SEQ_CST) == 0 && !s_arm && !s_ringing && !s_st_on) g_spu_jobrec_on = 0;
    if (r->h.irq == 2 && s_st_on && !s_ringing) { r->h.how = (uint32_t)how; r->h.ev_bytes = (uint32_t)r->evn; r->h.pad[0] = (uint32_t)((__rdtsc() - t_jr_t0) >> 10); if (!r->over && ctx == r->ctx) st_full_add(r); return; }
    if (r->h.irq == 1 && s_st_on && !s_ringing) { r->h.how = (uint32_t)how; r->h.pad[0] = (uint32_t)((__rdtsc() - t_jr_t0) >> 10); if (!r->over && ctx == r->ctx) st_add(r); return; }
    if (r->h.pad[1]) how = 3; else r->h.pad[0] = (uint32_t)((__rdtsc() - t_jr_t0) >> 10);   /* pad[0]: length in 1024 cycles */
    if (r->over || ctx != r->ctx || (how && !s_open)) return;   /* a job that never came back ran on into the dispatcher: no use offline */
    r->h.how = (uint32_t)how; r->h.ev_bytes = (uint32_t)r->evn;
    uint8_t* d = (uint8_t*)malloc((SPU_LS_SIZE / 128) * 132); if (!d) return;
    size_t dn = 0;
    if (!how) for (uint32_t a = 0; a < SPU_LS_SIZE; a += 128) if (memcmp(r->ls0 + a, ctx->ls + a, 128)) { memcpy(d + dn, &a, 4); memcpy(d + dn + 4, ctx->ls + a, 128); dn += 132; r->h.end_n++; }
    if (s_ringing) { jr_ring_add(r, ctx, d, dn); free(d); return; }
    const int m = (int)r->h.module - 200; char fn[512]; snprintf(fn, sizeof fn, "%s/%u.sjr", s_dir, r->h.module);
    while (__atomic_exchange_n(&s_flock[m], 1, __ATOMIC_ACQUIRE)) Sleep(0);
    FILE* f = fopen(fn, "ab");
    if (f) { fwrite(&r->h, sizeof r->h, 1, f); fwrite(r->buf, 1, JR_CTX_A, f); fwrite(r->buf + JR_CTX_B, 1, sizeof(spu_context) - JR_CTX_B, f); fwrite(r->ls0, 1, SPU_LS_SIZE, f);
             fwrite(r->ev, 1, r->evn, f); fwrite(ctx->gpr, 16, 128, f); fwrite(d, 1, dn, f); fclose(f); s_total[m]++; }
    __atomic_store_n(&s_flock[m], 0, __ATOMIC_RELEASE);
    free(d);
}

/* ---- replay ---- */
/* SPU_JOBREPLAY_MEM=1: the blocks a job fetches also lie in guest memory, at their addresses, so natives that copy
 * straight from there (instead of through the MFC registers) can run and be tested; the events they pass over are
 * skipped. =2: those lines are thrown out of the caches before every job, as after a frame of other work. */
int g_spu_jobrec_mem;
extern uint8_t* vm_base; extern uint8_t g_vm_page_bitmap[];
static int jr_in_mem(const jr_ev* e) { return e->kind == JR_GET && e->ea >= 0x10000u && e->ea < 0xC0000000u && e->n && e->n <= 0x4000u; }
static void jr_mem_fill(const uint8_t* p, const uint8_t* pe)
{
    static const jr_ev** at; static size_t cap; size_t n = 0;
    for (const uint8_t* q = p; q < pe; q += (sizeof(jr_ev) + ((const jr_ev*)q)->n + 15) & ~(size_t)15) if (jr_in_mem((const jr_ev*)q)) {
        if (n == cap) { cap = cap ? cap * 2 : 1024; at = (const jr_ev**)realloc((void*)at, cap * sizeof *at); }
        at[n++] = (const jr_ev*)q; }
    for (size_t i = n; i-- > 0; ) {   /* backwards: the first fetch of an address wins */
        const jr_ev* e = at[i];
        for (uint32_t pg = e->ea >> 16; pg <= (e->ea + e->n - 1) >> 16; pg++) if (!(g_vm_page_bitmap[pg >> 3] >> (pg & 7) & 1)) {
            if (!VirtualAlloc(vm_base + ((size_t)pg << 16), 65536, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[JOBREPLAY] error: no guest page %X\n", pg); exit(1); }
            g_vm_page_bitmap[pg >> 3] |= (uint8_t)(1u << (pg & 7)); }
        memcpy(vm_base + e->ea, e + 1, e->n); }
    if (g_spu_jobrec_mem >= 2) { for (size_t i = 0; i < n; i++) for (uintptr_t x = (uintptr_t)(vm_base + at[i]->ea) & ~(uintptr_t)63; x < (uintptr_t)(vm_base + at[i]->ea + at[i]->n); x += 64) _mm_clflush((const void*)x);
                                 _mm_mfence(); }
}
static void jr_skip(spu_jobrec_run* r, uint32_t kind)   /* fetches a native made by itself */
{
    for (;;) { const jr_ev* e = (const jr_ev*)r->p; if (r->p >= r->pe || e->kind != JR_GET || (kind == JR_GET && e->ea == r->cur.ea && e->lsa == r->cur.lsa && e->size == r->cur.size)) return;
        r->p += (sizeof(jr_ev) + e->n + 15) & ~(size_t)15; r->i++; }
}
static volatile long s_prof_run;   /* 1 sampler on, 2 a job runs */
static void jr_fail(spu_jobrec_run* r, const char* why, const jr_ev* e, uint32_t a, uint32_t b)
{
    if (!r->bad) { r->why = why;
        fprintf(stderr, "[JOBREPLAY]   first difference at event %d of %u (pc %05X): %s; recorded kind %u cmd %X lsa %05X ea %08X size %X; now %X %X\n",
                r->i, r->h.n_ev, (unsigned)r->ctx->pc, why, e ? e->kind : 0, e ? e->cmd : 0, e ? e->lsa : 0, e ? e->ea : 0, e ? e->size : 0, a, b); }
    r->bad++;
    spu_halt(r->ctx);   /* what follows would run on wrong data, maybe for ever */
}
extern int (*g_spu_irq_native)(spu_context* ctx);
static long s_irq_skip;
static void jr_skip_irq(spu_jobrec_run* r, uint32_t kind, uint32_t cmd)   /* the handwritten notification handler looks at the event state itself; the recording has the original's reads and acknowledgements of it */
{
    if (!g_spu_irq_native) return;
    for (;;) { const jr_ev* e = (const jr_ev*)r->p; if (r->p >= r->pe || (e->kind == kind && e->cmd == cmd)) return;
        if (!((e->kind == JR_RD || e->kind == JR_CNT) && (e->cmd == SPU_RdEventStat || e->cmd == MFC_RdListStallStat || (e->kind == JR_CNT && e->cmd == MFC_WrTagUpdate))) && !(e->kind == JR_OTHER && (e->cmd == 0x1000u + SPU_WrEventMask || e->cmd == 0x1000u + SPU_WrEventAck))) return;
        r->p += (sizeof(jr_ev) + e->n + 15) & ~(size_t)15; r->i++; s_irq_skip++; }
}
static const jr_ev* jr_next(spu_jobrec_run* r, uint32_t kind, uint32_t cmd, const uint8_t** data)
{
    static const jr_ev none;
    if (g_spu_jobrec_mem) jr_skip(r, kind);
    jr_skip_irq(r, kind, cmd);
    const jr_ev* e = r->p < r->pe ? (const jr_ev*)r->p : NULL;
    if (!e && r->h.how) { spu_halt(r->ctx); return &none; }   /* a job that never returned: up to its last recorded event */
    if (!e || e->kind != kind || e->cmd != cmd) { jr_fail(r, e ? "another event" : "events used up", e, kind, cmd); if (!e) return &none; }
    r->p += (sizeof(jr_ev) + e->n + 15) & ~(size_t)15; r->i++;
    *data = (const uint8_t*)(e + 1);
    return e;
}
static uint32_t jr_kind(uint32_t cmd)
{
    if (cmd == MFC_GETLLAR_CMD || cmd == MFC_PUTLLC_CMD || cmd == MFC_PUTLLUC_CMD || cmd == MFC_PUTQLLUC_CMD) return JR_ATOM;
    if ((cmd & ~7u) == 0x40u || (cmd & ~0xFu) == 0x20u) return (cmd & 4) ? JR_LIST : (cmd & 0x40) ? JR_GET : JR_PUT;
    return JR_OTHER;
}
/* SPU_JOBREPLAY_LOOSE=<file>: for a rewrite that writes other bytes: what the job sends goes to the file (kind, address, size,
 * job | the bytes) instead of being compared; line reservations and channel reads get the recorded answers in their own order. */
static FILE* s_loose; static uint32_t s_loose_job; static const uint8_t *s_loose_beg, *s_loose_at[8][256];   /* a place of its own for each kind and command */
static const jr_ev* jr_loose_next(spu_jobrec_run* r, uint32_t kind, uint32_t cmd, uint32_t ea, int same_ea, const uint8_t** d)
{
    const uint8_t** const at = &s_loose_at[kind & 7][cmd & 255];
    for (const uint8_t* q = same_ea || !*at ? s_loose_beg : *at; q < r->pe; ) { const jr_ev* e = (const jr_ev*)q; q += (sizeof(jr_ev) + e->n + 15) & ~(size_t)15;
        if (e->kind == kind && e->cmd == cmd && (!same_ea || e->ea == ea)) { *d = (const uint8_t*)(e + 1); if (!same_ea) *at = q; return e; } }
    return NULL;
}
static void jr_loose_put(uint32_t kind, uint32_t ea, const uint8_t* p, uint32_t n) { const uint32_t h[4] = { kind, ea, n, s_loose_job }; fwrite(h, 1, 16, s_loose); fwrite(p, 1, n, s_loose); }
static int jr_loose_wr(spu_jobrec_run* r, spu_context* ctx, uint32_t ch)
{
    const jr_ev w = r->cur; const uint8_t* d = NULL; uint8_t* const ls = ctx->ls;
    if (w.kind == JR_GET) { const jr_ev* e = jr_loose_next(r, JR_GET, w.cmd, w.ea, 1, &d);
        if (e && e->n == w.size) memcpy(ls + w.lsa, d, w.size); else if (w.ea >= 0x10000u && w.ea < 0xC0000000u && (g_vm_page_bitmap[w.ea >> 19] >> (w.ea >> 16 & 7) & 1)) memcpy(ls + w.lsa, vm_base + w.ea, w.size); }
    else if (w.kind == JR_PUT) jr_loose_put(JR_PUT, w.ea, ls + w.lsa, w.size);
    else if (w.kind == JR_ATOM) { const jr_ev* e = jr_loose_next(r, JR_ATOM, w.cmd, 0, 0, &d); if (!e) { r->bad++; fprintf(stderr, "[JOBREPLAY]   loose: no more reservations\n"); spu_halt(ctx); }
        if (w.cmd == MFC_GETLLAR_CMD) { memcpy(ls + e->lsa, d, 128); ctx->resv_ea = e->ea & ~127u; ctx->resv_valid = 1; memcpy(ctx->resv_line, d, 128); }
        ctx->atomic_stat = e->stat; }
    else if (w.kind == JR_LIST && (w.cmd & 0x40u)) { const uint32_t ln = r->l_n * 8; const jr_ev* e = jr_loose_next(r, JR_LIST, w.cmd, 0, 0, &d);
        if (!e || e->n < ln || memcmp(ls + r->l_elem, d, ln)) { r->bad++; fprintf(stderr, "[JOBREPLAY]   loose: another list\n"); spu_halt(ctx); return 1; }
        memcpy(ls + r->l_dest, d + ln, e->n - ln);
        ctx->resident_ovl = (int)e->ovl; ctx->event_status = e->event_status; ctx->list_stall_stat = e->stall_stat; ctx->list_stall_mask = e->stall_mask; }
    else if (w.kind == JR_LIST) { uint32_t o = 0;
        for (uint32_t i = 0; i < r->l_n; i++) { const uint8_t* q = ls + r->l_elem + i * 8; const uint32_t sz = ((uint32_t)(q[2] & 0x7F) << 8) | q[3], a = (uint32_t)q[4] << 24 | (uint32_t)q[5] << 16 | (uint32_t)q[6] << 8 | q[7], k = sz ? a & 15u : 0;
            jr_loose_put(JR_LIST, a, ls + r->l_dest + o + k, sz); o += (sz + 15u) & ~15u; } }
    if (ch == MFC_Cmd && ctx->mfc_tagc) *ctx->mfc_tagc |= 1u << (ctx->mfc_tag & 31);
    return 1;
}
static int jr_replay_wr(spu_jobrec_run* r, spu_context* ctx, uint32_t ch, uint32_t v)
{
    if (s_loose) return jr_loose_wr(r, ctx, ch);
    const jr_ev w = r->cur; const uint8_t* d = NULL; uint8_t* const ls = ctx->ls;
    const jr_ev* e = jr_next(r, w.kind, w.cmd, &d);
    if (!d) return 1;
    if (w.kind != e->kind) return 1;
    if (ch == MFC_Cmd && (w.ea != e->ea || (w.size != e->size && w.kind != JR_ATOM) || w.lsa != e->lsa)) jr_fail(r, "other address or size", e, w.ea, w.lsa);
    if (w.kind == JR_GET) { if (g_spu_jobrec_mem && jr_in_mem(e)) { memcpy(ls + e->lsa, vm_base + e->ea, e->n); if (!memcmp(ls + e->lsa, d, e->n)) d = NULL; }
                            if (d) memcpy(ls + e->lsa, d, e->n); }
    else if (w.kind == JR_PUT) { if (memcmp(ls + e->lsa, d, e->n)) jr_fail(r, "PUT data", e, w.ea, w.size); }
    else if (w.kind == JR_ATOM) {
        if (w.cmd == MFC_GETLLAR_CMD) { memcpy(ls + e->lsa, d, 128); ctx->resv_ea = e->ea & ~127u; ctx->resv_valid = 1; memcpy(ctx->resv_line, d, 128); }
        else if (memcmp(ls + e->lsa, d, 128)) jr_fail(r, "atomic line", e, w.ea, 0);
        ctx->atomic_stat = e->stat;
    } else if ((w.kind == JR_LIST || w.kind == JR_ACK) && e->n) {
        const uint32_t ln = r->l_n * 8, span = e->n > ln ? e->n - ln : 0;
        if (e->n < ln || memcmp(ls + r->l_elem, d, ln)) jr_fail(r, "list", e, r->l_elem, ln);
        else if ((w.kind == JR_ACK ? ctx->list_stall_cmd[v & 31] : w.cmd) & 0x40u) memcpy(ls + r->l_dest, d + ln, span);
        else for (uint32_t i = 0, o = 0; i < r->l_n; i++) {   /* the bytes sent, not the padding between them */
            const uint8_t* q = d + i * 8; const uint32_t sz = ((uint32_t)(q[2] & 0x7F) << 8) | q[3], k = sz ? (q[7] & 15u) : 0;
            if (o + k + sz <= span && memcmp(ls + r->l_dest + o + k, d + ln + o + k, sz)) { jr_fail(r, "list PUT data", e, i, sz); break; }
            o += (sz + 15u) & ~15u; }
    }
    ctx->resident_ovl = (int)e->ovl; ctx->event_status = e->event_status; ctx->list_stall_stat = e->stall_stat; ctx->list_stall_mask = e->stall_mask;
    if (ch == MFC_Cmd && ctx->mfc_tagc) *ctx->mfc_tagc |= 1u << (ctx->mfc_tag & 31);
    return 1;
}

/* SPU_JOBSIM=<recording>;<state address, hex>;<blocks>;<out file>[;<state offset, hex>=<float> ...]: takes the first job of
 * module 206 (reverb, one effect instance) with that state address and runs it block after block: what it writes is what
 * it reads next time, its input gets a smooth 90 Hz tone (SIM_HZ), what it adds to the six speaker buses goes to the file as float32, then the state. */
#define SIM_LO 0x44000000u
#define SIM_LEN 0x06000000u
static uint8_t* s_sim;
static int jr_sim_wr(spu_jobrec_run* r, spu_context* ctx, uint32_t ch)
{
    const jr_ev* w = &r->cur;
    if (ch == MFC_Cmd && (w->kind == JR_GET || w->kind == JR_PUT)) {
        if (w->ea < SIM_LO || w->ea + w->size > SIM_LO + SIM_LEN || w->lsa + w->size > SPU_LS_SIZE) { fprintf(stderr, "[JOBSIM] outside: ea %08X size %X lsa %05X\n", w->ea, w->size, w->lsa); r->bad++; spu_halt(ctx); return 1; }
        if (w->kind == JR_GET) memcpy(ctx->ls + w->lsa, s_sim + (w->ea - SIM_LO), w->size); else memcpy(s_sim + (w->ea - SIM_LO), ctx->ls + w->lsa, w->size);
    } else if (r->sim == 2) { r->sim_n = 0xFFFFFFFFu; spu_halt(ctx);   /* module 203: past its transfers, done */
    } else if (w->kind != JR_OTHER) { fprintf(stderr, "[JOBSIM] command %X not simulated\n", w->cmd); r->bad++; spu_halt(ctx); }
    if (ch == MFC_Cmd && ctx->mfc_tagc) *ctx->mfc_tagc |= 1u << (ctx->mfc_tag & 31);
    return 1;
}

/* ---- hooks ---- */
int spu_jobrec_wr_pre(spu_context* ctx, uint32_t ch, uint32_t v)
{
    spu_jobrec_run* r = t_spu_jobrec;
    if (ctx != r->ctx) return 0;                                             /* a nested run on this thread */
    if (ch >= MFC_LSA && ch <= MFC_WrTagUpdate && ch != MFC_Cmd) return 0;   /* plain parameters, synchronous tag waits */
    memset(&r->cur, 0, sizeof r->cur); r->l_n = 0;
    if (ch == MFC_Cmd) {
        r->cur.kind = jr_kind(v); r->cur.cmd = v; r->cur.lsa = ctx->mfc_lsa & SPU_LS_MASK; r->cur.ea = ctx->mfc_eal; r->cur.size = ctx->mfc_size; r->cur.tag = ctx->mfc_tag;
        if (r->cur.kind == JR_LIST) { r->l_elem = ctx->mfc_eal & SPU_LS_MASK; r->l_n = ctx->mfc_size / 8; r->l_dest = r->cur.lsa & ~15u; }
    } else if (ch == MFC_WrListStallAck) {
        r->cur.kind = JR_ACK; r->cur.cmd = v;
        const uint32_t t = v & 31; if (ctx->list_stall_mask >> t & 1) { r->l_elem = ctx->list_stall_elem_lsa[t]; r->l_n = ctx->list_stall_remaining[t]; r->l_dest = ctx->list_stall_dest_lsa[t] & ~15u; }
    } else { r->cur.kind = JR_OTHER; r->cur.cmd = 0x1000u + ch; r->cur.stat = v; }
    if (r->l_n) { r->cur.stat = jr_span(ctx->ls, r->l_elem, r->l_n, &r->l_n);
        if (r->l_elem + r->l_n * 8 > SPU_LS_SIZE || r->l_dest + r->cur.stat > SPU_LS_SIZE) { r->over = 1; r->l_n = 0; } }
    if (r->sim) return jr_sim_wr(r, ctx, ch);
    if (r->replay) { if (ch < MFC_LSA || ch == SPU_WrOutMbox || ch == SPU_WrOutIntrMbox) { const uint8_t* d; jr_next(r, r->cur.kind, r->cur.cmd, &d); return ch == SPU_WrOutMbox || ch == SPU_WrOutIntrMbox; }
                     return jr_replay_wr(r, ctx, ch, v); }
    return 0;
}
void spu_jobrec_wr_post(spu_context* ctx, uint32_t ch, uint32_t v)
{
    spu_jobrec_run* r = t_spu_jobrec;
    if (!r || ctx != r->ctx || r->replay || (ch >= MFC_LSA && ch <= MFC_WrTagUpdate && ch != MFC_Cmd)) return;
    const uint8_t* ls = ctx->ls; (void)v;
    switch (r->cur.kind) {
    case JR_GET: case JR_PUT: { uint32_t n = r->cur.size & 0x7FFF; if (r->cur.lsa + n > SPU_LS_SIZE) n = SPU_LS_SIZE - r->cur.lsa; jr_put(r, ctx, ls + r->cur.lsa, n, NULL, 0); break; }
    case JR_ATOM: r->cur.stat = ctx->atomic_stat; if (r->cur.lsa > SPU_LS_SIZE - 128) { r->over = 1; break; } jr_put(r, ctx, ls + r->cur.lsa, 128, NULL, 0); break;
    case JR_LIST: case JR_ACK: if (r->l_n) jr_put(r, ctx, ls + r->l_elem, r->l_n * 8, ls + r->l_dest, r->cur.stat); else jr_put(r, ctx, NULL, 0, NULL, 0); break;
    default: jr_put(r, ctx, NULL, 0, NULL, 0); break;
    }
}
int spu_jobrec_rd_pre(spu_context* ctx, uint32_t ch, int count, uint32_t* v)
{
    spu_jobrec_run* r = t_spu_jobrec;
    if (ctx != r->ctx || !r->replay || ch == MFC_RdTagStat) return 0;
    if (r->sim == 2 && count) { r->sim_n = 0xFFFFFFFFu; spu_halt(ctx); *v = 1; return 1; }
    if (r->sim) { *v = count ? 1 : 0x7F000000u - 100u * r->sim_n++; return 1; }
    if (s_loose) { const uint8_t* q; const jr_ev* x = jr_loose_next(r, count ? JR_CNT : JR_RD, ch, 0, 0, &q); *v = x ? x->stat : 1; return 1; }
    const uint8_t* d; const jr_ev* e = jr_next(r, count ? JR_CNT : JR_RD, ch, &d);
    if (e->kind == (uint32_t)(count ? JR_CNT : JR_RD)) ctx->event_status = e->event_status, ctx->list_stall_stat = e->stall_stat;
    *v = e->stat; return 1;
}
void spu_jobrec_rd_post(spu_context* ctx, uint32_t ch, int count, uint32_t v)
{
    spu_jobrec_run* r = t_spu_jobrec;
    if (!r || ctx != r->ctx || r->replay || ch == MFC_RdTagStat) return;
    memset(&r->cur, 0, sizeof r->cur); r->cur.kind = count ? JR_CNT : JR_RD; r->cur.cmd = ch; r->cur.stat = v;
    jr_put(r, ctx, NULL, 0, NULL, 0);
}

int  spu_run_with_halt(void (*entry)(spu_context*), spu_context* ctx);
static uint32_t s_rp_link;
static void jr_entry(spu_context* ctx) { ctx->host_depth++; spu_indirect_branch(ctx); spu_drain_call(ctx, s_rp_link); ctx->host_depth--; }
static int jr_replay_one(const uint8_t* q, spu_context* ctx, double* us)
{
    static spu_jobrec_run R; static uint32_t tagc;
    memset(&R, 0, sizeof R); R.replay = 1; R.ctx = ctx; memcpy(&R.h, q, sizeof R.h);
    const uint8_t* c = q + R.h.head_bytes; const uint8_t* ls0 = c + R.h.ctx_bytes;
    memcpy(ctx, c, JR_CTX_A); memcpy((uint8_t*)ctx + JR_CTX_B, c + JR_CTX_A, sizeof(spu_context) - JR_CTX_B);
    ctx->ls = ctx->ls_store; memcpy(ctx->ls, ls0, SPU_LS_SIZE);
    ctx->ch_wait_cv = ctx->ch_wait_lock = NULL; ctx->irq_frame = NULL; tagc = R.h.tagc; ctx->mfc_tagc = &tagc; ctx->mfc_tagc_owner = ctx;
    R.p = ls0 + SPU_LS_SIZE; R.pe = R.p + R.h.ev_bytes;
    const uint8_t* regs = R.pe; const uint8_t* end = regs + 128 * 16;
    s_rp_link = R.h.link; t_spu_jobrec = &R; g_spu_jobrec_on = 1; g_spu_async_task_tls = 1;
    if (g_spu_jobrec_mem) jr_mem_fill(R.p, R.pe);
    { static int first = 1; if (first) { first = 0; const char* e = getenv("SPU_JOBREPLAY_LOOSE"); if (e && *e) s_loose = fopen(e, "wb"); } s_loose_job++; s_loose_beg = R.p; memset(s_loose_at, 0, sizeof s_loose_at); }
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    if (s_prof_run) s_prof_run = 2;
    const int halted = spu_run_with_halt(jr_entry, ctx);
    if (s_prof_run) s_prof_run = 1;
    QueryPerformanceCounter(&b); *us += (double)(b.QuadPart - a.QuadPart) * 1e6 / (double)f.QuadPart;
    t_spu_jobrec = NULL;
    if (halted && !R.bad && R.h.how == 0) { R.bad++; fprintf(stderr, "[JOBREPLAY]   halted at pc %05X\n", (unsigned)ctx->pc); }
    if (s_loose) return R.bad != 0;
    if (g_spu_jobrec_mem && !R.bad) jr_skip(&R, 0);
    if (!R.bad) jr_skip_irq(&R, 0, 0);
    if (!R.bad && R.p != R.pe) { R.bad++; fprintf(stderr, "[JOBREPLAY]   ended after %d of %u events\n", R.i, R.h.n_ev); }
    const char* nols = getenv("SPU_JOBREPLAY_LS");   /* 0: a rewrite may leave other scratch data behind; 2: compare all but the dead stack */
    const uint32_t sp = ctx->gpr[1]._u32[0] & SPU_LS_MASK, dead = nols && *nols == '2' ? (sp > 0x2000 ? sp - 0x2000 : 0) : sp;
    if (!R.bad && R.h.how == 0 && !(nols && *nols == '0')) {   /* the final local store: the start plus the changed lines */
        static uint8_t ref[SPU_LS_SIZE]; memcpy(ref, ls0, SPU_LS_SIZE);
        for (uint32_t i = 0; i < R.h.end_n; i++) { uint32_t ad; memcpy(&ad, end + i * 132, 4); memcpy(ref + (ad & SPU_LS_MASK), end + i * 132 + 4, 128); }
        for (uint32_t x = 0; x < SPU_LS_SIZE; x += 16) if (!(x >= dead && x < sp) && memcmp(ref + x, ctx->ls + x, 16)) {
            static int shown; if (shown < 40) { shown++; char t[80]; int n = 0; for (int k = 0; k < 16; k++) n += snprintf(t + n, sizeof t - (size_t)n, "%02X", ref[x + k]); n += snprintf(t + n, sizeof t - (size_t)n, " / "); for (int k = 0; k < 16; k++) n += snprintf(t + n, sizeof t - (size_t)n, "%02X", ctx->ls[x + k]);
                fprintf(stderr, "[JOBREPLAY]   final local store differs at %05X: recorded / now %s\n", x, t); }
            if (R.bad++ > 6) break; }
        if (memcmp(regs + 80 * 16, &ctx->gpr[80], 48 * 16) || memcmp(regs + 16, &ctx->gpr[1], 16)) { fprintf(stderr, "[JOBREPLAY]   saved registers differ\n"); R.bad++; }
    }
    return R.bad != 0;
}
static int jr_sim_main(const char* a)
{
    static char buf[2048]; snprintf(buf, sizeof buf, "%s", a);
    char* tk[40]; int nt = 0; for (char* t = strtok(buf, ";"); t && nt < 40; t = strtok(NULL, ";")) tk[nt++] = t;
    if (nt < 4) return 2;
    FILE* f = fopen(tk[0], "rb"); if (!f) { fprintf(stderr, "[JOBSIM] cannot open %s\n", tk[0]); return 2; }
    const uint32_t st = (uint32_t)strtoul(tk[1], NULL, 16); const int blocks = atoi(tk[2]); FILE* o = fopen(tk[3], "wb");
    const char* hz = getenv("SIM_HZ"); const double step = 6.283185307179586 * (hz ? atof(hz) : 90.0) / 48000.0;
    static spu_jobrec_run R; static uint32_t tagc; spu_context* ctx = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    static uint8_t c[JR_CTX_A + sizeof(spu_context) - JR_CTX_B], ls0[SPU_LS_SIZE], state[0x1600]; jr_head h; int found = 0;
    s_sim = (uint8_t*)calloc(1, SIM_LEN);
    while (!found && fread(&h, sizeof h, 1, f) == 1 && h.magic == 0x31524A53u && h.ctx_bytes == sizeof c) {
        if (fread(c, 1, sizeof c, f) != sizeof c || fread(ls0, 1, SPU_LS_SIZE, f) != SPU_LS_SIZE) break;
        uint32_t w; memcpy(&w, ls0 + 0x20004, 4);
        if (h.module == 206 && __builtin_bswap32(w) == st) { found = 1; break; }
        _fseeki64(f, (long long)h.ev_bytes + 2048 + (long long)h.end_n * 132, SEEK_CUR); }
    fclose(f); if (!found || !o) { fprintf(stderr, "[JOBSIM] no such job\n"); return 2; }
    memcpy(state, ls0 + 0x20000, sizeof state);
    for (int i = 4; i < nt; i++) { char* e = strchr(tk[i], '='); const uint32_t at = (uint32_t)strtoul(tk[i], NULL, 16); if (e && at + 4 <= sizeof state) { float v = (float)atof(e + 1); uint32_t w; memcpy(&w, &v, 4); w = __builtin_bswap32(w); memcpy(state + at, &w, 4); } }
    uint32_t send, bus; memcpy(&send, state + 0x2C, 4); memcpy(&bus, state + 0x34, 4); send = __builtin_bswap32(send) - SIM_LO; bus = __builtin_bswap32(bus) - SIM_LO;   /* takes the send, adds to the six speaker buses */
    int n = 0; long long t = 0;
    for (; n < blocks; n++) {
        for (int i = 0; i < 256; i++, t++) { float v = (float)(0.3 * sin(step * (double)t)); uint32_t w; memcpy(&w, &v, 4); w = __builtin_bswap32(w); memcpy(s_sim + send + i * 4, &w, 4); }
        memset(s_sim + bus, 0, 0x1800);
        memset(&R, 0, sizeof R); R.replay = R.sim = 1; R.ctx = ctx; R.h = h;
        memcpy(ctx, c, JR_CTX_A); memcpy((uint8_t*)ctx + JR_CTX_B, c + JR_CTX_A, sizeof(spu_context) - JR_CTX_B);
        ctx->ls = ctx->ls_store; memcpy(ctx->ls, ls0, SPU_LS_SIZE); memcpy(ctx->ls + 0x20000, state, sizeof state);
        ctx->ch_wait_cv = ctx->ch_wait_lock = NULL; ctx->irq_frame = NULL; tagc = h.tagc; ctx->mfc_tagc = &tagc; ctx->mfc_tagc_owner = ctx;
        s_rp_link = h.link; t_spu_jobrec = &R; g_spu_jobrec_on = 1; g_spu_async_task_tls = 1;
        const int halted = spu_run_with_halt(jr_entry, ctx); t_spu_jobrec = NULL;
        if (halted || R.bad) { fprintf(stderr, "[JOBSIM] stopped in block %d (halted %d) pc %05X\n", n, halted, (unsigned)ctx->pc); break; }
        memcpy(state, s_sim + (st - SIM_LO), sizeof state);
        fwrite(s_sim + bus, 1, 0x1800, o); fwrite(state, 1, sizeof state, o); }
    fclose(o); fprintf(stderr, "[JOBSIM] %d of %d blocks\n", n, blocks); fflush(stderr);
    return n == blocks ? 1 : 2;
}

/* SPU_JOBSIM204=<recording>;<state address, hex>;<blocks>;<out>;<pitch>[;<pitch> ...]: the sound player (module 204): one voice
 * from its first recorded block on, block after block at each pitch, the sound data looped as recorded. Out per block: the
 * state after it (0x200 bytes), the voice's 256 samples (big-endian floats). */
static int jr_sim204(const char* a)
{
    static char buf[4096]; snprintf(buf, sizeof buf, "%s", a);
    char* tk[200]; int nt = 0; for (char* t = strtok(buf, ";"); t && nt < 200; t = strtok(NULL, ";")) tk[nt++] = t;
    if (nt < 5) return 2;
    FILE* f = fopen(tk[0], "rb"); FILE* o = fopen(tk[3], "wb"); if (!f || !o) return 2;
    const uint32_t st = (uint32_t)strtoul(tk[1], NULL, 16); const int blocks = atoi(tk[2]);
    static spu_jobrec_run R; static uint32_t tagc; spu_context* ctx = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    static uint8_t c[JR_CTX_A + sizeof(spu_context) - JR_CTX_B], ls0[SPU_LS_SIZE], ls1[SPU_LS_SIZE], tmp[sizeof c], state[0x200]; jr_head h, h0; int found = 0;
    uint8_t* mem = (uint8_t*)calloc(1, SIM_LEN); uint8_t* set = (uint8_t*)calloc(1, SIM_LEN >> 4); s_sim = (uint8_t*)malloc(SIM_LEN);
    while (fread(&h, sizeof h, 1, f) == 1 && h.magic == 0x31524A53u && h.ctx_bytes == sizeof c) {
        if (fread(tmp, 1, sizeof c, f) != sizeof c || fread(ls1, 1, SPU_LS_SIZE, f) != SPU_LS_SIZE) break;
        uint32_t w; memcpy(&w, ls1 + 0x1D004, 4); uint8_t* ev = (uint8_t*)malloc(h.ev_bytes + 16); if (fread(ev, 1, h.ev_bytes, f) != h.ev_bytes) break;
        if (h.module == 204 && __builtin_bswap32(w) == st) {
            if (!found) { found = 1; h0 = h; memcpy(c, tmp, sizeof c); memcpy(ls0, ls1, sizeof ls0); }
            for (uint8_t* q = ev; q < ev + h.ev_bytes; q += (sizeof(jr_ev) + ((jr_ev*)q)->n + 15) & ~(size_t)15) { const jr_ev* e = (const jr_ev*)q;
                if (e->kind == JR_GET && e->ea >= SIM_LO && e->ea + e->n <= SIM_LO + SIM_LEN) for (uint32_t x = 0; x + 16 <= e->n; x += 16) { const uint32_t k = e->ea - SIM_LO + x; if (!set[k >> 4]) { set[k >> 4] = 1; memcpy(mem + k, q + sizeof(jr_ev) + x, 16); } } } }
        free(ev); _fseeki64(f, 2048 + (long long)h.end_n * 132, SEEK_CUR); }
    fclose(f); if (!found) { fprintf(stderr, "[JOBSIM] no such voice\n"); return 2; }
    int bad = 0;
    for (int i = 4; i < nt; i++) {
        memcpy(s_sim, mem, SIM_LEN); memcpy(state, ls0 + 0x1D000, sizeof state); float p = (float)atof(tk[i]); uint32_t w; memcpy(&w, &p, 4); w = __builtin_bswap32(w); uint32_t out; memcpy(&out, ls0 + 0x1C81C, 4); out = __builtin_bswap32(out) - SIM_LO;
        int n = 0; float t0; { uint32_t v; memcpy(&v, ls0 + 0x1C80C, 4); v = __builtin_bswap32(v); memcpy(&t0, &v, 4); }
        for (; n < blocks; n++) {
            memset(s_sim + out, 0, 0x400); memset(&R, 0, sizeof R); R.replay = R.sim = 1; R.ctx = ctx; R.h = h0;
            memcpy(ctx, c, JR_CTX_A); memcpy((uint8_t*)ctx + JR_CTX_B, c + JR_CTX_A, sizeof(spu_context) - JR_CTX_B);
            ctx->ls = ctx->ls_store; memcpy(ctx->ls, ls0, SPU_LS_SIZE); memcpy(ctx->ls + 0x1D000, state, sizeof state); memcpy(ctx->ls + 0x1C844, &w, 4); memcpy(ctx->ls + 0x1D078, &w, 4);
            { const float t = t0 + (float)n * 1e-6f; uint32_t v; memcpy(&v, &t, 4); v = __builtin_bswap32(v); memcpy(ctx->ls + 0x1C80C, &v, 4); }
            ctx->ch_wait_cv = ctx->ch_wait_lock = NULL; ctx->irq_frame = NULL; tagc = h0.tagc; ctx->mfc_tagc = &tagc; ctx->mfc_tagc_owner = ctx;
            s_rp_link = h0.link; t_spu_jobrec = &R; g_spu_jobrec_on = 1; g_spu_async_task_tls = 1;
            const int halted = spu_run_with_halt(jr_entry, ctx); t_spu_jobrec = NULL;
            if (halted || R.bad) { fprintf(stderr, "[JOBSIM] pitch %s stopped in block %d (halted %d) pc %05X\n", tk[i], n, halted, (unsigned)ctx->pc); bad++; break; }
            memcpy(state, s_sim + (st - SIM_LO), sizeof state); fwrite(state, 1, sizeof state, o); fwrite(s_sim + out, 1, 0x400, o); }
        for (; n < blocks; n++) { static uint8_t z[0x600]; fwrite(z, 1, sizeof z, o); } }
    fclose(o); fprintf(stderr, "[JOBSIM] %d pitches, %d stopped\n", nt - 4, bad); fflush(stderr); return bad ? 2 : 1;
}

/* SPU_JOBSIM203=<full.sjr>;<job>;<blocks>;<out>;<patches>[;<patches> ...]: the sampler for .xvag music (module 203, up to four
 * voices per job): the recorded job run block after block, guest memory from the fetches of the whole recording, once per
 * patch set ("lsa=hex word,lsa=hex word,.." applied at every block; "m<ea>+<size>=0" clears guest memory; "-" = none).
 * Out per block: the four voice states (4 x 0x380), then the eight buses (8 x 0x400) as the job adds to silence. */
static int jr_sim203(const char* a)
{
    static char buf[16384]; snprintf(buf, sizeof buf, "%s", a);
    char* tk[64]; int nt = 0; for (char* t = strtok(buf, ";"); t && nt < 64; t = strtok(NULL, ";")) tk[nt++] = t;
    if (nt < 5) return 2;
    FILE* f = fopen(tk[0], "rb"); FILE* o = fopen(tk[3], "wb"); if (!f || !o) return 2;
    const int want = atoi(tk[1]), blocks = atoi(tk[2]);
    static const uint32_t VS[4] = { 0x18800, 0x18B80, 0x18F00, 0x19280 };
    static spu_jobrec_run R; static uint32_t tagc; spu_context* ctx = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    static uint8_t c[JR_CTX_A + sizeof(spu_context) - JR_CTX_B], ls0[SPU_LS_SIZE], tmp[sizeof c + SPU_LS_SIZE], state[4][0x380]; jr_head h, h0; int found = 0, k = 0;
    uint8_t* mem = (uint8_t*)calloc(1, SIM_LEN); uint8_t* set = (uint8_t*)calloc(1, SIM_LEN >> 4); s_sim = (uint8_t*)malloc(SIM_LEN); uint32_t bus[16]; int nb = 0;
    for (; fread(&h, sizeof h, 1, f) == 1 && h.magic == 0x31524A53u && h.ctx_bytes == sizeof c; k++) {
        if (fread(tmp, 1, sizeof tmp, f) != sizeof tmp) break;
        uint8_t* ev = (uint8_t*)malloc(h.ev_bytes + 16); if (fread(ev, 1, h.ev_bytes, f) != h.ev_bytes) break;
        if (k == want) { found = 1; h0 = h; memcpy(c, tmp, sizeof c); memcpy(ls0, tmp + sizeof c, sizeof ls0); }
        for (uint8_t* q = ev; q < ev + h.ev_bytes; q += (sizeof(jr_ev) + ((jr_ev*)q)->n + 15) & ~(size_t)15) { const jr_ev* e = (const jr_ev*)q;
            if (k == want && e->kind == JR_PUT && e->size == 0x400 && nb < 16) bus[nb++] = e->ea;
            if (e->kind == JR_GET && e->size < 0x400 && e->ea >= SIM_LO && e->ea + e->n <= SIM_LO + SIM_LEN) for (uint32_t x = 0; x + 16 <= e->n; x += 16) { const uint32_t m = e->ea - SIM_LO + x; if (!set[m >> 4]) { set[m >> 4] = 1; memcpy(mem + m, q + sizeof(jr_ev) + x, 16); } } }
        free(ev); _fseeki64(f, 2048 + (long long)h.end_n * 132, SEEK_CUR); }
    fclose(f); if (!found) { fprintf(stderr, "[JOBSIM] no such job\n"); return 2; }
    int bad = 0;
    for (int i = 4; i < nt; i++) {
        memcpy(s_sim, mem, SIM_LEN); for (int v = 0; v < 4; v++) memcpy(state[v], ls0 + VS[v], 0x380);
        int n = 0;
        for (; n < blocks; n++) {
            for (int b = 0; b < nb; b++) memset(s_sim + bus[b] - SIM_LO, 0, 0x400);
            memset(&R, 0, sizeof R); R.replay = 1; R.sim = 2; R.ctx = ctx; R.h = h0;
            memcpy(ctx, c, JR_CTX_A); memcpy((uint8_t*)ctx + JR_CTX_B, c + JR_CTX_A, sizeof(spu_context) - JR_CTX_B);
            ctx->ls = ctx->ls_store; memcpy(ctx->ls, ls0, SPU_LS_SIZE); for (int v = 0; v < 4; v++) memcpy(ctx->ls + VS[v], state[v], 0x380);
            for (char* q = tk[i]; q && *q && *q != '-'; ) { char* e = NULL;
                if (*q == 'm') { const uint32_t ea = (uint32_t)strtoul(q + 1, &e, 16), sz = (uint32_t)strtoul(e + 1, &e, 16); if (ea >= SIM_LO && ea + sz <= SIM_LO + SIM_LEN) memset(s_sim + ea - SIM_LO, 0, sz); }
                else { int once = *q == '!'; const uint32_t at = (uint32_t)strtoul(q + once, &e, 16) & SPU_LS_MASK; uint32_t w = __builtin_bswap32((uint32_t)strtoul(e + 1, &e, 16)); if (!once || !n) memcpy(ctx->ls + at, &w, 4); }
                q = strchr(q, ','); if (q) q++; }
            ctx->ch_wait_cv = ctx->ch_wait_lock = NULL; ctx->irq_frame = NULL; tagc = h0.tagc; ctx->mfc_tagc = &tagc; ctx->mfc_tagc_owner = ctx;
            s_rp_link = h0.link; t_spu_jobrec = &R; g_spu_jobrec_on = 1; g_spu_async_task_tls = 1;
            const int halted = spu_run_with_halt(jr_entry, ctx); t_spu_jobrec = NULL;
            if (R.bad || (halted && R.sim_n != 0xFFFFFFFFu)) { fprintf(stderr, "[JOBSIM] set %d stopped in block %d (halted %d) pc %05X\n", i - 4, n, halted, (unsigned)ctx->pc); bad++; break; }
            for (int v = 0; v < 4; v++) { uint32_t ea; memcpy(&ea, state[v] + 4, 4); ea = __builtin_bswap32(ea); memcpy(state[v], s_sim + ea - SIM_LO, 0x380); }
            fwrite(state, 1, sizeof state, o); for (int b = 0; b < 8; b++) fwrite(s_sim + bus[b] - SIM_LO, 1, 0x400, o); }
        for (; n < blocks; n++) { static uint8_t z[4 * 0x380 + 0x2000]; fwrite(z, 1, sizeof z, o); } }
    fclose(o); fprintf(stderr, "[JOBSIM] %d sets, %d stopped, %d buses\n", nt - 4, bad, nb); fflush(stderr); return bad ? 2 : 1;
}

/* SPU_JOBREPLAY_PROF=<file>: samples where the replay thread is, writes `<exe offset> <samples>` lines */
static HANDLE s_prof_thr; static uint32_t* s_prof_hit; static uint32_t s_prof_size;
static DWORD WINAPI jr_prof_thread(LPVOID a)
{
    (void)a; const uintptr_t base = (uintptr_t)GetModuleHandleW(NULL); uint64_t x = __rdtsc() | 1;
    while (s_prof_run) {
        CONTEXT c; c.ContextFlags = CONTEXT_CONTROL;
        if (s_prof_run == 2 && SuspendThread(s_prof_thr) != (DWORD)-1) {
            if (GetThreadContext(s_prof_thr, &c) && c.Rip - base < s_prof_size) s_prof_hit[c.Rip - base]++;
            ResumeThread(s_prof_thr); }
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        const uint64_t e = __rdtsc() + 40000 + (x & 0xFFFF); while (__rdtsc() < e) _mm_pause();
    }
    return 0;
}
static void jr_prof_start(void)
{
    const IMAGE_DOS_HEADER* d = (const IMAGE_DOS_HEADER*)GetModuleHandleW(NULL);
    s_prof_size = ((const IMAGE_NT_HEADERS*)((const uint8_t*)d + d->e_lfanew))->OptionalHeader.SizeOfImage;
    s_prof_hit = (uint32_t*)calloc(s_prof_size, 4);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_prof_thr, 0, FALSE, DUPLICATE_SAME_ACCESS);
    s_prof_run = 1; CloseHandle(CreateThread(NULL, 0, jr_prof_thread, NULL, 0, NULL));
}
static void jr_prof_stop(const char* fn)
{
    s_prof_run = 0; Sleep(50); FILE* f = fopen(fn, "w"); if (!f) return;
    for (uint32_t i = 0; i < s_prof_size; i++) if (s_prof_hit[i]) fprintf(f, "%x %u\n", i, s_prof_hit[i]);
    fclose(f);
}
int (*g_spu_pmsim)(const char* a);   /* SPU_PMSIM: the job dispatcher's offline test (spu/pm_wwsjob/pm_sim.h sets it) */
int ps3_jobrec_replay_main(void)
{
    { const char* m = getenv("SPU_PMSIM"); if (m && *m) return g_spu_pmsim ? 1 + g_spu_pmsim(m) : 2; }
    { const char* m = getenv("SPU_JOBSIM203"); if (m && *m) return jr_sim203(m); }
    { const char* m = getenv("SPU_JOBSIM204"); if (m && *m) return jr_sim204(m); }
    { const char* m = getenv("SPU_JOBSIM"); if (m && *m) return jr_sim_main(m); }
    const char* e = getenv("SPU_JOBREPLAY"); if (!e || !*e) return 0;
    { const char* m = getenv("SPU_JOBREPLAY_MEM"); g_spu_jobrec_mem = m ? atoi(m) : 0; }
    const char* prof = getenv("SPU_JOBREPLAY_PROF"); if (prof && *prof) jr_prof_start();
    const char* lp = getenv("SPU_JOBREPLAY_LOOPS"); const int loops = lp && atoi(lp) > 0 ? atoi(lp) : 1;   /* times over every file; the fastest counts */
    int bad_all = 0; char list[4096]; snprintf(list, sizeof list, "%s", e);
    spu_context* ctx = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    for (char* fn = strtok(list, ";"); fn; fn = strtok(NULL, ";")) {
        FILE* f = fopen(fn, "rb"); if (!f) { fprintf(stderr, "[JOBREPLAY] cannot open %s\n", fn); bad_all++; continue; }
        _fseeki64(f, 0, SEEK_END); const long long n = _ftelli64(f); _fseeki64(f, 0, SEEK_SET);
        uint8_t* b = (uint8_t*)_aligned_malloc((size_t)n + 64, 64); if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); bad_all++; continue; }
        fclose(f);
        int jobs = 0, bad = 0, open = 0; double us = 0, us_min = 1e30; unsigned long long evs = 0;
        uint8_t* one = NULL; size_t cap = 0;
        for (int lo = 0; lo < loops && !bad; lo++) { jobs = 0; open = 0; us = 0; evs = 0;
        for (long long o = 0; o + (long long)sizeof(jr_head) <= n; ) {
            jr_head h; memcpy(&h, b + o, sizeof h);
            if (h.magic != 0x31524A53u || h.ctx_bytes != sizeof(spu_context) - SPU_LS_SIZE) { fprintf(stderr, "[JOBREPLAY] %s: not a recording of this build at %lld\n", fn, o); bad++; break; }
            const size_t sz = (size_t)h.head_bytes + h.ctx_bytes + SPU_LS_SIZE + h.ev_bytes + 2048 + (size_t)h.end_n * 132;
            if (o + (long long)sz > n) break;
            if (sz > cap) { _aligned_free(one); cap = sz * 2; one = (uint8_t*)_aligned_malloc(cap, 64); }   /* aligned events */
            memcpy(one, b + o, sz); o += (long long)sz; jobs++; evs += h.n_ev; open += h.how != 0;
            if (jr_replay_one(one, ctx, &us)) { if (bad < 12) fprintf(stderr, "[JOBREPLAY]   ^ job %d of %s (module %u, w%u, entry %05X, ended %u)\n", jobs - 1, fn, h.module, h.wid, h.entry, h.how); bad++; }
        }
        if (us < us_min) us_min = us; }
        us = us_min;
        _aligned_free(one); _aligned_free(b);
        fprintf(stderr, "[JOBREPLAY] %s: %d jobs, %d differ, %d left without returning, %.1f us and %.1f events per job\n", fn, jobs, bad, open, jobs ? us / jobs : 0, jobs ? (double)evs / jobs : 0);
        bad_all += bad;
    }
    if (prof && *prof) jr_prof_stop(prof);
    fflush(stderr);
    return 1 + bad_all;
}

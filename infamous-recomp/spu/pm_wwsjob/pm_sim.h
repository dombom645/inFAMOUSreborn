/* local: offline test of the handwritten job dispatcher (pm_main.h) against the translated one, no game needed.
 *
 *   SPU_PMSIM="<pm image file>;<first seed>;<seeds>[;time]"
 *
 * Each seed builds a random job chain in guest memory -- a few job types with their own buffer layouts, code kept from
 * job to job, inputs plain, through DMA lists, kept and shared, outputs stored by the dispatcher or by the job, buffers
 * loaded late, syncs, jumps to other lists, completion counters -- and runs it through the real policy-module runner
 * with a job module written in C. The jobs call the dispatcher's services, check nothing themselves, and make every
 * output depend on every input, so a wrong buffer anywhere ends up in memory. The same chain is run
 *   1. in a plain C model (each job straight on main memory, one after another),
 *   2. by the translated dispatcher,
 *   3. by pm_main.h at the original's pace: its whole state must match 2 at each job start, after 0x17F0, at each job's
 *      end and after each run,
 *   4. by pm_main.h as it is used in the game,
 *   5. (chains whose jobs do not depend on each other) by pm_main.h on four threads at once,
 * and jobs, memory, chain header, counters and ready bytes must come out the same. */
#ifndef PM_SIM_H
#define PM_SIM_H
#include <windows.h>

extern void spu_begin_image(int image_id);
extern void spu_register_function(uint32_t addr, void (*fn)(spu_context*));
extern void spu_overlay_register_sig(const uint8_t sig[16], int image_id);
extern int spu_run_policy_module(void (*entry)(spu_context*), int image_id, const uint8_t* pm_host, uint32_t pm_size, uint64_t wkl_data, uint32_t wid, uint32_t spurs_ea, uint32_t spu_num);
extern void spurs_pm_force_fresh(uint32_t wid);
extern int (*g_spu_pmsim)(const char* a);
extern uint8_t g_vm_page_bitmap[65536 / 8];
extern void pm_wwsjob_spu_func_00002BF0(spu_context*);

#define PS_BASE   0x40000000u
#define PS_LEN    0x01000000u
#define PS_SPURS  (PS_BASE + 0x0000u)
#define PS_CHAIN  (PS_BASE + 0x4000u)
#define PS_SYNC   (PS_BASE + 0x5000u)
#define PS_DEPS   (PS_BASE + 0x6000u)
#define PS_CMDS   (PS_BASE + 0x10000u)
#define PS_DESC   (PS_BASE + 0x20000u)
#define PS_LISTS  (PS_BASE + 0x120000u)
#define PS_CODE   (PS_BASE + 0x200000u)
#define PS_POOL   (PS_BASE + 0x300000u)
#define PS_SLOT   0x10000u
#define PS_SLOTS  ((PS_LEN - 0x300000u) / PS_SLOT)
#define PS_JOBS   192
#define PS_IMG    263

typedef struct { uint8_t set, idx, late, freed; uint32_t f, op, size, ea; } ps_buf;       /* f: the command's 0xF000 bits */
typedef struct { int n, nlate; ps_buf b[24]; uint32_t late[16]; int post_first; uint32_t extra_sets; } ps_job;
typedef struct { int n; struct { uint8_t first, pages, count; } s[8]; int code_set, code_v; } ps_type;
static ps_job s_ps_job[PS_JOBS]; static int s_ps_n, s_ps_nsync, s_ps_ndep;
static uint64_t s_ps_h[6][PS_JOBS]; static long s_ps_ran[6][PS_JOBS];
static int s_ps_pass; static uint32_t s_ps_seed; static volatile long s_ps_done;
static uint8_t *s_ps_start, *s_ps_ref, *s_ps_a; static uint8_t* s_ps_img; static uint32_t s_ps_imgn;
#define PS_PTS 8192
static uint8_t (*s_ps_st)[0x8E0]; static long s_ps_pt, s_ps_ptn, s_ps_statebad;

static uint32_t ps_rs;
static uint32_t ps_r(void) { uint32_t x = ps_rs; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return ps_rs = x; }
static uint32_t ps_n(uint32_t n) { return (uint32_t)(((uint64_t)ps_r() * n) >> 32); }
static void ps_w32(uint8_t* m, uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(m + (ea - PS_BASE), &v, 4); }
static uint32_t ps_r32(const uint8_t* m, uint32_t ea) { uint32_t v; memcpy(&v, m + (ea - PS_BASE), 4); return __builtin_bswap32(v); }
static uint64_t ps_hash(uint64_t h, const uint8_t* p, uint32_t n)
{
    for (; n >= 8; n -= 8, p += 8) { uint64_t v; memcpy(&v, p, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    return h;
}
static void ps_fill(uint8_t* p, uint32_t n, uint64_t h) { for (uint32_t i = 0; i + 8 <= n; i += 8) { h = h * 6364136223846793005ull + 1442695040888963407ull; memcpy(p + i, &h, 8); } }
#define PS_IN(f)   ((f) & 0x8000u)
#define PS_LIST(f) ((f) & 0x4000u)
#define PS_KEEP(f) ((f) & 0x2000u)
#define PS_ST(f)   ((f) & 0x1000u)

static spu_context* s_ps_ctx;
static void ps_dump(void)
{
    const uint8_t* const ls = s_ps_ctx ? s_ps_ctx->ls : 0; if (!ls) return;
    fprintf(stderr, "[PMSIM] pc %05X seed state: load %08X next %08X loading %08X run %08X store %08X last %08X, stall %X/%X ints %d\n", (unsigned)s_ps_ctx->pc, pm_r(ls, 0x12A0), pm_r(ls, 0x12C0), pm_r(ls, 0x12D0), pm_r(ls, 0x12E0), pm_r(ls, 0x12F0), pm_r(ls, 0x1300), s_ps_ctx->list_stall_mask, s_ps_ctx->list_stall_stat, s_ps_ctx->int_enable);
    fprintf(stderr, "[PMSIM]   finished tags %08X, used tags %08X, events %X & %X, last pcs", *(uint32_t*)s_ps_ctx->mfc_tagc, pm_r(ls, PM_TAGS), s_ps_ctx->event_status, s_ps_ctx->event_mask);
    for (int i = 0; i < 40; i++) { fprintf(stderr, " %05X", (unsigned)s_ps_ctx->pc); for (volatile int w = 0; w < 1500 + 37 * i; w++) ; } fprintf(stderr, "\n");
    for (uint32_t p = 0xC00; p < 0xDF0; p += 8) { const uint32_t f = pm_r(ls, p); if (f) fprintf(stderr, "[PMSIM]   %03X type %u set %u idx %u flags %05X size %X op %08X\n", p, (f >> 9) & 7, (f >> 5) & 15, f & 31, f & 0x1F000, f >> 18 << 4, pm_r(ls, p + 4)); if ((f >> 9 & 7) == 5) break; }
    for (uint32_t s = 0; s < 3; s++) { fprintf(stderr, "[PMSIM]   slot %u state %08X %08X %08X %08X sets", s, pm_r(ls, PM_DONE + 32 * s), pm_r(ls, PM_DONE + 32 * s + 4), pm_r(ls, PM_DONE + 32 * s + 8), pm_r(ls, PM_DONE + 32 * s + 12));
        for (uint32_t i = 0; i < 16; i++) if (pm_r(ls, PM_SETS + 64 * s + 4 * i)) fprintf(stderr, " %u:%08X", i, pm_r(ls, PM_SETS + 64 * s + 4 * i));
        fprintf(stderr, "\n[PMSIM]     records"); for (uint32_t i = 0; i < 32; i++) if (pm_r(ls, PM_RECS + 256 * s + 8 * i)) fprintf(stderr, " %u:%08X.%08X", i, pm_r(ls, PM_RECS + 256 * s + 8 * i), pm_r(ls, PM_RECS + 256 * s + 8 * i + 4)); fprintf(stderr, "\n"); }
    for (int k = 0; k < 3; k++) { fprintf(stderr, "[PMSIM]   %s", k == 0 ? "in use  " : k == 1 ? "storing " : "reserved"); for (uint32_t i = 0; i < 32; i += 4) fprintf(stderr, " %08X", pm_r(ls, PM_BUSY + 32 * (uint32_t)k + i)); fprintf(stderr, "\n"); }
}
/* ---- the job module ---- */
static void ps_stub(spu_context* ctx) { ctx->pc = 0x4800; g_spu_trampoline_fn = spu_indirect_branch; }
/* a call of a service, then a transfer of control in the job itself, where a waiting notification comes in */
static void ps_call(spu_context* ctx, uint32_t at)
{
    ctx->gpr[0] = spu_link(0x4800); ctx->pc = at; ctx->host_depth++;
    spu_indirect_branch(ctx); spu_drain_call(ctx, 0x4800);
    ctx->pc = 0x4808; g_spu_trampoline_fn = ps_stub; spu_drain_call(ctx, 0x4800); ctx->host_depth--;
}
static void ps_state(spu_context* ctx, const char* what, long id)
{
    if (s_ps_pass != 1 && s_ps_pass != 2) return;
    if (getenv("SPU_PMSIM_INT")) fprintf(stderr, "[PMSIM] pass %d %s %ld: ints %d events %X & %X, load state %08X, header words %08X %08X\n", s_ps_pass, what, id, ctx->int_enable, ctx->event_status, ctx->event_mask, pm_r(ctx->ls, PM_LOADST), pm_r(ctx->ls, PM_JOB), pm_r(ctx->ls, PM_JOB + 8));
    const long p = s_ps_pt++;
    if (p >= PS_PTS) return;
    if (s_ps_pass == 2) { memcpy(s_ps_st[p], ctx->ls + 0xC00, 0x8E0); s_ps_ptn = s_ps_pt; }
    else {
        static uint8_t* t; if (!t) t = (uint8_t*)calloc(1, 0x1600);
        memcpy(t + 0xC00, s_ps_st[p], 0x8E0);
        if (!pm_same(t, ctx->ls, what, id, s_ps_statebad > 4)) s_ps_statebad++;
    }
}
/* An interrupt's return may throw the host stack away and go on at an address (spu_restart_dispatch), as lifted code
 * can: so the job keeps everything in local store and is a coroutine, entered again at 0x4800 after each call. */
typedef struct { uint32_t id, kind, step, i, n, k, nl, link; uint64_t h; } ps_js;
#define PS_CALL(n_, at_) do { q->step = (n_); ps_call(ctx, (at_)); } while (0); /* fall through */ case (n_):
static void ps_ask(spu_context* ctx, const ps_buf* b, uint32_t want_tag)
{
    ctx->gpr[3] = spu_ila(PM_ARGS); ctx->gpr[4] = spu_make_preferred_u32(b->set); ctx->gpr[5] = spu_make_preferred_u32(b->idx); ctx->gpr[6] = spu_make_preferred_u32(want_tag);
}
static void ps_putbuf(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    for (uint32_t x = 0; x < size; x += 0x4000u) { const uint32_t n = size - x < 0x4000u ? size - x : 0x4000u; pm_dma(ctx, 0x20u, lsa + x, ea + x, n, tag); }
}
static void ps_job_go(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls; ps_js* const q = (ps_js*)(void*)(ls + 0x3E100u);
    const ps_job* const J = &s_ps_job[q->id]; const ps_buf* b;
    const uint32_t late = 0x3E200u, fl = 0x3E300u, la = 0x3E400u;
    switch (q->step) {
    case 0:
        ps_state(ctx, "job start", q->id);
        q->h = 0x1234567u + (uint64_t)q->id * 77777u;
        if (s_ps_pass < 5) q->h = ps_hash(q->h, ls + 0x1330, 16);
        if (q->kind & 1u) {   /* late: buffers asked for by the job itself, before it lets the next one in */
            for (int i = 0; i < J->nlate; i++) pm_w(ls, late + 4 * (uint32_t)i, J->late[i]);
            ctx->gpr[3] = spu_ila(late);
            PS_CALL(1, 0x1700)
            ps_state(ctx, "after 1700", q->id);
        }
        if (!(q->kind & 2u)) { PS_CALL(2, 0x17F0) ps_state(ctx, "after 17F0", q->id); }
        for (q->i = 0; q->i < (uint32_t)J->n; q->i++) if (PS_IN(J->b[q->i].f)) {
            ps_ask(ctx, &J->b[q->i], 0);
            PS_CALL(3, 0x2F30)
            b = &J->b[q->i];
            q->h = ps_hash(q->h, ls + ((ctx->gpr[3]._u32[1] >> 24) << 10), b->size); q->h += ctx->gpr[3]._u32[2];
            q->h = q->h * 31 + (PS_LIST(b->f) ? 0 : ctx->gpr[3]._u32[3]); q->h = q->h * 31 + (ctx->gpr[3]._u32[0] >> 16);
        }
        if (q->kind & 4u) {   /* give input buffers back early: one by one or by a list */
            q->n = 0;
            for (int i = 0; i < J->n; i++) if (J->b[i].freed) { ls[fl + 2 * q->n] = J->b[i].set; ls[fl + 2 * q->n + 1] = J->b[i].idx; q->n++; }
            if (q->n && (q->kind & 8u)) { ctx->gpr[3] = spu_ila(fl); ctx->gpr[4] = spu_make_preferred_u32(q->n); PS_CALL(4, 0x1B08) ; }
            else for (q->i = 0; q->i < q->n; q->i++) { ctx->gpr[4] = spu_make_preferred_u32(ls[fl + 2 * q->i]); ctx->gpr[5] = spu_make_preferred_u32(ls[fl + 2 * q->i + 1]); PS_CALL(5, 0x1AE8) ; }
            ps_state(ctx, "after a buffer went back", q->id);
        }
        q->nl = 0;
        for (q->i = 0; q->i < (uint32_t)J->n; q->i++) {
            b = &J->b[q->i];
            if (b->freed || (PS_IN(b->f) && !PS_ST(b->f))) continue;
            if (PS_ST(b->f)) {
                ps_ask(ctx, b, 0);
                PS_CALL(6, 0x2F30)
                b = &J->b[q->i]; ps_fill(ls + ((ctx->gpr[3]._u32[1] >> 24) << 10), b->size, q->h + (uint64_t)q->i * 0x51ED2701ull);
            } else if (b->ea) {   /* the job stores it itself, the buffer goes back when that is done */
                if (q->kind & 16u) { pm_w4(ls, la + 16 * q->nl, b->set, b->idx, 1, 0); q->nl++; continue; }
                ps_ask(ctx, b, 1);
                PS_CALL(7, 0x2F30)
                b = &J->b[q->i]; const uint32_t p = (ctx->gpr[3]._u32[1] >> 24) << 10;
                ps_fill(ls + p, b->size, q->h + (uint64_t)q->i * 0x51ED2701ull); ps_putbuf(ctx, p, ctx->gpr[3]._u32[2], b->size, ctx->gpr[3]._u32[0] & 31u);
            }
        }
        if (q->nl) {   /* the same through the list service */
            ctx->gpr[3] = spu_ila(la); ctx->gpr[4] = spu_make_preferred_u32(q->nl);
            PS_CALL(8, 0x1770)
            q->k = 0;
            for (int i = 0; i < J->n; i++) { b = &J->b[i];
                if (b->freed || PS_IN(b->f) || PS_ST(b->f) || !b->ea) continue;
                const uint32_t w0 = pm_r(ls, la + 16 * q->k), p = (pm_r(ls, la + 16 * q->k + 4) >> 24) << 10, ea = pm_r(ls, la + 16 * q->k + 8); q->k++;
                ps_fill(ls + p, b->size, q->h + (uint64_t)i * 0x51ED2701ull); ps_putbuf(ctx, p, ea, b->size, w0 & 31u); }
        }
        if (q->kind & 2u) { PS_CALL(9, 0x17F0) ps_state(ctx, "after 17F0", q->id); }
    }
    s_ps_h[s_ps_pass][q->id] = q->h; __atomic_add_fetch(&s_ps_ran[s_ps_pass][q->id], 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_ps_done, 1, __ATOMIC_RELAXED);
    ps_state(ctx, "job end", q->id);
    ctx->gpr[0] = spu_link(q->link); ctx->int_enable = 0;   /* jobs end with "bid": the dispatcher's own code is not made to be interrupted */
    SPU_RET_REG(ctx, 0);
}
static void ps_job_run(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls; ps_js* const q = (ps_js*)(void*)(ls + 0x3E100u);
    const uint32_t par = pm_r(ls, 0x1350), id = pm_r(ls, par);
    if (id >= (uint32_t)s_ps_n) { fprintf(stderr, "[PMSIM] job number %08X at %05X?\n", id, par); spu_pm_exit_to_kernel(ctx); }
    s_ps_ctx = ctx; memset(q, 0, sizeof *q);
    q->id = id; q->kind = pm_r(ls, par + 4); q->link = ctx->gpr[0]._u32[0];
    ps_job_go(ctx);
}
/* the same job straight on main memory */
static void ps_model(uint8_t* m, int id)
{
    const ps_job* const J = &s_ps_job[id]; static uint8_t t[0x40000];
    uint64_t h = 0x1234567u + (uint64_t)id * 77777u;
    { uint8_t a[16]; const uint32_t v[4] = { 0, 8, 0, PS_SPURS }; for (int i = 0; i < 4; i++) { const uint32_t x = __builtin_bswap32(v[i]); memcpy(a + 4 * i, &x, 4); } if (s_ps_pass < 5) h = ps_hash(h, a, 16); }
    for (int i = 0; i < J->n; i++) if (PS_IN(J->b[i].f)) { const ps_buf* const b = &J->b[i];
        if (PS_LIST(b->f)) { uint32_t p = 0, l = b->ea; while (p < b->size) { const uint32_t n = ps_r32(m, l) & 0x7FFFu; memcpy(t + p, m + (ps_r32(m, l + 4) - PS_BASE), n); p += n; l += 8; } }
        else memcpy(t, m + (b->ea - PS_BASE), b->size);
        h = ps_hash(h, t, b->size); h += b->ea; h = h * 31 + (PS_LIST(b->f) ? 0 : b->size); h = h * 31 + (((uint32_t)b->set << 8) | b->idx); }
    for (int i = 0; i < J->n; i++) { const ps_buf* const b = &J->b[i];
        if (b->freed || (PS_IN(b->f) && !PS_ST(b->f)) || !b->ea) continue;
        ps_fill(m + (b->ea - PS_BASE), b->size, h + (uint64_t)i * 0x51ED2701ull); }
    s_ps_h[0][id] = h;
}

/* ---- a random chain ---- */
static ps_type s_ps_type[6]; static int s_ps_types;
static void ps_make_types(int indep)
{
    (void)indep;
    s_ps_types = 1 + (int)ps_n(4);
    for (int t = 0; t < s_ps_types; t++) {
        ps_type* T = &s_ps_type[t]; memset(T, 0, sizeof *T);
        T->n = 2 + (int)ps_n(5); T->code_set = (int)ps_n((uint32_t)T->n); T->code_v = (int)ps_n(3);
        const uint32_t cp = 4 + ps_n(40); uint32_t at = 16 + cp;
        for (int s = 0; s < T->n; s++) {
            if (s == T->code_set) { T->s[s].first = 16; T->s[s].pages = (uint8_t)cp; T->s[s].count = 1; continue; }
            uint32_t count = ps_n(3) ? 1 + ps_n(2) : 1 + ps_n(3), left = 247 - at, share = left / (uint32_t)(T->n - s) / count;
            uint32_t pages = 1 + ps_n(share > 60 ? 60 : share ? share : 1);
            if (at + pages * count > 247) { pages = 1; if (at + count > 247) count = 1; }
            T->s[s].first = (uint8_t)at; T->s[s].pages = (uint8_t)pages; T->s[s].count = (uint8_t)count;
            at += pages * count + (ps_n(4) ? 0 : ps_n(4)); if (at > 246) { T->n = s + 1; if (T->code_set > s) { T->code_set = 0; T->s[0].first = 16; T->s[0].pages = (uint8_t)cp; T->s[0].count = 1; } break; }
        }
    }
}
static uint32_t ps_cmd(uint8_t* m, uint32_t p, uint32_t type, uint32_t set, uint32_t idx, uint32_t f, uint32_t size, uint32_t op)
{
    ps_w32(m, p, (size >> 4) << 18 | f | type << 9 | set << 5 | idx); ps_w32(m, p + 4, op); return p + 8;
}
static uint32_t s_ps_lists;
static void ps_make(uint32_t seed, int indep)
{
    uint8_t* const m = s_ps_start;
    ps_rs = seed * 2654435761u | 1u; for (int i = 0; i < 8; i++) ps_r();
    memset(m, 0, PS_LEN); s_ps_lists = PS_LISTS;
    for (uint32_t i = 0; i < PS_LEN - 0x200000u; i += 4096) ps_fill(m + 0x200000u + i, 4096, ((uint64_t)seed << 32) + i);
    for (uint32_t v = 0; v < 3; v++) for (uint32_t i = 0; i < 16; i += 4) ps_w32(m, PS_CODE + v * PS_SLOT + i, 0x504D5349u + i);
    for (uint32_t v = 0; v < 3; v++) ps_w32(m, PS_CODE + v * PS_SLOT + 16, 0x400u);
    ps_make_types(indep);
    s_ps_n = 8 + (int)ps_n(PS_JOBS - 8); s_ps_nsync = 0; s_ps_ndep = 1 + (int)ps_n(12);
    uint32_t depcnt[16] = { 0 };
    uint32_t cmd = PS_CMDS, base[4], nx = 0, row = 0; base[0] = cmd; int jumps = 0;
    int type = 0; uint32_t next_out = 0;
    const uint32_t slots = PS_SLOTS;
    static uint32_t recent[64]; static uint8_t recset[64]; static uint32_t recsize[64]; int nrec = 0;
    for (int j = 0; j < s_ps_n; j++) {
        ps_job* const J = &s_ps_job[j]; memset(J, 0, sizeof *J);
        if (!ps_n(6)) type = (int)ps_n((uint32_t)s_ps_types);
        const ps_type* const T = &s_ps_type[type];
        uint32_t p = PS_DESC + (uint32_t)j * 0x200u; const uint32_t p0 = p; uint32_t kind = ps_r() & 0x1Eu, used[8] = { 0 }; int recs = 0;
        if (ps_n(3)) kind &= ~2u;
        /* which sets it reserves up front (the code's always) */
        uint32_t have = 0;
        for (int s = 0; s < T->n; s++) if (s == T->code_set || ps_n(8)) { have |= 1u << s; recs += T->s[s].count; p = ps_cmd(m, p, 1, (uint32_t)s, 0, 0, 0, (uint32_t)T->s[s].first << 24 | (uint32_t)T->s[s].pages << 16 | (uint32_t)T->s[s].count << 8); }
        const uint32_t csz = (uint32_t)T->s[T->code_set].pages * 1024u;
        p = ps_cmd(m, p, 2, (uint32_t)T->code_set, 0, 0xA000u, csz, PS_CODE + (uint32_t)T->code_v * PS_SLOT);
        int kept_type = 0; (void)kept_type;
        for (int s = 0; s < T->n; s++) if (s != T->code_set && (have >> s & 1u)) {
            const uint32_t cap = (uint32_t)T->s[s].pages * 1024u;
            const int k = 1 + (int)ps_n(T->s[s].count);
            for (int i = 0; i < k && p < p0 + 0x140u; i++) {
                const int late = i > 0 && !ps_n(2) && J->nlate < 12;
                ps_buf* const b = &J->b[J->n]; memset(b, 0, sizeof *b);
                b->set = (uint8_t)s; b->idx = (uint8_t)used[s]++; b->late = (uint8_t)late;
                uint32_t size = (1 + ps_n(cap / 16)) * 16; if (!ps_n(3)) size = cap;
                const uint32_t w = ps_n(10); uint32_t f, op = 0, csize = size;
                if (w < 4 || w == 9) {   /* input, now and then kept for the next job, or changed and stored */
                    /* What a job list has to respect, as the game's do: data that is written later is not kept as an
                     * input, and an output read again through the set it was written in is stored again by its reader
                     * (which may take the buffer over before it was stored). The lower half is never written. */
                    f = 0x8000u; int rc = !indep && nrec && ps_n(3) ? (int)ps_n((uint32_t)(nrec < 6 ? nrec : 6)) : -1;
                    if (rc >= 0 && recset[rc] == s) { if (late || recsize[rc] > cap) rc = -1; else { f |= 0x3000u; csize = size = recsize[rc]; } }
                    if (rc < 0 && !indep && !ps_n(3)) f |= 0x2000u;
                    b->ea = op = PS_POOL + (rc >= 0 ? recent[rc] : ps_n(slots / 2)) * PS_SLOT;
                    if (rc < 0) { const uint32_t z = (((op / PS_SLOT) * 2654435761u >> 20) + 1) * 16; csize = size = z > cap ? cap : z; }   /* one size per input block: a kept one is handed on with its own */
                    if (size == 0x3FFF0u * 1u) size -= 16;
                    if (w == 9 && rc < 0 && cap >= 1024) {   /* gathered through a DMA list at the end of the buffer */
                        f = 0xC000u; uint32_t n = 0, tot = 0; const uint32_t l = s_ps_lists, gap = ps_n(3), room = cap - 16 * gap;
                        while (n < 14) { uint32_t e = (1 + ps_n(64)) * 16; if (tot + e + ((n + 1) * 8 + 15) / 16 * 16 > room) break;
                            ps_w32(m, l + n * 8, e); ps_w32(m, l + n * 8 + 4, PS_BASE + 0x230000u + ps_n(0xC000u) * 16);   /* data nobody writes: the dispatcher only knows the list's address */ tot += e; n++; }
                        if (n & 1) { n--; tot -= ps_r32(m, l + n * 8); ps_w32(m, l + n * 8, 0); ps_w32(m, l + n * 8 + 4, 0); }
                        if (n) { b->ea = l; op = l | gap; size = tot; csize = n * 8; s_ps_lists += 128; } else { f = 0x8000u; }
                    }
                } else if (w < 7) { f = 0x3000u; b->ea = op = PS_POOL + (slots / 2 + next_out++ % (slots / 2)) * PS_SLOT; }
                else if (w == 7) { f = 0; b->ea = op = PS_POOL + (slots / 2 + next_out++ % (slots / 2)) * PS_SLOT; if (!indep) { f = 0; b->ea = op = 0; } }
                else f = 0;   /* scratch */
                if (late && (f & 0x3000u)) f &= 0x8000u;   /* (outputs are declared up front) */
                if (late && !PS_IN(f)) { f = 0; b->ea = op = 0; }
                if (indep && !PS_IN(f) && op && next_out > slots / 2) { f = 0; b->ea = op = 0; }   /* no two independent jobs write the same block */
                /* one buffer per address and job */
                int dup = 0; for (int x = 0; x < J->n; x++) if (b->ea && J->b[x].ea == b->ea) dup = 1;
                if (dup) { f = 0; b->ea = op = 0; csize = size; }
                b->f = f; b->size = size; b->op = op;
                if ((f & 0x7000u) == 0 && PS_IN(f) && !ps_n(3)) { b->freed = 1; for (int x = 0; x < nrec; x++) if (b->ea == PS_POOL + recent[x] * PS_SLOT) b->freed = 0; }   /* not one it may have taken over unstored */
                if (late) { ps_w32(m, p0 + 0x1F0, 0); J->late[J->nlate++] = (csize >> 4) << 18 | f | 2u << 9 | (uint32_t)s << 5 | b->idx; J->late[J->nlate++] = op; kind |= 1u; }
                else p = ps_cmd(m, p, 2, (uint32_t)s, b->idx, f, csize, op);
                if (PS_ST(f)) { memmove(recent + 1, recent, 63 * 4); memmove(recset + 1, recset, 63); memmove(recsize + 1, recsize, 63 * 4); recsize[0] = b->size; recset[0] = (uint8_t)s; recent[0] = (b->ea - PS_POOL) / PS_SLOT; if (nrec < 63) nrec++; }
                J->n++;
            }
        }
        for (uint32_t n = ps_n(3); n--; ) { const uint32_t d = ps_n((uint32_t)s_ps_ndep); depcnt[d]++; p = ps_cmd(m, p, 4, 0, 0, 0, 0, PS_DEPS + d * 16u); }
        if (J->nlate) { J->late[J->nlate++] = 1u; J->late[J->nlate++] = 0; } else kind &= ~1u;
        p = ps_cmd(m, p, 5, (uint32_t)T->code_set, 0, 0, 0, 0);
        if (p & 8u) p += 8;
        ps_w32(m, p, (uint32_t)j); ps_w32(m, p + 4, kind); p += 16;
        /* the chain's command: size of the header << 16 | 1, its address */
        const uint32_t sz = (p - p0 + 15) & ~15u;
        if (sz > 0x1F0u) { fprintf(stderr, "[PMSIM] header too long\n"); exit(3); }
        ps_w32(m, cmd, ps_n(16) << 28 | sz << 16 | 1u); ps_w32(m, cmd + 4, p0); cmd += 8; nx++;
        if (!ps_n(9)) { ps_w32(m, cmd, 3u); cmd += 8; nx++; }
        if (!ps_n(12) && s_ps_nsync < 200) { const uint32_t y = PS_SYNC + (uint32_t)s_ps_nsync++ * 16u; ps_w32(m, y, ps_n(3) ? 0x00010000u : 0); ps_w32(m, cmd, 2u); ps_w32(m, cmd + 4, y); cmd += 8; nx++; }
        if (jumps < 3 && !ps_n(40)) { ps_w32(m, cmd, 4u); ps_w32(m, cmd + 4, row + 1); cmd = (cmd + 8 + 127) & ~127u; jumps++; row++; base[row] = cmd + 8 * ps_n(16); cmd = base[row]; }
    }
    for (uint32_t r = row + 1; r < 4; r++) base[r] = PS_CMDS + 0xF000u;
    for (int d = 0; d < s_ps_ndep; d++) { const uint32_t e = PS_DEPS + (uint32_t)d * 16u, c = depcnt[d] ? depcnt[d] + (ps_n(3) ? 0 : 1 + ps_n(3)) : 1; ps_w32(m, e, c << 16 | (8u + ps_n(8)) << 8 | (1 + ps_n(6))); }
    ps_w32(m, PS_CHAIN + 8, 0); ps_w32(m, PS_CHAIN + 12, 100 + (uint32_t)jumps);
    for (uint32_t r = 0; r < 4; r++) { ps_w32(m, PS_CHAIN + 0x30 + 4 * r, base[r]); ps_w32(m, PS_CHAIN + 0x40 + 16 * r, 0); for (uint32_t k = 4; k < 16; k += 4) ps_w32(m, PS_CHAIN + 0x40 + 16 * r + k, ~0u); }
    for (uint32_t w = 0; w < 16; w += 4) ps_w32(m, PS_SPURS + w, 0x02020202u);
}

/* ---- running it ---- */
static volatile long s_ps_go, s_ps_stop; static uint64_t s_ps_t0; static uint32_t s_ps_wid;
static int ps_release_sync(void)
{
    for (int i = 0; i < s_ps_nsync; i++) { uint32_t* const w = (uint32_t*)(vm_base + PS_SYNC + (uint32_t)i * 16u);
        if (*w && __atomic_exchange_n(w, 0, __ATOMIC_ACQ_REL)) return 1; }
    return 0;
}
static uint64_t s_ps_ticks; static long s_ps_runs;
static int ps_lane(uint32_t lane)
{
    int idle = 0; long last = s_ps_done;
    while (!s_ps_stop) {
        const uint64_t t = __rdtsc();
        const int r = spu_run_policy_module(pm_wwsjob_spu_func_00002BF0, 1, s_ps_img, s_ps_imgn, PS_CHAIN, s_ps_wid, PS_SPURS, lane);
        if (!lane) { s_ps_ticks += __rdtsc() - t; s_ps_runs++; }
        if (r) { fprintf(stderr, "[PMSIM] run ended with %d\n", r); return 1; }
        if (s_ps_done >= s_ps_n) break;
        if (s_ps_done == last) { if (++idle > 1 && !lane && !ps_release_sync() && idle > 200000) { fprintf(stderr, "[PMSIM] stuck after %ld of %d jobs\n", s_ps_done, s_ps_n); s_ps_stop = 1; return 1; } }
        else { idle = 0; last = s_ps_done; }
    }
    return s_ps_stop;
}
static DWORD WINAPI ps_thread(LPVOID a) { while (!s_ps_go) YieldProcessor(); return (DWORD)ps_lane((uint32_t)(uintptr_t)a); }
static DWORD WINAPI ps_watch(LPVOID a)
{
    (void)a; long last = -1; int same = 0;
    for (;;) { Sleep(1000); const long d = s_ps_runs + s_ps_done; if (d == last && s_ps_go == 1) { if (++same >= 4) { if (s_ps_pass == 1) { fprintf(stderr, "[PMSIM] seed %u: only the ORIGINAL hangs\n", s_ps_seed); fflush(stderr); ExitProcess(5); }
        fprintf(stderr, "[PMSIM] hangs: pass %d, %ld of %d jobs done\n", s_ps_pass, s_ps_done, s_ps_n); ps_dump(); fflush(stderr); ExitProcess(4); } } else same = 0; last = d; }
}
static int ps_pass(int pass, int native, int exact, int threads)
{
    memcpy(vm_base + PS_BASE, s_ps_start, PS_LEN);
    s_ps_pass = pass; s_ps_done = 0; s_ps_stop = 0; s_ps_pt = 0; memset(s_ps_ran[pass], 0, sizeof s_ps_ran[pass]); memset(s_ps_h[pass], 0, sizeof s_ps_h[pass]);
    g_pm_native = native ? -1 : 0; g_spu_irq_native = 0; t_pm_exact = exact;
    spurs_pm_force_fresh(s_ps_wid);
    int bad = 0;
    if (threads <= 1) { s_ps_go = 1; bad = ps_lane(0); }
    else { HANDLE t[8]; for (int i = 0; i < threads; i++) t[i] = CreateThread(NULL, 4u << 20, ps_thread, (LPVOID)(uintptr_t)i, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
        s_ps_go = 1; for (int i = 0; i < threads; i++) { DWORD x; WaitForSingleObject(t[i], INFINITE); GetExitCodeThread(t[i], &x); bad |= (int)x; CloseHandle(t[i]); } }
    s_ps_go = 0; t_pm_exact = 0;
    return bad;
}
static int ps_verify(int pass, const char* name, uint32_t seed, int whole)
{
    int bad = 0;
    for (int j = 0; j < s_ps_n; j++) if (s_ps_ran[pass][j] != 1 || s_ps_h[pass][j] != s_ps_h[0][j]) { if (bad++ < 3) fprintf(stderr, "[PMSIM] seed %u %s: job %d ran %ld time(s), inputs %s\n", seed, name, j, s_ps_ran[pass][j], s_ps_h[pass][j] == s_ps_h[0][j] ? "right" : "WRONG"); }
    const uint8_t* const m = vm_base + PS_BASE; const uint8_t* r = s_ps_ref;
    for (uint32_t i = 0x300000u; i < PS_LEN; i += 16) if (memcmp(m + i, r + i, 16)) { if (bad++ < 5) fprintf(stderr, "[PMSIM] seed %u %s: memory %08X differs (block %u + %X)\n", seed, name, PS_BASE + i, (i - 0x300000u) / PS_SLOT, (i - 0x300000u) % PS_SLOT); i |= PS_SLOT - 16; }
    if (pass == 5 && bad) for (uint32_t i = 0x300000u; i < PS_LEN; i += 16) if (memcmp(m + i, r + i, 16)) {   /* who writes it? */
        fprintf(stderr, "[PMSIM]   block %u is written by jobs", (i - 0x300000u) / PS_SLOT); for (int j = 0; j < s_ps_n; j++) for (int x = 0; x < s_ps_job[j].n; x++) { const ps_buf* const b = &s_ps_job[j].b[x]; if (b->ea == PS_BASE + (i & ~(PS_SLOT - 1)) && !b->freed && (PS_ST(b->f) || !PS_IN(b->f))) fprintf(stderr, " %d", j); }
        fprintf(stderr, "\n"); i |= PS_SLOT - 16; }
    if (whole && s_ps_a) for (uint32_t i = 0; i < 0x7000u; i += 4) if (memcmp(m + i, s_ps_a + i, 4)) { if (bad++ < 9) fprintf(stderr, "[PMSIM] seed %u %s: %08X is %08X, original %08X\n", seed, name, PS_BASE + i, ps_r32(m, PS_BASE + i), ps_r32(s_ps_a, PS_BASE + i)); }
    return bad;
}
static long s_ps_both;
static void ps_show(int j)
{
    if (j < 0) return;
    fprintf(stderr, "[PMSIM]   job %d kind %X:", j, ps_r32(s_ps_start, PS_DESC + (uint32_t)j * 0x200u) );
    for (uint32_t p = 0; p < 0x1F0; p += 8) { const uint32_t f = ps_r32(s_ps_start, PS_DESC + (uint32_t)j * 0x200u + p), op = ps_r32(s_ps_start, PS_DESC + (uint32_t)j * 0x200u + p + 4); const uint32_t t = f >> 9 & 7;
        if (t == 1) fprintf(stderr, " set%u=%08X", f >> 5 & 15, op); else if (t == 2) fprintf(stderr, " buf%u.%u:%05X,%X@%08X", f >> 5 & 15, f & 31, f & 0xF000, f >> 18 << 4, op); else if (t == 5) { p += 8 + ((p + 8) & 8); fprintf(stderr, " par %X", ps_r32(s_ps_start, PS_DESC + (uint32_t)j * 0x200u + p + 4)); break; } }
    for (int i = 0; i < s_ps_job[j].nlate; i += 2) fprintf(stderr, " late %08X %08X", s_ps_job[j].late[i], s_ps_job[j].late[i + 1]);
    for (int i = 0; i < s_ps_job[j].n; i++) if (s_ps_job[j].b[i].freed) fprintf(stderr, " freed %u.%u", s_ps_job[j].b[i].set, s_ps_job[j].b[i].idx);
    fprintf(stderr, "\n");
}
static int ps_main(const char* a)
{
    static char buf[512]; snprintf(buf, sizeof buf, "%s", a);
    char* tk[4] = { 0 }; int nt = 0; for (char* t = strtok(buf, ";"); t && nt < 4; t = strtok(NULL, ";")) tk[nt++] = t;
    if (nt < 3) return 2;
    FILE* f = fopen(tk[0], "rb"); if (!f) { fprintf(stderr, "[PMSIM] no %s\n", tk[0]); return 2; }
    s_ps_img = (uint8_t*)malloc(0x4000); s_ps_imgn = (uint32_t)fread(s_ps_img, 1, 0x4000, f); fclose(f);
    if (!VirtualAlloc(vm_base + PS_BASE, PS_LEN, MEM_COMMIT, PAGE_READWRITE)) return 2;
    for (uint32_t pg = PS_BASE >> 16; pg < (PS_BASE + PS_LEN) >> 16; pg++) g_vm_page_bitmap[pg >> 3] |= (uint8_t)(1u << (pg & 7));
    s_ps_start = (uint8_t*)malloc(PS_LEN); s_ps_ref = (uint8_t*)malloc(PS_LEN); s_ps_a = (uint8_t*)calloc(1, 0x7000); s_ps_st = malloc(PS_PTS * sizeof *s_ps_st);
    { uint8_t sig[16]; for (uint32_t i = 0; i < 16; i += 4) { const uint32_t v = __builtin_bswap32(0x504D5349u + i); memcpy(sig + i, &v, 4); }
      spu_begin_image(PS_IMG); spu_register_function(0x4400u, ps_job_run); spu_register_function(0x4808u, ps_stub); spu_register_function(0x4800u, ps_job_go); spu_begin_image(0); spu_overlay_register_sig(sig, PS_IMG); }
    CloseHandle(CreateThread(NULL, 0, ps_watch, NULL, 0, NULL));
    const uint32_t s0 = (uint32_t)strtoul(tk[1], 0, 0), ns = (uint32_t)strtoul(tk[2], 0, 0); const int timing = nt > 3 && !strcmp(tk[3], "time");
    int bad = 0; long jobs = 0, states = 0; uint64_t tk_o = 0, tk_n = 0; long ro = 0, rn = 0;
    for (uint32_t s = s0; s < s0 + ns && bad < 40; s++) {
        const int indep = (int)(s % 4 == 3);
        ps_make(s, indep);
        s_ps_wid = s % 3 == 0 ? 0 : 5;
        memcpy(s_ps_ref, s_ps_start, PS_LEN);
        s_ps_pass = 1; for (int j = 0; j < s_ps_n; j++) ps_model(s_ps_ref, j);
        int b = 0;
        memset(s_ps_a, 0, 0x7000); s_ps_ticks = 0; s_ps_runs = 0;
        b += ps_pass(3, 1, 0, 1); b += ps_verify(3, "handwritten", s, 0); tk_n += s_ps_ticks; rn += s_ps_runs; memcpy(s_ps_a, vm_base + PS_BASE, 0x7000);
        b += ps_pass(2, 1, 1, 1); b += ps_verify(2, "handwritten, original's pace", s, 1);
        const long pts = s_ps_pt;
        if (indep) {   /* four lanes: which one takes what is open, so only jobs, memory and counters */
            s_ps_pass = 5; memcpy(s_ps_ref, s_ps_start, PS_LEN); for (int j = 0; j < s_ps_n; j++) ps_model(s_ps_ref, j);
            b += ps_pass(5, 1, 0, 4); b += ps_verify(5, "handwritten on 4 threads", s, 0);
            for (uint32_t i = 0x6000u; i < 0x7000u; i += 4) if (memcmp(vm_base + PS_BASE + i, s_ps_a + i, 4)) { fprintf(stderr, "[PMSIM] seed %u, 4 threads: counter %08X differs\n", s, PS_BASE + i); b++; }
            s_ps_pass = 1; memcpy(s_ps_ref, s_ps_start, PS_LEN); for (int j = 0; j < s_ps_n; j++) ps_model(s_ps_ref, j);
        }
        if (!b || getenv("SPU_PMSIM_ALL")) {   /* the original last: it can hang where the notifications of two transfers meet */
            s_ps_statebad = 0; s_ps_ticks = 0; s_ps_runs = 0; s_ps_seed = s;
            b += ps_pass(1, 0, 0, 1); b += ps_verify(1, "original", s, 1); tk_o += s_ps_ticks; ro += s_ps_runs; states += s_ps_pt;
            { int same = 1; for (int j = 0; j < s_ps_n; j++) same &= s_ps_h[1][j] == s_ps_h[3][j]; int n1 = 0; for (int j = 0; j < s_ps_n; j++) n1 += s_ps_h[1][j] != s_ps_h[0][j];
              if (n1) { s_ps_both++; fprintf(stderr, "[PMSIM] seed %u: %d jobs of the ORIGINAL see other data than in the model; handwritten %s\n", s, n1, same ? "the same" : "differs from the original");
                  for (int j = 0, k = 0; j < s_ps_n && k < 1; j++) if (s_ps_h[1][j] != s_ps_h[0][j]) { k++; ps_show(j - 2); ps_show(j - 1); ps_show(j); } } }
            if (s_ps_statebad || s_ps_pt != pts) { fprintf(stderr, "[PMSIM] seed %u: %ld of %ld states differ (%ld states)\n", s, s_ps_statebad, pts, s_ps_pt); b++; }
        }
        jobs += s_ps_n; bad += b != 0;
        if (b) fprintf(stderr, "[PMSIM] seed %u: NOT the same (%d jobs, workload %u)\n", s, s_ps_n, s_ps_wid);
    }
    (void)timing;
    fprintf(stderr, "[PMSIM] %u chains, %ld jobs, %ld states compared: %d chains differ. Ticks per job, job code included: original %.0f (%ld runs), handwritten %.0f (%ld runs)\n",
            ns, jobs, states, bad, jobs ? (double)tk_o / (double)jobs : 0, ro, jobs ? (double)tk_n / (double)jobs : 0, rn);
    fflush(stderr);
    return bad != 0;
}
__attribute__((constructor)) static void ps_ctor(void) { g_spu_pmsim = ps_main; }
#endif

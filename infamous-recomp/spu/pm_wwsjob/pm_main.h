/* local (2026-12-24): the WWS job dispatcher by hand -- a whole policy-module run (LS 0x2BF0: claim a job, load it, run
 * it, store and complete it, until the chain is empty) and the services the jobs call while they run.
 *
 * Why: the translated dispatcher cost ~5.9 ms of CPU per frame spread over ~120 small functions, plus ~2.5 ms in the
 * runtime for its transfers of control (register file reloads, indirect branches, interrupt frames). This is a plain
 * C version of the same algorithm on the same local-store data, so the translated code (rare services, resumes after a
 * non-local exit) and the jobs still find everything where they expect it.
 *
 * What a run does, with the local-store words it lives on (three job slots; slot s = 0..2):
 *   0xC00            the job's command list (512 bytes), 8-byte commands {flags, operand}
 *   0xDF0 + 64 s     its 16 buffer sets  {first page, pages per buffer, 0x80 reserved | buffers, first buffer record}
 *   0xEB0 + 256 s    its 32 buffer records {flags, main-memory address | set}:
 *                      80000000 free, 40000000 output kept for the next job, 20000000 output to be stored,
 *                      10000000 handed to the next job, 08000000 in use, 07C00000 DMA tag, 003FFF00 bytes / 16, FF age
 *   0x11B0 + 32 s    logical buffer number -> record within its set
 *   0x1230 / 0x1250 / 0x1270   maps of the 256 one-KB pages: in use / being stored / belonging to a reserved set
 *   0x12A0           load state (0 nothing, 1 header on its way, 2 header here, 3 inputs loading)
 *   0x12C0 .. 0x1300 slot numbers: to load next, loading, running, storing, last run
 *   0x1440 + 32 s    completion data {chain line | position, records end : has outputs, job number, dependencies}, 4 x dependency
 * The claim itself (0x2418), the ready byte swap (0x3688 / 0x35E0) and the completion are lock-line loops on main memory.
 *
 * Interrupts: the original learns that a header (tag 0) or an output (tags 3, 5) has arrived from a list stall
 * notification. Our transfers are finished when they are issued, so the header's notification is not raised at all: the
 * header is processed at once. The others keep the runtime's mechanism; pm_events is the original's handler (0x2360),
 * called where the main loop opens its interrupt window and, while a job runs, straight from the runtime
 * (g_spu_irq_native, spu_drain.c) without saving the register file, because it touches none.
 *
 * Hooked by the INJECT lines in native.h. Off: PM_NATIVE=0. PM_CHECK=<n>: every n-th job load is repeated by the translated code on a copy and compared.
 */
#ifndef PM_MAIN_H
#define PM_MAIN_H
#include <immintrin.h>
#ifndef SPU_PM_TLS
#define SPU_PM_TLS SPU_THREAD_LOCAL
#endif
extern int (*g_spu_irq_native)(spu_context* ctx);                /* spu_drain.c */
extern void spu_pm_exit_to_kernel(spu_context* ctx);             /* spu_channels.c */
extern uint32_t spu_pm_select_workload(void);
extern SPU_PM_TLS volatile unsigned g_spurs_pm_polls;            /* spurs_policy.c */
extern SPU_PM_TLS int (*g_spurs_pm_again)(void);
extern int g_pm_native;
static SPU_THREAD_LOCAL int t_pm_lab_off;                        /* LIVE_AB sw:1: this whole run is the original's */
void ps3_ft_job_begin(spu_context* ctx); void ps3_ft_job_end(spu_context* ctx);

#define PM_JOB      0xC00u
#define PM_SETS     0xDF0u
#define PM_RECS     0xEB0u
#define PM_LMAP     0x11B0u
#define PM_BUSY     0x1230u
#define PM_STORING  0x1250u
#define PM_RESERVED 0x1270u
#define PM_TAGS     0x1290u
#define PM_LOADST   0x12A0u
#define PM_INJOB    0x12B0u
#define PM_NEXT     0x12C0u
#define PM_LOAD     0x12D0u
#define PM_RUN      0x12E0u
#define PM_STORE    0x12F0u
#define PM_LAST     0x1300u
#define PM_CODE     0x1320u
#define PM_ARGS     0x1330u
#define PM_FREEREC  0x13B0u
#define PM_FREECNT  0x13C0u
#define PM_AGE      0x13E0u
#define PM_CHAIN    0x13F0u
#define PM_WID      0x1400u
#define PM_CMD      0x1420u
#define PM_DONE     0x1440u
#define PM_LINE_EA  0x14A0u
#define PM_LINE_HDR 0x14B0u
#define PM_SYNC     0x14C0u
#define PM_LASTSYNC 0x14D0u
#define PM_POLLT    0x1530u

#define PM_INL static inline __attribute__((always_inline))
PM_INL uint32_t pm_r(const uint8_t* ls, uint32_t a) { uint32_t v; memcpy(&v, ls + (a & (SPU_LS_MASK & ~3u)), 4); return __builtin_bswap32(v); }
PM_INL void pm_w(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + (a & (SPU_LS_MASK & ~3u)), &v, 4); }
PM_INL void pm_w2(uint8_t* ls, uint32_t a, uint32_t v0, uint32_t v1) { const uint64_t v = __builtin_bswap64(((uint64_t)v0 << 32) | v1); memcpy(ls + (a & (SPU_LS_MASK & ~7u)), &v, 8); }
PM_INL void pm_w4(uint8_t* ls, uint32_t a, uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3)
{
    _mm_storeu_si128((__m128i*)(ls + a), _mm_setr_epi32((int)__builtin_bswap32(v0), (int)__builtin_bswap32(v1), (int)__builtin_bswap32(v2), (int)__builtin_bswap32(v3)));
}
PM_INL void pm_ws(uint8_t* ls, uint32_t a, uint32_t v) { _mm_storeu_si128((__m128i*)(ls + a), _mm_set1_epi32((int)__builtin_bswap32(v))); }
PM_INL void pm_cp(uint8_t* ls, uint32_t d, uint32_t s) { _mm_storeu_si128((__m128i*)(ls + d), _mm_loadu_si128((const __m128i*)(ls + s))); }
PM_INL uint32_t pm_half(const uint8_t* ls, uint32_t a) { return pm_r(ls, a) & 0xFFFFu; }   /* the preferred halfword */

/* ---- page maps: 256 bits, page 0 = the top bit of the first byte ---- */
typedef struct pm_pages { uint64_t w[4]; } pm_pages;
/* pages first .. first + n - 1 (0x2930) */
PM_INL pm_pages pm_range(int first, int n)
{
    pm_pages m;
    const int e = first + n;
    for (int i = 0; i < 4; i++) {
        int lo = first - 64 * i, hi = e - 64 * i;
        if (lo < 0) lo = 0;
        if (hi > 64) hi = 64;
        m.w[i] = hi > lo ? (~0ull >> lo) & (hi == 64 ? ~0ull : ~(~0ull >> hi)) : 0ull;
    }
    return m;
}
PM_INL uint64_t pm_mr(const uint8_t* ls, uint32_t a, int i) { uint64_t v; memcpy(&v, ls + a + 8 * i, 8); return __builtin_bswap64(v); }
PM_INL void pm_mw(uint8_t* ls, uint32_t a, int i, uint64_t v) { v = __builtin_bswap64(v); memcpy(ls + a + 8 * i, &v, 8); }
PM_INL void pm_set(uint8_t* ls, uint32_t a, pm_pages m) { for (int i = 0; i < 4; i++) if (m.w[i]) pm_mw(ls, a, i, pm_mr(ls, a, i) | m.w[i]); }
PM_INL void pm_clr(uint8_t* ls, uint32_t a, pm_pages m) { for (int i = 0; i < 4; i++) if (m.w[i]) pm_mw(ls, a, i, pm_mr(ls, a, i) & ~m.w[i]); }
PM_INL int pm_hit(const uint8_t* ls, uint32_t a, pm_pages m)
{
    uint64_t v = 0;
    for (int i = 0; i < 4; i++) v |= pm_mr(ls, a, i) & m.w[i];
    return v != 0;
}

/* ---- transfers ---- */
PM_INL void pm_dma(spu_context* ctx, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    ctx->mfc_lsa = lsa; ctx->mfc_eal = ea; ctx->mfc_size = size; ctx->mfc_tag = tag & 31u;
    if (size) spu_wrch(ctx, MFC_Cmd, spu_make_preferred_u32(cmd));
}
/* 1 = every transfer of these tag groups is done (0x2330) */
PM_INL int pm_tag(spu_context* ctx, uint32_t mask)
{
    ctx->mfc_tag_mask = mask;
    ctx->mfc_tag_status = *(const uint32_t*)ctx->mfc_tagc & mask;
    return ctx->mfc_tag_status == mask;
}
/* a list whose only element is a stall notification: raises the event with this tag (0x28C4) */
static __attribute__((noinline)) void pm_notify(spu_context* ctx, uint32_t tag) { pm_dma(ctx, 0x45u, 0, 0x1510u, 16, tag); }

/* a lock line the runtime has not seen yet: the ordinary GETLLAR does the first-time work */
PM_INL void pm_line(spu_context* ctx, uint32_t ea, uint32_t lsa)
{
    if (__builtin_expect(!spu_ll_line_ok(ea & ~127u), 0)) { ctx->mfc_lsa = lsa; ctx->mfc_eal = ea; spu_wrch(ctx, MFC_Cmd, spu_make_preferred_u32(MFC_GETLLAR_CMD)); }
}

/* ---- the spurs instance's ready byte of workload wid: swap in a new value (0x3688) ---- */
typedef struct { uint32_t at, val, old; } pm_byte;
static int pm_swap_body(spu_context* ctx, void* a) { pm_byte* x = (pm_byte*)a; x->old = ctx->ls[x->at]; ctx->ls[x->at] = (uint8_t)x->val; return 1; }
static uint32_t pm_ready_swap(spu_context* ctx, uint32_t wid, uint32_t val)
{
    const uint32_t eah = pm_r(ctx->ls, 0x1C0), eal = pm_r(ctx->ls, 0x1C4);
    pm_byte x = { 0x100u + (wid & 15u), val, 0 }; uint32_t st = 0;
    ctx->mfc_lsa = 0x100; ctx->mfc_eah = eah; ctx->mfc_eal = eal; ctx->mfc_size = 128; ctx->mfc_tag = 0;
    spu_ll_rmw(ctx, eal & ~127u, 0x100, 0, pm_swap_body, &x, &st);
    return x.old;
}
/* put `val` back if the byte is still 0 (0x35E0) */
static int pm_cas_body(spu_context* ctx, void* a) { pm_byte* x = (pm_byte*)a; x->old = ctx->ls[x->at]; if (x->old != 0) return 0; ctx->ls[x->at] = (uint8_t)x->val; return 1; }
static void pm_ready_back(spu_context* ctx, uint32_t wid, uint32_t val)
{
    const uint32_t eah = pm_r(ctx->ls, 0x1C0), eal = pm_r(ctx->ls, 0x1C4);
    pm_byte x = { 0x100u + (wid & 15u), val, 0 }; uint32_t st = 0;
    ctx->mfc_lsa = 0x100; ctx->mfc_eah = eah; ctx->mfc_eal = eal; ctx->mfc_size = 128; ctx->mfc_tag = 0;
    spu_ll_rmw(ctx, eal & ~127u, 0x100, 0, pm_cas_body, &x, &st);
}

/* ---- claim (0x2418) ----
 * The chain's header line: word 2 the position p, words 12.. the command list per position, halfwords 32 + 8 p.. the
 * position's progress {next number to hand out + 1, next job, one per SPU}. Walks the chain's commands: 1 a job (taken
 * by advancing "next job"), 3 / 4 go on (4: at another list), others a sync to wait for. 1 = q[0..3] is a job. */
typedef struct { uint32_t cmd[4], num, hdr[4]; } pm_claimed;
static int pm_claim(spu_context* ctx, uint32_t chain, uint32_t lane, pm_claimed* q)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t ea = chain & ~127u;
    for (;;) {
        ctx->mfc_lsa = 0x80; ctx->mfc_eal = chain;
        spu_ll_getllar(ctx, ea, 0x80, 0);
        const uint32_t h2 = pm_r(ls, 0x88), h3 = pm_r(ls, 0x8C);
        q->hdr[0] = h2; q->hdr[1] = h3; q->hdr[2] = pm_r(ls, 0x80); q->hdr[3] = pm_r(ls, 0x84);
        const uint32_t slot = 0xC0u + (h2 << 4);
        const uint32_t w0 = pm_r(ls, slot), q0 = w0 >> 16, q1 = w0 & 0xFFFFu;
        const uint32_t mine = (slot & ~15u) + ((2 * lane + 4) & 15u);   /* this SPU's halfword */
        const uint32_t cur = ((uint32_t)ls[mine & SPU_LS_MASK] << 8) | ls[(mine + 1) & SPU_LS_MASK];
        const uint32_t at = pm_r(ls, 0xB0u + ((h2 & 3u) << 2)) + (q1 << 3), line = at & ~127u;
        q->num = q1;
        if (h3 != pm_r(ls, PM_LINE_HDR + 12) || line != pm_r(ls, PM_LINE_EA)) {   /* the header or the command line moved on: fetch it again */
            pm_dma(ctx, 0x40u, 0xD00, line, 128, 8);
            pm_w4(ls, PM_LINE_EA, line, pm_r(ls, 0xB0u + (((h2 + 1) & 3u) << 2)) & ~127u, pm_r(ls, 0xB0u + (((h2 + 2) & 3u) << 2)) & ~127u,
                  pm_r(ls, 0xB0u + (((h2 + 3) & 3u) << 2)) & ~127u);
            pm_cp(ls, PM_LINE_HDR, 0x80);
        }
        const uint32_t c = 0xD00u + (at & 0x78u), d = c ^ 8u;
        const uint32_t c0 = pm_r(ls, c), c1 = pm_r(ls, c + 4), kind = c0 & 0xFFFFu;
        q->cmd[0] = c0; q->cmd[1] = c1; q->cmd[2] = pm_r(ls, d); q->cmd[3] = pm_r(ls, d + 4);
        if (kind == 0) goto none;
        const uint32_t n1 = (q1 + 1) & 0xFFFFu, n0 = q0 > n1 ? q0 : n1;
        if (kind == 4) { pm_w(ls, 0x8C, h3 - 1); pm_w(ls, 0x88, c1); }
        else if (kind != 3 && kind != 1 && pm_r(ls, PM_LASTSYNC) != c1) {
            pm_w4(ls, PM_LASTSYNC, c1, q->cmd[2], q->cmd[3], c0);
            pm_dma(ctx, 0x40u, PM_SYNC, c1 & ~15u, 16, 8);
            const uint32_t s = PM_SYNC + (c1 & 15u);
            if (ls[s] | ls[PM_SYNC + ((c1 + 1) & 15u)]) { q->cmd[0] = q->cmd[1] = q->cmd[2] = q->cmd[3] = 0; goto none; }
        }
        pm_w(ls, slot, (n0 << 16) | n1);
        if (kind == 1) { const uint32_t m = cur > q1 ? q1 : cur; ls[mine & SPU_LS_MASK] = (uint8_t)(m >> 8); ls[(mine + 1) & SPU_LS_MASK] = (uint8_t)m; }
        const int st = spu_ll_putllc(ctx, ea, 0x80, 0);
        if (kind != 1 || st) continue;
        pm_ws(ls, PM_LASTSYNC, 0);
        return 1;
    }
none:
    pm_ws(ls, PM_LINE_EA, 0);
    pm_ws(ls, PM_LASTSYNC, 0);
    return 0;
}

static int pm_store(spu_context* ctx);
static int pm_header(spu_context* ctx);
/* 1 = at the original's pace, for comparing with it: an output's store is only looked at again after its notification.
 * 0 = our stores are finished once they are issued, so the buffer is free at once and no notification is needed. */
static SPU_THREAD_LOCAL int t_pm_exact;

/* one output record (0x2A28): store it if it still has to be (0 = not finished), else mark it stored (1) */
static int pm_out(spu_context* ctx, uint32_t ra, uint32_t w0, uint32_t w1, uint32_t page, uint32_t tag, uint32_t S)
{
    uint8_t* const ls = ctx->ls;
    if (w0 & 0x20000000u) {
        uint32_t left = (w0 >> 4) & 0x3FFF0u, lsa = page << 10, ea = w1 & ~15u;
        do {
            const uint32_t n = left > 0x4000u ? 0x4000u : left;
            pm_dma(ctx, 0x20u, lsa, ea, n, tag);
            left -= n; lsa += n; ea += n;
        } while (left);
        w0 &= ~0x20000000u;
        pm_w(ls, ra, w0);
        if (t_pm_exact || !pm_tag(ctx, 1u << tag)) return 0;
    }
    const uint32_t t = (w0 >> 22) & 31u;
    if (t) {
        if (!pm_tag(ctx, 1u << t)) return 0;
        pm_w(ls, PM_TAGS, pm_r(ls, PM_TAGS) & ~(1u << t));
    }
    pm_w(ls, ra, 0);
    pm_clr(ls, PM_STORING, pm_range((int)page, (int)((S >> 16) & 255u)));
    return 1;
}
/* the kept outputs of the job that ran last (0x2B20) */
static void pm_outputs(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t s = pm_r(ls, PM_LAST), w = pm_r(ls, PM_DONE + 32 * s + 4), end = w >> 16;
    if (!(w & 0xFFFFu)) return;
    int any = 0; uint32_t k = 32 * s;
    do {
        const uint32_t ra = PM_RECS + 8 * k, w0 = pm_r(ls, ra), w1 = pm_r(ls, ra + 4);
        if (w0 & 0x40000000u) {
            const uint32_t S = pm_r(ls, PM_SETS + 64 * s + 4 * (w1 & 15u));
            const int done = pm_out(ctx, ra, w0, w1, ((S >> 16) & 255u) * (k - (S & 255u)) + (S >> 24), 5, S);
            any |= !done || t_pm_exact;
        }
        k++;
    } while ((k & 0xFFFFu) != end);
    if (any) pm_notify(ctx, 5);
}

/* give back a buffer (0x2E78): 0 = its transfer is still under way */
PM_INL int pm_release(spu_context* ctx, uint32_t S, uint32_t inst, uint32_t w0)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t t = (w0 >> 22) & 31u, pages = (S >> 16) & 255u;
    if (t) {
        if (!pm_tag(ctx, 1u << t)) return 0;
        if (!(w0 & 0x40000000u)) pm_w(ls, PM_TAGS, pm_r(ls, PM_TAGS) & ~(1u << t));
    }
    pm_clr(ls, PM_BUSY, pm_range((int)(pages * inst + (S >> 24)), (int)pages));
    return 1;
}

/* ---- the job's command list (0x1B78) ----
 * slot = the slot it fills, prev = the one before it (buffers may be taken over from there). 1 = done; 0 = something
 * could not be had yet: the commands that did work are cleared, call again after the previous job has stored. */
static int pm_commands(spu_context* ctx, uint32_t prev, uint32_t slot, uint32_t p)
{
    uint8_t* const ls = ctx->ls;
    const int loading = pm_r(ls, PM_LOAD) == slot;
    const uint32_t tag_in = loading ? 1u : 2u, tag_out = loading ? 3u : 4u;
    const uint32_t sets = PM_SETS + 64 * slot, psets = PM_SETS + 64 * prev;
    int ok = 1, wait_out = 0;
    for (;; p += 8) {
        const uint32_t f = pm_r(ls, p), op = pm_r(ls, p + 4);
        if (!f) continue;
        const uint32_t type = (f >> 9) & 7u, set = (f >> 5) & 15u, idx = f & 31u;
        if (type == 0 || type >= 6) return ok;
        const uint32_t sa = sets + 4 * set, S = pm_r(ls, sa);
        const uint32_t first = S >> 24, pages = (S >> 16) & 255u, n = (S >> 8) & 127u, rbase = PM_RECS + 8 * (S & 255u);
        const uint32_t la = PM_LMAP + (S & 255u) + idx;
        switch (type) {
        case 1: {   /* reserve a set of buffers: its pages must not belong to another set */
            const pm_pages m = pm_range((int)(op >> 24), (int)(((op >> 16) & 255u) * ((op >> 8) & 255u)));
            if (pm_hit(ls, PM_RESERVED, m)) { ok = 0; continue; }
            pm_set(ls, PM_RESERVED, m);
            const uint32_t at = pm_r(ls, PM_FREEREC), cnt = (op >> 8) & 127u;
            pm_w(ls, sa, (op & 0xFFFFFF00u) | (at & 255u) | 0x8000u);
            pm_w2(ls, p, 0, 0);
            pm_w(ls, PM_FREEREC, at + cnt);
            pm_w(ls, PM_FREECNT, pm_r(ls, PM_FREECNT) - cnt);
            for (uint32_t i = 0; i < cnt; i++) pm_w2(ls, PM_RECS + 8 * (at + i), 0x80000000u, set);
            continue;
        }
        case 2: {   /* a buffer: take over the previous job's, or find a free one and load it */
            uint32_t inst, page, r0, r1;
            if (!(f & 0x10000u)) {
                if (!S) { ok = 0; continue; }
                const uint32_t P = pm_r(ls, psets + 4 * set), prec = PM_RECS + 8 * (P & 255u);
                const int same = (S >> 16) == (P >> 16);
                if ((f & 0x8000u) && same) {
                    const uint32_t want = f >> 18; uint32_t i;
                    for (i = 0; i < n; i++) {
                        const uint32_t o0 = pm_r(ls, prec + 8 * i), o1 = pm_r(ls, prec + 8 * i + 4);
                        if (!(pm_r(ls, rbase + 8 * i) & 0x80000000u) || !(o0 & 0x40000000u) || (o1 ^ op) > 15u || want > ((o0 >> 8) & 0x3FFFu)) continue;
                        pm_w(ls, prec + 8 * i, (o0 & ~0x6FC00000u) | 0x10000000u);
                        r0 = o0 | 0x08000000u; r1 = o1;
                        break;
                    }
                    if (i < n) { inst = i; page = pages * i + first; goto have; }
                }
                /* the best free one: not still being stored, whose old content the previous job does not keep, oldest */
                uint32_t best = 0, bi = 0; const uint32_t pn = (P >> 8) & 127u, age = pm_r(ls, PM_AGE);
                r1 = 0;
                for (uint32_t i = 0; i < n; i++) {
                    const uint32_t o = pm_r(ls, rbase + 8 * i);
                    if (!(o & 0x80000000u)) continue;
                    const pm_pages m = pm_range((int)(pages * i + first), (int)pages);
                    const int storing = pm_hit(ls, PM_STORING, m);
                    uint32_t sc = 0x10000000u | (i < pn ? (age - o) & 255u : 255u);
                    if (same) sc ^= pm_r(ls, prec + 8 * i) & 0x40000000u;
                    if (!storing) sc |= 0x20000000u;
                    if (sc > best && !pm_hit(ls, PM_BUSY, m) && !(wait_out && storing)) { best = sc; bi = i; }
                }
                if (!best) { ok = 0; continue; }
                r1 = pm_r(ls, rbase + 8 * (n - 1) + 4);
                inst = bi; page = pages * bi + first;
            } else {   /* found in an earlier call, whose overlapping outputs had to be stored first */
                inst = ls[la]; page = pages * inst + first;
                r1 = pm_r(ls, rbase + 8 * inst + 4);
            }
            {   /* outputs the previous job still holds that overlap its pages or are the very data it wants */
                const uint32_t pw = pm_r(ls, PM_DONE + 32 * prev + 4);
                if (pw & 0xFFFFu) {
                    const uint32_t end = pw >> 16; int pend = 0, stop = 0;
                    for (uint32_t k = 32 * prev; k < end; k++) {
                        const uint32_t ra = PM_RECS + 8 * k, o0 = pm_r(ls, ra), o1 = pm_r(ls, ra + 4);
                        if (!(o0 & 0x40000000u)) continue;
                        const uint32_t P = pm_r(ls, psets + 4 * (o1 & 15u)), pp = (P >> 16) & 255u;
                        const int32_t at = (int32_t)(pp * (k - (P & 255u)) + (P >> 24));
                        const int ea = (o1 ^ op) <= 15u;
                        if ((o0 & 0x08000000u) && ea) { stop = 1; break; }
                        if (!ea && !((int32_t)(page + pages) > at && at + (int32_t)pp > (int32_t)page)) continue;
                        if (!pm_out(ctx, ra, o0, o1, (uint32_t)at, tag_out, P)) pend = 1;
                        wait_out = pend;
                    }
                    if (stop) { ok = 0; continue; }
                    if (pend) {   /* keep the choice, come back when they are stored */
                        pm_w(ls, p, f | 0x10000u);
                        pm_w2(ls, rbase + 8 * inst, 0x08000000u, r1);
                        ls[la] = (uint8_t)inst;
                        ok = 0; continue;
                    }
                }
            }
            r0 = 0x08000000u | ((f >> 10) & 0x3FFF00u);
            r1 = (op & ~15u) | (r1 & 15u);
            if (f & 0x8000u) {   /* an input */
                if (!pm_tag(ctx, 0x20u)) { ok = 0; continue; }
                uint32_t size = (r0 & 0x3FFF00u) >> 4, lsa = page << 10, ea = op & ~15u;
                if (f & 0x4000u) {   /* described by a DMA list, fetched to the end of the buffer */
                    const uint32_t list = ((page + pages) << 10) - size - ((op & 7u) << 4);
                    pm_dma(ctx, 0x40u, list, ea, size, tag_in);
                    pm_dma(ctx, 0x45u, lsa, list, size, tag_in);
                } else for (;;) {
                    const uint32_t c = size < 0x4000u ? size : 0x4000u;
                    pm_dma(ctx, 0x40u, lsa, ea, c, tag_in);
                    if (size < 0x4000u) break;
                    size -= 0x4000u; lsa += 0x4000u; ea += 0x4000u;
                }
            }
        have:;
            const uint32_t out = f & 0x3000u;
            const pm_pages m = pm_range((int)page, (int)pages);
            if (out) { const uint32_t a = PM_DONE + 32 * slot + 4; pm_w(ls, a, pm_r(ls, a) | 0xFFFFu); pm_set(ls, PM_STORING, m); }
            else pm_clr(ls, PM_STORING, m);
            pm_set(ls, PM_BUSY, m);
            pm_w2(ls, rbase + 8 * inst, (r0 & ~0x600000FFu) | (out << 17) | (pm_r(ls, PM_AGE) & 255u), r1);
            ls[la] = (uint8_t)inst;
            pm_w2(ls, p, 0, 0);
            continue;
        }
        case 3: {   /* the sets in the operand's mask are not needed any longer */
            if (!ok) continue;
            pm_w2(ls, p, 0, 0);
            uint32_t m = op;
            do {
                const int b = m ? 31 - __builtin_clz(m) : -1;
                if (b >= 0) m &= ~(1u << b);
                const uint32_t a = sets + 4 * (uint32_t)b, T = pm_r(ls, a) & ~0x8000u;
                pm_clr(ls, PM_RESERVED, pm_range((int)(T >> 24), (int)(((T >> 16) & 255u) * ((T >> 8) & 127u))));
                pm_w(ls, a, T);
            } while (m);
            continue;
        }
        case 4: {   /* a counter to lower when the job is complete */
            const uint32_t a = PM_DONE + 32 * slot, c = pm_r(ls, a + 12);
            pm_w(ls, a + 16 + 4 * (c & 3u), op);
            pm_w(ls, a + 12, c + 1);
            pm_w2(ls, p, 0, 0);
            continue;
        }
        default:    /* 5: the buffer that holds the job's code; its parameters follow the list */
            if (wait_out) pm_notify(ctx, 3);
            if (!ok) return 0;
            {
                const uint32_t q = p + 8 + ((p + 8) & 8u);
                pm_ws(ls, 0x1310, sa);
                pm_ws(ls, PM_CODE, (pages * ls[la] + first) << 10);
                pm_ws(ls, 0x1350, q);
                pm_w4(ls, 0x13D0, pm_r(ls, PM_CMD) >> 28, pm_r(ls, PM_CMD + 4) >> 28, pm_r(ls, PM_CMD + 8) >> 28, pm_r(ls, PM_CMD + 12) >> 28);
            }
            return ok;
        }
    }
}

/* the job header has arrived: run its commands (0x2DB8) */
static int pm_header(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    if (!pm_tag(ctx, 8u)) return 0;
    const uint32_t slot = pm_r(ls, PM_LOAD);
    if (!pm_commands(ctx, slot ? slot - 1 : 2u, slot, PM_JOB)) return 0;
    pm_ws(ls, PM_LOADST, 3);
    return 1;
}

/* ---- the notification handler (0x2360) ---- */
static void pm_events(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    while (ctx->int_enable && (ctx->event_status & ctx->event_mask)) {
        ctx->int_enable = 0;
        const uint32_t ev = ctx->event_status;
        __atomic_fetch_and(&ctx->event_status, ~ev, __ATOMIC_SEQ_CST);
        const uint32_t tags = ctx->list_stall_stat;
        if (tags) {
            const int hdr = pm_half(ls, PM_LOADST) == 1;
            ctx->list_stall_stat = 0;
            for (uint32_t m = tags; m; ) { const uint32_t b = 31u - (uint32_t)__builtin_clz(m); m ^= 1u << b; spu_wrch(ctx, MFC_WrListStallAck, spu_make_preferred_u32(b)); }
            if (hdr && (tags & 1u)) pm_ws(ls, PM_LOADST, 2);
            if (tags & 8u) while (!pm_tag(ctx, 8u)) ;
            if (tags & 32u) { while (!pm_tag(ctx, 32u)) ; pm_outputs(ctx); }
            if ((tags & 64u) && !(pm_r(ls, PM_STORE) & 0x8000u)) while (!pm_store(ctx)) ;
            if (pm_half(ls, PM_LOADST) == 2) pm_header(ctx);
        }
        ctx->int_enable = 1;
    }
}
PM_INL void pm_window(spu_context* ctx) { ctx->int_enable = 1; pm_events(ctx); ctx->int_enable = 0; }   /* 0x2D30 */
/* the runtime's drain loops, instead of entering the vector at LS 0: 1 = handled */
static int pm_irq(spu_context* ctx)
{
    if (__builtin_expect(t_pm_lab_off, 0)) return 0;
    if (pm_r(ctx->ls, 0) != 0x30014580u) return 0;
    const uint32_t s[8] = { ctx->mfc_lsa, ctx->mfc_eah, ctx->mfc_eal, ctx->mfc_size, ctx->mfc_tag, ctx->mfc_tag_mask, ctx->mfc_tag_status, ctx->atomic_stat };
    pm_events(ctx);
    ctx->mfc_lsa = s[0]; ctx->mfc_eah = s[1]; ctx->mfc_eal = s[2]; ctx->mfc_size = s[3]; ctx->mfc_tag = s[4]; ctx->mfc_tag_mask = s[5]; ctx->mfc_tag_status = s[6]; ctx->atomic_stat = s[7];
    return 1;
}

/* ---- completion (0x3320) ---- */
/* this SPU's oldest unfinished job number in the chain's progress row */
typedef struct { uint32_t at, val; } pm_prog;
static int pm_prog_body(spu_context* ctx, void* a) { const pm_prog* x = (const pm_prog*)a; ctx->ls[x->at] = (uint8_t)(x->val >> 8); ctx->ls[x->at + 1] = (uint8_t)x->val; return 1; }
/* lower a counter; the last one makes the workload named after it ready (0x25D0) */
typedef struct { uint32_t at, was, wid, ready; } pm_dep;
static int pm_dep_body(spu_context* ctx, void* a)
{
    pm_dep* x = (pm_dep*)a; uint8_t* q = ctx->ls + (x->at & ~15u); const uint32_t o = x->at & 15u;
    x->was = ((uint32_t)q[o] << 8) | q[(o + 1) & 15u]; x->wid = q[(o + 2) & 15u]; x->ready = q[(o + 3) & 15u];
    const uint32_t v = x->was - 1; q[o & 14u] = (uint8_t)(v >> 8); q[(o & 14u) + 1] = (uint8_t)v;
    return 1;
}
static void pm_dep_lower(spu_context* ctx, uint32_t ea)
{
    pm_dep x = { 0x80u + (ea & 127u), 0, 0, 0 }; uint32_t st = 0;
    pm_line(ctx, ea, 0x80);
    ctx->mfc_lsa = 0x80; ctx->mfc_eal = ea & ~127u;
    spu_ll_rmw(ctx, ea & ~127u, 0x80, 0, pm_dep_body, &x, &st);
    if (x.was == 1) { pm_ws(ctx->ls, PM_POLLT, 0); pm_ready_swap(ctx, x.wid, x.ready); }
}
/* the job in the store slot: free its buffers; once nothing is under way, report it done. 0 = not yet */
static int pm_store(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t s = pm_r(ls, PM_STORE), da = PM_DONE + 32 * s, d0 = pm_r(ls, da), d1 = pm_r(ls, da + 4);
    const int end = (int16_t)(d1 >> 16);
    int pend = 0; uint32_t kept = 0;
    for (int k = (int)(32 * s); (int16_t)k < end; k++) {
        const uint32_t ra = PM_RECS + 8 * (uint32_t)k; uint32_t w0 = pm_r(ls, ra);
        if (!w0) continue;
        if (!(w0 & 0x80000000u)) {
            kept |= w0 & 0x40000000u;
            if (w0 & 0x08000000u) {
                const uint32_t S = pm_r(ls, PM_SETS + 64 * s + 4 * (pm_r(ls, ra + 4) & 15u));
                if (!pm_release(ctx, S, (uint32_t)k - (S & 255u), w0)) { pend = 1; continue; }
                w0 &= ~0x08000000u;
                pm_w(ls, ra, w0);
            }
            if (w0 & 0x40000000u) continue;
        }
        pm_w(ls, ra, 0);
    }
    if (!kept) pm_w(ls, da + 4, d1 & 0xFFFF0000u);
    if (pend) return 0;
    const uint32_t deps = pm_r(ls, da + 12);
    pm_w(ls, da, 0); pm_w(ls, da + 8, 0xFFFFu); pm_w(ls, da + 12, 0);
    pm_w4(ls, PM_STORE, ~0u, 0, ~0u, ~0u);
    int32_t low = 0xFFFF;
    for (uint32_t i = 0; i < 3; i++) if (pm_r(ls, PM_DONE + 32 * i) == d0) { const int32_t v = (int32_t)pm_r(ls, PM_DONE + 32 * i + 8); if (v < low) low = v; }
    {
        pm_prog x = { 0xC0u + ((d0 & 3u) << 4) + ((2 * pm_r(ls, PM_ARGS) + 4) & 15u), (uint32_t)low }; uint32_t st = 0;
        ctx->mfc_lsa = 0x80; ctx->mfc_eal = d0 & ~127u;
        spu_ll_rmw(ctx, d0 & ~127u, 0x80, 0, pm_prog_body, &x, &st);
    }
    for (uint32_t i = 0; i < deps && i < 4; i++) { const uint32_t ea = pm_r(ls, da + 16 + 4 * i); if (ea) pm_dep_lower(ctx, ea); }
    return 1;
}

/* ---- take the next job of the chain and fetch its header (0x3038) ----
 * now = 1: nothing else is under way, so go straight on to its commands (what the header's notification would start). */
static int pm_take(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t chain = pm_r(ls, PM_CHAIN), lane = pm_r(ls, PM_ARGS);
    pm_claimed q;
    int got = pm_claim(ctx, chain, lane, &q);
    if (!got) {   /* nothing: say so in the ready count, and look once more in case it was set meanwhile */
        const uint32_t wid = pm_r(ls, PM_WID);
        pm_ws(ls, PM_POLLT, 0);
        const uint32_t old = pm_ready_swap(ctx, wid, 0);
        got = pm_claim(ctx, chain, lane, &q);
        if (got) pm_ready_back(ctx, wid, old);
    }
    pm_w4(ls, PM_CMD, q.cmd[0], q.cmd[1], q.cmd[2], q.cmd[3]);
    pm_w4(ls, 0x1410, q.num, 0, 0, 0);
    pm_w4(ls, 0x1430, q.hdr[0], q.hdr[1], q.hdr[2], q.hdr[3]);
    if (!got) return 0;
    const uint32_t slot = pm_r(ls, PM_NEXT);
    pm_w4(ls, PM_LOADST, q.cmd[0], q.cmd[1], q.cmd[2], q.cmd[3]);
    pm_ws(ls, PM_FREECNT, 32);
    pm_ws(ls, PM_FREEREC, 32 * slot);
    pm_ws(ls, PM_LOAD, slot);
    pm_ws(ls, PM_NEXT, slot + 1 > 2 ? 0 : slot + 1);
    pm_ws(ls, PM_AGE, pm_r(ls, PM_AGE) + 1);
    pm_w4(ls, PM_DONE + 32 * slot, q.hdr[0] | chain, 0, q.num, 0);
    pm_dma(ctx, 0x40u, PM_JOB, q.cmd[1], (q.cmd[0] >> 16) & 511u, 0);
    memset(ls + PM_SETS + 64 * slot, 0, 64);
    memset(ls + PM_RECS + 256 * slot, 0, 256);
    memset(ls + PM_LMAP + 32 * slot, 0xFF, 32);
    return 1;
}
#include "pm_check.h"
PM_INL void pm_arrived(spu_context* ctx)   /* the header's notification, delivered at once */
{
    pm_ws(ctx->ls, PM_LOADST, 2);
    if (__builtin_expect(s_pm_check > 0, 0)) pm_header_checked(ctx); else pm_header(ctx);
    pm_events(ctx);
}

/* ---- run the loaded job (0x31C8) ---- */
static void pm_job(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t code = pm_r(ls, PM_CODE), slot = pm_r(ls, PM_LOAD), da = PM_DONE + 32 * slot;
    const uint32_t entry = pm_r(ls, code + 0x10) + code;
    pm_w4(ls, 0x1500, 0x2CA8u, 0, 0, 0);
    pm_ws(ls, PM_INJOB, 1);
    pm_ws(ls, PM_LOAD, ~0u);
    pm_ws(ls, PM_RUN, slot);
    pm_w4(ls, PM_LOADST, 0, ~0u, 0, 0);
    pm_cp(ls, 0x1390, 0xDC0);
    pm_cp(ls, 0x13A0, da);
#define PM_ROT16(v) (((v) << 16) | ((v) >> 16))
    pm_w4(ls, 0x1340, PM_ROT16(pm_r(ls, PM_WID)) | pm_r(ls, da + 8), PM_ROT16(pm_r(ls, PM_WID + 4)) | pm_r(ls, da + 12),
          PM_ROT16(pm_r(ls, PM_WID + 8)) | pm_r(ls, da), PM_ROT16(pm_r(ls, PM_WID + 12)) | pm_r(ls, da + 4));
    ctx->gpr[0] = spu_link(0x3258);
    ctx->gpr[3] = spu_ila(PM_ARGS);
    ctx->gpr[4] = spu_make_preferred_u32(pm_r(ls, 0x13D0));
    ctx->gpr[5] = spu_make_preferred_u32(entry);
    {
        const int32_t si = (int32_t)ctx->image_id;
        ctx->int_enable = 1; ctx->pc = entry; ctx->host_depth++;
        ps3_ft_job_begin(ctx);
        spu_indirect_branch(ctx);
        spu_drain_call(ctx, 0x3258);
        ps3_ft_job_end(ctx);
        ctx->host_depth--;
        spu_img_restore(ctx, si);
    }
    pm_events(ctx);
}

/* the job is over: its sets are free, its outputs go to the store slot (0x3268) */
static void pm_after(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t s = pm_r(ls, PM_RUN);
    pm_ws(ls, PM_RUN, ~0u);
    pm_ws(ls, PM_LAST, s);
    pm_ws(ls, PM_INJOB, 0);
    pm_ws(ls, PM_STORE, s);
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t a = PM_SETS + 64 * s + 4 * i, S = pm_r(ls, a);
        if (!(S & 0x8000u)) continue;
        pm_w(ls, a, S & ~0x8000u);
        pm_clr(ls, PM_RESERVED, pm_range((int)(S >> 24), (int)(((S >> 16) & 255u) * ((S >> 8) & 127u))));
    }
    if (pm_store(ctx) && pm_half(ls, PM_LOADST) == 2) pm_header(ctx);
}

/* ---- a run (0x2BF0) ---- */
PM_INL int pm_storing(const uint8_t* ls) { return (int32_t)pm_r(ls, PM_STORE) > -1; }
static void pm_run(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t arg1 = ctx->gpr[4]._u32[1], arg2 = ctx->gpr[4]._u32[2], arg3 = ctx->gpr[4]._u32[3];
    const u128 sp = ctx->gpr[1];
again:
    pm_w4(ls, 0x14E0, 0, arg1, arg2, arg3);
    pm_w4(ls, PM_CHAIN, arg1, arg2, arg3, 0);
    pm_ws(ls, PM_LINE_EA, 0);
    pm_ws(ls, PM_NEXT, 0);
    pm_ws(ls, PM_LAST, 2);
    pm_ws(ls, 0, 0x30014580u);                     /* bra 0xA2C, the interrupt vector */
    pm_ws(ls, 0x3E000, 0x71077345u);               /* the stack guard */
    ctx->event_mask = 2;
    pm_w4(ls, PM_ARGS, pm_r(ls, 0x1C8), pm_r(ls, 0x1CC), pm_r(ls, 0x1C0), pm_r(ls, 0x1C4));
    pm_ws(ls, 0xD80, 0xB00); pm_ws(ls, 0xDD0, 0); pm_ws(ls, 0xDC0, 0); pm_ws(ls, 0xD90, 0); pm_ws(ls, 0xDB0, 0);   /* no audit */
    pm_w4(ls, PM_WID, pm_r(ls, 0x1DC), pm_r(ls, 0x1D0), pm_r(ls, 0x1D4), pm_r(ls, 0x1D8));
    ctx->int_enable = 0;

    for (;;) {
        if (pm_half(ls, PM_LOADST) == 0) {
            if ((int32_t)pm_r(ls, PM_NEXT) > -1 && pm_take(ctx)) { ctx->int_enable = 1; pm_arrived(ctx); ctx->int_enable = 0; }
            if (pm_half(ls, PM_LOADST) == 0) break;
        }
        for (;;) {   /* 0x2C68: until its inputs are here */
            if (pm_storing(ls)) pm_store(ctx);
            if (pm_half(ls, PM_LOADST) == 2) { pm_header(ctx); pm_events(ctx); }
            if (pm_half(ls, PM_LOADST) == 3 && pm_tag(ctx, 2u)) break;
            pm_window(ctx);
        }
        pm_job(ctx);
        for (;;) {   /* 0x2CA8: the job before it first */
            if (pm_storing(ls)) pm_store(ctx);
            const int busy = pm_storing(ls);
            if (pm_tag(ctx, 32u) && !busy) break;
            pm_window(ctx);
        }
        pm_after(ctx);
        pm_events(ctx);
    }
    /* 0x2CF8: nothing left to do here */
    while (pm_storing(ls)) { pm_store(ctx); if (pm_storing(ls)) pm_window(ctx); }
    pm_outputs(ctx);
    ctx->int_enable = 1; pm_events(ctx);
    while (!pm_tag(ctx, 32u)) pm_window(ctx);
    ctx->int_enable = 0;
    ctx->event_mask = 0;
    if (g_spurs_pm_polls && g_spurs_pm_again && g_spurs_pm_again()) { ctx->gpr[1] = sp; goto again; }
    pm_ws(ls, 0, 0);
    spu_pm_exit_to_kernel(ctx);
}

/* ---- what jobs call ---- */
/* 0x2D68: 1 = go on, 0 = the kernel wants the SPU for something else. At most once per 0x3000 ticks. */
static uint32_t pm_poll(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t last = pm_r(ls, PM_POLLT), now = spu_rdch(ctx, SPU_RdDec)._u32[0];
    if ((int32_t)(now - last) > 0 && last) return 1;
    if (spu_pm_select_workload() == pm_r(ls, 0x1DC)) { pm_w4(ls, PM_POLLT, now - 0x3000u, (uint32_t)-0x3000, (uint32_t)-0x3000, (uint32_t)-0x3000); return 1; }
    pm_ws(ls, PM_POLLT, 0);
    return 0;
}
/* 0x17F0: "I have my outputs": carry the previous job's sets and kept outputs over, store the rest, start on the next job */
static void pm_next(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t last = pm_r(ls, PM_LAST), run = pm_r(ls, PM_RUN), ra = PM_DONE + 32 * run + 4;
    const uint32_t lsets = PM_SETS + 64 * last, rsets = PM_SETS + 64 * run;
    pm_ws(ls, PM_INJOB, 2);
    if (pm_half(ls, PM_DONE + 32 * last + 4)) {
        pm_pages mine = { { 0, 0, 0, 0 } };
        for (uint32_t i = 0; i < 16; i += 4) {   /* (the original looks at every fourth set only, and to its page map an empty one is all of 128 .. 255) */
            const uint32_t S = pm_r(ls, rsets + 4 * i); const pm_pages m = pm_range((int)(S >> 24), (int)(((S >> 16) & 255u) * ((S >> 8) & 127u)));
            for (int k = 0; k < 4; k++) mine.w[k] |= m.w[k];
            if ((S >> 24) + ((S >> 16) & 255u) * ((S >> 8) & 127u) == 0) mine.w[2] = mine.w[3] = ~0ull;
        }
        uint32_t at = pm_r(ls, PM_FREEREC);
        for (uint32_t i = 0; i < 16; i++) {
            const uint32_t S = pm_r(ls, lsets + 4 * i), cnt = (S >> 8) & 127u, left = pm_r(ls, PM_FREECNT);
            if (!S || pm_r(ls, rsets + 4 * i) || (int32_t)cnt > (int32_t)left) continue;
            const pm_pages m = pm_range((int)(S >> 24), (int)(((S >> 16) & 255u) * cnt));
            const uint32_t here = at;
            at += cnt;
            if ((m.w[0] & mine.w[0]) | (m.w[1] & mine.w[1]) | (m.w[2] & mine.w[2]) | (m.w[3] & mine.w[3])) continue;
            pm_w(ls, PM_FREECNT, left - cnt);
            pm_w(ls, PM_FREEREC, at);
            pm_w(ls, ra, pm_r(ls, ra) | 0xFFFFu);
            pm_w(ls, rsets + 4 * i, (S & 0xFFFFFF00u) | (here & 255u));
            for (uint32_t k = 0; k < cnt; k++) pm_w2(ls, PM_RECS + 8 * (here + k), 0x80000000u, i);
        }
        const uint32_t end = pm_r(ls, PM_FREEREC);
        for (uint32_t k = 32 * run; k != end; k++) {
            const uint32_t a = PM_RECS + 8 * k;
            if (!(pm_r(ls, a) & 0x80000000u)) continue;
            const uint32_t set = pm_r(ls, a + 4) & 15u, S = pm_r(ls, rsets + 4 * set), L = pm_r(ls, lsets + 4 * set);
            const uint32_t oa = PM_RECS + 8 * ((L & 255u) + k - (S & 255u)), o0 = pm_r(ls, oa), o1 = pm_r(ls, oa + 4);
            if ((S >> 16) != (L >> 16) || !(o0 & 0x40000000u)) continue;
            pm_w2(ls, a, o0 & ~0x08000000u, o1);
            pm_w2(ls, oa, (o0 & 0x08000000u) ? o0 & ~0x67C00000u : 0, o1);
        }
    }
    pm_w(ls, ra, (pm_r(ls, ra) & 0xFFFFu) | (pm_r(ls, PM_FREEREC) << 16));
    pm_outputs(ctx);
    pm_events(ctx);
    if (pm_poll(ctx)) {
        if (pm_take(ctx)) {
            ctx->gpr[3] = spu_make_preferred_u32(pm_r(ls, PM_LOADST));
            if (t_pm_exact && !ctx->int_enable) { pm_notify(ctx, 0); return; }   /* its notification waits for the next window */
            pm_ws(ls, PM_LOADST, 2);
            pm_header(ctx);
            return;
        }
    } else pm_ws(ls, PM_NEXT, pm_r(ls, PM_NEXT) | ~15u);
    ctx->gpr[3] = spu_make_preferred_u32(pm_r(ls, PM_LOADST));
}
/* 0x28F0: a free DMA tag */
static uint32_t pm_tag_get(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    for (;;) {
        const uint32_t t = pm_r(ls, PM_TAGS);
        if (t != ~0u) { const uint32_t b = 31u - (uint32_t)__builtin_clz(~t); pm_w(ls, PM_TAGS, t | (1u << b)); return b; }
        pm_store(ctx);
    }
}
/* 0x2F30: where the job's buffer (set, index) is and where it belongs: {set, index, tag; page, pages; address; bytes}.
 * 0 = the original must do it (a buffer already handed on to the next job) */
static int pm_buffer(spu_context* ctx, uint32_t e0, uint32_t e1, uint32_t want_tag, uint32_t out[4])
{
    uint8_t* const ls = ctx->ls;
    const uint32_t S = pm_r(ls, PM_SETS + 64 * pm_r(ls, PM_RUN) + 4 * e0), pages = (S >> 16) & 255u;
    const uint32_t inst = ls[(PM_LMAP + (S & 255u) + e1) & SPU_LS_MASK], ra = PM_RECS + 8 * ((S & 255u) + inst);
    const uint32_t w0 = pm_r(ls, ra), w1 = pm_r(ls, ra + 4);
    if (w0 & 0x10000000u) return 0;
    uint32_t t = (w0 >> 22) & 31u;
    if (!t && want_tag) { t = pm_tag_get(ctx); pm_w(ls, ra, (w0 & ~0x07C00000u) | ((t << 22) & 0x07C00000u)); }
    out[0] = ((e0 & 255u) << 24) | ((e1 & 255u) << 16) | t;
    out[1] = (((pages * inst + (S >> 24)) & 255u) << 24) | (pages << 8);
    out[2] = w1 & ~15u;
    out[3] = ((w0 >> 8) & 0x3FFFu) << 4;
    return 1;
}
/* 0x2EE0: the job no longer needs the buffer (set, index) */
static void pm_free(spu_context* ctx, uint32_t set, uint32_t idx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t S = pm_r(ls, PM_SETS + 64 * pm_r(ls, PM_RUN) + 4 * set), inst = ls[(PM_LMAP + (S & 255u) + idx) & SPU_LS_MASK];
    const uint32_t ra = PM_RECS + 8 * ((S & 255u) + inst), w0 = pm_r(ls, ra), t = (w0 >> 22) & 31u;
    if (t) while (!pm_tag(ctx, 1u << t)) ;
    pm_w2(ls, ra, 0, 0);
    pm_release(ctx, S, inst, w0);
}
PM_INL void pm_leave(spu_context* ctx) { if (pm_half(ctx->ls, PM_LOADST) == 2) pm_header(ctx); }   /* 0x1B50 */

/* ---- the hooks ---- */
static __attribute__((noinline, cold)) int pm_on_init(spu_context* ctx)
{
    (void)ctx;
    static const char* const diag[] = { "SPURS_PM_TRACE", "SPURS_PM_FLOW", "SPURS_PM_FRESH", "SPU_IRQTRACE", "SPU_SN_DEFER", "SPU_TAGPROBE", "SPU_JOBREC_PM", 0 };
    const char* e = getenv("PM_NATIVE"); const char* why = e && *e == '0' ? "PM_NATIVE=0" : 0;
    for (int i = 0; diag[i]; i++) if (getenv(diag[i])) why = diag[i];
    if ((e = getenv("PMPROF")) && *e == '1') why = "PMPROF=1";
    if (!spu_ll_native_ok()) why = "the lock-line natives are off";
    if ((e = getenv("PM_CHECK"))) s_pm_check = atoi(e);
    if (!why) g_spu_irq_native = pm_irq;
    fprintf(stderr, "[PMNAT] handwritten job dispatcher: %s%s\n", why ? "off: " : "on", why ? why : "");
    g_pm_native = !why;
    return g_pm_native;
}
PM_INL int pm_gate(spu_context* ctx)
{
    if (__builtin_expect(g_pm_native <= 0, 0)) { if (g_pm_native == 0 || !pm_on_init(ctx)) return 0; }
    if (__builtin_expect(t_pm_lab_off, 0)) return 0;
    return !g_ab_mask && !(g_abx & 0x400000) && !g_yz_lockstep_on && !g_spu_pmslow_pct && g_ftl_line + 1u <= 1u && !g_barrier_sync_watch &&
           !g_spu_async_task_tls && g_spu_wrch_fast_pub > 0 && !g_spu_tlc_slow && vm_base && ctx->mfc_tagc && ctx->mfc_tagc_owner == (const void*)ctx;
}
/* a run may start natively: no audit area, and the chain and instance lines are ones the runtime has reserved before */
PM_INL int pm_run_ok(spu_context* ctx)
{
    t_pm_lab_off = __builtin_expect(g_lab_sw & 1, 0);              /* only here: a run is all ours or all the original's */
    return pm_gate(ctx) && ctx->gpr[4]._u32[0] == 0 && spu_ll_line_ok(ctx->gpr[4]._u32[1] & ~127u) && spu_ll_line_ok(pm_r(ctx->ls, 0x1C4) & ~127u);
}
#define PM_HOOK_MAIN(ctx) do { if (pm_run_ok(ctx)) { pm_run(ctx); return; } } while (0)
#define PM_HOOK_NEXT(ctx) do { if (pm_gate(ctx)) { pm_next(ctx); SPU_RET_REG(ctx, 0); } } while (0)
#define PM_HOOK_MORE(ctx) do { if (pm_gate(ctx)) {                                                                     \
        const uint32_t p_ = (ctx)->gpr[3]._u32[0], s_ = pm_r((ctx)->ls, PM_RUN);                                         \
        if (!(p_ & 7u)) {                                                                                               \
            for (;;) {                                                                                                  \
                while (!pm_tag((ctx), 8u)) ;                                                                            \
                if (pm_commands((ctx), s_ ? s_ - 1 : 2u, s_, p_)) break;                                                \
                pm_events(ctx);                                                                                         \
                if (!(pm_r((ctx)->ls, PM_STORE) & 0x8000u)) pm_store(ctx);                                              \
            }                                                                                                           \
            while (!pm_tag((ctx), 4u)) ;                                                                                \
            if (t_pm_exact) (ctx)->int_enable = 0;   /* (the original goes back to the job with interrupts off) */      \
            pm_leave(ctx); SPU_RET_REG(ctx, 0); } } } while (0)
#define PM_HOOK_OUT(ctx) do { if (pm_gate(ctx)) { uint32_t o_[4]; const u128 e_ = (ctx)->gpr[4];                          \
        if (pm_buffer((ctx), e_._u32[0], (ctx)->gpr[5]._u32[0], (ctx)->gpr[6]._u32[0], o_)) {                            \
            u128 r_; r_._u32[0] = o_[0]; r_._u32[1] = o_[1]; r_._u32[2] = o_[2]; r_._u32[3] = o_[3]; \
            (ctx)->gpr[3] = r_; SPU_RET_REG(ctx, 0); } } } while (0)
#define PM_HOOK_OUTLIST(ctx) do { if (pm_gate(ctx)) {                                                                  \
        const uint32_t p_ = (ctx)->gpr[3]._u32[0] & SPU_LS_MASK & ~15u; const uint32_t n_ = (ctx)->gpr[4]._u32[0]; uint32_t i_ = 0;   \
        if (pm_outlist_ok((ctx), p_, n_)) {                                                                             \
            do { uint32_t o_[4]; const uint32_t a_ = p_ + 16 * i_;                                                      \
                pm_buffer((ctx), pm_r((ctx)->ls, a_), pm_r((ctx)->ls, a_ + 4), pm_r((ctx)->ls, a_ + 8), o_);            \
                pm_w4((ctx)->ls, a_, o_[0], o_[1], o_[2], o_[3]); } while (++i_ != n_);                                 \
            SPU_RET_REG(ctx, 0); } } } while (0)
/* none of the listed buffers is one that was handed on (those go the original's way) */
static int pm_outlist_ok(spu_context* ctx, uint32_t p, uint32_t n)
{
    const uint8_t* const ls = ctx->ls;
    if (n == 0 || n > 64 || p + 16 * n > SPU_LS_SIZE) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t S = pm_r(ls, PM_SETS + 64 * pm_r(ls, PM_RUN) + 4 * pm_r(ls, p + 16 * i));
        if (pm_r(ls, PM_RECS + 8 * ((S & 255u) + ls[(PM_LMAP + (S & 255u) + pm_r(ls, p + 16 * i + 4)) & SPU_LS_MASK])) & 0x10000000u) return 0;
    }
    return 1;
}
#define PM_HOOK_FREE(ctx) do { if (pm_gate(ctx)) {                                                                     \
        pm_free((ctx), (ctx)->gpr[4]._u32[0], (ctx)->gpr[5]._u32[0]); pm_leave(ctx); SPU_RET_REG(ctx, 0); } } while (0)
#define PM_HOOK_FREELIST(ctx) do { if (pm_gate(ctx)) {                                                                 \
        const uint32_t p_ = (ctx)->gpr[3]._u32[0], n_ = (ctx)->gpr[4]._u32[0]; uint32_t i_ = 0;                          \
        if (n_ && n_ <= 64) { do { const uint32_t a_ = (p_ + 2 * i_) & SPU_LS_MASK, b_ = (a_ & ~15u) | ((a_ + 1) & 15u);  \
                const uint32_t set_ = (ctx)->ls[a_], idx_ = (ctx)->ls[b_]; pm_free((ctx), set_, idx_); } while (++i_ != n_);   \
            pm_leave(ctx); SPU_RET_REG(ctx, 0); } } } while (0)
#endif

/* spu_dmalane.h -- v300 SPU_DMA_LANE: inline DMA issue and tag wait for lifted SPU code.
 *
 * Rail profile (2026-12-13): the w6 job issues ~2.5 M DMAs per second, each a plain GET/PUT of <= 128 bytes, and
 * spends ~18 % of its lane time on them. A command used to go spu_wrch -> spu_wrch_impl -> channel_is_mfc ->
 * spu_mfc_atomic -> mfc_for -> mfc_channel_write -> mfc_submit -> mfc_do_transfer -> mfc_do_transfer_fast ->
 * spu_overlay_note_get, with env gates, a TLS repeat breaker and the LANEPROF clock on the way, and the tag wait
 * that follows (wrch MFC_WrTagUpdate + rdch MFC_RdTagStat) took the same long road twice more.
 *
 * The lane does the work in the lifted code itself:
 *   MFC_Cmd GET/PUT (0x20-0x23, 0x40-0x43, no list, no atomic): the same validation, committed-page test, copy,
 *     coherent PUT (reserved-line lock + notify), GCM put hook, overlay tracking and stride prefetch as
 *     mfc_do_transfer_fast, and the same tag bookkeeping as mfc_submit.
 *   MFC_WrTagUpdate: tag status = completed & mask (what mfc_tag_wait returns, the DMA being synchronous).
 *   MFC_RdTagStat:   the stored tag status.
 * Anything the lane does not reproduce exactly falls through to the old path before it has changed any state:
 *   - list commands, atomics, barrier/sync, and commands the hardware rules reject (logged there);
 *   - LS overflow, a page not yet in the committed bitmap, a PUT below 0x10000, RSX memory (0xC...);
 *   - a tag with a parked list, the cri images, the YDKJ/LBP probes (image 2 LS 0xC00, LS 0xA00);
 *   - any PS3_AB phase, the FTL and barrier-sync watches, the FIOS async task;
 *   - a tag update that raises the tag event (event mask bit 0).
 * Dropped on the lane: the per-thread "256 identical transfers" breaker (it has never fired in an inFamous run)
 * and the LANEPROF dma/rdch/wrch accounting (lane DMAs count as lifted time).
 * SPU_DMA_LANE=0 -> old path; the lane also stays off when the old fast paths are off (SPU_DMA_FAST=0,
 * SPU_WRCH_FAST=0), a channel diagnostic is set (SPU_CHHIST, SPU_POLLTRACE, SPU_TAGPROBE), or SPURS_WKL_SLOW.
 * [DMALANE] (every 10 s with SPU_DMA_LANE_STAT=1): lane hits and fallbacks. */
#ifndef SPU_DMALANE_H
#define SPU_DMALANE_H

#define SPU_DMALANE_TLS SPU_THREAD_LOCAL

SPU_GATE unsigned g_spu_rtslow_pct = 0;     /* local: SPU_RT_SLOW=<pct> (spu_laneprof.h spu_rts_spin), read in spu_dmalane_init */
SPU_GATE int g_spu_dma_lane = -1;            /* -1 = not initialised (spu_wrch's first call), 0 off, 1 on */
extern uint8_t* vm_base;
extern uint8_t  g_vm_page_bitmap[65536 / 8];
extern unsigned char s_coh_bitmap[];         /* spu_coherency.c */
extern volatile int  s_coh_armed;
extern volatile int  g_ab_mask;
extern int  g_spu_dmastat_enabled;
extern int  g_spu_pmprof;                    /* local PMPROF (spu_laneprof.h) */
void spu_pmprof_dma(int get, uint32_t lsa, const uint8_t* ls, const uint8_t* ea, uint32_t size);
extern volatile int g_spu_llrec_on;          /* local: lock-line native check (spu_llrec.h): GETs recorded / replayed */
int  spu_llrec_get(spu_context* ctx, uint32_t ea, uint8_t* ls, const uint8_t* mem, uint32_t size);
typedef struct spu_dmastat_tls {
    unsigned long long n_get, n_put, b_get, b_put, n_small, n_resv, n_list, n_ops;
} spu_dmastat_tls;
extern SPU_THREAD_LOCAL spu_dmastat_tls g_spu_dmastat;
void spu_dmastat_flush(void);
extern volatile uint32_t g_ftl_line;
extern SPU_DMALANE_TLS int g_spu_async_task_tls;
extern int  g_v246c_dmapf;
extern int  g_spu_ovl_small_skip;            /* spu_channels.c: 1 = a GET < 512 bytes needs no overlay check */
extern volatile int g_occ_live;
extern void (*g_spu_put_hook)(uint32_t ea, uint32_t size);
extern uint32_t g_barrier_sync_watch;
void spu_overlay_note_get(spu_context*, uint32_t, const uint8_t*, uint32_t);
void spu_coh_notify_write_except(uint32_t, const void*);
void spu_lockline_lock(void);
void spu_lockline_unlock(void);
void spu_lockline_lock_ea(uint32_t);
void spu_lockline_unlock_ea(uint32_t);
void spu_dmalane_stat(int hit);
extern int g_spu_dma_lane_stat;
typedef struct spu_dmalane_pf { uint32_t last_ea; int32_t stride; } spu_dmalane_pf;
extern SPU_DMALANE_TLS spu_dmalane_pf g_spu_dmalane_pf;

#include "ps3emu/ps3_lab.h"
static inline __attribute__((always_inline)) void spu_dmalane_copy(uint8_t* d, const uint8_t* s, uint32_t n)
{
    switch (n) {
    case 128: __builtin_memcpy(d + 112, s + 112, 16); /* fallthrough */
    case 112: __builtin_memcpy(d +  96, s +  96, 16); /* fallthrough */
    case  96: __builtin_memcpy(d +  80, s +  80, 16); /* fallthrough */
    case  80: __builtin_memcpy(d +  64, s +  64, 16); /* fallthrough */
    case  64: __builtin_memcpy(d +  48, s +  48, 16); /* fallthrough */
    case  48: __builtin_memcpy(d +  32, s +  32, 16); /* fallthrough */
    case  32: __builtin_memcpy(d +  16, s +  16, 16); /* fallthrough */
    case  16: __builtin_memcpy(d, s, 16); return;
    case   8: __builtin_memcpy(d, s, 8); return;
    case   4: __builtin_memcpy(d, s, 4); return;
    case   2: __builtin_memcpy(d, s, 2); return;
    case   1: *d = *s; return;
    default:  memcpy(d, s, n); return;
    }
}

static inline __attribute__((always_inline)) int spu_dmalane_reserved(uint32_t a)
{
    const uint32_t line = a >> 7;
    return (s_coh_bitmap[line >> 3] >> (line & 7)) & 1u;
}

/* 1 = done (state updated exactly as the old path would), 0 = not taken, nothing changed. */
static inline __attribute__((always_inline)) int spu_dmalane_cmd(spu_context* ctx, uint32_t cmd)
{
    PS3_LAB_POINT();   /* LIVE_AB */
    const uint32_t kind = cmd & ~3u;
    if (kind != 0x40u && kind != 0x20u) return 0;
    uint32_t* const tc = ctx->mfc_tagc;
    const uint32_t size = ctx->mfc_size, rlsa = ctx->mfc_lsa, ea = ctx->mfc_eal;
    const uint32_t tag = ctx->mfc_tag & 31u;
    const uint32_t lsa = rlsa & SPU_LS_MASK;
    if (__builtin_expect(!tc || ctx->mfc_tagc_owner != (const void*)ctx || size - 1u >= 0x4000u || (size >= 16u && (size & 15u)) ||
                         ((rlsa ^ ea) & 15u) || lsa + size > SPU_LS_SIZE ||
                         (uint64_t)ea + size > 0x100000000ull || (ea >> 28) == 0xCu ||
                         (kind == 0x20u && ea < 0x10000u) ||
                         ((ctx->list_stall_mask >> tag) & 1u) ||
                         ctx->image_id == 2 || ctx->image_id == 22 || ctx->image_id == 23 || lsa == 0xA00u ||
                         g_ab_mask ||
                         g_ftl_line + 1u > 1u || g_barrier_sync_watch || g_spu_async_task_tls, 0))
        return 0;
    {   const uint32_t p0 = ea >> 16, p1 = (ea + size - 1u) >> 16;
        if (!((g_vm_page_bitmap[p0 >> 3] >> (p0 & 7)) & 1) || !((g_vm_page_bitmap[p1 >> 3] >> (p1 & 7)) & 1))
            return 0; }
    uint8_t* const ls_ptr = &ctx->ls[lsa];
    uint8_t* const ea_ptr = vm_base + ea;
    const int dmastat = __builtin_expect(g_spu_dmastat_enabled, 0);   /* [DMASTAT] counts, as mfc_do_transfer_fast */
    spu_dmastat_tls* const st = dmastat ? &g_spu_dmastat : 0;
    if (dmastat && size <= 128u) st->n_small++;
    if (kind == 0x40u) {
        if (dmastat) { st->n_get++; st->b_get += size; }
        if (__builtin_expect(g_v246c_dmapf & 2, 0)) {   /* v246C stride prefetch (V246C_DMAPF_PHASE needs PS3_AB: off here) */
            spu_dmalane_pf* pt = &g_spu_dmalane_pf;
            const int32_t d = (int32_t)(ea - pt->last_ea);
            if (d == pt->stride && d != 0 && d >= -65536 && d <= 65536) {
                uintptr_t a = (uintptr_t)(vm_base + (uint32_t)(ea + (uint32_t)d)) & ~(uintptr_t)63;
                const uintptr_t e = (uintptr_t)(vm_base + (uint32_t)(ea + (uint32_t)d)) + (size > 512u ? 512u : size);
                for (; a < e; a += 64) __builtin_prefetch((const void*)a, 0, 3);
            }
            pt->stride = d; pt->last_ea = ea;
        }
        if (__builtin_expect(g_spu_pmprof > 0, 0)) spu_pmprof_dma(1, lsa, ls_ptr, ea_ptr, size);   /* local PMPROF (before the copy) */
        if (!__builtin_expect(g_spu_llrec_on, 0) || !spu_llrec_get(ctx, ea, ls_ptr, ea_ptr, size))
            spu_dmalane_copy(ls_ptr, ea_ptr, size);
        if (size >= 512u || !g_spu_ovl_small_skip || g_occ_live > 0 ||
            ctx->resident_code[0].image_id || ctx->resident_code[1].image_id ||
            ctx->resident_code[2].image_id || ctx->resident_code[3].image_id)
            spu_overlay_note_get(ctx, ea, ls_ptr, size);
    } else {
        if (dmastat) { st->n_put++; st->b_put += size; }
        if (__builtin_expect(g_spu_pmprof > 0, 0)) spu_pmprof_dma(0, lsa, ls_ptr, ea_ptr, size);   /* local PMPROF */
        const uint32_t a0 = ea & ~127u, a1 = (ea + size - 1u) & ~127u;
        int span_reserved = 0;
        if (s_coh_armed)
            for (uint32_t a = a0; ; a += 128u) {
                if (spu_dmalane_reserved(a)) { span_reserved = 1; break; }
                if (a == a1) break;
            }
        if (span_reserved) {
            if (dmastat) st->n_resv++;
            if (a0 == a1) spu_lockline_lock_ea(a0); else spu_lockline_lock();
            spu_dmalane_copy(ea_ptr, ls_ptr, size);
            for (uint32_t a = a0; ; a += 128u) {
                if (s_coh_armed && spu_dmalane_reserved(a)) spu_coh_notify_write_except(a, ctx);
                if (a == a1) break;
            }
            if (a0 == a1) spu_lockline_unlock_ea(a0); else spu_lockline_unlock();
        } else {
            spu_dmalane_copy(ea_ptr, ls_ptr, size);
            /* a reservation taken between the scan and the copy: the old path rescans after its copy too */
            if (s_coh_armed)
                for (uint32_t a = a0; ; a += 128u) {
                    if (spu_dmalane_reserved(a)) {
                        spu_lockline_lock_ea(a);
                        spu_coh_notify_write_except(a, ctx);
                        spu_lockline_unlock_ea(a);
                    }
                    if (a == a1) break;
                }
        }
        if (g_spu_put_hook) g_spu_put_hook(ea, size);
    }
    if (dmastat && __builtin_expect((++st->n_ops & 0x3FFFu) == 0, 0)) spu_dmastat_flush();
    *tc |= 1u << tag;   /* mfc_submit: clear, transfer, set (no parked list on this tag) */
    if (__builtin_expect(g_spu_dma_lane_stat, 0)) spu_dmalane_stat(1);
    return 1;
}

/* MFC_WrTagUpdate: 1 = done. Falls back when the update must raise the tag event. */
static inline __attribute__((always_inline)) int spu_dmalane_tagupd(spu_context* ctx, uint32_t v)
{
    const uint32_t* const tc = ctx->mfc_tagc;
    if (!tc || ctx->mfc_tagc_owner != (const void*)ctx || (v != 0 && (ctx->event_mask & 1u)) || g_ab_mask) return 0;
    ctx->mfc_tag_status = *tc & ctx->mfc_tag_mask;
    return 1;
}
#endif

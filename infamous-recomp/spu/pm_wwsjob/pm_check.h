/* local: checks of pm_main.h against the translated dispatcher.
 *
 * In game, PM_CHECK=<n>: every n-th job header is processed twice from the same local store: by pm_header (at the
 * original's pace) and by the translated code (0x2DB8). The dispatcher's data (0xC00..0x14E0) and the DMA state must
 * come out the same; the translated result stays. Doing it twice is harmless: the transfers are job inputs coming in
 * and finished outputs going out, the same bytes both times.
 * Offline: pm_sim.h. */
#ifndef PM_CHECK_H
#define PM_CHECK_H
#include <stddef.h>
static int s_pm_check; static volatile long s_pmc_n, s_pmc_bad, s_pmc_done;
void pm_wwsjob_rc_spu_func_00002DB8(spu_context* ctx);

#define PM_CTX_A offsetof(spu_context, ls_store)
#define PM_CTX_B (PM_CTX_A + SPU_LS_SIZE)
typedef struct { uint8_t a[PM_CTX_A], b[sizeof(spu_context) - PM_CTX_B], ls[SPU_LS_SIZE]; uint32_t tagc; } pm_snap;
static void pm_snap_take(pm_snap* s, const spu_context* ctx)
{
    memcpy(s->a, ctx, PM_CTX_A); memcpy(s->b, (const uint8_t*)ctx + PM_CTX_B, sizeof s->b); memcpy(s->ls, ctx->ls, SPU_LS_SIZE);
    s->tagc = *(const uint32_t*)ctx->mfc_tagc;
}
static void pm_snap_put(const pm_snap* s, spu_context* ctx)
{
    memcpy(ctx, s->a, PM_CTX_A); memcpy((uint8_t*)ctx + PM_CTX_B, s->b, sizeof s->b); memcpy(ctx->ls, s->ls, SPU_LS_SIZE);
    *(uint32_t*)ctx->mfc_tagc = s->tagc;
}
/* words nothing reads: scratch of the original, and the words after a value it stores with whole quadwords */
static int pm_scratch(uint32_t a)
{
    const uint32_t q = a & ~15u;
    if (q == PM_FREEREC || q == PM_FREECNT || q == PM_TAGS || q == 0x1310u || q == PM_CODE) return a != q;
    return a >= 0x14E0u || q == 0x1350u;
}
/* compare the dispatcher's words; logs the first few. 1 = the same */
static int pm_same(const uint8_t* nat, const uint8_t* org, const char* what, long id, int quiet)
{
    int nb = 0;
    if (!memcmp(nat + 0xC00, org + 0xC00, 0x14E0 - 0xC00)) return 1;
    for (uint32_t a = 0xC00; a < 0x14E0; a += 4)
        if (!pm_scratch(a) && memcmp(nat + a, org + a, 4)) {
            if (nb++ < 6 && !quiet) fprintf(stderr, "[PMNAT] %s %ld: LS %04X handwritten %08X original %08X\n", what, id, a, pm_r(nat, a), pm_r(org, a));
        }
    return nb == 0;
}
static __attribute__((noinline, cold)) void pm_header_checked(spu_context* ctx)
{
    const long n = __atomic_add_fetch(&s_pmc_n, 1, __ATOMIC_RELAXED);
    static SPU_THREAD_LOCAL pm_snap *s0, *s1;
    if (n % s_pm_check) { pm_header(ctx); return; }
    if (!s0 && (!(s0 = (pm_snap*)malloc(sizeof *s0)) || !(s1 = (pm_snap*)malloc(sizeof *s1)))) { pm_header(ctx); return; }
    const int32_t ie = ctx->int_enable;
    ctx->int_enable = 0;
    pm_snap_take(s0, ctx);
    t_pm_exact = 1; pm_header(ctx); t_pm_exact = 0;
    pm_snap_take(s1, ctx);
    pm_snap_put(s0, ctx);
    ctx->gpr[0] = spu_link(0x2C78);
    { const int32_t si = (int32_t)ctx->image_id; ctx->host_depth++; pm_wwsjob_rc_spu_func_00002DB8(ctx); spu_drain_call(ctx, 0x2C78); ctx->host_depth--; spu_img_restore(ctx, si); }
    ctx->int_enable = ie;
    const spu_context* const c1 = (const spu_context*)(const void*)s1->a;   /* only the fields before the local store */
    (void)c1;
    int ok = pm_same(s1->ls, ctx->ls, "header", n, s_pmc_bad > 20);
    if (s1->tagc != *(const uint32_t*)ctx->mfc_tagc) { ok = 0; fprintf(stderr, "[PMNAT] header %ld: finished tags %08X original %08X\n", n, s1->tagc, *(const uint32_t*)ctx->mfc_tagc); }
    if (!ok) __atomic_add_fetch(&s_pmc_bad, 1, __ATOMIC_RELAXED);
    const long d = __atomic_add_fetch(&s_pmc_done, 1, __ATOMIC_RELAXED);
    if (d == 1 || (d & 4095) == 0) fprintf(stderr, "[PMNAT] %ld job headers compared with the original, %ld different\n", d, s_pmc_bad);
}
#endif

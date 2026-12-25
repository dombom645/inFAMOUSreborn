/* local: handwritten natives for pm_wwsjob, the WWS job policy module (the SPURS dispatcher every job runs under).
 * Hooked by ps3recomp/tools/spu_natives_apply.py; on with SPU_NATIVE=1, checked in game with SPU_NATIVE=2
 * (runtime/spu/spu_native.h, "lock-line natives"). One off: SPU_NATIVE_OFF=nat_pm_xchg8 (or _cas8, _claim).
 * Critical path: SPURS_PM_SLOW pair 2026-12-15, this module 2x slower = -17% fps.
 * PMPROF=2 sampler, the hottest dispatcher code (ms per frame of lane time): the three lock-line helpers below, which
 * an idle lane runs on every poll (0x3038: claim; none -> xchg8 its flag byte to 0; claim again; a job turned up ->
 * cas8 the flag back):
 *     0x3688 xchg8   4.45 (its GETLLAR loop 0x36C8)
 *     0x2418 claim   3.36 + 1.16 + 0.36 + 0.32 (0x242C, 0x25A4, 0x2508, 0x24D0)
 *     0x35E0 cas8
 * Each native keeps every register the lifted function leaves (the check compares all 128), so the same vector
 * helpers compute them; the control flow is plain C, one call instead of chunk hops, and the line ops are the
 * runtime's lean ones (spu_ll_rmw holds xchg8's / cas8's line under its lock from read to commit).
 * ATOMIC 0x00003688 nat_pm_xchg8 0
 * ATOMIC 0x000035E0 nat_pm_cas8 0
 * ATOMIC 0x00002418 nat_pm_claim 6
 * The whole dispatcher (pm_main.h, 2026-12-24); the three above remain for the runs it declines:
 * INJECT 0x00002BF0 PM_HOOK_MAIN
 * INJECT 0x000017F0 PM_HOOK_NEXT
 * INJECT 0x00001700 PM_HOOK_MORE
 * INJECT 0x00001770 PM_HOOK_OUTLIST
 * INJECT 0x00002F30 PM_HOOK_OUT
 * INJECT 0x00001AE8 PM_HOOK_FREE
 * INJECT 0x00001B08 PM_HOOK_FREELIST
 */
#include "spu_native.h"

/* ---- 0x3688 xchg8 ----
 * r3 = address of a byte, r4 = the new byte (preferred slot). The line is at word 1 of the quadword at LS 0x1C0
 * (word 0 = EAH); the byte is byte (r3 & 15) of the line's first quadword. Swaps it in (GETLLAR / PUTLLC through
 * LS 0x100 until the PUTLLC succeeds) and returns the old byte in r3. Linked through r0. */
typedef struct { u128 r4, r5, r13, r14, r16, r17, r18; uint32_t st, put_st; } pm_xchg8_regs;
static int pm_xchg8_body(spu_context* ctx, void* a)
{
    pm_xchg8_regs* x = (pm_xchg8_regs*)a;
    uint8_t* spu_rc_ls = ctx->ls;
    x->st = ctx->atomic_stat;                                 /* rdch MFC_RdAtomicStat after the GETLLAR -> r2 */
    x->r18 = spu_ls_read128(ctx, 0x100);
    x->r17 = spu_rotqby(x->r18, x->r14);                      /* the old byte to the preferred byte */
    x->r16 = spu_shufb(x->r4, x->r18, x->r13);                /* the new byte into its place */
    x->r5 = spu_andi(x->r17, 255);
    spu_ls_write128(ctx, 0x100, x->r16);
    return 1;                                                 /* always PUTLLC */
}
static inline __attribute__((always_inline)) int pm_xchg8_run(spu_context* ctx, int dry)
{
    if (!spu_ll_gate(ctx)) return 0;
    uint8_t* spu_rc_ls = ctx->ls;
    const u128 r1 = ctx->gpr[1], r3 = ctx->gpr[3];
    const u128 q = spu_ls_read128(ctx, 0x1C0);                /* r9: EAH, EAL */
    const u128 eal = spu_shlqbyi(q, 4);                       /* r11 */
    const uint32_t ea = spu__p32(eal) & ~127u;
    if (!dry && !spu_ll_line_ok(ea)) return 0;
    pm_xchg8_regs x;
    x.r4 = ctx->gpr[4]; x.r13 = spu_cbx(r1, r3); x.r14 = spu_ai(r3, -3); x.put_st = 0;
    ctx->mfc_lsa = 256; ctx->mfc_eah = spu__p32(q); ctx->mfc_eal = spu__p32(eal); ctx->mfc_size = 128; ctx->mfc_tag = 0;
    spu_ll_rmw(ctx, ea, 0x100, dry, pm_xchg8_body, &x, &x.put_st);
    ctx->gpr[2] = spu_make_preferred_u32(x.st);
    ctx->gpr[3] = x.r5; ctx->gpr[5] = x.r5;
    ctx->gpr[6] = spu_fsmbi(0x0); ctx->gpr[7] = spu_il(128); ctx->gpr[8] = spu_il(256);
    ctx->gpr[9] = q; ctx->gpr[10] = spu_il(180); ctx->gpr[11] = eal; ctx->gpr[12] = spu_il(208);
    ctx->gpr[13] = x.r13; ctx->gpr[14] = x.r14;
    ctx->gpr[15] = spu_make_preferred_u32(x.put_st);          /* the last PUTLLC's status (0) */
    ctx->gpr[16] = x.r16; ctx->gpr[17] = x.r17; ctx->gpr[18] = x.r18;
    return 1;
}

/* ---- 0x35E0 cas8 ----
 * r3 = address of a byte, r4 = the expected byte, r5 = the new one. Same line and byte as xchg8. If the byte is the
 * expected one, swaps in the new one (PUTLLC, from the GETLLAR again while it fails); either way returns the byte it
 * read in r3. A mismatch issues no PUTLLC and keeps the GETLLAR's reservation. Linked through r0. */
typedef struct { u128 r3, r4, r5, r6, r14, r15, r16, r17, r18, r19; uint32_t st, put_st, puts, last; } pm_cas8_regs;
static int pm_cas8_body(spu_context* ctx, void* a)
{
    pm_cas8_regs* x = (pm_cas8_regs*)a;
    uint8_t* spu_rc_ls = ctx->ls;
    if (x->puts) x->r19 = spu_make_preferred_u32(x->put_st);  /* rdch after the PUTLLC that failed -> r19 */
    x->st = ctx->atomic_stat;
    x->r18 = spu_ls_read128(ctx, 0x100);
    x->r17 = spu_rotqby(x->r18, x->r14);
    x->r6 = spu_shufb(x->r5, x->r18, x->r15);
    x->r3 = spu_andi(x->r17, 255);
    x->r16 = spu_ceq(x->r3, x->r4);
    if (spu__p32(x->r16) == 0) return x->last = 0;            /* not the expected byte: no PUTLLC */
    spu_ls_write128(ctx, 0x100, x->r6);
    x->puts++;
    return x->last = 1;
}
static inline __attribute__((always_inline)) int pm_cas8_run(spu_context* ctx, int dry)
{
    if (!spu_ll_gate(ctx)) return 0;
    uint8_t* spu_rc_ls = ctx->ls;
    const u128 r1 = ctx->gpr[1], r3 = ctx->gpr[3];
    const u128 q = spu_ls_read128(ctx, 0x1C0);                /* r10 */
    const u128 eal = spu_shlqbyi(q, 4);                       /* r12 */
    const uint32_t ea = spu__p32(eal) & ~127u;
    if (!dry && !spu_ll_line_ok(ea)) return 0;
    pm_cas8_regs x;
    x.r4 = ctx->gpr[4]; x.r5 = ctx->gpr[5]; x.r19 = ctx->gpr[19];
    x.r15 = spu_cbx(r1, r3); x.r14 = spu_ai(r3, -3); x.put_st = 0; x.puts = 0; x.last = 0;
    ctx->mfc_lsa = 256; ctx->mfc_eah = spu__p32(q); ctx->mfc_eal = spu__p32(eal); ctx->mfc_size = 128; ctx->mfc_tag = 0;
    spu_ll_rmw(ctx, ea, 0x100, dry, pm_cas8_body, &x, &x.put_st);
    if (x.last) x.r19 = spu_make_preferred_u32(x.put_st);   /* ended on the PUTLLC that succeeded */
    ctx->gpr[2] = spu_make_preferred_u32(x.st);
    ctx->gpr[3] = x.r3; ctx->gpr[6] = x.r6;
    ctx->gpr[7] = spu_fsmbi(0x0); ctx->gpr[8] = spu_il(128); ctx->gpr[9] = spu_il(256);
    ctx->gpr[10] = q; ctx->gpr[11] = spu_il(180); ctx->gpr[12] = eal; ctx->gpr[13] = spu_il(208);
    ctx->gpr[14] = x.r14; ctx->gpr[15] = x.r15;
    ctx->gpr[16] = x.r16; ctx->gpr[17] = x.r17; ctx->gpr[18] = x.r18; ctx->gpr[19] = x.r19;
    return 1;
}

/* ---- 0x2418 claim ----
 * r3 = EA of the job chain's header line, r4 = this lane's index. GETLLARs the header into LS 0x80; its word 2 is
 * the chain position, word 0x30.. the command list's EA. The command line is cached at LS 0xD00 (its EA at 0x14A0,
 * the header quadword it was fetched under at 0x14B0) and fetched again with a GET when either changed. Then by the
 * command's halfword:
 *   0  end of the list: clear the cache tags, return r3 = 0 (no PUTLLC; the reservation stays)
 *   1  a job: this lane's slot in the header (the selb / shufb mix of its count) -> PUTLLC; retry while it fails
 *   3  PUTLLC the header and walk on (from the GETLLAR)
 *   4  bump the position (word 2 + the command's operand) in the header, PUTLLC, walk on
 *   *  a sync: GET 16 bytes at the operand; if its halfword is set return r3 = 0, else as 3
 * Returns r3 = the command (rotated), r4, r5 and r50..r73 as the lifted code leaves them. Linked through r6. */
static inline __attribute__((always_inline)) int pm_claim_run(spu_context* ctx, int dry)
{
    if (!spu_ll_gate(ctx)) return 0;
    uint8_t* spu_rc_ls = ctx->ls;
    const u128 r1 = ctx->gpr[1];
    u128 r3 = ctx->gpr[3], r4 = ctx->gpr[4], r5 = ctx->gpr[5];
    const u128 r50 = spu_ila(0x80), r51 = spu_fsmbi(0x0), r52 = spu_ori(r3, 0), r53 = spu_fsmbi(0x3000), r54 = spu_a(r4, r4);
    const uint32_t ea = spu__p32(r52) & ~127u, lsa = spu__p32(r50);
    if (!dry && !spu_ll_line_ok(ea)) return 0;
    u128 r55, r56, r57, r58, r59, r60, r61, r62, r63, r64, r65, r66, r67, r68, r69, r70, r71, r72, r73;
    for (;;) {
        /* 0x242C: GETLLAR the header */
        ctx->mfc_lsa = spu__p32(r50);
        r3 = spu_il(208);
        ctx->mfc_eal = spu__p32(r52);
        r55 = spu_il(128);
        if (spu_ll_getllar(ctx, ea, lsa, dry)) return 1;     /* dry run off the record: the check reports it */
        spu_rc_ls = ctx->ls;
        r3 = spu_ila(0xD00);
        r4 = spu_make_preferred_u32(ctx->atomic_stat);
        r56 = spu_ls_read128(ctx, spu__p32(r50) + 0x0);
        r4 = spu_ls_read128(ctx, spu__p32(r50) + 0x30);
        r5 = spu_rotqbyi(r56, 8);
        r57 = spu_ls_read128(ctx, 0x14B0);
        r58 = spu_shli(r5, 4);
        r59 = spu_chd(r1, 0);
        r60 = spu_shli(r5, 2);
        r60 = spu_rotqby(r4, r60);
        r4 = spu_ceq(r57, r56);
        r57 = spu_ls_read128(ctx, spu__p32(r58) + 0xC0);
        r61 = spu_il(8);
        r62 = spu_ls_read128(ctx, 0x14A0);
        r63 = spu_il(64);
        r64 = spu_chd(r54, 4);
        r65 = spu_il(256);
        r66 = spu_ai(r54, 2);
        r67 = spu_il(2);
        r68 = spu_rotqbyi(r4, 12);
        r4 = spu_and(r53, r57);
        r69 = spu_roti(r57, 16);
        r70 = spu_shli(r4, 3);
        r66 = spu_rotqby(r57, r66);
        r71 = spu_il(180);
        r72 = spu_ahi(r4, 1);
        r73 = spu_clgth(r66, r4);
        r60 = spu_a(r70, r60);
        r66 = spu_selb(r66, r4, r73);
        r70 = spu_andi(r60, -128);
        r73 = spu_clgth(r69, r72);
        r62 = spu_ceq(r70, r62);
        r60 = spu_andi(r60, 127);
        r57 = spu_selb(r57, r72, r53);
        if (spu__p32(r68) == 0 || spu__p32(r62) == 0) {
            /* 0x25A4: the header or the command line moved: GET the command line (128 bytes, tag 8) */
            SPU_LLS_ADD(LLS_N_GET, 1);
            spu_wrch(ctx, MFC_LSA, r3);
            spu_wrch(ctx, MFC_EAL, r70);
            spu_wrch(ctx, MFC_Size, r55);
            spu_wrch(ctx, MFC_TagID, r61);
            spu_wrch(ctx, MFC_Cmd, r63);
            spu_wrch(ctx, MFC_WrTagMask, r65);
            spu_wrch(ctx, MFC_WrTagUpdate, r67);
            spu_rc_ls = ctx->ls;
            spu_ls_write128(ctx, 0x14A0, r70);
            spu_ls_write128(ctx, 0x14B0, r56);
            r55 = spu_rdch(ctx, MFC_RdTagStat);
            spu_rc_ls = ctx->ls;
        }
        /* 0x24D0: the command */
        r55 = spu_selb(r72, r69, r73);
        r3 = spu_ls_read128(ctx, spu__p32(r3) + spu__p32(r60));
        r55 = spu_shufb(r55, r57, r59);
        r3 = spu_rotqby(r3, r60);
        r57 = spu_ls_read128(ctx, 0x14D0);
        r59 = spu_ceqhi(r3, 3);
        r60 = spu_ceqhi(r3, 4);
        r62 = spu_rotqbyi(r3, 4);
        r68 = spu_ceqhi(r3, 1);
        if ((uint16_t)spu__p32(r3) == 0) goto end_of_list;
        if ((uint16_t)spu__p32(r59) == 0) {
            if ((uint16_t)spu__p32(r60) != 0) {
                /* 0x2588: command 4, bump the position in the header */
                r57 = spu_fsmbi(0xF);
                r56 = spu_a(r57, r56);
                r57 = spu_fsmbi(0xF0);
                r59 = spu_rotqbyi(r62, 8);
                r56 = spu_selb(r56, r59, r57);
                spu_ls_write128(ctx, spu__p32(r50) + 0x0, r56);
            } else if ((uint16_t)spu__p32(r68) == 0) {
                /* 0x2530: a sync command; 0x14D0 remembers the last one seen */
                r56 = spu_ceq(r57, r62);
                r57 = spu_ila(0x14C0);
                r59 = spu_andi(r62, -16);
                if (spu__p32(r56) == 0) {
                    r56 = spu_il(16);
                    spu_ls_write128(ctx, 0x14D0, r62);
                    SPU_LLS_ADD(LLS_N_GET, 1);
                    spu_wrch(ctx, MFC_LSA, r57);
                    spu_wrch(ctx, MFC_EAL, r59);
                    spu_wrch(ctx, MFC_Size, r56);
                    spu_wrch(ctx, MFC_TagID, r61);
                    spu_wrch(ctx, MFC_Cmd, r63);
                    spu_wrch(ctx, MFC_WrTagMask, r65);
                    spu_wrch(ctx, MFC_WrTagUpdate, r67);
                    r56 = spu_rdch(ctx, MFC_RdTagStat);
                    spu_rc_ls = ctx->ls;
                    r56 = spu_ls_read128(ctx, spu__p32(r57) + 0x0);
                    r57 = spu_ai(r62, 14);
                    r56 = spu_rotqby(r56, r57);
                    if ((uint16_t)spu__p32(r56) != 0) { r3 = spu_il(0); goto end_of_list; }
                }
            } else {
                r55 = spu_shufb(r66, r55, r64);   /* command 1: this lane's slot */
            }
        }
        /* 0x2508: write the slot quadword back and PUTLLC the header */
        spu_ls_write128(ctx, spu__p32(r58) + 0xC0, r55);
        ctx->mfc_lsa = spu__p32(r50);
        ctx->mfc_eal = spu__p32(r52);
        if (spu_ll_putllc(ctx, ea, lsa, dry) < 0) return 1;
        r55 = spu_make_preferred_u32(ctx->atomic_stat);
        if ((uint16_t)spu__p32(r68) == 0) continue;          /* not a job: walk on */
        r55 = spu_andi(r55, 1);
        if (spu__p32(r55) != 0) continue;                    /* the claim lost the line: again */
        spu_ls_write128(ctx, 0x14D0, r51);
        SPU_LLS_ADD(LLS_N_CLAIM_JOB, 1);
        goto out;
    }
end_of_list:   /* 0x257C */
    SPU_LLS_ADD(LLS_N_CLAIM_NONE, 1);
    spu_ls_write128(ctx, 0x14A0, r51);
    spu_ls_write128(ctx, 0x14D0, r51);
out:
    ctx->gpr[3] = r3; ctx->gpr[4] = r4; ctx->gpr[5] = r5;
    ctx->gpr[50] = r50; ctx->gpr[51] = r51; ctx->gpr[52] = r52; ctx->gpr[53] = r53; ctx->gpr[54] = r54;
    ctx->gpr[55] = r55; ctx->gpr[56] = r56; ctx->gpr[57] = r57; ctx->gpr[58] = r58; ctx->gpr[59] = r59;
    ctx->gpr[60] = r60; ctx->gpr[61] = r61; ctx->gpr[62] = r62; ctx->gpr[63] = r63; ctx->gpr[64] = r64;
    ctx->gpr[65] = r65; ctx->gpr[66] = r66; ctx->gpr[67] = r67; ctx->gpr[68] = r68; ctx->gpr[69] = r69;
    ctx->gpr[70] = r70; ctx->gpr[71] = r71; ctx->gpr[72] = r72; ctx->gpr[73] = r73;
    return 1;
}

/* the hooked entry points: with LLSTAT=1, each live call's time and count (spu_llrec.h) */
#define PM_LL_TIMED(NAME, RUN, T, N)                                                              \
    static int NAME(spu_context* ctx, int dry)                                                    \
    {                                                                                             \
        if (__builtin_expect(!g_spu_llstat_on, 1) || dry) return RUN(ctx, dry);                   \
        const unsigned long long t0 = __rdtsc();                                                  \
        const int r = RUN(ctx, dry);                                                              \
        if (r) { spu_llstat* s = spu_llstat_slot(); s->v[T] += __rdtsc() - t0; s->v[N]++; }       \
        return r;                                                                                 \
    }
PM_LL_TIMED(nat_pm_xchg8, pm_xchg8_run, LLS_T_XCHG8, LLS_N_XCHG8)
PM_LL_TIMED(nat_pm_cas8, pm_cas8_run, LLS_T_CAS8, LLS_N_CAS8)
PM_LL_TIMED(nat_pm_claim, pm_claim_run, LLS_T_CLAIM, LLS_N_CLAIM)
#include "pm_main.h"
#include "pm_sim.h"   /* offline test */

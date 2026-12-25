/* local (2026-12-24): the search of w6's command writer for its object's index ranges (0xF560 .. 0xF7E8), by hand.
 *
 * Up to 100 records of 256 bytes stand in main memory; the ones with this object's 8-byte key each give a range of
 * indices, which goes to a list on the stack (from the front, or from the back when the record's byte 8 is set). The
 * original fetches every record whole to look at its key; here the keys are read where they are and only the records
 * that match are fetched. The last record is fetched too, so the buffer ends up as the original leaves it.
 *
 *   record: 0 key (8 bytes)   8 "from the back" (byte)   12 address of the indices   16 end of part 0, 1, .. (u16)
 *   object: 0 records   40 key   768 part   776 whole (byte)   1408 shares   1412 my share
 * E8_RANGES=0: off. */
#pragma once
#include "items2.h"

static int s_e8_ranges = -1;
static __attribute__((noinline)) int e8_ranges(spu_context* ctx)
{
    if (__builtin_expect(s_e8_ranges < 0, 0)) { const char* e = getenv("E8_RANGES"); s_e8_ranges = !(e && *e == '0'); }
#define R_(i) (ctx->gpr[i]._u32[0])
    if (!s_e8_ranges || (g_lab_sw & 32) || R_(81) || spu_native_mode() != 1) return 0;
    uint8_t* const ls = ctx->ls;
    const uint32_t O = R_(84), buf = R_(80), base = R_(7), n = R_(82), sp = R_(1), tag = R_(108);
    if (n - 1 > 99 || (O & 15u) || (buf & 15u) || (sp & 15u) || (base & 15u) || O > SPU_LS_SIZE - 0x590u || buf > SPU_LS_SIZE - 256u || sp > SPU_LS_SIZE - 0x780u || base >= 0xBFFF0000u || tag > 31u) return 0;
    if (R_(98) != 1u << tag || R_(97) != 1u << tag || !(buf + 256 <= O || O + 0x590 <= buf)) return 0;
    const int part = (int)d4_r32(ls + O + 768), whole = ls[O + 776]; const uint32_t shares = d4_r32(ls + O + 1408), mine = d4_r32(ls + O + 1412);
    if (part < 0 || part > 119 || (!whole && shares - 1 > 0xFFFFu)) return 0;
    const int fast = e8_dma_ok(ctx, 0);
    if (!fast || (ctx->resident_code[0].image_id | ctx->resident_code[1].image_id | ctx->resident_code[2].image_id | ctx->resident_code[3].image_id)) return 0;
    if (!e8_mapped(base) || !e8_mapped(base + 256 * n - 1)) return 0;   /* 25 KB: no more than two pages of 64 KB */
    uint64_t key; memcpy(&key, ls + O + 40, 8);
    const uint8_t* const rec = vm_base + base; uint32_t front = R_(85), back = R_(83);
    if (front > 100 || back > 100) return 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t k; memcpy(&k, rec + 256 * (size_t)i, 8);
        if (__builtin_expect(k != key, 1)) continue;
        e8_copy(ls + buf, rec + 256 * (size_t)i, 256);
        if (__builtin_expect(memcmp(ls + buf, &key, 8) != 0, 0)) continue;   /* changed under our hands: as if fetched later */
        const uint8_t* const r = ls + buf;
        int32_t lo = part > 0 ? (int32_t)d4_r16(r + 16 + 2 * (part - 1)) : 0, hi = (int32_t)d4_r16(r + 16 + 2 * part);
        if (!whole) {   /* an even share of them */
            const int32_t x = (int32_t)((uint32_t)(hi - lo) + shares - 1); const int32_t q = x / (int32_t)shares;
            const int32_t a = (int32_t)((uint32_t)lo + (uint32_t)q * mine); lo = hi > a ? a : hi;
            const int32_t b = lo + q; hi = hi > b ? b : hi;
        }
        if (lo == hi) continue;
        const uint32_t at = d4_r32(r + 12), s = r[8] ? --back : front++;
        const uint32_t lohi[2] = { __builtin_bswap32(at + 12u * (uint32_t)lo), __builtin_bswap32(at + 12u * (uint32_t)hi) };
        memcpy(ls + ((sp + 32 + 608 + 8 * s) & SPU_LS_MASK), lohi, 8);
    }
    e8_get2(ctx, 0, fast, tag, buf, base + 256 * (n - 1), 256); e8_wait2(ctx, 0, fast, tag);
    ctx->int_enable = 1;
    ctx->gpr[81] = spu_make_preferred_u32(n); ctx->gpr[83] = spu_make_preferred_u32(back); ctx->gpr[85] = spu_make_preferred_u32(front); ctx->gpr[53] = ctx->gpr[97];
#undef R_
    return 1;
}
void jobmod_e8de8458194f_eDF40_rc_spu_func_0000F800(spu_context* ctx);
#define E8_RANGES(ctx) do { if (e8_ranges(ctx)) { (ctx)->pc = 0xF800; SPU_XFER(ctx, jobmod_e8de8458194f_eDF40_rc_spu_func_0000F800); } } while (0)

/* local: the command loop of the character job (jobmod_2e6aac472eee, image 202: 0x5E90), by hand.
 * A command is a run of u16: the first one's high byte picks the handler; it gets the next 32 bytes in r4 and r5.
 * 0x10500 + op has the length (u16s), 0x10530 + op * 4 the handler; command 0 ends the list. r3 + 0xF0 = where we are.
 * It calls other functions, so SPU_NATIVE=2 cannot run it twice: it is off there, and checked by the replay's output. */
#pragma once
#include "spu_ibf.h"
#include "ops.h"
static spu_ibf_fn jobmod_2e6aac472eee_eC2C0_ibf_find(uint32_t pc, uint32_t* c);
static SPU_THREAD_LOCAL uint32_t s_cmd_ibf[48];

static __attribute__((noinline, cold)) uint64_t cmd_offs(void)      /* SPU_NATIVE_OFF=nat_c2_<n>: that command lifted */
{
    uint64_t m = 0; char t[24];
    for (int i = 0; i < 48; i++) if (s_c2_ops[i]) { snprintf(t, sizeof t, "nat_c2_%d.", i); if (spu_native_off(t)) m |= 1ull << i; }
    return m;
}
void C2_FN(5E90)(spu_context*);
static int cmd_run(spu_context* ctx)
{
    static uint64_t s_off = ~0ull; if (__builtin_expect(s_off == ~0ull, 0)) s_off = cmd_offs();
    const uint64_t off = s_off;
    uint8_t* ls = ctx->ls;
    const u128 state = ctx->gpr[3], sp = ctx->gpr[1], link = ctx->gpr[0];
    const uint32_t st = state._u32[0] & SPU_LS_MASK, top = sp._u32[0] & SPU_LS_MASK;
    if ((st & 15) || (top & 15) || top < 0x1000) return 0;
    d4_wq(ls + top + 16, _mm_loadu_si128((const __m128i*)&link)); d4_wq(ls + top - 272, _mm_loadu_si128((const __m128i*)&sp));
    uint32_t at = d4_r32(ls + st + 0x1C0) + 2;
    const uint32_t w = __builtin_bswap32(at); memcpy(ls + st + 0xF0, &w, 4);
    for (int i = 0; i < 4; i++) ctx->gpr[1]._u32[i] = sp._u32[i] - 272;
    for (;;) {
        const uint8_t* c = ls + (at & SPU_LS_MASK); const uint32_t op = c[0];
        const uint32_t to = d4_r32(ls + ((0x10530 + op * 4) & SPU_LS_MASK));
        ctx->gpr[3] = state;
        _mm_storeu_si128((__m128i*)&ctx->gpr[4], d4_rq(c)); _mm_storeu_si128((__m128i*)&ctx->gpr[5], d4_rq(c + 16));
        if (op < 48 && s_c2_ops[op] && !(off >> op & 1)) { s_c2_left = 0; s_c2_ops[op](ctx); if (s_c2_left) goto lifted; }
        else { lifted: ctx->gpr[3] = state; ctx->gpr[0] = spu_link(0x6098); const int32_t image = (int32_t)ctx->image_id; ctx->pc = to & SPU_LS_MASK; ctx->host_depth++;
          SPU_IBF_CALL(ctx, s_cmd_ibf[op < 48 ? op : 0], jobmod_2e6aac472eee_eC2C0_ibf_find) spu_drain_call(ctx, 0x6098); ctx->host_depth--; spu_img_restore(ctx, image); }
        at = d4_r32(ls + st + 0xF0) + 2 * ls[0x10500 + op];
        const uint32_t n = __builtin_bswap32(at); memcpy(ls + st + 0xF0, &n, 4);
        if (!op) break;
    }
    ctx->gpr[1] = sp; ctx->gpr[0] = link;
    return 1;
}
#define CMD_ENTER(ctx) do {                                                                        \
        static int _off = -1; if (__builtin_expect(_off < 0, 0)) _off = spu_native_offmask("hand_2e6a_cmds"); \
        if (spu_native_mode() == 1 && !s_spu_nat_busy && !SPU_NATIVE_OFF_NOW(_off) && cmd_run(ctx)) SPU_RET(ctx); } while (0)

/* the job's start (0x47F8): clears the state, notes what the job was given (r82: where the command list lies in main memory, or
 * its place here; r3: tag and state), copies the list to working memory and runs it. Checked by the replay's output, like the list. */
static uint32_t nat_c2_start(spu_context* ctx, int step)
{
    uint8_t* ls = ctx->ls; const uint32_t *a = ctx->gpr[82]._u32, *b = ctx->gpr[3]._u32;
    const uint32_t st = (b[1] >> 16) << 2, from = (a[1] >> 16) << 2;
    if (step || (st & 15) || st + 0x1000 > SPU_LS_SIZE || !c2_in(from & SPU_LS_MASK, 16) || (from & 15)) return 0x47F8;
    const uint32_t n = (d4_r16(ls + (from & SPU_LS_MASK)) + 15) & ~15u, list = st + 1280; uint8_t* S = ls + st;
    if (!c2_copy_ok(list, from, n) || !d4_apart(st, 1280, from, n)) return 0x47F8;
    memset(S, 0, 1280);
    c2_w(S + 0x90, from); c2_w(S + 0x94, a[0] & 0xFFFFu); c2_w(S + 0x98, b[0] & 0xFFFFu); c2_w(S + 0xB0, st + 0x10000);
    c2_w(S + 0xA0, list + n); c2_w(S + 0x1C0, list);
    c2_copy(ls, list, from, n);
    _mm_storeu_si128((__m128i*)&ctx->gpr[3], _mm_set1_epi32((int)st)); ctx->gpr[0] = spu_link(0x4920);
    if (!cmd_run(ctx)) { ctx->host_depth++; C2_FN(5E90)(ctx); spu_drain_call(ctx, 0x4920); ctx->host_depth--; }
    return 0x4920;
}
void C2_FN(4920)(spu_context*);
#define CMD_START(ctx) do {                                                                        \
        static int _off = -1; if (__builtin_expect(_off < 0, 0)) _off = spu_native_offmask("nat_c2_start"); \
        if (spu_native_mode() == 1 && !s_spu_nat_busy && !SPU_NATIVE_OFF_NOW(_off) && nat_c2_start(ctx, 0) == 0x4920) { ctx->pc = 0x4920; SPU_XFER(ctx, C2_FN(4920)); } } while (0)

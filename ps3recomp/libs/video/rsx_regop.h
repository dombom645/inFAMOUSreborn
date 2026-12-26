/* relay 15: what one register write does to rsx_state, looked up instead of searched for.
 *
 * rsx_process_method finds a register's handler by comparing its way down a chain of ~90 tests, and most handlers are one
 * store and one dirty flag. The table holds, per register (method >> 2), which kind of store it is and where it goes.
 * RO_SLOW registers (draws, sync, the ones that log or have a condition of their own) still go to rsx_process_method.
 * A register nobody handles is reported there once and is RO_NOP from then on: before, every such write searched a list of
 * the ones already reported (~2,900 writes a frame).
 * REGOP_TEST=1 with WALK_REPLAY: every register against rsx_process_method, thousands of values each, whole state compared. */
#ifndef RSX_REGOP_H
#define RSX_REGOP_H
#include "rsx_commands.h"

enum { RO_SLOW = 0, RO_NOP, RO_PUT, RO_BOOL, RO_HALF, RO_TEX, RO_FMT, RO_FP, RO_VPLOAD, RO_VPSTART, RO_AA };
typedef struct { u8 op, pad; u16 at, at2, dirty; } RsxRegOp;   /* places in 32-bit words from the start of rsx_state; dirty 0 = none */
extern RsxRegOp g_rsx_regop[0x800];
extern int g_rsx_regop_ready;
extern u32 g_rsx_aa_control;
void rsx_regop_init(void);
void rsx_reg_slow(rsx_state* st, u32 r, u32 d);

static inline void rsx_reg_put(rsx_state* st, u32 r, u32 d)
{
    const RsxRegOp o = g_rsx_regop[r]; u32* const w = (u32*)st;
    switch (o.op) {
    case RO_NOP: return;
    case RO_PUT: w[o.at] = d; break;
    case RO_BOOL: w[o.at] = d != 0; break;
    case RO_HALF: w[o.at] = d & 0xFFFFu; w[o.at2] = d >> 16; break;
    case RO_TEX: w[o.at] = d; w[o.at2] = 1; break;
    case RO_FMT: {
        rsx_vertex_attrib* const a = (rsx_vertex_attrib*)(w + o.at);
        a->type = d & 0xFu; a->size = (d >> 4) & 0xFu; a->stride = (d >> 8) & 0xFFu; a->frequency = d >> 16; a->enabled = a->size != 0; a->format = d;
        break; }
    case RO_FP: st->shader_program = d; st->fragment_program_addr = d & ~3u; break;
    case RO_VPLOAD: st->transform_program_load = d; st->vp_ucode_write = d * 16u; break;
    case RO_VPSTART: if (st->transform_program_start != d) st->vp_dirty = 1; st->transform_program_start = d; break;
    case RO_AA: if (st->aa_control != d) { rsx_reg_slow(st, r, d); return; } g_rsx_aa_control = d; return;   /* a new value is logged there */
    default: rsx_reg_slow(st, r, d); return;
    }
    if (o.dirty) w[o.dirty] = 1;
}
#endif

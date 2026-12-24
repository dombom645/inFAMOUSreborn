/* local: hand-written functions of the animation job (jobmod_6cbbde2f1bfc, image 209, workload w2).
 * Hooked by ps3recomp/tools/spu_natives_apply.py; checked with SPU_NATIVE=2 (runtime/spu/spu_native.h).
 *
 * The job runs lists of commands (interpreter at 0xD674): byte 0 = length in halfwords after the first, byte 1 =
 * command, then its arguments; 62 commands, handlers at 0xE850. Each handler gets r3 = the command, r4 = the bases.
 *
 * INJECT 0x0000D674 ANIM_LOOP
 * NATIVE 0x000066B8 nat_an11_bits 0
 * NATIVE 0x00009978 nat_an16_pairs 0
 * NATIVE 0x00005948 nat_an22_halves 0
 * NATIVE 0x00005DE8 nat_an24_quats 0
 * NATIVE 0x0000B0D0 nat_an30_turns 0
 * NATIVE 0x00009C18 nat_an40_joints 0
 * NATIVE 0x000080B8 nat_an55_columns 0
 * NATIVE 0x00008248 nat_an56_skin 0
 * NATIVE 0x00006DC0 nat_an27_unpack 0
 * NATIVE 0x00006598 nat_an8_copy 0
 * NATIVE 0x00005C18 nat_an25_scatter 0
 * NATIVE 0x00005240 nat_an_mix 208
 * NATIVE 0x00005590 nat_an_mixarc 224
 * NATIVE 0x00007CC0 nat_an_list 0
 */
#pragma once
#include "spu_native.h"
#include "anim_stat.h"
#include "anim_ops.h"
#define ANIM_LOOP(ctx) do { ANIM_STAT(ctx); AN_RUN(ctx); } while (0)

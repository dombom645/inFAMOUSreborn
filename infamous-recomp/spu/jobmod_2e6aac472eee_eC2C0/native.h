/* local: hand-written functions of the character job (jobmod_2e6aac472eee, image 202).
 * Hooked by ps3recomp/tools/spu_natives_apply.py; checked with SPU_NATIVE=2 (runtime/spu/spu_native.h).
 * SPU_NATIVE_OFF=hand_2e6a (or a full name) runs the lifted ones.
 *
 * INJECT 0x00005E90 CMD_ENTER
 * INJECT 0x000047F8 CMD_START
 * NATIVE 0x00007548 nat_c2_4 80
 * NATIVE 0x00007530 nat_c2_5 0
 * NATIVE 0x00006EF8 nat_c2_6 0
 * NATIVE 0x00007460 nat_c2_8 80
 * NATIVE 0x00007A38 nat_c2_10 160
 * NATIVE 0x00007E08 nat_c2_12 144
 * NATIVE 0x00007300 nat_c2_14 0
 * NATIVE 0x000072E8 nat_c2_15 0
 * NATIVE 0x00009500 nat_c2_24 176
 * NATIVE 0x000090C0 nat_c2_25 32
 * NATIVE 0x00009740 nat_c2_33 48
 * NATIVE 0x00008788 nat_c2_37 144
 * NATIVE 0x00008780 nat_c2_38 144
 * NATIVE 0x0000A7C0 nat_hand_2e6a_unpack 0
 * NATIVE 0x0000AE00 nat_hand_2e6a_floats 0
 * NATIVE 0x0000B300 nat_hand_2e6a_halves 0
 * NATIVE 0x0000B880 nat_hand_2e6a_packed 0
 * NATIVE 0x0000DC40 nat_hand_2e6a_skin1 0x320
 * NATIVE 0x0000DC78 nat_hand_2e6a_skin3 0x320
 * NATIVE 0x0000F400 nat_hand_2e6a_cull 0x140
 */
#pragma once
#include "spu_native.h"
#include "cull.h"
#include "skin.h"
#include "pack.h"
#include "cmds.h"

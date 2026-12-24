# spu_natgen.py spec for the world-cull job: its command-stream loop (dispatch at 0x4D70 through the 15-entry jump
# table at LS 0x4D9C) and the handlers of the frequent, pure commands. Other commands exit to the lifted dispatch.
#   op 0 0x5310 skip by a halfword      op 1 0x5334 box vs planes: skip the subtree when culled
#   op 2 0x53B4 box vs planes: emit     op 8/9 0x4DD8 skip by the length table      op 11 0x55B0 emit instance
JT = [0x5310, 0x5334, 0x53B4, 0x5460, 0x548C, 0x5088, 0x5040, 0x5870, 0x4DD8, 0x4DD8, 0x5A58, 0x55B0, 0x593C, 0x51F0, 0x51A8]
SPEC = dict(
    name='nat_50f3_loop', entry=0x4D70, step_stop=0x4DF8,
    region=[0x4D70, 0x4DD8, 0x4DF8, 0x5310, 0x5320, 0x5334, 0x53B4, 0x5454, 0x5578, 0x5FD0, 0x55B0, 0x5868],
    tables={0x4D70: JT},
    leaves={0x7AE0: 'nat_50f3_leaf_7AE0', 0x7598: 'nat_50f3_leaf_7598'},
    natcalls={0x4778: 'r3 = spu_il(nat_50f3_4778_core(spu_rc_ls, r3._u32[0], r4._u32[0]));'},
)

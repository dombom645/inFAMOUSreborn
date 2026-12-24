# spu_procgen.py spec for e8de (stage 2a): the per-draw handler 0x9838, the second handler 0xB2C8, the item-loop
# helper 0x5348 and their pure callees. 0x10A18 (indirect callback call) and 0x9450 (DMA) stay lifted.
SPEC = dict(procs={a: 'natp_e8de_%X' % a for a in
                   (0x9838, 0xB2C8, 0x5DE8, 0x5348, 0x5258, 0x5860, 0x5CD8, 0x40E0, 0x10D90, 0x10FC8)},
            # stage 2b: the generated procedures call the hand-written natives in native.h instead
            calls={0x5DE8: 'nat_e8de_5DE8'})

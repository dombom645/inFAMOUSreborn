# spu_loopgen.py spec for e8de's item loop (docs/STAGE2_NATIVE_E8DE.md): per item, wait for its fetch (tag wait at
# 0xFBD8), skip or fetch the item record (three GETs at 0xFE38, 0x5348 / 0x8140 / 0x63D8 when its state changed),
# wait (0xFFB8), the transform math at 0x10000, dispatch to 0xC2F8 / 0x9838 / 0xB2C8, then prefetch the next items
# (GETs at 0xFCA0 / 0xFDD8). Entry and step stop 0xFBA8.
LOOP = dict(
    name='nat_e8de_loop', entry=0xFBA8, prefix='jobmod_e8de8458194f_eDF40_rc_spu_func_',
    region=[0xFBA8, 0xFBD0, 0xFBD8, 0xFBF0, 0xFC50, 0xFC70, 0xFCA0, 0xFD68, 0xFDD8, 0xFE38, 0xFF40, 0xFFA8, 0xFFB8,
            0xFFD0, 0x10000, 0x102E0, 0x10318],
    inline={0x11A80: [0x11A80, 0x11A88]},
)

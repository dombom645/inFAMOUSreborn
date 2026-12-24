# spu_procgen.py spec for 54e4 (w0 particle job): the debris/contact solver 0x4B38 and its pure callees.
# 0x4B38 is 88% of the w0 lane time while the main thread waits on w0 (PS3_PROF_SOLO, run partsolo).
SPEC = dict(procs={a: 'natp_54e4_%X' % a for a in
                   (0x4B38, 0x4630, 0x5F10, 0x5848, 0x5878, 0x58A8, 0x5AE0, 0x5B78, 0x5C00, 0x5D90)})

# spu_procgen.py spec for 153e (w0, the scan / lightning particle job): the per-effect driver 0x8438 with all of its
# callees pasted in ('inline'), so no register traffic through ctx at the ~600 calls per effect.
# 0x8438 is ~75 us/call and ~6400 calls/s during scan spam (SPU_PROBE, run scanprobe).
SPEC = dict(procs={0x8438: 'natp_153e_8438'},
            inline=(0x4848, 0x66F0, 0x5E28, 0x42A0, 0x78C8, 0x6C88, 0xA6C8, 0xA818, 0x97B8, 0x9488,
                    0x9920, 0xA170, 0xA218, 0xA298, 0x41C8, 0xA050))

#!/usr/bin/env python3
"""spu_lane0.py -- local: read the preferred slot of register-cached lifted SPU registers as a VECTOR extract.

The rc / merged sources (spu_recomp_rc.c, spu_recomp_mg.c, and the natives' native*.h) keep SPU registers in u128
locals and read their preferred slot as `rN._u32[0]` (LS addresses, branch conditions) or `rN._u16[0]`. That union
member access gives clang's SROA scalar (i32) and vector (<4 x i32>, <4 x float>) views of the same local, so it does
not promote the local to ONE vector value: it slices it into a scalar lane 0 and a 12-byte rest, and every whole-
register op re-assembles and re-splits it (vpinsrd / vextractps / vmovlps / shr / mov chains). Measured on
jobmod_e8de8458194f func 0x9838 (merged): 29,489 -> 13,929 instructions, the same value semantics.

`spu__p32(rN)` (spu_helpers_vec.h) is _mm_cvtsi128_si32 of the whole register: bit-identical to rN._u32[0] (lane 0 of
the host-order u128), and `(uint16_t)spu__p32(rN)` to rN._u16[0] (its low half). Only right-hand reads exist in these
files (no `rN._u32[0] = ...`), and nothing else accesses rN lanes.

usage: spu_lane0.py [--undo] FILE...     (idempotent; --undo restores the member accesses exactly)
"""
import re, sys

FWD = [(re.compile(r'\b(r\d+)\._u16\[0\]'), r'((uint16_t)spu__p32(\1))'),
       (re.compile(r'\b(r\d+)\._u32\[0\]'), r'spu__p32(\1)')]
BACK = [(re.compile(r'\(\(uint16_t\)spu__p32\((r\d+)\)\)'), r'\1._u16[0]'),
        (re.compile(r'\bspu__p32\((r\d+)\)'), r'\1._u32[0]')]


def main():
    args = sys.argv[1:]
    undo = '--undo' in args
    files = [a for a in args if a != '--undo']
    for p in files:
        s = open(p, encoding='utf-8', errors='surrogateescape', newline='').read()
        if not undo and re.search(r'\br\d+\._u32\[0\]\s*=[^=]', s):
            raise SystemExit('%s: assigns a lane; not handled' % p)
        n = 0
        for rx, rep in (BACK if undo else FWD):
            s, k = rx.subn(rep, s)
            n += k
        if n:
            open(p, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(s)
        print('%s: %d %s' % (p, n, 'restored' if undo else 'rewritten'))


if __name__ == '__main__':
    main()

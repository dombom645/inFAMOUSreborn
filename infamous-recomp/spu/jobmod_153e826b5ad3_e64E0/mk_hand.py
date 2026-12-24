#!/usr/bin/env python3
"""mk_hand.py -- local: native_gen.h -> native_hand.h, with the hand routines of hand.h in place of the generated
inline copies of their SPU functions, at every site where it is exact: the registers the hand routine produces
cover every register the generated copy writes that is still read after it (spu_live.py). Other sites keep the
generated copy. Then appends <FN>_f, the same with the float clamps spu_finite.py proves no-ops dropped.
Run from this folder after spu_procgen.py."""
import os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../ps3recomp/tools'))
import spu_live
from spu_finite import finite_copy

FN = 'natp_153e_8438'
# SPU function -> (C statement, registers it produces). r1 is never changed by them (their frames are popped).
HAND = {
    0xA6C8: ('s153_rand(ctx, &r3);', {1, 3}),
    0xA818: ('s153_srand(ctx, r3);', {1}),
}


def main():
    text = open('native_gen.h', encoding='utf-8').read()
    done, kept = {}, {}
    for c, suf, ret, lv in spu_live.sites(text, FN):
        if c not in HAND: continue
        stmt, outs = HAND[c]
        if not lv <= outs:
            kept.setdefault(c, []).append('%s(%s)' % (suf, ' '.join('r%d' % r for r in sorted(lv - outs)))); continue
        # the inline block, in the plain procedure and in its consts copy: "{ r0 = spu_link(..); goto L_<c>_iN;" ...
        # "IR_iN: ; }"
        pat = re.compile(r'\{ r0 = spu_link\(0x[0-9A-F]+\); goto L_%X%s;\n.*?\nIR%s: ; \}' % (c, suf, suf), re.S)
        text, n = pat.subn('{ ' + stmt.replace('\\', '\\\\') + ' }', text)
        assert n >= 1, (hex(c), suf)
        done[c] = done.get(c, 0) + 1
    text = '#include "spu_fnc.h"\n#include "hand.h"\n' + text
    fcopy, nd, nt = finite_copy(text, FN)   # natp_..._f: the clamp dropped where operands are provably finite
    text += fcopy
    print('%s_f: clamp dropped from %d of %d float operands' % (FN, nd, nt))
    open('native_hand.h', 'w', encoding='utf-8').write(text)
    for c in HAND:
        print('%X: %d sites by hand%s' % (c, done.get(c, 0), ('; kept ' + ' '.join(kept[c])) if c in kept else ''))


if __name__ == '__main__':
    main()

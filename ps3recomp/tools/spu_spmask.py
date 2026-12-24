#!/usr/bin/env python3
"""spu_spmask.py -- local perf pass: insertion masks built from the STACK POINTER are constants.

`cbd/chd/cwd/cdd rt, i7(r1)` builds the shufb control that inserts a byte/half/word/doubleword at
((r1 + i7) & 15). The SPU ABI keeps r1 quadword aligned, and in the WWS job modules every write to r1 is
`ai r1, r1, k` / `a r1, r1, rX` (rX = il/ila/ilhu+iohl constant) with k a multiple of 16, or a reload of the context copy (checked by this tool: a file with any other
assignment to r1 is left alone), so the mask is spu_c?d_pos(i7): a constant table row. clang then folds the
following spu_shufb (one blend/insert instead of two pshufb + blendv + LUT).

usage: spu_spmask.py [--undo] FILE...
"""
import re, sys

SITE = re.compile(r'\bspu_c([bhwd])d\(r1, (-?\d+)\)')
UNDO = re.compile(r'\bspu_c([bhwd])d_pos\((-?\d+)\) /\*sp\*/')
R1W = re.compile(r'(?:^|[;{,]\s*|u128\s+)r1\s*=(?!=)\s*(spu_ai\(r1, -?\d+\)|spu_a\(r\d+, r\d+\)|[^;,]*)')


def const_before(lines, i, reg):
    """Value of local r<reg> just before line i: the nearest earlier assignment in straight-line code
    (no label or function start in between) must be il/ila/ilhu(+iohl) of a constant."""
    lo = None; j = i - 1
    while j >= 0:
        s = lines[j].strip()
        if re.match(r'^\w+:\s*;?$', s) or 'spu_context* ctx' in s or s.startswith('u128 '): return None
        m = re.match(r'^r%d = (.*);$' % reg, s)
        if m:
            e = m.group(1)
            k = re.fullmatch(r'spu_(?:il|ila)\((-?(?:0x[0-9A-Fa-f]+|\d+))\)', e)
            if k: v = int(k.group(1), 0); return v if lo is None else None
            k = re.fullmatch(r'spu_iohl\(r%d, (0x[0-9A-Fa-f]+|\d+)\)' % reg, e)
            if k and lo is None: lo = int(k.group(1), 0); j -= 1; continue
            k = re.fullmatch(r'spu_ilhu\((-?(?:0x[0-9A-Fa-f]+|\d+))\)', e)
            if k: return ((int(k.group(1), 0) & 0xFFFF) << 16) | (lo or 0)
            return None
        if re.search(r'(?:^|[;{])\s*r%d\s*=(?!=)' % reg, s) or re.search(r'\bctx->gpr\[%d\]\s*=' % reg, s): return None
        j -= 1
    return None


def check(src, path):
    lines = src.split('\n')
    starts = [0]
    for l in lines: starts.append(starts[-1] + len(l) + 1)
    import bisect
    for m in R1W.finditer(src):
        e = m.group(1).strip()
        if e == 'ctx->gpr[1]': continue
        a = re.fullmatch(r'spu_ai\(r1, (-?\d+)\)', e)
        if a and int(a.group(1)) % 16 == 0: continue
        a = re.fullmatch(r'spu_a\(r(\d+), r(\d+)\)', e)
        if a and '1' in (a.group(1), a.group(2)) and a.group(1) != a.group(2):
            other = int(a.group(2) if a.group(1) == '1' else a.group(1))
            v = const_before(lines, bisect.bisect_right(starts, m.start(1)) - 1, other)
            if v is not None and v % 16 == 0: continue
        print('%s: r1 = %s -- not provably aligned, file left alone' % (path, e))
        return False
    return True


def main():
    undo = '--undo' in sys.argv
    for p in [a for a in sys.argv[1:] if not a.startswith('--')]:
        src = open(p, encoding='utf-8', errors='surrogateescape').read()
        if undo:
            out, n = UNDO.subn(lambda m: 'spu_c%sd(r1, %s)' % (m.group(1), m.group(2)), src)
        else:
            if not check(src, p): continue
            out, n = SITE.subn(lambda m: 'spu_c%sd_pos(%s) /*sp*/' % (m.group(1), m.group(2)), src)
        if n:
            open(p, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(out)
        print('%s: %d %s' % (p, n, 'restored' if undo else 'constant masks'))


if __name__ == '__main__': main()

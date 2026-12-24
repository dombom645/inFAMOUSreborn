#!/usr/bin/env python3
"""spu_finite_mg.py -- local: the spu_finite.py analysis over whole lifted SPU files (spu_recomp_mg.c, or
spu_recomp_rc.c where a module has no merged file): drops the extended-range clamp (spu__xfq) from float-op operands
that are provably finite, across basic blocks.

Why it is exact: see spu_finite.py. Under the SPU float mode the runtime sets for lifted code (MXCSR round toward
zero, FTZ, DAZ: spu_channels.c, on unless SPU_FLOAT_MODE=0) fa/fs/fm/fma/fms/fnms/csflt/cuflt never produce Inf or
NaN from finite inputs, so clamping their results is a no-op. The v200 pass (spu_v200.py, spu_xfk.h) already did
this inside one basic block; this one follows values through branches, loops, moves, word rotates and word selects.
Like v200 it writes spu_<op>_k(..., mask) (bit i set = clamp operand i), so -DSPU_XFK_EXACT still clamps every
operand. Masks are recomputed from scratch, replacing v200's (whose same-block rule missed the compile-time folding
case that spu_finite.py describes), so running it again changes nothing.

Per function: entry and the spu_ibf_top loop head start with nothing known (registers come from ctx->gpr). A
register local changes only where the line assigns it (rN = ..., or a compound/increment, or &rN), which covers the
call sequences (ctx->gpr[n] = rN; SPU_XFER(...); rN = ctx->gpr[n]). Every line except a bare `goto X;` is also
given a fall-through edge (extra edges only make the result smaller).

Run after spu_merge.py and spu_natives_apply.py, from infamous-recomp/spu:
    python -I ../../ps3recomp/tools/spu_finite_mg.py .            (rewrites in place; prints per-file counts)
    python -I ../../ps3recomp/tools/spu_finite_mg.py . --dry
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from spu_finite import assign, kill, solve, mask_for, args_of, reg, CLAMPED

CLAMPED_K = dict(CLAMPED)
ASGK = re.compile(r'^(\s*)r(\d+) = (spu_\w+?)(_k)?\((.*)\);\s*$')
FUNC = re.compile(r'^(?:static )?void (\w+)\(spu_context\* ctx\) \{\s*$')
LABEL = re.compile(r'^\s*(loc_[0-9A-Fa-f]+|spu_ibf_top)\s*:')
ASSIGNED = re.compile(r'(?<![\w\[>.])r(\d+)\s*(?:=(?!=)|\+=|-=|\*=|\|=|&=|\^=|<<=|>>=|\+\+|--)|&r(\d+)\b|(?:\+\+|--)r(\d+)\b')


RELOAD = re.compile(r'(?<![\w\[>.])r(\d+) = ctx->gpr\[')


def line_transfer(ln, st):
    m = ASGK.match(ln)
    if m:
        return assign(st, int(m.group(2)), m.group(3), args_of(m.group(5))[:CLAMPED_K[m.group(3)]] if m.group(4) else args_of(m.group(5)))
    killed = set()
    for a, b, c in ASSIGNED.findall(ln):
        killed.add(int(a or b or c))
    reloaded = {int(x) for x in RELOAD.findall(ln)}
    st = kill(st, killed - reloaded, False)
    return kill(st, reloaded & killed, True)                   # rN = ctx->gpr[n]: run-time data


def do_func(body):
    """body: list of lines between the opening and closing brace. Returns (new lines, dropped, total).
    Masks are recomputed from scratch: an older v200 mask is replaced, not kept."""
    n = len(body)
    lab = {}
    for i, ln in enumerate(body):
        lm = LABEL.match(ln)
        if lm: lab[lm.group(1)] = i
    entries = {0} | ({lab['spu_ibf_top']} if 'spu_ibf_top' in lab else set())

    def succ(i):
        s = body[i].strip()
        out = [lab[t] for t in re.findall(r'\bgoto (\w+);', s) if t in lab]
        if re.fullmatch(r'goto \w+;', s): return out
        if i + 1 < n: out.append(i + 1)
        return out

    IN = solve(body, succ, entries, line_transfer)
    out, dropped, total = [], 0, 0
    for i, ln in enumerate(body):
        m = ASGK.match(ln)
        if m and m.group(3) in CLAMPED_K:
            k = CLAMPED_K[m.group(3)]
            a = args_of(m.group(5))[:k]
            mask = mask_for(IN[i], a, k)
            total += k; dropped += k - bin(mask).count('1')
            if mask != (1 << k) - 1:
                ln = '%sr%s = %s_k(%s, %d);' % (m.group(1), m.group(2), m.group(3), ', '.join(a), mask)
            else:
                ln = '%sr%s = %s(%s);' % (m.group(1), m.group(2), m.group(3), ', '.join(a))
        out.append(ln)
    return out, dropped, total


def old_counts(lines):
    d = t = 0
    for ln in lines:
        m = ASGK.match(ln)
        if m and m.group(3) in CLAMPED_K:
            k = CLAMPED_K[m.group(3)]; t += k
            if m.group(4): d += k - bin(int(args_of(m.group(5))[k], 0)).count('1')
    return d, t


def do_file(path, dry):
    lines = open(path, encoding='utf-8').read().split('\n')
    od, ot = old_counts(lines)
    out, i, nd, nt = [], 0, 0, 0
    while i < len(lines):
        out.append(lines[i])
        if FUNC.match(lines[i]):
            j = i + 1
            while lines[j] != '}': j += 1
            body, d, t = do_func(lines[i + 1:j])
            out.extend(body); nd += d; nt += t
            i = j
            continue
        i += 1
    changed = out != lines
    if changed and not any('spu_xfk.h' in l for l in out):
        for k, l in enumerate(out):
            if l.startswith('#include "spu_helpers_vec.h"'):
                out.insert(k + 1, '#include "spu_xfk.h"   /* spu_finite_mg */'); break
        else:
            raise SystemExit('%s: no spu_helpers_vec.h include to anchor spu_xfk.h' % path)
    if changed and not dry:
        open(path, 'w', encoding='utf-8', newline='\n').write('\n'.join(out))
    return od, nd, nt


def main():
    root = sys.argv[1]; dry = '--dry' in sys.argv
    TD = TO = TT = 0
    for d in sorted(os.listdir(root)):
        p = os.path.join(root, d)
        if not os.path.isdir(p): continue
        f = os.path.join(p, 'spu_recomp_mg.c')
        if not os.path.exists(f): f = os.path.join(p, 'spu_recomp_rc.c')
        if not os.path.exists(f): continue
        od, nd, nt = do_file(f, dry)
        TO += od; TD += nd; TT += nt
        if nt: print('%-28s %-16s clamps skipped %5d -> %5d of %5d operands' % (d, os.path.basename(f), od, nd, nt))
    print('total: clamps skipped %d -> %d of %d operands%s' % (TO, TD, TT, ' (dry run)' if dry else ''))


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""spu_live.py -- local: register liveness over ONE procedure that spu_procgen.py generated (native_gen.h).

A hand-written replacement of a region of generated code (an inlined callee, a loop body) is exact when it produces,
bit for bit, every register the generated code would have left behind that is still read afterwards. This finds
those registers: the ones live at the region's exit and written inside it.

usage: spu_live.py <native_gen.h> <function name>                 every inlined callee: address, site, live-out regs
       spu_live.py <native_gen.h> <function name> --at LABEL ...   registers live at these labels
"""
import re, sys

REG = re.compile(r'\br(\d+)\b')
# at the procedure's return only these registers can matter to its caller: the stack pointer, the return value and
# the callee-saved registers (SPU ABI: r80-r127). This is also what check mode compares (r1, r3 and local store).
EXIT_LIVE = {1, 3} | set(range(80, 128))


def stmts(text, fn):
    m = re.search(r'^static void %s\(spu_context\* ctx\)\n\{\n(.*?)^\}' % re.escape(fn), text, re.S | re.M)
    body = m.group(1).split('\n')
    out = []   # (kind, data): ('lab', name) ('asg', w, reads) ('use', reads) ('goto', tgt, cond_reads|None) ('exit', reads)
    for ln in body:
        s = ln.strip()
        if not s or s.startswith('uint8_t* spu_rc_ls'): continue
        if s.startswith('u128 '):   # entry: every register is loaded from ctx
            continue
        # labels (possibly closing an inline block: "IR_i3: ; }")
        m = re.match(r'^(\w+): ;\s*\}?$', s)
        if m: out.append(('lab', m.group(1))); continue
        if s.startswith('{') and 'return;' in s or ('ctx->status' in s and 'return;' in s):
            cond = re.match(r'^if \((.*?)\) \{', s)
            rd = set(map(int, REG.findall(s)))
            rd &= EXIT_LIVE   # a return or a halt: the ABI's live registers only (see EXIT_LIVE)
            out.append(('exit', rd, cond is not None)); continue
        if s.startswith('{ r0 = spu_link('):
            m = re.match(r'^\{ r0 = spu_link\((0x[0-9A-F]+)\); goto (\w+);$', s)
            out.append(('asg', 0, set(), m.group(1))); out.append(('goto', m.group(2), None)); continue
        m = re.match(r'^if \((.*)\) goto (\w+);$', s)
        if m: out.append(('goto', m.group(2), set(map(int, REG.findall(m.group(1)))))); continue
        m = re.match(r'^goto (\w+);$', s)
        if m: out.append(('goto', m.group(1), None)); continue
        m = re.match(r'^r(\d+) = (.*);$', s)
        if m: out.append(('asg', int(m.group(1)), set(map(int, REG.findall(m.group(2)))), None)); continue
        if s.startswith('spu_ls_write128('): out.append(('use', set(map(int, REG.findall(s))))); continue
        raise SystemExit('unparsed: ' + s[:200])
    return out


def live(st):
    lab = {s[1]: i for i, s in enumerate(st) if s[0] == 'lab'}
    n = len(st)
    succ = []
    for i, s in enumerate(st):
        if s[0] == 'goto':
            t = [lab[s[1]]]
            if s[2] is not None and i + 1 < n: t.append(i + 1)
            succ.append(t)
        elif s[0] == 'exit':
            succ.append([i + 1] if s[2] and i + 1 < n else [])
        else:
            succ.append([i + 1] if i + 1 < n else [])
    LI = [set() for _ in range(n)]
    changed = True
    while changed:
        changed = False
        for i in range(n - 1, -1, -1):
            s = st[i]
            lo = set()
            for j in succ[i]: lo |= LI[j]
            if s[0] == 'asg': li = (lo - {s[1]}) | s[2]
            elif s[0] == 'use': li = lo | s[1]
            elif s[0] == 'goto': li = lo | (s[2] or set())
            elif s[0] == 'exit': li = lo | s[1]
            else: li = lo
            if li != LI[i]: LI[i] = li; changed = True
    return lab, LI


def sites(text, fn):
    """every inlined callee in fn: (callee address, '_iN' suffix, return address, registers it writes that are live
    after it). A site whose live-out set is covered by a hand routine's outputs can be replaced by that routine."""
    st = stmts(text, fn)
    lab, LI = live(st)
    out = []
    # inlined callees: "{ r0 = spu_link(ret); goto L_<callee>_iN;" ... "IR_iN: ; }"
    for i, s in enumerate(st):
        if s[0] == 'asg' and s[3]:
            m = re.match(r'L_([0-9A-F]+)(_i\d+)$', st[i + 1][1])
            if not m: continue
            j = lab['IR' + m.group(2)]
            wr = set(x[1] for x in st[i:j] if x[0] == 'asg')
            out.append((int(m.group(1), 16), m.group(2), s[3], LI[j] & wr))
    return out


def main():
    text = open(sys.argv[1], encoding='utf-8').read()
    if '--at' in sys.argv:
        lab, LI = live(stmts(text, sys.argv[2]))
        for l in sys.argv[sys.argv.index('--at') + 1:]:
            print(l, ' '.join('r%d' % r for r in sorted(LI[lab[l]])))
        return
    for c, suf, ret, lv in sites(text, sys.argv[2]):
        print('%X %-6s ret %s  live-out written: %s' % (c, suf, ret, ' '.join('r%d' % r for r in sorted(lv))))


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""spu_natgen.py -- local: generate a native "region" for a lifted SPU job module (see runtime/spu/spu_native.h).

A region is a set of lifted chunks (usually a job's inner loop and the handlers it dispatches to) compiled into ONE C
function: registers are C locals for the whole region, chunk hops become gotos, an indirect jump through a constant
jump table becomes a switch, and calls to pure leaf functions become direct calls of generated (or hand-written)
static functions taking and returning register values -- no per-hop scheduling, no register spills to ctx, no call
brackets. The code of every instruction is the lift's own (same spu_* helpers, same order), so results are exact.

The region function returns the SPU pc at which the lifted code must continue; before returning it writes back r1 and
the callee-saved registers r80..r127 (volatile registers are dead at region exits: they are only exited at loop
heads, across which the job's own compiler keeps nothing in volatile registers).

usage: spu_natgen.py <spu_recomp.c> <spec.py>     (prints C; spec.py defines the dict SPEC, see the cull job's)
"""
import re, sys

LINE_GPR = re.compile(r'ctx->gpr\[(\d+)\]')


def load_lift(path):
    t = open(path, encoding='utf-8', errors='surrogateescape').read()
    fns = {}
    for m in re.finditer(r'^void (\w+?)_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n(.*?)^\}', t, re.S | re.M):
        fns[int(m.group(2), 16)] = [l.strip() for l in m.group(3).split('\n') if l.strip()]
    return fns


def regs_of(s):
    return set(int(x) for x in LINE_GPR.findall(s))


def sub(s):
    return LINE_GPR.sub(lambda m: 'r%s' % m.group(1), s)


CALL = re.compile(r'^ctx->gpr\[0\] = spu_link\(0x([0-9A-F]+)\); \{ int32_t _si = \(int32_t\)ctx->image_id; '
                  r'ctx->host_depth\+\+; \w+_spu_func_([0-9A-F]{8})\(ctx\); spu_drain_call\(ctx, 0x[0-9A-F]+\); '
                  r'ctx->host_depth--; spu_img_restore\(ctx, _si\); \}$')
XFER = re.compile(r'^\{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}$')
IFX = re.compile(r'^if \((.*)\) \{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}$')
IFRET = re.compile(r'^if \((.*)\) \{ SPU_RET\(ctx\); \}$')
ASSIGN = re.compile(r'^ctx->gpr\[(\d+)\] = (.*);$')
IB = 'g_spu_trampoline_fn = spu_indirect_branch; return;'


def translate_body(lines, on_goto, on_call, on_ret, on_ib, nxt):
    """Translate one lifted chunk's lines to C statements using the callbacks for control flow."""
    out = []
    terminal = False
    for l in lines:
        terminal = False
        if l.startswith('/*') and l.endswith('*/;'):
            continue
        m = CALL.match(l)
        if m:
            out.append(on_call(int(m.group(2), 16), int(m.group(1), 16))); continue
        m = XFER.match(l)
        if m:
            out.append(on_goto(int(m.group(1), 16))); terminal = True; continue
        m = IFX.match(l)
        if m:
            out.append('if (%s) { %s }' % (sub(m.group(1)), on_goto(int(m.group(2), 16)))); continue
        m = IFRET.match(l)
        if m:
            out.append('if (%s) { %s }' % (sub(m.group(1)), on_ret())); continue
        if l == 'SPU_RET(ctx);':
            out.append(on_ret()); terminal = True; continue
        if IB in l:
            out.append(on_ib(l)); terminal = True; continue
        if l.startswith('ctx->gpr[') or l.startswith('spu_ls_write128('):
            if 'spu_rdch' in l or 'spu_wrch' in l or 'spu_func_' in l:
                raise SystemExit('impure line: ' + l)
            out.append(sub(l)); continue
        raise SystemExit('cannot translate: ' + l)
    if not terminal:
        out.append(on_goto(nxt))
    return out


def gen_leaf(fns, addr, name, natcalls):
    """A pure leaf function (straight line or with internal branches, ending in SPU_RET) -> static u128 fn."""
    chunks = [addr]; seen = set()
    todo = [addr]
    while todo:
        a = todo.pop()
        if a in seen: continue
        seen.add(a)
        for l in fns[a]:
            for t in re.findall(r'SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\)', l):
                todo.append(int(t, 16))
    chunks = sorted(seen)
    used = set(); wr = set()
    for a in chunks:
        for l in fns[a]:
            used |= regs_of(l)
            m = ASSIGN.match(l)
            if m: wr.add(int(m.group(1)))
    rd = set(); wd = set()          # read before written, in address order (enough for these straight-line leaves)
    for a in chunks:
        for l in fns[a]:
            m = ASSIGN.match(l)
            rhs = m.group(2) if m else l
            rd |= regs_of(rhs) - wd
            if m: wd.add(int(m.group(1)))
    params = sorted(r for r in rd if r in (1, 3, 4, 5, 6, 7, 8, 9, 10))
    if any(80 <= r <= 127 for r in wr):
        raise SystemExit('leaf %X writes a callee-saved register' % addr)
    body = []
    addrs = sorted(fns)
    for a in chunks:
        nxt = addrs[addrs.index(a) + 1] if a != addrs[-1] else None
        body.append('L_%X: ;' % a)
        body += ['    ' + s for s in translate_body(
            fns[a],
            on_goto=lambda t: 'goto L_%X;' % t if t in seen else (_ for _ in ()).throw(SystemExit('leaf exit %X' % t)),
            on_call=lambda c, r: (_ for _ in ()).throw(SystemExit('leaf %X calls %X' % (addr, c))),
            on_ret=lambda: 'return r3;',
            on_ib=lambda l: (_ for _ in ()).throw(SystemExit('leaf indirect branch')),
            nxt=nxt)]
    loc = sorted(used - set(params))
    sig = ', '.join('u128 r%d' % r for r in params)
    s = ['static inline __attribute__((always_inline)) u128 %s(uint8_t* spu_rc_ls, %s)' % (name, sig), '{']
    if 3 not in params: loc = sorted(set(loc) | {3})
    if loc: s.append('    u128 ' + ', '.join('r%d' for _ in loc) % tuple(loc) + ';')
    s.append('    goto L_%X;' % addr)
    s += ['    ' + x for x in body]
    s.append('}')
    return s, params


def main():
    fns = load_lift(sys.argv[1])
    spec = {}
    exec(open(sys.argv[2]).read(), spec)
    S = spec['SPEC']
    name, entry, region = S['name'], S['entry'], set(S['region'])
    leaves = S.get('leaves', {})       # addr -> generated function name
    natcalls = S.get('natcalls', {})   # addr -> (C expression template producing r3, using {r3} {r4} ... and ls)
    tables = S.get('tables', {})       # chunk addr -> {target pc: label addr or None}
    out = ['/* ---- generated by ps3recomp/tools/spu_natgen.py from spu_recomp.c: do not edit by hand ---- */']
    leafparams = {}
    for a, ln in sorted(leaves.items()):
        s, p = gen_leaf(fns, a, ln, natcalls)
        leafparams[a] = p
        out += s + ['']
    used = set(); wr = set()
    for a in region:
        for l in fns[a]:
            used |= regs_of(l)
            m = ASSIGN.match(l)
            if m: wr.add(int(m.group(1)))
    used |= {1}
    saved = sorted(r for r in wr if 80 <= r <= 127)
    store = ' '.join('ctx->gpr[%d] = r%d;' % (r, r) for r in saved)
    addrs = sorted(fns)

    def on_goto(t):
        if t in region:
            if t == S.get('step_stop'):
                return 'if (step) { %s return 0x%X; } goto L_%X;' % (store, t, t)
            return 'goto L_%X;' % t
        return '{ %s return 0x%X; }' % (store, t)

    def on_call(c, ret):
        if c in leaves:
            args = ', '.join('r%d' % r for r in leafparams[c])
            return 'r3 = %s(spu_rc_ls, %s);' % (leaves[c], args)
        if c in natcalls:
            return natcalls[c]
        raise SystemExit('call to %X not native' % c)

    def ib_for(a):
        def on_ib(l):
            m = re.search(r'ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\];', l)
            if not m or a not in tables: raise SystemExit('indirect branch in %X without a table' % a)
            r = int(m.group(1))
            cases = ' '.join('case 0x%X: goto L_%X;' % (pc, pc) for pc in sorted(set(tables[a])) if pc in region)
            return 'switch (r%d._u32[0] & SPU_LS_MASK) { %s default: { %s return 0x%X; } }' % (r, cases, store, a)
        return on_ib

    s = ['static uint32_t %s(spu_context* ctx, int step)' % name, '{',
         '    uint8_t* spu_rc_ls = ctx->ls;',
         '    u128 ' + ', '.join('r%d = ctx->gpr[%d]' % (r, r) for r in sorted(used)) + ';',
         '    goto L_%X;' % entry]
    for a in sorted(region):
        nxt = addrs[addrs.index(a) + 1]
        s.append('L_%X: ;' % a)
        s += ['    ' + x for x in translate_body(fns[a], on_goto, on_call, lambda: (_ for _ in ()).throw(SystemExit('RET in region')),
                                                ib_for(a), nxt)]
    s.append('}')
    out += s
    text = '\n'.join(out)
    # preferred-slot reads as vector extracts, as tools/spu_lane0.py does to the rc / merged sources
    text = re.sub(r'\b(r\d+)\._u16\[0\]', r'((uint16_t)spu__p32(\1))', text)
    text = re.sub(r'\b(r\d+)\._u32\[0\]', r'spu__p32(\1)', text)
    print(text)


if __name__ == '__main__':
    main()

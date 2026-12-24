#!/usr/bin/env python3
"""spu_procgen.py -- local: generate native "procedures" for a lifted SPU job module (stage 2a, see
docs/STAGE2_NATIVE_E8DE.md). Companion of spu_natgen.py (which does one flat loop region); this one does whole SPU
functions.

A procedure is an SPU function (a brsl target) together with every chunk reachable from it by branches that do not
enter another function's entry. It becomes ONE C function `static void <name>(spu_context* ctx)`:
  * the SPU registers it uses are C locals (loaded from ctx at entry), chunk hops become gotos, the lifter's own
    intra-chunk loops (loc_XXXX labels) stay as they are;
  * a call (brsl) to another procedure generated here becomes a direct C call; any other call is made exactly as the
    lift makes it (spu_link, host_depth, spu_drain_call, spu_img_restore). Registers are stored to ctx before a call
    and reloaded after it (only those the callee can read / write when that is known statically, all otherwise);
  * a branch to another function's entry (a tail call) stores the registers and makes the call, then returns;
  * at the return (bi $0) every register the procedure wrote is stored to ctx.
Every instruction is the lift's own text (same spu_* helpers, same order), so results are exact. Hooked with
SPU_NATIVE_HOOK through a NATIVE line in the module's native.h (spu_natives_apply.py); SPU_NATIVE=2 checks it in game.

usage: spu_procgen.py <spu_recomp.c> <spec.py>    prints C. spec.py defines SPEC = dict(procs={addr: name, ...})
       spu_procgen.py <spu_recomp.c> --info A      prints the procedure's chunks, calls and untranslatable lines
"""
import re, sys

GPR = re.compile(r'ctx->gpr\[(\d+)\]')
FN = re.compile(r'^void (\w+?)_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n(.*?)^\}', re.S | re.M)
CALL = re.compile(r'^ctx->gpr\[0\] = spu_link\(0x([0-9A-F]+)\); \{ int32_t _si = \(int32_t\)ctx->image_id; '
                  r'ctx->host_depth\+\+; (\w+_spu_func_([0-9A-F]{8}))\(ctx\); spu_drain_call\(ctx, 0x[0-9A-F]+\); '
                  r'ctx->host_depth--; spu_img_restore\(ctx, _si\); \}$')
XFER = re.compile(r'^\{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, (\w+_spu_func_([0-9A-F]{8}))\); \}$')
IFX = re.compile(r'^if \((.*)\) \{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, (\w+_spu_func_([0-9A-F]{8}))\); \}$')
IFRET = re.compile(r'^if \((.*)\) \{ SPU_RET\(ctx\); \}$')
ASSIGN = re.compile(r'^ctx->gpr\[(\d+)\] = ')
LABEL = re.compile(r'^loc_[0-9A-F]+:$')
GOTO = re.compile(r'^if \((.*)\) goto (loc_[0-9A-F]+);$')
HALT = re.compile(r'^if \((.*)\) \{ extern void spu_halt\(spu_context\*\); .*\}$')
ALL = frozenset(range(128))


def load(path):
    t = open(path, encoding='utf-8', errors='surrogateescape').read()
    fns, pre = {}, None
    for m in FN.finditer(t):
        pre = m.group(1)
        fns[int(m.group(2), 16)] = [l.strip() for l in m.group(3).split('\n') if l.strip()]
    return fns, pre


def sub(s):
    return GPR.sub(lambda m: 'r%s' % m.group(1), s)


class Mod:
    def __init__(self, fns):
        self.fns = fns
        self.calls = {a: set() for a in fns}
        self.xfer = {a: set() for a in fns}
        self.indirect = set()
        for a, ls in fns.items():
            for l in ls:
                m = CALL.match(l)
                if m: self.calls[a].add(int(m.group(3), 16)); continue
                for x in re.findall(r'SPU_XFER\(ctx, \w+?_spu_func_([0-9A-F]{8})\)', l):
                    self.xfer[a].add(int(x, 16))
                if 'spu_indirect_branch' in l or 'SPU_IB_DISPATCH' in l: self.indirect.add(a)
        self.entries = set(x for c in self.calls.values() for x in c)
        self._rw = {}

    def body(self, e):
        seen, st = {e}, [e]
        while st:
            a = st.pop()
            for x in self.xfer.get(a, ()):
                if x not in seen and x not in self.entries and x in self.fns:
                    seen.add(x); st.append(x)
        return seen

    def rw(self, e):
        """registers a call of e can read / write (transitively); ALL when it reaches an indirect branch"""
        if e in self._rw: return self._rw[e]
        self._rw[e] = (ALL, ALL)       # recursion guard: conservative
        if e not in self.fns: return self._rw[e]
        rd, wr = set(), set()
        todo, seen = [e], set()
        while todo:
            a = todo.pop()
            if a in seen: continue
            seen.add(a)
            if a not in self.fns or a in self.indirect: self._rw[e] = (ALL, ALL); return self._rw[e]
            for l in self.fns[a]:
                rd |= set(int(x) for x in GPR.findall(l))
                m = ASSIGN.match(l)
                if m: wr.add(int(m.group(1)))
            for x in self.xfer[a]: todo.append(x)   # tail calls included: they run within this call
            for c in self.calls[a]:
                r2, w2 = self.rw(c)
                rd |= r2; wr |= w2
        rd |= {0, 1}; wr |= {0, 1}
        self._rw[e] = (frozenset(rd), frozenset(wr))
        return self._rw[e]


CALLS = {}   # spec 'calls': {addr: name}
INLINE = set()   # spec 'inline': callees pasted into their callers (no register traffic through ctx)


def inlinable(mod, c):
    if c not in INLINE or c not in mod.fns or c in CALLS: return False
    body = mod.body(c)
    addrs = sorted(mod.fns)
    for a in body:
        if a in mod.indirect: return False
        if any(x not in body for x in mod.xfer[a]): return False
        ls = mod.fns[a]
        last = ls[-1] if ls else ''
        if not (XFER.match(last) or last == 'SPU_RET(ctx);'):
            i = addrs.index(a)
            if i + 1 >= len(addrs) or addrs[i + 1] not in body: return False
    return True


def gen(mod, pre, e, name, procs, out_info=None, ext=None):
    ext = set() if ext is None else ext
    fns = mod.fns
    chunks = sorted(mod.body(e))
    used, wr = {0, 1}, set()
    def scan(cs, depth=0):
        for a in cs:
            for l in fns[a]:
                used.update(int(x) for x in GPR.findall(l))
                m = ASSIGN.match(l)
                if m: wr.add(int(m.group(1)))
                m = CALL.match(l)
                if m and inlinable(mod, int(m.group(3), 16)) and depth < 8:
                    wr.add(0); scan(sorted(mod.body(int(m.group(3), 16))), depth + 1)
    scan(chunks)
    addrs = sorted(fns)
    U = sorted(used)
    bad = []

    def store(regs):
        return ' '.join('ctx->gpr[%d] = r%d;' % (r, r) for r in U if r in regs)

    def load(regs):
        return ' '.join('r%d = ctx->gpr[%d];' % (r, r) for r in U if r in regs)

    def callto(c, ret, tail=False, depth=0):
        if not tail and inlinable(mod, c) and depth < 8:
            return inline(c, ret, depth)
        rd, w = mod.rw(c)
        link = '' if tail else 'r0 = spu_link(0x%X); ' % ret
        pre_store = store(set(rd) | ({0} if not tail else set()))
        if c in procs:
            call = '%s(ctx);' % CALLS.get(c, procs[c])
            if not tail:
                call = 'ctx->host_depth++; %s ctx->host_depth--;' % call
        else:
            r = 'ctx->gpr[0]._u32[0]' if tail else '0x%X' % ret
            ext.add(c)
            if tail:
                call = ('{ int32_t _si = (int32_t)ctx->image_id; ctx->host_depth++; %s_rc_spu_func_%08X(ctx); '
                        'spu_drain_call(ctx, %s); ctx->host_depth--; spu_img_restore(ctx, _si); }' % (pre, c, r))
            else:   # spu_native.h: the lift's call sequence, or a replay in check mode (list c as EXTERN in native.h)
                call = 'spu_native_ext_call(ctx, %s_rc_spu_func_%08X, 0x%X, %s);' % (pre, c, c, r)
        if tail:
            # everything this procedure wrote must be in ctx before the tail; the callee's RET is ours
            return '{ %s %s return; }' % (store(wr | set(rd)), call)
        return '{ %s%s %s %s }' % (link, pre_store, call, load(set(w)))

    C = set(chunks)

    def goto(t):
        return 'goto L_%X;' % t if t in C else callto(t, 0, tail=True)

    ninl = [0]

    def inline(c, retaddr, depth):
        # the callee's own lifted text, pasted here: its labels get a suffix, its return jumps past it
        ninl[0] += 1
        sfx = '_i%d' % ninl[0]
        cc = sorted(mod.body(c)); CC = set(cc)
        o = ['{ r0 = spu_link(0x%X); goto L_%X%s;' % (retaddr, c, sfx)]
        rlab = 'IR%s' % sfx
        for a in cc:
            nxt = addrs[addrs.index(a) + 1] if a != addrs[-1] else None
            o.append('L_%X%s: ;' % (a, sfx))
            terminal = False
            for l in fns[a]:
                terminal = False
                if l.startswith('/*') and l.endswith('*/;'): continue
                m = CALL.match(l)
                if m: o.append('    ' + callto(int(m.group(3), 16), int(m.group(1), 16), depth=depth + 1)); continue
                m = XFER.match(l)
                if m: o.append('    goto L_%X%s;' % (int(m.group(3), 16), sfx)); terminal = True; continue
                m = IFX.match(l)
                if m: o.append('    if (%s) goto L_%X%s;' % (sub(m.group(1)), int(m.group(4), 16), sfx)); continue
                m = IFRET.match(l)
                if m: o.append('    if (%s) goto %s;' % (sub(m.group(1)), rlab)); continue
                if l == 'SPU_RET(ctx);': o.append('    goto %s;' % rlab); terminal = True; continue
                if LABEL.match(l): o.append('%s%s: ;' % (l[:-1], sfx)); continue
                m = GOTO.match(l)
                if m: o.append('    if (%s) goto %s%s;' % (sub(m.group(1)), m.group(2), sfx)); continue
                m = HALT.match(l)
                if m:
                    o.append('    if (%s) { %s %s }' % (sub(m.group(1)), store(used), l[l.index('{') + 1:-1].strip())); continue
                if (l.startswith('ctx->gpr[') or l.startswith('spu_ls_write128(')) and 'spu_func_' not in l \
                        and 'ctx->' not in GPR.sub('', l).replace('spu_ls_write128(ctx,', '').replace('spu_ls_read128(ctx,', ''):
                    o.append('    ' + sub(l)); continue
                bad.append((a, l))
                o.append('    #error untranslated: %s' % l.replace('*/', ''))
            if not terminal:
                o.append('    goto L_%X%s;' % (nxt, sfx))
        o.append('%s: ; }' % rlab)
        return '\n'.join(o)

    ret = '{ %s return; }' % store(wr | {0, 1})
    s = ['static void %s(spu_context* ctx)' % name, '{', '    uint8_t* spu_rc_ls = ctx->ls; (void)spu_rc_ls;',
         '    u128 ' + ', '.join('r%d = ctx->gpr[%d]' % (r, r) for r in U) + ';',
         '    goto L_%X;' % e]
    for a in chunks:
        nxt = addrs[addrs.index(a) + 1] if a != addrs[-1] else None
        s.append('L_%X: ;' % a)
        terminal = False
        for l in fns[a]:
            terminal = False
            if l.startswith('/*') and l.endswith('*/;'): continue
            m = CALL.match(l)
            if m: s.append('    ' + callto(int(m.group(3), 16), int(m.group(1), 16))); continue
            m = XFER.match(l)
            if m: s.append('    ' + goto(int(m.group(3), 16))); terminal = True; continue
            m = IFX.match(l)
            if m: s.append('    if (%s) %s' % (sub(m.group(1)), goto(int(m.group(4), 16)))); continue
            m = IFRET.match(l)
            if m: s.append('    if (%s) %s' % (sub(m.group(1)), ret)); continue
            if l == 'SPU_RET(ctx);': s.append('    ' + ret); terminal = True; continue
            if LABEL.match(l): s.append('%s ;' % l); continue
            m = GOTO.match(l)
            if m: s.append('    if (%s) goto %s;' % (sub(m.group(1)), m.group(2))); continue
            m = HALT.match(l)
            if m:
                s.append('    if (%s) { %s %s }' % (sub(m.group(1)), store(used), l[l.index('{') + 1:-1].strip())); continue
            if (l.startswith('ctx->gpr[') or l.startswith('spu_ls_write128(')) and 'spu_func_' not in l \
                    and 'ctx->' not in GPR.sub('', l).replace('spu_ls_write128(ctx,', '').replace('spu_ls_read128(ctx,', ''):
                s.append('    ' + sub(l)); continue
            bad.append((a, l))
            s.append('    #error untranslated: %s' % l.replace('*/', ''))
        if not terminal:
            s.append('    ' + goto(nxt))
    s.append('}')
    if out_info is not None:
        out_info.update(chunks=chunks, used=U, wr=sorted(wr), bad=bad,
                        calls=sorted(set(c for a in chunks for c in mod.calls[a])))
    text = '\n'.join(s)
    text = re.sub(r'\b(r\d+)\._u16\[0\]', r'((uint16_t)spu__p32(\1))', text)
    text = re.sub(r'\b(r\d+)\._u32\[0\]', r'spu__p32(\1)', text)
    return text


def main():
    fns, pre = load(sys.argv[1])
    mod = Mod(fns)
    if sys.argv[2] == '--info':
        e = int(sys.argv[3], 16)
        inf = {}
        gen(mod, pre, e, 'x', {}, inf)
        print('%X: %d chunks, %d regs used, %d written; calls %s' % (e, len(inf['chunks']), len(inf['used']), len(inf['wr']),
              ' '.join('%X' % c for c in inf['calls'])))
        for a, l in inf['bad']: print('  untranslated in %X: %s' % (a, l[:200]))
        return
    spec = {}
    exec(open(sys.argv[2]).read(), spec)
    procs = spec['SPEC']['procs']
    INLINE.update(spec['SPEC'].get('inline', ()))
    CALLS.update(spec['SPEC'].get('calls', {}))   # hand-written natives the generated procedures call instead
    out = ['/* ---- generated by ps3recomp/tools/spu_procgen.py from spu_recomp.c: do not edit by hand ---- */']
    out += ['static void %s(spu_context* ctx);' % n for a, n in sorted(procs.items())]
    out += ['static void %s(spu_context* ctx);   /* hand-written, in native.h */' % n for a, n in sorted(CALLS.items())]
    ext = set(); body = []
    for a, n in sorted(procs.items()):
        body += ['', gen(mod, pre, a, n, procs, ext=ext)]
    out += ['void %s_rc_spu_func_%08X(spu_context* ctx);' % (pre, c) for c in sorted(ext)]
    out += ['/* outside calls: list them in native.h as  EXTERN %s */' % ' '.join('0x%08X' % c for c in sorted(ext))]
    out += body
    kc = spec['SPEC'].get('consts')
    if kc: out += consts_pass('\n'.join(body), procs, kc, fns, pre)
    print('\n'.join(out))


def consts_pass(body, procs, kc, fns, pre):
    """spec 'consts' = dict(image=<module .bin>, base=<its LS address>): a second copy of every procedure, <name>_k,
    in which (a) loads of local-store quads that lie in the module image and that no literal-address store in the
    module writes become literals, and (b) cwd/chd/cbd masks off r1 (the stack pointer, 16-byte aligned) become
    constants -- so the compiler can fold the shufb patterns built from them. <name>_k first checks, at every call,
    that those quads still hold the image's bytes and that r1 is aligned, and runs <name> (the plain copy) if not."""
    img = open(kc['image'], 'rb').read(); base = kc['base']
    written = set()
    for ls in fns.values():
        for l in ls:
            for a in re.findall(r'spu_ls_write128\(ctx, 0x([0-9A-F]+)\b', l): written.add(int(a, 16) & ~15)
    reads = sorted(set(int(a, 16) for a in re.findall(r'spu_ls_read128\(ctx, 0x([0-9A-F]+)\)', body)))
    known = [a for a in reads if a % 16 == 0 and a not in written and base <= a and a + 16 <= base + len(img)]
    def word(a, i): return int.from_bytes(img[a - base + 4 * i: a - base + 4 * i + 4], 'big')
    def lit(a): return 'spu__vo(_mm_setr_epi32(%s))' % ', '.join('(int)0x%08Xu' % word(a, i) for i in range(4))
    k = body
    for a in known:
        k = k.replace('spu_ls_read128(ctx, 0x%X)' % a, lit(a))
    k = re.sub(r'spu_c([bhwd])d\(r1, ', r'spu_c\1d(spu_il(0), ', k)
    out = ['', '/* ---- consts pass: %d local-store constants (%s) and the r1 masks folded ---- */'
           % (len(known), ' '.join('%X' % a for a in known))]
    names = sorted(procs.values())
    for n in names:
        k = re.sub(r'\b%s\(' % n, '%s_k(' % n, k)
    chk = ' || '.join('memcmp(ctx->ls + 0x%X, "%s", 16)' % (a, ''.join('\\x%02X' % b for b in img[a - base:a - base + 16]))
                      for a in known)
    for n in names:
        k = k.replace('static void %s_k(spu_context* ctx)\n{' % n,
                      'static void %s_k(spu_context* ctx)\n{\n    if ((ctx->gpr[1]._u32[0] & 15) || %s) { %s(ctx); return; }'
                      % (n, chk or '0', n), 1)
    out.append(k)
    return out


if __name__ == '__main__':
    main()

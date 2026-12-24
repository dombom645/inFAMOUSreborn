#!/usr/bin/env python3
"""spu_finite.py -- local: drops the extended-range clamp (spu__xfq) from float-op operands that are provably finite,
in one procedure that spu_procgen.py generated (finite_copy), and the shared analysis that spu_finite_mg.py runs over
whole lifted files.

Every lifted SPU float op clamps each operand with spu__xfq (exponent-255 bit patterns -> +-FLT_MAX, as the SPU
reads them). It is two integer mins, but it sits on every operand of every float op, so it lengthens every
dependent float chain. Under the SPU float mode the runtime sets for lifted code (MXCSR round toward zero; FTZ and
DAZ: spu_channels.c), an IEEE add, subtract, multiply or fused multiply-add of finite inputs is always finite:
overflow rounds to +-FLT_MAX, never to Inf, and there is no Inf - Inf or 0 * Inf without an Inf input. Int-to-float
conversions are finite too. So the clamp is a no-op on any operand produced by such an op (or moved, word-rotated,
word-shuffled or word-selected from such values), and the pass removes exactly those clamps.

The compiler is the catch (seen 2026-12-17, job 42f7: an Inf where the runtime gives FLT_MAX): clang folds float
ops on lanes it can see as constants, and it folds in round-to-nearest, where an overflow IS Inf. Such lanes come
from immediates (il/ilhu/iohl...) and from the constant arms inside helpers (frest/frsqest special cases, compare
masks, cflts saturation). So the analysis also bounds, per register, the magnitude of any lane the compiler might
see as constant (B: |lane| < 2^B; absent = no such lane, the value is run-time data), and a float-op result counts
as finite only when the operands' bounds rule out an overflow (or some operand is pure run-time data, which no
folding can touch).

A forward analysis over the procedure's control flow tracks F (holds 4 finite floats) and M (each word all-ones or
all-zero) as must-sets, B as a may-bound and K (exact immediates, to decode shuffle controls) as must-values.
The rewritten copy <name>_f checks the rounding mode at entry and runs the unchanged <name> when it is not round
toward zero; it also takes the splat fast path of frest / frsqest (spu_fnc.h).

    from spu_finite import finite_copy;  text += finite_copy(text, 'natp_xxx_yyyy')
"""
import re

FIN = {'spu_fa', 'spu_fs', 'spu_fm', 'spu_fma', 'spu_fms', 'spu_fnms', 'spu_csflt', 'spu_cuflt'}
MASK = {'spu_fcgt', 'spu_fceq', 'spu_fcmgt', 'spu_fcmeq', 'spu_ceq', 'spu_ceqi', 'spu_cgt', 'spu_cgti',
        'spu_clgt', 'spu_clgti', 'spu_fsm', 'spu_ceqh', 'spu_ceqhi', 'spu_ceqb', 'spu_ceqbi', 'spu_cgth', 'spu_cgthi',
        'spu_clgth', 'spu_clgthi', 'spu_cgtb', 'spu_cgtbi', 'spu_clgtb', 'spu_clgtbi', 'spu_fsmh', 'spu_fsmb'}
# helpers that select built-in constants inside (lanes the compiler may see as constant, any magnitude)
CONST_ARMS = MASK | {'spu_frest', 'spu_frsqest', 'spu_cflts', 'spu_cfltu', 'spu_link'}
# elementwise ops with no constant arms and nothing that absorbs a run-time operand: a run-time operand -> run-time result
ELEMENTWISE = {'spu_fi', 'spu_a', 'spu_ai', 'spu_ah', 'spu_ahi', 'spu_sf', 'spu_sfi', 'spu_sfh', 'spu_sfhi', 'spu_xsbh',
               'spu_xshw', 'spu_xor', 'spu_xori', 'spu_xorhi', 'spu_xorbi'}
# float ops whose operands are clamped -> how many register operands lead the argument list
CLAMPED = {'spu_fa': 2, 'spu_fs': 2, 'spu_fm': 2, 'spu_fma': 3, 'spu_fms': 3, 'spu_fnms': 3,
           'spu_fcgt': 2, 'spu_fceq': 2, 'spu_fcmgt': 2, 'spu_fcmeq': 2}
REG = re.compile(r'\br(\d+)\b')
ASG = re.compile(r'^\s*r(\d+) = (spu_\w+)\((.*)\);\s*$')
BIG = 129          # bound for "any value, Inf/NaN patterns included"
LIM = 127          # a folded result is finite when |result| < 2^127 (< FLT_MAX)
EMPTY = (frozenset(), frozenset(), {}, {})


def args_of(s):
    out, d, cur = [], 0, ''
    for ch in s:
        if ch == ',' and d == 0: out.append(cur.strip()); cur = ''; continue
        if ch == '(': d += 1
        if ch == ')': d -= 1
        cur += ch
    out.append(cur.strip())
    return out


def reg(a):
    m = re.fullmatch(r'r(\d+)', a)
    return int(m.group(1)) if m else None


def imm(a):
    try: return int(a, 0)
    except ValueError: return None


def wbound(w):
    e = (w >> 23) & 0xFF
    return BIG if e == 255 else (-126 if e == 0 else e - 126)


def kbound(k): return max(wbound(w) for w in k)


def kbytes(k): return [(k[i // 4] >> (24 - 8 * (i % 4))) & 0xFF for i in range(16)]


def kwords(b): return tuple((b[4 * i] << 24) | (b[4 * i + 1] << 16) | (b[4 * i + 2] << 8) | b[4 * i + 3] for i in range(4))


def immediate(op, a, K):
    """exact words of an immediate load (or iohl on a known value), else None"""
    if op == 'spu_il' and len(a) == 1 and imm(a[0]) is not None:
        v = imm(a[0]) & 0xFFFF; v = (v - 0x10000 if v & 0x8000 else v) & 0xFFFFFFFF; return (v,) * 4
    if op == 'spu_ilh' and len(a) == 1 and imm(a[0]) is not None:
        h = imm(a[0]) & 0xFFFF; return ((h << 16) | h,) * 4
    if op == 'spu_ilhu' and len(a) == 1 and imm(a[0]) is not None:
        return (((imm(a[0]) & 0xFFFF) << 16),) * 4
    if op == 'spu_ila' and len(a) == 1 and imm(a[0]) is not None:
        return ((imm(a[0]) & 0x3FFFF),) * 4
    if op == 'spu_fsmbi' and len(a) == 1 and imm(a[0]) is not None:
        x = imm(a[0]) & 0xFFFF
        return kwords([0xFF if x & (1 << (15 - j)) else 0 for j in range(16)])
    if op == 'spu_iohl' and len(a) == 2 and reg(a[0]) in K and imm(a[1]) is not None:
        return tuple(w | (imm(a[1]) & 0xFFFF) for w in K[reg(a[0])])
    return None


def join(s, t):
    if s is None: return t
    B = dict(s[2])
    for r, v in t[2].items():
        if r not in B or B[r] < v: B[r] = v
    K = {r: v for r, v in s[3].items() if t[3].get(r) == v}
    return (s[0] & t[0], s[1] & t[1], B, K)


def kill(st, regs, runtime):
    """regs lose everything; runtime=True: they now hold run-time data (no constant lanes), else anything"""
    F, M, B, K = st
    if not regs: return st
    B = dict(B); K = {r: v for r, v in K.items() if r not in regs}
    for r in regs:
        if runtime: B.pop(r, None)
        else: B[r] = BIG
    return (F - regs, M - regs, B, K)


def shufb_info(ka, kb, ctl, srcF, srcM, srcB):
    """per result word of shufb with known control bytes: returns (F, M, B or None, K words or None)"""
    cb = kbytes(ctl)
    fin = msk = True; bound = None; outk = []
    srck = (ka, kb)
    for w in range(4):
        sel = cb[4 * w:4 * w + 4]
        if all(s & 0x80 for s in sel):
            bb = [0x80 if s >= 0xE0 else (0xFF if s >= 0xC0 else 0) for s in sel]
            v = kwords(bb + [0] * 12)[0]
            outk.append(v)
            fin = fin and ((v >> 23) & 0xFF) != 255
            msk = msk and v in (0, 0xFFFFFFFF)
            bound = wbound(v) if bound is None else max(bound, wbound(v))
            continue
        aligned = (not any(s & 0x80 for s in sel)) and (sel[0] & 3) == 0 and all((sel[i] & 0x1F) == (sel[0] & 0x1F) + i for i in range(4))
        if aligned:
            src = (sel[0] & 0x1F) >> 4; word = ((sel[0] & 0x1F) >> 2) & 3
            fin = fin and srcF[src]; msk = msk and srcM[src]
            if srcB[src] is not None: bound = srcB[src] if bound is None else max(bound, srcB[src])
            outk.append(srck[src][word] if srck[src] is not None else None)
            continue
        fin = msk = False
        srcs = {(s & 0x1F) >> 4 for s in sel if not s & 0x80}
        if any(srcB[x] is None for x in srcs): outk.append(None); continue     # a run-time byte: run-time word
        if all(srck[x] is not None for x in srcs):
            bb = []
            for s in sel:
                if s & 0x80: bb.append(0x80 if s >= 0xE0 else (0xFF if s >= 0xC0 else 0))
                else: bb.append(kbytes(srck[(s & 0x1F) >> 4])[s & 0xF])
            v = kwords(bb + [0] * 12)[0]; outk.append(v)
            bound = wbound(v) if bound is None else max(bound, wbound(v)); continue
        outk.append(None); bound = BIG
    return fin, msk, bound, (tuple(outk) if None not in outk else None)


def assign(st, d, op, a):
    """state after rD = op(args)"""
    F, M, B, K = st
    r = [reg(x) for x in a]
    regs = [x for x in r if x is not None]
    f = mk = False; b = None; k = None
    kv = immediate(op, a, K)
    if kv is not None:
        k = kv; b = kbound(kv); mk = all(w in (0, 0xFFFFFFFF) for w in kv); f = all(((w >> 23) & 0xFF) != 255 for w in kv)
    elif op in FIN:
        n = CLAMPED.get(op, 1)
        bs = [B.get(x) for x in r[:n]]
        if op in ('spu_csflt', 'spu_cuflt'):
            f = True; b = None if bs[0] is None else 33
        elif None in bs or any(x is None for x in r[:n]):
            f = True; b = None
        else:
            bs = [min(x, 128) for x in bs]
            if op == 'spu_fm': bound = bs[0] + bs[1]
            elif op in ('spu_fa', 'spu_fs'): bound = max(bs) + 1
            else: bound = max(bs[0] + bs[1], bs[2]) + 1
            f = bound <= LIM; b = bound if f else BIG
    elif op in CONST_ARMS:
        mk = op in MASK; b = BIG
    elif op in ('spu_ori', 'spu_shlqbyi') and len(a) == 2 and imm(a[1]) == 0 and r[0] is not None:
        f, mk, b, k = r[0] in F, r[0] in M, B.get(r[0]), K.get(r[0])
    elif op in ('spu_rotqbyi', 'spu_shlqbyi') and len(a) == 2 and imm(a[1]) is not None and r[0] is not None:
        rot = op == 'spu_rotqbyi'
        n = imm(a[1]) & (15 if rot else 31)
        s = r[0]
        if s in K:
            bb = kbytes(K[s])
            k = kwords([bb[(i + n) & 15] for i in range(16)] if rot else [bb[i + n] if i + n < 16 else 0 for i in range(16)])
            b = kbound(k)
        elif n % 4 == 0:
            b = B.get(s) if rot else max(B.get(s, -126), -126)          # zero-filled words are the constant 0
        else:
            b = BIG if B.get(s) is not None else (None if rot else -126)
        if n % 4 == 0:
            f = s in F; mk = s in M                                     # whole words moved (shlqbyi: plus zero words)
    elif op == 'spu_selb' and None not in r:
        ba, bb_, bm = B.get(r[0]), B.get(r[1]), B.get(r[2])
        if r[2] in M:
            f = r[0] in F and r[1] in F; mk = r[0] in M and r[1] in M
        if ba is None and bb_ is None: b = None
        elif ba is None or bb_ is None: b = ba if bb_ is None else bb_
        elif bm is None: b = max(ba, bb_)
        elif r[0] in K and r[1] in K and r[2] in K:
            k = tuple((x & ~m | y & m) & 0xFFFFFFFF for x, y, m in zip(K[r[0]], K[r[1]], K[r[2]])); b = kbound(k)
        else: b = BIG
    elif op == 'spu_shufb' and None not in r:
        if r[2] in K:
            f, mk, b, k = shufb_info(K.get(r[0]), K.get(r[1]), K[r[2]], (r[0] in F, r[1] in F), (r[0] in M, r[1] in M),
                                     (B.get(r[0]), B.get(r[1])))
        else:
            b = None if B.get(r[2]) is None else BIG
    elif op in ('spu_and', 'spu_andc') and None not in r:
        if op == 'spu_and':
            f = (r[0] in M and r[1] in F) or (r[0] in F and r[1] in M)
        else:
            f = r[0] in F and r[1] in M
        mk = r[0] in M and r[1] in M
        ba, bb_ = B.get(r[0]), B.get(r[1])
        if ba is None and bb_ is None: b = None
        elif ba is None or bb_ is None: b = -126
        elif r[0] in K and r[1] in K:
            k = tuple((x & y if op == 'spu_and' else x & ~y) & 0xFFFFFFFF for x, y in zip(K[r[0]], K[r[1]])); b = kbound(k)
        else: b = min(ba, bb_) if op == 'spu_and' else ba
    elif op == 'spu_or' and None not in r:
        mk = r[0] in M and r[1] in M
        b = None if all(B.get(x) is None for x in r) else BIG
    elif op == 'spu_ls_read128':
        b = None
    elif not regs:
        b = BIG                                                          # an immediate this pass does not decode
    elif all(B.get(x) is None for x in regs):
        b = None
    elif op in ELEMENTWISE and any(B.get(x) is None for x in regs):
        b = None
    else:
        b = BIG
    F = (F | {d}) if f else (F - {d})
    M = (M | {d}) if mk else (M - {d})
    B = dict(B); K = dict(K)
    if b is None: B.pop(d, None)
    else: B[d] = b
    if k is None: K.pop(d, None)
    else: K[d] = k
    return (F, M, B, K)


def transfer(line, st):
    """state after one statement of a spu_procgen.py procedure"""
    m = ASG.match(line)
    if not m:
        if re.match(r'^\s*(?:(?:L|loc|IR)_\w+: ;( \})?|goto \w+;|if \(.*\) goto \w+;|spu_ls_write128\(.*\);)\s*$', line):
            return st
        killed = set(map(int, REG.findall(line)))   # anything else (hand routines, the link line): what it names is lost
        if line.strip().startswith('{ r0 = spu_link('): killed = {0}
        return kill(st, killed, False)
    return assign(st, int(m.group(1)), m.group(2), args_of(m.group(3)))


def solve(body, succ, entries, step):
    """forward dataflow: IN state per line (None = unreached)"""
    n = len(body)
    IN = [None] * n
    for e in entries: IN[e] = EMPTY
    work = sorted(entries)
    while work:
        i = work.pop()
        out = step(body[i], IN[i])
        for j in succ(i):
            if j in entries: continue
            new = out if IN[j] is None else join(IN[j], out)
            if IN[j] is None or new[0] != IN[j][0] or new[1] != IN[j][1] or new[2] != IN[j][2] or new[3] != IN[j][3]:
                IN[j] = new; work.append(j)
    return IN


def mask_for(IN_i, a, k):
    mask = 0
    for j in range(k):
        rj = reg(a[j])
        if rj is None or IN_i is None or rj not in IN_i[0]: mask |= 1 << j
    return mask


def finite_copy(text, fn):
    m = re.search(r'^static void %s\(spu_context\* ctx\)\n\{\n(.*?)^\}' % re.escape(fn), text, re.S | re.M)
    body = m.group(1).split('\n')
    lab = {}
    for i, ln in enumerate(body):
        lm = re.match(r'^\s*((?:L|loc|IR)_\w+): ;', ln)
        if lm: lab[lm.group(1)] = i
    n = len(body)

    def succ(i):
        s = body[i].strip()
        g = re.match(r'^goto (\w+);$', s)
        if g: return [lab[g.group(1)]]
        g = re.match(r'^if \(.*\) goto (\w+);$', s)
        if g: return [lab[g.group(1)]] + ([i + 1] if i + 1 < n else [])
        g = re.match(r'^\{ r0 = spu_link\(0x[0-9A-F]+\); goto (\w+);$', s)
        if g: return [lab[g.group(1)]]
        if 'return;' in s: return [i + 1] if s.startswith('if (') and i + 1 < n else []
        return [i + 1] if i + 1 < n else []

    IN = solve(body, succ, {0}, transfer)
    out, dropped, kept = [], 0, 0
    for i, ln in enumerate(body):
        mm = ASG.match(ln)
        if mm and mm.group(2) in CLAMPED and IN[i] is not None:
            a = args_of(mm.group(3)); k = CLAMPED[mm.group(2)]
            mask = mask_for(IN[i], a, k)
            dropped += k - bin(mask).count('1'); kept += bin(mask).count('1')
            if mask != (1 << k) - 1:
                ln = '    r%s = %s_n(%s, %d);' % (mm.group(1), mm.group(2), ', '.join(a), mask)
        ln = ln.replace('spu_frest(', 'spu_frest_s(').replace('spu_frsqest(', 'spu_frsqest_s(')   # splat fast path (spu_fnc.h)
        out.append(ln)
    head = ('\n/* ---- spu_finite.py: %s with the clamp dropped from %d of %d float operands (provably finite under '
            'round toward zero) ---- */\nstatic void %s_f(spu_context* ctx)\n{\n'
            '    if ((_mm_getcsr() & 0x6000u) != 0x6000u) { %s(ctx); return; }\n' % (fn, dropped, dropped + kept, fn, fn))
    return head + '\n'.join(out) + '}\n', dropped, dropped + kept

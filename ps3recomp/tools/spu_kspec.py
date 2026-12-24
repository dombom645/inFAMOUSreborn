#!/usr/bin/env python3
"""spu_kspec.py -- local: value-specialised copies of hot lifted SPU functions (see runtime/spu/spu_kspec.h).

A lifted rc / mg function loads the SPU registers it uses into u128 locals on one `u128 r0 = ctx->gpr[0], ...;` line.
Registers that the body never writes are its read-only inputs. Shuffle / select masks and float constants arrive that
way, loaded once by the job's setup code from its constant pool -- the same value on every call.

  capture FILE ADDRS          log the read-only registers' values at entry ([KSPEC] lines, needs a run)
  apply   FILE ADDRS LOG...   for each function whose [KSPEC] line shows registers that never (or almost never)
                              changed: compare them with those values at entry; equal -> a copy of the body in which
                              they are compile-time constants, else the original body. Bit-identical by construction.
  undo    FILE                remove everything this tool added

ADDRS: comma-separated SPU addresses (hex), or @file with one per line. Options for apply:
  --maxmiss F   largest fraction of calls a register may have differed in (default 0.001)
  --mincalls N  ignore functions with fewer captured calls (default 2000)
  --maxregs N   at most N registers per function (most-used first; default 48)
  --capture A   also put capture probes into these functions (not specialised in this pass), so the next run
                captures them while the specialised ones are being measured
Idempotent: capture / apply first undo the previous pass.
"""
import re, sys, collections

MARK = '/* KSPEC */'
BEGIN, END = '/* KSPEC-BEGIN */', '/* KSPEC-END */'
INCLUDE = '#include "spu_kspec.h"   ' + MARK


def undo(t):
    out, skip = [], False
    for ln in t.split('\n'):
        if BEGIN in ln: skip = True
        if not skip and MARK not in ln: out.append(ln)
        if END in ln: skip = False
    return '\n'.join(out)


FN = re.compile(r'^(void (\w+?)_rc_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n)(.*?)^\}', re.S | re.M)
DECL_REG = re.compile(r'\br(\d+) = ctx->gpr\[(\d+)\]')
WRITE = re.compile(r'(?<![\w>.\[])r(\d+)\s*(?:[-+*/|&^]|<<|>>)?=(?!=)')
LABEL = re.compile(r'^\s*([A-Za-z_]\w*):\s*;?\s*$')


def analyse(body):
    """-> (lines, decl index, read-only regs in order of first use, use counts) or None"""
    L = body.split('\n')
    di = [i for i, l in enumerate(L) if l.strip().startswith('u128 ') and 'ctx->gpr[' in l]
    if len(di) != 1: return None
    d = di[0]
    regs = [int(a) for a, b in DECL_REG.findall(L[d]) if a == b]
    rest = '\n'.join(L[d + 1:])
    if re.search(r'&r\d+\b', rest) or re.search(r'\bstatic\b', rest): return None
    written = set(int(x) for x in WRITE.findall(rest))
    ro = [r for r in regs if r not in written]
    uses = collections.Counter(int(x) for x in re.findall(r'(?<![\w>.\[])r(\d+)\b', rest))
    ro = [r for r in ro if uses[r]]
    return L, d, ro, uses


def short(prefix, addr):
    m = re.match(r'jobmod_([0-9a-f]{4})', prefix)
    return '%s_%X' % (m.group(1) if m else prefix[-6:], addr)


def parse_addrs(s):
    if s.startswith('@'): s = ','.join(l.split('#')[0].strip() for l in open(s[1:]) if l.split('#')[0].strip())
    return [int(x, 16) for x in s.split(',') if x.strip()]


def guard_at(L, d):
    """index after which the guard goes: after the decl line, or after a `spu_ibf_top: ;` right below it"""
    i = d + 1
    while i < len(L) and L[i].strip().startswith('/*') and L[i].strip().endswith('*/') and 'KSPEC' not in L[i]: i += 1
    if i < len(L) and re.match(r'^\s*spu_ibf_top:\s*;?\s*$', L[i]): return i
    return d


def capture(t, addrs):
    n = 0
    def fix(m):
        nonlocal n
        head, prefix, a, body = m.group(1), m.group(2), int(m.group(3), 16), m.group(4)
        if a not in addrs: return m.group(0)
        an = analyse(body)
        if not an or not an[2]: print('  %05X: skipped (no read-only registers / unusual layout)' % a, file=sys.stderr); return m.group(0)
        L, d, ro, uses = an
        ro = ro[:64]
        g = guard_at(L, d)
        cap = ('\tSPU_KSPEC_CAP("%s", ((const u128[]){%s}), ((const unsigned char[]){%s}), %d);   %s'
               % (short(prefix, a), ', '.join('r%d' % r for r in ro), ', '.join(str(r) for r in ro), len(ro), MARK))
        L.insert(g + 1, cap)
        n += 1
        return head + '\n'.join(L) + '}'
    t = FN.sub(fix, t)
    return t, n


def parse_log(paths):
    best = {}
    for p in paths:
        for ln in open(p, errors='replace'):
            m = re.match(r'\[KSPEC\] (\S+) calls=(\d+)(.*)', ln)
            if not m: continue
            name, calls = m.group(1), int(m.group(2))
            regs = {int(r): (int(lo, 16), int(hi, 16), int(ms)) for r, lo, hi, ms in
                    re.findall(r' r(\d+)=([0-9A-F]{16}):([0-9A-F]{16})/(\d+)', m.group(3))}
            if name not in best or calls > best[name][0]: best[name] = (calls, regs)
    return best


def apply(t, addrs, log, maxmiss, mincalls, maxregs):
    n = 0; nk = 0
    def fix(m):
        nonlocal n, nk
        head, prefix, a, body = m.group(1), m.group(2), int(m.group(3), 16), m.group(4)
        if a not in addrs: return m.group(0)
        name = short(prefix, a)
        if name not in log: print('  %s: no capture' % name, file=sys.stderr); return m.group(0)
        calls, regs = log[name]
        an = analyse(body)
        if not an: return m.group(0)
        L, d, ro, uses = an
        if calls < mincalls: print('  %s: %d calls < %d, skipped' % (name, calls, mincalls), file=sys.stderr); return m.group(0)
        ks = [r for r in ro if r in regs and regs[r][2] <= maxmiss * calls]
        ks.sort(key=lambda r: -uses[r]); ks = sorted(ks[:maxregs])
        if not ks: print('  %s: no stable registers' % name, file=sys.stderr); return m.group(0)
        g = guard_at(L, d)
        cond = ' | '.join('SPU_KS_NE(r%d, 0x%016XULL, 0x%016XULL)' % (r, regs[r][0], regs[r][1]) for r in ks)
        guard = '\tif (spu_ks_on() && !(%s)) goto ks_entry;   %s' % (cond, MARK)
        body_lines = L[g + 1:]
        while body_lines and not body_lines[-1].strip(): body_lines.pop()
        labels = set()
        for l in body_lines:
            lm = LABEL.match(l)
            if lm and lm.group(1) not in ('default',): labels.add(lm.group(1))
        clone = []
        for l in body_lines:
            lm = LABEL.match(l)
            if lm and lm.group(1) == 'spu_ibf_top': continue      # gotos (also inside SPU_IBF macros) keep the original's
            for lb in labels:
                if lb != 'spu_ibf_top': l = re.sub(r'\b%s\b' % lb, 'ks_' + lb, l)
            l = re.sub(r'(?<![\w>.\[])r(\d+)\b', lambda mm: ('k_%s' % mm.group(1)) if int(mm.group(1)) in ks else mm.group(0), l)
            clone.append(l)
        consts = ['\tconst u128 k_%d = {{0x%016XULL, 0x%016XULL}};' % (r, regs[r][0], regs[r][1]) for r in ks]
        tail = ['\treturn;   ' + BEGIN, 'ks_entry: {', '\t/* %s: %d registers fixed at the values captured over %d calls */' % (name, len(ks), calls)] \
               + consts + clone + ['\t}   ' + END]
        L = L[:g + 1] + [guard] + body_lines + tail
        n += 1; nk += len(ks)
        print('  %s: %d of %d read-only registers fixed' % (name, len(ks), len(ro)), file=sys.stderr)
        return head + '\n'.join(L) + '\n}'
    t = FN.sub(fix, t)
    return t, n, nk


def add_include(t):
    if INCLUDE in t: return t
    i = t.find('#include "spu_ibf.h"')
    j = t.find('\n', i) + 1 if i >= 0 else 0
    return t[:j] + INCLUDE + '\n' + t[j:]


def main():
    a = sys.argv[1:]
    if not a: print(__doc__); return 2
    opts = {'--maxmiss': 0.001, '--mincalls': 2000, '--maxregs': 48, '--capture': ''}
    pos = []
    i = 0
    while i < len(a):
        if a[i] in opts: opts[a[i]] = type(opts[a[i]])(a[i + 1]); i += 2
        else: pos.append(a[i]); i += 1
    mode, path = pos[0], pos[1]
    t = open(path, encoding='utf-8', errors='surrogateescape', newline='').read()
    crlf = '\r\n' in t
    if crlf: t = t.replace('\r\n', '\n')
    t = undo(t)
    if mode == 'undo':
        pass
    elif mode == 'capture':
        t, n = capture(t, set(parse_addrs(pos[2])))
        t = add_include(t)
        print('%s: capture in %d functions' % (path, n), file=sys.stderr)
    elif mode == 'apply':
        sa = set(parse_addrs(pos[2]))
        t, n, nk = apply(t, sa, parse_log(pos[3:]), opts['--maxmiss'], opts['--mincalls'], opts['--maxregs'])
        print('%s: %d functions specialised, %d registers' % (path, n, nk), file=sys.stderr)
        if opts['--capture']:
            t, nc = capture(t, set(parse_addrs(opts['--capture'])) - sa)
            print('%s: capture in %d more functions' % (path, nc), file=sys.stderr)
        t = add_include(t)
    else:
        print(__doc__); return 2
    if crlf: t = t.replace('\n', '\r\n')
    open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(t)
    return 0


if __name__ == '__main__':
    sys.exit(main())

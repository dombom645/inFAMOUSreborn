#!/usr/bin/env python3
"""spu_natives_apply.py -- local: hook hand-written natives into register-cached lifted SPU code.

For every <spu dir>/<module>/native.h, reads its `NATIVE <addr> <native fn> <frame bytes>` lines and, in that
module's spu_recomp_rc.c and spu_recomp_mg.c (where present), includes native.h after spu_helpers_vec.h and puts
    SPU_NATIVE_HOOK(ctx, <native fn>, <the function itself>, <frame>);
first in each listed function (runtime/spu/spu_native.h). `PROBE <addr> <name>` lines put
    SPU_NATIVE_PROBE(ctx, <the function itself>, "<name>");
there instead: timing and slowdown only (SPU_PROBE / SPU_PROBE_SLOW), for functions with no native yet.
`ATOMIC <addr> <native fn> <link reg>` lines (natives that do lock-line ops, `int fn(spu_context*, int dry)`) put
    SPU_NATIVE_HOOK_LL(ctx, <native fn>, <the function itself>, <link reg>);
there.
`INJECT <addr> <macro>` lines put  <macro>(ctx);  there as they are: the module's native.h defines the macro (hand
natives for a loop inside a function, with their own entry / exit checks). `INJECT_LABEL <addr> <macro>` does the same
at the label loc_<addr> of merged functions (spu_merge.py), where registers live in locals (the macro saves / reloads).
`ONLY <image>` limits the whole list to one image of a file that holds several (wwsplug: wwsplug04).
Idempotent: lines it added carry a marker and are
replaced on every run, so editing native.h's list and re-running is enough. --undo removes them.
usage: spu_natives_apply.py <spu dir> [--undo]"""
import os, re, sys

MARK = '/* spu_natives_apply */'


def apply(path, natives, undo, regions=None, probes=None, externs=None, loops=None, loopcalls=None, atomics=None, injects=None, labels=None, only=None):
    regions = regions or {}; probes = probes or {}; externs = externs or set(); loops = loops or {}; loopcalls = loopcalls or {}
    atomics = atomics or {}; injects = injects or {}; labels = labels or {}
    s = open(path, encoding='utf-8', errors='surrogateescape', newline='').read()
    nl = '\r\n' if '\r\n' in s else '\n'
    lines = [l for l in s.split(nl) if MARK not in l]
    n = 0
    if not undo and (natives or regions or probes or externs or loops or loopcalls or atomics or injects or labels):
        out = []
        for l in lines:
            out.append(l)
            if l.startswith('#include "spu_helpers_vec.h"'):
                out.append('#include "native.h"   ' + MARK)
            m = re.match(r'^(?:static\s+)?void (\w+?_rc_spu_func_([0-9A-F]{8}))\(spu_context\* ctx\) \{$', l)
            if m and only and not m.group(1).startswith(only + '_rc_'): m = None   # ONLY <image>: files that hold several images
            a = int(m.group(2), 16) if m else None
            lb = labels and re.match(r'loc_([0-9A-Fa-f]{8}):', l)
            if lb and int(lb.group(1), 16) in labels:
                out.append('\t%s(ctx);   %s' % (labels[int(lb.group(1), 16)], MARK)); n += 1
            if a in injects:
                out.append('\t%s(ctx);   %s' % (injects[a], MARK)); n += 1
            if a in regions:
                fn, stop, exits = regions[a]
                pre = m.group(1)[:-8]
                out.append('\tSPU_NATIVE_REGION_ENTER(ctx, %s, 0x%Xu, 0x%Xu)   %s' % (fn, a, stop, MARK))
                cases = ' '.join('case 0x%X: ctx->pc = 0x%X; SPU_XFER(ctx, %s%08X);' % (e, e, pre, e) for e in exits)
                out.append('\tif (_nat_pc != 0x%Xu) switch (_nat_pc) { %s default: ctx->pc = _nat_pc; g_spu_trampoline_fn = spu_indirect_branch; return; }   %s'
                           % (a, cases, MARK)); n += 1
            if a in loops:
                fn, exits = loops[a]
                pre = m.group(1)[:-8]
                out.append('\tSPU_NATIVE_LOOP_ENTER(ctx, %s, 0x%Xu)   %s' % (fn, a, MARK))
                cases = ' '.join('case 0x%X: ctx->pc = 0x%X; SPU_XFER(ctx, %s%08X);' % (e, e, pre, e) for e in exits)
                out.append('\tif (_nat_pc != 0x%Xu) switch (_nat_pc) { %s case SPU_NATIVE_HALTED: return; default: ctx->pc = _nat_pc; g_spu_trampoline_fn = spu_indirect_branch; return; }   %s'
                           % (a, cases, MARK)); n += 1
            if a in loopcalls:
                out.append('\tSPU_NATIVE_LOOPCALL_LR(ctx, %s, 0x%Xu, %d);   %s' % (m.group(1), a, loopcalls[a], MARK)); n += 1
            if any(a == r[1] for r in regions.values()):
                out.append('\tSPU_NATIVE_REGION_STOP(ctx);   %s' % MARK)
            if m and int(m.group(2), 16) in atomics:
                fn, lr = atomics[int(m.group(2), 16)]
                out.append('\tSPU_NATIVE_HOOK_LL(ctx, %s, %s, %d);   %s' % (fn, m.group(1), lr, MARK)); n += 1
            elif m and int(m.group(2), 16) in natives:
                fn, fr = natives[int(m.group(2), 16)]
                out.append('\tSPU_NATIVE_HOOK(ctx, %s, %s, %s);   %s' % (fn, m.group(1), fr, MARK)); n += 1
            elif m and int(m.group(2), 16) in externs:
                out.append('\tSPU_NATIVE_EXTERN(ctx, %s, 0x%Xu);   %s' % (m.group(1), int(m.group(2), 16), MARK)); n += 1
            elif m and int(m.group(2), 16) in probes:
                out.append('\tSPU_NATIVE_PROBE(ctx, %s, "%s");   %s' % (m.group(1), probes[int(m.group(2), 16)], MARK)); n += 1
        if not any(MARK in l and 'include' in l for l in out):
            raise SystemExit('no spu_helpers_vec.h include in ' + path)
        lines = out
    open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(nl.join(lines))
    return n


def main():
    root = sys.argv[1]; undo = '--undo' in sys.argv
    for d in sorted(os.listdir(root)):
        nh = os.path.join(root, d, 'native.h')
        if not os.path.isfile(nh): continue
        natives = {}; regions = {}; probes = {}
        for a, nm in re.findall(r'^\s*\*?\s*PROBE\s+(0x[0-9A-Fa-f]+)\s+(\w+)\s*$', open(nh, encoding='utf-8').read(), re.M):
            probes[int(a, 16)] = nm
        for a, fn, st, ex in re.findall(r'^\s*\*?\s*REGION\s+(0x[0-9A-Fa-f]+)\s+(\w+)\s+(0x[0-9A-Fa-f]+)((?:\s+0x[0-9A-Fa-f]+)*)\s*$',
                                        open(nh, encoding='utf-8').read(), re.M):
            regions[int(a, 16)] = (fn, int(st, 16), [int(x, 16) for x in ex.split()])
        txt = open(nh, encoding='utf-8').read()
        loops = {}
        for a, fn, ex in re.findall(r'^\s*\*?\s*LOOP\s+(0x[0-9A-Fa-f]+)\s+(\w+)((?:\s+0x[0-9A-Fa-f]+)*)\s*$', txt, re.M):
            loops[int(a, 16)] = (fn, [int(x, 16) for x in ex.split()])
        loopcalls = {}   # addr -> the callers' link register (LOOPCALL 0x...[:lr])
        for ln in re.findall(r'^\s*\*?\s*LOOPCALL((?:\s+0x[0-9A-Fa-f]+(?::\d+)?)+)\s*$', txt, re.M):
            for x in ln.split():
                a, _, lr = x.partition(':'); loopcalls[int(a, 16)] = int(lr or 0)
        externs = set(int(a, 16) for a in re.findall(r'^\s*\*?\s*EXTERN\s+(0x[0-9A-Fa-f]+)\s*$', open(nh, encoding='utf-8').read(), re.M))
        for a, fn, fr in re.findall(r'^\s*\*?\s*NATIVE\s+(0x[0-9A-Fa-f]+)\s+(\w+)\s+(0x[0-9A-Fa-f]+|\d+)\s*$',
                                    open(nh, encoding='utf-8').read(), re.M):
            natives[int(a, 16)] = (fn, fr)
        atomics = {}   # addr -> (native fn, link register)
        for a, fn, lr in re.findall(r'^\s*\*?\s*ATOMIC\s+(0x[0-9A-Fa-f]+)\s+(\w+)\s+(\d+)\s*$', txt, re.M):
            atomics[int(a, 16)] = (fn, int(lr))
        injects = {int(a, 16): mac for a, mac in re.findall(r'^\s*\*?\s*INJECT\s+(0x[0-9A-Fa-f]+)\s+(\w+)\s*$', txt, re.M)}
        only = re.search(r'^\s*\*?\s*ONLY\s+(\w+)\s*$', txt, re.M); only = only and only.group(1)
        labels = {int(a, 16): mac for a, mac in re.findall(r'^\s*\*?\s*INJECT_LABEL\s+(0x[0-9A-Fa-f]+)\s+(\w+)\s*$', txt, re.M)}
        for f in ('spu_recomp_rc.c', 'spu_recomp_mg.c'):
            p = os.path.join(root, d, f)
            if os.path.isfile(p):
                if regions and f.endswith('_mg.c'):
                    print('%-40s %-16s regions need the rc file: not hooked (remove it to use rc)' % (d, f)); continue
                n = apply(p, natives, undo, regions, probes, externs, loops, loopcalls, atomics, injects, labels, only)
                print('%-40s %-16s %s' % (d, f, 'removed' if undo else '%d hook(s), %d listed' % (n, len(natives) + len(regions) + len(probes) + len(externs) + len(loops) + len(loopcalls) + len(atomics) + len(injects) + len(labels))))


if __name__ == '__main__':
    main()

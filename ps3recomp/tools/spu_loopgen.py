#!/usr/bin/env python3
"""spu_loopgen.py -- local: generate a native LOOP for a lifted SPU job module (see runtime/spu/spu_native.h, loops).

Like spu_natgen.py's regions, but for a job's main loop that does more than pure work: it issues DMA and waits on
tags (channel reads/writes), flips the interrupt enable through `bid`/`bie` indirect branches to constant targets,
and calls lifted procedures (the per-item handlers). One C function runs the whole loop:
  - SPU registers are C locals for the whole loop (the merged lift spills and reloads ~100 of them at every hop);
  - hops between the loop's chunks are gotos, with the per-hop checks SPU_XFER makes (a pending SPU interrupt, the
    slow per-hop hook): when one fires, the loop writes back every register and returns the target pc, and the
    lifted code continues there exactly as the hop would have;
  - indirect branches become switches over the loop's chunks (any other target exits);
  - calls of the DMA helper listed as `inline` become its channel writes in place; other calls are the lift's own
    call sequence through spu_loop_call (every register written back before, reloaded after: exact by
    construction), which replays the call in check mode;
  - the code of every instruction is the lift's own (same spu_* helpers, same order).
step = 1 returns at the next hop to the loop's entry (one item), for the check.

usage: spu_loopgen.py <spu_recomp.c> <spec.py>     (prints C; spec.py defines the dict LOOP)
  LOOP = dict(name=..., entry=0x..., region=[chunk addrs], inline={helper addr: [chunk addrs of its body]},
             nostop=[chunk addrs entered without the per-hop stop check (straight-line splits; never the entry)],
              prefix='jobmod_..._rc_spu_func_')
"""
import re, sys

LINE_GPR = re.compile(r'ctx->gpr\[(\d+)\]')
CALL = re.compile(r'^ctx->gpr\[(\d+)\] = spu_link\(0x([0-9A-F]+)\); \{ int32_t _si = \(int32_t\)ctx->image_id; '
                  r'ctx->host_depth\+\+; \w+_spu_func_([0-9A-F]{8})\(ctx\); spu_drain_call\(ctx, 0x[0-9A-F]+\); '
                  r'ctx->host_depth--; spu_img_restore\(ctx, _si\); \}$')
XFER = re.compile(r'^\{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}$')
IFX = re.compile(r'^if \((.*)\) \{ ctx->pc = 0x([0-9A-F]+); SPU_XFER\(ctx, \w+_spu_func_([0-9A-F]{8})\); \}$')
IB = re.compile(r'^(?:ctx->int_enable = ([01]); )?ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return;$')
IFIB = re.compile(r'^if \((.*)\) \{ ctx->pc = ctx->gpr\[(\d+)\]\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return; \}$')
RET = re.compile(r'^(?:ctx->int_enable = ([01]); )?SPU_RET(?:_REG)?\(ctx(?:, \d+)?\);$')
HALT = re.compile(r'^(if \(.*\) \{ extern void spu_halt\(spu_context\*\); fprintf\(.*\); ctx->status = SPU_STATUS_STOPPED_BY_HALT; )spu_halt\(ctx\); return; \}$')
WRCH = re.compile(r'^spu_wrch\(ctx, (\w+), ctx->gpr\[(\d+)\]\);$')
RDCH = re.compile(r'^ctx->gpr\[(\d+)\] = spu_rdch\(ctx, (\w+)\);$')
RCHCNT = re.compile(r'^ctx->gpr\[(\d+)\] = spu_pref_u32\(spu_rchcnt\(ctx, (\w+)\)\);$')
LABEL = re.compile(r'^loc_([0-9A-F]{8}):$')
GOTO = re.compile(r'^if \((.*)\) goto loc_([0-9A-F]{8});$')


def load_lift(path):
    t = open(path, encoding='utf-8', errors='surrogateescape').read()
    fns = {}
    for m in re.finditer(r'^void (\w+?)_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n(.*?)^\}', t, re.S | re.M):
        fns[int(m.group(2), 16)] = [l.strip() for l in m.group(3).split('\n') if l.strip()]
    return fns


def sub(s):
    return LINE_GPR.sub(lambda m: 'r%s' % m.group(1), s)


def main():
    fns = load_lift(sys.argv[1])
    spec = {}
    exec(open(sys.argv[2]).read(), spec)
    S = spec['LOOP']
    name, entry, region, pre = S['name'], S['entry'], set(S['region']), S['prefix']
    inline = S.get('inline', {})
    addrs = sorted(fns)
    used = set()
    for a in list(region) + [c for v in inline.values() for c in v]:
        for l in fns[a]:
            used |= set(int(x) for x in LINE_GPR.findall(l))
    used |= {0, 1}
    U = sorted(used)
    wb = ' '.join('ctx->gpr[%d] = r%d;' % (r, r) for r in U)
    rl = ' '.join('r%d = ctx->gpr[%d];' % (r, r) for r in U)
    calls = set(); exits = set(); links = {}

    def ex(t):
        exits.add(t)
        return '{ _x = 0x%X; goto L_exit; }' % t

    nostop = set(S.get('nostop', ())) - {entry}
    def hop(t):
        if t not in region:
            return ex(t)
        stop = 'if (step) { _x = 0x%X; goto L_exit; } ' % t if t == entry else ''
        if t in nostop:   # a straight-line chunk split: the loop's back edge checks once per item
            return '{ ctx->steps++; goto L_%X; }' % t
        return ('{ %sif (__builtin_expect(SPU_LOOP_HOP_STOP(ctx), 0)) { _x = 0x%X; goto L_exit; } ctx->steps++; goto L_%X; }'
                % (stop, t, t))

    def body(a, lines, nxt, in_inline=False):
        out = []; terminal = False
        for l in lines:
            terminal = False
            if l.startswith('/*') and l.endswith('*/;'):
                continue
            m = CALL.match(l)
            if m:
                lr, ret, c = int(m.group(1)), int(m.group(2), 16), int(m.group(3), 16)
                if c in inline:
                    out.append('r%d = spu_link(0x%X);   /* call 0x%X, inline */' % (lr, ret, c))
                    for ch in inline[c]:
                        out += ['    ' + x for x in body(ch, fns[ch], None, True)]
                else:
                    if links.setdefault(c, lr) != lr: raise SystemExit('0x%X called with link r%d and r%d' % (c, links[c], lr))
                    calls.add(c)
                    out.append('{ r%d = spu_link(0x%X); %s spu_loop_call(ctx, %s%08X, 0x%X, 0x%X); %s spu_rc_ls = ctx->ls; }'
                               % (lr, ret, wb, pre, c, c, ret, rl))
                continue
            m = XFER.match(l)
            if m:
                t = int(m.group(1), 16)
                out.append(hop(t)); terminal = True; continue
            m = IFX.match(l)
            if m:
                out.append('if (%s) %s' % (sub(m.group(1)), hop(int(m.group(2), 16)))); continue
            m = IFIB.match(l)
            if m and not in_inline:
                r = int(m.group(2)); tg = sorted(region)
                cases = ' '.join('case 0x%X: %s' % (t, hop(t)) for t in tg)
                out.append('if (%s) { switch (spu__p32(r%d) & SPU_LS_MASK) { %s default: { _x = spu__p32(r%d) & SPU_LS_MASK; goto L_exit; } } }'
                           % (sub(m.group(1)), r, cases, r))
                continue
            m = IB.match(l)
            if m:
                if m.group(1): out.append('ctx->int_enable = %s;' % m.group(1))
                r = int(m.group(2))
                if in_inline:   # the helper's bid/bie to its own next chunk: a no-op once inlined
                    out.append('/* ib r%d (inline helper) */' % r); terminal = True; continue
                tg = sorted(region)
                cases = ' '.join('case 0x%X: %s' % (t, hop(t)) for t in tg)
                out.append('switch (spu__p32(r%d) & SPU_LS_MASK) { %s default: { _x = spu__p32(r%d) & SPU_LS_MASK; goto L_exit; } }'
                           % (r, cases, r))
                terminal = True; continue
            m = RET.match(l)
            if m:
                if not in_inline: raise SystemExit('RET in loop chunk %X' % a)
                if m.group(1): out.append('ctx->int_enable = %s;' % m.group(1))
                terminal = True; continue
            m = HALT.match(l)
            if m:
                out.append(sub(m.group(1)) + wb + ' spu_halt(ctx); return SPU_NATIVE_HALTED; }'); continue
            m = WRCH.match(l)
            if m:
                out.append('spu_wrch(ctx, %s, r%s); spu_rc_ls = ctx->ls;' % (m.group(1), m.group(2))); continue
            m = RDCH.match(l)
            if m:
                out.append('r%s = spu_rdch(ctx, %s); spu_rc_ls = ctx->ls;' % (m.group(1), m.group(2))); continue
            m = RCHCNT.match(l)
            if m:
                out.append('r%s = spu_pref_u32(spu_rchcnt(ctx, %s)); spu_rc_ls = ctx->ls;' % (m.group(1), m.group(2))); continue
            m = LABEL.match(l)
            if m:
                out.append('Lloc_%X: ;' % int(m.group(1), 16)); continue
            m = GOTO.match(l)
            if m:
                out.append('if (%s) goto Lloc_%X;' % (sub(m.group(1)), int(m.group(2), 16))); continue
            if l.startswith('ctx->gpr[') or l.startswith('spu_ls_write128('):
                if 'spu_rdch' in l or 'spu_wrch' in l or 'spu_func_' in l or 'ctx->' in LINE_GPR.sub('', l):
                    raise SystemExit('cannot translate in %X: %s' % (a, l))
                out.append(sub(l)); continue
            raise SystemExit('cannot translate in %X: %s' % (a, l))
        if not terminal and not in_inline:
            out.append(hop(nxt))
        return out

    code = []
    for a in sorted(region):
        nxt = addrs[addrs.index(a) + 1]
        code.append('L_%X: ;' % a)
        code += ['    ' + x for x in body(a, fns[a], nxt)]
    out = ['/* ---- generated by ps3recomp/tools/spu_loopgen.py from spu_recomp.c: do not edit by hand ---- */']
    for c in sorted(calls):
        out.append('void %s%08X(spu_context* ctx);' % (pre, c))
    out.append('/* calls: list them in native.h as  LOOPCALL %s */' % ' '.join('0x%08X' % c + (':%d' % links[c] if links[c] else '') for c in sorted(calls)))
    out.append('/* exits: %s */' % ' '.join('0x%X' % e for e in sorted(exits)))
    out += ['static uint32_t %s(spu_context* ctx, int step)' % name, '{',
            '    uint8_t* spu_rc_ls = ctx->ls;',
            '    if (!SPU_LOOP_ENTRY_OK(ctx)) return 0x%X;' % entry,
            '    uint32_t _x;',
            '    u128 ' + ', '.join('r%d = ctx->gpr[%d]' % (r, r) for r in U) + ';',
            '    goto L_%X;' % entry]
    out += ['    ' + x for x in code]
    out += ['L_exit:', '    ' + wb, '    return _x;', '}']
    text = '\n'.join(out)
    text = re.sub(r'\b(r\d+)\._u16\[0\]', r'((uint16_t)spu__p32(\1))', text)
    text = re.sub(r'\b(r\d+)\._u32\[0\]', r'spu__p32(\1)', text)
    print(text)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""spu_merge.py -- local perf pass: merge runs of lifted SPU chunks into one C function (plain lift, before spu_regcache.py).

The lifter emits one C function per SPU basic-block chunk; every branch between chunks is an SPU_XFER hop (musttail
+ spu_tlc), and in the register-cached twin each hop also spills the dirty registers to ctx->gpr and the next chunk
reloads them. Like the inFamous 2 lifter's --merge-chunks, this pass gives each GROUP HEAD (a call target; groups
run in address order up to the next call target) a body that holds the head's chunk followed by every member
chunk behind a `loc_XXXXXXXX:` label, and turns branches to group members into gotos. spu_regcache.py then keeps the
registers in locals across the whole group (its may-dirty / liveness analysis already handles labels and gotos).

Every chunk keeps its own standalone function (indirect branches, hops from outside the group, the registration
table): only the head's body changes, so the set of reachable entries is unchanged.

Differences from the hop path: a goto does not store ctx->pc, does not count ctx->steps and does not test for a
pending SPU interrupt -- exactly like the loops the lifter already emits inside one chunk (loc_ labels).

usage: spu_merge.py <in spu_recomp.c> <out spu_recomp.c> [--max-lines N] [--stats]
"""
import re, sys

FHEAD = re.compile(r'^void (\w+?_spu_func_([0-9A-F]{8}))\(spu_context\* ctx\) \{$')
LABEL = re.compile(r'^\s*(loc_[0-9A-Fa-f]+):\s*$')
XFER = r'\{ ctx->pc = 0x[0-9A-F]+; SPU_XFER\(ctx, (\w+?_spu_func_([0-9A-F]{8}))\); \}'
X_PLAIN = re.compile(r'^(\s*)' + XFER + r'\s*$')
X_IF = re.compile(r'^(\s*)if \((.*)\) ' + XFER + r'\s*$')
X_LINK = re.compile(r'^(\s*)(ctx->gpr\[\d+\] = spu_link\(0x[0-9A-F]+\);) ' + XFER + r'\s*$')
CALL = re.compile(r'\b(\w+?_spu_func_[0-9A-F]{8})\(ctx\);')
TERM = re.compile(r'^\s*(?:goto loc_[0-9A-Fa-f]+;|return;|SPU_RET\(ctx\);|' + XFER + r'|.*\breturn;\s*\}?\s*$)')


def parse(lines):
    funcs = []                       # (name, addr, head line index, end line index)
    i = 0
    while i < len(lines):
        m = FHEAD.match(lines[i])
        if m:
            j = i + 1
            while lines[j] != '}': j += 1
            funcs.append((m.group(1), int(m.group(2), 16), i, j))
            i = j
        i += 1
    return funcs


def terminal(body):
    for l in reversed(body):
        if not l.strip(): continue
        s = l.strip()
        if s.startswith('if ') or s.startswith('if('): return False
        return bool(TERM.match(l))
    return False


def labels_of(body):
    return {LABEL.match(l).group(1) for l in body if LABEL.match(l)}


def rewrite(body, members):
    out = []; n = 0
    for l in body:
        m = X_PLAIN.match(l)
        if m and m.group(2) in members:
            out.append('%sgoto loc_%s;' % (m.group(1), m.group(3))); n += 1; continue
        m = X_IF.match(l)
        if m and m.group(3) in members and 'ctx' in m.group(2) and not re.search(r'\bctx->(?!gpr\[)', m.group(2)):
            out.append('%sif (%s) goto loc_%s;' % (m.group(1), m.group(2), m.group(4))); n += 1; continue
        m = X_LINK.match(l)
        if m and m.group(3) in members:
            out.append(m.group(1) + m.group(2)); out.append('%sgoto loc_%s;' % (m.group(1), m.group(4))); n += 1; continue
        out.append(l)
    return out, n


def merge(src, max_lines=4000):
    nl = '\r\n' if '\r\n' in src else '\n'
    lines = src.replace('\r\n', '\n').split('\n')
    funcs = parse(lines)
    if not funcs: return src, {}
    called = set()
    for l in lines:
        for m in CALL.finditer(l): called.add(m.group(1))
        m = X_LINK.match(l)
        if m: called.add(m.group(2))
    byaddr = sorted(funcs, key=lambda f: f[1])
    groups = []; cur = None
    for f in byaddr:
        nlines = f[3] - f[2]
        if cur is None or f[0] in called or cur['lines'] + nlines > max_lines:
            cur = {'fs': [f], 'lines': nlines}; groups.append(cur)
        else:
            cur['fs'].append(f); cur['lines'] += nlines
    newbody = {}; st = {'groups': 0, 'members': 0, 'gotos': 0}
    for g in groups:
        fs = g['fs']
        if len(fs) < 2: continue
        # labels must stay unique in the merged function: stop the group at the first member that would clash
        seen = labels_of(lines[fs[0][2] + 1:fs[0][3]]) | {'loc_%08X' % fs[0][1]}
        keep = [fs[0]]
        for f in fs[1:]:
            lab = labels_of(lines[f[2] + 1:f[3]]); own = 'loc_%08X' % f[1]
            if (lab | {own}) & seen: break
            seen |= lab | {own}; keep.append(f)
        if len(keep) < 2: continue
        members = {f[0] for f in keep}
        body = []; ng = 0
        for k, f in enumerate(keep):
            b = lines[f[2] + 1:f[3]]
            own = 'loc_%08X' % f[1]
            first = next((l for l in b if l.strip()), '')
            if not (LABEL.match(first) and LABEL.match(first).group(1) == own):
                body.append(own + ':')
            rb, n = rewrite(b, members); ng += n
            body.extend(rb)
            if k + 1 < len(keep) and not terminal(rb):
                body.append('\treturn;')     # falling off a chunk's end returns to the dispatcher
        if ng == 0: continue
        newbody[keep[0][2]] = (keep[0][3], body)
        st['groups'] += 1; st['members'] += len(keep) - 1; st['gotos'] += ng
    out = []; i = 0
    while i < len(lines):
        if i in newbody:
            end, body = newbody[i]
            out.append(lines[i]); out.extend(body); out.append('}'); i = end + 1; continue
        out.append(lines[i]); i += 1
    return nl.join(out), st


def main():
    a = sys.argv[1:]
    mx = 4000
    if '--max-lines' in a: mx = int(a[a.index('--max-lines') + 1])
    src = open(a[0], encoding='utf-8', errors='surrogateescape', newline='').read()
    dst, st = merge(src, mx)
    open(a[1], 'w', encoding='utf-8', errors='surrogateescape', newline='').write(dst)
    print('%-60s %s' % (a[0][-60:], st))


if __name__ == '__main__':
    main()

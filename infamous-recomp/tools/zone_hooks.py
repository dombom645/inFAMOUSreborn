"""Puts the calls of zone_load.cpp into the lifted code (recompiled/ is not in git). Run from infamous-recomp; does nothing
where they already are. A fresh lift needs it again."""
import re
EDITS = [   # function, text that must occur once in it, replacement
    ('func_00217760', 'ctx->gpr[0] = ctx->lr;',
     None),
    ('func_000A5C58', 'ctx->lr = 0x000A5CA4; func_0016F240(ctx); DRAIN_TRAMPOLINE(ctx);\n        /* nop */;\n        ctx->gpr[9] = vm_read32(ctx->gpr[31] + 0xC);\n',
     'ctx->lr = 0x000A5CA4; func_0016F240(ctx); DRAIN_TRAMPOLINE(ctx);\n        ctx->gpr[9] = vm_read32(ctx->gpr[31] + 0xC);\n        if ((uint32_t)ctx->gpr[9] == 0) goto loc_000A5CB4;\n        func_000A5C58_pause(ctx);\n        if ((uint32_t)ctx->gpr[0] != 0) goto loc_000A5E80;\n        ctx->gpr[9] = vm_read32(ctx->gpr[31] + 0xC);\n'),
    ('func_000A6290', 'loc_000A6D24:\n',
     'loc_000A6D24:\n        func_000A6290_pause(ctx);\n        if ((uint32_t)ctx->gpr[0] != 0) goto loc_000A6974;\n'),
    ('func_000A5F68', None, None),
    ('func_000A5520', None, None),
    ('func_0016EFF0', None, None),
    ('func_000E3718', None, None),
    ('func_000E3718', 'ctx->lr = 0x000E3824; func_000E2958(ctx); DRAIN_TRAMPOLINE(ctx);', 'func_000E3718_pause(ctx);\n        if ((uint32_t)ctx->gpr[0] == 0) { ctx->lr = 0x000E3824; func_000E2958(ctx); DRAIN_TRAMPOLINE(ctx); }'),
    ('func_00218F30', None, None),
    ('func_00248BF0', None, None),
    ('func_00248BF0', 'ctx->lr = 0x00249074; func_00247668(ctx); DRAIN_TRAMPOLINE(ctx);', 'ctx->lr = 0x00249074; func_00248BF0_pause(ctx);'),
    ('func_00248BF0', 'ctx->lr = 0x00249190; func_00247668(ctx); DRAIN_TRAMPOLINE(ctx);', 'ctx->lr = 0x00249190; func_00248BF0_pause(ctx);'),
    ('func_00098090', 'ctx->lr = 0x00098304; func_000E2F10(ctx);', 'func_00098090_pause(ctx);\n        ctx->lr = 0x00098304; func_000E2F10(ctx);'),
    ('func_00098090', 'ctx->lr = 0x000983EC; func_000E2F10(ctx);', 'func_00098090_pause(ctx);\n        ctx->lr = 0x000983EC; func_000E2F10(ctx);'),
    ('func_000DF220', None, None),
    ('func_000DF220', 'loc_000DF298:\n', 'loc_000DF298:\n        if (g_spawn_on) func_000DF220_pause(ctx);\n'),
    ('func_000DF220', '        if (g_spawn_on) func_000DF220_pause(ctx);\n', '        if (g_spawn_on) func_000DF220_pause(ctx);\n        func_000DF220_run(ctx);   /* main_script.h */\n        if ((uint32_t)ctx->gpr[0] != 0) goto loc_000DF5D0;\n'),
    ('func_0009D0D8', 'loc_0009D218:\n', 'loc_0009D218:\n        func_0009D0D8_pause(ctx);\n        if ((uint32_t)ctx->gpr[0] != 0) goto loc_0009D248;\n'),
    ('func_0009D0D8', None, None),
    ('func_002507A0', None, None),
    ('func_002520E0', 'ctx->lr = 0x002521C8; func_002506B0(ctx); DRAIN_TRAMPOLINE(ctx);\n', 'ctx->lr = 0x002521C8; func_002506B0(ctx); DRAIN_TRAMPOLINE(ctx);\n        func_002520E0_pause(ctx);\n        if ((uint32_t)ctx->gpr[0] != 0) goto loc_00252158;\n'),
    ('func_000A84F8', 'loc_000A85F8:\n', 'loc_000A85F8:\n        func_000A84F8_pause(ctx);\n'),
]
for n in range(5):
    fn = 'recompiled/ppu_recomp_%03d.cpp' % n
    s = open(fn, encoding='latin1', newline='').read(); s0 = s
    crlf = '\r\n' in s[:2000]
    if crlf: s = s.replace('\r\n', '\n')
    for name, old, new in EDITS:
        i = s.find('\nvoid %s(ppu_context* ctx) {\n' % name)
        if i < 0: continue
        i += 1; j = s.index('\n}\n', i); b = s[i:j]
        if (new is None and name + '_fast' in b) or (new and new in b): print(fn, name, 'has it'); continue
        if new is None:   # first statement after the saved registers
            m = re.search(r'\{\n(?:        uint64_t _cs_\d+ = ctx->gpr\[\d+\];\n)*', b)
            b2 = b[:m.end()] + '        %s_fast(ctx);\n        if ((uint32_t)ctx->gpr[0] != 0) return;\n' % name + b[m.end():]
        else:
            assert b.count(old) == 1, (fn, name, b.count(old)); b2 = b.replace(old, new)
        s = s[:i] + b2 + s[j:]; print(fn, name, 'done')
    if '_fast(ctx);' in s or '_pause(ctx);' in s:
        d = ''.join('void %s(ppu_context* ctx); ' % x for x in sorted(set(re.findall(r'\b(func_[0-9A-F]{8}_(?:fast|pause|run))\(ctx\);', s)))) + 'extern "C" int g_spawn_on;  /* zone_load.cpp */\n'
        s = re.sub(r'(?m)^void func_[0-9A-F]{8}_(?:fast|pause|run)\(ppu_context\* ctx\);.*/\* zone_load\.cpp \*/\n', '', s)
        if True:
            k = s.index('#include "ppu_recomp.h"\n') + len('#include "ppu_recomp.h"\n'); s = s[:k] + d + s[k:]
    if crlf: s = s.replace('\n', '\r\n')
    if s != s0: open(fn, 'w', encoding='latin1', newline='').write(s)
# anim_par.cpp: calls that may hand a build to a helper thread, and the builder's pointer table
PAR = [('func_%s(ctx); DRAIN_TRAMPOLINE(ctx);' % f, 'func_%s_par(ctx); DRAIN_TRAMPOLINE(ctx);' % f) for f in ('003F6FB8', '00401570', '004015D8', '00401698', '00401660')] + [
    ('ctx->gpr[30] = vm_read32(ctx->gpr[2] + -0x7960);', 'ctx->gpr[30] = func_anim_tab(vm_read32(ctx->gpr[2] + -0x7960));')]
for n in range(5):
    fn = 'recompiled/ppu_recomp_%03d.cpp' % n
    s = open(fn, encoding='latin1', newline='').read(); s0 = s; k = 0
    for a, b in PAR: k += s.count(a); s = s.replace(a, b)
    if ('_par(ctx);' in s or 'func_anim_tab(' in s) and '#include "../anim_par.h"' not in s:
        s = s.replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\n#include "../anim_par.h"', 1)
    if s != s0: open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'anim_par', k)
# main_native.cpp: hand-written replacements, by the name of the function called
NAT = ['00369118', '00385F48', '001E1B78', '00383F48', '000D12C0', '0035F460', '00369B30', '000CF3C0', '00372EF0', '00487530', '0035C4D0', '0035E5D8', '0035DBC0', '000CEF88',
       '00389200', '001C0C00', '001C1D18', '001C1EF8', '001C46C8', '001C66B8', '001C5E30', '001B7070', '0015EA48',
       '000D9BE0', '000DA6D8', '002CF5C8', '002235C0', '00222D30', '002601F8',
       '0021FB90', '0021F4B8', '002223C8', '0021EB68', '0021E880', '0022D2D0', '0035B480', '0035EE70', '00207D10', '00204138', '002078F8', '003E0400', '00114F60', '002AF2F8', '0041AA70', '003305E0', '002BA8B0', '0041AF30', '0041AE60', '0041AD20', '0041AC80', '0041B180', '0041B030', '0041A950', '0025CD40', '0025BB90', '0025B920', '0025CF00', '0025B9C8', '00323E40', '00258278', '0031E090', '00260C10', '0025E418', '00025C88', '00025F30', '000259A0', '0014D858', '00253028', '000C95C8', '000CB050', '000C7C90', '00261910', '00169F90', '0044A5A8', '00447DAC', '00337030', '00026970', '00355188', '00355280', '00353A80', '00355B10', '003582E0', '003814A0', '00202D00', '00202E98', '00354D88', '00114250', '000285A0', '00280E28', '003546A0', '00355420', '00219BA8', '003559D0', '000C1620', '00369698']
for n in range(5):
    fn = 'recompiled/ppu_recomp_%03d.cpp' % n
    s = open(fn, encoding='latin1', newline='').read(); s0 = s; k = 0
    for f in NAT: k += s.count('func_%s(ctx); DRAIN_TRAMPOLINE(ctx);' % f); s = s.replace('func_%s(ctx); DRAIN_TRAMPOLINE(ctx);' % f, 'func_%s_nat(ctx); DRAIN_TRAMPOLINE(ctx);' % f)
    if s != s0:
        for f in NAT:
            if 'void func_%s_nat(ppu_context* ctx);' % f not in s: s = s.replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nvoid func_%s_nat(ppu_context* ctx);   /* main_native.cpp */' % f, 1)
        open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'natives', k)
# the same for functions that are only called through the table of all functions
fn = 'recompiled/ppu_recomp_004.cpp'
s = open(fn, encoding='latin1', newline='').read(); s0 = s
for f in ['003305E0', '002BA8B0', '00323E40', '00258278', '0031E090', '0025B9C8', '0025CF00', '00260C10', '0025E418', '0014D858', '000C95C8', '000CB050', '000C7C90', '00261910', '00284BC8', '004BBFA8', '004D1288', '00497638', '00280E28', '003546A0', '00355420', '00219BA8', '003559D0', '000C1620']:
    s = s.replace('{ 0x%sULL, func_%s, ' % (f, f), '{ 0x%sULL, func_%s_nat, ' % (f, f))
    if 'void func_%s_nat(ppu_context* ctx);' % f not in s: s = s.replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nvoid func_%s_nat(ppu_context* ctx);   /* main_native.cpp */' % f, 1)
if s != s0: open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'natives in the table')
# main_native.cpp pair_log: the original of 0035F460 says what it hits (only listened to with MAIN_NATIVE=2)
fn = 'recompiled/ppu_recomp_003.cpp'
s = open(fn, encoding='latin1', newline='').read(); i = s.index('void func_0035F460(ppu_context* ctx) {'); a = 'ctx->lr = 0x0035F798; func_0035A298(ctx);'; j = s.index(a, i)
if s[j - 15:j] != 'pair_log(ctx); ':
    s = s[:j] + 'pair_log(ctx); ' + s[j:]
    s = s.replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nextern "C" void pair_log(ppu_context* ctx);   /* main_native.cpp */', 1)
    open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'pair log')
# zone_load.cpp ps3_movref: the use count (+4) of the menu/TV movie objects is changed by the main thread and the movie loader
# thread with a plain read, add, write; a lost add frees a movie that is still in a list (crash when buying an upgrade)
MOV = ['002C1FB0', '002C3B08', '002C3CB0', '002C9B90', '002CA934', '002CA938']
REF = re.compile(r'(?P<r>ctx->gpr\[(\d+)\]) = vm_read32\((?P<a>ctx->gpr\[\d+\]) \+ (?P<o>0x[04])\);(?P<u>[^\n]*)\n'
                 r'(?P<m>(?:(?!\w+:)[^\n]*\n){0,1}?)\s*ctx->gpr\[\2\] = ctx->gpr\[\2\] \+ \(int64_t\)\((?P<d>-?1)\);\n'
                 r'(?P<n>(?:(?!\w+:)[^\n]*\n){0,4}?)\s*vm_write32\((?P=a) \+ 0x0, (?:\(uint32_t\))?ctx->gpr\[\2\]\);\n')
for n in range(5):
    fn = 'recompiled/ppu_recomp_%03d.cpp' % n
    s = open(fn, encoding='latin1', newline='').read(); s0 = s; crlf = '\r\n' in s[:2000]; k = 0; out = []
    if crlf: s = s.replace('\r\n', '\n')
    pos = 0
    for m in re.finditer(r'\nvoid func_([0-9A-F]{8})\(ppu_context\* ctx\) \{\n', s):
        if not ('00184000' <= m[1] < '00189000' or m[1] in MOV): continue
        j = s.index('\n}\n', m.end()); b, c = REF.subn(lambda x: '%s = ps3_movref((uint32_t)(%s + %s), %s);%s\n%s%s' % (x['r'], x['a'], x['o'], x['d'], x['u'], x['m'], x['n']), s[m.end():j])
        if c: print(fn, m[1], 'movie counts', c); out += [s[pos:m.end()], b]; pos = j; k += c
    if k:
        s = ''.join(out) + s[pos:]
        if 'ps3_movref(uint32_t' not in s: s = s.replace('#include "ppu_recomp.h"\n', '#include "ppu_recomp.h"\nextern "C" uint32_t ps3_movref(uint32_t ea, int d);   /* zone_load.cpp */\n', 1)
        if crlf: s = s.replace('\n', '\r\n')
        open(fn, 'w', encoding='latin1', newline='').write(s)
# cutscene_skip.cpp: the step that waits for the end of a comic looks at the Cross button first
fn = 'recompiled/ppu_recomp_001.cpp'
s = open(fn, encoding='latin1', newline='').read(); a = 'ctx->lr = 0x002C3B3C; func_00187950(ctx);'
if 'ps3_comic_wait(ctx); ' not in s:
    assert s.count(a) == 1
    s = s.replace(a, 'ps3_comic_wait(ctx); ' + a)
    s = s.replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nextern "C" void ps3_comic_wait(ppu_context* ctx);   /* cutscene_skip.cpp */', 1)
    open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'comic skip')
# main_load.h: only the outer call of the spawn cut (the original's own recursion stays)
fn = 'recompiled/ppu_recomp_000.cpp'
s = open(fn, encoding='latin1', newline='').read(); a = 'ctx->lr = 0x001E4848; func_001E4408(ctx);'
if a in s:
    s = s.replace(a, 'ctx->lr = 0x001E4848; func_001E4408_nat(ctx);').replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nvoid func_001E4408_nat(ppu_context* ctx);   /* main_native.cpp */', 1)
    open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'spawn cut')
s = open(fn, encoding='latin1', newline='').read(); a = 'ctx->lr = 0x000A2C74; func_000A2800(ctx);'
if a in s:
    s = s.replace(a, 'ctx->lr = 0x000A2C74; func_000A2800_nat(ctx);').replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nvoid func_000A2800_nat(ppu_context* ctx);   /* main_native.cpp */', 1)
    open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'pointer fixing')

# main_native.cpp SNAP_FIX: the speed Cole keeps after the mover lifted him onto a surface (every call of 002B46B8)
for fn in ('recompiled/ppu_recomp_000.cpp', 'recompiled/ppu_recomp_001.cpp', 'recompiled/ppu_recomp_003.cpp'):
    s = open(fn, encoding='latin1', newline='').read(); s2, n = re.subn(r'(ctx->lr = 0x[0-9A-F]{8}; )func_002B46B8\(ctx\);', r'\1{ void func_002B46B8_nat(ppu_context*); func_002B46B8_nat(ctx); }', s)   # declared at the call: no line moves
    if n: open(fn, 'w', encoding='latin1', newline='').write(s2); print(fn, 'mover', n)

# main_tree.h: the search tree over a zone's objects
fn = 'recompiled/ppu_recomp_001.cpp'
s = open(fn, encoding='latin1', newline='').read(); a = 'ctx->lr = 0x0038D4A4; func_0038D220(ctx);'
if a in s:
    s = s.replace(a, 'ctx->lr = 0x0038D4A4; func_0038D220_nat(ctx);').replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nvoid func_0038D220_nat(ppu_context* ctx);   /* main_native.cpp */', 1)
    open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'object tree')

# main_heap.h: allocate and free ask the hand-written ones first
fn = 'recompiled/ppu_recomp_003.cpp'
s = open(fn, encoding='latin1', newline='').read(); s0 = s
for f, w in (('004541D0', 0), ('00453480', 1)):
    m = re.search(r'\nvoid func_%s\(ppu_context\* ctx\) \{\r?\n' % f, s); t = '        if (heap_nat(ctx, %d)) return;\n' % w
    if not s.startswith(t, m.end()): s = s[:m.end()] + t + s[m.end():]
if 'heap_nat(ppu_context' not in s: s = s.replace('#include "ppu_recomp.h"', '#include "ppu_recomp.h"\nextern "C" int heap_nat(ppu_context* ctx, int what);   /* main_heap.h */', 1)
if s != s0: open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'heap')

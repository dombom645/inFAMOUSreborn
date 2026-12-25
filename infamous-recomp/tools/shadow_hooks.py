"""Puts the shadow map size (SHADOW_RES, rsx_gfxset.h) into the lifted code (recompiled/ is not in git). Run from infamous-recomp;
does nothing where it already is. A fresh lift needs it again.
  func_002539B0 (view, size): gives a square view its size block (+0x8C8 / +0x910), which only the SPU jobs' small-triangle test
    reads. The shadow views get it every frame, so the size has to be right here."""
OLD = '        ctx->gpr[29] = ctx->gpr[4] | ctx->gpr[4];\n        ctx->gpr[30] = vm_read32(ctx->gpr[2] + -0x7C34);\n'
NEW = '        ctx->gpr[29] = ps3_shadow_view_dim((uint32_t)ctx->gpr[4]);   /* shadow_hooks.py */\n        ctx->gpr[30] = vm_read32(ctx->gpr[2] + -0x7C34);\n'
DECL = 'extern "C" uint32_t ps3_shadow_view_dim(uint32_t d);   /* rsx_gfxset.h, shadow_hooks.py */\n'
WANT = 'vm_write16(ctx->gpr[31] + 0x8CA, ctx->gpr[29]);'
n = 0
for k in range(5):
    fn = 'recompiled/ppu_recomp_%03d.cpp' % k
    s = open(fn, encoding='latin1', newline='').read(); crlf = '\r\n' in s[:2000]
    if crlf: s = s.replace('\r\n', '\n')
    i = s.find(WANT)
    if i < 0: continue
    a = s.rindex('vm_write64(ctx->gpr[1] + -0xA0, ctx->gpr[1]); ctx->gpr[1] += -0xA0;', 0, i); b = s[a:i]
    if 'ps3_shadow_view_dim(' in b: print(fn, 'has it'); n += 1; continue
    assert b.count(OLD) == 1 and s.count(WANT) == 1, fn
    s = s[:a] + b.replace(OLD, NEW) + s[i:]
    j = s.index('\nvoid func_') + 1; s = s[:j] + DECL + s[j:]
    if crlf: s = s.replace('\n', '\r\n')
    open(fn, 'w', encoding='latin1', newline='').write(s); print(fn, 'done'); n += 1
assert n == 2, n

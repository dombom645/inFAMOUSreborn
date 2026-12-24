"""Puts the controller stick settings of cellPad.c into the lifted code (recompiled/ is not in git). Run from infamous-recomp;
does nothing where they already are. A fresh lift needs it again.
  func_001523C0 (stick -> magnitude): the game's dead zone 2 * (m - 0.35) asks ps3_pad_game_dz first (PAD_DZ_LEFT / _RIGHT);
    its 0.2-per-frame release decay is skipped for the right stick when ps3_pad_no_decay says so (acceleration Off)
  func_00073AB8 (third-person camera): the turn-speed step limit (func_00382AE8) is scaled or skipped (PAD_CAM_ACCEL)"""
import re
DZ_OLD = ('        { uint32_t tmp = vm_read32(ctx->gpr[30] + -0x7F5C); float ftmp; memcpy(&ftmp, &tmp, 4); ctx->fpr[13] = ftmp; }\n'
          '        ctx->fpr[13] = ppu_fp_single(ppu_fsub(ctx->fpr[12], ctx->fpr[13]));\n')
DZ_NEW = ('        { uint32_t tmp = vm_read32(ctx->gpr[30] + -0x7F5C); float ftmp; memcpy(&ftmp, &tmp, 4); ctx->fpr[13] = ftmp; }\n'
          '        { double _dz; if (ps3_pad_game_dz(_pad_site, ctx->fpr[12], &_dz)) ctx->fpr[13] = _dz; '
          'else ctx->fpr[13] = ppu_fp_single(ppu_fsub(ctx->fpr[12], ctx->fpr[13])); }   /* pad_hooks.py */\n')
AC_OLD = 'if (!ps3_pad_mouse_raw_turn()) { ctx->lr = 0x000740CC; func_00382AE8(ctx); DRAIN_TRAMPOLINE(ctx); }'
AC_NEW = ('{ const float _ak = ps3_pad_cam_accel_k(); if (!ps3_pad_mouse_raw_turn() && _ak != 0.0f) { if (_ak != 1.0f) { float _a[4]; '
          'ppu_vldf4(&ctx->vr[3], _a); for (int _i = 0; _i < 4; _i++) _a[_i] *= _ak; ppu_vstf4(&ctx->vr[3], _a); } '
          'ctx->lr = 0x000740CC; func_00382AE8(ctx); DRAIN_TRAMPOLINE(ctx); } }   /* pad_hooks.py */')
DECL = 'extern "C" int ps3_pad_game_dz(uint32_t site, double m, double* out); extern "C" float ps3_pad_cam_accel_k(void);   /* cellPad.c, pad_hooks.py */\n'
DC_OLD = ('        { uint32_t tmp = vm_read32(ctx->gpr[27] + 0x0); float ftmp; memcpy(&ftmp, &tmp, 4); ctx->fpr[8] = ftmp; }\n'
          '        ctx->fpr[12] = ppu_fp_single(ppu_fsub(ctx->fpr[8], ctx->fpr[12]));\n')
DC_NEW = DC_OLD + '        if (ps3_pad_no_decay(_pad_site)) ctx->fpr[12] = -1.0;   /* pad_hooks.py */\n'
DECL3 = 'extern "C" int ps3_pad_no_decay(uint32_t site);   /* cellPad.c, pad_hooks.py */\n'
for n in range(5):
    fn = 'recompiled/ppu_recomp_%03d.cpp' % n
    s = open(fn, encoding='latin1', newline='').read(); s0 = s
    crlf = '\r\n' in s[:2000]
    if crlf: s = s.replace('\r\n', '\n')
    hit = 0
    i = s.find('\nvoid func_001523C0(ppu_context* ctx) {\n')
    if i >= 0:
        i += 1; j = s.index('\n}\n', i); b = s[i:j]
        if 'ps3_pad_game_dz(' in b: print(fn, 'func_001523C0 has it')
        else:
            assert b.count(DZ_OLD) == 1, (fn, b.count(DZ_OLD))
            m = re.search(r'\{\n(?:        uint64_t _cs_\d+ = ctx->gpr\[\d+\];\n)*', b)
            b = b[:m.end()] + '        const uint32_t _pad_site = (uint32_t)ctx->lr;   /* pad_hooks.py: 0x15390C left stick, 0x153968 right */\n' + b[m.end():]
            b = b.replace(DZ_OLD, DZ_NEW); hit = 1; print(fn, 'func_001523C0 done')
        if 'ps3_pad_no_decay(' in b: print(fn, 'func_001523C0 decay has it')
        else:
            assert b.count(DC_OLD) == 1, (fn, 'decay', b.count(DC_OLD))
            b = b.replace(DC_OLD, DC_NEW); hit = 1; print(fn, 'func_001523C0 decay done')
        s = s[:i] + b + s[j:]
    i = s.find('\nvoid func_00073AB8(ppu_context* ctx) {\n')
    if i >= 0:
        i += 1; j = s.index('\n}\n', i); b = s[i:j]
        if 'ps3_pad_cam_accel_k(' in b: print(fn, 'func_00073AB8 has it')
        else:
            assert b.count(AC_OLD) == 1, (fn, b.count(AC_OLD))
            b = b.replace(AC_OLD, AC_NEW); hit = 1; print(fn, 'func_00073AB8 done')
        s = s[:i] + b + s[j:]
    for d in ((DECL, DECL3) if hit else ()):
        if d not in s: k = s.index('#include "ppu_recomp.h"\n') + len('#include "ppu_recomp.h"\n'); s = s[:k] + d + s[k:]
    if crlf: s = s.replace('\n', '\r\n')
    if s != s0: open(fn, 'w', encoding='latin1', newline='').write(s)

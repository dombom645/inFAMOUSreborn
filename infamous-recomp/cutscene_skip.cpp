/* local: hold Cross to skip a comic cutscene (2026-12-20).
 *
 * The mission step that plays a comic (func_002C3B08, movie object at step + 0x40) asks func_00187950 every frame whether the
 * movie has ended. tools/zone_hooks.py puts ps3_comic_wait in front of that question: Cross held for HOLD_MS -> the picture fades
 * to black and the sound with it (rsx_ui_overlay.c skip_tick) -> when all is black the game's own "stop this movie"
 * (func_001879E8) -> the step goes on exactly as after a movie that ran to its end -> the overlay fades back in.
 * Setting: Settings menu "Skip Comics" = CUTSCENE_SKIP (0 off). */
#include "ppu_recomp.h"
#include <cstdio>
#include <windows.h>

extern "C" {
extern volatile unsigned g_pad_title_digital;      /* cellPad.c: what the game reads, CROSS = 0x4000 */
extern volatile unsigned g_pad_eat;                /* cellPad.c: hidden from the game until let go */
extern volatile int g_ui_comic_skip;               /* rsx_ui_overlay.c: the setting */
extern volatile int g_skip_state;                  /* 0 nothing, 1 fading to black, 2 movie stopped (the overlay ends it) */
extern volatile unsigned long long g_skip_t;       /* when the state began */
extern volatile unsigned long long g_skip_seen;    /* last frame a comic was running */
extern volatile unsigned long long g_skip_hint_t;  /* show "hold to skip" from here */
extern volatile float g_skip_hold;                 /* 0..1 */
}
void func_001879E8(ppu_context* ctx);

extern "C" void ps3_comic_wait(ppu_context* ctx)
{
    static const unsigned CROSS = 0x4000, HOLD_MS = 700, FADE_MS = 350;
    static uint32_t movie = 0; static unsigned long long last = 0, down = 0; static bool armed = false; static unsigned prev = 0;
    const uint32_t m = (uint32_t)ctx->gpr[3];
    if (!m) return;
    const unsigned long long now = GetTickCount64();
    const unsigned pad = g_pad_title_digital;
    if (m != movie || now - last > 1000) {   /* a new comic */
        movie = m; down = 0; armed = false; prev = pad; g_skip_hint_t = now; g_skip_hold = 0.0f;
        if (g_skip_state) g_skip_state = 0;
        std::fprintf(stderr, "[SKIP] comic started (movie %08X)\n", m);
    }
    last = now; g_skip_seen = now;
    if (!g_ui_comic_skip) { g_skip_hold = 0.0f; return; }
    if (pad & ~prev) g_skip_hint_t = now;
    prev = pad;
    if (g_skip_state == 1) {
        if (now - g_skip_t < FADE_MS) return;
        const uint64_t r3 = ctx->gpr[3], lr = ctx->lr;
        func_001879E8(ctx);
        ctx->gpr[3] = r3; ctx->lr = lr;
        g_skip_t = now; g_skip_state = 2;
        std::fprintf(stderr, "[SKIP] comic stopped\n");
        return;
    }
    if (g_skip_state == 2) return;
    if (!(pad & CROSS)) { armed = true; down = 0; g_skip_hold = 0.0f; return; }
    if (!armed) return;   /* still held from before the comic */
    if (!down) down = now;
    const float h = (float)(now - down) / HOLD_MS;
    g_skip_hold = h < 1.0f ? h : 1.0f;
    if (h >= 1.0f) { g_skip_t = now; g_skip_state = 1; g_pad_eat = CROSS; }
}

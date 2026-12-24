/* local: anim_par.cpp -- the characters' animation command lists on helper threads */
#pragma once
#include <stdint.h>
extern PPU_THREAD_LOCAL uint32_t g_anim_tab;
static inline uint32_t func_anim_tab(uint32_t r) { return __builtin_expect(g_anim_tab != 0, 0) ? g_anim_tab : r; }
void func_003F6FB8_par(ppu_context* ctx); void func_00401570_par(ppu_context* ctx); void func_004015D8_par(ppu_context* ctx); void func_00401698_par(ppu_context* ctx); void func_00401660_par(ppu_context* ctx);
extern bool (*g_anim_hook)(ppu_context*); extern uint32_t (*g_anim_k4)(uint32_t handle, unsigned n, uint32_t size);
void anim_par_test_start(int n); void anim_par_begin(void); void anim_par_end(void); void anim_par_here(ppu_context* ctx);

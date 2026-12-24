/* local: hand-written replacements of hot game functions (main_native.cpp) and their offline check (ppu_replay.cpp) */
#pragma once
#include "ppu_recomp.h"
#include <set>
enum { NAT_R3 = 1, NAT_R4 = 2, NAT_F1 = 4, NAT_V2 = 8, NAT_R3W = 16 };   /* which result registers the caller reads (R3W: low word only, with R3) */
struct NatEntry { uint32_t addr; void (*orig)(ppu_context*); void (*neu)(ppu_context*); unsigned ret; };
const NatEntry* nat_find(uint32_t addr);
extern std::set<uint32_t> g_nat_want; extern int g_nat_replay;
extern "C" int nat_enter(uint32_t fn, void (*orig)(ppu_context*), void (*neu)(ppu_context*), unsigned ret, ppu_context* ctx);   /* 0 run the original, 1 run the new one, 2 done */

/* local: inputs of game functions, recorded in the running game for offline tests of rewrites (2026-12-19).
 *
 * PPU_REC=<folder> PPU_REC_AT=<s>,<s>,... (seconds after the bench route started): at each of these times the main
 * thread writes all guest memory (m<k>.bin + .idx, as memcmd dumpall) between two frames, and during the next frame every
 * call of the functions in kFns is noted: registers and 8 KB of stack (calls<k>.pcr). Offline, a call is run on that
 * memory once by the lifted code and once by its replacement. The memory is the state at the start of the frame, not at
 * the call: both see the same, which is all the comparison needs.
 * Calls are caught with a breakpoint on the first byte of the lifted function, set only for that one frame; the
 * code of the functions is not changed (a hook would cost them their PGO profile).
 * PPU_REC_FN=<hex>,...: these functions instead of the list. PPU_REC_ON=<hex>: at each time wait until this function (one of the
 * list) runs, and record the frame after that one (things that happen only now and then). PPU_REC_MAX=<n>: calls kept per function. */
#include "ppu_recomp.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" { extern uint8_t* vm_base; extern void (*volatile g_lab_frame_hook)(double sec); }

static uint32_t kFns[64] = {
    0x003E0400, 0x002CF5C8, 0x00369118, 0x000DF220, 0x000B0880, 0x00114F60, 0x003305E0, 0x00260C10, 0x0014C6F0, 0x00362680,
    0x00447DAC, 0x002AF2F8, 0x00287058, 0x0041AA70, 0x00024A10, 0x002BA8B0, 0x002601F8, 0x003243F8, 0x004541D0, 0x00208300,
    0x00361A30, 0x0029B460, 0x0025E418, 0x0025CF00, 0x000B0ED0, 0x001D7E50, 0x00253028, 0x0025B9C8, 0x00355188, 0x00449FC0,
    0x004B8B58, 0x0011F230, 0x00222D30, 0x00114BC0, 0x003D6130, 0x000DC150, 0x00324160, 0x0028B960, 0x00299AF8, 0x002995F0,
    0x00362588, 0x00207D10, 0x001E5040, 0x00448368, 0x001DB8B8, 0x002527A8, 0x000E2958, 0x0014D858, 0x00180540, 0x00332570,
    0x0022C1C8, 0x0031F6B8, 0x002B7078, 0x00369698, 0x00337030, 0x00444738 };
enum { STK = 8192, MAXREC = 9000 };
static int NF = 56, PERFN = 250;
struct Rec { uint32_t fn, stk; alignas(16) ppu_context c; uint8_t s[STK]; };
static uint8_t* s_h[64]; static uint8_t s_b[64]; static volatile long s_left[64]; static unsigned s_seen[64];
static int s_trig = -1; static volatile long s_wait;   /* PPU_REC_ON: 1 = waiting for the trigger function, 2 = it ran */
static Rec* s_r; static volatile long s_n; static DWORD s_tid; static volatile long s_on;
static thread_local int t_step = -1;

static void put(uint8_t* p, uint8_t v) { *(volatile uint8_t*)p = v; FlushInstructionCache(GetCurrentProcess(), p, 1); }
static LONG CALLBACK rec_veh(EXCEPTION_POINTERS* ep)
{
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_SINGLE_STEP && t_step >= 0) {   /* the function's first instruction has run: breakpoint back in */
        const int k = t_step; t_step = -1;
        if (s_on && s_left[k] > 0) put(s_h[k], 0xCC);
        ep->ContextRecord->EFlags &= ~0x100u;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code != EXCEPTION_BREAKPOINT) return EXCEPTION_CONTINUE_SEARCH;
    uint8_t* a = (uint8_t*)ep->ExceptionRecord->ExceptionAddress;
    for (int k = 0; k < NF; k++) {
        if (s_h[k] != a) continue;
        put(a, s_b[k]);
        if (s_wait) { s_wait = 2; ep->ContextRecord->Rip = (DWORD64)a; return EXCEPTION_CONTINUE_EXECUTION; }
        if (GetCurrentThreadId() == s_tid) {
            s_seen[k]++;
            const ppu_context* c = (const ppu_context*)ep->ContextRecord->Rcx;
            if (s_left[k] > 0 && s_n < MAXREC && c) {
                s_left[k]--;
                Rec* r = &s_r[s_n]; r->fn = kFns[k]; r->c = *c; r->stk = 0;
                const uint32_t sp = (uint32_t)c->gpr[1];
                __try { memcpy(r->s, vm_base + sp, STK); r->stk = STK; } __except (1) {}
                s_n++;
            }
        }
        ep->ContextRecord->Rip = (DWORD64)a;
        if (s_left[k] > 0) { t_step = k; ep->ContextRecord->EFlags |= 0x100u; }
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void dump_mem(const char* dir, int k)
{
    char fn[600]; snprintf(fn, sizeof fn, "%s\\m%d.bin", dir, k); FILE* b = fopen(fn, "wb");
    snprintf(fn, sizeof fn, "%s\\m%d.idx", dir, k); FILE* x = fopen(fn, "w");
    if (b && x) for (unsigned long long a = 0x10000; a < 0xF0000000ull; ) {
        MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery(vm_base + a, &mi, sizeof mi)) break;
        const unsigned long long end = (unsigned long long)((uint8_t*)mi.BaseAddress - vm_base) + mi.RegionSize;
        const DWORD ok = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE;
        if (mi.State == MEM_COMMIT && (mi.Protect & ok) && !(mi.Protect & PAGE_GUARD) && !(a >= 0x10000000ull && a < 0x20000000ull)) {
            fwrite(vm_base + a, 1, (size_t)(end - a), b); fprintf(x, "%08llX %llX\n", a, end - a); }
        if (end <= a) break;
        a = end;
    }
    if (b) fclose(b);
    if (x) fclose(x);
}
static void frame(double sec)   /* main thread, once per frame of the route */
{
    static const char* dir = getenv("PPU_REC"); static double at[8]; static int n = -1, k = 0;
    if (n < 0) { n = 0; const char* e = getenv("PPU_REC_AT"); if (!e) e = "60,120,180";
        for (char* q; n < 8; e = *q == ',' ? q + 1 : q) { const double v = strtod(e, &q); if (q == e) break; at[n++] = v; }
        CreateDirectoryA(dir, NULL);
        if (const char* f = getenv("PPU_REC_MAX")) PERFN = atoi(f);
        if (const char* f = getenv("PPU_REC_FN")) { NF = 0; for (char* q; NF < 64; f = *q == ',' ? q + 1 : q) { const uint32_t v = strtoul(f, &q, 16); if (q == f) break; kFns[NF++] = v; } }
        if (const char* f = getenv("PPU_REC_ON")) { const uint32_t v = strtoul(f, 0, 16); for (int i = 0; i < NF; i++) if (kFns[i] == v) s_trig = i; } }
    if (s_on) {
        InterlockedExchange(&s_on, 0);
        for (int i = 0; i < NF; i++) if (s_h[i]) put(s_h[i], s_b[i]);
        char fn[600]; snprintf(fn, sizeof fn, "%s\\calls%d.pcr", dir, k - 1);
        FILE* f = fopen(fn, "wb");
        if (f) { const uint32_t h[4] = { 0x31524350u, (uint32_t)sizeof(Rec), (uint32_t)s_n, (uint32_t)offsetof(Rec, c) };
            fwrite(h, 4, 4, f); fwrite(s_r, sizeof(Rec), (size_t)s_n, f); fclose(f); }
        fprintf(stderr, "[PPUREC] %d: %ld calls kept;", k - 1, s_n);
        for (int i = 0; i < NF; i++) fprintf(stderr, " %06X:%u", kFns[i], s_seen[i]);
        fprintf(stderr, "\n");
        return;
    }
    if (k >= n || sec < at[k]) return;
    if (!s_r) {
        s_r = (Rec*)VirtualAlloc(NULL, sizeof(Rec) * MAXREC, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); if (!s_r) { k = n; return; }
        memset(s_r, 0, sizeof(Rec) * MAXREC);
        for (int i = 0; i < NF; i++) for (uint64_t q = 0; q < function_table_count; q++) if (function_table[q].addr == kFns[i]) {
            uint8_t* h = (uint8_t*)function_table[q].func; DWORD old;
            if (h && VirtualProtect(h, 1, PAGE_EXECUTE_READWRITE, &old)) { s_h[i] = h; s_b[i] = *h; }
            break; }
        AddVectoredExceptionHandler(1, rec_veh);
    }
    if (s_trig >= 0 && s_h[s_trig] && s_wait != 2) { if (!s_wait) { s_wait = 1; put(s_h[s_trig], 0xCC); } return; }
    s_wait = 0; s_tid = GetCurrentThreadId(); s_n = 0;
    dump_mem(dir, k++);
    for (int i = 0; i < NF; i++) { s_left[i] = PERFN; s_seen[i] = 0; }
    InterlockedExchange(&s_on, 1);
    for (int i = 0; i < NF; i++) if (s_h[i]) put(s_h[i], 0xCC);
}
static struct Reg { Reg() { const char* d = getenv("PPU_REC"); if (d && *d) g_lab_frame_hook = frame; } } s_reg;

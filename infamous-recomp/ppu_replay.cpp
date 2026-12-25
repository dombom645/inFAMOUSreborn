/* local: runs recorded calls of game functions again, offline, original against rewrite (2026-12-19).
 *
 * PPU_REPLAY=<folder of ppu_rec.cpp> [PPU_REPLAY_FN=<hex>,...] [PPU_REPLAY_REP=<n>] [PPU_REPLAY_M=<k>,...]
 * For every recorded call: guest memory of that moment, registers and stack of the call, then the original
 * (func_X_orig, or func_X when there is no rewrite) and the rewrite from the same state. Compared: every byte of guest
 * memory either of them changed (not the free stack below r1 and the callee's save area above it) and the registers a
 * caller may rely on. Pages are read-only before the call, so the first write of each is seen and its content kept.
 * Functions without own recordings are checked while an original caller runs (nat_enter, ppu_native.h).
 * Both are timed: best of REP runs of each call, summed per function. */
#include "ppu_recomp.h"
#include "ppu_native.h"
#include "anim_par.h"
#include <windows.h>
#include <intrin.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
#include <algorithm>
#include <string>
#include <map>

extern "C" { extern uint8_t* vm_base; extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*); void v243a_lean_try(void); }
typedef void (*Fn)(ppu_context*);

struct Page { uint32_t pg; uint8_t *orig, *start, *res; };
static std::vector<Page> P; static std::vector<uint8_t*> s_pool; static uint8_t* s_state; static DWORD s_tid; static bool s_track;
static uint8_t* page_buf() { if (s_pool.empty()) { uint8_t* b = (uint8_t*)VirtualAlloc(NULL, 4096 * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); for (int i = 0; i < 4096; i++) s_pool.push_back(b + i * 4096); }
    uint8_t* p = s_pool.back(); s_pool.pop_back(); return p; }
/* items mode: every access to the pages any item writes, one instruction at a time */
struct Acc { uint32_t item, addr, wr, rip; }; static std::vector<Acc> s_acc; static uint8_t* s_hot; static int s_item = -1; static uint32_t s_open[4]; static int s_nopen;
extern volatile int s_tdeep_, s_brk; extern int s_idx_;
static LONG CALLBACK veh(EXCEPTION_POINTERS* ep)
{
    if (s_item >= 0 && GetCurrentThreadId() == s_tid) { DWORD old;
        if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP) { for (int i = 0; i < s_nopen; i++) VirtualProtect(vm_base + ((uint64_t)s_open[i] << 12), 4096, PAGE_NOACCESS, &old); s_nopen = 0; ep->ContextRecord->EFlags &= ~0x100u; return EXCEPTION_CONTINUE_EXECUTION; }
        if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) { const uint64_t a = ep->ExceptionRecord->ExceptionInformation[1] - (uint64_t)vm_base; const uint32_t pg = (uint32_t)(a >> 12);
            if (!(a >> 32) && s_hot[pg]) { s_acc.push_back({ (uint32_t)s_item, (uint32_t)a, (uint32_t)ep->ExceptionRecord->ExceptionInformation[0], (uint32_t)(ep->ContextRecord->Rip - (uint64_t)GetModuleHandleA(0)) });
                VirtualProtect(vm_base + ((uint64_t)pg << 12), 4096, PAGE_READWRITE, &old); if (s_nopen < 4) s_open[s_nopen++] = pg; ep->ContextRecord->EFlags |= 0x100u; return EXCEPTION_CONTINUE_EXECUTION; } } }
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) { static char m[80]; int n = wsprintfA(m, "[REPLAY] STACK full, call %d, version %d, broken %d\n", s_idx_, s_tdeep_, s_brk); DWORD w; WriteFile(GetStdHandle(STD_ERROR_HANDLE), m, n, &w, NULL); ExitProcess(8); }
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !s_track) return EXCEPTION_CONTINUE_SEARCH;
    const uint64_t a = ep->ExceptionRecord->ExceptionInformation[1] - (uint64_t)vm_base;
    if (a >> 32 || ep->ExceptionRecord->ExceptionInformation[0] != 1) return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t pg = (uint32_t)(a >> 12);
    static CRITICAL_SECTION cs; static volatile LONG ci; if (_InterlockedCompareExchange(&ci, 1, 0) == 0) { InitializeCriticalSection(&cs); ci = 2; } while (ci != 2) _mm_pause();
    struct L { L() { EnterCriticalSection(&cs); } ~L() { LeaveCriticalSection(&cs); } } l;
    if (s_state[pg] == 2) return EXCEPTION_CONTINUE_EXECUTION;
    if (s_state[pg] != 1) return EXCEPTION_CONTINUE_SEARCH;
    Page q = { pg, page_buf(), page_buf(), page_buf() };
    memcpy(q.orig, vm_base + a / 4096 * 4096, 4096); memcpy(q.start, q.orig, 4096); memcpy(q.res, q.orig, 4096);
    P.push_back(q); s_state[pg] = 2; DWORD old; VirtualProtect(vm_base + ((uint64_t)pg << 12), 4096, PAGE_READWRITE, &old);
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void cur_to(uint8_t* Page::*f) { for (auto& q : P) memcpy(q.*f, vm_base + ((uint64_t)q.pg << 12), 4096); }
static void to_cur(uint8_t* Page::*f) { for (auto& q : P) memcpy(vm_base + ((uint64_t)q.pg << 12), q.*f, 4096); }
static void finish() { to_cur(&Page::orig); DWORD old; for (auto& q : P) { VirtualProtect(vm_base + ((uint64_t)q.pg << 12), 4096, PAGE_READONLY, &old); s_state[q.pg] = 1; s_pool.push_back(q.orig); s_pool.push_back(q.start); s_pool.push_back(q.res); } P.clear(); }

static bool load_mem(const char* dir, int k)
{
    char fn[600]; snprintf(fn, sizeof fn, "%s\\m%d.idx", dir, k); FILE* x = fopen(fn, "r"); snprintf(fn, sizeof fn, "%s\\m%d.bin", dir, k); FILE* b = fopen(fn, "rb");
    if (!x || !b) return false;
    s_track = false; DWORD old; unsigned long long a, n;
    while (fscanf(x, "%llx %llx", &a, &n) == 2) {
        if (!VirtualAlloc(vm_base + a, (size_t)n, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[REPLAY] no memory at %08llX\n", a); return false; }
        VirtualProtect(vm_base + a, (size_t)n, PAGE_READWRITE, &old);
        for (unsigned long long d = 0; d < n; ) { const size_t c = (size_t)(n - d < (64u << 20) ? n - d : (64u << 20)); if (fread(vm_base + a + d, 1, c, b) != c) break; d += c; }
        for (uint32_t p = (uint32_t)(a >> 12); p < (a + n) >> 12; p++) s_state[p] = 1;
    }
    fclose(x); fclose(b);
    for (uint64_t p = 0; p < 1u << 20; ) { if (s_state[p] != 1) { p++; continue; } uint64_t e = p; while (e < 1u << 20 && s_state[e] == 1) e++;
        MEMORY_BASIC_INFORMATION mi; for (uint64_t q = p; q < e; ) { VirtualQuery(vm_base + (q << 12), &mi, sizeof mi); uint64_t m = mi.RegionSize >> 12; if (m > e - q) m = e - q; VirtualProtect(vm_base + (q << 12), m << 12, PAGE_READONLY, &old); q += m; }
        p = e; }
    s_track = true; return true;
}
static void call(Fn f, ppu_context* c) { f(c); while (g_trampoline_fn) { void (*t)(void*) = g_trampoline_fn; g_trampoline_fn = 0; t(c); } }
static uint64_t s_xrip, s_xaddr; static unsigned s_xcode;
static int filt(EXCEPTION_POINTERS* e) { s_xcode = e->ExceptionRecord->ExceptionCode; s_xrip = e->ContextRecord->Rip - (uint64_t)GetModuleHandleA(0); s_xaddr = e->ExceptionRecord->NumberParameters > 1 ? e->ExceptionRecord->ExceptionInformation[1] - (uint64_t)vm_base : 0; return EXCEPTION_EXECUTE_HANDLER; }
extern "C" extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;   /* as in the game: atomic stores look for their reservation there */
void (*nat_game(uint32_t a))(ppu_context*);   /* main_native.cpp */
static bool safe_call(Fn f, ppu_context* c) { __try { g_active_ctx = c; call(f, c); return true; } __except (filt(GetExceptionInformation())) { g_trampoline_fn = 0; return false; } }

struct Stat { unsigned n, bad, crash; double told, tnew; };
static std::map<uint32_t, Stat> S; static int s_rep = 5, s_show = 12; static const char* s_what = "";
static volatile int s_tdeep; static volatile LONG64 s_tick; static uint32_t s_cur; static int s_idx;
static DWORD WINAPI dog(LPVOID) { LONG64 last = -1; for (;;) { Sleep(8000); if (s_tick == last) { fprintf(stderr, "[REPLAY] STUCK in %06X call %d (%s)\n", s_cur, s_idx, s_tdeep == 1 ? "original" : s_tdeep == 2 ? "new" : "-"); if (HANDLE th = OpenThread(THREAD_ALL_ACCESS, FALSE, s_tid)) for (int i = 0; i < 6; i++) { alignas(16) CONTEXT x; x.ContextFlags = CONTEXT_FULL; SuspendThread(th); GetThreadContext(th, &x); ResumeThread(th); fprintf(stderr, "[REPLAY] stuck at %llX, depth %llX\n", x.Rip - (uint64_t)GetModuleHandleA(0), x.Rsp); Sleep(30); } fflush(stderr); ExitProcess(9); } last = s_tick; } }

static bool s_nanok2;   /* broken numbers may differ in their hidden bits */
static bool same_regs(uint32_t fn, const ppu_context* in, const ppu_context* a, const ppu_context* b, unsigned ret, char* msg, size_t n)
{
    (void)in; char* m = msg; *m = 0;
    #define D(...) do { if (m < msg + n - 60) m += snprintf(m, 60, __VA_ARGS__); } while (0)
    for (int i = 1; i < 32; i++) { if ((i > 2 && i < 13) && !(i == 3 && ret & NAT_R3) && !(i == 4 && ret & NAT_R4)) continue;
        if (i == 3 && ret & NAT_R3W ? (uint32_t)a->gpr[3] != (uint32_t)b->gpr[3] : a->gpr[i] != b->gpr[i]) D(" r%d %llX/%llX", i, a->gpr[i], b->gpr[i]); }
    for (int i = 1; i < 32; i++) if ((i >= 14 || (i == 1 && ret & NAT_F1)) && memcmp(&a->fpr[i], &b->fpr[i], 8)) D(" f%d %g/%g", i, a->fpr[i], b->fpr[i]);
    for (int i = 2; i < 32; i++) if ((i >= 20 || (i == 2 && ret & NAT_V2)) && memcmp(&a->vr[i], &b->vr[i], 16)) { uint32_t x[8]; memcpy(x, &a->vr[i], 16); memcpy(x + 4, &b->vr[i], 16); for (uint32_t& q : x) q = _byteswap_ulong(q); bool same = s_nanok2; for (int j = 0; j < 4; j++) same = same && (x[j] == x[j + 4] || ((x[j] & 0x7FFFFFFF) > 0x7F800000 && (x[j + 4] & 0x7FFFFFFF) > 0x7F800000)); if (!same) D(" v%d %08X %08X %08X %08X / %08X %08X %08X %08X", i, x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7]); }
    if ((a->cr ^ b->cr) & 0x00FFF000u) D(" cr %08X/%08X", a->cr, b->cr);
    #undef D
    return m == msg;
}
/* PPU_REPLAY_JUNK=1: bytes the original only copies from whatever an earlier call left on the stack. Found by running the original twice with two different fills
 * below the stack pointer, before the call and again whenever 00369B30 returns (its frame is dead then): a byte that changes between the two is junk, every other byte must still be equal. */
static bool s_junk = getenv("PPU_REPLAY_JUNK") != nullptr; static unsigned s_junk_calls, s_junk_bytes[4]; static int s_scrub = -1;
static bool junk_only(Fn f0, const ppu_context& in, uint32_t sp, const std::vector<std::pair<uint32_t, uint32_t>>& d)   /* address, xor of the difference */
{
    std::vector<uint32_t> v[2];
    for (int k = 0; k < 2; k++) { to_cur(&Page::start); for (uint32_t x = sp - 0x3000; x < sp; x++) vm_base[x] = (uint8_t)(k ? 0xA6 : 0x59); s_scrub = k ? 0xA6 : 0x59; alignas(16) ppu_context t = in; const bool ok = safe_call(f0, &t); s_scrub = -1; if (!ok) return false; for (auto& q : d) v[k].push_back(*(uint32_t*)(vm_base + q.first)); }
    for (size_t i = 0; i < d.size(); i++) { const uint32_t j = v[0][i] ^ v[1][i]; for (int b = 0; b < 4; b++) if (d[i].second >> 8 * b & 255) { if (!(j >> 8 * b & 255)) return false; s_junk_bytes[b]++; } if (d[i].second & 0xFFFF) { const uint32_t ad = d[i].first; fprintf(stderr, "[JUNKHI] call %d %08X: fills %08X %08X, before", s_idx, ad, _byteswap_ulong(v[0][i]), _byteswap_ulong(v[1][i])); for (int z = -24; z < 24; z++) fprintf(stderr, "%s%08X", z ? " " : " >", _byteswap_ulong(*(uint32_t*)(vm_base + ad + z * 4))); fprintf(stderr, "\n"); } }
    s_junk_calls++; return true;
}
/* compares the two versions from the current state; leaves the state as the original left it, registers in *c */
static std::vector<std::pair<uint32_t, uint32_t>> s_dead;   /* from, length: released scratch memory */
static uint32_t s_sc;   /* the scratch heap: what lies above its mark after the original is dead */
static uint32_t s_solL; static std::vector<std::pair<uint32_t, uint32_t>> s_used, s_blk; static unsigned s_gap;
/* what the solver world still uses after the original: nodes, contacts, every row and every contact's body numbers; the blocks of the scratch heap */
static void live_now()
{
    auto R = [](uint32_t a) { return vm_read32(a); }; const uint32_t L = s_solL, n = R(L + 4), nc = R(L + 0x44), nd = R(L + 8), co = R(L + 0x54); s_used.clear(); s_blk.clear(); s_used.push_back({ nd, R(L) * 0x2C }); s_used.push_back({ co, R(L) * 0x60 });
    for (uint32_t i = 0; i < n; i++) { if (const uint32_t r = R(nd + i * 0x2C + 0x1C)) { s_used.push_back({ r, n * 4 }); s_used.push_back({ R(co + i * 0x60 + 0x54), nc * 16 }); } }
    const uint32_t b = R(s_sc + 0xC); for (uint32_t i = 0; i < R(s_sc + 0x10); i++) s_blk.push_back({ R(b + i * 12), R(b + i * 12 + 4) });
}
static bool gap(uint32_t a) { if (!s_sc) return false; for (auto& r : s_used) if (a - r.first < r.second) return false; for (auto& r : s_blk) if (a >= r.first && a - r.first < 0x100000) { s_gap++; return true; } return false; }
static bool s_nanok; static unsigned s_nans; static bool both_nan(const uint8_t* a, const uint8_t* b) { const uint32_t x = _byteswap_ulong(*(const uint32_t*)a) & 0x7FFFFFFF, y = _byteswap_ulong(*(const uint32_t*)b) & 0x7FFFFFFF; return s_nanok && x > 0x7F800000 && y > 0x7F800000 && ++s_nans; }
/* 00114F60: the block of 800 bytes the original's sphere test borrows from the scratch memory and gives back; the new one has its list on the stack */
static uint32_t s_lend, s_nlend; static uint32_t lent(uint32_t fn, const ppu_context* c)
{
    if (fn != 0x114F60) return 0; auto r = [](uint32_t a) { return _byteswap_ulong(*(uint32_t*)(vm_base + a)); }; const uint32_t A = r(r((uint32_t)c->gpr[2] - 0x7B24) - 0x8000); return (r(r(A + 0xC) + r(A + 0x1C) * 12 + 8) + 15) & ~15u;
}
static void compare(uint32_t fn, Fn f0, Fn f1, unsigned ret, ppu_context* c)
{
    Stat& st = S[fn]; st.n++; s_cur = fn; s_tick++;
    const uint32_t sp = (uint32_t)c->gpr[1];
    cur_to(&Page::start); s_lend = lent(fn, c);
    alignas(16) ppu_context a = *c, b = *c; const ppu_context in = *c;
    if (!safe_call(f0, &a)) { st.crash++; to_cur(&Page::start); *c = in; return; }
    cur_to(&Page::res); if (s_sc) live_now();
    if (f1) {
        to_cur(&Page::start);
        const bool ok = safe_call(f1, &b); char msg[1500] = " CRASH"; bool good = ok && same_regs(fn, &in, &a, &b, ret, msg, sizeof msg); int nd = 0; std::vector<std::pair<uint32_t, uint32_t>> dif; const bool regs = good;
        if (ok) for (auto& q : P) { const uint32_t base = q.pg << 12; const uint8_t* w = vm_base + (uint64_t)base;
            if (!memcmp(w, q.res, 4096)) continue;
            for (int i = 0; i < 4096; i += 4) if (memcmp(w + i, q.res + i, 4)) { const uint32_t ad = base + i; if (ad - (sp - 0x80000u) < 0x80000u + 0x70u || both_nan(w + i, q.res + i)) continue; if (s_lend && ad - s_lend < 0x800u) { s_nlend++; continue; } bool dead = false; dead = gap(ad); for (auto& r : s_dead) dead = dead || ad - r.first < r.second; if (dead) continue;
                good = false; dif.push_back({ ad, *(uint32_t*)(w + i) ^ *(uint32_t*)(q.res + i) }); if (nd++ < 8) { size_t l = strlen(msg); if (l < sizeof msg - 60) snprintf(msg + l, 60, " [%08X %08X/%08X was %08X]", ad, _byteswap_ulong(*(uint32_t*)(q.res + i)), _byteswap_ulong(*(uint32_t*)(w + i)), _byteswap_ulong(*(uint32_t*)(q.start + i))); } } }
        { static const char* ff = getenv("FAR_LIST"); if (ff && nd) { static FILE* fo = fopen(ff, "a"); if (fo) { fprintf(fo, "%06X %08X %d", fn, (uint32_t)in.gpr[3], ok); for (auto& x : dif) fprintf(fo, " %08X", x.first); fputc(10, fo); } } }   /* main_far.h: everything that leaving a step out changes */
        if (!good && s_junk && regs && !dif.empty() && junk_only(f0, in, sp, dif)) good = true;
        if (!good && st.bad++ < (unsigned)s_show) fprintf(stderr, "[REPLAY] %06X %s call %d differs (old/new):%s%s\n", fn, s_what, s_idx, msg, nd > 8 ? " ..." : "");
    }
    double best[2] = { 1e30, 1e30 };
    for (int r = 0; r < s_rep; r++) for (int v = 0; v < 2; v++) { Fn f = v ? f1 : f0; if (!f) continue;
        to_cur(&Page::start); alignas(16) ppu_context t = in; unsigned x; const uint64_t t0 = __rdtscp(&x); const bool ok = safe_call(f, &t); const uint64_t t1 = __rdtscp(&x); if (ok && (double)(t1 - t0) < best[v]) best[v] = (double)(t1 - t0); }
    if (best[0] < 1e30) st.told += best[0];
    if (best[1] < 1e30) st.tnew += best[1];
    to_cur(&Page::res); *c = a;
}
static int s_deep; static std::vector<uint32_t> s_heads; static bool s_tap; static void drain_r(ppu_context* c) { while (g_trampoline_fn) { void (*t)(void*) = g_trampoline_fn; g_trampoline_fn = 0; t(c); } }
extern "C" int nat_enter(uint32_t fn, void (*orig)(ppu_context*), void (*neu)(ppu_context*), unsigned ret, ppu_context* ctx)   /* a rewritten function is called while the replay runs */
{
    if (s_scrub >= 0) { orig(ctx); drain_r(ctx); const uint32_t sp = (uint32_t)ctx->gpr[1]; memset(vm_base + sp - 0x2000, s_scrub, 0x2000); return 2; }   /* every frame below is dead now */
    if (s_tap && fn == 0x35C4D0) s_heads.push_back(vm_read32((uint32_t)ctx->gpr[1] + 0x94));
    static const std::set<uint32_t> old = [] { std::set<uint32_t> x; if (const char* e = getenv("PPU_REPLAY_OLDFN")) for (char* q; *e; e = *q == ',' ? q + 1 : q) { uint32_t v = strtoul(e, &q, 16); if (q == e) break; x.insert(v); } return x; }();   /* these stay original, to find the one that is wrong */
    if (s_deep == 2 && old.count(fn)) return 0;
    if (s_deep) return s_deep - 1;                  /* inside a comparison: 1 = all original, 2 = all new */
    const bool want = g_nat_want.empty() || g_nat_want.count(fn);
    if (!want) return 0;
    struct G { static void o(ppu_context* c) { s_deep = 1; s_o(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; s_n(c); s_deep = 0; } static Fn& so() { static Fn f; return f; } static void s_o(ppu_context* c) { so()(c); } static Fn& sn() { static Fn f; return f; } static void s_n(ppu_context* c) { sn()(c); } };
    G::so() = orig; G::sn() = neu; const char* w = s_what; s_what = "(inner)"; compare(fn, G::o, G::n, ret, ctx); s_what = w; s_deep = 0;
    return 2;   /* done */
}
static uint32_t R32(uint32_t a) { return _byteswap_ulong(*(uint32_t*)(vm_base + a)); }
static Fn find_fn(uint32_t a);
static const uint8_t* find_res(uint32_t a) { for (auto& q : P) if (q.pg == a >> 12) return q.res + (a & 4095); return vm_base + a; }
/* PPU_REPLAY_PAR=<helpers>: all characters' tasks one after the other, then the same with helper threads; memory must come out the same */
static std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> s_k4; static std::vector<std::pair<uint32_t, uint32_t>> s_scr; static std::vector<std::pair<uint32_t, uint32_t>> s_scr3; static int s_poison = -1; static uint32_t s_k4h; static int s_k4miss;
static uint32_t k4_again(uint32_t h, unsigned n, uint32_t size) { auto i = s_k4.find(h); if (i == s_k4.end() || n >= i->second.size() || i->second[n].second != size) { s_k4miss++; return 0; } return i->second[n].first; }
void func_003FF4E8(ppu_context*);
static void k4_note(ppu_context* c) { const uint32_t k = (uint32_t)c->gpr[6], n = (uint32_t)c->gpr[4]; func_003FF4E8(c); if (s_k4h && k != 4) { s_scr.push_back({ (uint32_t)c->gpr[3], n }); if (k == 3) s_scr3.push_back({ (uint32_t)c->gpr[3], n }); if (s_poison >= 0 && c->gpr[3]) memset(vm_base + (uint32_t)c->gpr[3], s_poison, n); } if (k == 4 && s_k4h) s_k4[s_k4h].push_back({ (uint32_t)c->gpr[3], n }); }
extern "C" void ppu_register_function(uint64_t addr, Fn fn);
static void par_test(const ppu_context& c0, int k)
{
    struct T { uint32_t obj, fn, toc; }; std::vector<T> I; const uint32_t sp = (uint32_t)c0.gpr[1] - 0x800;
    const uint32_t q = (uint32_t)c0.gpr[3] + 0x10000 - 17544, arr = R32(q + 4), n = R32(q + 8);
    for (uint32_t i = 0; i < n; i++) { const uint32_t o = R32(arr + i * 4), d = R32(R32(o) + 8); if (R32(d) == 0x4BBFA8) I.push_back({ o, R32(d), R32(d + 4) }); }
    static Fn f0; f0 = find_fn(0x4BBFA8); static bool reg; auto go = [&](const T& t) { if (s_poison >= 0) memset(vm_base + sp - 0x8000, s_poison, 0x8000); alignas(16) ppu_context c = c0; c.gpr[1] = sp; c.gpr[2] = t.toc; c.gpr[3] = t.obj; c.lr = 0x287718; if (!safe_call(f0, &c)) { fprintf(stderr, "[PAR] crash %08X code %X rip %llX addr %llX\n", t.obj, s_xcode, s_xrip, s_xaddr); return 2; } return (int)(c.gpr[3] & 1); };
    ppu_register_function(0x3FF4E8, k4_note); s_k4.clear(); s_scr.clear(); s_k4miss = 0; std::vector<uint32_t> H; std::vector<int> r0;
    g_anim_hook = [](ppu_context* c) { s_k4h = (uint32_t)c->gpr[3]; func_003F6FB8(c); s_k4h = 0; return true; };
    LARGE_INTEGER t0, t1, qf; QueryPerformanceFrequency(&qf); double best0 = 1e30, best1 = 1e30;
    for (int r = 0; r < 6; r++) { to_cur(&Page::start); s_k4.clear(); r0.clear(); QueryPerformanceCounter(&t0); for (auto& t : I) r0.push_back(go(t)); QueryPerformanceCounter(&t1); const double u = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / qf.QuadPart; if (u < best0) best0 = u; }
    cur_to(&Page::res); size_t nb = 0; for (auto& x : s_k4) nb += x.second.size();
    const uint32_t b0 = R32(0x9A2244), qo = R32(0x9A2240), bottom = R32(0x7D0260 + 0x10); (void)bottom; g_anim_hook = nullptr; g_anim_k4 = k4_again; anim_par_test_start(atoi(getenv("PPU_REPLAY_PAR")));
    std::set<uint32_t> skipw; for (auto& x : s_k4) { skipw.insert(x.first + 0xC); for (auto& y : x.second) for (uint32_t a = y.first - 0x20; a < y.first; a += 4) skipw.insert(a); }
    /* bytes the original leaves undefined in its output: they change with what was on the stack and in the scratch blocks before */
    static std::map<uint32_t, std::vector<uint8_t>> und; und.clear(); { std::map<uint32_t, std::vector<uint8_t>> one; Fn h0 = nullptr; (void)h0;
        for (int v = 0; v < 2; v++) { s_tick++; to_cur(&Page::start); auto sv4 = s_k4; auto svs = s_scr; s_poison = v ? 0x5A : 0xA5; g_anim_hook = [](ppu_context* c) { s_k4h = (uint32_t)c->gpr[3]; memset(vm_base + (uint32_t)c->gpr[1] - 0x8000, s_poison, 0x8000); func_003F6FB8(c); s_k4h = 0; return true; }; ppu_register_function(0x3FF4E8, k4_note); for (auto& t : I) go(t); s_poison = -1; s_k4 = sv4; s_scr = svs; g_anim_hook = nullptr;
            for (auto& q : P) { const uint8_t* w = vm_base + ((uint64_t)q.pg << 12); if (!v) one[q.pg].assign(w, w + 4096); else if (one.count(q.pg) && memcmp(one[q.pg].data(), w, 4096)) { auto& m = und[q.pg]; m.assign(4096, 0); for (int i = 0; i < 4096; i++) m[i] = one[q.pg][i] != w[i]; } } }
        anim_par_test_start(atoi(getenv("PPU_REPLAY_PAR"))); }
    if (getenv("PPU_REPLAY_K4")) for (auto& x : s_k4) { for (size_t j = 0; j < 4 && j < x.second.size(); j++) { fprintf(stderr, "[K4] m%d %08X block %zu at %08X size %X:", k, x.first, j, x.second[j].first, x.second[j].second); for (uint32_t i = 0; i < 12 && i * 4 < x.second[j].second; i++) fprintf(stderr, " %08X", _byteswap_ulong(*(uint32_t*)(find_res(x.second[j].first + i * 4)))); fprintf(stderr, "\n"); } }
    int nund = 0, nptr = 0;
    for (auto& y : s_scr) for (uint32_t a = (y.first - 0x20) & ~3u; a < y.first + y.second; a += 4) skipw.insert(a);
    for (auto& x : s_k4) for (auto& y : x.second) for (uint32_t a = y.first; a < y.first + y.second; a += 4) skipw.erase(a);
    { uint32_t top = 0; for (auto& x : s_k4) for (auto& y : x.second) if (y.first + y.second > top) top = y.first + y.second; for (uint32_t a = top & ~3u; a < top + 0x100; a += 4) skipw.insert(a); }   /* the arena's own list: the second run does not allocate */
    auto jobs = [&] { std::multiset<uint64_t> m; for (uint32_t a = 0x48C00200; a < 0x48C00F00; a += 8) { uint64_t v; memcpy(&v, vm_base + a, 8); m.insert(v); } return m; }; static std::multiset<uint64_t> jb0; cur_to(&Page::res); jb0 = jobs();
    int bad = 0, shown = 0; const int rounds = getenv("PPU_REPLAY_ROUNDS") ? atoi(getenv("PPU_REPLAY_ROUNDS")) : 200;
    for (int r = 0; r < rounds; r++) { s_tick++; to_cur(&Page::start); QueryPerformanceCounter(&t0); anim_par_begin(); bool rr = true; for (size_t i = 0; i < I.size(); i++) rr &= go(I[i]) == r0[i]; QueryPerformanceCounter(&t1); anim_par_end(); LARGE_INTEGER t2; QueryPerformanceCounter(&t2);
        const double u = (double)(t1.QuadPart - t0.QuadPart) * 1e6 / qf.QuadPart, u2 = (double)(t2.QuadPart - t0.QuadPart) * 1e6 / qf.QuadPart; static double b2; if (r == 0) b2 = 1e30; if (u < best1) best1 = u; if (u2 < b2) b2 = u2; int nd = 0;
        for (auto& p : P) { const uint32_t base = p.pg << 12; const uint8_t* w = vm_base + (uint64_t)base; if (base >= 0xDE000000u && base < 0xDF000000u) continue; if (!memcmp(w, p.res, 4096)) continue;
            for (int i = 0; i < 4096; i += 4) if (memcmp(w + i, p.res + i, 4)) { const uint32_t a = base + i; if (a - (sp - 0x80000u) < 0x80000u + 0x70u || a - (b0 & ~0xFFu) < 0x200u || a - qo < 0xD0u || a - 0x7D0260u < 0xA0u || a - 0x48C00200u < 0x1610u || skipw.count(a)) continue;
                const uint32_t v0 = _byteswap_ulong(*(uint32_t*)(p.res + i)), v1 = _byteswap_ulong(*(uint32_t*)(w + i)); auto u = und.find(p.pg); bool same = true; for (int b = 0; b < 4; b++) if (w[i + b] != p.res[i + b] && !(u != und.end() && u->second[i + b])) same = false; if (same) { nund++; continue; }
                if (v1 >= 0xDE000000u && v1 < 0xDE700000u && (v1 & 0xFFFFFu) >= 0x90000 && (v1 & 0xFFFFFu) < 0xA0000) { bool f = false; for (auto& y : s_scr3) f |= v0 - y.first == (v1 & 0xFFFFu) && v0 - y.first < y.second; if (f) { nptr++; continue; } }
                nd++; if (shown++ < 40) { const char* wh = ""; char b[80]; for (auto& x : s_k4) for (size_t j = 0; j < x.second.size(); j++) if (a - x.second[j].first < x.second[j].second) { snprintf(b, sizeof b, " block %zu of %08X +%X", j, x.first, a - x.second[j].first); wh = b; } fprintf(stderr, "[PAR] m%d round %d %08X %08X/%08X was %08X%s\n", k, r, a, _byteswap_ulong(*(uint32_t*)(p.res + i)), _byteswap_ulong(*(uint32_t*)(w + i)), _byteswap_ulong(*(uint32_t*)(p.start + i)), wh); } } }
        if (jobs() != jb0) { nd++; if (shown++ < 40) fprintf(stderr, "[PAR] m%d round %d: other job entries\n", k, r); } if (nd || !rr) bad++;
        if (r == rounds - 1) fprintf(stderr, "[PAR] m%d: %zu tasks, %zu builds, %zu blocks; %d of %d rounds differ, %d sizes differ (per round %d undefined words, %d dead pointers into the kind 3 block); one thread %.0f us, main with helpers %.0f us, all finished after %.0f us\n", k, I.size(), s_k4.size(), nb, bad, rounds, s_k4miss, nund / rounds, nptr / rounds, best0, best1, b2); }
    g_anim_k4 = nullptr; S[0x3F6FB8].n += rounds; S[0x3F6FB8].bad += bad;
}
/* PPU_REPLAY_PAIRS=<n>: 0035F460 (contacts of two objects) on every pair that exists in the recorded world, then on n invented ones: real objects moved
 * into each other, filters, flags and stamps changed at random. Each once with the scratch block taken like the original (every changed byte must be
 * the same) and once the way the game runs it (then dead bytes of that block may differ: only timed, and the lists compared like MAIN_NATIVE=2 does). */
void pair_tally(double us, double calls); extern int g_pair_eager, g_pair_verify; extern unsigned g_pair_stale; extern "C" int pair_both_test(ppu_context* ctx); void func_0035F460(ppu_context*);
void func_0035F460_nat(ppu_context*); extern int g_nat_replay; extern "C" int g_hle_nolock; static const bool s_live = getenv("PPU_REPLAY_LIVE") != nullptr;   /* also through the check mode the game uses (MAIN_NATIVE=2) */
void func_000CF3C0(ppu_context*); static Fn find_fn(uint32_t a); void func_000CEE60(ppu_context*); void func_000CE6B8(ppu_context*); extern unsigned g_sol_late; void func_000CF3C0_nat(ppu_context*); static unsigned s_rowk[5], s_words[3]; void func_000CEF88(ppu_context*); void func_000CEF88_nat(ppu_context*); static unsigned s_real, s_realn;
static void solve_real(const ppu_context& c0, Fn go, const ppu_context& pc)   /* pc: the pair call */
{
    to_cur(&Page::start); s_cur = 0xA1; s_heads.clear(); s_tap = true; alignas(16) ppu_context c = pc; const bool k = safe_call(go, &c); s_tap = false; s_deep = 0; if (!k) return; s_cur = 0xA2;
    std::vector<uint32_t> v; std::set<uint32_t> hs(s_heads.begin(), s_heads.end()); auto ok = [](uint32_t a) { return a >= 0x10000 && !(a & 3) && s_state[a >> 12]; };
    for (uint32_t h : hs) { int st = 0; for (uint32_t q = R32(h); ok(q) && v.size() < 48 && st++ < 500; q = R32(q + 0xDC)) if (ok(R32(q + 0xC)) && ok(R32(q + 0x5C)) && ok(R32(R32(q + 0xC) + 0x148)) && ok(R32(R32(q + 0x5C) + 0x148)) && R32(q + 0xC0) == 7 && std::find(v.begin(), v.end(), q) == v.end()) v.push_back(q); }
    static uint64_t mx = 0x9E3779B97F4A7C15ull; auto mix = [&]() { mx ^= mx << 13; mx ^= mx >> 7; mx ^= mx << 17; return (uint32_t)(mx >> 24); };
    if (v.empty()) return; const uint32_t n = (uint32_t)v.size(), sp = (uint32_t)c0.gpr[1] - 0x800, L = sp - 0x400, arr = sp - 0x600, toc = (uint32_t)c0.gpr[2], T = R32(toc - 0x7CC0), sc = R32(T - 0x7FF8);
    for (uint32_t i = 0; i < n; i++) { vm_write32(arr + 4 * i, v[i]); vm_write32(v[i] + 0xD8, i); if (s_real % 4) vm_write32(v[i] + 0xD4, mix() % (s_real % 4 * 2)); }   /* order of work, as the game has it */
    const uint32_t room = s_real % 3 == 1 ? 1 + mix() % (2 * n) : 2 * n;   /* the game caps how many rows get built */
    auto base = [&]() { c = c0; c.gpr[1] = sp - 0x1000; }; static bool good; good = true; s_deep = 1; auto go2 = [&](Fn f) { good = good && safe_call(f, &c); };
    s_cur = 0xA3; base(); c.gpr[3] = sc; go2(find_fn(0x362588)); base(); c.gpr[3] = L; c.gpr[4] = n; c.gpr[5] = arr; c.gpr[6] = 0; c.gpr[7] = 0; c.gpr[8] = room; s_cur = 0xA4; go2(func_000CEE60); s_cur = 0xA5;
    for (uint32_t i = 0; i < n && good; i++) { const uint32_t r = R32(L + 0x54) + i * 0x60, a = R32(L + 8) + i * 0x2C; vm_write32(r + 0x50, v[i]); for (int j = 0; j < 4; j++) vm_write32(r + 0x40 + 4 * j, R32(v[i] + 0xA0 + 4 * j)); vm_write32(a, 0); vm_write32(a + 8, 0); vm_write32(a + 0xC, R32(R32(T - 0x7FA0) + 0x28)); base(); c.gpr[3] = L; c.gpr[4] = a; c.gpr[5] = r; go2(func_000CE6B8); vm_write32(a + 0x14, R32(v[i] + 0xC4)); }
    s_deep = 0; auto leave = [&]() { base(); c.gpr[3] = sc; s_deep = 1; safe_call(find_fn(0x362820), &c); s_deep = 0; }; if (!good) { s_real += 1u << 20; leave(); return; }
    s_nanok = true; s_dead.clear(); s_dead.push_back({ R32(sc + 0x24) + R32(sc + 0x28) * 8, 0x100 }); struct G { static void o(ppu_context* c) { s_deep = 1; func_000CF3C0(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; nat_find(0x0CF3C0)->neu(c); s_deep = 0; } };
    struct Q { static void o(ppu_context* c) { s_deep = 1; func_000CEF88(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; nat_find(0x0CEF88)->neu(c); s_deep = 0; } };   /* one row at a time, the bodies' own settings mixed up */
    static uint64_t sd = 88172645463325252ull; auto rnd = [&]() { sd ^= sd << 13; sd ^= sd >> 7; sd ^= sd << 17; return (uint32_t)(sd >> 20); };
    for (int t = 0; t < 4; t++) {
        const uint32_t i = rnd() % n, r = R32(L + 0x54) + i * 0x60, a = R32(L + 8) + i * 0x2C;
        for (int k = 0; k < 2; k++) { const uint32_t b = R32(v[i] + 0xC + 0x50 * k), o = R32(b + 0x134), w = rnd(); vm_write32(b + 0x150, w % 3); vm_base[R32(b + 0x148) + 0xC4] = (uint8_t)(w / 3 % 3); vm_base[b + 0x154] = w / 9 % 6 == 0;
            if (!ok(o)) continue; const uint32_t kk = R32(o + 0x1C), mm = ok(kk) ? R32(kk + 0xF8) + ((R32(o + 0x60) + 1) << 6) : 0; const bool use = ok(kk) && ok(mm) && s_state[(mm + 63) >> 12]; vm_base[o + 0x64] = use && w / 54 % 2; s_rowk[4] += vm_base[o + 0x64]; }
        const uint32_t x = R32(v[i] + 0xC), y = R32(v[i] + 0x5C); const int32_t p = R32(x + 0x150), q = R32(y + 0x150); s_rowk[p < q ? 0 : p > q ? 1 : 2]++; s_rowk[3] += vm_base[x + 0x154] + vm_base[y + 0x154];
        s_sc = sc; s_solL = L; base(); c.gpr[3] = L; c.gpr[4] = a; c.gpr[5] = r;
        if (s_live) { static std::vector<uint8_t> keep; cur_to(&Page::start); ppu_context h = c; g_nat_replay = 0; if (!safe_call(func_000CEF88_nat, &h)) fprintf(stderr, "[LIVE] crash 0CEF88\n"); g_nat_replay = 1; to_cur(&Page::start); }
        compare(0x0CEF88, Q::o, Q::n, 0, &c); for (uint32_t k = 0; k < n; k++) { const uint32_t w = R32(R32(a + 0x1C) + 4 * k) & 0x7FFFFFFF; s_words[w > 0x7F800000 ? 2 : w ? 1 : 0]++; } to_cur(&Page::start);
    }
    if (s_live) { cur_to(&Page::start); base(); c.gpr[3] = L; c.gpr[4] = 4; g_nat_replay = 0; if (!safe_call(func_000CF3C0_nat, &c)) fprintf(stderr, "[LIVE] crash 0CF3C0\n"); g_nat_replay = 1; to_cur(&Page::start); }   /* the whole solver through the in-game check */
    s_sc = sc; s_solL = L; base(); c.gpr[3] = L; c.gpr[4] = 4; compare(0x0CF3C2, G::o, G::n, 0, &c); s_sc = 0; s_dead.clear(); s_nanok = false; s_real++; s_realn += n; leave();
}
static void dead_fill(const ppu_context& c)   /* PPU_REPLAY_DEAD: the shared scratch heap above its mark, and its list of marks: dead after the call */
{
    static const bool dd = getenv("PPU_REPLAY_DEAD") != nullptr; if (!dd) return; const uint32_t H = R32(R32((uint32_t)c.gpr[2] - 0x7C88) - 0x8000), b = R32(H + 0xC); s_dead.clear();
    for (uint32_t i = R32(H + 0x1C); i < R32(H + 0x10); i++) s_dead.push_back({ R32(b + i * 12 + 8), R32(b + i * 12 + 4) - R32(b + i * 12 + 8) }); s_dead.push_back({ R32(H + 0x24) + R32(H + 0x28) * 8, 0x100 });
}
static void pairs(const ppu_context& c0, int k)
{
    const uint32_t W = (uint32_t)c0.gpr[3] + 0x10000 - 17500, arr = R32(W + 0xDC), n = R32(W + 0xE0), sp = (uint32_t)c0.gpr[1] - 0x800;
    auto ok = [](uint32_t a) { return a >= 0x10000 && !(a & 3) && s_state[a >> 12]; }; auto RF = [](uint32_t a) { uint32_t u = R32(a); float f; memcpy(&f, &u, 4); return f; }; auto WF = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); };
    struct Ob { uint32_t o; std::vector<uint32_t> p; }; std::vector<Ob> B; std::set<uint32_t> seen; struct Pr { uint32_t p, a, b; }; std::vector<Pr> E; std::set<uint32_t> ps;
    for (uint32_t i = 0; i < n && i < 20000; i++) for (int j = 0; j < 3; j++) { const uint32_t o = R32(arr + i * 12 + j * 4); if (!ok(o) || !seen.insert(o).second || !ok(R32(o + 0xA8)) || !ok(R32(R32(o + 0xA8)))) continue;
        Ob x = { o, {} }; bool g = true; for (uint32_t p = R32(o + 0x80); p; p = R32(p + 0x94)) { if (!ok(p) || !ok(R32(p + 0x9C)) || !ok(R32(p + 0xA0)) || x.p.size() > 4000) { g = false; break; } x.p.push_back(p); } if (g && !x.p.empty()) B.push_back(x); }
    for (auto& x : B) for (uint32_t q = R32(x.o + 0xAC), m = 0; ok(q) && m < 4000; q = R32(q), m++) { const uint32_t p = R32(q + 4), b = R32(q + 8); if (ok(p) && seen.count(b) && ps.insert(p).second) E.push_back({ p, x.o, b }); }
    std::map<uint32_t, const Ob*> of; for (auto& x : B) of[x.o] = &x; std::vector<const Ob*> big, small_; for (auto& x : B) { if (x.p.size() >= 50) big.push_back(&x); if (x.p.size() <= 14) small_.push_back(&x); }
    fprintf(stderr, "[PAIRS] m%d: %zu objects (%zu with 50 parts or more), %zu pairs\n", k, B.size(), big.size(), E.size()); if (E.empty() || big.empty()) return;
    alignas(16) static ppu_context c; auto setup = [&](uint32_t a, uint32_t b, uint32_t p, uint32_t want) { c = c0; c.gpr[1] = sp; c.gpr[3] = W; c.gpr[4] = want; c.gpr[5] = a; c.gpr[6] = b; c.gpr[7] = p; c.lr = 0x20AD54; };
    const NatEntry* ne = nat_find(0x35F460); struct G { static Fn& a() { static Fn x; return x; } static Fn& b() { static Fn x; return x; } static void o(ppu_context* c) { s_deep = 1; a()(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; b()(c); s_deep = 0; } }; G::a() = ne->orig; G::b() = ne->neu;
    static uint8_t* cold = getenv("PPU_REPLAY_COLD") ? (uint8_t*)memset(malloc(96u << 20), 1, 96u << 20) : nullptr; static unsigned lists, lbad; const int rep = s_rep;
    auto run = [&](uint32_t id, uint32_t a, uint32_t b, uint32_t p, uint32_t want) { alignas(16) static ppu_context t;
        setup(a, b, p, want); cur_to(&Page::start);
        g_pair_eager = 1; g_pair_verify = 1; s_rep = 0; t = c; compare(id, G::o, G::n, 0, &t); g_pair_verify = 0;
        to_cur(&Page::start); s_deep = 1; t = c; bool same = true; static bool sm; if (safe_call([](ppu_context* q) { sm = pair_both_test(q) != 0; }, &t)) { same = sm; lists++; if (!same) lbad++; } s_deep = 0;
        if (s_live) { to_cur(&Page::start); g_nat_replay = 0; t = c; if (!safe_call(func_0035F460_nat, &t)) { fprintf(stderr, "[LIVE] crash in the game's check mode, call %d\n", s_idx); lbad++; } g_nat_replay = 1; }
        to_cur(&Page::start); g_pair_eager = 0; s_rep = rep; double b0[2] = { 1e30, 1e30 }; for (int r = 0; r < rep; r++) for (int v = 0; v < 2; v++) { to_cur(&Page::start); t = c; if (cold) { static volatile uint64_t sink; uint64_t q = 0; for (size_t z = 0; z < (96u << 20); z += 64) q += cold[z]; sink = q; } unsigned x; const uint64_t t0 = __rdtscp(&x); const bool k2 = safe_call(v ? G::n : G::o, &t); const uint64_t t1 = __rdtscp(&x); if (k2 && (double)(t1 - t0) < b0[v]) b0[v] = (double)(t1 - t0); }
        if (b0[0] < 1e30 && b0[1] < 1e30) { S[id].told += b0[0]; S[id].tnew += b0[1]; } };
    uint64_t sd = 0x9E3779B97F4A7C15ull * (k + 1); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }; auto u01 = [&]() { return (double)(rng() >> 11) * 0x1.0p-53; };
    for (auto& e : E) { s_idx = (int)(&e - E.data()); s_what = "existing"; dead_fill(c0); run(0x35F460, e.a, e.b, e.p, 1); solve_real(c0, G::o, c); finish(); }
    LARGE_INTEGER q0, q1, qf; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0); const uint64_t rt = __rdtsc(); Sleep(30); QueryPerformanceCounter(&q1); const double us = (double)(q1.QuadPart - q0.QuadPart) * 1e6 / qf.QuadPart / (double)(__rdtsc() - rt); fprintf(stderr, "[TALLY] existing pairs\n"); pair_tally(us, (double)E.size() * (rep + 1));
    const int N = atoi(getenv("PPU_REPLAY_PAIRS")); static const uint32_t bits[] = { 1, 2, 4, 8, 16, 32, 0x100, 0x10000 };
    for (int i = 0; i < N; i++) {
        s_idx = i; s_what = "invented"; const Pr& e = E[rng() % E.size()]; const Ob* x = nullptr; const Ob* y = nullptr; const unsigned kind = (unsigned)(rng() % 10);
        if (kind < 6) { x = big[rng() % big.size()]; y = small_[rng() % small_.size()]; } else if (kind < 8) { x = small_[rng() % small_.size()]; y = small_[rng() % small_.size()]; } else { auto a = of.find(e.a), b = of.find(e.b); if (a == of.end() || b == of.end()) continue; x = a->second; y = b->second; }
        if (x == y) continue;
        /* y goes to a random part of x, a little off, sometimes far */
        const uint32_t t = x->p[rng() % x->p.size()], u = y->p[rng() % y->p.size()]; const double off = (double)std::fabs(RF(t + 0x8C)) + std::fabs(RF(u + 0x8C)), far_ = rng() % 5 ? 0.9 : 3.0; float d[3]; for (int j = 0; j < 3; j++) d[j] = (float)(RF(t + 0x80 + 4 * j) - RF(u + 0x80 + 4 * j) + (u01() * 2 - 1) * off * far_);
        if (!(std::fabs(d[0]) < 1e7f && std::fabs(d[1]) < 1e7f && std::fabs(d[2]) < 1e7f)) continue;
        for (int j = 0; j < 3; j++) { WF(y->o + 0x20 + 4 * j, RF(y->o + 0x20 + 4 * j) + d[j]); for (uint32_t p : y->p) { WF(p + 0x80 + 4 * j, RF(p + 0x80 + 4 * j) + d[j]); WF(p + 0x70 + 4 * j, RF(p + 0x70 + 4 * j) + d[j]); } }
        const unsigned mix = (unsigned)rng(); auto any = [&](const Ob* o) { return o->p[rng() % o->p.size()]; };
        if (mix % 3 == 0) for (int j = 0; j < 3; j++) for (const Ob* o : { x, y }) { const uint32_t p = any(o), m = R32(p + 0xA0); vm_write32(m + 0x60, R32(m + 0x60) ^ bits[rng() % 8]); }
        if (mix % 5 == 0) for (const Ob* o : { x, y }) vm_write32(o->o + (rng() & 1 ? 0xB8 : 0xBC), R32(o->o + 0xB8) ^ bits[rng() % 8]);
        if (mix % 7 == 0) for (int j = 0; j < 4; j++) { const uint32_t p = any(rng() & 1 ? x : y), m = R32(p + 0xA0); vm_write32(m + 0x64, R32(m + 0x64) ^ (0x10000u << rng() % 6)); }
        if (mix % 11 == 0) for (int j = 0; j < 4; j++) { const uint32_t p = any(rng() & 1 ? x : y); vm_write32(p + 0xA8, R32(p + 0xA8) + 1); }
        if (mix % 6 == 1) for (int j = 0; j < 3; j++) for (const Ob* o : { x, y }) if (rng() & 1) vm_base[any(o) + 0xAE] = 1;
        if (mix % 13 == 0) { const uint32_t p = any(rng() & 1 ? x : y); WF(p + 0x80 + 4 * (rng() % 4), rng() & 1 ? NAN : 1e30f); }
        if (mix % 17 == 0) WF(x->o + 0x2C, rng() & 1 ? RF(y->o + 0x2C) : NAN);
        const bool sw = rng() & 1; const uint32_t want = mix % 19 ? 1 + (uint32_t)(rng() % 255) : 0;
        dead_fill(c0); run(kind < 6 ? 0x35F461 : 0x35F462, sw ? y->o : x->o, sw ? x->o : y->o, e.p, want); solve_real(c0, G::o, c); finish(); }
    fprintf(stderr, "[SOLVER] m%d: %u real sets of contacts, %u contacts; %u unused scratch words differ; rows: first lower %u, higher %u, tie %u; not turning %u, moved by a part %u; row numbers: zero %u, normal %u, not a number %u; accepted as both not a number %u; picks that look different when asked late %u\n", k, s_real, s_realn, s_gap, s_rowk[0], s_rowk[1], s_rowk[2], s_rowk[3], s_rowk[4], s_words[0], s_words[1], s_words[2], s_nans, g_sol_late);
    fprintf(stderr, "[TALLY] invented pairs\n"); pair_tally(us, (double)N * (rep + 1)); s_rep = rep; fprintf(stderr, "[JUNK] m%d: %u calls differ only in bytes the original takes from old stack; by place in the word %u %u %u %u\n", k, s_junk_calls, s_junk_bytes[0], s_junk_bytes[1], s_junk_bytes[2], s_junk_bytes[3]); fprintf(stderr, "[PAIRS] m%d done: %u lists compared, %u differ; parts that changed under the list: %u\n", k, lists, lbad, g_pair_stale); S[0x35F460].bad += lbad + g_pair_stale; lbad = 0; g_pair_stale = 0;
}
/* PPU_REPLAY_ATRACE=1: every call of the scratch allocator under the heavy tasks */
extern "C" void ppu_register_function(uint64_t addr, Fn fn);
static int s_atr; static void atr(const char* n, Fn f, ppu_context* c) { const uint32_t o = (uint32_t)c->gpr[3], a = (uint32_t)c->gpr[4], b = (uint32_t)c->gpr[5], d = (uint32_t)c->gpr[6], e = (uint32_t)c->gpr[7], lr = (uint32_t)c->lr; f(c); if (!s_atr) return; fprintf(stderr, "[AT] %d %s %08X %X %X %X %X lr %X -> %08X |", s_idx, n, o, a, b, d, e, lr, (uint32_t)c->gpr[3]); for (int i = 0x1C; i < 0x80; i += 4) fprintf(stderr, " %X", R32(o + i)); fprintf(stderr, "\n"); }
static void at0(ppu_context* c) { atr("alloc", func_003FF4E8, c); } static void at1(ppu_context* c) { atr("resize", func_003FFC10, c); } static void at2(ppu_context* c) { atr("free", func_003FED18, c); }
static void items(const ppu_context& c0, int k)
{
    const char* only = getenv("PPU_REPLAY_ITEMFN"); const uint32_t of = only ? strtoul(only, 0, 16) : 0;
    struct It { uint32_t obj, fn, toc; int list, idx; }; std::vector<It> I; const uint32_t sp = (uint32_t)c0.gpr[1] - 0x800;
    for (int l = 0; l < 2; l++) { const uint32_t q = (uint32_t)c0.gpr[3] + l * 20 + 0x10000 - 17544, arr = R32(q + 4), n = R32(q + 8); fprintf(stderr, "[ITEMS] m%d list %d: %u items\n", k, l, n); if (n > 4000) continue;
        for (uint32_t i = 0; i < n; i++) { const uint32_t o = R32(arr + i * 4), d = R32(R32(o) + 8); I.push_back({ o, R32(d), R32(d + 4), l, (int)i }); } }
    std::map<uint32_t, int> cnt; for (auto& t : I) cnt[t.fn]++; for (auto& x : cnt) fprintf(stderr, "[ITEMS]   %3d x %06X\n", x.second, x.first);
    std::map<uint32_t, std::set<int>> wr; std::map<uint32_t, double> tf; std::map<uint32_t, int> rets[4]; std::set<uint32_t> pages;
    std::set<int> heavy; auto setup = [&](const It& t) { ppu_context c = c0; c.gpr[1] = sp; c.gpr[2] = t.toc; c.gpr[3] = t.obj; c.lr = 0x287718; return c; };
    for (size_t i = 0; i < I.size(); i++) { s_tick++; s_cur = I[i].fn; s_idx = (int)i; if (of && I[i].fn != of) continue; Fn f = find_fn(I[i].fn); if (!f) continue;
        alignas(16) ppu_context c = setup(I[i]); const bool ok = safe_call(f, &c); double best = 1e30; int nw = 0;
        for (auto& q : P) { const uint8_t* w = vm_base + ((uint64_t)q.pg << 12); for (int j = 0; j < 4096; j += 4) { const uint32_t a = (q.pg << 12) + j; if (a - (sp - 0x40000u) < 0x40000u + 0x70u) continue; if (memcmp(w + j, q.orig + j, 4)) { wr[a].insert((int)i); nw++; } } }
        for (auto& q : P) if ((q.pg << 12) - (sp - 0x40000u) >= 0x41000u) pages.insert(q.pg);
        for (int r = 0; r < 3 && ok; r++) { to_cur(&Page::start); c = setup(I[i]); unsigned x; const uint64_t t0 = __rdtscp(&x); safe_call(f, &c); const double d = (double)(__rdtscp(&x) - t0); if (d < best) best = d; }
        if (ok) tf[I[i].fn] += best; rets[ok ? (uint32_t)c.gpr[3] & 1 : 2][I[i].fn]++; if (ok && !((uint32_t)c.gpr[3] & 1) && I[i].fn == 0x4BBFA8) heavy.insert((int)i);
        if (getenv("PPU_REPLAY_ITEMV")) fprintf(stderr, "[ITEMS]   %d:%d %06X obj %08X %s r3 %X, %d words changed, %.0f cycles\n", I[i].list, I[i].idx, I[i].fn, I[i].obj, ok ? "ok" : "CRASH", (uint32_t)c.gpr[3], nw, best);
        finish(); }
    for (auto& x : tf) fprintf(stderr, "[ITEMS] %06X: %.0f kcycles for %d items; returned 0: %d, 1: %d, crash %d\n", x.first, x.second / 1000, cnt[x.first], rets[0][x.first], rets[1][x.first], rets[2][x.first]);
    const bool hv = getenv("PPU_REPLAY_HEAVY") != nullptr;   /* the build inside a character's task counts as an item of its own (+100000), done the way a helper does it; the rest of the task is an ordinary one */
    if (getenv("PPU_REPLAY_PAR")) { par_test(c0, k); return; }
    if (getenv("PPU_REPLAY_ATRACE")) { ppu_register_function(0x3FF4E8, at0); ppu_register_function(0x3FFC10, at1); ppu_register_function(0x3FED18, at2); s_atr = 1;
        for (size_t i = 0; i < I.size(); i++) { if (!heavy.count((int)i)) continue; s_idx = (int)i; s_tick++; ppu_context c = setup(I[i]); safe_call(find_fn(I[i].fn), &c); finish(); } s_atr = 0; return; }
    /* second pass: who touches a word somebody else changes */
    if (hv) { std::set<int> b; for (int i : heavy) b.insert(i + 100000); heavy = b; g_anim_hook = [](ppu_context* c) { s_item += 100000; anim_par_here(c); s_item -= 100000; return true; }; }
    s_hot = (uint8_t*)calloc(1, 1u << 20); for (uint32_t p : pages) s_hot[p] = 1; s_acc.clear();
    for (size_t i = 0; i < I.size(); i++) { if (of && I[i].fn != of) continue; Fn f = find_fn(I[i].fn); if (!f) continue; s_tick++; DWORD old; std::vector<std::pair<uint32_t, std::vector<uint8_t>>> keep;
        for (uint32_t p : pages) { keep.push_back({ p, std::vector<uint8_t>(vm_base + ((uint64_t)p << 12), vm_base + ((uint64_t)p << 12) + 4096) }); }
        for (uint32_t p : pages) VirtualProtect(vm_base + ((uint64_t)p << 12), 4096, PAGE_NOACCESS, &old);
        alignas(16) ppu_context c = setup(I[i]); s_item = (int)i; safe_call(f, &c); s_item = -1; s_nopen = 0;
        for (auto& q : keep) { VirtualProtect(vm_base + ((uint64_t)q.first << 12), 4096, PAGE_READWRITE, &old); memcpy(vm_base + ((uint64_t)q.first << 12), q.second.data(), 4096); VirtualProtect(vm_base + ((uint64_t)q.first << 12), 4096, PAGE_READONLY, &old); }
        finish(); }
    struct W { std::set<int> w, r; std::set<uint32_t> rw, rr; }; std::map<uint32_t, W> by;
    for (auto& a : s_acc) { const uint32_t w = a.addr & ~3u; if (w - (sp - 0x40000u) < 0x40000u + 0x70u) continue; W& x = by[w]; if (a.wr) { x.w.insert(a.item); x.rw.insert(a.rip); } else { x.r.insert(a.item); x.rr.insert(a.rip); } }
    if (hv) { int na = 0; for (int i : heavy) { std::map<uint32_t, int> st; for (auto& a : s_acc) if ((int)a.item % 100000 == i % 100000) { const uint32_t w = a.addr & ~3u; if (w - (sp - 0x40000u) < 0x41000u) continue; const bool b = (int)a.item >= 100000; int& v = st[w]; if (b) v |= a.wr ? 3 : 1; else if (v && (a.wr || v & 2)) { if (na++ < 60) fprintf(stderr, "[AFTER] m%d item %d %08X %s by %X after the build %s it\n", k, i % 100000, w, a.wr ? "written" : "read", a.rip, v & 2 ? "wrote" : "read"); v = 0; } } } fprintf(stderr, "[AFTER] m%d: %d words\n", k, na); }
    int nc = 0; for (auto& x : by) { if (x.second.w.empty()) continue; std::set<int> all = x.second.w; all.insert(x.second.r.begin(), x.second.r.end()); if (all.size() < 2) continue;
        int hw = 0, hr = 0, lw = 0, lr = 0; for (int i : x.second.w) (heavy.count(i) ? hw : lw)++; for (int i : x.second.r) (heavy.count(i) ? hr : lr)++;
        const char* kind = hw + lw == lw && !hr ? 0 : (hw >= 1 && (hw > 1 || hr > 1 || (hr == 1 && !x.second.w.count(*x.second.r.begin()))) ? "HH" : (hw && (lw || lr)) || (hr && lw) ? "HL" : 0);
        if (kind && kind[1] == 'L' && hv) { static int ln; if (ln++ < 4000) { for (auto& a : s_acc) if ((a.addr & ~3u) == x.first && (heavy.count(a.item) || a.wr)) fprintf(stderr, "[HLX] m%d %08X item %d %s %X\n", k, x.first, (int)a.item, a.wr ? "W" : "R", a.rip); } }
        if (!kind) continue; nc++; fprintf(stderr, "[%s hw%d hr%d lw%d lr%d]", kind, hw, hr, lw, lr);
        fprintf(stderr, "[SHARED] m%d %08X written by %d items, read by %d; w", k, x.first, (int)x.second.w.size(), (int)x.second.r.size()); int q = 0; for (uint32_t r : x.second.rw) if (q++ < 6) fprintf(stderr, " %X", r); fprintf(stderr, " r"); q = 0; for (uint32_t r : x.second.rr) if (q++ < 6) fprintf(stderr, " %X", r); fprintf(stderr, "\n"); }
    fprintf(stderr, "[ITEMS] m%d: %zu accesses logged on %zu pages, %d shared words\n", k, s_acc.size(), pages.size(), nc); free(s_hot); s_hot = 0; g_anim_hook = nullptr;
}
/* PPU_REPLAY_SOLVER=<n>: invented contact problems for the solver 000CF3C0 (with 00372EF0): bodies with random contacts, some said twice (no single answer), some
 * with limits, broken numbers now and then. Rows are there already, so nothing of the world is needed. */
void func_000CF3C0_nat(ppu_context*);
static void solver_test(const ppu_context& c0, int k)
{
    uint32_t M = 0; for (uint32_t a = 0xF0000000u; a >= 0x40000000u && !M; a -= 0x01000000u) { bool fr = true; for (uint32_t p = a >> 12; p < (a + (1u << 20)) >> 12; p++) fr = fr && !s_state[p]; if (fr) M = a; }
    if (!M || !VirtualAlloc(vm_base + M, 1u << 20, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[SOLVER] no memory\n"); return; }
    DWORD old; VirtualProtect(vm_base + M, 1u << 20, PAGE_READONLY, &old); for (uint32_t p = M >> 12; p < (M + (1u << 20)) >> 12; p++) s_state[p] = 1;
    auto WF = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }; auto RF = [](uint32_t a) { uint32_t u = R32(a); float f; memcpy(&f, &u, 4); return f; };
    uint64_t sd = 0xD1B54A32D192ED03ull * (k + 1); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }; auto u01 = [&]() { return (double)(rng() >> 11) * 0x1.0p-53; };
    const float inf = RF(R32(R32((uint32_t)c0.gpr[2] - 0x7A78) - 0x7FF0) + 0x28); const int N = atoi(getenv("PPU_REPLAY_SOLVER")); unsigned lbad = 0;
    struct G { static Fn& a() { static Fn x; return x; } static Fn& b() { static Fn x; return x; } static void o(ppu_context* c) { s_deep = 1; a()(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; b()(c); s_deep = 0; } };
    double left = 0, held = 0, gone = 0;
    for (int t = 0; t < N; t++) {
        s_idx = t; s_what = "invented"; const unsigned mix = (unsigned)rng(); const int n = 1 + (int)(mix % 4 ? rng() % 16 : rng() % 56), dim = 6 * (1 + (int)(rng() % (mix % 5 ? 2 : 6)));
        const uint32_t L = M + 0x100, nodes = M + 0x1000, rows = M + 0x10000, con = M + 0x40000, rec = M + 0x60000; for (uint32_t a = L; a < L + 0x60; a += 4) vm_write32(a, 0);
        std::vector<double> J((size_t)(n * dim)); for (int i = 0; i < n; i++) { const int b = 6 * (int)(rng() % (dim / 6)), b2 = 6 * (int)(rng() % (dim / 6)); for (int d = 0; d < 6; d++) { J[(size_t)(i * dim + b + d)] = u01() * 2 - 1; J[(size_t)(i * dim + b2 + d)] = u01() * 2 - 1; }
            if (i && rng() % 9 == 0) { const int w = (int)(rng() % i); for (int d = 0; d < dim; d++) J[(size_t)(i * dim + d)] = J[(size_t)(w * dim + d)]; } }
        for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) { double v = 0; for (int d = 0; d < dim; d++) v += J[(size_t)(i * dim + d)] * J[(size_t)(j * dim + d)]; WF(rows + i * 0x200 + j * 4, (float)(v * 0.01)); }
        if (mix % 41 == 0) WF(rows + (uint32_t)(rng() % n) * 0x200 + (uint32_t)(rng() % n) * 4, rng() & 1 ? NAN : 1e30f);
        vm_write32(L + 4, n); vm_write32(L + 8, nodes); vm_write32(L + 0x24, nodes); vm_write32(L + 0x28, nodes + (n - 1) * 0x2C); vm_write32(L + 0x38, (uint32_t)(rng() % 6)); vm_write32(L + 0x3C, n); vm_write32(L + 0x40, rng() & 1 ? n : 64); vm_write32(L + 0x54, con);
        const int keys = 1 + (int)(rng() % 7); const uint32_t want = 1 + (uint32_t)(rng() % 7);
        for (int i = 0; i < n; i++) { const uint32_t a = nodes + i * 0x2C; const bool fr = rng() % 3 == 0; const float lim = rng() % 4 ? (float)(u01() * 200) : inf;
            vm_write32(a, fr); vm_write32(a + 4, (uint32_t)(rng() % keys)); WF(a + 8, fr ? -lim : 0.0f); WF(a + 0xC, fr ? lim : rng() % 8 ? inf : lim); vm_write32(a + 0x10, 0); WF(a + 0x14, (float)((u01() * 2 - 1.5) * (mix % 3 ? 10 : 0.01))); vm_write32(a + 0x18, 0);
            vm_write32(a + 0x1C, rows + i * 0x200); vm_write32(a + 0x20, 0); vm_write32(a + 0x24, i + 1 < n ? a + 0x2C : 0); vm_write32(a + 0x28, i ? a - 0x2C : 0); vm_write32(con + i * 0x60 + 0x50, rec + i * 0xE0); vm_write32(rec + i * 0xE0 + 0xC0, (uint32_t)(rng() % 8)); }
        if (mix % 53 == 0) WF(nodes + (uint32_t)(rng() % n) * 0x2C + 0x14, NAN);
        alignas(16) static ppu_context c, in; in = c0; in.gpr[1] = c0.gpr[1] - 0x800; in.gpr[3] = L; in.gpr[4] = want; in.lr = 0x20947C;
        s_nanok = true; { const uint32_t sc = R32(R32((uint32_t)c0.gpr[2] - 0x7A78) - 0x8000); s_dead.clear(); s_dead.push_back({ R32(sc + 0x24) + R32(sc + 0x28) * 8, 0x100 }); if ((int)R32(sc + 0x10) > 0) s_dead.push_back({ R32(R32(sc + 0xC) + R32(sc + 0x1C) * 12 + 8), 0x20000 }); }
        cur_to(&Page::start); const NatEntry* ne = nat_find(0x0CF3C0); G::a() = ne->orig; G::b() = ne->neu; c = in; compare(n > 16 ? 0x0CF3C1 : 0x0CF3C0, G::o, G::n, 0, &c);
        for (uint32_t a = R32(L + 0xC); a; a = R32(a + 0x24)) left++;
        for (int z = 0; z < 2; z++) for (uint32_t a = R32(L + 0x14 + 8 * z); a; a = R32(a + 0x24)) held++;
        for (uint32_t a = R32(L + 0x2C); a; a = R32(a + 0x24)) gone++;
        if (getenv("PPU_REPLAY_LIVE")) { to_cur(&Page::start); g_nat_replay = 0; c = in; if (!safe_call(func_000CF3C0_nat, &c)) lbad++; g_nat_replay = 1; for (auto& q : P) { const uint32_t b = q.pg << 12; bool d = false; if (b >= M && b < M + (1u << 20)) for (int i = 0; i < 4096; i += 4) { const uint8_t* w = vm_base + (uint64_t)b + i; d = d || (memcmp(w, q.res + i, 4) && !both_nan(w, q.res + i)); } if (d) { lbad++; break; } } }
        finish(); }
    s_dead.clear(); s_nanok = false; fprintf(stderr, "[SOLVER] m%d: %d problems; contacts in the end %.0f pushing, %.0f at a limit, %.0f given up; check mode wrong %u; %u words broken numbers in both\n", k, N, left, held, gone, lbad, s_nans); S[0x0CF3C0].bad += lbad;
}
/* PPU_REPLAY_SPAWN=<n>: invented spawn searches 001E45F8 (with 001E4408) over the instances of the memory image: one or several flat convex polygons
 * near an instance, sometimes with points exactly on a cut, through all instances or only that one; lists with little room as well. */
extern unsigned g_cut[8]; void func_001E45F8(ppu_context*); void func_001E4408_nat(ppu_context*);
static void spawn_test(const ppu_context& c0, int k)
{
    uint32_t M = 0; for (uint32_t a = 0xF0000000u; a >= 0x40000000u && !M; a -= 0x01000000u) { bool fr = true; for (uint32_t p = a >> 12; p < (a + (1u << 20)) >> 12; p++) fr = fr && !s_state[p]; if (fr) M = a; }
    if (!M || !VirtualAlloc(vm_base + M, 1u << 20, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[SPAWN] no memory\n"); return; }
    DWORD old; VirtualProtect(vm_base + M, 1u << 20, PAGE_READONLY, &old); for (uint32_t p = M >> 12; p < (M + (1u << 20)) >> 12; p++) s_state[p] = 1;
    auto WF = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }; auto RF = [](uint32_t a) { uint32_t u = R32(a); float f; memcpy(&f, &u, 4); return f; };
    uint64_t sd = 0xD1B54A32D192ED03ull * (k + 1); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }; auto u01 = [&]() { return (double)(rng() >> 11) * 0x1.0p-53; };
    const uint32_t A = R32((uint32_t)c0.gpr[2] - 0x7CE4), W = R32(A - 0x7FD4), sc = R32(R32((uint32_t)c0.gpr[2] - 0x7A78) - 0x8000), arr = R32(W + 0x208), cnt = R32(W + 0x20C); std::vector<uint32_t> I, J;
    for (uint32_t i = 0; i < cnt; i++) { const uint32_t p = R32(arr + 4 * i); if (!p) continue; const uint32_t o = R32(p + 4); if (!o) continue; const uint32_t d = R32(o + 0x14); if ((R32(d + 0xBC) & 0xFFFF) && !vm_base[d + 0xCC]) { I.push_back(o); if (R32(d + 0xB8) & 0xFFFF) J.push_back(o); } }
    fprintf(stderr, "[SPAWN] m%d: %zu instances with entries in list 0\n", k, J.size());
    fprintf(stderr, "[SPAWN] m%d: %u instances, %zu with a tree; scratch heap %08X / %08X\n", k, cnt, I.size(), sc, R32(A - 0x8000)); if (I.empty()) return;
    struct G { static void go(ppu_context* c, int d) { s_deep = s_tdeep = s_tdeep_ = d; func_001E45F8(c); while (g_trampoline_fn) { void (*t)(void*) = g_trampoline_fn; g_trampoline_fn = 0; t(c); } s_deep = 0; } static void o(ppu_context* c) { go(c, 1); } static void n(ppu_context* c) { go(c, 2); } };
    { const uint32_t B = R32((uint32_t)c0.gpr[2] - 0x7C5C); fprintf(stderr, "[SPAWN] least size %g, edge %g\n", RF(B - 0x7FC4), RF(A - 0x7FDC)); for (size_t i = 0; i < I.size() && i < 260; i += I.size() / 2 + 1) { const uint32_t o = I[i], d = R32(o + 0x14), nd = R32(R32(o + 0x104)); fprintf(stderr, "[SPAWN] %08X fixed %X leaves %u box %g %g %g %g .. %g %g %g %g node %08X: %g %g %g %08X\n", o, R32(d + 0xE4), R32(d + 0xB8) & 0xFFFF, RF(o + 0x110), RF(o + 0x114), RF(o + 0x118), RF(o + 0x11C), RF(o + 0x120), RF(o + 0x124), RF(o + 0x128), RF(o + 0x12C), nd, RF(nd), RF(nd + 4), RF(nd + 8), R32(nd + 12)); } }
    const int N = atoi(getenv("PPU_REPLAY_SPAWN")); double tris = 0, some = 0; unsigned full = 0, lbad = 0;
    const uint32_t Q = M + 0x100, sink = M + 0x200, vt = M + 0x280, opd = M + 0x290, list = M + 0x10000;
    for (int t = 0; t < N; t++) {
        s_idx = s_idx_ = t; s_brk = 0; s_what = "invented"; const bool real = !J.empty() && rng() % 2; const uint32_t o = real ? J[rng() % J.size()] : I[rng() % I.size()]; const float x0 = RF(o + 0x110), y0 = RF(o + 0x114), z0 = RF(o + 0x118), x1 = RF(o + 0x120), y1 = RF(o + 0x124), z1 = RF(o + 0x128);
        const int np = 1 + (int)(rng() % 3); const unsigned mix = (unsigned)rng(); const double R = (mix % 4 == 0 ? 60 : mix % 4 == 1 ? 300 : mix % 4 == 2 ? 1500 : 9000); float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        for (int j = 0; j < np; j++) { const uint32_t p = M + 0x1000 + j * 0x200; const int n = 3 + (int)(rng() % (mix % 7 ? 4 : 12)); vm_write32(p, j + 1 < np ? p + 0x200 : 0); vm_write32(p + 4, n); vm_write32(p + 8, 0); vm_write32(p + 12, 0);
            const double cx = x0 + (x1 - x0) * u01(), cy = y0 + (y1 - y0) * u01(), cz = z0 + (z1 - z0) * u01(), r1 = R * (0.2 + u01()), r2 = R * (0.2 + u01()), ph = u01() * 6.283, sx = (u01() - 0.5) * 0.3, sy = (u01() - 0.5) * 0.3, dir = rng() & 1 ? 1 : -1; const bool sq = rng() % 4 == 0, twice = rng() % 11 == 0;
            for (int i = 0; i < n; i++) { const int ii = twice && i ? i - 1 : i; double a = dir * 6.2831853 * ii / n + (sq ? 0 : ph); float v[4] = { (float)(cx + r1 * cos(a)), (float)(cy + r2 * sin(a)), 0, (float)(rng() % 5 ? 1.0 : u01()) }; if (sq) { v[0] = floorf(v[0]); v[1] = floorf(v[1]); } v[2] = (float)(cz + sx * r1 * cos(a) + sy * r2 * sin(a));
                if (getenv("PPU_REPLAY_BROKEN") && mix % 97 == 0 && rng() % 6 == 0) s_brk = 1, v[rng() % 4] = rng() & 1 ? NAN : 1e25f; for (int l = 0; l < 4; l++) { WF(p + 16 + i * 16 + l * 4, v[l]); if (l < 3) { if (v[l] < lo[l]) lo[l] = v[l]; if (v[l] > hi[l]) hi[l] = v[l]; } } } }
        for (int l = 0; l < 3; l++) { WF(Q + 0x10 + l * 4, lo[l] - 0.1f); WF(Q + 0x20 + l * 4, hi[l] + 0.1f); } WF(Q + 0x1C, -3e38f); WF(Q + 0x2C, 3e38f);
        vm_write32(Q, 0xFFFFFFFFu); vm_write32(Q + 4, M + 0x1000); vm_write32(Q + 0x30, 0); vm_write32(Q + 0x34, 0);
        vm_write32(vt, opd); vm_write32(opd, 0x245C98); vm_write32(opd + 4, (uint32_t)c0.gpr[2]); vm_write32(sink, vt); WF(sink + 4, 0); vm_write32(sink + 8, list); vm_write32(sink + 0xC, 0); vm_write32(sink + 0x10, 0); vm_write32(sink + 0x14, mix % 5 ? 1024 : 1 + (uint32_t)(rng() % 20));
        alignas(16) static ppu_context c, in; in = c0; in.gpr[1] = c0.gpr[1] - 0x800; in.gpr[3] = Q; in.gpr[4] = sink; in.gpr[5] = mix % 13 ? 0 : rng() % 3; in.lr = 0x248F68;
        s_nanok = true; s_dead.clear(); s_dead.push_back({ R32(sc + 0x24) + R32(sc + 0x28) * 8, 0x2000 }); if ((int)R32(sc + 0x10) > 0) s_dead.push_back({ R32(R32(sc + 0xC) + R32(sc + 0x1C) * 12 + 8), 0x20000 });
        const uint32_t dd = R32(o + 0x14) + 0xBA; if (!real && rng() % 4) { const uint32_t v = rng() % 3 ? 0x7FFF : (uint32_t)(rng() % 40); vm_base[dd] = (uint8_t)(v >> 8); vm_base[dd + 1] = (uint8_t)v; }
        cur_to(&Page::start); c = in; compare(0x1E45F8, G::o, G::n, 0, &c); const uint32_t got = R32(sink + 0xC); tris += got; some += got > 0; full += got == R32(sink + 0x14);
        if (getenv("PPU_REPLAY_LIVE")) { to_cur(&Page::start); g_nat_replay = 0; c = in; if (!safe_call(func_001E45F8, &c)) lbad++; g_nat_replay = 1; if (R32(sink + 0xC) != got) lbad++; }
        finish(); }
    fprintf(stderr, "[SPAWN] cuts %u, empty %u, handed back %u (deep %u, child 0 %u, one crossing %u, points %u)\n", g_cut[0], g_cut[1], g_cut[2], g_cut[3], g_cut[4], g_cut[5], g_cut[6]);
    s_dead.clear(); s_nanok = false; fprintf(stderr, "[SPAWN] m%d: %d searches, %.0f found something, %.1f triangles each, %u filled the list; check mode wrong %u; %u words broken numbers in both\n", k, N, some, tris / N, full, lbad, s_nans); S[0x1E45F8].bad += lbad;
}
/* PPU_REPLAY_LINK=<n>: invented pointer lists for 000A2800, places over 8 MB of scratch memory (as cold as an area just loaded) */
void func_000A2800_nat(ppu_context*); extern int g_nat_replay;
static void link_test(const ppu_context& c0, int k)
{
    const uint32_t SZ = 9u << 20; uint32_t M = 0; for (uint32_t a = 0xF0000000u; a >= 0x40000000u && !M; a -= 0x01000000u) { bool fr = true; for (uint32_t p = a >> 12; p < (a + SZ) >> 12; p++) fr = fr && !s_state[p]; if (fr) M = a; }
    if (!M || !VirtualAlloc(vm_base + M, SZ, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[LINK] no memory\n"); return; }
    uint64_t sd = 0xA0761D6478BD642Full * (k + 1); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); };
    const int N = atoi(getenv("PPU_REPLAY_LINK")); const bool live = getenv("PPU_REPLAY_LINKBOTH") != nullptr; const Fn f0 = find_fn(0xA2800), f1 = live ? (Fn)func_000A2800_nat : nat_find(0xA2800)->neu; const int was_rep = g_nat_replay; unsigned bad = 0; uint64_t t0 = 0, t1 = 0, places = 0, moved = 0; std::vector<uint8_t> start(SZ), res(SZ), junk(64u << 20, 1);
    const uint32_t T = R32(R32((uint32_t)c0.gpr[2] - 0x7ECC) - 0x7FFC); fprintf(stderr, "[LINK] table %08X: base %08X, index list %08X\n", T, R32(T), R32(T + 0x34));
    for (int t = 0; t < N; t++) {
        s_tick++; for (uint32_t a = 0x100000; a < SZ; a += 4) vm_write32(M + a, (uint32_t)rng());
        const uint32_t H = M + 0x1000, W = H + 0x100, O = H + 0x200, parts = H + 0x400; vm_write32(H + 0x44, W); vm_write32(W + 0x7C, O); vm_write32(O, t % 23 == 22 ? 1 : 2); const int np = 1 + (int)(rng() % 7); vm_write32(O + 0x18, parts); vm_write32(O + 0x1C, np);
        uint32_t from = (uint32_t)(rng() % 3) * 0x1000, base = M + 0x100000; std::vector<std::pair<uint32_t, uint32_t>> pt; uint32_t rem = 8u << 20;
        for (int i = 0; i < np; i++) { uint32_t z = i == np - 1 ? rem : (uint32_t)(rng() % (rem / 2)) & ~15u; const uint32_t e = parts + i * 0x1C; vm_write32(e, (uint32_t)rng() & 0xFFFFFCFFu | (uint32_t)(rng() % 3) << 8); vm_write32(e + 4, z); vm_write32(e + 8, from); vm_write32(e + 0xC, rng() % 9 ? base : 0); pt.push_back({ from, z }); from += z + (rng() % 3 ? 0 : 0x10000); base += z; rem -= z; }
        const uint32_t L = M + 0x10000; const int gr = (int)(rng() % 5); vm_write32(L, t % 31 ? gr : 0xFFFFFFFFu); uint32_t d = L + 4 + gr * 8;
        for (int g = 0; g < gr; g++) { const uint32_t s = d; vm_write32(L + 4 + g * 8, (uint32_t)(rng() % (t % 7 ? 3 : 5))); auto put = [&](uint32_t h) { vm_base[d] = (uint8_t)(h >> 8); vm_base[d + 1] = (uint8_t)h; d += 2; };
            uint32_t v = (uint32_t)(rng() % 64) * 4, up = 0xFFFFFFFFu; const int n = (int)(rng() % 30000); for (int i = 0; i < n; i++) { if (v > from + 0x20000) break; if (v >> 17 != up) { up = v >> 17; put(0xC000 | up); } put(v >> 2 & 0x7FFF); places++; if (rng() % 6 == 0) { const uint32_t r = (uint32_t)(rng() % 40); put(0x8000 | r); v += r * 4; places += r; } v += 4 + (uint32_t)(rng() % (rng() % 4 ? 16 : 900)) * 4; }
            if (rng() % 9 == 0) put(0xC001); vm_write32(L + 8 + g * 8, (d - s) / 2); }
        for (uint32_t a = 0x100000; a < SZ; a += 4) if (rng() % 4) { const auto& q = pt[rng() % pt.size()]; vm_write32(M + a, q.second ? q.first + (uint32_t)(rng() % q.second) : 0); }
        alignas(16) ppu_context c = c0; c.gpr[1] = c0.gpr[1] - 0x800; c.gpr[3] = H; c.gpr[4] = L; c.lr = 0x10; alignas(16) ppu_context b = c; memcpy(start.data(), vm_base + M, SZ); s_track = false;
        auto cold = [&]() { static volatile uint32_t x; for (size_t i = 0; i < junk.size(); i += 64) x = x + junk[i]; };
        cold(); uint64_t q = __rdtsc(); const bool o0 = safe_call(f0, &c); t0 += __rdtsc() - q; memcpy(res.data(), vm_base + M, SZ); memcpy(vm_base + M, start.data(), SZ);
        cold(); q = __rdtsc(); if (live) g_nat_replay = 0; const bool o1 = safe_call(f1, &b); g_nat_replay = was_rep; t1 += __rdtsc() - q; if (memcmp(res.data(), start.data(), SZ)) moved++;
        if (!o0 || !o1 || memcmp(res.data(), vm_base + M, SZ)) { if (++bad <= 8) { uint32_t a = 0; while (a < SZ && res[a] == vm_base[M + a]) a++; fprintf(stderr, "[LINK] list %d differs (%d/%d ran) first at +%X: %08X/%08X was %08X\n", t, o0, o1, a, a < SZ ? _byteswap_ulong(*(uint32_t*)&res[a & ~3u]) : 0, a < SZ ? R32(M + (a & ~3u)) : 0, a < SZ ? _byteswap_ulong(*(uint32_t*)&start[a & ~3u]) : 0); } }
        s_track = true; }
    fprintf(stderr, "[LINK] m%d: %d lists (%llu changed something), %llu places: %u differ; cycles per place %.1f -> %.1f\n", k, N, moved, places, bad, (double)t0 / (double)(places | 1), (double)t1 / (double)(places | 1)); S[0xA2800].bad += bad; S[0xA2800].n += N;
}
/* PPU_REPLAY_HEAP=<rounds>: rounds of 40 random allocations and frees on the game's own heap as it was, original against new; the whole memory must come out the same */
extern int g_heap_new; extern unsigned g_heap_n[8]; void func_004541D0(ppu_context*); void func_00453480(ppu_context*);
struct HeapOp { uint32_t size; int slot; }; static std::vector<HeapOp> s_hops; static uint32_t s_hslot[4096]; static uint32_t s_hget[64], s_hM;
static void heap_run(ppu_context* c, int nw)
{
    g_heap_new = nw; static uint32_t sl[4096]; memcpy(sl, s_hslot, sizeof sl); int g = 0; const ppu_context in = *c; uint32_t mix = 0;
    for (const HeapOp& o : s_hops) { alignas(16) ppu_context t = in; t.gpr[3] = s_hM; if (o.size == 0xFFFFFFFFu) { t.gpr[4] = sl[o.slot]; func_00453480(&t); sl[o.slot] = 0; } else { t.gpr[4] = o.size; func_004541D0(&t); sl[o.slot] = (uint32_t)t.gpr[3]; mix = mix * 31 + sl[o.slot]; s_hget[g++ & 63] = sl[o.slot]; }
        while (g_trampoline_fn) { void (*f)(void*) = g_trampoline_fn; g_trampoline_fn = 0; f(&t); } }
    *c = in; c->gpr[3] = mix; g_heap_new = 0;
}
static void heap_test(const ppu_context& c0, int k)
{
    uint64_t sd = 0xE7037ED1A0B428DBull * (k + 1); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); };
    s_hM = R32((uint32_t)c0.gpr[2] - 0x6734); const uint32_t M = s_hM; const int N = atoi(getenv("PPU_REPLAY_HEAP")); fprintf(stderr, "[HEAP] m%d: heap %08X, small %08X, trees %08X, rest %X, top %X at %08X, give back above %X\n", k, M, R32(M), R32(M + 4), R32(M + 8), R32(M + 0xC), R32(M + 0x18), R32(M + 0x1C));
    std::vector<uint32_t> real; for (uint32_t s = M + 0x1D0; s; s = R32(s + 8)) { uint32_t p = R32(s), e = p + R32(s + 4); p += (0u - (p + 8)) & 15; while (p < e && p != R32(M + 0x18) && R32(p + 4) != 7 && (R32(p + 4) & ~7u)) { if ((R32(p + 4) & 2)) real.push_back(p + 8); p += R32(p + 4) & ~7u; } }
    fprintf(stderr, "[HEAP] %zu blocks in use\n", real.size()); unsigned nal = 0;
    struct G { static void o(ppu_context* c) { heap_run(c, 0); } static void n(ppu_context* c) { static const int m = getenv("PPU_REPLAY_HEAPBOTH") ? 2 : 1; heap_run(c, m); } };
    for (int t = 0; t < N; t++) {
        s_idx = t; s_what = "random"; s_hops.clear(); std::vector<int> live; memset(s_hslot, 0, sizeof s_hslot); int used = 0; uint32_t room = R32(M + 0xC) - 0x3000; const unsigned mode = (unsigned)rng();
        for (int i = 0; i < 200 && !real.empty(); i++) { size_t j = rng() % real.size(); if (mode % 3 == 0 && i) j = (std::find(real.begin(), real.end(), s_hslot[used - 1]) - real.begin() + 1) % real.size();   /* neighbours: merging both ways */
            bool dup = false; for (int q = 0; q < used; q++) dup = dup || s_hslot[q] == real[j]; if (dup) continue; s_hslot[used] = real[j]; live.push_back(used++); }
        for (int i = 0; i < 40; i++) { if (live.empty() || rng() % 100 < (mode % 5 ? 50u : 20u)) { const unsigned r = (unsigned)(rng() % 100); uint32_t z = r < 45 ? (uint32_t)(rng() % 0xF0) : r < 80 ? (uint32_t)(rng() % 0x1000) : r < 97 ? (uint32_t)(rng() % 0x20000) : r < 99 ? (uint32_t)(rng() % 0x800000) : (uint32_t)rng() % 12; if (z + 0x20 > room) z = (uint32_t)(rng() % 0x80); room -= z + 0x20 > room ? room : z + 0x20; s_hops.push_back({ z, used }); live.push_back(used++); nal++; }
            else { const size_t j = mode % 3 == 0 && rng() % 2 ? 0 : rng() % live.size(); s_hops.push_back({ 0xFFFFFFFFu, live[j] }); live.erase(live.begin() + (long long)j); } }
        alignas(16) static ppu_context c; c = c0; c.gpr[1] = c0.gpr[1] - 0x800; c.lr = 0x10; cur_to(&Page::start); compare(0x4541D0, G::o, G::n, NAT_R3, &c); finish(); }
    fprintf(stderr, "[HEAP] m%d: %d rounds, %u allocations; new one did %u allocations and %u frees, handed back %u\n", k, N, nal, g_heap_n[0], g_heap_n[1], g_heap_n[2]); if (g_heap_n[4]) fprintf(stderr, "[HEAP] compare mode: %u calls compared, %u differ, %u left to the original\n", g_heap_n[4], g_heap_n[5], g_heap_n[6]);
    if (getenv("PPU_REPLAY_HEAPLOCK")) {   /* time with the real lock, small sizes, everything given back */
        g_hle_nolock = 0; s_track = false; DWORD old; for (uint64_t p = 0; p < 1u << 20; p++) if (s_state[p]) VirtualProtect(vm_base + (p << 12), 4096, PAGE_READWRITE, &old);
        for (uint32_t i = 0; i < 24; i += 4) fprintf(stderr, "%s%08X", i ? " " : "[HEAP] lock ", R32(M + 0x1B8 + i)); fputc('\n', stderr);
        double best[2] = { 1e30, 1e30 }; for (int r = 0; r < 30; r++) { s_tick++; for (int v = 0; v < 2; v++) { memset(s_hslot, 0, sizeof s_hslot); s_hops.clear(); uint64_t keep = sd; for (int i = 0; i < 2000; i++) s_hops.push_back({ (uint32_t)(rng() % 300), i }); for (int i = 0; i < 2000; i++) s_hops.push_back({ 0xFFFFFFFFu, (i * 7) % 2000 }); if (!v) sd = keep;
            alignas(16) ppu_context c = c0; c.gpr[1] = c0.gpr[1] - 0x800; const uint64_t q = __rdtsc(); heap_run(&c, v); const double d = (double)(__rdtsc() - q) / 4000; if (d < best[v]) best[v] = d; } }
        fprintf(stderr, "[HEAP] with the lock: %.0f -> %.0f cycles per call\n", best[0], best[1]); g_hle_nolock = 1; }
}
#include "ppu_replay_load.h"
volatile int s_tdeep_, s_brk; int s_idx_;
std::set<uint32_t> g_nat_want; int g_nat_replay;
/* PPU_REPLAY_CAR=<rounds>: the shockwave's distances, a group's box and the sorted lists again with invented placements */
static void car_test(const ppu_context& c0, uint32_t fa, int k)
{
    const int N = atoi(getenv("PPU_REPLAY_CAR")); uint64_t sd = 0x9E3779B97F4A7C15ull * (k * 1000 + s_idx + 1); auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); };
    auto u01 = [&]() { return (double)(rng() >> 11) * 0x1.0p-53; }; auto RF = [](uint32_t a) { uint32_t u = R32(a); float f; memcpy(&f, &u, 4); return f; }; auto WF = [](uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); };
    struct G { static Fn& a() { static Fn x; return x; } static Fn& b() { static Fn x; return x; } static void o(ppu_context* c) { s_deep = 1; a()(c); s_deep = 0; } static void n(ppu_context* c) { s_deep = 2; b()(c); s_deep = 0; } };
    auto shake = [&](uint32_t m, double turn, double move) { for (int i = 0; i < 4; i++) for (int j = 0; j < 3; j++) WF(m + i * 16 + j * 4, (float)(RF(m + i * 16 + j * 4) + (u01() * 2 - 1) * (i < 3 ? turn : move))); };
    if (fa == 0xDA6D8) {
        const NatEntry* e = nat_find(0xD9BE0); G::a() = e->orig; G::b() = e->neu; std::vector<uint32_t> L; for (uint32_t q = R32((uint32_t)c0.gpr[3] + 0x2C); q && L.size() < 5000; q = R32(q + 0x28)) L.push_back(q); if (L.size() < 2) return; unsigned bad = 0, nans = 0, n = 0, lines = 0;
        auto mat = [&](uint32_t q) { const uint32_t o = R32(R32(q + 0xC)); return R32(o + 0xF8) + (R32(R32(q + 8) + 0x10) + 1) * 64; };
        for (int i = 0; i < N; i++) {
            const uint32_t a = L[rng() % L.size()], b = L[rng() % L.size()], ma = mat(a), mb = mat(b); uint8_t sa[64], sb[64]; memcpy(sa, vm_base + ma, 64); memcpy(sb, vm_base + mb, 64); const unsigned mix = (unsigned)rng();
            if (ma != mb) for (int j = 0; j < 3; j++) WF(ma + 48 + 4 * j, (float)(RF(mb + 48 + 4 * j) + (u01() * 2 - 1) * (mix % 4 ? 3000 : 100)));
            if (mix % 3) { shake(ma, mix % 5 ? .5 : 1e-4, 50); shake(mb, mix % 7 ? .5 : 1e-4, 50); } if (mix % 101 == 0) for (int j = 0; j < 12; j += 4) WF(ma + j, 0); if (mix % 103 == 0) WF(mb + 4 * (rng() % 16), rng() & 1 ? NAN : 1e30f);
            alignas(16) ppu_context x = c0, y; x.gpr[3] = a; x.gpr[4] = b; y = x; const bool k0 = safe_call(G::o, &x), k1 = safe_call(G::n, &y); const float p = (float)x.fpr[1], q = (float)y.fpr[1]; n++; lines += R32(R32(a + 8) + 0x18) != 0;
            if (p != p && q != q) nans++; else if (k0 != k1 || memcmp(&p, &q, 4)) { if (bad++ < 5) fprintf(stderr, "[CAR] distance %d: %08X %08X %g / %g\n", i, a, b, p, q); } memcpy(vm_base + ma, sa, 64); memcpy(vm_base + mb, sb, 64); s_tick++; }
        fprintf(stderr, "[CAR] m%d: %u distances between %zu objects (%u from a line of points), %u differ, %u not a number in both\n", k, n, L.size(), lines, bad, nans); S[0xD9BE0].bad += bad; return;
    }
    const NatEntry* e = nat_find(fa); G::a() = e->orig; G::b() = e->neu; const int rep = s_rep; s_rep = 0; s_what = "invented";
    for (int i = 0; i < N; i++) {
        s_idx = i; const unsigned mix = (unsigned)rng();
        if (fa == 0x204138) for (uint32_t o = R32((uint32_t)c0.gpr[3] + 0x80), m = 0; o && m < 200; o = R32(o + 0x94), m++) { if (rng() % 5 == 0) vm_base[o + 0xAE] ^= 1; if (rng() % 4 == 0) { const uint32_t q = R32(o + 0xA0) + 0x64; vm_write32(q, R32(q) ^ (0x10000u << rng() % 3)); } if (rng() % 3 == 0) vm_write32(o + 0xA8, R32(o + 0xA8) + 1); if (mix % 2) { shake(o, .5, 300); shake(o + 0x40, .5, 300); } }
        else for (uint32_t a = (uint32_t)c0.gpr[6], z = (uint32_t)c0.gpr[7], n = (z - a) / 12, j = 0; n > 1 && j < 1 + mix % 40; j++) { const uint32_t p = a + 12 * (uint32_t)(rng() % n), q = a + 12 * (uint32_t)(rng() % n); if (rng() & 1) { WF(p + 4, (float)(RF(p + 4) + (u01() * 2 - 1) * (rng() % 3 ? 500 : 20000))); } else WF(p + 4, RF(q + 4)); }
        alignas(16) ppu_context t = c0; compare(fa, G::o, G::n, 0, &t); finish(); }
    s_rep = rep; fprintf(stderr, "[CAR] m%d: %X with %d invented placements\n", k, fa, N);
}
extern "C" int nat_fuzz(const ppu_context* c0, uint32_t S);   /* main_native.cpp */
static Fn find_fn(uint32_t a) { for (uint64_t q = 0; q < function_table_count; q++) if (function_table[q].addr == a) return (Fn)function_table[q].func; return nullptr; }

/* PPU_REPLAY_DRAW=<n>: invented pieces for 003E0400 on each recorded call: every command of the job lists in any order, random tables behind them, further command buffers, tight buffers, all in fresh memory */
static unsigned s_dop[256], s_dout[6];
static void draw_test(const ppu_context& c0, int idx)
{
    static uint32_t M; const uint32_t SZ = 1u << 20; DWORD old;
    if (!M) { for (uint32_t a = 0xD0000000u; a >= 0x40000000u && !M; a -= 0x01000000u) { bool fr = true; for (uint32_t p = a >> 12; p < (a + SZ) >> 12; p++) fr = fr && !s_state[p]; if (fr) M = a; }
        if (!M || !VirtualAlloc(vm_base + M, SZ, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[DFUZZ] no memory\n"); M = 0; return; } }
    static uint64_t sd = 0xA0761D6478BD642Full; auto rng = [&]() { uint64_t z = (sd += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); };
    const NatEntry* e = nat_find(0x3E0400); const int N = atoi(getenv("PPU_REPLAY_DRAW")); const uint32_t C0 = (uint32_t)c0.gpr[6], env = R32((uint32_t)c0.gpr[2] - 0x79A0);
    static bool seeded; if (!seeded) { seeded = true; const char* q = getenv("PPU_REPLAY_M"); sd += (uint64_t)(q ? atoi(q) + 1 : 1) * 0x9E3779B97F4A7C15ull * 1000003 + (getenv("PPU_REPLAY_SEED") ? strtoull(getenv("PPU_REPLAY_SEED"), 0, 0) * 7919 : 0); }
    for (int t = 0; t < N; t++) {
        s_tick++; s_idx = idx * 10000 + t; VirtualProtect(vm_base + M, SZ, PAGE_READWRITE, &old);
        auto W = [&](uint32_t o, uint32_t v) { v = _byteswap_ulong(v); memcpy(vm_base + M + o, &v, 4); }; auto H = [&](uint32_t o, uint32_t v) { const uint16_t x = _byteswap_ushort((uint16_t)v); memcpy(vm_base + M + o, &x, 2); };
        /* data area 80000..90000 random bytes, first word small (2B reads a count there) */
        const uint32_t DA = M + 0x80000; auto ptr = [&]() -> uint32_t { return rng() % 6 == 0 ? 0 : DA + ((uint32_t)(rng() % 0xF000) & (rng() % 3 ? ~15u : ~1u)); };
        if (t % 64 == 0) for (uint32_t o = 0x80000; o < 0x90000; o += 2) H(o, (uint32_t)rng() % (rng() % 16 ? 0x60 : 0x400));
        memset(vm_base + M, 0, 0x10000); const uint32_t A = 0x1000, B = 0x1100, C = 0x1200, P = 0x1300, T = 0x2000, G = 0x3000;
        const uint32_t id = (uint32_t)rng() % 4, parts = 8;
        W(A, M + 0x4000); for (int i = 0; i < 24; i++) { W(0x4000 + i * 8, ptr()); W(0x4004 + i * 8, (uint32_t)rng()); }
        W(A + 4, M + 0x4200); for (uint32_t i = 0; i < parts + 1; i++) { const bool big = rng() % 9 == 0; const uint32_t n = (uint32_t)rng() % (big ? 0x3000 : 0x300); H(0x4200 + i * 16, n); H(0x4202 + i * 16, rng() % 3 ? n * (uint32_t)(rng() % 100) / 100 : n); W(0x4208 + i * 16, ptr()); W(0x420C + i * 16, (uint32_t)rng()); }
        W(A + 8, M + 0x4400); for (int i = 0; i < 16; i++) W(0x4400 + i * 4, ptr());
        W(A + 0xC, M + 0x4500); for (uint32_t i = 0; i < parts; i++) { const uint32_t o = 0x4500 + i * 48; for (int k = 0; k < 4; k++) H(o + k * 2, (uint32_t)rng() % 0x200); H(o + 8, (uint32_t)rng() % 7); for (int k = 0; k < 5; k++) W(o + 0xC + k * 4, ptr()); W(o + 0x20, DA + (uint32_t)(rng() % 0x3000) * 4); }
        W(A + 0x10, DA + (uint32_t)(rng() % 0x1000) * 2); W(A + 0x20, (uint32_t)rng() & 0x000300FF & ~0xFF00FF00u); vm_base[M + A + 0x21] = (uint8_t)(rng() % 4); W(A + 0x24, rng() % 12 ? M + 0x4800 : M + 0x4800); for (uint32_t i = 0; i < 16; i++) for (int k = 0; k < 4; k++) H(0x4800 + i * 8 + k * 2, rng() % 5 ? (uint32_t)rng() % 0x180 : 0);
        W(A + 0x28, rng() % 8 ? DA + (uint32_t)(rng() % 0x3000) * 4 : DA);
        static const uint32_t fl[] = { 0, 1, 4, 8, 0x10, 0x20, 0x40, 0x44, 0x45, 0x48, 0xC, 5, 0x71, 0x7D }; W(B, (uint32_t)rng()); W(B + 4, fl[rng() % 14] | (uint32_t)rng() << 8); W(B + 8, M + P); vm_base[M + P] = (uint8_t)(rng() % 5 ? rng() % 3 : 3); W(P + 8, M + 0x5000);
        for (uint32_t i = 0; i < 0x80; i++) H(0x5000 + i * 2, i < 20 ? 0x30 + (uint32_t)(rng() % 0x20) * 2 : (uint32_t)rng() % 40);
        W(B + 0xC, M + 0x5200); for (int i = 0; i < 32; i++) vm_base[M + 0x5200 + i] = (uint8_t)(i > 15 || rng() % 3 == 0 ? rng() : rng() % 2 ? 0xF0 + rng() % 16 : 0);
        W(B + 0x10, M + T); W(B + 0x14, DA); W(B + 0x18, ptr()); W(B + 0x1C, ptr()); W(B + 0x24, ptr()); uint32_t x1 = (uint32_t)rng() % 5, x2 = (uint32_t)rng() % (5 - x1); if (rng() % 3 == 0) x1 = x2 = 0; W(B + 0x28, x1); W(B + 0x2C, x2); W(B + 0x30, M + 0x5400); for (int i = 0; i < 5; i++) vm_base[M + 0x5400 + i * 16 + 0xD] = (uint8_t)(rng() % 2);
        const uint32_t B0 = (uint32_t)c0.gpr[5]; W(B + 0x34, R32(B0 + 0x34)); W(B + 0x38, id); W(B + 0x3C, rng() % 3 ? 0x3F000000 + ((uint32_t)rng() & 0x7FFFFF) : R32(env - 0x7FC8)); W(B + 0x40, id + (uint32_t)rng() % 4 - (id && rng() % 9 == 0)); W(B + 0x44, R32(B0 + 0x44)); W(B + 0x48, 0); W(B + 0x4C, (uint32_t)rng()); const bool nq = rng() % 4 == 0; W(B + 0x50, nq ? (uint32_t)rng() % 4 : 0xFFFFFFFF); W(B + 0x54, ptr() & ~15u);
        /* the settings: a queue of our own places, or the real one */
        for (int i = 0; i < 0x28; i += 4) W(C + i, R32(C0 + i)); W(C + 0x20, rng() % 3 ? R32(C0 + 0x20) : 0); W(C + 0x14, rng() % 3 != 0); W(C + 0x18, (uint32_t)rng()); if (nq) { W(C + 4, 0); W(C + 8, M + 0x5600); W(0x5600, M + 0x5640); W(0x5640 + 0x3C, M + 0x5700); if (rng() % 6 == 0) W(0x5700 + 8, 5); }
        { const uint32_t h = R32(C0 + 0xC); W(C + 0xC, M + 0x5800); const uint32_t cur = 0x10000 + ((uint32_t)rng() & 0x3F0); W(0x5800, M + cur); W(0x5804, M + (rng() % 20 ? 0x18000 : cur + (uint32_t)(rng() % 0x600))); W(0x5808, R32(h + 8)); }
        auto gcm = [&](uint32_t o, uint32_t at) { const uint32_t cur = at + ((uint32_t)rng() & 0xFC); W(o, M + at); W(o + 4, M + (rng() % 40 ? at + 0x8000 : cur + (uint32_t)(rng() % 0x800) * 4)); W(o + 8, M + cur); W(o + 0xC, 0); };
        W(C + 0x10, M + G); gcm(G, 0x20000); for (int i = 0; i < 12; i++) { W(0x5900 + i * 4, M + 0x3040 + i * 16); gcm(0x3040 + i * 16, 0x28000 + i * 0x4000 + (i > 9 ? 0x4000 : 0)); }
        /* the list */
        uint32_t o = T, nc = 1, nd = 1; bool p4 = false, p13 = false; const int len = 1 + (int)(rng() % 14);
        static const uint8_t ops[] = { 4, 5, 6, 7, 8, 9, 0xA, 0xB, 0xC, 0xE, 0xF, 0x12, 0x13, 0x14, 0x15, 0x18, 0x19, 0x1A, 0x1F, 0x23, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0xD, 0x10, 0x16, 0x1B, 0x30, 1, 4, 9, 9, 0xC, 0x14, 0x12, 0x19 };
        for (int i = 0; i < len; i++) { const uint32_t op = i == 0 && rng() % 2 ? 4 : ops[rng() % sizeof ops]; if ((op == 4 && p4) || (op == 0x13 && p13)) continue; p4 = p4 || op == 4; p13 = p13 || op == 0x13; const uint32_t c1 = op == 0x18 ? 10 : op == 0x14 ? 12 : op == 0x1A ? 7 : 4, d1 = op == 0x18 ? 5 : op == 0x14 ? 4 : op == 0x19 ? 6 : op == 9 ? 3 : 2; if (nc + c1 > 100 || nd + d1 > 72) break; nc += c1; nd += d1;
            s_dop[op]++; H(o, op << 8 | (uint32_t)(rng() % 256)); o += 2; auto rec = [&](bool z) { const uint32_t r = z && rng() % 3 == 0 ? 0 : 0x400 + (uint32_t)(rng() % 32) * 8; H(o, r); o += 2; if (r) { W(T + r, (uint32_t)(rng() % 0x40) * 16); W(T + r + 4, ptr()); } };
            if (op == 9) { H(o, (uint32_t)rng()); o += 2; rec(true); } else if (op == 0xB) rec(false); else if (op == 0x28) { H(o, (uint32_t)rng()); o += 2; } }
        H(o, 0); VirtualProtect(vm_base + M, SZ, PAGE_READONLY, &old); for (uint32_t p = M >> 12; p < (M + SZ) >> 12; p++) s_state[p] = 1;
        alignas(16) ppu_context c = c0; c.gpr[1] -= (rng() % 8) * 16; c.gpr[3] = M + A; c.gpr[4] = 0; c.gpr[5] = M + B; c.gpr[6] = M + C; c.gpr[7] = M + 0x5900;
        const uint32_t hp = R32(M + 0x5800), g0 = R32(M + G + 8); compare(0x3E0400, e->orig, e->neu, e->ret, &c);
        s_dout[R32(M + G + 8) == g0 ? 0 : R32(M + 0x5800) == hp ? 1 : nq && (R32(M + 0x5700 + (R32(M + B + 0x50) & 3) * 8) == 0x00300001) ? 3 : nq ? 2 : 4]++; if (x1 + x2 && p4 && (R32(M + B + 4) & 4)) s_dout[5]++;
        finish(); for (uint32_t p = M >> 12; p < (M + SZ) >> 12; p++) s_state[p] = 0; }
}
#include "scene_fuzz.h"
#include "anim_fuzz.h"
#include "coh_fuzz.h"
#include "walk_fuzz.h"
#include "script_fuzz.h"
#include "char_fuzz.h"
extern "C" int ppu_replay_main(void)
{
    const char* dir = getenv("PPU_REPLAY"); if (!dir || !*dir) return 0;
    std::set<uint32_t> outer; if (const char* e = getenv("PPU_REPLAY_OUTER")) for (char* q; *e; e = *q == ',' ? q + 1 : q) { uint32_t v = strtoul(e, &q, 16); if (q == e) break; outer.insert(v); }
    if (const char* e = getenv("PPU_REPLAY_FN")) for (char* q; *e; e = *q == ',' ? q + 1 : q) { uint32_t v = strtoul(e, &q, 16); if (q == e) break; g_nat_want.insert(v); }
    std::set<uint32_t> skip; if (const char* e = getenv("PPU_REPLAY_SKIP")) for (char* q; *e; e = *q == ',' ? q + 1 : q) { uint32_t v = strtoul(e, &q, 16); if (q == e) break; skip.insert(v); }
    if (const char* e = getenv("PPU_REPLAY_REP")) s_rep = atoi(e);
    const char* ms = getenv("PPU_REPLAY_M"); if (!ms || !*ms) ms = "0,1,2";
    const int maxn = getenv("PPU_REPLAY_MAX") ? atoi(getenv("PPU_REPLAY_MAX")) : 1 << 30;
    s_state = (uint8_t*)VirtualAlloc(NULL, 1u << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); s_tid = GetCurrentThreadId();
    if (getenv("PPU_REPLAY_COH")) { v243a_lean_try(); uint32_t S = 0x70000000u; if (!VirtualAlloc(vm_base + S, 1u << 20, MEM_COMMIT, PAGE_READWRITE)) return 3; return 1 + coh_test(S); }
    if (getenv("NAT_FUZZ")) {   /* main_native.cpp: random inputs, originals against the new ones; constants from memory dump 0 */
        AddVectoredExceptionHandler(1, veh); if (!load_mem(dir, 0)) { fprintf(stderr, "[FUZZ] no memory dump 0\n"); return 3; }
        char fn[600]; snprintf(fn, sizeof fn, "%s\\calls0.pcr", dir); FILE* f = fopen(fn, "rb"); uint32_t h[4]; if (!f || fread(h, 4, 4, f) != 4) return 3;
        uint8_t* r = (uint8_t*)_aligned_malloc(h[1], 16); if (fread(r, h[1], 1, f) != 1) return 3; fclose(f);
        alignas(16) ppu_context c; memcpy(&c, r + h[3], sizeof c);
        uint32_t S = 0; for (uint32_t a = 0xF0000000u; a >= 0x40000000u && !S; a -= 0x01000000u) { bool fr = true; for (uint32_t p = a >> 12; p < (a + (1u << 20)) >> 12; p++) fr = fr && !s_state[p]; if (fr) S = a; }
        if (!S || !VirtualAlloc(vm_base + S, 1u << 20, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[FUZZ] no scratch memory\n"); return 3; }
        fprintf(stderr, "[FUZZ] scratch at %08X, toc %08X\n", S, (uint32_t)c.gpr[2]); return nat_fuzz(&c, S);
    }
    AddVectoredExceptionHandler(1, veh); CreateThread(NULL, 0, dog, NULL, 0, NULL); g_nat_replay = 1; g_hle_nolock = 1; v243a_lean_try();
    for (const char* e = ms; *e; e++) { if (*e < '0' || *e > '9') continue; const int k = *e - '0'; s_tick++;
        if (!load_mem(dir, k)) { fprintf(stderr, "[REPLAY] no memory dump %d\n", k); continue; }
        char fn[600]; snprintf(fn, sizeof fn, "%s\\calls%d.pcr", dir, k); FILE* f = fopen(fn, "rb"); uint32_t h[4]; if (!f || fread(h, 4, 4, f) != 4) continue;
        uint8_t* r = (uint8_t*)_aligned_malloc(h[1], 16); std::map<uint32_t, int> cnt;
        for (uint32_t i = 0; i < h[2]; i++) { if (fread(r, h[1], 1, f) != 1) break; const uint32_t fa = *(uint32_t*)r, stk = ((uint32_t*)r)[1];
            const bool o = outer.count(fa) != 0; if (!o && !g_nat_want.empty() && !g_nat_want.count(fa)) continue; if (!o && !outer.empty() && g_nat_want.empty()) continue;
            if (cnt[fa]++ >= maxn || skip.count(fa)) continue;
            alignas(16) ppu_context c; memcpy(&c, r + h[3], sizeof c); s_idx = (int)i; s_cur = fa; s_tick++;
            memcpy(vm_base + (uint32_t)c.gpr[1], r + h[3] + sizeof c, stk);
            Fn f0 = nullptr, f1 = nullptr; unsigned ret = 0; const NatEntry* ne = nat_find(fa); if (ne) { f0 = ne->orig; f1 = ne->neu; ret = ne->ret; } else { f0 = find_fn(fa); if (getenv("PPU_REPLAY_WHOLE")) f1 = f0; }   /* WHOLE: the same function, its hand-written parts off and on */
            if ((fa == 0xDA6D8 || fa == 0x204138 || fa == 0x207D10) && getenv("PPU_REPLAY_CAR")) { car_test(c, fa, k); finish(); continue; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_SOLVER")) { solver_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_SCRIPT")) { script_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_WALK")) { walk_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_CHR")) { ch_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_CHR2")) { ch_test2(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_ANIM")) { anim_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_LINK")) { link_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_HEAP")) { heap_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_TREE")) { tree_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_FIND")) { find_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_SPAWN")) { spawn_test(c, k); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_PAIRS")) { pairs(c, k); finish(); break; }
            if (fa == 0x287058 && getenv("PPU_REPLAY_ITEMS")) { items(c, k); finish(); break; }
            if (fa == 0x3E0400 && (uint32_t)c.gpr[4]) s_dop[0]++;
            if (getenv("PPU_REPLAY_VARY") && nat_find(fa) && (fa == 0x114F60 || fa == 0x14C6F0 || fa == 0x2AF2F8 || fa == 0x3305E0 || fa == 0x2BA8B0 || fa == 0x41AA70)) { vary_test(c, fa, (int)i); continue; }
            if (fa == 0x3E0400 && getenv("PPU_REPLAY_DRAW")) { draw_test(c, (int)i); finish(); continue; }
            dead_fill(c);
            if (!f0) { finish(); continue; }
            if (o) { if (!safe_call(f0, &c)) S[fa].crash++; else S[fa].n++; }
            else { s_deep = 0; struct G { static Fn& a() { static Fn x; return x; } static Fn& b() { static Fn x; return x; } static void o(ppu_context* c) { s_deep = 1; a()(c); s_deep = 0; } static void n(ppu_context* c) { static const bool game = getenv("PPU_REPLAY_GAME") != nullptr; s_deep = 2; if (game) g_nat_replay = 0; b()(c); g_nat_replay = 1; s_deep = 0; } }; G::a() = f0; G::b() = f1; if (f1 && ne && getenv("PPU_REPLAY_GAME")) if (const Fn g = nat_game(fa)) G::b() = g; compare(fa, G::o, f1 ? G::n : nullptr, ret, &c); }
            s_deep = 0; finish(); }
        _aligned_free(r); fclose(f); for (uint32_t p = 0; p < 1u << 20; p++) if (s_state[p]) s_state[p] = 1; }
    LARGE_INTEGER q0, q1, qf; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0); const uint64_t t0 = __rdtsc(); Sleep(50); QueryPerformanceCounter(&q1); const double us = (double)(q1.QuadPart - q0.QuadPart) * 1e6 / qf.QuadPart / (double)(__rdtsc() - t0);
    unsigned bad = 0; for (auto& s : S) { bad += s.second.bad; const double n = s.second.n - s.second.crash; fprintf(stderr, "[REPLAY] %06X: %u calls, %u crash, %u differ; %.3f us -> %.3f us per call\n", s.first, s.second.n, s.second.crash, s.second.bad, s.second.told * us / n, s.second.tnew * us / n); }
    if (s_nlend) fprintf(stderr, "[REPLAY] words of borrowed scratch memory left out: %u" "\n", s_nlend);
    if (getenv("PPU_REPLAY_VARY")) fprintf(stderr, "[REPLAY] invented: %u broke the original too, answer 0: %u, answer 1: %u, no answer %u\n", s_vout[0], s_vout[1], s_vout[2], s_vout[3]);
    if (getenv("PPU_REPLAY_DRAW")) { fprintf(stderr, "[DFUZZ] commands used:"); for (int i = 0; i < 256; i++) if (s_dop[i]) fprintf(stderr, " %X:%u", i, s_dop[i]); fprintf(stderr, "\n[DFUZZ] no room in the command buffer %u, left before the job %u, own queue not filled %u, filled %u, game queue %u; with further buffers %u\n", s_dout[0], s_dout[1], s_dout[2], s_dout[3], s_dout[4], s_dout[5]); }
    fprintf(stderr, "[REPLAY] end, %u differences\n", bad); fflush(stderr); return bad ? 3 : 1;
}

/* local: whole frames of the command walk, recorded in the running game and walked again offline (included by cellGcmSys.c).
 *
 * WALKREC=<folder> WALKREC_AT=<route point>,...: past each of these points of the bench route two frames in a row are kept,
 * each at the moment the walker is about to let the game reuse what the frame read (its release): all guest memory
 * (m<k>.bin/.idx, zero 64 KB blocks left out) and the walker's state at the start of the frame (s<k>.bin).
 * WALK_REPLAY=<folder>: loads the pairs, walks them WALK_REPLAY_N times in turns through the real walker, helpers and
 * back end (no game code runs), and prints times. */
#include <stdio.h>
extern uint8_t* vm_base;
extern volatile int g_lab_point;
extern volatile u32 g_rsx_vp_gen;
extern volatile u32 g_gcm_fifo_flip_off, g_gcm_last_flip_off;
static rsx_state s_wr_st; static u32 s_wr_val[CP_NIDX], s_wr_start, s_wr_end, s_wr_vpgen, s_wr_chunks, s_wr_sema, s_wr_beoff;
#define WR_BLOCKS(X) X(s_wr_st) X(s_wr_val) X(s_wr_start) X(s_wr_end) X(s_wr_vpgen) X(s_wr_chunks) X(s_wr_sema) X(s_wr_beoff) \
    X(s_ea_address_table) X(s_io_address_table) X(s_display_buffers) X(s_display_buffer_set) X(s_current_display_buffer_id) X(s_config) \
    X(s_tiles) X(s_zcull) X(s_gcm_context_ea) X(s_gcm_ctx_out_ea) X(s_gcm_syscall_mode) X(g_gcm_fifo_flip_off) X(g_gcm_last_flip_off)
static int s_wr_on = -1, s_wr_mode; static u32 s_wr_c0; static const char* s_wr_dir;

static int wr_state_file(const char* dir, int k, int write)
{
    char fn[600]; snprintf(fn, sizeof fn, "%s\\s%d.bin", dir, k);
    FILE* f = fopen(fn, write ? "wb" : "rb"); if (!f) return 0;
    int ok = 1;
#define X(v) if (ok) ok = (write ? fwrite((const void*)&v, 1, sizeof v, f) : fread((void*)&v, 1, sizeof v, f)) == sizeof v;
    WR_BLOCKS(X)
#undef X
    fclose(f); return ok;
}
static void wr_dump(int k)
{
    const unsigned long long t0 = GetTickCount64(); unsigned long long kept = 0;
    char fn[600]; snprintf(fn, sizeof fn, "%s\\m%d.bin", s_wr_dir, k); FILE* b = fopen(fn, "wb");
    snprintf(fn, sizeof fn, "%s\\m%d.idx", s_wr_dir, k); FILE* x = fopen(fn, "w");
    if (b && x) for (unsigned long long a = 0x10000; a < 0xF0000000ull; ) {
        MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery(vm_base + a, &mi, sizeof mi)) break;
        unsigned long long end = (unsigned long long)((uint8_t*)mi.BaseAddress - vm_base) + mi.RegionSize;
        if (end > 0xF0000000ull) end = 0xF0000000ull;
        const DWORD ok = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE;
        if (mi.State == MEM_COMMIT && (mi.Protect & ok) && !(mi.Protect & PAGE_GUARD)) {
            unsigned long long run = 0, from = a;
            for (unsigned long long p = a; p <= end; p += 0x10000) {
                int nz = 0;
                if (p < end) { const unsigned long long e = p + 0x10000 < end ? p + 0x10000 : end;
                    for (unsigned long long q = p; q < e && !nz; q += 8) nz = *(const unsigned long long*)(vm_base + q) != 0; }
                if (nz) { if (!run) from = p; run = (p + 0x10000 < end ? p + 0x10000 : end) - from; }
                else if (run) { fwrite(vm_base + from, 1, (size_t)run, b); fprintf(x, "%08llX %llX\n", from, run); kept += run; run = 0; }
            }
            if (run) { fwrite(vm_base + from, 1, (size_t)run, b); fprintf(x, "%08llX %llX\n", from, run); kept += run; }
        }
        if (end <= a) break;
        a = end;
    }
    const int good = b && x && !ferror(b);
    if (b) fclose(b);
    if (x) fclose(x);
    const int st = wr_state_file(s_wr_dir, k, 1);
    fprintf(stderr, "[WALKREC] %d: point %d, %u chunks, walk %08X..%08X, %llu MB, %s, %llu ms%c", k, g_lab_point, s_wr_chunks, s_wr_start, s_wr_end,
            kept >> 20, good && st ? "ok" : "FAILED", GetTickCount64() - t0, 10);
    fflush(stderr);
}
static void wr_begin(const rsx_state* wst)
{
    memcpy(&s_wr_st, wst, sizeof s_wr_st); memcpy(s_wr_val, s_cp_val, sizeof s_wr_val);
    s_wr_start = s_fifo_getoff; s_wr_vpgen = g_rsx_vp_gen; s_wr_sema = s_sema_offset; s_wr_beoff = s_cp_beoff; s_wr_c0 = s_cp_nchunk;
}
/* walker, at a release packet, before anything of it is written */
static void wr_release(const rsx_state* wst)
{
    static int at[16], n, k, left;
    if (s_wr_on < 0) {
        s_wr_dir = getenv("WALKREC"); s_wr_on = s_wr_dir && *s_wr_dir;
        if (s_wr_on) { const char* e = getenv("WALKREC_AT"); if (!e) e = "3050"; CreateDirectoryA(s_wr_dir, NULL);
            for (char* q; n < 16; e = *q == ',' ? q + 1 : q) { const long v = strtol(e, &q, 0); if (q == e) break; at[n++] = (int)v; } }
    }
    if (!s_wr_on) return;
    if (s_wr_mode == 2 && s_cp_nchunk - s_wr_c0 >= 50u) {
        cp_wait_all();
        s_wr_end = s_fifo_getoff; s_wr_chunks = s_cp_nchunk - s_wr_c0;
        wr_dump(k++);
        if (!--left) { s_wr_mode = 0; return; }
    }
    if (!s_wr_mode && k / 2 < n && g_lab_point >= at[k / 2] && g_lab_point < at[k / 2] + 60) { s_wr_mode = 2; left = 2; }
    if (s_wr_mode == 2) wr_begin(wst);
}

/* ---- offline ---- */
typedef struct { u32 pg; u8* a; u8* b; } WrDiff;   /* a 4 KB page that differs between the two frames of a pair */
static int wr_load(const char* dir, int k, u8* listed, WrDiff** df, u32* ndf)
{
    char fn[600]; snprintf(fn, sizeof fn, "%s\\m%d.idx", dir, k); FILE* x = fopen(fn, "r");
    snprintf(fn, sizeof fn, "%s\\m%d.bin", dir, k); FILE* b = fopen(fn, "rb");
    if (!x || !b) { if (x) fclose(x); if (b) fclose(b); return 0; }
    unsigned long long a, n; u8* const buf = (u8*)malloc(0x10000); u8* const seen = df ? (u8*)calloc(1u << 20, 1) : NULL; u32 cap = 0;
    static const u8 zero[4096];
#define WR_DIFF(pg_, src_) do { if (*ndf == cap) { cap = cap ? cap * 2 : 4096; *df = (WrDiff*)realloc(*df, cap * sizeof **df); } \
        WrDiff* const d_ = &(*df)[(*ndf)++]; d_->pg = (pg_); d_->a = (u8*)malloc(4096); d_->b = (u8*)malloc(4096); \
        memcpy(d_->a, vm_base + ((u64)(pg_) << 12), 4096); memcpy(d_->b, (src_), 4096); } while (0)
    while (fscanf(x, "%llx %llx", &a, &n) == 2) {
        if (!VirtualAlloc(vm_base + a, (size_t)n, MEM_COMMIT, PAGE_READWRITE)) { fprintf(stderr, "[WALK] no memory at %08llX%c", a, 10); return 0; }
        for (unsigned long long d = 0; d < n; d += 0x10000) {
            const size_t c = (size_t)(n - d < 0x10000 ? n - d : 0x10000);
            if (!df) { if (fread(vm_base + a + d, 1, c, b) != c) return 0; memset(listed + ((a + d) >> 12), 1, c >> 12); continue; }
            if (fread(buf, 1, c, b) != c) return 0;
            for (size_t p = 0; p < c; p += 4096) { const u32 pg = (u32)((a + d + p) >> 12); seen[pg] = 1;
                if (memcmp(vm_base + ((u64)pg << 12), buf + p, 4096)) WR_DIFF(pg, buf + p); }
        }
    }
    if (df) for (u32 pg = 0; pg < 1u << 20; pg++) if (listed[pg] && !seen[pg] && memcmp(vm_base + ((u64)pg << 12), zero, 4096)) WR_DIFF(pg, zero);
#undef WR_DIFF
    fclose(x); fclose(b); free(buf); free(seen); return 1;
}
static u64 s_wr_t[4]; static u32 s_wr_frames;
void (*g_wr_frame_hook)(int capture, int round);   /* back end: record check */
static void wr_walk(void)
{
    cp_wait_all();
    memcpy(&s_walk_state, &s_wr_st, sizeof s_walk_state); cp_all_dirty(&s_walk_state); s_walk_state.vp_dirty = 1;
    memcpy(s_cp_val, s_wr_val, sizeof s_cp_val); s_cp_nlist = 0; s_cp_seg++; s_cp_vpgen_logged = s_walk_state.vp_gen;
    s_sema_offset = s_wr_sema; s_cp_beoff = s_wr_beoff; g_rsx_vp_gen = s_wr_vpgen; s_fifo_calloff = 0;
    for (int i = 0; i < s_cp_nw; i++) { memcpy(s_cp_w[i].st, &s_walk_state, sizeof(rsx_state)); cp_all_dirty(s_cp_w[i].st);
        s_cp_w[i].pos = s_cp_lend; s_cp_w[i].ppos = s_cp_pend; if (i < s_cp_nthr) { s_cp_thr[i]->pos = s_cp_lend; s_cp_thr[i]->ppos = s_cp_pend; } }
    rsx_cp_chunk_edge();
    s_flip_request_count++;   /* one frame, one flip: the back end ends frames by it */
    s_fifo_getoff = s_wr_start; vm_write32(GCM_CONTROL_GUEST_ADDR, s_wr_end);
    ULONG64 c0, c1; LARGE_INTEGER q0, q1; int guard = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c0); QueryPerformanceCounter(&q0);
    do cellGcm_rsx_process_fifo(); while (s_fifo_getoff != s_wr_end && ++guard < 100);
    QueryPerformanceCounter(&q1); QueryThreadCycleTime(GetCurrentThread(), &c1);
    s_wr_t[0] += (u64)(q1.QuadPart - q0.QuadPart); s_wr_t[1] += c1 - c0; s_wr_frames++;
    if (guard >= 100) { static int once; if (!once++) fprintf(stderr, "[WALK] stuck at %08X, end %08X%c", s_fifo_getoff, s_wr_end, 10); }
}
static LONG WINAPI wr_crash(EXCEPTION_POINTERS* ep)
{
    const uintptr_t b = (uintptr_t)GetModuleHandleA(NULL); const uintptr_t* sp = (const uintptr_t*)ep->ContextRecord->Rsp;
    const ULONG_PTR ad = ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    fprintf(stderr, "[WALK] CRASH %08lX at rva %llX, address %llX (guest %llX), stack:", ep->ExceptionRecord->ExceptionCode, (unsigned long long)(ep->ContextRecord->Rip - b),
            (unsigned long long)ad, (unsigned long long)(ad - (uintptr_t)vm_base));
    { HMODULE h = NULL; char mn[260] = "?"; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char*)ep->ContextRecord->Rip, &h); if (h) GetModuleFileNameA(h, mn, sizeof mn);
      fprintf(stderr, " in %s+%llX, thread %lu, rcx %llX rdx %llX r8 %llX;", mn, (unsigned long long)(ep->ContextRecord->Rip - (uintptr_t)h), GetCurrentThreadId(), ep->ContextRecord->Rcx, ep->ContextRecord->Rdx, ep->ContextRecord->R8); }
    for (int i = 0, n = 0; i < 600 && n < 14; i++) if (sp[i] > b && sp[i] - b < 0x8000000u) { fprintf(stderr, " %llX", (unsigned long long)(sp[i] - b)); n++; }
    fprintf(stderr, "%c", 10); fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 9); return 0;
}
int gcm_walk_replay_main(void)
{
    const char* dir = getenv("WALK_REPLAY"); if (!dir || !*dir) return 0;
    extern int rsx_d3d12_backend_init(u32, u32, const char*); extern int rsx_d3d12_backend_pump_messages(void); extern void ps3_prof_main_start(void);
    SetUnhandledExceptionFilter(wr_crash);
    const char* rn = getenv("WALK_REPLAY_N"); const int rounds = rn ? atoi(rn) : 300;
    const char* ps = getenv("WALK_REPLAY_PAIRS"); LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    if (rsx_d3d12_backend_init(1280, 720, "walk replay")) return 2;
    ps3_prof_main_start();
    if (getenv("REGOP_TEST")) { extern int rsx_regop_test(void); const int bad = rsx_regop_test(); fflush(NULL); TerminateProcess(GetCurrentProcess(), bad ? 5 : 0); }
    { extern void rsx_d3d12_backend_present(void); rsx_d3d12_backend_present(); rsx_d3d12_backend_present(); }   /* as during the boot: the first one sets the record buffer up */
    for (int p = 0; p < 8; p++) {
        if (ps && !strchr(ps, '0' + p)) continue;
        u8* const listed = (u8*)calloc(1u << 20, 1); WrDiff* df = NULL; u32 ndf = 0;
        for (u64 a = 0x10000; a < 0xF0000000ull; ) { MEMORY_BASIC_INFORMATION mi; if (!VirtualQuery(vm_base + a, &mi, sizeof mi)) break;   /* the previous pair out */
            if (mi.State == MEM_COMMIT && (mi.Protect & PAGE_READWRITE)) memset(mi.BaseAddress, 0, mi.RegionSize);
            const u64 e = (u64)((u8*)mi.BaseAddress - vm_base) + mi.RegionSize; if (e <= a) break; a = e; }
        if (!wr_load(dir, 2 * p, listed, NULL, NULL) || !wr_load(dir, 2 * p + 1, listed, &df, &ndf)) { free(listed); if (!p) return 3; break; }
        fprintf(stderr, "[WALK] pair %d: %u pages differ between its frames%c", p, ndf, 10);
        LARGE_INTEGER w0; QueryPerformanceCounter(&w0);
        for (int r = 0; r < rounds; r++) {
            for (int v = 0; v < 2; v++) {
                cp_wait_all(); if (g_rsx_vtx_sync) g_rsx_vtx_sync();   /* nobody may still read the memory that is swapped now */
                if (r || v) for (u32 i = 0; i < ndf; i++) memcpy(vm_base + ((u64)df[i].pg << 12), v ? df[i].b : df[i].a, 4096);
                if (!wr_state_file(dir, 2 * p + v, 0)) return 4;
                if (!r && !v) { s_fifo_getoff = s_wr_end; vm_write32(GCM_CONTROL_GUEST_ADDR, s_wr_end); cellGcm_rsx_process_fifo(); }   /* set-ups only */
                { extern volatile int g_ps3_prof_hold; if (r) g_ps3_prof_hold = 0; }
                wr_walk();
                if (g_wr_frame_hook) g_wr_frame_hook(2 * p + v, r);
                rsx_d3d12_backend_pump_messages();
            }
            if (r == rounds / 4) { QueryPerformanceCounter(&w0); s_wr_t[0] = s_wr_t[1] = 0; s_wr_frames = 0; s_cpst_t_scan = s_cpst_t_rec = s_cpst_t_wait = s_cpst_t_wrep = 0;
                for (int i = 0; i < s_cp_nthr; i++) s_cp_thr[i]->t_dec = s_cp_thr[i]->t_sync = 0; s_cpst_frames = 0x80000000u; }
        }
        LARGE_INTEGER w1; QueryPerformanceCounter(&w1);
        const double ms = 1000.0 / (double)f.QuadPart / s_wr_frames; long long dec = 0, syn = 0;
        fprintf(stderr, "[WALK] pair %d: %.3f ms from frame to frame%c", p, (double)(w1.QuadPart - w0.QuadPart) * ms, 10);
        cp_wait_all(); for (int i = 0; i < s_cp_nthr; i++) { dec += s_cp_thr[i]->t_dec; syn += s_cp_thr[i]->t_sync; }
        fprintf(stderr, "[WALK] pair %d, %u frames: walk %.3f ms (%.2f Mcycles) | scan %.3f record %.3f catch-up %.3f waits %.3f | helpers: decode %.3f sync %.3f%c",
                p, s_wr_frames, s_wr_t[0] * ms, s_wr_t[1] / 1e6 / s_wr_frames, s_cpst_t_scan * ms, s_cpst_t_rec * ms, s_cpst_t_wrep * ms, s_cpst_t_wait * ms, dec * ms, syn * ms, 10);
        { extern volatile unsigned long long g_vcw_busy_tsc __attribute__((weak)); if (&g_vcw_busy_tsc) { fprintf(stderr, "[WALK] cache thread busy %.2f Mcycles a frame%c", g_vcw_busy_tsc / 1e6 / (2.0 * rounds), 10); g_vcw_busy_tsc = 0; } }
        { extern void rsx_wf_report(void); rsx_wf_report(); }
        for (u32 i = 0; i < ndf; i++) { free(df[i].a); free(df[i].b); } free(df); free(listed);
    }
    { extern void rsx_wfo_report(void); rsx_wfo_report(); }
    fprintf(stderr, "[WALK] DONE%c", 10); fflush(NULL);
#ifdef PORT_PGO_GEN
    { extern int __llvm_profile_write_file(void); __llvm_profile_write_file(); }
#endif
    TerminateProcess(GetCurrentProcess(), 0);
    return 1;
}

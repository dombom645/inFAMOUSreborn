/* local, test tool: BENCH_SHOT=<request file>; a file <request file>.seq holding a number N asks for the next N presented
 * frames in a row, kept in memory while the game runs on at full speed, then written to <request file>.seq.raw:
 * "SEQ1", N, width, height, then per frame: time in us (8 bytes), camera valid (4), camera matrix (16 floats); then the
 * frames, RGBA8, rows packed. Included by rsx_d3d12_backend.c. */
#define SEQ_MAX 64
static struct { ID3D12CommandAllocator* al[SEQ_MAX]; ID3D12GraphicsCommandList* cl[SEQ_MAX]; ID3D12Resource* rb[SEQ_MAX];
                long long t[SEQ_MAX]; int cv[SEQ_MAX]; float cam[SEQ_MAX][16]; int n, i, on; u32 w, h; } s_seq;
static void seq_begin(int n, u32 w, u32 h)
{
    ID3D12Device* const D = s_d3d.device; if (n > SEQ_MAX) n = SEQ_MAX; if (n < 1) return;
    for (int k = 0; k < n; k++) if (!s_seq.rb[k]) {
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = {0}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = (u64)((w * 4 + 255) & ~255u) * h;
        rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(D->lpVtbl->CreateCommittedResource(D, &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&s_seq.rb[k]))
            || FAILED(D->lpVtbl->CreateCommandAllocator(D, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**)&s_seq.al[k]))
            || FAILED(D->lpVtbl->CreateCommandList(D, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, s_seq.al[k], NULL, &IID_ID3D12GraphicsCommandList, (void**)&s_seq.cl[k]))) {
            fprintf(stderr, "[SEQ] no memory for frame %d%c", k, 10); s_seq.rb[k] = NULL; return; }
        s_seq.cl[k]->lpVtbl->Close(s_seq.cl[k]);
    }
    s_seq.w = w; s_seq.h = h; s_seq.n = n; s_seq.i = 0; s_seq.on = 1;
}
static void seq_frame(ID3D12Resource* bb)   /* in PRESENT state */
{
    const int k = s_seq.i++; const u32 pitch = (s_seq.w * 4 + 255) & ~255u; ID3D12GraphicsCommandList* const cl = s_seq.cl[k];
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); s_seq.t[k] = (long long)((double)q.QuadPart * 1e6 / (double)f.QuadPart);
#ifdef PS3RECOMP_DLSS
    s_seq.cv[k] = rsx_dlss_exec_cam(s_seq.cam[k]);
#endif
    s_seq.al[k]->lpVtbl->Reset(s_seq.al[k]); cl->lpVtbl->Reset(cl, s_seq.al[k], NULL);
    D3D12_RESOURCE_BARRIER b = {0}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = bb; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE; cl->lpVtbl->ResourceBarrier(cl, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION d = {0}, s = {0};
    d.pResource = s_seq.rb[k]; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.PlacedFootprint.Footprint.Width = s_seq.w; d.PlacedFootprint.Footprint.Height = s_seq.h; d.PlacedFootprint.Footprint.Depth = 1; d.PlacedFootprint.Footprint.RowPitch = pitch;
    s.pResource = bb; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    cl->lpVtbl->CopyTextureRegion(cl, &d, 0, 0, 0, &s, NULL);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT; cl->lpVtbl->ResourceBarrier(cl, 1, &b);
    cl->lpVtbl->Close(cl);
    ID3D12CommandList* l = (ID3D12CommandList*)cl; s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, &l);
}
static void seq_write(const char* path)
{
    s_seq.on = 0; wait_for_gpu();
    FILE* f = fopen(path, "wb"); if (!f) return;
    const u32 hd[4] = { 0x31514553u, (u32)s_seq.n, s_seq.w, s_seq.h }; fwrite(hd, 4, 4, f);
    for (int k = 0; k < s_seq.n; k++) { fwrite(&s_seq.t[k], 8, 1, f); fwrite(&s_seq.cv[k], 4, 1, f); fwrite(s_seq.cam[k], 4, 16, f); }
    const u32 pitch = (s_seq.w * 4 + 255) & ~255u;
    for (int k = 0; k < s_seq.n; k++) {
        u8* p = NULL; if (FAILED(s_seq.rb[k]->lpVtbl->Map(s_seq.rb[k], 0, NULL, (void**)&p)) || !p) break;
        for (u32 y = 0; y < s_seq.h; y++) fwrite(p + (size_t)pitch * y, 4, s_seq.w, f);
        s_seq.rb[k]->lpVtbl->Unmap(s_seq.rb[k], 0, NULL);
    }
    fclose(f); fprintf(stderr, "[SEQ] %d frames -> %s%c", s_seq.n, path, 10);
}
static __declspec(noinline) void seq_tick(ID3D12Resource* bb, const char* req, u32 w, u32 h)
{
    if (s_seq.on) { if (s_seq.i < s_seq.n) { seq_frame(bb); return; }
        char o[440]; snprintf(o, sizeof o, "%s.seq.raw", req); seq_write(o); return; }
    static DWORD last; const DWORD now = GetTickCount(); if (now - last < 100) return; last = now;
    char q[440]; snprintf(q, sizeof q, "%s.seq", req);
    if (GetFileAttributesA(q) == INVALID_FILE_ATTRIBUTES) return;
    int n = 0; FILE* f = fopen(q, "rb"); if (f) { if (fscanf(f, "%d", &n) != 1) n = 0; fclose(f); }
    if (n > 0 && DeleteFileA(q)) seq_begin(n, w, h);
}

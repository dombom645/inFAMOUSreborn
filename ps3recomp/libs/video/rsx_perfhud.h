/* rsx_perfhud.h (part of rsx_d3d12_backend.c) -- what the detailed F1 counter (rsx_ui_overlay.c) shows of the GPU: the time of
 * each frame's command list by two timestamps, video memory, render and output size. Runs only while that counter is up. */
extern volatile int g_uiov_show_fps;                    /* rsx_ui_overlay.c: 0 off, 1 simple, 2 detailed */
volatile float g_hud_gpu_ms = 0.0f;                     /* mean of the last half second, 0 = not known (yet) */
volatile unsigned g_hud_vram_mb = 0, g_hud_vram_max = 0, g_hud_size[4];   /* render w, h, output w, h */
#define HQ_F 4                                          /* frames in flight at most 3: the oldest quarter is always done */
static ID3D12QueryHeap* s_hq_heap = NULL; static ID3D12Resource* s_hq_rb = NULL;
static int s_hq_st = 0; static u32 s_hq_i = 0, s_hq_have = 0; static double s_hq_ms = 0.0; static int s_hq_open = 0;

static int hud_gpu_make(void)
{
    UINT64 fq = 0; s_hq_st = -1;
    if (FAILED(s_d3d.cmd_queue->lpVtbl->GetTimestampFrequency(s_d3d.cmd_queue, &fq)) || !fq) return 0;
    D3D12_QUERY_HEAP_DESC qd; memset(&qd, 0, sizeof qd); qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = 2 * HQ_F;
    if (FAILED(s_d3d.device->lpVtbl->CreateQueryHeap(s_d3d.device, &qd, &IID_ID3D12QueryHeap, (void**)&s_hq_heap)) || !s_hq_heap) return 0;
    D3D12_HEAP_PROPERTIES hp; memset(&hp, 0, sizeof hp); hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bd; memset(&bd, 0, sizeof bd);
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = 2 * HQ_F * 8; bd.Height = 1; bd.DepthOrArraySize = 1;
    bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&s_hq_rb)) || !s_hq_rb) return 0;
    s_hq_ms = 1000.0 / (double)fq; s_hq_st = 1;
    return 1;
}
/* start of a frame's command list (render thread) */
static __declspec(noinline) void hud_gpu_begin(void)
{
    s_hq_open = 0;
    if (g_uiov_show_fps != 2) { s_hq_have = 0; g_hud_gpu_ms = 0.0f; return; }
    if (s_hq_st < 0 || (!s_hq_st && !hud_gpu_make())) return;
    static double sum = 0.0; static u32 n = 0; static ULONGLONG t0 = 0; const ULONGLONG now = GetTickCount64();
    if (!s_hq_have) { sum = 0.0; n = 0; }
    if (s_hq_have >= HQ_F) {   /* this quarter is from four frames ago */
        const D3D12_RANGE rr = { (SIZE_T)s_hq_i * 16, (SIZE_T)s_hq_i * 16 + 16 }, wr = { 0, 0 }; void* m = NULL;
        if (SUCCEEDED(s_hq_rb->lpVtbl->Map(s_hq_rb, 0, &rr, &m)) && m) {
            const u64* t = (const u64*)m + 2 * s_hq_i;
            if (t[1] > t[0]) { sum += (double)(t[1] - t[0]) * s_hq_ms; n++; }
            s_hq_rb->lpVtbl->Unmap(s_hq_rb, 0, &wr);
        }
    }
    if (now - t0 >= 500) {
        t0 = now;
        if (n) g_hud_gpu_ms = (float)(sum / n);
        sum = 0.0; n = 0;
        g_hud_size[0] = RBW; g_hud_size[1] = RBH; g_hud_size[2] = BBW; g_hud_size[3] = BBH;
        DXGI_QUERY_VIDEO_MEMORY_INFO li; memset(&li, 0, sizeof li);
        if (s_adapter3 && SUCCEEDED(s_adapter3->lpVtbl->QueryVideoMemoryInfo(s_adapter3, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &li))) {
            g_hud_vram_mb = (unsigned)(li.CurrentUsage >> 20); g_hud_vram_max = (unsigned)(li.Budget >> 20); }
    }
    s_d3d.cmd_list->lpVtbl->EndQuery(s_d3d.cmd_list, s_hq_heap, D3D12_QUERY_TYPE_TIMESTAMP, 2 * s_hq_i);
    s_hq_open = 1;
}
static __declspec(noinline) void hud_gpu_end(void)   /* before Close */
{
    if (!s_hq_open) return;
    s_hq_open = 0;
    s_d3d.cmd_list->lpVtbl->EndQuery(s_d3d.cmd_list, s_hq_heap, D3D12_QUERY_TYPE_TIMESTAMP, 2 * s_hq_i + 1);
    s_d3d.cmd_list->lpVtbl->ResolveQueryData(s_d3d.cmd_list, s_hq_heap, D3D12_QUERY_TYPE_TIMESTAMP, 2 * s_hq_i, 2, s_hq_rb, (UINT64)s_hq_i * 16);
    s_hq_i = (s_hq_i + 1) % HQ_F; if (s_hq_have < HQ_F) s_hq_have++;
}

/* CPU / RAM / iGPU / dGPU / NPU 使用率
 *
 * 數值來自 Windows 效能計數器（PDH），算法比照工作管理員：
 *   RAM      GlobalMemoryStatusEx，已使用 = 總量 - 可用
 *   CPU      % Processor Utility
 *   GPU/NPU  同一引擎加總所有程序，再取最忙的引擎
 * 裝置種類由 DXCore 判斷，以 LUID 對應到計數器。
 * DXCore 需要 Windows 10 2004 以上，較舊的系統只提供 CPU 和 RAM。 */
#define COBJMACROS
#include "common.h"
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <stdlib.h>
#include <wchar.h>

#define SAMPLE_MS   1000
#define MAX_PHYS    4
#define MAX_ENGINES 64
#define LIST_COUNT  4

/* ---- DXCore：MinGW 沒有 dxcore.h，只宣告用到的部分，順序須與 SDK 的 vtable 相同 ---- */

static const GUID IID_Factory = { 0x78ee5945, 0xc36e, 0x4b13, { 0xa6, 0x69, 0x00, 0x5d, 0xd1, 0x1c, 0x0f, 0x06 } };
static const GUID IID_List    = { 0x526c7776, 0x40e9, 0x459b, { 0xb7, 0x11, 0xf3, 0x2a, 0xd7, 0x6d, 0xfc, 0x28 } };
static const GUID IID_Adapter = { 0xf0db4c7f, 0xfe5a, 0x42a2, { 0xbd, 0x62, 0xf2, 0xa6, 0xcf, 0x6f, 0xc8, 0x3e } };

static const GUID ATTR_GRAPHICS = { 0x8c47866b, 0x7583, 0x450d, { 0xf0, 0xf0, 0x6b, 0xad, 0xa8, 0x95, 0xaf, 0x4b } };
static const GUID ATTR_GFX12    = { 0x0c9ece4d, 0x2f6e, 0x4f01, { 0x8c, 0x96, 0xe8, 0x9e, 0x33, 0x1b, 0x47, 0xb1 } };
static const GUID ATTR_COMPUTE  = { 0x248e2800, 0xa793, 0x4724, { 0xab, 0xaa, 0x23, 0xa6, 0xde, 0x1b, 0xe0, 0x90 } };
static const GUID ATTR_ML       = { 0xb71b0d41, 0x1088, 0x422f, { 0xa2, 0x7c, 0x02, 0x50, 0xb7, 0xd3, 0xa9, 0x88 } };
static const GUID ATTR_HW_GPU   = { 0xb69eb219, 0x3ded, 0x4464, { 0x97, 0x9f, 0xa0, 0x0b, 0xd4, 0x68, 0x70, 0x06 } };
static const GUID ATTR_HW_NPU   = { 0xd46140c4, 0xadd7, 0x451b, { 0x9e, 0x56, 0x06, 0xfe, 0x8c, 0x3b, 0x58, 0xed } };

enum { PROP_LUID = 0, PROP_DESCRIPTION = 2, PROP_IS_HARDWARE = 11, PROP_IS_INTEGRATED = 12 };

typedef unsigned char CxxBool;  /* C++ bool，1 byte */

#define IUNKNOWN_SLOTS void *QueryInterface; void *AddRef; ULONG (STDMETHODCALLTYPE *Release)(void *)

typedef struct Adapter { const struct AdapterVtbl {
    IUNKNOWN_SLOTS;
    CxxBool (STDMETHODCALLTYPE *IsValid)(struct Adapter *);
    CxxBool (STDMETHODCALLTYPE *IsAttributeSupported)(struct Adapter *, const GUID *);
    CxxBool (STDMETHODCALLTYPE *IsPropertySupported)(struct Adapter *, UINT32);
    HRESULT (STDMETHODCALLTYPE *GetProperty)(struct Adapter *, UINT32, size_t, void *);
} *v; } Adapter;

typedef struct AdapterList { const struct AdapterListVtbl {
    IUNKNOWN_SLOTS;
    HRESULT (STDMETHODCALLTYPE *GetAdapter)(struct AdapterList *, UINT32, const GUID *, void **);
    UINT32  (STDMETHODCALLTYPE *GetAdapterCount)(struct AdapterList *);
    CxxBool (STDMETHODCALLTYPE *IsStale)(struct AdapterList *);
} *v; } AdapterList;

typedef struct Factory { const struct FactoryVtbl {
    IUNKNOWN_SLOTS;
    HRESULT (STDMETHODCALLTYPE *CreateAdapterList)(struct Factory *, UINT32, const GUID *, const GUID *, void **);
    HRESULT (STDMETHODCALLTYPE *GetAdapterByLuid)(struct Factory *, const LUID *, const GUID *, void **);
} *v; } Factory;

typedef HRESULT (WINAPI *CreateFactoryFn)(const GUID *, void **);

/* ---- 取樣器 ---- */

typedef struct {
    PDH_HQUERY   query;
    PDH_HCOUNTER cpu, gpu;
    wchar_t      cpu_name[USAGE_NAME_LEN];
    HMODULE      dxcore;
    Factory     *factory;
    AdapterList *lists[LIST_COUNT];
    UsageDevice  devices[USAGE_MAX_DEVICES];
    LUID         luids[USAGE_MAX_DEVICES];
    int          count;
    void        *buf;
    DWORD        buf_size;
} Sampler;

static int find_luid(const Sampler *s, LUID id)
{
    int i;
    for (i = 0; i < s->count; i++)
        if (s->luids[i].LowPart == id.LowPart && s->luids[i].HighPart == id.HighPart)
            return i;
    return -1;
}

static BOOL bool_prop(Adapter *a, UINT32 prop)
{
    CxxBool value = 0;
    return a->v->IsPropertySupported(a, prop) &&
           SUCCEEDED(a->v->GetProperty(a, prop, sizeof value, &value)) && value;
}

/* graphics：DXGI 有列出這個裝置 */
static void add_adapter(Sampler *s, Adapter *a, BOOL graphics)
{
    char name[256] = "";
    LUID id;
    UsageDevice *d;

    if (s->count >= USAGE_MAX_DEVICES || !bool_prop(a, PROP_IS_HARDWARE) ||
        FAILED(a->v->GetProperty(a, PROP_LUID, sizeof id, &id)) || find_luid(s, id) >= 0)
        return;

    d = &s->devices[s->count];
    ZeroMemory(d, sizeof *d);
    /* 較舊的系統沒有硬體種類屬性：只能運算、不能繪圖的就視為 NPU。
     * 有些 GPU 驅動程式不會回報繪圖屬性，所以也要看 DXGI。 */
    if (a->v->IsAttributeSupported(a, &ATTR_HW_NPU) ||
        (!graphics && !a->v->IsAttributeSupported(a, &ATTR_HW_GPU) &&
         !a->v->IsAttributeSupported(a, &ATTR_GRAPHICS) &&
         !a->v->IsAttributeSupported(a, &ATTR_GFX12)))
        d->kind = DEVICE_NPU;
    else
        d->kind = bool_prop(a, PROP_IS_INTEGRATED) ? DEVICE_IGPU : DEVICE_DGPU;

    a->v->GetProperty(a, PROP_DESCRIPTION, sizeof name - 1, name);
    if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, d->name, USAGE_NAME_LEN))
        d->name[USAGE_NAME_LEN - 1] = L'\0';
    s->luids[s->count++] = id;
}

static void release_lists(Sampler *s)
{
    int i;
    for (i = 0; i < LIST_COUNT; i++) {
        if (s->lists[i])
            s->lists[i]->v->Release(s->lists[i]);
        s->lists[i] = NULL;
    }
}

/* DXGI 只列出能繪圖的裝置，不含 NPU */
static void add_dxgi_adapters(Sampler *s)
{
    IDXGIFactory1 *dxgi;
    IDXGIAdapter1 *g;
    UINT i;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&dxgi)))
        return;
    for (i = 0; IDXGIFactory1_EnumAdapters1(dxgi, i, &g) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 desc;
        Adapter *a;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(g, &desc)) &&
            SUCCEEDED(s->factory->v->GetAdapterByLuid(s->factory, &desc.AdapterLuid, &IID_Adapter,
                                                      (void **)&a))) {
            add_adapter(s, a, TRUE);
            a->v->Release(a);
        }
        IDXGIAdapter1_Release(g);
    }
    IDXGIFactory1_Release(dxgi);
}

static void enumerate(Sampler *s)
{
    const GUID *attrs[LIST_COUNT] = { &ATTR_GRAPHICS, &ATTR_COMPUTE, &ATTR_ML, &ATTR_HW_NPU };
    int i;
    release_lists(s);
    s->count = 0;
    add_dxgi_adapters(s);
    for (i = 0; i < LIST_COUNT; i++) {
        AdapterList *list = NULL;
        UINT32 k, n;
        /* 系統不認得的屬性會失敗或傳回空清單，略過即可 */
        if (FAILED(s->factory->v->CreateAdapterList(s->factory, 1, attrs[i], &IID_List, (void **)&list)))
            continue;
        s->lists[i] = list;
        n = list->v->GetAdapterCount(list);
        for (k = 0; k < n; k++) {
            Adapter *a;
            if (SUCCEEDED(list->v->GetAdapter(list, k, &IID_Adapter, (void **)&a))) {
                add_adapter(s, a, FALSE);
                a->v->Release(a);
            }
        }
    }
}

/* 驅動程式更新或插拔外接顯卡後，LUID 會改變 */
static BOOL lists_stale(const Sampler *s)
{
    int i;
    for (i = 0; i < LIST_COUNT; i++)
        if (s->lists[i] && s->lists[i]->v->IsStale(s->lists[i]))
            return TRUE;
    return FALSE;
}

static void sampler_close(Sampler *s)
{
    release_lists(s);
    if (s->factory) s->factory->v->Release(s->factory);
    if (s->dxcore) FreeLibrary(s->dxcore);
    if (s->query) PdhCloseQuery(s->query);
    free(s->buf);
    ZeroMemory(s, sizeof *s);
}

static void read_cpu_name(wchar_t *name)
{
    DWORD size = USAGE_NAME_LEN * sizeof *name;
    size_t n;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, NULL, name, &size) != ERROR_SUCCESS)
        name[0] = L'\0';
    /* 有些 CPU 的名稱後面會補空白 */
    for (n = wcslen(name); n > 0 && name[n - 1] == L' '; n--)
        name[n - 1] = L'\0';
}

static BOOL sampler_open(Sampler *s)
{
    ZeroMemory(s, sizeof *s);
    read_cpu_name(s->cpu_name);
    if (PdhOpenQueryW(NULL, 0, &s->query) != ERROR_SUCCESS) {
        s->query = NULL;
        return FALSE;
    }
    if (PdhAddEnglishCounterW(s->query, L"\\Processor Information(_Total)\\% Processor Utility",
                              0, &s->cpu) != ERROR_SUCCESS)
        s->cpu = NULL;

    s->dxcore = LoadLibraryExW(L"dxcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (s->dxcore) {
        CreateFactoryFn create = (CreateFactoryFn)(void *)GetProcAddress(s->dxcore, "DXCoreCreateAdapterFactory");
        if (create == NULL || FAILED(create(&IID_Factory, (void **)&s->factory)))
            s->factory = NULL;
    }
    if (s->factory) {
        enumerate(s);
        if (PdhAddEnglishCounterW(s->query, L"\\GPU Engine(*)\\Utilization Percentage",
                                  0, &s->gpu) != ERROR_SUCCESS)
            s->gpu = NULL;
    }
    /* 使用率是兩次取樣之間的差，這裡先取第一次 */
    PdhCollectQueryData(s->query);
    return TRUE;
}

static BOOL is_valid(DWORD status)
{
    return status == PDH_CSTATUS_VALID_DATA || status == PDH_CSTATUS_NEW_DATA;
}

static double clamp100(double v)
{
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static PDH_FMT_COUNTERVALUE_ITEM_W *read_gpu_items(Sampler *s, DWORD *count)
{
    int attempt;
    for (attempt = 0; attempt < 3; attempt++) {
        DWORD size = s->buf_size;
        PDH_STATUS r = PdhGetFormattedCounterArrayW(s->gpu, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
                                                    &size, count, s->buf);
        void *p;
        if (r == ERROR_SUCCESS)
            return s->buf;
        if (r != (PDH_STATUS)PDH_MORE_DATA)
            return NULL;
        size += size / 4;       /* 預留空間，程序數量隨時會變 */
        p = realloc(s->buf, size);
        if (p == NULL)
            return NULL;
        s->buf = p;
        s->buf_size = size;
    }
    return NULL;
}

static void read_ram(Usage *u)
{
    MEMORYSTATUSEX m;
    ULONGLONG used;
    m.dwLength = sizeof m;
    if (!GlobalMemoryStatusEx(&m) || m.ullTotalPhys == 0)
        return;
    used = m.ullTotalPhys - m.ullAvailPhys;
    u->ram_ok = TRUE;
    u->ram = 100.0 * (double)used / (double)m.ullTotalPhys;
    u->ram_used_mb = used >> 20;
    u->ram_total_mb = m.ullTotalPhys >> 20;
}

static void sampler_read(Sampler *s, Usage *u)
{
    static double load[USAGE_MAX_DEVICES][MAX_PHYS][MAX_ENGINES]; /* 只有一個執行緒會取樣 */
    PDH_FMT_COUNTERVALUE value;
    PDH_FMT_COUNTERVALUE_ITEM_W *items = NULL;
    DWORD n = 0, i;
    int d, p, e;

    ZeroMemory(u, sizeof *u);
    CopyMemory(u->cpu_name, s->cpu_name, sizeof u->cpu_name);
    read_ram(u);
    if (s->factory && lists_stale(s))
        enumerate(s);
    if (PdhCollectQueryData(s->query) != ERROR_SUCCESS)
        return;

    if (s->cpu && PdhGetFormattedCounterValue(s->cpu, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, NULL,
                                              &value) == ERROR_SUCCESS && is_valid(value.CStatus)) {
        u->cpu_ok = TRUE;
        u->cpu = clamp100(value.doubleValue);
    }

    if (s->gpu)
        items = read_gpu_items(s, &n);
    u->devices_ok = items != NULL;
    u->count = s->count;
    CopyMemory(u->devices, s->devices, sizeof u->devices);
    if (items == NULL)
        return;

    ZeroMemory(load, sizeof load);
    for (i = 0; i < n; i++) {
        /* pid_1234_luid_0x00000000_0x0000ED74_phys_0_eng_0_engtype_3D */
        const wchar_t *name = wcsstr(items[i].szName, L"luid_");
        unsigned hi, lo, phys, eng;
        LUID id;
        if (name == NULL || !is_valid(items[i].FmtValue.CStatus) ||
            swscanf(name, L"luid_%x_%x_phys_%u_eng_%u", &hi, &lo, &phys, &eng) != 4 ||
            phys >= MAX_PHYS || eng >= MAX_ENGINES)
            continue;
        id.HighPart = (LONG)hi;
        id.LowPart = lo;
        d = find_luid(s, id);
        if (d < 0)
            continue;
        u->devices[d].ok = TRUE;
        load[d][phys][eng] += items[i].FmtValue.doubleValue;
    }
    for (d = 0; d < u->count; d++)
        for (p = 0; p < MAX_PHYS; p++)
            for (e = 0; e < MAX_ENGINES; e++)
                if (clamp100(load[d][p][e]) > u->devices[d].percent)
                    u->devices[d].percent = clamp100(load[d][p][e]);
}

/* ---- 對外介面 ---- */

static CRITICAL_SECTION g_lock;
static Usage  g_latest;
static HANDLE g_quit, g_thread;

static DWORD WINAPI sampler_thread(void *arg)
{
    Sampler s;
    BOOL warned = FALSE;
    (void)arg;
    if (!sampler_open(&s)) {
        log_msg(L"無法使用效能計數器，沒有使用率資料");
        return 0;
    }
    while (WaitForSingleObject(g_quit, SAMPLE_MS) == WAIT_TIMEOUT) {
        Usage u;
        sampler_read(&s, &u);
        if ((!u.cpu_ok || !u.devices_ok) && !warned) {
            log_msg(L"部分使用率無法取得（CPU：%ls，GPU/NPU：%ls）",
                    u.cpu_ok ? L"正常" : L"失敗", u.devices_ok ? L"正常" : L"失敗");
            warned = TRUE;
        }
        EnterCriticalSection(&g_lock);
        g_latest = u;
        LeaveCriticalSection(&g_lock);
    }
    sampler_close(&s);
    return 0;
}

void usage_start(void)
{
    InitializeCriticalSection(&g_lock);
    g_quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (g_quit)
        g_thread = CreateThread(NULL, 0, sampler_thread, NULL, 0, NULL);
    if (g_thread == NULL)
        log_msg(L"無法啟動使用率取樣，錯誤 %lu", GetLastError());
}

void usage_stop(void)
{
    if (g_thread == NULL)
        return;
    SetEvent(g_quit);
    /* 計數器卡住時不拖延服務停止，程序結束時會一併回收 */
    WaitForSingleObject(g_thread, 3000);
    CloseHandle(g_thread);
    g_thread = NULL;
}

void usage_latest(Usage *u)
{
    ZeroMemory(u, sizeof *u);
    if (g_thread == NULL)
        return;
    EnterCriticalSection(&g_lock);
    *u = g_latest;
    LeaveCriticalSection(&g_lock);
}

const wchar_t *device_kind_name(DeviceKind kind)
{
    return kind == DEVICE_IGPU ? L"iGPU" : kind == DEVICE_DGPU ? L"dGPU" : L"NPU";
}

void usage_ram_text(const Usage *u, wchar_t *buf, size_t cch)
{
    buf[0] = L'\0';
    if (u->ram_ok)
        _snwprintf(buf, cch - 1, L"%.1f / %.1f GB", u->ram_used_mb / 1024.0, u->ram_total_mb / 1024.0);
    buf[cch - 1] = L'\0';
}

void usage_print(const Usage *u)
{
    wchar_t ram[64];
    int kind, i;
    if (u->cpu_ok)
        out(L"  %-4ls  %5.1f%%  %ls\n", L"CPU", u->cpu, u->cpu_name);
    else
        out(L"  %-4ls  無資料  %ls\n", L"CPU", u->cpu_name);
    usage_ram_text(u, ram, 64);
    if (u->ram_ok)
        out(L"  %-4ls  %5.1f%%  %ls\n", L"RAM", u->ram, ram);
    else
        out(L"  %-4ls  無資料\n", L"RAM");
    if (!u->devices_ok) {
        out(L"  GPU / NPU   無資料（需要 Windows 10 2004 以上）\n");
        return;
    }
    for (kind = DEVICE_IGPU; kind <= DEVICE_NPU; kind++) {
        BOOL found = FALSE;
        for (i = 0; i < u->count; i++) {
            const UsageDevice *d = &u->devices[i];
            if ((int)d->kind != kind)
                continue;
            found = TRUE;
            if (d->ok)
                out(L"  %-4ls  %5.1f%%  %ls\n", device_kind_name(d->kind), d->percent, d->name);
            else
                out(L"  %-4ls  無資料（可能閒置）  %ls\n", device_kind_name(d->kind), d->name);
        }
        if (!found)
            out(L"  %-4ls  未偵測到\n", device_kind_name((DeviceKind)kind));
    }
}

int usage_command(void)
{
    Sampler s;
    Usage u;
    if (!sampler_open(&s)) {
        out(L"無法使用 Windows 效能計數器。\n");
        return EXIT_FAILED;
    }
    Sleep(SAMPLE_MS);
    sampler_read(&s, &u);
    sampler_close(&s);
    usage_print(&u);
    return u.cpu_ok ? EXIT_OK : EXIT_FAILED;
}

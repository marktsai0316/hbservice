/* 睡眠與喚醒紀錄
 * Windows 通知服務時不會說明是 S3 還是 S4，所以喚醒後從系統事件紀錄讀取：
 * Kernel-Power 事件 42（進入睡眠）的 TargetState 與 EffectiveState。 */
#include "common.h"
#include <winevt.h>

#define FILETIME_SEC 10000000ULL
#define TOLERANCE    (5 * FILETIME_SEC)
#define QUERY_TRIES  10
#define QUERY_WAIT   500

/* SYSTEM_POWER_STATE 的值 */
enum { STATE_S1 = 2, STATE_S2 = 3, STATE_S3 = 4, STATE_HIBERNATE = 5, STATE_SHUTDOWN = 6 };

static ULONGLONG g_suspended_at;    /* 只有控制處理常式會存取 */

static const wchar_t *sleep_kind(DWORD target, DWORD effective)
{
    if (target == STATE_SHUTDOWN && effective == STATE_HIBERNATE)
        return L"快速啟動";         /* 使用者按關機，系統核心休眠 */
    switch (effective) {
    case STATE_S1: return L"S1 睡眠";
    case STATE_S2: return L"S2 睡眠";
    case STATE_S3: return L"S3 睡眠";
    case STATE_HIBERNATE: return L"S4 休眠";
    }
    return NULL;
}

/* 讀取最近一次進入睡眠的事件；比 since 舊代表這次的事件還沒寫入 */
static BOOL read_sleep_event(ULONGLONG since, DWORD *target, DWORD *effective)
{
    static const wchar_t *paths[] = {
        L"Event/System/TimeCreated/@SystemTime",
        L"Event/EventData/Data[@Name='TargetState']",
        L"Event/EventData/Data[@Name='EffectiveState']",
    };
    union { EVT_VARIANT v[3]; BYTE raw[1024]; } buf;
    EVT_HANDLE query, context, event = NULL;
    DWORD n = 0, used, count;
    BOOL ok = FALSE;

    query = EvtQuery(NULL, L"System",
                     L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=42]]",
                     EvtQueryChannelPath | EvtQueryReverseDirection);
    context = EvtCreateRenderContext(3, paths, EvtRenderContextValues);
    if (query && context && EvtNext(query, 1, &event, 1000, 0, &n) && n == 1 &&
        EvtRender(context, event, EvtRenderEventValues, sizeof buf, &buf, &used, &count) &&
        count == 3 && buf.v[0].Type == EvtVarTypeFileTime &&
        buf.v[1].Type == EvtVarTypeUInt32 && buf.v[2].Type == EvtVarTypeUInt32 &&
        buf.v[0].FileTimeVal + TOLERANCE >= since) {
        *target = buf.v[1].UInt32Val;
        *effective = buf.v[2].UInt32Val;
        ok = TRUE;
    }
    if (event) EvtClose(event);
    if (context) EvtClose(context);
    if (query) EvtClose(query);
    return ok;
}

static DWORD WINAPI resume_thread(void *arg)
{
    ULONGLONG since = *(ULONGLONG *)arg;
    const wchar_t *kind = NULL;
    DWORD target, effective;
    int i;

    HeapFree(GetProcessHeap(), 0, arg);
    for (i = 0; i < QUERY_TRIES; i++) {
        if (read_sleep_event(since, &target, &effective)) {
            kind = sleep_kind(target, effective);
            break;
        }
        Sleep(QUERY_WAIT);
    }
    if (kind)
        log_msg(L"系統喚醒（%ls）", kind);
    else
        log_msg(L"系統喚醒（無法判斷類型）");
    return 0;
}

void power_suspend(void)
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    g_suspended_at = (ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime;
    log_msg(L"系統進入睡眠");
}

/* 控制處理常式必須很快返回，查詢放在另一個執行緒 */
void power_resume(void)
{
    ULONGLONG *since = g_suspended_at ? HeapAlloc(GetProcessHeap(), 0, sizeof *since) : NULL;
    HANDLE thread = NULL;
    if (since) {
        *since = g_suspended_at;
        thread = CreateThread(NULL, 0, resume_thread, since, 0, NULL);
        if (thread == NULL)
            HeapFree(GetProcessHeap(), 0, since);
    }
    g_suspended_at = 0;
    if (thread)
        CloseHandle(thread);
    else
        log_msg(L"系統喚醒（無法判斷類型）");
}

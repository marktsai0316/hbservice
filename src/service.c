/* heartbeat 主迴圈、服務進入點與 console 模式 */
#include "common.h"
#include <wchar.h>

static HANDLE g_stop;
static SERVICE_STATUS_HANDLE g_status_handle;

static HANDLE create_heartbeat_timer(DWORD interval_ms)
{
    LARGE_INTEGER due;
    HANDLE timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    due.QuadPart = -(LONGLONG)interval_ms * 10000;
    if (timer && !SetWaitableTimer(timer, &due, (LONG)interval_ms, NULL, NULL, FALSE)) {
        DWORD err = GetLastError();
        CloseHandle(timer);
        SetLastError(err);
        timer = NULL;
    }
    return timer;
}

static void report(DWORD state, DWORD exit_code)
{
    static DWORD checkpoint;
    SERVICE_STATUS s;
    ZeroMemory(&s, sizeof s);
    s.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s.dwCurrentState = state;
    s.dwWin32ExitCode = exit_code;
    if (state == SERVICE_RUNNING)
        s.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN |
                               SERVICE_ACCEPT_SESSIONCHANGE | SERVICE_ACCEPT_POWEREVENT;
    if (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING) {
        s.dwCheckPoint = ++checkpoint;
        s.dwWaitHint = 5000;
    }
    SetServiceStatus(g_status_handle, &s);
}

static void log_session_event(DWORD type, const WTSSESSION_NOTIFICATION *n)
{
    static const struct { DWORD type; const wchar_t *text; } EVENTS[] = {
        { WTS_SESSION_LOGON,      L"使用者登入" },
        { WTS_SESSION_LOGOFF,     L"使用者登出" },
        { WTS_SESSION_LOCK,       L"鎖定螢幕" },
        { WTS_SESSION_UNLOCK,     L"解除鎖定" },
        { WTS_CONSOLE_CONNECT,    L"切換到本機畫面" },
        { WTS_CONSOLE_DISCONNECT, L"離開本機畫面" },
        { WTS_REMOTE_CONNECT,     L"遠端桌面連線" },
        { WTS_REMOTE_DISCONNECT,  L"遠端桌面中斷" },
    };
    size_t i;
    for (i = 0; n && i < sizeof EVENTS / sizeof EVENTS[0]; i++)
        if (EVENTS[i].type == type)
            log_msg(L"%ls（session %lu）", EVENTS[i].text, n->dwSessionId);
}

static DWORD WINAPI control_handler(DWORD control, DWORD type, void *data, void *context)
{
    (void)context;
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        report(SERVICE_STOP_PENDING, NO_ERROR);
        log_msg(control == SERVICE_CONTROL_STOP ? L"收到停止要求" : L"系統關機");
        SetEvent(g_stop);
        return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
        log_session_event(type, data);
        if (type == WTS_SESSION_UNLOCK && data)
            osd_unlock_show(((const WTSSESSION_NOTIFICATION *)data)->dwSessionId);
        return NO_ERROR;
    case SERVICE_CONTROL_POWEREVENT:
        if (type == PBT_APMSUSPEND)
            log_msg(L"系統進入睡眠");
        else if (type == PBT_APMRESUMEAUTOMATIC)    /* 每次喚醒都會收到 */
            log_msg(L"系統喚醒");
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/* 傳回目前的開關，和上次不同時寫入 log */
static BOOL read_switch(const wchar_t *section, BOOL *last)
{
    BOOL on = switch_is_on(section);
    if (on != *last)
        log_msg(L"%ls 已%ls", section, on ? L"開啟" : L"關閉");
    *last = on;
    return on;
}

static DWORD run_service(void)
{
    Config cfg;
    Helper beeper = { .label = L"發聲程式" }, osd = { .label = L"使用率 OSD" };
    wchar_t beeper_options[64], osd_options[32];
    HANDLE waits[2], timer;
    ULONGLONG count = 0;
    BOOL write_failed = FALSE, beep_on = TRUE, osd_on = TRUE;
    DWORD r, err = NO_ERROR;

    load_config(&cfg);
    _snwprintf(beeper_options, 64, L"%lu %lu %lu", cfg.beep_freq, cfg.beep_ms, cfg.interval_ms * 3 + 2000);
    _snwprintf(osd_options, 32, L"%lu", cfg.interval_ms * 3 + 2000);
    timer = create_heartbeat_timer(cfg.interval_ms);
    if (timer == NULL)
        return GetLastError();

    if (cfg.usage_enabled)
        usage_start();
    log_msg(L"服務啟動，版本 %ls，PID %lu，間隔 %lu ms", VERSION_TEXT, GetCurrentProcessId(), cfg.interval_ms);
    report(SERVICE_RUNNING, NO_ERROR);

    waits[0] = g_stop;      /* 排第一，停止要求優先處理 */
    waits[1] = timer;
    while ((r = WaitForMultipleObjects(2, waits, FALSE, INFINITE)) == WAIT_OBJECT_0 + 1) {
        Usage u;
        BOOL ok, on;
        usage_latest(&u);
        ok = write_heartbeat(++count, cfg.usage_enabled ? &u : NULL);
        if (!ok && !write_failed)
            log_msg(L"無法寫入 heartbeat 狀態檔，錯誤 %lu", GetLastError());
        write_failed = !ok;
        /* beep 與 osd 的開關不必重新啟動服務就會生效 */
        on = read_switch(L"beep", &beep_on);
        if (on)
            helper_tick(&beeper, L"beeper", beeper_options);
        else
            helper_stop(&beeper);
        on = read_switch(L"osd", &osd_on);
        if (on && cfg.usage_enabled)
            helper_tick(&osd, L"osd-usage", osd_options);
        else
            helper_stop(&osd);
    }
    if (r != WAIT_OBJECT_0)
        err = GetLastError();

    helper_stop(&beeper);
    helper_stop(&osd);
    usage_stop();
    CloseHandle(timer);
    log_msg(L"服務停止，共 %I64u 次 heartbeat，結束代碼 %lu", count, err);
    return err;
}

static void WINAPI service_main(DWORD argc, wchar_t **argv)
{
    DWORD err;
    (void)argc; (void)argv;
    g_status_handle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, control_handler, NULL);
    if (g_status_handle == NULL)
        return;
    report(SERVICE_START_PENDING, NO_ERROR);
    if (!prepare_data_dir())
        err = ERROR_ACCESS_DENIED;
    else
        err = run_service();
    report(SERVICE_STOPPED, err);
}

int service_main_entry(void)
{
    wchar_t name[] = SERVICE_NAME;
    SERVICE_TABLE_ENTRYW table[] = { { name, service_main }, { NULL, NULL } };

    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (g_stop == NULL)
        return EXIT_FAILED;
    if (!StartServiceCtrlDispatcherW(table)) {
        if (GetLastError() == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT)
            out(L"service 只能由 Windows 服務管理員執行。請改用 start 或 console。\n");
        return EXIT_FAILED;
    }
    return EXIT_OK;
}

/* ---- console 模式：在目前的命令列執行，不寫入 ProgramData ---- */

typedef struct {
    HANDLE beat;
    Config cfg;
} BeepThread;

static DWORD WINAPI beep_thread(void *arg)
{
    BeepThread *t = arg;
    beep_loop(t->beat, g_stop, t->cfg.beep_freq, t->cfg.beep_ms, INFINITE);
    return 0;
}

static BOOL WINAPI on_ctrl(DWORD type)
{
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT)
        return FALSE;
    SetEvent(g_stop);
    return TRUE;
}

int console_main(DWORD seconds)
{
    BeepThread bt;
    HANDLE waits[2], timer, thread = NULL;
    ULONGLONG count = 0, end = seconds ? GetTickCount64() + seconds * 1000ULL + 300 : 0;

    log_to_console(TRUE);
    load_config(&bt.cfg);
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    bt.beat = CreateEventW(NULL, FALSE, FALSE, NULL);
    timer = create_heartbeat_timer(bt.cfg.interval_ms);
    if (!g_stop || !bt.beat || !timer) {
        out_error(L"無法初始化", GetLastError());
        return EXIT_FAILED;
    }
    thread = CreateThread(NULL, 0, beep_thread, &bt, 0, NULL);
    if (bt.cfg.usage_enabled)
        usage_start();
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    out(L"console 模式，按 Ctrl+C 結束。\n");

    waits[0] = g_stop;
    waits[1] = timer;
    for (;;) {
        DWORD wait = INFINITE;
        if (end) {
            ULONGLONG now = GetTickCount64();
            wait = now >= end ? 0 : (DWORD)(end - now);
        }
        if (WaitForMultipleObjects(2, waits, FALSE, wait) != WAIT_OBJECT_0 + 1)
            break;
        log_msg(L"heartbeat #%I64u", ++count);
        if (switch_is_on(L"beep"))
            SetEvent(bt.beat);
        if (bt.cfg.usage_enabled && count > 1) { /* 第一次還沒有取樣結果 */
            Usage u;
            usage_latest(&u);
            usage_print(&u);
        }
    }

    usage_stop();
    SetEvent(g_stop);
    if (thread) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    CloseHandle(timer);
    CloseHandle(bt.beat);
    out(L"已結束，共 %I64u 次 heartbeat。\n", count);
    return EXIT_OK;
}

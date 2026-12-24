/* 服務管理：install / uninstall / start / stop / restart / status */
#include "common.h"
#include <wchar.h>

#define WAIT_LIMIT_MS 30000

static int fail(const wchar_t *what)
{
    DWORD err = GetLastError();
    if (err == ERROR_SERVICE_DOES_NOT_EXIST)
        out(L"服務 %ls 尚未安裝。\n", SERVICE_NAME);
    else if (err == ERROR_SERVICE_MARKED_FOR_DELETE)
        out(L"服務已標記為刪除。請關閉「服務」視窗後再試，或重新開機。\n");
    else
        out_error(what, err);
    return err == ERROR_ACCESS_DENIED ? EXIT_NEED_ADMIN : EXIT_FAILED;
}

static SC_HANDLE open_service(DWORD access)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), svc;
    DWORD err;
    if (scm == NULL)
        return NULL;
    svc = OpenServiceW(scm, SERVICE_NAME, access);
    err = GetLastError();
    CloseServiceHandle(scm);
    SetLastError(err);
    return svc;
}

static BOOL query(SC_HANDLE svc, SERVICE_STATUS_PROCESS *s)
{
    DWORD need;
    return QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (BYTE *)s, sizeof *s, &need);
}

/* 等到服務離開 pending 狀態並成為 want；失敗時設定 LastError */
static BOOL wait_state(SC_HANDLE svc, DWORD want)
{
    ULONGLONG end = GetTickCount64() + WAIT_LIMIT_MS;
    SERVICE_STATUS_PROCESS s;
    for (;;) {
        if (!query(svc, &s))
            return FALSE;
        if (s.dwCurrentState == want)
            return TRUE;
        if (want == SERVICE_RUNNING && s.dwCurrentState == SERVICE_STOPPED) {
            SetLastError(s.dwWin32ExitCode ? s.dwWin32ExitCode : ERROR_SERVICE_NOT_ACTIVE);
            return FALSE;
        }
        if (GetTickCount64() >= end) {
            SetLastError(ERROR_SERVICE_REQUEST_TIMEOUT);
            return FALSE;
        }
        Sleep(200);
    }
}

static BOOL stop_and_wait(SC_HANDLE svc)
{
    SERVICE_STATUS s;
    if (!ControlService(svc, SERVICE_CONTROL_STOP, &s)) {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_NOT_ACTIVE)
            return TRUE;
        /* 正在停止時會收到這個錯誤，繼續等待即可 */
        if (err != ERROR_SERVICE_CANNOT_ACCEPT_CTRL)
            return FALSE;
    }
    return wait_state(svc, SERVICE_STOPPED);
}

static BOOL is_remote_path(const wchar_t *exe)
{
    wchar_t root[4] = { exe[0], L':', L'\\', L'\0' };
    return exe[0] == L'\\' || GetDriveTypeW(root) == DRIVE_REMOTE;
}

static BOOL under_program_files(const wchar_t *exe)
{
    wchar_t pf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH);
    return n > 0 && n < MAX_PATH && _wcsnicmp(exe, pf, n) == 0 && exe[n] == L'\\';
}

int scm_install(void)
{
    wchar_t exe[PATH_LEN], cmd[PATH_LEN + 16];
    wchar_t desc[] = SERVICE_DESC;
    SERVICE_DESCRIPTIONW sd = { desc };
    SC_ACTION restart[3] = {
        { SC_ACTION_RESTART, 5000 }, { SC_ACTION_RESTART, 5000 }, { SC_ACTION_RESTART, 5000 }
    };
    SERVICE_FAILURE_ACTIONSW fa;
    SERVICE_FAILURE_ACTIONS_FLAG flag = { TRUE };
    SC_HANDLE scm, svc;
    int rc = EXIT_OK;

    if (!get_exe_path(exe, PATH_LEN))
        return fail(L"無法取得程式路徑");
    if (is_remote_path(exe)) {
        out(L"不能從網路磁碟安裝，請先把程式複製到本機磁碟。\n");
        return EXIT_FAILED;
    }
    _snwprintf(cmd, PATH_LEN + 15, L"\"%ls\" service", exe);
    cmd[PATH_LEN + 15] = L'\0';

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
    if (scm == NULL)
        return fail(L"無法連線到服務管理員");
    /* 帳號傳 NULL 代表 LocalSystem，WTSQueryUserToken 需要這個權限 */
    svc = CreateServiceW(scm, SERVICE_NAME, SERVICE_DISPLAY,
                         SERVICE_CHANGE_CONFIG | SERVICE_START, /* 重啟動作需要 START */
                         SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                         cmd, NULL, NULL, NULL, NULL, NULL);
    if (svc == NULL) {
        if (GetLastError() == ERROR_SERVICE_EXISTS) {
            out(L"服務 %ls 已經安裝。要重新安裝請先執行 uninstall。\n", SERVICE_NAME);
            rc = EXIT_FAILED;
        } else {
            rc = fail(L"無法建立服務");
        }
        CloseServiceHandle(scm);
        return rc;
    }

    ZeroMemory(&fa, sizeof fa);
    fa.dwResetPeriod = 86400;
    fa.cActions = 3;
    fa.lpsaActions = restart;
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &sd) ||
        !ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &fa) ||
        !ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &flag))
        out_error(L"服務已安裝，但無法設定說明或自動重啟", GetLastError());

    if (prepare_data_dir())
        log_msg(L"服務已安裝，版本 %ls，程式 %ls", VERSION_TEXT, exe);
    out(L"服務 %ls 已安裝，開機時會自動啟動。\n  程式：%ls\n", SERVICE_NAME, exe);
    if (!under_program_files(exe))
        out(L"注意：程式不在 Program Files 底下。服務以 LocalSystem 執行，\n"
            L"      請確認一般使用者不能修改這個檔案。\n");
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return EXIT_OK;
}

int scm_uninstall(void)
{
    int rc = EXIT_OK;
    SC_HANDLE svc = open_service(SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (svc == NULL)
        return fail(L"無法開啟服務");
    if (!stop_and_wait(svc))
        rc = fail(L"無法停止服務，未移除");
    else if (!DeleteService(svc))
        rc = fail(L"無法移除服務");
    else {
        log_msg(L"服務已移除");
        out(L"服務 %ls 已移除。log 保留在 %%ProgramData%%\\hbservice。\n", SERVICE_NAME);
    }
    CloseServiceHandle(svc);
    return rc;
}

int scm_start(void)
{
    int rc = EXIT_OK;
    SC_HANDLE svc = open_service(SERVICE_START | SERVICE_QUERY_STATUS);
    if (svc == NULL)
        return fail(L"無法開啟服務");
    if (!StartServiceW(svc, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        rc = fail(L"無法啟動服務");
    else if (!wait_state(svc, SERVICE_RUNNING))
        rc = fail(L"服務沒有成功啟動");
    else
        out(L"服務 %ls 執行中。\n", SERVICE_NAME);
    CloseServiceHandle(svc);
    return rc;
}

int scm_stop(void)
{
    int rc = EXIT_OK;
    SC_HANDLE svc = open_service(SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (svc == NULL)
        return fail(L"無法開啟服務");
    if (!stop_and_wait(svc))
        rc = fail(L"無法停止服務");
    else
        out(L"服務 %ls 已停止。\n", SERVICE_NAME);
    CloseServiceHandle(svc);
    return rc;
}

int scm_restart(void)
{
    int rc = scm_stop();
    return rc == EXIT_OK ? scm_start() : rc;
}

static const wchar_t *state_text(DWORD state)
{
    switch (state) {
    case SERVICE_STOPPED:       return L"已停止";
    case SERVICE_START_PENDING: return L"啟動中";
    case SERVICE_STOP_PENDING:  return L"停止中";
    case SERVICE_RUNNING:       return L"執行中";
    }
    return L"其他";
}

/* Unix 時間轉成本地時間，例如 2026-12-24 11:46:51 */
static void format_local_time(ULONGLONG unix_time, wchar_t *buf, size_t cch)
{
    ULARGE_INTEGER v;
    FILETIME ft;
    SYSTEMTIME utc, t;
    v.QuadPart = (unix_time + 11644473600ULL) * 10000000ULL;
    ft.dwLowDateTime = v.LowPart;
    ft.dwHighDateTime = v.HighPart;
    if (FileTimeToSystemTime(&ft, &utc) && SystemTimeToTzSpecificLocalTime(NULL, &utc, &t))
        _snwprintf(buf, cch - 1, L"%04d-%02d-%02d %02d:%02d:%02d",
                   t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    else
        wcsncpy(buf, L"時間不明", cch - 1);
    buf[cch - 1] = L'\0';
}

static void print_heartbeat_time(const Heartbeat *hb)
{
    ULONGLONG now = unix_now();
    wchar_t time[32];
    format_local_time(hb->unix_time, time, 32);
    out(L"%ls（%I64u 秒前，第 %I64u 次）\n",
        time, now > hb->unix_time ? now - hb->unix_time : 0, hb->count);
}

/* 顯示服務最後寫入 heartbeat.txt 的內容 */
int heartbeat_command(void)
{
    Heartbeat hb;
    if (!read_heartbeat(&hb)) {
        out(L"沒有 heartbeat 紀錄，服務可能還沒執行過。\n");
        return EXIT_FAILED;
    }
    out(L"時間：");
    print_heartbeat_time(&hb);
    out(L"PID：%lu\n", hb.pid);
    if (hb.has_usage)
        usage_print(&hb.usage);
    else
        out(L"沒有使用率資料（可能已在設定檔關閉）\n");
    return EXIT_OK;
}

int scm_status(void)
{
    SERVICE_STATUS_PROCESS s;
    Heartbeat hb;
    SC_HANDLE svc;

    out(L"版本：%ls\n", VERSION_TEXT);
    svc = open_service(SERVICE_QUERY_STATUS);
    if (svc == NULL) {
        BOOL missing = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
        int rc = fail(L"無法開啟服務");
        return missing ? EXIT_NOT_RUNNING : rc;
    }
    if (!query(svc, &s)) {
        int rc = fail(L"無法查詢服務狀態");
        CloseServiceHandle(svc);
        return rc;
    }
    CloseServiceHandle(svc);

    out(L"狀態：%ls\n", state_text(s.dwCurrentState));
    if (s.dwProcessId)
        out(L"PID：%lu\n", s.dwProcessId);
    out(L"beep：%ls\n", switch_is_on(L"beep") ? L"開啟" : L"關閉");
    out(L"osd：%ls\n", switch_is_on(L"osd") ? L"開啟" : L"關閉");
    out(L"最後一次 heartbeat：");
    if (read_heartbeat(&hb))
        print_heartbeat_time(&hb);
    else
        out(L"沒有紀錄\n");
    return s.dwCurrentState == SERVICE_RUNNING ? EXIT_OK : EXIT_NOT_RUNNING;
}

/* 以登入者的權限，在其桌面執行本程式的內部模式。
 * Helper 是跟著 heartbeat 執行的常駐程式（發聲、使用率 OSD）。 */
#include "common.h"
#include <sddl.h>
#include <userenv.h>
#include <wchar.h>
#include <wtsapi32.h>

#define RETRY_MS   3000
#define NO_SESSION 0xFFFFFFFF

BOOL spawn_as_user(HANDLE token, const wchar_t *args, HANDLE *process)
{
    wchar_t exe[PATH_LEN], cmd[PATH_LEN + 256];
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    void *env = NULL;
    DWORD err;
    BOOL ok;

    if (!get_exe_path(exe, PATH_LEN))
        return FALSE;
    _snwprintf(cmd, PATH_LEN + 255, L"\"%ls\" %ls", exe, args);
    cmd[PATH_LEN + 255] = L'\0';

    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.lpDesktop = desktop;
    if (!CreateEnvironmentBlock(&env, token, FALSE))
        env = NULL;
    ok = CreateProcessAsUserW(token, exe, cmd, NULL, NULL, FALSE,
                              CREATE_NO_WINDOW | (env ? CREATE_UNICODE_ENVIRONMENT : 0),
                              env, NULL, &si, &pi);
    err = GetLastError();
    if (env)
        DestroyEnvironmentBlock(env);
    if (!ok) {
        SetLastError(err);
        return FALSE;
    }
    CloseHandle(pi.hThread);
    *process = pi.hProcess;
    return TRUE;
}

static void close_handles(Helper *h)
{
    if (h->process) CloseHandle(h->process);
    if (h->beat) CloseHandle(h->beat);
    h->process = NULL;
    h->beat = NULL;
}

/* 登入者只需要等待事件的權限（SYNCHRONIZE） */
static HANDLE create_beat_event(wchar_t *name, size_t cch)
{
    static LONG serial;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, FALSE };
    HANDLE h;

    _snwprintf(name, cch - 1, L"Global\\hbservice_beat_%lu_%I64u_%ld",
               GetCurrentProcessId(), GetTickCount64(), ++serial);
    name[cch - 1] = L'\0';
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00100000;;;IU)",
            SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return NULL;
    h = CreateEventW(&sa, FALSE, FALSE, name);
    if (h != NULL && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);     /* 名稱被別人先建立，不能信任 */
        h = NULL;
        SetLastError(ERROR_ALREADY_EXISTS);
    }
    LocalFree(sa.lpSecurityDescriptor);
    return h;
}

static BOOL launch(Helper *h, HANDLE token, const wchar_t *mode, const wchar_t *options)
{
    wchar_t name[128], args[256];

    h->beat = create_beat_event(name, 128);
    if (h->beat == NULL)
        return FALSE;
    _snwprintf(args, 255, L"%ls %ls %ls", mode, name, options);
    args[255] = L'\0';
    if (!spawn_as_user(token, args, &h->process)) {
        DWORD err = GetLastError();
        close_handles(h);
        SetLastError(err);
        return FALSE;
    }
    return TRUE;
}

/* 每次 heartbeat 呼叫一次：確認程式在正確的 session，然後通知它 */
void helper_tick(Helper *h, const wchar_t *mode, const wchar_t *options)
{
    DWORD session = WTSGetActiveConsoleSessionId();
    ULONGLONG now = GetTickCount64();

    if (h->process) {
        if (session != h->session) {
            helper_stop(h);
            h->retry_at = 0;
        } else if (WaitForSingleObject(h->process, 0) != WAIT_TIMEOUT) {
            log_msg(L"%ls已結束（登出或異常），稍後重試", h->label);
            close_handles(h);
            h->retry_at = now + RETRY_MS;
        }
    }

    if (!h->process && session != NO_SESSION && now >= h->retry_at) {
        HANDLE token;
        DWORD err = 0;
        if (!WTSQueryUserToken(session, &token)) {
            err = GetLastError();
            if (err == ERROR_NO_TOKEN)
                return;     /* 還沒有人登入，下次 heartbeat 再檢查 */
        } else {
            if (launch(h, token, mode, options)) {
                h->session = session;
                log_msg(L"已在 session %lu 啟動%ls", session, h->label);
            } else {
                err = GetLastError();
            }
            CloseHandle(token);
        }
        if (err != 0) {
            if (err != h->last_error)
                log_msg(L"無法在 session %lu 啟動%ls，錯誤 %lu", session, h->label, err);
            h->retry_at = now + RETRY_MS;
        }
        h->last_error = err;
    }

    if (h->beat)
        SetEvent(h->beat);
}

void helper_stop(Helper *h)
{
    if (h->process)
        TerminateProcess(h->process, 0);
    close_handles(h);
}

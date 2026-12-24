/* 發聲程式：由服務在本機登入者的 session 中啟動。
 * 服務在 Session 0，直接呼叫 Beep() 使用者聽不到。 */
#include "common.h"
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <userenv.h>
#include <wchar.h>
#include <wtsapi32.h>

#define RETRY_MS   3000
#define NO_SESSION 0xFFFFFFFF

static void close_handles(Beeper *b)
{
    if (b->process) CloseHandle(b->process);
    if (b->beat) CloseHandle(b->beat);
    b->process = NULL;
    b->beat = NULL;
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

static BOOL launch(Beeper *b, HANDLE token, const Config *cfg)
{
    wchar_t exe[PATH_LEN], name[128], cmd[PATH_LEN + 256];
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    void *env = NULL;
    DWORD err;
    BOOL ok;

    if (!get_exe_path(exe, PATH_LEN))
        return FALSE;
    b->beat = create_beat_event(name, 128);
    if (b->beat == NULL)
        return FALSE;

    _snwprintf(cmd, PATH_LEN + 255, L"\"%ls\" beeper %ls %lu %lu %lu", exe, name,
               cfg->beep_freq, cfg->beep_ms, cfg->interval_ms * 3 + 2000);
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
        close_handles(b);
        SetLastError(err);
        return FALSE;
    }
    CloseHandle(pi.hThread);
    b->process = pi.hProcess;
    return TRUE;
}

/* 每次 heartbeat 呼叫一次：確認發聲程式在正確的 session，然後通知它發聲 */
void beeper_tick(Beeper *b, const Config *cfg)
{
    DWORD session = WTSGetActiveConsoleSessionId();
    ULONGLONG now = GetTickCount64();

    if (b->process) {
        if (session != b->session) {
            beeper_stop(b);
            b->retry_at = 0;
        } else if (WaitForSingleObject(b->process, 0) != WAIT_TIMEOUT) {
            log_msg(L"發聲程式已結束（登出或異常），稍後重試");
            close_handles(b);
            b->retry_at = now + RETRY_MS;
        }
    }

    if (!b->process && session != NO_SESSION && now >= b->retry_at) {
        HANDLE token;
        DWORD err = 0;
        if (!WTSQueryUserToken(session, &token)) {
            err = GetLastError();
            if (err == ERROR_NO_TOKEN)
                return;     /* 還沒有人登入，下次 heartbeat 再檢查 */
        } else {
            if (launch(b, token, cfg)) {
                b->session = session;
                log_msg(L"已在 session %lu 啟動發聲程式", session);
            } else {
                err = GetLastError();
            }
            CloseHandle(token);
        }
        if (err != 0) {
            if (err != b->last_error)
                log_msg(L"無法在 session %lu 啟動發聲程式，錯誤 %lu", session, err);
            b->retry_at = now + RETRY_MS;
        }
        b->last_error = err;
    }

    if (b->beat)
        SetEvent(b->beat);
}

void beeper_stop(Beeper *b)
{
    if (b->process)
        TerminateProcess(b->process, 0);
    close_handles(b);
}

/* 收到 heartbeat 才發聲；逾時代表服務已停止或卡住，就結束 */
void beep_loop(HANDLE beat, HANDLE stop, DWORD freq, DWORD ms, DWORD timeout_ms)
{
    HANDLE waits[3];
    DWORD n = stop ? 3 : 2;
    ULONGLONG last = GetTickCount64();
    Tone *tone = tone_create(freq, ms);
    if (tone == NULL)
        return;
    waits[0] = beat;
    waits[1] = tone_ready_event(tone);
    waits[2] = stop;
    for (;;) {
        DWORD wait = INFINITE, r;
        if (timeout_ms != INFINITE) {
            ULONGLONG idle = GetTickCount64() - last;
            wait = idle >= timeout_ms ? 0 : timeout_ms - (DWORD)idle;
        }
        r = WaitForMultipleObjects(n, waits, FALSE, wait);
        if (r == WAIT_OBJECT_0) {
            last = GetTickCount64();
            tone_beat(tone);
        } else if (r == WAIT_OBJECT_0 + 1 && wait != 0) {
            tone_pump(tone);
        } else {
            break;
        }
    }
    tone_destroy(tone);
}

/* beeper <event 名稱> <頻率> <毫秒> <逾時毫秒>（內部使用） */
int beeper_main(int argc, wchar_t **argv)
{
    HANDLE beat;
    if (argc != 6)
        return EXIT_USAGE;
    beat = OpenEventW(SYNCHRONIZE, FALSE, argv[2]);
    if (beat == NULL)
        return EXIT_FAILED;
    beep_loop(beat, NULL, wcstoul(argv[3], NULL, 10), wcstoul(argv[4], NULL, 10),
              wcstoul(argv[5], NULL, 10));
    CloseHandle(beat);
    return EXIT_OK;
}

/* 以登入者的權限，在其桌面執行本程式的內部模式 */
#include "common.h"
#include <userenv.h>
#include <wchar.h>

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

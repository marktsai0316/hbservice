/* 指令解析與自動提權 */
#include "common.h"
#include <shellapi.h>
#include <wchar.h>

static const struct {
    const wchar_t *name;
    int (*run)(void);
    BOOL need_admin;
} COMMANDS[] = {
    { L"install",   scm_install,   TRUE  },
    { L"uninstall", scm_uninstall, TRUE  },
    { L"start",     scm_start,     TRUE  },
    { L"stop",      scm_stop,      TRUE  },
    { L"restart",   scm_restart,   TRUE  },
    { L"status",    scm_status,    FALSE },
    { L"usage",     usage_command, FALSE },
    { L"heartbeat", heartbeat_command, FALSE },
};

static int usage(void)
{
    out(L"hbservice %ls\n\n", VERSION_TEXT);
    out(L"用法：hbservice <指令> [--no-elevate]\n\n"
        L"  install        安裝服務（開機自動啟動）\n"
        L"  uninstall      停止並移除服務\n"
        L"  start          啟動服務\n"
        L"  stop           停止服務\n"
        L"  restart        重新啟動服務\n"
        L"  status         顯示版本、服務狀態、beep 與 osd 開關、最後一次 heartbeat\n"
        L"  heartbeat      顯示服務最後記錄的 heartbeat 與使用率\n"
        L"  usage          顯示目前 CPU、RAM、iGPU、dGPU、NPU 使用率（不需安裝服務）\n"
        L"  beep [on|off]  開啟或關閉 beep，立即生效；省略則顯示目前設定\n"
        L"  osd [on|off]   開啟或關閉右上角的使用率 OSD，用法同上\n"
        L"  version        顯示版本\n"
        L"  log [筆數]     顯示最近的 log，預設 20 筆\n"
        L"  sbom [json]    顯示程式包含的元件；json 輸出完整的 CycloneDX SBOM\n"
        L"  console [秒數] 不安裝服務，直接執行；省略秒數則執行到按下 Ctrl+C\n"
        L"  mcp            MCP server，由 AI 工具啟動，用來操作 hbservice\n\n"
        L"  --no-elevate   權限不足時直接傳回錯誤，不顯示 UAC 視窗\n\n"
        L"結束代碼：0 成功、1 失敗、2 用法錯誤、3 服務未執行、5 權限不足\n");
    return EXIT_USAGE;
}

static BOOL is_elevated(void)
{
    HANDLE token;
    TOKEN_ELEVATION e = { 0 };
    DWORD n;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return FALSE;
    if (!GetTokenInformation(token, TokenElevation, &e, sizeof e, &n))
        e.TokenIsElevated = 0;
    CloseHandle(token);
    return e.TokenIsElevated != 0;
}

/* 以系統管理員身分重新執行同一個指令，並傳回它的結束代碼 */
static int run_elevated(const wchar_t *command)
{
    wchar_t exe[PATH_LEN], params[128];
    SHELLEXECUTEINFOW si;
    DWORD code = EXIT_FAILED;

    if (!get_exe_path(exe, PATH_LEN)) {
        out_error(L"無法取得程式路徑", GetLastError());
        return EXIT_FAILED;
    }
    _snwprintf(params, 127, L"%ls --elevated-from %lu", command, GetCurrentProcessId());
    params[127] = L'\0';

    ZeroMemory(&si, sizeof si);
    si.cbSize = sizeof si;
    si.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    si.lpVerb = L"runas";
    si.lpFile = exe;
    si.lpParameters = params;
    si.nShow = SW_HIDE;

    out(L"需要系統管理員權限，請在 UAC 視窗按「是」。\n");
    if (!ShellExecuteExW(&si)) {
        DWORD err = GetLastError();
        if (err == ERROR_CANCELLED) {
            out(L"已取消，沒有執行 %ls。\n", command);
            return EXIT_NEED_ADMIN;
        }
        out_error(L"無法提升權限", err);
        return EXIT_FAILED;
    }
    if (si.hProcess == NULL) {
        out(L"無法取得執行結果，請用 status 確認。\n");
        return EXIT_FAILED;
    }
    WaitForSingleObject(si.hProcess, INFINITE);
    GetExitCodeProcess(si.hProcess, &code);
    CloseHandle(si.hProcess);
    out(L"%ls：%ls（代碼 %lu）\n", command, code == EXIT_OK ? L"成功" : L"失敗", code);
    return (int)code;
}

/* 提權後的程式有自己的隱藏主控台，改接回原本的視窗，訊息才看得到 */
static void attach_parent_console(DWORD pid)
{
    HANDLE h;
    FreeConsole();
    if (!AttachConsole(pid))
        return;
    h = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE)
        SetStdHandle(STD_OUTPUT_HANDLE, h);
}

static int log_command(const wchar_t *arg)
{
    unsigned long lines = 20;
    if (arg) {
        wchar_t *end;
        lines = wcstoul(arg, &end, 10);
        if (*arg < L'0' || *arg > L'9' || *end != L'\0' || lines == 0)
            return usage();
    }
    if (!log_print_tail(lines)) {
        out(L"目前沒有 log。\n");
        return EXIT_FAILED;
    }
    return EXIT_OK;
}

/* SBOM 在編譯時內嵌為資源 */
static int sbom_command(const wchar_t *arg)
{
    HRSRC res;
    HGLOBAL mem;
    const char *text;
    BOOL json = arg != NULL;

    if (json && wcscmp(arg, L"json") != 0)
        return usage();
    res = FindResourceW(NULL, json ? L"SBOM_JSON" : L"SBOM_LIST", (const wchar_t *)RT_RCDATA);
    mem = res ? LoadResource(NULL, res) : NULL;
    text = mem ? LockResource(mem) : NULL;
    if (text == NULL) {
        out_error(L"讀不到內嵌的 SBOM", GetLastError());
        return EXIT_FAILED;
    }
    if (!json)
        out(L"hbservice %ls\n\n", VERSION_TEXT);
    out_utf8(text, (int)SizeofResource(NULL, res));
    return EXIT_OK;
}

/* beep 與 osd：設定檔可以寫入就直接改，沒有權限（例如在 Program Files）才提權 */
static int switch_command(const wchar_t *name, const wchar_t *arg, BOOL no_elevate)
{
    BOOL on;
    if (arg == NULL) {
        out(L"%ls：%ls\n", name, switch_is_on(name) ? L"開啟" : L"關閉");
        return EXIT_OK;
    }
    on = wcscmp(arg, L"on") == 0;
    if (!on && wcscmp(arg, L"off") != 0)
        return usage();
    if (!switch_set(name, on)) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED && !is_elevated()) {
            if (!no_elevate) {
                wchar_t command[32];
                _snwprintf(command, 32, L"%ls %ls", name, arg);
                return run_elevated(command);
            }
            out(L"沒有寫入設定檔的權限。\n");
            return EXIT_NEED_ADMIN;
        }
        out_error(L"無法寫入設定檔", err);
        return EXIT_FAILED;
    }
    out(L"%ls 已%ls。\n", name, on ? L"開啟" : L"關閉");
    return EXIT_OK;
}

int wmain(int argc, wchar_t **argv)
{
    BOOL no_elevate = FALSE;
    size_t i;

    if (argc < 2)
        return usage();

    /* 內部使用的模式 */
    if (wcscmp(argv[1], L"service") == 0)
        return service_main_entry();
    if (wcscmp(argv[1], L"beeper") == 0)
        return beeper_main(argc, argv);
    if (wcscmp(argv[1], L"osd-unlock") == 0)
        return osd_unlock_main();
    if (wcscmp(argv[1], L"osd-usage") == 0)
        return osd_usage_main(argc, argv);

    if (wcscmp(argv[1], L"console") == 0) {
        unsigned long seconds = 0;
        if (argc == 3) {
            wchar_t *end;
            seconds = wcstoul(argv[2], &end, 10);
            if (*end != L'\0' || seconds == 0)
                return usage();
        } else if (argc > 3) {
            return usage();
        }
        return console_main(seconds);
    }

    /* 先取下結尾的選項，剩下指令本身和它的參數 */
    if (argc >= 3 && wcscmp(argv[argc - 1], L"--no-elevate") == 0) {
        no_elevate = TRUE;
        argc -= 1;
    } else if (argc >= 4 && wcscmp(argv[argc - 2], L"--elevated-from") == 0) {
        no_elevate = TRUE;      /* 避免重複提權 */
        attach_parent_console(wcstoul(argv[argc - 1], NULL, 10));
        argc -= 2;
    }

    if ((wcscmp(argv[1], L"beep") == 0 || wcscmp(argv[1], L"osd") == 0) && argc <= 3)
        return switch_command(argv[1], argc == 3 ? argv[2] : NULL, no_elevate);
    if (wcscmp(argv[1], L"log") == 0 && argc <= 3)
        return log_command(argc == 3 ? argv[2] : NULL);
    if (wcscmp(argv[1], L"sbom") == 0 && argc <= 3)
        return sbom_command(argc == 3 ? argv[2] : NULL);
    if (argc != 2)
        return usage();
    if (wcscmp(argv[1], L"mcp") == 0)
        return mcp_main();
    if (wcscmp(argv[1], L"version") == 0 || wcscmp(argv[1], L"--version") == 0) {
        out(L"hbservice %ls\n", VERSION_TEXT);
        return EXIT_OK;
    }

    for (i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
        if (wcscmp(argv[1], COMMANDS[i].name) != 0)
            continue;
        if (COMMANDS[i].need_admin && !is_elevated()) {
            if (!no_elevate)
                return run_elevated(COMMANDS[i].name);
            out(L"%ls 需要系統管理員權限。\n", COMMANDS[i].name);
            return EXIT_NEED_ADMIN;
        }
        return COMMANDS[i].run();
    }
    return usage();
}

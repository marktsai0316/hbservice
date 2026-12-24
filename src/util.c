/* 輸出、log、設定檔與狀態檔 */
#include "common.h"
#include <aclapi.h>
#include <sddl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define LOG_MAX_BYTES (1024 * 1024)

static BOOL g_log_console = FALSE;

static BOOL write_utf8(HANDLE h, const wchar_t *text)
{
    char buf[8192];
    DWORD written;
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, buf, sizeof buf, NULL, NULL);
    return n > 1 && WriteFile(h, buf, (DWORD)(n - 1), &written, NULL) && written == (DWORD)(n - 1);
}

static void format(wchar_t *buf, size_t cch, const wchar_t *fmt, va_list ap)
{
    _vsnwprintf(buf, cch - 1, fmt, ap);
    buf[cch - 1] = L'\0';
}

static void put_text(const wchar_t *text)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode, written;
    if (h == NULL || h == INVALID_HANDLE_VALUE)
        return;
    /* 主控台用 Unicode API；重新導向到檔案或 pipe 時用 UTF-8 */
    if (GetConsoleMode(h, &mode))
        WriteConsoleW(h, text, (DWORD)wcslen(text), &written, NULL);
    else
        write_utf8(h, text);
}

void out(const wchar_t *fmt, ...)
{
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    format(buf, 2048, fmt, ap);
    va_end(ap);
    put_text(buf);
}

/* 長度不限的 UTF-8 文字 */
void out_utf8(const char *text, int len)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode, written;
    if (!GetConsoleMode(h, &mode)) {
        WriteFile(h, text, (DWORD)len, &written, NULL);
    } else {
        int n = MultiByteToWideChar(CP_UTF8, 0, text, len, NULL, 0);
        wchar_t *w = malloc((size_t)n * sizeof *w);
        if (w && MultiByteToWideChar(CP_UTF8, 0, text, len, w, n))
            WriteConsoleW(h, w, (DWORD)n, &written, NULL);
        free(w);
    }
}

void out_error(const wchar_t *what, DWORD err)
{
    wchar_t msg[512] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, err, 0, msg, 512, NULL);
    msg[wcscspn(msg, L"\r\n")] = L'\0';
    out(L"錯誤：%ls（%lu：%ls）\n", what, err, msg);
}

void log_to_console(BOOL enable)
{
    g_log_console = enable;
}

void log_msg(const wchar_t *fmt, ...)
{
    wchar_t body[1024], line[1200], path[PATH_LEN], old[PATH_LEN];
    SYSTEMTIME t;
    HANDLE h;
    LARGE_INTEGER size;
    va_list ap;

    va_start(ap, fmt);
    format(body, 1024, fmt, ap);
    va_end(ap);

    GetLocalTime(&t);
    _snwprintf(line, 1199, L"%04d-%02d-%02d %02d:%02d:%02d %ls\r\n",
               t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, body);
    line[1199] = L'\0';

    if (g_log_console) {
        put_text(line);
        return;
    }

    if (!data_path(path, PATH_LEN, L"hbservice.log") ||
        !data_path(old, PATH_LEN, L"hbservice.log.1"))
        return;
    /* 多個執行緒與程序可能同時寫入：必須共用寫入，每行以單次附加完成 */
    h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    write_utf8(h, line);
    if (!GetFileSizeEx(h, &size))
        size.QuadPart = 0;
    CloseHandle(h);
    if (size.QuadPart > LOG_MAX_BYTES)
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
}

/* 把檔案內容接到 *buf 後面；檔案不存在就略過 */
static void append_file(const wchar_t *file, char **buf, DWORD *len)
{
    wchar_t path[PATH_LEN];
    LARGE_INTEGER size;
    HANDLE h;
    char *p;
    DWORD got = 0;

    if (!data_path(path, PATH_LEN, file))
        return;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= 16 * LOG_MAX_BYTES &&
        (p = realloc(*buf, *len + (size_t)size.QuadPart)) != NULL) {
        *buf = p;
        if (ReadFile(h, p + *len, (DWORD)size.QuadPart, &got, NULL))
            *len += got;
    }
    CloseHandle(h);
}

BOOL log_print_tail(DWORD lines)
{
    char *buf = NULL;
    DWORD len = 0, start;

    /* 連同輪替過的舊檔一起讀，剛輪替完也看得到先前的紀錄 */
    append_file(L"hbservice.log.1", &buf, &len);
    append_file(L"hbservice.log", &buf, &len);
    if (len == 0) {
        free(buf);
        return FALSE;
    }
    /* 從結尾往前找第 lines 筆的開頭；最後一個換行屬於最後一筆 */
    for (start = len - 1; start > 0; start--)
        if (buf[start - 1] == '\n' && --lines == 0)
            break;
    out_utf8(buf + start, (int)(len - start));
    free(buf);
    return TRUE;
}

BOOL get_exe_path(wchar_t *buf, DWORD cch)
{
    DWORD n = GetModuleFileNameW(NULL, buf, cch);
    return n > 0 && n < cch;
}

static DWORD ini_value(const wchar_t *file, const wchar_t *section, const wchar_t *key,
                       DWORD def, DWORD lo, DWORD hi)
{
    DWORD v = GetPrivateProfileIntW(section, key, (INT)def, file);
    if (v < lo || v > hi) {
        log_msg(L"設定 %ls=%lu 超出範圍 %lu-%lu，改用預設值 %lu", key, v, lo, hi, def);
        return def;
    }
    return v;
}

/* 設定檔和程式放在同一個資料夾 */
static BOOL ini_path(wchar_t *path)
{
    wchar_t *slash;
    if (!get_exe_path(path, PATH_LEN - 16) || (slash = wcsrchr(path, L'\\')) == NULL) {
        path[0] = L'\0';
        return FALSE;
    }
    wcscpy(slash + 1, L"hbservice.ini");
    return TRUE;
}

BOOL switch_is_on(const wchar_t *section)
{
    wchar_t path[PATH_LEN];
    return !ini_path(path) || GetPrivateProfileIntW(section, L"enabled", 1, path) != 0;
}

BOOL switch_set(const wchar_t *section, BOOL on)
{
    wchar_t path[PATH_LEN];
    return ini_path(path) && WritePrivateProfileStringW(section, L"enabled", on ? L"1" : L"0", path);
}

void load_config(Config *cfg)
{
    wchar_t path[PATH_LEN];
    ini_path(path);

    /* 檔案不存在時，GetPrivateProfileInt 會傳回預設值 */
    cfg->interval_ms  = ini_value(path, L"heartbeat", L"interval_ms", 1000, 200, 3600000);
    cfg->beep_freq    = ini_value(path, L"beep", L"frequency_hz", 800, 37, 32767);
    cfg->beep_ms      = ini_value(path, L"beep", L"duration_ms", 100, 10, 5000);
    cfg->usage_enabled = ini_value(path, L"usage", L"enabled", 1, 0, 1) != 0;
    if (cfg->beep_ms > cfg->interval_ms / 2)
        cfg->beep_ms = cfg->interval_ms / 2;
}

BOOL data_path(wchar_t *buf, size_t cch, const wchar_t *file)
{
    wchar_t base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ProgramData", base, MAX_PATH);
    int len;
    if (n == 0 || n >= MAX_PATH)
        return FALSE;
    len = _snwprintf(buf, cch, L"%ls\\hbservice%ls%ls", base, file ? L"\\" : L"", file ? file : L"");
    return len > 0 && (size_t)len < cch;
}

/* 一般使用者預設可以在 ProgramData 下建立資料夾。服務以 LocalSystem 寫入，
 * 所以擁有者固定為 Administrators，並只允許 SYSTEM 與 Administrators 寫入。 */
BOOL prepare_data_dir(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, FALSE };
    PSECURITY_DESCRIPTOR sd = NULL;
    wchar_t dir[PATH_LEN];
    BOOL ok = FALSE;

    if (!data_path(dir, PATH_LEN, NULL))
        return FALSE;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)",
            SDDL_REVISION_1, &sd, NULL))
        return FALSE;
    sa.lpSecurityDescriptor = sd;

    if (CreateDirectoryW(dir, &sa)) {
        ok = TRUE;
    } else if (GetLastError() == ERROR_ALREADY_EXISTS) {
        DWORD attr = GetFileAttributesW(dir);
        PSID owner = NULL;
        PACL dacl = NULL;
        BOOL present = FALSE, defaulted = FALSE;
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
            GetSecurityDescriptorOwner(sd, &owner, &defaulted) &&
            GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present) {
            ok = SetNamedSecurityInfoW(dir, SE_FILE_OBJECT,
                                       OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                       PROTECTED_DACL_SECURITY_INFORMATION,
                                       owner, NULL, dacl, NULL) == ERROR_SUCCESS;
        }
    }
    LocalFree(sd);
    return ok;
}

ULONGLONG unix_now(void)
{
    FILETIME ft;
    ULARGE_INTEGER v;
    GetSystemTimeAsFileTime(&ft);
    v.LowPart = ft.dwLowDateTime;
    v.HighPart = ft.dwHighDateTime;
    return v.QuadPart / 10000000ULL - 11644473600ULL;
}

static void append(wchar_t *buf, size_t cch, const wchar_t *fmt, ...)
{
    size_t used = wcslen(buf);
    va_list ap;
    va_start(ap, fmt);
    format(buf + used, cch - used, fmt, ap);
    va_end(ap);
}

/* 每種裝置各自從 0 編號，例如 igpu0、dgpu0、dgpu1、npu0；沒有資料時值留空 */
static void append_usage(wchar_t *text, size_t cch, const Usage *u)
{
    static const wchar_t *keys[] = { L"igpu", L"dgpu", L"npu" };
    int index[3] = { 0, 0, 0 }, i;

    if (u->cpu_ok)
        append(text, cch, L"cpu_percent=%.1f\r\n", u->cpu);
    else
        append(text, cch, L"cpu_percent=\r\n");
    if (u->cpu_name[0])
        append(text, cch, L"cpu_name=%ls\r\n", u->cpu_name);
    if (u->ram_ok)
        append(text, cch, L"ram_percent=%.1f\r\nram_used_mb=%I64u\r\nram_total_mb=%I64u\r\n",
               u->ram, u->ram_used_mb, u->ram_total_mb);
    for (i = 0; i < u->count; i++) {
        const UsageDevice *d = &u->devices[i];
        int n = index[d->kind]++;
        if (d->ok)
            append(text, cch, L"%ls%d_percent=%.1f\r\n", keys[d->kind], n, d->percent);
        else
            append(text, cch, L"%ls%d_percent=\r\n", keys[d->kind], n);
        append(text, cch, L"%ls%d_name=%ls\r\n", keys[d->kind], n, d->name);
    }
}

/* 先寫暫存檔再取代，讀取端不會看到寫到一半的內容 */
BOOL write_heartbeat(ULONGLONG count, const Usage *u)
{
    wchar_t path[PATH_LEN], tmp[PATH_LEN], text[2560] = L"";
    HANDLE h;
    BOOL ok;

    if (!data_path(path, PATH_LEN, L"heartbeat.txt") ||
        !data_path(tmp, PATH_LEN, L"heartbeat.tmp"))
        return FALSE;
    append(text, 2560, L"unix_time=%I64u\r\ncount=%I64u\r\npid=%lu\r\n",
           unix_now(), count, GetCurrentProcessId());
    if (u)
        append_usage(text, 2560, u);
    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    ok = write_utf8(h, text);
    CloseHandle(h);
    return ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

/* 解析一行 key=value，格式見 append_usage */
static void parse_usage_line(Heartbeat *hb, const char *key, const char *value)
{
    static const char *prefixes[] = { "igpu", "dgpu", "npu" };
    Usage *u = &hb->usage;
    int kind;

    if (strcmp(key, "cpu_percent") == 0) {
        hb->has_usage = u->devices_ok = TRUE;
        u->cpu_ok = *value != '\0';
        u->cpu = strtod(value, NULL);
        return;
    }
    if (strcmp(key, "cpu_name") == 0) {
        MultiByteToWideChar(CP_UTF8, 0, value, -1, u->cpu_name, USAGE_NAME_LEN);
        return;
    }
    if (strcmp(key, "ram_percent") == 0) {
        u->ram_ok = *value != '\0';
        u->ram = strtod(value, NULL);
        return;
    }
    if (strcmp(key, "ram_used_mb") == 0) {
        u->ram_used_mb = strtoul(value, NULL, 10);
        return;
    }
    if (strcmp(key, "ram_total_mb") == 0) {
        u->ram_total_mb = strtoul(value, NULL, 10);
        return;
    }
    for (kind = DEVICE_IGPU; kind <= DEVICE_NPU; kind++) {
        size_t n = strlen(prefixes[kind]);
        const char *field;
        if (strncmp(key, prefixes[kind], n) != 0 || (field = strchr(key, '_')) == NULL)
            continue;
        if (strcmp(field, "_percent") == 0 && u->count < USAGE_MAX_DEVICES) {
            UsageDevice *d = &u->devices[u->count++];
            d->kind = (DeviceKind)kind;
            d->ok = *value != '\0';
            d->percent = strtod(value, NULL);
        } else if (strcmp(field, "_name") == 0 && u->count > 0) {
            /* 名稱緊接在同一個裝置的使用率之後 */
            MultiByteToWideChar(CP_UTF8, 0, value, -1, u->devices[u->count - 1].name, USAGE_NAME_LEN);
        }
        return;
    }
}

BOOL read_heartbeat(Heartbeat *hb)
{
    wchar_t path[PATH_LEN];
    char text[8192], *line, *value;
    DWORD got = 0;
    HANDLE h;
    BOOL ok;

    ZeroMemory(hb, sizeof *hb);
    if (!data_path(path, PATH_LEN, L"heartbeat.txt"))
        return FALSE;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    ok = ReadFile(h, text, sizeof text - 1, &got, NULL);
    CloseHandle(h);
    text[ok ? got : 0] = '\0';
    if (sscanf(text, "unix_time=%I64u count=%I64u pid=%lu", &hb->unix_time, &hb->count, &hb->pid) != 3)
        return FALSE;
    for (line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if ((value = strchr(line, '=')) == NULL)
            continue;
        *value++ = '\0';
        parse_usage_line(hb, line, value);
    }
    return TRUE;
}

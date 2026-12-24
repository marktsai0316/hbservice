/* MCP server：讓 AI 工具透過 stdin / stdout 操作 hbservice。
 *
 * 每個工具都是另外執行本程式的一個指令，再把輸出傳回，所以行為和命令列相同，
 * 需要管理員的動作也同樣由使用者在 UAC 視窗確認；本程式一直維持原本的權限。
 *
 * 每行一個 JSON-RPC 訊息，依序處理。stdout 只能有 MCP 訊息，這裡不能使用 out()。
 * 同時支援新版（每個要求在 _meta 帶版本）與舊版（initialize 交握）的用戶端。 */
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_MESSAGE   (1024 * 1024)
#define MAX_LOG_LINES 1000
/* UAC 視窗約 2 分鐘後自動取消，restart 最多再等 60 秒 */
#define COMMAND_LIMIT_MS 200000

#define VERSION_MODERN "2026-07-28"
#define META_PREFIX    "io.modelcontextprotocol/"

/* 舊版，新的在前。2025-03-26 要求支援批次訊息，所以不列入 */
static const char *const LEGACY_VERSIONS[] = { "2025-11-25", "2025-06-18", "2024-11-05" };
#define LEGACY_COUNT (sizeof LEGACY_VERSIONS / sizeof LEGACY_VERSIONS[0])

enum {
    RPC_PARSE_ERROR = -32700,
    RPC_INVALID_REQUEST = -32600,
    RPC_NO_METHOD = -32601,
    RPC_INVALID_PARAMS = -32602,
    RPC_BAD_VERSION = -32022
};

static const char INSTRUCTIONS[] =
    "hbservice 是這台 Windows 電腦上的 heartbeat 服務。"
    "start、stop、restart 會顯示 UAC 視窗，要由使用者本人確認；"
    "使用者取消或沒有回應時，不要自動重試，請先詢問使用者。";

typedef enum { ARG_NONE, ARG_LINES, ARG_ENABLED } ArgKind;

typedef struct {
    const char    *name;
    const wchar_t *command;
    ArgKind        arg;
    BOOL           read_only;
    BOOL           destructive;
    const char    *description;
} Tool;

static const Tool TOOLS[] = {
    { "status", L"status", ARG_NONE, TRUE, FALSE,
      "顯示 hbservice 的版本、服務狀態、PID、beep 與 osd 開關，以及最後一次 heartbeat。" },
    { "heartbeat", L"heartbeat", ARG_NONE, TRUE, FALSE,
      "顯示服務最後記錄的 heartbeat 與使用率。服務停止時會停在最後一次的數值。" },
    { "usage", L"usage", ARG_NONE, TRUE, FALSE,
      "當場取樣 1 秒，顯示目前的 CPU、記憶體、iGPU、dGPU、NPU 使用率。不需要服務執行。" },
    { "log", L"log", ARG_LINES, TRUE, FALSE,
      "顯示服務最近的 log，包括啟動、停止、登入、鎖定、睡眠與錯誤。" },
    { "set_beep", L"beep", ARG_ENABLED, FALSE, FALSE,
      "開啟或關閉 heartbeat 的 beep 聲，立即生效。設定檔不可寫入時會顯示 UAC 視窗。" },
    { "set_osd", L"osd", ARG_ENABLED, FALSE, FALSE,
      "開啟或關閉螢幕右上角的使用率顯示，立即生效。設定檔不可寫入時會顯示 UAC 視窗。" },
    { "start", L"start", ARG_NONE, FALSE, FALSE,
      "啟動 hbservice 服務。會顯示 UAC 視窗，需要使用者確認。" },
    { "stop", L"stop", ARG_NONE, FALSE, TRUE,
      "停止 hbservice 服務，heartbeat、beep 與 osd 都會停止。會顯示 UAC 視窗，需要使用者確認。" },
    { "restart", L"restart", ARG_NONE, FALSE, TRUE,
      "重新啟動 hbservice 服務，套用設定檔的變更。會顯示 UAC 視窗，需要使用者確認。" },
};
#define TOOL_COUNT (sizeof TOOLS / sizeof TOOLS[0])

/* ---- 輸出 ---- */

typedef struct {
    char  *p;
    size_t len, cap;
} Buf;

static void put_bytes(Buf *b, const char *s, size_t n)
{
    if (b->len + n > b->cap) {
        size_t cap = (b->len + n) * 2 + 1024;
        char *p = realloc(b->p, cap);
        if (p == NULL)
            ExitProcess(EXIT_FAILED);   /* 無法組出正確的回覆，讓用戶端看到連線中斷 */
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
}

static void put(Buf *b, const char *s)
{
    put_bytes(b, s, strlen(s));
}

static void put_number(Buf *b, long n)
{
    char text[16];
    sprintf(text, "%ld", n);
    put(b, text);
}

/* 加上引號並轉義；換行統一為 \n */
static void put_quoted_n(Buf *b, const char *s, size_t n)
{
    size_t i;
    put(b, "\"");
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        char esc[8];
        if (c == '\r')
            continue;
        if (c == '\n') {
            put(b, "\\n");
        } else if (c == '"' || c == '\\') {
            esc[0] = '\\';
            esc[1] = (char)c;
            put_bytes(b, esc, 2);
        } else if (c < 0x20) {
            sprintf(esc, "\\u%04x", c);
            put(b, esc);
        } else {
            put_bytes(b, s + i, 1);
        }
    }
    put(b, "\"");
}

static void put_quoted(Buf *b, const char *s)
{
    put_quoted_n(b, s, strlen(s));
}

static BOOL send_message(Buf *b)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    size_t sent = 0;
    put(b, "\n");
    while (sent < b->len) {
        DWORD n;
        if (!WriteFile(h, b->p + sent, (DWORD)(b->len - sent), &n, NULL) || n == 0)
            return FALSE;
        sent += n;
    }
    return TRUE;
}

/* ---- 執行指令 ---- */

typedef enum { RUN_OK, RUN_FAILED, RUN_TIMEOUT } RunResult;

/* 把 pipe 裡現有的輸出讀完，不等待 */
static void drain(HANDLE pipe, Buf *text)
{
    char chunk[4096];
    DWORD avail, got;
    while (PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL) && avail > 0 &&
           ReadFile(pipe, chunk, avail < sizeof chunk ? avail : sizeof chunk, &got, NULL) && got > 0)
        put_bytes(text, chunk, got);
}

static RunResult run_self(const wchar_t *args, Buf *text, DWORD *code)
{
    wchar_t exe[PATH_LEN], cmd[PATH_LEN + 64];
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr, nul;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ULONGLONG end;
    RunResult result = RUN_OK;
    BOOL ok;

    if (!get_exe_path(exe, PATH_LEN) || !CreatePipe(&rd, &wr, &sa, 0)) {
        *code = GetLastError();
        return RUN_FAILED;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      &sa, OPEN_EXISTING, 0, NULL);
    _snwprintf(cmd, PATH_LEN + 63, L"\"%ls\" %ls", exe, args);
    cmd[PATH_LEN + 63] = L'\0';

    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = nul;
    ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    *code = GetLastError();
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        return RUN_FAILED;
    }
    CloseHandle(pi.hThread);

    /* 輸出可能超過 pipe 的容量，所以要一邊等一邊讀 */
    end = GetTickCount64() + COMMAND_LIMIT_MS;
    while (WaitForSingleObject(pi.hProcess, 20) == WAIT_TIMEOUT) {
        drain(rd, text);
        if (GetTickCount64() >= end) {
            TerminateProcess(pi.hProcess, EXIT_FAILED);
            result = RUN_TIMEOUT;
            break;
        }
    }
    drain(rd, text);
    if (result == RUN_OK)
        GetExitCodeProcess(pi.hProcess, code);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    return result;
}

/* 參數只會是固定的文字或檢查過的數字；有錯時傳回說明 */
static const char *build_args(const Tool *t, const Json *arguments, wchar_t *args, size_t cch)
{
    Json v;
    BOOL on;
    long lines = 20;

    switch (t->arg) {
    case ARG_LINES:
        if (arguments && json_get(*arguments, "lines", &v) &&
            !json_integer(v, 1, MAX_LOG_LINES, &lines))
            return "參數錯誤：lines 必須是 1 到 1000 的整數。";
        _snwprintf(args, cch, L"%ls %ld", t->command, lines);
        break;
    case ARG_ENABLED:
        if (!arguments || !json_get(*arguments, "enabled", &v) || !json_bool(v, &on))
            return "參數錯誤：需要 enabled，值為 true 或 false。";
        _snwprintf(args, cch, L"%ls %ls", t->command, on ? L"on" : L"off");
        break;
    default:
        _snwprintf(args, cch, L"%ls", t->command);
    }
    return NULL;
}

/* 執行工具並產生給 AI 看的文字，傳回是否為錯誤 */
static BOOL call_tool(const Tool *t, const Json *arguments, Buf *text)
{
    wchar_t args[32];
    char line[64];
    DWORD code = 0;
    BOOL error;
    BOOL control = !t->read_only && t->arg == ARG_NONE;     /* start / stop / restart */
    const char *problem = build_args(t, arguments, args, 32);

    if (problem) {
        put(text, problem);
        return TRUE;
    }
    switch (run_self(args, text, &code)) {
    case RUN_FAILED:
        sprintf(line, "無法執行指令，錯誤 %lu。", code);
        put(text, line);
        return TRUE;
    case RUN_TIMEOUT:
        put(text, "等待逾時。UAC 視窗可能還開著，使用者之後按「是」仍會執行。"
                  "請詢問使用者，並用 status 確認結果。\n");
        error = TRUE;
        break;
    default:
        /* 服務停止時 status 會傳回 EXIT_NOT_RUNNING，查詢本身是成功的 */
        error = code != EXIT_OK && !(t->read_only && code == EXIT_NOT_RUNNING);
        if (code == EXIT_NEED_ADMIN)
            put(text, "沒有取得系統管理員權限，動作沒有執行。不要自動重試，請先詢問使用者。\n");
    }
    /* 提權後的詳細訊息收不到，附上實際狀態才能判斷結果 */
    if (control) {
        put(text, "\n目前狀態：\n");
        run_self(L"status", text, &code);
    }
    return error;
}

/* ---- MCP ---- */

typedef struct {
    Json id;            /* 原樣傳回 */
    BOOL modern;
    Json params;
    BOOL has_params;
} Request;

static void begin_reply(Buf *b, const Json *id)
{
    put(b, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id)
        put_bytes(b, id->p, id->n);
    else
        put(b, "null");
}

static void put_error(Buf *b, const Json *id, int code, const char *message)
{
    begin_reply(b, id);
    put(b, ",\"error\":{\"code\":");
    put_number(b, code);
    put(b, ",\"message\":");
    put_quoted(b, message);
    put(b, "}}");
}

static void put_versions(Buf *b)
{
    size_t i;
    put(b, "[\"" VERSION_MODERN "\"");
    for (i = 0; i < LEGACY_COUNT; i++) {
        put(b, ",");
        put_quoted(b, LEGACY_VERSIONS[i]);
    }
    put(b, "]");
}

#define SERVER_INFO "{\"name\":\"hbservice\",\"version\":\"" HB_VERSION "\"}"

/* result 的開頭；呼叫端接著寫入欄位，最後以 "}}" 結束 */
static void begin_result(Buf *b, const Request *r)
{
    begin_reply(b, &r->id);
    put(b, ",\"result\":{");
    if (r->modern)
        put(b, "\"resultType\":\"complete\",\"_meta\":{\"" META_PREFIX "serverInfo\":" SERVER_INFO "},");
}

/* 工具清單只隨程式版本改變，但程式可能更新，所以只允許快取 5 分鐘 */
static void put_cache_hint(Buf *b, const Request *r)
{
    if (r->modern)
        put(b, ",\"ttlMs\":300000,\"cacheScope\":\"public\"");
}

static void reply_discover(Buf *b, const Request *r)
{
    begin_result(b, r);
    put(b, "\"supportedVersions\":");
    put_versions(b);
    put(b, ",\"capabilities\":{\"tools\":{}},\"instructions\":");
    put_quoted(b, INSTRUCTIONS);
    put_cache_hint(b, r);
    put(b, "}}");
}

/* 用戶端要求的版本有支援就照用，否則由它決定要不要接受我們提出的版本 */
static void reply_initialize(Buf *b, const Request *r)
{
    const char *version = LEGACY_VERSIONS[0];
    char asked[32];
    Json v;
    size_t i;

    if (!r->has_params || !json_get(r->params, "protocolVersion", &v) ||
        !json_string(v, asked, sizeof asked)) {
        put_error(b, &r->id, RPC_INVALID_PARAMS, "Missing protocolVersion");
        return;
    }
    if (strcmp(asked, "2025-03-26") == 0)
        version = "2024-11-05";     /* 它不認得更新的版本 */
    for (i = 0; i < LEGACY_COUNT; i++)
        if (strcmp(asked, LEGACY_VERSIONS[i]) == 0)
            version = LEGACY_VERSIONS[i];

    begin_result(b, r);
    put(b, "\"protocolVersion\":");
    put_quoted(b, version);
    put(b, ",\"capabilities\":{\"tools\":{}},\"serverInfo\":" SERVER_INFO ",\"instructions\":");
    put_quoted(b, INSTRUCTIONS);
    put(b, "}}");
}

static void reply_tools_list(Buf *b, const Request *r)
{
    size_t i;
    begin_result(b, r);
    put(b, "\"tools\":[");
    for (i = 0; i < TOOL_COUNT; i++) {
        const Tool *t = &TOOLS[i];
        put(b, i ? ",{\"name\":" : "{\"name\":");
        put_quoted(b, t->name);
        put(b, ",\"description\":");
        put_quoted(b, t->description);
        put(b, ",\"inputSchema\":{\"type\":\"object\",");
        if (t->arg == ARG_LINES) {
            put(b, "\"properties\":{\"lines\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":");
            put_number(b, MAX_LOG_LINES);
            put(b, ",\"default\":20,\"description\":\"要顯示的筆數\"}},");
        } else if (t->arg == ARG_ENABLED) {
            put(b, "\"properties\":{\"enabled\":{\"type\":\"boolean\","
                   "\"description\":\"true 開啟，false 關閉\"}},\"required\":[\"enabled\"],");
        }
        put(b, "\"additionalProperties\":false},\"annotations\":{\"readOnlyHint\":");
        put(b, t->read_only ? "true" : "false");
        put(b, ",\"destructiveHint\":");
        put(b, t->destructive ? "true" : "false");
        put(b, ",\"openWorldHint\":false}}");
    }
    put(b, "]");
    put_cache_hint(b, r);
    put(b, "}}");
}

static void reply_tools_call(Buf *b, const Request *r)
{
    char name[32];
    Json v, arguments;
    BOOL has_arguments, error;
    Buf text = { NULL, 0, 0 };
    size_t i;

    if (!r->has_params || !json_get(r->params, "name", &v)) {
        put_error(b, &r->id, RPC_INVALID_PARAMS, "Missing tool name");
        return;
    }
    if (!json_string(v, name, sizeof name))
        name[0] = '\0';
    for (i = 0; i < TOOL_COUNT; i++)
        if (strcmp(name, TOOLS[i].name) == 0)
            break;
    if (i == TOOL_COUNT) {
        put_error(b, &r->id, RPC_INVALID_PARAMS, "Unknown tool");
        return;
    }
    has_arguments = json_get(r->params, "arguments", &arguments);
    error = call_tool(&TOOLS[i], has_arguments ? &arguments : NULL, &text);
    while (text.len > 0 && (text.p[text.len - 1] == '\n' || text.p[text.len - 1] == '\r'))
        text.len--;

    begin_result(b, r);
    put(b, "\"content\":[{\"type\":\"text\",\"text\":");
    put_quoted_n(b, text.p, text.len);
    put(b, error ? "}],\"isError\":true}}" : "}],\"isError\":false}}");
    free(text.p);
}

/* 新版的要求在 _meta 帶有版本。不能接受時寫入錯誤並傳回 FALSE */
static BOOL check_version(Buf *b, Request *r)
{
    Json meta, v;
    char version[32];

    r->modern = r->has_params && json_get(r->params, "_meta", &meta) &&
                json_get(meta, META_PREFIX "protocolVersion", &v);
    if (!r->modern)
        return TRUE;
    if (!json_string(v, version, sizeof version) || strcmp(version, VERSION_MODERN) != 0) {
        begin_reply(b, &r->id);
        put(b, ",\"error\":{\"code\":");
        put_number(b, RPC_BAD_VERSION);
        put(b, ",\"message\":\"Unsupported protocol version\",\"data\":{\"supported\":");
        put_versions(b);
        put(b, ",\"requested\":");
        put_bytes(b, v.p, v.n);
        put(b, "}}}");
        return FALSE;
    }
    if (!json_get(meta, META_PREFIX "clientCapabilities", &v) || *v.p != '{') {
        put_error(b, &r->id, RPC_INVALID_PARAMS, "Missing clientCapabilities in _meta");
        return FALSE;
    }
    return TRUE;
}

/* 處理一個訊息；不需要回覆時 b 維持空白 */
static void handle_message(const char *line, size_t len, Buf *b)
{
    Request r;
    Json msg, v;
    char method[64];
    BOOL has_id, has_method;

    if ((len > 0 && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, (int)len, NULL, 0)) ||
        !json_parse(line, len, &msg)) {
        put_error(b, NULL, RPC_PARSE_ERROR, "Parse error");
        return;
    }
    ZeroMemory(&r, sizeof r);
    has_id = json_get(msg, "id", &r.id);
    has_method = json_get(msg, "method", &v) && *v.p == '"';
    if (*msg.p != '{' || (has_id && *r.id.p != '"' && *r.id.p != '-' && (*r.id.p < '0' || *r.id.p > '9'))) {
        put_error(b, NULL, RPC_INVALID_REQUEST, "Invalid request");
        return;
    }
    if (!has_method) {
        /* 我們不會送出要求，所以收到的回覆可以忽略 */
        if (!json_get(msg, "result", &v) && !json_get(msg, "error", &v))
            put_error(b, has_id ? &r.id : NULL, RPC_INVALID_REQUEST, "Invalid request");
        return;
    }
    if (!has_id)
        return;     /* 通知。要求是依序處理的，收到取消時該要求已經完成 */
    if (!json_string(v, method, sizeof method))
        method[0] = '\0';
    r.has_params = json_get(msg, "params", &r.params);
    if (!check_version(b, &r))
        return;

    if (strcmp(method, "server/discover") == 0) {
        if (r.modern)
            reply_discover(b, &r);
        else
            put_error(b, &r.id, RPC_INVALID_PARAMS, "Missing protocolVersion in _meta");
    } else if (strcmp(method, "initialize") == 0) {
        reply_initialize(b, &r);
    } else if (strcmp(method, "ping") == 0) {
        /* begin_result 在新版會以逗號結尾，但 ping 只存在於舊版 */
        begin_reply(b, &r.id);
        put(b, ",\"result\":{}}");
    } else if (strcmp(method, "tools/list") == 0) {
        reply_tools_list(b, &r);
    } else if (strcmp(method, "tools/call") == 0) {
        reply_tools_call(b, &r);
    } else {
        put_error(b, &r.id, RPC_NO_METHOD, "Method not found");
    }
}

/* 處理一行並送出回覆；用戶端已經離開時傳回 FALSE */
static BOOL handle_line(char *line, size_t len, BOOL too_long)
{
    Buf reply = { NULL, 0, 0 };
    BOOL ok = TRUE;

    if (len > 0 && line[len - 1] == '\r')
        len--;
    line[len] = '\0';
    if (too_long)
        put_error(&reply, NULL, RPC_INVALID_REQUEST, "Message too large");
    else if (len > 0)
        handle_message(line, len, &reply);
    if (reply.len > 0)
        ok = send_message(&reply);
    free(reply.p);
    return ok;
}

int mcp_main(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    char chunk[4096], *line;
    size_t len = 0;
    BOOL too_long = FALSE;
    DWORD mode, got, i;

    if (GetConsoleMode(in, &mode)) {
        out(L"mcp 是給 AI 工具使用的，不能直接在命令列操作。\n"
            L"請在 AI 工具的 MCP 設定中，把 command 設為 hbservice.exe，args 設為 mcp。\n");
        return EXIT_USAGE;
    }
    line = malloc(MAX_MESSAGE + 1);
    if (line == NULL)
        return EXIT_FAILED;
    /* 執行指令時不讓子程式繼承與用戶端的連線 */
    SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(GetStdHandle(STD_OUTPUT_HANDLE), HANDLE_FLAG_INHERIT, 0);

    while (ReadFile(in, chunk, sizeof chunk, &got, NULL) && got > 0) {
        for (i = 0; i < got; i++) {
            if (chunk[i] == '\n') {
                if (!handle_line(line, len, too_long)) {
                    free(line);
                    return EXIT_FAILED;
                }
                len = 0;
                too_long = FALSE;
            } else if (len < MAX_MESSAGE) {
                line[len++] = chunk[i];
            } else {
                too_long = TRUE;
            }
        }
    }
    free(line);
    return EXIT_OK;     /* 用戶端關閉連線 */
}

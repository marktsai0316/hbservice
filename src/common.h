#ifndef HB_COMMON_H
#define HB_COMMON_H

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 /* Windows 10 / Server 2016 */
#endif
#include <windows.h>
#include "version.h"     /* 由 Makefile 從 VERSION 產生 */

#define VERSION_TEXT L"" HB_VERSION

#define SERVICE_NAME    L"hbservice"
#define SERVICE_DISPLAY L"Heartbeat Beep Service"
#define SERVICE_DESC    L"每秒產生一次 heartbeat，並在本機登入者的桌面發出 beep 聲。"

/* 程式結束代碼 */
enum {
    EXIT_OK = 0,
    EXIT_FAILED = 1,
    EXIT_USAGE = 2,
    EXIT_NOT_RUNNING = 3,   /* status：服務未執行或未安裝 */
    EXIT_NEED_ADMIN = 5     /* 權限不足，或使用者取消 UAC */
};

#define PATH_LEN 1024

typedef struct {
    DWORD interval_ms;
    DWORD beep_freq;
    DWORD beep_ms;
    BOOL  usage_enabled;
} Config;

/* usage.c */
#define USAGE_MAX_DEVICES 8
#define USAGE_NAME_LEN    128

typedef enum { DEVICE_IGPU, DEVICE_DGPU, DEVICE_NPU } DeviceKind;

typedef struct {
    DeviceKind kind;
    BOOL       ok;          /* FALSE 代表沒有計數器資料 */
    double     percent;
    wchar_t    name[USAGE_NAME_LEN];
} UsageDevice;

typedef struct {
    BOOL        cpu_ok;
    double      cpu;
    wchar_t     cpu_name[USAGE_NAME_LEN];
    BOOL        ram_ok;
    double      ram;
    ULONGLONG   ram_used_mb, ram_total_mb;
    BOOL        devices_ok;
    int         count;
    UsageDevice devices[USAGE_MAX_DEVICES];
} Usage;

void usage_start(void);
void usage_stop(void);
void usage_latest(Usage *u);
void usage_print(const Usage *u);
const wchar_t *device_kind_name(DeviceKind kind);
void usage_ram_text(const Usage *u, wchar_t *buf, size_t cch);  /* 已使用 / 總量 */
int  usage_command(void);

/* util.c
 * 注意：格式字串中的寬字串一律用 %ls，各種 C runtime 的解讀才會一致。 */
void out(const wchar_t *fmt, ...);
void out_utf8(const char *text, int len);
void out_error(const wchar_t *what, DWORD err);
void log_to_console(BOOL enable);
void log_msg(const wchar_t *fmt, ...);
BOOL log_print_tail(DWORD lines);    /* 沒有 log 時傳回 FALSE */
BOOL get_exe_path(wchar_t *buf, DWORD cch);
void load_config(Config *cfg);
/* 設定檔中 [beep] 與 [osd] 的 enabled，每次都重新讀取 */
BOOL switch_is_on(const wchar_t *section);
BOOL switch_set(const wchar_t *section, BOOL on);
BOOL prepare_data_dir(void);
BOOL data_path(wchar_t *buf, size_t cch, const wchar_t *file);
BOOL write_heartbeat(ULONGLONG count, const Usage *u); /* u 可為 NULL */

typedef struct {
    ULONGLONG unix_time, count;
    DWORD     pid;
    BOOL      has_usage;    /* FALSE 代表服務沒有取得使用率 */
    Usage     usage;
} Heartbeat;

BOOL read_heartbeat(Heartbeat *hb);
ULONGLONG unix_now(void);

/* tone.c */
typedef struct Tone Tone;
Tone *tone_create(DWORD freq, DWORD ms);
HANDLE tone_ready_event(Tone *t);
void tone_pump(Tone *t);
void tone_beat(Tone *t);
void tone_destroy(Tone *t);

/* session.c */
BOOL spawn_as_user(HANDLE token, const wchar_t *args, HANDLE *process);

typedef struct {
    const wchar_t *label;   /* log 中的名稱 */
    HANDLE    process;
    HANDLE    beat;         /* auto-reset event，每次 heartbeat 觸發一次 */
    DWORD     session;
    ULONGLONG retry_at;     /* 在這個時間點之前不重新啟動 */
    DWORD     last_error;   /* 避免重複記錄同一個錯誤 */
} Helper;

/* 以 "<mode> <event 名稱> <options>" 執行 */
void helper_tick(Helper *h, const wchar_t *mode, const wchar_t *options);
void helper_stop(Helper *h);

/* OSD 視窗：不搶焦點、滑鼠可以穿透、不出現在工作列 */
#define OSD_EX_STYLE (WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | \
                      WS_EX_LAYERED | WS_EX_TRANSPARENT)

/* osd_unlock.c */
void osd_unlock_show(DWORD session);
int  osd_unlock_main(void);

/* osd_usage.c */
int  osd_usage_main(int argc, wchar_t **argv);

/* beeper.c */
void beep_loop(HANDLE beat, HANDLE stop, DWORD freq, DWORD ms, DWORD timeout_ms);
int  beeper_main(int argc, wchar_t **argv);

/* power.c */
void power_suspend(void);
void power_resume(void);

/* service.c */
int service_main_entry(void);
int console_main(DWORD seconds);

/* json.c：指向原文中的一個值，json_parse 成功後才能使用其他函式 */
typedef struct {
    const char *p;
    size_t      n;
} Json;

BOOL json_parse(const char *text, size_t len, Json *v);
BOOL json_get(Json object, const char *key, Json *v);
BOOL json_string(Json v, char *buf, size_t cch);    /* 放不下時傳回 FALSE */
BOOL json_bool(Json v, BOOL *value);
BOOL json_integer(Json v, long lo, long hi, long *value);

/* mcp.c */
int mcp_main(void);

/* scm.c */
int scm_install(void);
int scm_uninstall(void);
int scm_start(void);
int scm_stop(void);
int scm_restart(void);
int scm_status(void);
int heartbeat_command(void);

#endif

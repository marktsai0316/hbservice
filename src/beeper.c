/* 發聲程式：由服務在本機登入者的 session 中啟動。
 * 服務在 Session 0，直接呼叫 Beep() 使用者聽不到。 */
#include "common.h"
#include <stdlib.h>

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

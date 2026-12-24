/* 用 waveOut 播放提示音。
 * Windows 的音訊串流閒置約半秒就會停下，重新啟動要再花約 0.5 秒，
 * 所以 Beep() 或單次播放都會讓聲音忽早忽晚。
 * 這裡讓串流持續播放靜音，收到 heartbeat 時才放入提示音，延遲就會固定。 */
#include "common.h"
#include <math.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>

#define RATE      44100
#define BLOCKS    4
#define BLOCK_LEN (RATE / 50)   /* 20 ms */
#define AMPLITUDE 8000.0
#define PI        3.14159265358979323846

struct Tone {
    HWAVEOUT dev;
    HANDLE   ready;             /* 有區塊播完時觸發 */
    WAVEHDR  hdr[BLOCKS];
    short    block[BLOCKS][BLOCK_LEN];
    DWORD    freq, ms;
    int      stalled;           /* 連續幾次 heartbeat 都沒有區塊播完 */
    DWORD    pos, len;          /* pos == len 代表目前播放靜音 */
    short   *samples;
};

Tone *tone_create(DWORD freq, DWORD ms)
{
    DWORD i, fade = RATE / 200; /* 淡入淡出 5 ms，避免爆音 */
    Tone *t = calloc(1, sizeof *t);
    if (t == NULL)
        return NULL;
    t->freq = freq;
    t->ms = ms;
    t->len = t->pos = (DWORD)((ULONGLONG)RATE * ms / 1000);
    t->samples = malloc((t->len + 1) * sizeof(short));
    t->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (t->samples == NULL || t->ready == NULL) {
        tone_destroy(t);
        return NULL;
    }
    if (fade > t->len / 2)
        fade = t->len / 2;
    for (i = 0; i < t->len; i++) {
        DWORD edge = i < t->len - 1 - i ? i : t->len - 1 - i;
        double gain = edge < fade ? (double)edge / fade : 1.0;
        t->samples[i] = (short)(AMPLITUDE * gain * sin(2.0 * PI * freq * i / RATE));
    }
    return t;
}

HANDLE tone_ready_event(Tone *t)
{
    return t->ready;
}

static void close_device(Tone *t)
{
    int i;
    if (t->dev == NULL)
        return;
    waveOutReset(t->dev);
    for (i = 0; i < BLOCKS; i++)
        waveOutUnprepareHeader(t->dev, &t->hdr[i], sizeof t->hdr[i]);
    waveOutClose(t->dev);
    t->dev = NULL;
    t->stalled = 0;
}

static BOOL open_device(Tone *t)
{
    WAVEFORMATEX f;
    int i;
    ZeroMemory(&f, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 1;
    f.nSamplesPerSec = RATE;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 2;
    f.nAvgBytesPerSec = RATE * 2;
    if (waveOutOpen(&t->dev, WAVE_MAPPER, &f, (DWORD_PTR)t->ready, 0,
                    CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        t->dev = NULL;
        return FALSE;
    }
    ZeroMemory(t->hdr, sizeof t->hdr);
    for (i = 0; i < BLOCKS; i++) {
        t->hdr[i].lpData = (LPSTR)t->block[i];
        t->hdr[i].dwBufferLength = sizeof t->block[i];
        if (waveOutPrepareHeader(t->dev, &t->hdr[i], sizeof t->hdr[i]) != MMSYSERR_NOERROR) {
            close_device(t);
            return FALSE;
        }
    }
    return TRUE;
}

/* 把播完的區塊填入接下來的聲音（或靜音）再送出 */
void tone_pump(Tone *t)
{
    int i;
    for (i = 0; t->dev && i < BLOCKS; i++) {
        DWORD n = t->len - t->pos;
        if (t->hdr[i].dwFlags & WHDR_INQUEUE)
            continue;
        if (n > BLOCK_LEN)
            n = BLOCK_LEN;
        memset(t->block[i], 0, sizeof t->block[i]);
        memcpy(t->block[i], t->samples + t->pos, n * sizeof(short));
        t->pos += n;
        t->stalled = 0;
        if (waveOutWrite(t->dev, &t->hdr[i], sizeof t->hdr[i]) != MMSYSERR_NOERROR)
            close_device(t);    /* 例如拔掉耳機，下次 heartbeat 會重新開啟 */
    }
}

/* 收到 heartbeat：開始播放一聲提示音 */
void tone_beat(Tone *t)
{
    if (t->dev && ++t->stalled > 3)
        close_device(t);
    if (t->dev == NULL && !open_device(t)) {
        Beep(t->freq, t->ms);   /* 沒有可用的裝置，最後手段 */
        return;
    }
    t->pos = 0;
    tone_pump(t);
}

void tone_destroy(Tone *t)
{
    if (t == NULL)
        return;
    close_device(t);
    if (t->ready)
        CloseHandle(t->ready);
    free(t->samples);
    free(t);
}

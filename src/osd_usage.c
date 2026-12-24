/* 使用率 OSD：常駐在螢幕右上角，半透明的深色圓角底板。
 * 使用逐像素 alpha 的視窗，底板半透明，文字和長條不透明。 */
#include "common.h"
#include <math.h>
#include <stdlib.h>
#include <wchar.h>

/* 以 96 DPI 為準的尺寸 */
#define MARGIN     24
#define PAD        12       /* 底板內側的留白 */
#define RADIUS     10
#define PANEL_RGB  RGB(22, 24, 28)
#define PANEL_A    0.78
#define WIDTH      236
#define LABEL_W    46
#define VALUE_W    44
#define LINE_H     18
#define NAME_H     16
#define ROW_GAP    9
#define BAR_H      6

typedef struct {
    int    dpi;
    HFONT  strong, small;
    int    w, h;
    DWORD *px;              /* 預乘 alpha 的 BGRA */
} Canvas;

static int S(const Canvas *c, int v) { return MulDiv(v, c->dpi, 96); }

/* 依負載改變顏色；數字一定會顯示，不會只靠顏色區分 */
static COLORREF load_color(double percent)
{
    if (percent >= 85) return RGB(255, 92, 92);
    if (percent >= 60) return RGB(255, 190, 70);
    return RGB(64, 214, 160);
}

static void blend(DWORD *dst, COLORREF color, double a)
{
    double k = 1 - a;
    int b = (int)(GetBValue(color) * a + (*dst & 255) * k + 0.5);
    int g = (int)(GetGValue(color) * a + (*dst >> 8 & 255) * k + 0.5);
    int r = (int)(GetRValue(color) * a + (*dst >> 16 & 255) * k + 0.5);
    int alpha = (int)(255 * a + (*dst >> 24) * k + 0.5);
    *dst = (DWORD)alpha << 24 | (DWORD)r << 16 | (DWORD)g << 8 | (DWORD)b;
}

/* 兩端為圓形、邊緣平滑的長條 */
static void draw_bar(Canvas *c, double x0, double x1, double cy, double radius,
                     COLORREF color, double alpha)
{
    int x, y;
    for (y = (int)(cy - radius) - 1; y <= (int)(cy + radius) + 1; y++) {
        for (x = (int)x0 - 1; x <= (int)x1 + 1; x++) {
            double px = x + 0.5, py = y + 0.5 - cy, dx = 0, cover;
            if (x < 0 || y < 0 || x >= c->w || y >= c->h)
                continue;
            if (px < x0 + radius) dx = x0 + radius - px;
            else if (px > x1 - radius) dx = px - (x1 - radius);
            cover = radius + 0.5 - sqrt(dx * dx + py * py);
            if (cover > 0)
                blend(&c->px[y * c->w + x], color, (cover < 1 ? cover : 1) * alpha);
        }
    }
}

static void draw_text(HDC dc, HFONT font, const wchar_t *text,
                      int x, int y, int w, int h, UINT align)
{
    RECT rc = { x, y, x + w, y + h };
    SelectObject(dc, font);
    DrawTextW(dc, text, -1, &rc, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

/* 去掉名稱中的商標符號與時脈，例如 "Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz" */
static void short_name(wchar_t *dst, const wchar_t *src)
{
    static const wchar_t *const drop[] = { L"(R)", L"(TM)", L"(C)" };
    wchar_t *p, *end;
    size_t i;
    lstrcpynW(dst, src, USAGE_NAME_LEN);
    for (i = 0; i < sizeof drop / sizeof drop[0]; i++)
        while ((p = wcsstr(dst, drop[i])) != NULL)
            wmemmove(p, p + wcslen(drop[i]), wcslen(p + wcslen(drop[i])) + 1);
    if ((p = wcsstr(dst, L" @ ")) != NULL)
        *p = L'\0';
    end = dst + wcslen(dst);
    if (end - dst > 4 && wcscmp(end - 4, L" CPU") == 0)
        end[-4] = L'\0';
}

/* 第一輪畫文字（GDI），第二輪畫長條 */
static void draw_row(Canvas *c, HDC dc, int y, const wchar_t *label, const wchar_t *name,
                     BOOL ok, double percent)
{
    int left = S(c, PAD), right = c->w - S(c, PAD);
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    if (dc) {
        wchar_t value[16] = L"\x2013", text[USAGE_NAME_LEN];
        if (ok)
            _snwprintf(value, 15, L"%.0f%%", percent);
        short_name(text, name);
        draw_text(dc, c->strong, label, left, y, S(c, LABEL_W), S(c, LINE_H), DT_LEFT);
        draw_text(dc, c->strong, value, right - S(c, VALUE_W), y, S(c, VALUE_W), S(c, LINE_H), DT_RIGHT);
        draw_text(dc, c->small, text, left, y + S(c, LINE_H), right - left, S(c, NAME_H), DT_LEFT);
    } else {
        double x0 = left + S(c, LABEL_W), x1 = right - S(c, VALUE_W);
        double cy = y + S(c, LINE_H) / 2.0 + S(c, 1), radius = S(c, BAR_H) / 2.0;
        draw_bar(c, x0, x1, cy, radius, RGB(255, 255, 255), 0.22);
        if (ok && percent >= 0.5) {
            double fill = (x1 - x0) * percent / 100;
            draw_bar(c, x0, x0 + (fill > radius * 2 ? fill : radius * 2), cy, radius,
                     load_color(percent), 1);
        }
    }
}

static void draw_rows(Canvas *c, HDC dc, const Usage *u)
{
    int i, y = S(c, PAD), step = S(c, LINE_H) + S(c, NAME_H) + S(c, ROW_GAP);
    wchar_t ram[64];
    usage_ram_text(u, ram, 64);
    draw_row(c, dc, y, L"CPU", u->cpu_name, u->cpu_ok, u->cpu);
    y += step;
    draw_row(c, dc, y, L"RAM", ram, u->ram_ok, u->ram);
    for (i = 0; i < u->count; i++) {
        const UsageDevice *d = &u->devices[i];
        y += step;
        draw_row(c, dc, y, device_kind_name(d->kind), d->name, d->ok, d->percent);
    }
}

/* 把底板墊在已經畫好的內容下面 */
static void add_panel(Canvas *c)
{
    double r = S(c, RADIUS);
    int x, y;
    for (y = 0; y < c->h; y++) {
        for (x = 0; x < c->w; x++) {
            DWORD *px = &c->px[y * c->w + x], top = *px, under = 0;
            double dx = fmax(fmax(r - (x + 0.5), x + 0.5 - (c->w - r)), 0);
            double dy = fmax(fmax(r - (y + 0.5), y + 0.5 - (c->h - r)), 0);
            double cover = fmin(fmax(r + 0.5 - sqrt(dx * dx + dy * dy), 0), 1);
            int shift, k = 255 - (int)(top >> 24);
            blend(&under, PANEL_RGB, cover * PANEL_A);
            *px = 0;
            for (shift = 0; shift < 32; shift += 8)
                *px |= ((top >> shift & 255) + (under >> shift & 255) * k / 255) << shift;
        }
    }
}

static void render(HWND hwnd, Canvas *c, const Usage *u)
{
    BITMAPINFO bi;
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    RECT work = { 0, 0, 0, 0 };
    POINT pos, origin = { 0, 0 };
    SIZE size;
    HBITMAP bmp;
    HGDIOBJ old_bmp, old_font;
    void *bits;
    HDC dc = CreateCompatibleDC(NULL);
    int i, rows = 2 + u->count;

    c->w = S(c, WIDTH) + S(c, PAD) * 2;
    c->h = rows * (S(c, LINE_H) + S(c, NAME_H)) + (rows - 1) * S(c, ROW_GAP) + S(c, PAD) * 2;
    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = c->w;
    bi.bmiHeader.biHeight = -c->h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (dc == NULL || bmp == NULL) {
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        return;
    }
    c->px = bits;
    old_bmp = SelectObject(dc, bmp);
    old_font = GetCurrentObject(dc, OBJ_FONT);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);

    /* GDI 不會寫 alpha；白字畫在黑底上，亮度就是 alpha */
    draw_rows(c, dc, u);
    GdiFlush();
    for (i = 0; i < c->w * c->h; i++) {
        DWORD v = c->px[i] >> 8 & 255;
        c->px[i] = v * 0x01010101u;
    }
    draw_rows(c, NULL, u);
    add_panel(c);

    /* 每次都重新定位，工作列或解析度改變也會跟上 */
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    pos.x = work.right - S(c, MARGIN) - c->w;
    pos.y = work.top + S(c, MARGIN);
    size.cx = c->w;
    size.cy = c->h;
    UpdateLayeredWindow(hwnd, NULL, &pos, &size, dc, &origin, 0, &bf, ULW_ALPHA);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    SelectObject(dc, old_font);
    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

static HFONT make_font(const Canvas *c, int px, int weight)
{
    return CreateFontW(-S(c, px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                       DEFAULT_PITCH, L"Segoe UI");
}

/* osd-usage <event 名稱> <逾時毫秒>（內部使用）
 * 每次 heartbeat 重新讀取 heartbeat.txt；逾時代表服務已停止或卡住，就結束 */
int osd_usage_main(int argc, wchar_t **argv)
{
    WNDCLASSW wc;
    Canvas c;
    HANDLE beat;
    HWND hwnd;
    HDC screen;
    DWORD timeout;
    ULONGLONG last;

    if (argc != 4)
        return EXIT_USAGE;
    timeout = wcstoul(argv[3], NULL, 10);
    beat = OpenEventW(SYNCHRONIZE, FALSE, argv[2]);
    if (beat == NULL)
        return EXIT_FAILED;

    SetProcessDPIAware();
    ZeroMemory(&c, sizeof c);
    screen = GetDC(NULL);
    c.dpi = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(NULL, screen);
    c.strong = make_font(&c, 14, FW_SEMIBOLD);
    c.small = make_font(&c, 12, FW_NORMAL);

    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"hbservice_usage";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(OSD_EX_STYLE, wc.lpszClassName, L"hbservice usage", WS_POPUP,
                           0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    if (hwnd == NULL)
        return EXIT_FAILED;

    last = GetTickCount64();
    for (;;) {
        ULONGLONG idle = GetTickCount64() - last;
        DWORD r;
        MSG msg;
        if (idle >= timeout)
            break;
        r = MsgWaitForMultipleObjects(1, &beat, FALSE, timeout - (DWORD)idle, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) {
            Heartbeat hb;
            last = GetTickCount64();
            if (read_heartbeat(&hb) && hb.has_usage)
                render(hwnd, &c, &hb.usage);
            else
                ShowWindow(hwnd, SW_HIDE);
        } else if (r == WAIT_FAILED) {
            break;
        }
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    DestroyWindow(hwnd);
    CloseHandle(beat);
    return EXIT_OK;
}

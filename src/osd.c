/* 解除鎖定時，在螢幕左上角短暫顯示文字 */
#include "common.h"
#include <wtsapi32.h>

#define OSD_TEXT        L"Unlocked Screen"
#define OSD_MS          3000
#define DESKTOP_WAIT_MS 5000

/* 由服務呼叫 */
void osd_show(DWORD session)
{
    HANDLE token, process;
    BOOL ok = WTSQueryUserToken(session, &token);
    if (ok) {
        DWORD err;
        ok = spawn_as_user(token, L"osd", &process);
        err = GetLastError();
        CloseHandle(token);
        SetLastError(err);
    }
    if (ok)
        CloseHandle(process);
    else
        log_msg(L"無法在 session %lu 顯示 OSD，錯誤 %lu", session, GetLastError());
}

/* 剛解除鎖定時畫面可能還停在鎖定桌面，等切回來才開始計時。
 * 一般使用者沒有權限開啟鎖定桌面，所以能開啟就代表已經切回。 */
static void wait_for_desktop(void)
{
    ULONGLONG end = GetTickCount64() + DESKTOP_WAIT_MS;
    HDESK desk;
    while ((desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS)) == NULL &&
           GetTickCount64() < end)
        Sleep(50);
    if (desk)
        CloseDesktop(desk);
}

static LRESULT CALLBACK osd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT rc;
        HDC dc = BeginPaint(hwnd, &ps);
        GetClientRect(hwnd, &rc);
        SelectObject(dc, (HFONT)GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, OSD_TEXT, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* osd（內部使用） */
int osd_main(void)
{
    WNDCLASSW wc;
    RECT work = { 0, 0, 0, 0 };
    SIZE text = { 0, 0 };
    HFONT font;
    HWND hwnd;
    HDC dc;
    MSG msg;
    int dpi, margin, pad;

    wait_for_desktop();
    SetProcessDPIAware();
    dc = GetDC(NULL);
    dpi = GetDeviceCaps(dc, LOGPIXELSY);
    font = CreateFontW(-MulDiv(24, dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SelectObject(dc, font);
    GetTextExtentPoint32W(dc, OSD_TEXT, lstrlenW(OSD_TEXT), &text);
    ReleaseDC(NULL, dc);
    margin = MulDiv(24, dpi, 96);
    pad = MulDiv(16, dpi, 96);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);    /* 避開工作列 */

    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = osd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hbrBackground = CreateSolidBrush(RGB(32, 32, 32));
    wc.lpszClassName = L"hbservice_osd";
    RegisterClassW(&wc);

    /* 不搶焦點、滑鼠可以穿透、不出現在工作列 */
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                           WS_EX_LAYERED | WS_EX_TRANSPARENT,
                           wc.lpszClassName, OSD_TEXT, WS_POPUP,
                           work.left + margin, work.top + margin,
                           text.cx + pad * 2, text.cy + pad, NULL, NULL, wc.hInstance, NULL);
    if (hwnd == NULL)
        return EXIT_FAILED;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)font);
    SetLayeredWindowAttributes(hwnd, 0, 225, LWA_ALPHA);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(hwnd);
    if (!SetTimer(hwnd, 1, OSD_MS, NULL))
        return EXIT_FAILED;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    return EXIT_OK;
}

#include "logic.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static int write_dib(const wchar_t* path, HDC mem, HBITMAP bm, int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    BITMAPINFOHEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.biSize = sizeof(bi);
    bi.biWidth = w;
    bi.biHeight = h;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    int stride = w * 4;
    BYTE* bits = (BYTE*)malloc((size_t)stride * h);
    if (!bits) return 0;
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader = bi;
    if (!GetDIBits(mem, bm, 0, h, bits, &info, DIB_RGB_COLORS)) {
        free(bits);
        return 0;
    }
    BITMAPFILEHEADER fh;
    memset(&fh, 0, sizeof(fh));
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(bi);
    fh.bfSize = fh.bfOffBits + stride * h;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { free(bits); return 0; }
    DWORD wr = 0;
    WriteFile(f, &fh, sizeof(fh), &wr, NULL);
    WriteFile(f, &bi, sizeof(bi), &wr, NULL);
    WriteFile(f, bits, stride * h, &wr, NULL);
    CloseHandle(f);
    free(bits);
    return 1;
}

static int capture_rect(const wchar_t* path, int x, int y, int w, int h) {
    HDC scr = GetDC(NULL);
    HDC mem = CreateCompatibleDC(scr);
    HBITMAP bm = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    BitBlt(mem, 0, 0, w, h, scr, x, y, SRCCOPY);
    SelectObject(mem, old);
    int ok = write_dib(path, mem, bm, w, h);
    DeleteObject(bm);
    DeleteDC(mem);
    ReleaseDC(NULL, scr);
    return ok;
}

int save_screen_bmp(const wchar_t* path) {
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    return capture_rect(path, 0, 0, w, h);
}

static int looks_like_wallpaper(HDC dc, int w, int h) {
    COLORREF c = GetPixel(dc, w / 2, h / 2);
    if (c == CLR_INVALID) return 1;
    int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    if (r + g + b < 12) return 1;
    return b > 150 && b > r + 40 && g > 70;
}

int save_dc_bmp(const wchar_t* path, HDC mem, HBITMAP bm, int w, int h) {
    return write_dib(path, mem, bm, w, h);
}

int save_window_bmp(HWND hwnd, const wchar_t* path) {
    RECT r;
    if (!GetWindowRect(hwnd, &r)) return 0;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w < 8 || h < 8) return 0;
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    HDC scr = GetDC(NULL);
    HDC mem = CreateCompatibleDC(scr);
    HBITMAP bm = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    // Screen pixels keep the real rounded region. PrintWindow fills the
    // rectangle and hides the corners.
    BitBlt(mem, 0, 0, w, h, scr, r.left, r.top, SRCCOPY);
    if (looks_like_wallpaper(mem, w, h)) PrintWindow(hwnd, mem, 2);
    int ok = 0;
    if (!looks_like_wallpaper(mem, w, h)) ok = write_dib(path, mem, bm, w, h);
    SelectObject(mem, old);
    DeleteObject(bm);
    DeleteDC(mem);
    ReleaseDC(NULL, scr);
    if (ok) return 1;
    return capture_rect(path, r.left, r.top, w, h);
}

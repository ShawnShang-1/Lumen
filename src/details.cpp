#include "ui.h"
#include <stdio.h>

static const wchar_t* kSans = L"Segoe UI";

static int dp(int px) { return scale_px(px, ui_dpi()); }

static void fill(HDC hdc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(hdc, &r, b);
    DeleteObject(b);
}

static void text(HDC hdc, RECT r, const wchar_t* s, const wchar_t* face, int px, int wt, COLORREF c, UINT fmt) {
    HFONT f = ui_make_font(face, px, wt, CLEARTYPE_QUALITY);
    HGDIOBJ old = SelectObject(hdc, f);
    SetTextColor(hdc, c);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, s ? s : L"", -1, &r, fmt | DT_NOPREFIX | DT_SINGLELINE);
    SelectObject(hdc, old);
}

static void hit(Hit* hits, int* n, RECT r, int id) {
    if (*n < 48) { hits[*n].rc = r; hits[*n].id = id; (*n)++; }
}

static void round_edge(HDC hdc, RECT rc, COLORREF c) {
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ old = SelectObject(hdc, pen);
    HGDIOBJ br = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, 1, 1, rc.right - 1, rc.bottom - 1, 28, 28);
    SelectObject(hdc, br);
    SelectObject(hdc, old);
    DeleteObject(pen);
}

static void close_x(HDC hdc, RECT rc, Hit* hits, int* n, COLORREF c) {
    RECT r = {rc.right - dp(32), dp(8), rc.right - dp(8), dp(28)};
    hit(hits, n, r, 10);
    text(hdc, r, L"\u00D7", kSans, dp(16), FW_NORMAL, c, DT_CENTER | DT_VCENTER);
}

// Capsule progress bar. pct is 0..100; negative hides the fill.
static void bar(HDC hdc, RECT r, double pct, COLORREF track, COLORREF fillc) {
    int h = r.bottom - r.top;
    if (h < 2) return;
    int rad = h;
    HBRUSH tb = CreateSolidBrush(track);
    HPEN tp = CreatePen(PS_SOLID, 1, track);
    HGDIOBJ ob = SelectObject(hdc, tb);
    HGDIOBJ op = SelectObject(hdc, tp);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(tb);
    DeleteObject(tp);

    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int span = r.right - r.left;
    int fw = (int)(span * pct / 100.0 + 0.5);
    if (fw < 1) return;
    if (fw < h) fw = h; // keep round cap visible for tiny values
    if (fw > span) fw = span;
    RECT fr = {r.left, r.top, r.left + fw, r.bottom};
    HBRUSH fb = CreateSolidBrush(fillc);
    HPEN fp = CreatePen(PS_SOLID, 1, fillc);
    ob = SelectObject(hdc, fb);
    op = SelectObject(hdc, fp);
    RoundRect(hdc, fr.left, fr.top, fr.right, fr.bottom, rad, rad);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(fb);
    DeleteObject(fp);
}

int details_light_theme() {
    HKEY key;
    DWORD val = 1, sz = sizeof(val), type = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return 1;
    if (RegQueryValueExW(key, L"AppsUseLightTheme", NULL, &type, (LPBYTE)&val, &sz) != ERROR_SUCCESS)
        val = 1;
    RegCloseKey(key);
    return val != 0;
}

void paint_details(HDC hdc, RECT rc, int module, const Sample* s, const History* h,
                   const ProcRow* procsIn, int nprocs, Hit* hits, int* nHits) {
    (void)module; (void)h; (void)procsIn; (void)nprocs;
    *nHits = 0;

    const int light = details_light_theme();
    // Warm light panel like the reference; dark follows Windows 11 flyout tones.
    COLORREF bg = light ? RGB(250, 249, 247) : RGB(44, 44, 44);
    COLORREF label = light ? RGB(90, 90, 90) : RGB(180, 180, 180);
    COLORREF value = light ? RGB(28, 28, 28) : RGB(245, 245, 245);
    COLORREF mut = light ? RGB(150, 148, 144) : RGB(140, 140, 140);
    COLORREF sep = light ? RGB(232, 230, 226) : RGB(64, 64, 64);
    COLORREF edge = light ? RGB(210, 208, 204) : RGB(70, 70, 70);
    COLORREF track = light ? RGB(228, 226, 222) : RGB(70, 70, 70);
    COLORREF fillc = light ? RGB(120, 130, 145) : RGB(140, 150, 165);

    fill(hdc, rc, bg);
    close_x(hdc, rc, hits, nHits, mut);

    double cpu = s && s->ready ? shown_cpu(s) : -1;
    double gpu = s ? s->gpu : -1;
    double mem = s && s->ready ? s->memPct : -1;
    double ctemp = s ? s->cpuTemp : -1;
    double gtemp = s ? s->gpuTemp : -1;

    const wchar_t* rows[5] = {
        L"CPU \u5360\u7528",
        L"GPU \u5360\u7528",
        L"\u5185\u5b58\u5360\u7528",
        L"CPU \u6e29\u5ea6",
        L"GPU \u6e29\u5ea6"
    };
    wchar_t vals[5][16];
    fmt_pct(vals[0], 16, cpu);
    fmt_pct(vals[1], 16, gpu);
    fmt_pct(vals[2], 16, mem);
    fmt_temp(vals[3], 16, ctemp);
    fmt_temp(vals[4], 16, gtemp);
    double pcts[5] = {cpu, gpu, mem, -1, -1};

    int left = dp(22);
    int right = rc.right - dp(22);
    int top = dp(36);
    int bottom = rc.bottom - dp(18);
    int rowH = (bottom - top) / 5;
    if (rowH < dp(36)) rowH = dp(36);

    int labelW = dp(88);
    int valueW = dp(52);
    int barH = dp(6);
    if (barH < 4) barH = 4;

    for (int i = 0; i < 5; i++) {
        int y0 = top + i * rowH;
        int y1 = y0 + rowH;
        RECT lab = {left, y0, left + labelW, y1};
        RECT val = {right - valueW, y0, right, y1};
        text(hdc, lab, rows[i], kSans, dp(14), FW_NORMAL, label, DT_LEFT | DT_VCENTER);
        text(hdc, val, vals[i], kSans, dp(14), FW_SEMIBOLD, value, DT_RIGHT | DT_VCENTER);

        if (i < 3) {
            int bx0 = left + labelW + dp(10);
            int bx1 = right - valueW - dp(10);
            if (bx1 > bx0 + dp(24)) {
                int mid = (y0 + y1) / 2;
                RECT br = {bx0, mid - barH / 2, bx1, mid - barH / 2 + barH};
                bar(hdc, br, pcts[i], track, fillc);
            }
        }

        if (i + 1 < 5) {
            RECT line = {left, y1 - 1, right, y1};
            fill(hdc, line, sep);
        }
    }

    round_edge(hdc, rc, edge);
}

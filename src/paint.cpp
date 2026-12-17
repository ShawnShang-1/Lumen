#include "ui.h"

static int g_dpi = 96;
void ui_set_dpi(int dpi) { if (dpi >= 96) g_dpi = dpi; }
int ui_dpi() { return g_dpi; }

static UiPrefs g_prefs = {
    {1, 1, 1, 1, 1},
    {1, 1, 1, 1, 1},
    0, 1, 100, 100, -1, 0
};
UiPrefs* ui_prefs() { return &g_prefs; }

static int scaled_user(int px, int pct) {
    if (pct < 60) pct = 60;
    if (pct > 180) pct = 180;
    return scale_px((px * pct + 50) / 100, g_dpi);
}
static const wchar_t* kSans = L"Segoe UI";

enum { kFontCacheN = 48 };
struct FontCacheEntry {
    wchar_t face[32];
    int px;
    int weight;
    int quality;
    HFONT font;
};
static FontCacheEntry g_fontCache[kFontCacheN];
static int g_fontCacheN = 0;

HFONT ui_make_font(const wchar_t* face, int px, int weight, int quality) {
    if (!face || !face[0]) face = kSans;
    if (px < 1) px = 1;
    if (px > 96) px = 96;
    for (int i = 0; i < g_fontCacheN; i++) {
        if (g_fontCache[i].px == px && g_fontCache[i].weight == weight &&
            g_fontCache[i].quality == quality && !wcscmp(g_fontCache[i].face, face))
            return g_fontCache[i].font;
    }
    HFONT f = CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, quality,
                          DEFAULT_PITCH | FF_DONTCARE, face);
    if (!f) return 0;
    if (g_fontCacheN < kFontCacheN) {
        FontCacheEntry* e = &g_fontCache[g_fontCacheN++];
        lstrcpynW(e->face, face, 32);
        e->px = px;
        e->weight = weight;
        e->quality = quality;
        e->font = f;
    }
    return f;
}

void ui_reset_fonts() {
    for (int i = 0; i < g_fontCacheN; i++) {
        if (g_fontCache[i].font) DeleteObject(g_fontCache[i].font);
        g_fontCache[i].font = 0;
    }
    g_fontCacheN = 0;
}

HFONT ui_font(int, int px, int weight) {
    return ui_make_font(kSans, px, weight, CLEARTYPE_QUALITY);
}

static HFONT make_font(const wchar_t* face, int px, int weight, int quality) {
    return ui_make_font(face, px, weight, quality);
}

static void fill(HDC hdc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(hdc, &r, b);
    DeleteObject(b);
}

static void text_at(HDC hdc, RECT r, const wchar_t* s, const wchar_t* face, int px, int weight,
                    COLORREF c, UINT fmt, int quality) {
    HFONT f = make_font(face, px, weight, quality);
    HGDIOBJ old = SelectObject(hdc, f);
    SetTextColor(hdc, c);
    SetBkMode(hdc, TRANSPARENT);
    DrawTextW(hdc, s ? s : L"", -1, &r, fmt | DT_NOPREFIX | DT_SINGLELINE);
    SelectObject(hdc, old);
    // Fonts stay in the cache; do not DeleteObject here.
}

static void text_halo(HDC hdc, RECT r, const wchar_t* s, const wchar_t* face, int px, int weight,
                     COLORREF fillc, COLORREF edge, UINT fmt, int quality) {
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            if (!dx && !dy) continue;
            RECT o = r;
            OffsetRect(&o, dx, dy);
            text_at(hdc, o, s, face, px, weight, edge, fmt, quality);
        }
    }
    text_at(hdc, r, s, face, px, weight, fillc, fmt, quality);
}

struct Metric {
    const wchar_t* cap;
    wchar_t val[16];
    double amt;
};

static void load_metrics(const Sample* s, Metric m[5]) {
    double cpu = s->ready ? shown_cpu(s) : -1;
    double gpu = s->gpu;
    double mem = s->ready ? s->memPct : -1;
    const wchar_t* caps[5] = {L"CPU", L"GPU", L"MEM", L"CPU", L"GPU"};
    double vals[5] = {cpu, gpu, mem, s->cpuTemp, s->gpuTemp};
    for (int i = 0; i < 5; i++) {
        m[i].cap = caps[i];
        m[i].amt = (i < 3) ? vals[i] : -1;
        if (i < 3) fmt_pct(m[i].val, 16, vals[i]);
        else fmt_temp(m[i].val, 16, vals[i]);
    }
}

static COLORREF ink_for(COLORREF bg, int strong) {
    int light = text_is_light(GetRValue(bg), GetGValue(bg), GetBValue(bg));
    if (strong) return light ? RGB(244, 244, 246) : RGB(28, 28, 30);
    int r, g, b;
    muted_rgb(light, &r, &g, &b);
    return RGB(r, g, b);
}

static void metric_cap(wchar_t* o, int n, const Metric* m, int i) {
    o[0] = 0;
    wappend(o, n, m[i].cap);
    if (i >= 3) wappend(o, n, L"\u00B0");
}
static int dp(int px) { return scale_px(px, g_dpi); }

static int usage_count(const int* show) {
    int n = 0;
    for (int i = 0; i < 3; i++) if (show[i]) n++;
    return n;
}
static int temp_count(const int* show) {
    int n = 0;
    if (show[3]) n++;
    if (show[4]) n++;
    return n;
}

int ui_quiet_width() {
    UiPrefs* p = ui_prefs();
    int pct = p->deskScale;
    int col = scaled_user(28, pct);
    int gap = scaled_user(4, pct);
    int tempW = scaled_user(52, pct);
    int pad = scaled_user(2, pct);
    int nu = usage_count(p->desk);
    int nt = temp_count(p->desk);
    int content = pad;
    if (nu) content += nu * col + (nu - 1) * gap;
    if (nt) content += (nu ? scaled_user(8, pct) : 0) + tempW;
    content += pad;
    int minw = scaled_user(48, pct);
    if (content < minw) content = minw;
    // Return logical pixels; caller applies DPI. scaled_user already applied DPI.
    int dpi = g_dpi > 0 ? g_dpi : 96;
    return (content * 96 + dpi / 2) / dpi;
}

int ui_bar_height() {
    int pct = ui_prefs()->gameScale;
    int capPx = scaled_user(13, pct);
    int valPx = scaled_user(18, pct);
    // Two lines plus outline and padding. The old 36px bar cut the bottom of the values.
    int need = capPx + valPx + scaled_user(18, pct);
    int logical_dpi = g_dpi > 0 ? g_dpi : 96;
    int logical = (need * 96 + logical_dpi / 2) / logical_dpi;
    if (logical < 44) logical = 44;
    return logical;
}

static void widget_quiet(HDC hdc, RECT rc, const Metric* m, COLORREF ink, COLORREF mut) {
    UiPrefs* pref = ui_prefs();
    int pct = pref->deskScale;
    int h = rc.bottom - rc.top;
    int col = scaled_user(28, pct);
    int gap = scaled_user(4, pct);
    int tempW = scaled_user(52, pct);
    int pad = scaled_user(2, pct);
    int nu = usage_count(pref->desk);
    int nt = temp_count(pref->desk);
    int content = pad;
    if (nu) content += nu * col + (nu - 1) * gap;
    if (nt) content += (nu ? scaled_user(8, pct) : 0) + tempW;
    content += pad;
    int x = rc.right - content + pad;
    if (x < pad) x = pad;
    int topLine = scaled_user(2, 100);
    int capPx = scaled_user(10, pct);
    int valPx = scaled_user(13, pct);
    int tempPx = scaled_user(12, pct);
    int lineGap = scaled_user(6, pct);
    int capH = capPx + scaled_user(2, pct);
    int valH = valPx + scaled_user(2, pct);
    int block = capH + lineGap + valH;
    int top = topLine + (h - topLine - block) / 2;
    if (top < topLine + scaled_user(2, 100)) top = topLine + scaled_user(2, 100);
    int drawn = 0;
    for (int i = 0; i < 3; i++) {
        if (!pref->desk[i]) continue;
        RECT cr = {x, top, x + col, top + capH};
        RECT vr = {x, top + capH + lineGap, x + col, top + block};
        text_at(hdc, cr, m[i].cap, kSans, capPx, FW_NORMAL, mut, DT_CENTER | DT_VCENTER, CLEARTYPE_QUALITY);
        text_at(hdc, vr, m[i].val, kSans, valPx, FW_NORMAL, ink, DT_CENTER | DT_VCENTER, CLEARTYPE_QUALITY);
        x += col + gap;
        drawn++;
    }
    if (drawn) x -= gap;
    if (nt) {
        if (drawn) x += scaled_user(8, pct);
        int row = 0;
        for (int i = 0; i < 2; i++) {
            if (!pref->desk[3 + i]) continue;
            wchar_t cap[16];
            metric_cap(cap, 16, m, 3 + i);
            // Same boxes as the label row and the percentage row, so the two
            // temperature lines sit on those lines. Labels use the label size.
            int y0 = (row == 0) ? top : (top + capH + lineGap);
            int y1 = (row == 0) ? (top + capH) : (top + block);
            int labelPx = capPx;
            int numPx = (row == 0) ? capPx : valPx;
            RECT lr = {x, y0, x + tempW, y1};
            text_at(hdc, lr, cap, kSans, labelPx, FW_NORMAL, mut, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
            SIZE sz;
            sz.cx = 0;
            sz.cy = 0;
            HFONT f = make_font(kSans, labelPx, FW_NORMAL, CLEARTYPE_QUALITY);
            HGDIOBJ oldf = SelectObject(hdc, f);
            GetTextExtentPoint32W(hdc, cap, lstrlenW(cap), &sz);
            SelectObject(hdc, oldf);
            int nx = x + sz.cx + scaled_user(6, pct);
            RECT nr = {nx, y0, x + tempW, y1};
            text_at(hdc, nr, m[3 + i].val, kSans, numPx, FW_NORMAL, ink, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
            row++;
        }
        x += tempW;
        drawn++;
    }
}

void paint_widget(HDC hdc, RECT rc, const Sample* s, COLORREF bg) {
    fill(hdc, rc, bg);
    Metric m[5];
    load_metrics(s, m);
    COLORREF ink = ink_for(bg, 1);
    COLORREF mut = ink_for(bg, 0);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w < 40 || h < 8) return;
    widget_quiet(hdc, rc, m, ink, mut);
}

void paint_overlay(HDC hdc, RECT rc, const Sample* s, int alphaPass) {
    COLORREF ink = RGB(255, 255, 255);
    COLORREF mut = RGB(236, 236, 238);
    Metric m[5];
    load_metrics(s, m);
    int q = alphaPass ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (!alphaPass) fill(hdc, rc, RGB(16, 16, 18));
    {
        UiPrefs* pref = ui_prefs();
        int pct = pref->gameScale;
        int bw = scaled_user(64, pct);
        int gap = scaled_user(14, pct);
        int capPx = scaled_user(13, pct);
        int valPx = scaled_user(18, pct);
        int ids[6];
        int n = 0;
        if (pref->fpsGame) ids[n++] = 5;
        for (int i = 0; i < 5; i++) if (pref->game[i]) ids[n++] = i;
        if (n == 0) return;
        int cluster = n * bw + (n - 1) * gap;
        int x0 = (w - cluster) / 2;
        if (x0 < 8) x0 = 8;
        COLORREF edge = RGB(16, 16, 16);
        for (int k = 0; k < n; k++) {
            int i = ids[k];
            int x = x0 + k * (bw + gap);
            wchar_t capn[16], val[16];
            if (i == 5) {
                lstrcpynW(capn, L"FPS", 16);
                if (pref->fps >= 0) swprintf(val, 16, L"%.0f", pref->fps);
                else lstrcpynW(val, L"\u2014", 16);
            } else {
                metric_cap(capn, 16, m, i);
                lstrcpynW(val, m[i].val, 16);
            }
            int pad = scaled_user(4, pct);
            int lineGap = scaled_user(3, pct);
            int capH = capPx + scaled_user(4, pct);
            int valH = valPx + scaled_user(6, pct);
            int block = capH + lineGap + valH;
            int top = (h - block) / 2;
            if (top < pad) top = pad;
            RECT cr = {x, top, x + bw, top + capH};
            RECT vr = {x, top + capH + lineGap, x + bw, top + block};
            if (vr.bottom > h - 2) vr.bottom = h - 2;
            text_halo(hdc, cr, capn, kSans, capPx, FW_SEMIBOLD, ink, edge, DT_CENTER | DT_VCENTER, q);
            text_halo(hdc, vr, val, kSans, valPx, FW_SEMIBOLD, ink, edge, DT_CENTER | DT_VCENTER, q);
        }
        return;
}
}

static void hit(Hit* hits, int* n, RECT r, int id) {
    if (*n < 48) { hits[*n].rc = r; hits[*n].id = id; (*n)++; }
}

static void check_row(HDC hdc, RECT r, const wchar_t* label, int on, COLORREF ink, COLORREF mut, Hit* hits, int* nh, int id) {
    int box = dp(16);
    int y = r.top + (r.bottom - r.top - box) / 2;
    RECT b = {r.left, y, r.left + box, y + box};
    HPEN pen = CreatePen(PS_SOLID, 1, on ? ink : RGB(176, 174, 170));
    HBRUSH br = CreateSolidBrush(on ? ink : RGB(250, 249, 247));
    HGDIOBJ op = SelectObject(hdc, pen);
    HGDIOBJ ob = SelectObject(hdc, br);
    RoundRect(hdc, b.left, b.top, b.right, b.bottom, dp(4), dp(4));
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(br);
    DeleteObject(pen);
    if (on) {
        HPEN tick = CreatePen(PS_SOLID, dp(2) > 1 ? dp(2) : 2, RGB(250, 249, 247));
        HGDIOBJ ot = SelectObject(hdc, tick);
        MoveToEx(hdc, b.left + dp(3), b.top + dp(8), NULL);
        LineTo(hdc, b.left + dp(7), b.top + dp(12));
        LineTo(hdc, b.left + dp(13), b.top + dp(4));
        SelectObject(hdc, ot);
        DeleteObject(tick);
    }
    RECT t = {b.right + dp(10), r.top, r.right, r.bottom};
    text_at(hdc, t, label, kSans, dp(15), FW_NORMAL, ink, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    hit(hits, nh, r, id);
    (void)mut;
}

static void size_row(HDC hdc, RECT r, const wchar_t* label, int pct, COLORREF ink, COLORREF mut, Hit* hits, int* nh, int minusId, int plusId) {
    RECT lab = {r.left, r.top, r.left + dp(150), r.bottom};
    text_at(hdc, lab, label, kSans, dp(15), FW_NORMAL, ink, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    int bw = dp(32);
    int bh = dp(28);
    int y = r.top + (r.bottom - r.top - bh) / 2;
    RECT minus = {r.right - dp(150), y, r.right - dp(150) + bw, y + bh};
    RECT plus = {r.right - bw, y, r.right, y + bh};
    RECT val = {minus.right, r.top, plus.left, r.bottom};
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(210, 208, 204));
    HGDIOBJ op = SelectObject(hdc, pen);
    HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, minus.left, minus.top, minus.right, minus.bottom, dp(8), dp(8));
    RoundRect(hdc, plus.left, plus.top, plus.right, plus.bottom, dp(8), dp(8));
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    DeleteObject(pen);
    text_at(hdc, minus, L"\u2212", kSans, dp(18), FW_NORMAL, ink, DT_CENTER | DT_VCENTER, CLEARTYPE_QUALITY);
    text_at(hdc, plus, L"+", kSans, dp(18), FW_NORMAL, ink, DT_CENTER | DT_VCENTER, CLEARTYPE_QUALITY);
    wchar_t num[16];
    swprintf(num, 16, L"%d%%", pct);
    text_at(hdc, val, num, kSans, dp(16), FW_SEMIBOLD, ink, DT_CENTER | DT_VCENTER, CLEARTYPE_QUALITY);
    hit(hits, nh, minus, minusId);
    hit(hits, nh, plus, plusId);
    (void)mut;
}

void paint_settings(HDC hdc, RECT rc, Hit* hits, int* nHits) {
    UiPrefs* p = ui_prefs();
    COLORREF bg = RGB(250, 249, 247), ink = RGB(28, 28, 28), mut = RGB(110, 108, 104);
    fill(hdc, rc, bg);
    *nHits = 0;
    RECT title = {dp(28), dp(18), rc.right - dp(48), dp(52)};
    text_at(hdc, title, L"\u8bbe\u7f6e", kSans, dp(22), FW_SEMIBOLD, ink, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    RECT close = {rc.right - dp(36), dp(16), rc.right - dp(12), dp(42)};
    text_at(hdc, close, L"\u00D7", kSans, dp(18), FW_NORMAL, mut, DT_CENTER | DT_VCENTER, CLEARTYPE_QUALITY);
    hit(hits, nHits, close, 10);

    const wchar_t* names[5] = {L"CPU \u5360\u7528", L"GPU \u5360\u7528", L"\u5185\u5b58\u5360\u7528", L"CPU \u6e29\u5ea6", L"GPU \u6e29\u5ea6"};
    int left = dp(28);
    int right = rc.right - dp(28);
    int y = dp(68);
    RECT sec = {left, y, right, y + dp(26)};
    text_at(hdc, sec, L"\u4efb\u52a1\u680f", kSans, dp(13), FW_SEMIBOLD, mut, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    y += dp(30);
    int rowH = dp(34);
    for (int i = 0; i < 5; i++) {
        RECT r = {left, y, right, y + rowH};
        check_row(hdc, r, names[i], p->desk[i], ink, mut, hits, nHits, 100 + i);
        y += rowH;
    }

    y += dp(12);
    sec = {left, y, right, y + dp(26)};
    text_at(hdc, sec, L"\u6e38\u620f\u9876\u90e8\u6761", kSans, dp(13), FW_SEMIBOLD, mut, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    y += dp(30);
    {
        RECT r = {left, y, right, y + rowH};
        check_row(hdc, r, L"\u5e27\u6570", p->fpsGame, ink, mut, hits, nHits, 116);
        y += rowH;
    }
    for (int i = 0; i < 5; i++) {
        RECT r = {left, y, right, y + rowH};
        check_row(hdc, r, names[i], p->game[i], ink, mut, hits, nHits, 110 + i);
        y += rowH;
    }

    y += dp(14);
    sec = {left, y, right, y + dp(26)};
    text_at(hdc, sec, L"\u5927\u5c0f", kSans, dp(13), FW_SEMIBOLD, mut, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    y += dp(30);
    RECT sr = {left, y, right, y + dp(40)};
    size_row(hdc, sr, L"\u4efb\u52a1\u680f", p->deskScale, ink, mut, hits, nHits, 200, 201);
    y += dp(44);
    sr = {left, y, right, y + dp(40)};
    size_row(hdc, sr, L"\u6e38\u620f\u9876\u90e8\u6761", p->gameScale, ink, mut, hits, nHits, 210, 211);
    y += dp(40);

    y += dp(14);
    sec = {left, y, right, y + dp(26)};
    text_at(hdc, sec, L"\u542f\u52a8", kSans, dp(13), FW_SEMIBOLD, mut, DT_LEFT | DT_VCENTER, CLEARTYPE_QUALITY);
    y += dp(30);
    RECT ar = {left, y, right, y + rowH};
    check_row(hdc, ar, L"\u5f00\u673a\u81ea\u542f\u52a8", p->autostart, ink, mut, hits, nHits, 300);
}

#pragma once
// Pure layout, mode, and formatting rules. No window handles, so tests can run them directly.
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>

enum { kHistN = 180 };
enum { kWidgetW = 292, kWidgetGap = 2, kOverlayH = 22 };
enum { kModeDesktop = 0, kModeGameBar = 1, kModeGameHidden = 2 };

struct History {
    float cpu[kHistN];
    float gpu[kHistN];
    float mem[kHistN];
    int head;
    int count;
};

struct ProcRow {
    unsigned pid;
    wchar_t name[64];
    double cpu;
    uint64_t ws;
    double gpu;
};

struct Sample {
    double cpuUtil;
    double cpuTime;
    double gpu;
    double gpuCopy;
    double gpuDecode;
    double gpuEncode;
    double memPct;
    double cpuTemp;
    double gpuTemp;
    double cores[64];
    int coreCount;
    uint64_t memTotal, memUsed, memAvail, memCache, commitUsed, commitLimit;
    uint64_t selfWs, selfPrivate;
    double selfCpu;
    double dedicatedMb, sharedMb;
    uint64_t cpuWindowStart, cpuWindowEnd;
    int cpuWindowMs;
    wchar_t cpuName[128];
    wchar_t gpuName[128];
    int gpuInstances;
    int ready;
};

struct IRect {
    int x, y, w, h;
};

inline int ir_right(IRect r) { return r.x + r.w; }
inline int ir_bottom(IRect r) { return r.y + r.h; }

inline void history_push(History* h, float cpu, float gpu, float mem) {
    h->cpu[h->head] = cpu;
    h->gpu[h->head] = gpu;
    h->mem[h->head] = mem;
    h->head = (h->head + 1) % kHistN;
    if (h->count < kHistN) h->count++;
}

inline float hist_at(const float* ring, int head, int count, int cap, int i) {
    int idx = head - count + i;
    while (idx < 0) idx += cap;
    if (cap > 0) idx %= cap;
    return ring[idx];
}

inline double shown_cpu(const Sample* s) {
    if (s->cpuUtil >= 0) return s->cpuUtil;
    return s->cpuTime;
}

// Details closes when it loses focus.
// Ignore the first fraction of a second so showing the window cannot close itself.
inline int should_close_on_deactivate(int ms_since_show) {
    if (ms_since_show < 400) return 0;
    return 1;
}

inline int next_mode(int game, int overlay_on) {
    if (!game) return kModeDesktop;
    return overlay_on ? kModeGameBar : kModeGameHidden;
}

inline int scale_px(int px, int dpi) {
    if (dpi <= 0) dpi = 96;
    return (px * dpi + 48) / 96;
}

inline int text_is_light(int r, int g, int b) {
    int lum = (r * 3 + g * 6 + b) / 10;
    return lum < 140;
}

// Muted taskbar labels. On a light bar the dark gray is darker than the old
// 110,112,118 so it clears about 4.5 against RGB(203,222,235), and still
// lighter than the value color 28,28,30. Light text on a dark bar stays put.
inline void muted_rgb(int lightText, int* r, int* g, int* b) {
    if (lightText) { *r = 164; *g = 166; *b = 172; }
    else { *r = 76; *g = 80; *b = 88; }
}

inline void wappend(wchar_t* d, int n, const wchar_t* s) {
    if (!d || n <= 0) return;
    int i = 0;
    while (d[i] && i < n) i++;
    if (i >= n) { d[n - 1] = 0; return; }
    int j = 0;
    if (!s) { d[i] = 0; return; }
    while (s[j] && i < n - 1) d[i++] = s[j++];
    d[i] = 0;
}

inline void fmt_pct(wchar_t* o, int n, double v) {
    if (n <= 0) return;
    o[0] = 0;
    if (v < 0) {
        swprintf(o, (size_t)n, L"\u2014");
        return;
    }
    if (v > 100) v = 100;
    swprintf(o, (size_t)n, L"%.0f%%", v);
}

inline void fmt_temp(wchar_t* o, int n, double c) {
    if (n <= 0) return;
    o[0] = 0;
    if (c < 0 || c > 150) {
        swprintf(o, (size_t)n, L"\u2014");
        return;
    }
    swprintf(o, (size_t)n, L"%.0f\u00B0", c);
}

// ACPI CurrentTemperature is tenths of Kelvin. Reject values outside a physical range.
inline double decikelvin_to_c(int dk) {
    if (dk < 2300 || dk > 4000) return -1;
    return (dk / 10.0) - 273.15;
}

inline double proc_cpu_pct(uint64_t delta, uint64_t wall, int ncpu) {
    if (wall == 0 || ncpu <= 0) return 0;
    double p = 100.0 * (double)delta / (double)wall / (double)ncpu;
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    return p;
}

inline int covers_monitor(IRect wnd, IRect mon, int slack) {
    if (wnd.w <= 0 || wnd.h <= 0 || mon.w <= 0 || mon.h <= 0) return 0;
    if (wnd.x > mon.x + slack) return 0;
    if (wnd.y > mon.y + slack) return 0;
    if (ir_right(wnd) < ir_right(mon) - slack) return 0;
    if (ir_bottom(wnd) < ir_bottom(mon) - slack) return 0;
    return 1;
}

inline int class_is_shell(const wchar_t* cls) {
    if (!cls || !cls[0]) return 1;
    if (wcscmp(cls, L"Shell_TrayWnd") == 0) return 1;
    if (wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) return 1;
    if (wcscmp(cls, L"Progman") == 0) return 1;
    if (wcscmp(cls, L"WorkerW") == 0) return 1;
    if (wcscmp(cls, L"LumenWidget") == 0) return 1;
    if (wcscmp(cls, L"LumenBar") == 0) return 1;
    if (wcscmp(cls, L"LumenDetails") == 0) return 1;
    if (wcscmp(cls, L"LumenCtl") == 0) return 1;
    return 0;
}

inline int is_fullscreen_game(IRect wnd, IRect mon, const wchar_t* cls) {
    if (class_is_shell(cls)) return 0;
    return covers_monitor(wnd, mon, 8);
}

struct EmbedModel {
    IRect rebar, task, list, notify, chevron, pager, clock, action, desk;
    int natural_gap;
};

inline int embed_gap(const EmbedModel* m) {
    // Space between the task buttons and the notification area. The icons
    // and the clock stay together; the widget uses this space so it sits
    // to the left of volume and network, not between the icons and the clock.
    return m->notify.x - ir_right(m->rebar);
}

inline int embed_need(const EmbedModel* m, int widget_w, int gap) {
    int have = embed_gap(m);
    int need = widget_w + gap - have;
    if (need < 0) need = 0;
    return need;
}

inline void embed_shift(EmbedModel* m, int shift) {
    m->rebar.w -= shift;
    m->task.w -= shift;
    m->list.w -= shift;
}

inline IRect widget_slot(const EmbedModel* m, int widget_w, int gap) {
    IRect w;
    w.w = widget_w;
    w.h = m->clock.h;
    w.x = m->notify.x - gap - widget_w;
    w.y = m->clock.y;
    return w;
}

// A previous crash leaves a wide hole between the icons and the clock.
// A normal tray gap is a few pixels. A gap above 80px is ours to undo.
inline int crash_undo_shift(int current_gap, int natural_guess) {
    if (current_gap > 80) return current_gap - natural_guess;
    return 0;
}

inline int eng_kind(const wchar_t* type_name) {
    wchar_t buf[32];
    int i = 0;
    if (!type_name) return 0;
    for (; type_name[i] && i < 31; i++) {
        wchar_t c = type_name[i];
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
        buf[i] = c;
    }
    buf[i] = 0;
    if (wcscmp(buf, L"3d") == 0) return 1;
    if (wcscmp(buf, L"copy") == 0) return 2;
    if (wcscmp(buf, L"videodecode") == 0) return 3;
    if (wcscmp(buf, L"videoencode") == 0) return 4;
    if (wcscmp(buf, L"videoprocessing") == 0) return 5;
    return 0;
}

inline int parse_gpu_instance(const wchar_t* name, unsigned* pid, wchar_t* engtype, int eng_cap, wchar_t* engkey, int key_cap) {
    if (!name || !pid || !engtype || eng_cap < 2) return 0;
    const wchar_t* p = wcsstr(name, L"pid_");
    const wchar_t* e = wcsstr(name, L"engtype_");
    const wchar_t* phys = wcsstr(name, L"phys_");
    const wchar_t* eng = wcsstr(name, L"_eng_");
    if (!p || !e) return 0;
    *pid = (unsigned)wcstoul(p + 4, 0, 10);
    e += 8;
    int n = 0;
    while (e[n] && e[n] != L'_' && n < eng_cap - 1) {
        engtype[n] = e[n];
        n++;
    }
    engtype[n] = 0;
    if (engkey && key_cap > 4 && phys) {
        int k = 0;
        const wchar_t* s = phys;
        while (*s && k < key_cap - 1) {
            if (wcsncmp(s, L"_engtype_", 9) == 0) break;
            engkey[k++] = *s++;
        }
        engkey[k] = 0;
    }
    return 1;
}

inline void sort_procs(ProcRow* a, int n, int key) {
    for (int i = 1; i < n; i++) {
        ProcRow v = a[i];
        int j = i;
        while (j > 0) {
            double left, right;
            if (key == 1) { left = (double)a[j - 1].ws; right = (double)v.ws; }
            else if (key == 2) { left = a[j - 1].gpu; right = v.gpu; }
            else { left = a[j - 1].cpu; right = v.cpu; }
            if (left >= right) break;
            a[j] = a[j - 1];
            j--;
        }
        a[j] = v;
    }
}

// The only visual style is the quiet one ("留白"). Details window size, logical px.
enum { kDetailsW = 340, kDetailsH = 300 };

inline void fit_window(int* w, int* h, int work_w, int work_h) {
    if (*w > work_w - 8) *w = work_w - 8;
    if (*h > work_h - 8) *h = work_h - 8;
    if (*w < 320) *w = 320;
    if (*h < 240) *h = 240;
}

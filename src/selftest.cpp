#include "logic.h"
#include <stdio.h>
#include <math.h>
#include <wchar.h>
#include <string.h>

static int g_fail = 0;
static FILE* g_out = 0;

static void expect(int cond, const char* name) {
    if (cond) {
        if (g_out) fprintf(g_out, "PASS %s\n", name);
    } else {
        g_fail++;
        if (g_out) fprintf(g_out, "FAIL %s\n", name);
    }
}

static EmbedModel base_model() {
    EmbedModel m;
    memset(&m, 0, sizeof(m));
    // Measured on this VM before any shift: 1024x768 taskbar.
    m.rebar = {46, 728, 789, 40};
    m.task = {48, 728, 787, 40};
    m.list = {48, 728, 787, 40};
    m.notify = {835, 728, 189, 40};
    m.chevron = {835, 728, 24, 40};
    m.pager = {859, 728, 48, 40};
    m.clock = {907, 728, 64, 40};
    m.action = {971, 728, 48, 40};
    m.desk = {1019, 728, 5, 40};
    m.natural_gap = 0;
    return m;
}

int run_self_tests(const wchar_t* path) {
    g_fail = 0;
    g_out = _wfopen(path ? path : L"selftest.txt", L"w");
    wchar_t buf[32];
    fmt_pct(buf, 32, 12.4);
    expect(wcscmp(buf, L"12%") == 0, "fmt 12%");
    fmt_pct(buf, 32, -1);
    expect(wcscmp(buf, L"\u2014") == 0, "fmt missing pct is em dash");
    fmt_pct(buf, 32, 140);
    expect(wcscmp(buf, L"100%") == 0, "fmt clamps 100");
    fmt_temp(buf, 32, 46);
    expect(wcscmp(buf, L"46\u00B0") == 0, "fmt temp");
    fmt_temp(buf, 32, -1);
    expect(wcscmp(buf, L"\u2014") == 0, "fmt missing temp is em dash not zero");
    expect(decikelvin_to_c(3000) > 26 && decikelvin_to_c(3000) < 28, "decikelvin 3000 is about 27C");
    expect(decikelvin_to_c(0) < 0, "decikelvin 0 rejected");
    expect(decikelvin_to_c(500) < 0, "decikelvin 500 rejected so it cannot show as a celsius value");

    expect(next_mode(0, 1) == kModeDesktop, "no game stays desktop");
    expect(next_mode(1, 1) == kModeGameBar, "game with overlay shows bar");
    expect(next_mode(1, 0) == kModeGameHidden, "game with overlay off hides everything");
    expect(next_mode(0, 0) == kModeDesktop, "leaving the game returns to desktop");
    expect(should_close_on_deactivate(5000), "details closes after it loses focus");
    expect(!should_close_on_deactivate(100), "popover does not close in the show grace period");
    expect(should_close_on_deactivate(800), "popover closes after it has been visible and focus leaves");

    IRect mon = {0, 0, 1024, 768};
    IRect maximized = {0, 0, 1024, 728};
    IRect full = {0, 0, 1024, 768};
    IRect almost = {-4, -4, 1032, 776};
    expect(!is_fullscreen_game(maximized, mon, L"Notepad"), "maximized window is not a game");
    expect(is_fullscreen_game(full, mon, L"LumenTestGame"), "borderless fullscreen is a game");
    expect(is_fullscreen_game(almost, mon, L"UnityWndClass"), "slightly oversized fullscreen is a game");
    expect(!is_fullscreen_game(full, mon, L"Progman"), "desktop is not a game");
    expect(!is_fullscreen_game(full, mon, L"LumenBar"), "our bar is not a game");
    expect(!is_fullscreen_game(full, mon, L"LumenDetails"), "details window is not a game");
    expect(!is_fullscreen_game(full, mon, L""), "empty class is not a game");

    expect(scale_px(10, 96) == 10, "96 dpi is identity");
    expect(scale_px(10, 144) == 15, "144 dpi scales 1.5");
    expect(text_is_light(16, 16, 16) == 1, "dark taskbar uses light text");
    expect(text_is_light(240, 240, 240) == 0, "light taskbar uses dark text");

    EmbedModel m = base_model();
    expect(embed_gap(&m) == 0, "natural gap is zero on the measured taskbar");
    int need = embed_need(&m, kWidgetW, kWidgetGap);
    expect(need == kWidgetW + kWidgetGap, "first embed asks for the full widget width");
    int clock_x = m.clock.x;
    int desk_x = m.desk.x;
    int pager_x = m.pager.x;
    int notify_x = m.notify.x;
    embed_shift(&m, need);
    expect(embed_need(&m, kWidgetW, kWidgetGap) == 0, "second embed does not walk the icons further left");
    expect(m.clock.x == clock_x, "clock screen position stays put");
    expect(m.pager.x == pager_x, "sound and network icons stay put");
    expect(m.notify.x == notify_x, "notification area stays put");
    expect(m.desk.x == desk_x, "show desktop button stays put");
    IRect slot = widget_slot(&m, kWidgetW, kWidgetGap);
    expect(ir_right(slot) == m.notify.x - kWidgetGap, "widget sits immediately left of the tray icons");
    expect(ir_right(slot) <= m.pager.x, "widget does not cover sound and network");
    expect(slot.y == m.clock.y && slot.h == m.clock.h, "widget matches the clock vertically");
    int extra = embed_gap(&m) - 0;
    embed_shift(&m, -extra);
    expect(embed_gap(&m) == 0, "undo restores the original gap");
    expect(m.clock.x == clock_x, "undo does not move the clock");
    expect(crash_undo_shift(0, 2) == 0, "healthy tray is not repaired");
    expect(crash_undo_shift(294, 2) == 292, "a crash hole is undone");
    expect(crash_undo_shift(40, 2) == 0, "a modest gap is not treated as our hole");

    unsigned pid = 0; wchar_t et[32]; wchar_t key[80];
    const wchar_t* inst = L"pid_6664_luid_0x00000000_0x000049b5_phys_0_eng_4_engtype_3D";
    expect(parse_gpu_instance(inst, &pid, et, 32, key, 80) == 1, "parse gpu instance");
    expect(pid == 6664, "gpu instance pid");
    expect(wcscmp(et, L"3D") == 0, "gpu instance engine type");
    expect(eng_kind(et) == 1, "3D kind");
    expect(eng_kind(L"VideoDecode") == 3, "decode kind");
    expect(eng_kind(L"videodecode") == 3, "decode kind is case insensitive");
    expect(parse_gpu_instance(L"nope", &pid, et, 32, key, 80) == 0, "reject a non gpu instance");

    expect(proc_cpu_pct(10000000, 10000000, 4) > 24 && proc_cpu_pct(10000000, 10000000, 4) < 26, "one busy core is 25 percent of a 4 core machine");
    expect(proc_cpu_pct(40000000, 10000000, 4) == 100, "four busy cores clamp at 100");
    expect(proc_cpu_pct(10, 0, 4) == 0, "zero wall time does not divide");

    History h; memset(&h, 0, sizeof(h));
    for (int i = 0; i < 200; i++) history_push(&h, (float)i, (float)i, (float)i);
    expect(h.count == kHistN, "history caps at 180");
    expect(hist_at(h.cpu, h.head, h.count, kHistN, 0) == 20, "history oldest sample after wrap");
    expect(hist_at(h.cpu, h.head, h.count, kHistN, h.count - 1) == 199, "history newest sample after wrap");

    ProcRow rows[4];
    memset(rows, 0, sizeof(rows));
    rows[0].cpu = 1; rows[0].ws = 100; rows[0].gpu = 0;
    rows[1].cpu = 40; rows[1].ws = 10; rows[1].gpu = 2;
    rows[2].cpu = 5; rows[2].ws = 800; rows[2].gpu = 9;
    rows[3].cpu = 12; rows[3].ws = 50; rows[3].gpu = 1;
    sort_procs(rows, 4, 0);
    expect(rows[0].cpu == 40 && rows[3].cpu == 1, "sort processes by cpu");
    sort_procs(rows, 4, 1);
    expect(rows[0].ws == 800, "sort processes by memory");
    sort_procs(rows, 4, 2);
    expect(rows[0].gpu == 9, "sort processes by gpu");

    int w = 1000, ht = 680;
    fit_window(&w, &ht, 1024, 728);
    expect(w == 1000 && ht == 680, "details window fits this work area");
    w = 1200; ht = 900;
    fit_window(&w, &ht, 1024, 728);
    expect(w <= 1016 && ht <= 720, "details window shrinks to the work area");

    Sample s; memset(&s, 0, sizeof(s));
    s.cpuUtil = -1; s.cpuTime = 17;
    expect(shown_cpu(&s) == 17, "falls back to processor time when utility is missing");
    s.cpuUtil = 22;
    expect(shown_cpu(&s) == 22, "prefers processor utility which matches task manager");

    int mr = 0, mg = 0, mb = 0;
    muted_rgb(0, &mr, &mg, &mb);
    auto lin = [](int c) {
        double s = c / 255.0;
        if (s <= 0.04045) return s / 12.92;
        return pow((s + 0.055) / 1.055, 2.4);
    };
    auto lum = [&](int r, int g, int b) { return 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b); };
    auto ratio = [&](int r1, int g1, int b1, int r2, int g2, int b2) {
        double a = lum(r1, g1, b1), d = lum(r2, g2, b2);
        double hi = a > d ? a : d, lo = a > d ? d : a;
        return (hi + 0.05) / (lo + 0.05);
    };
    double label = ratio(mr, mg, mb, 203, 222, 235);
    double value = ratio(28, 28, 30, 203, 222, 235);
    expect(label >= 4.5, "light taskbar labels clear contrast 4.5");
    expect(value > label + 2.0, "light taskbar values stay stronger than labels");
    int lr = 0, lg = 0, lb = 0;
    muted_rgb(1, &lr, &lg, &lb);
    expect(lr == 164 && lg == 166 && lb == 172, "dark taskbar labels stay the same gray");

    if (g_out) {
        fprintf(g_out, "FAILED %d\n", g_fail);
        fclose(g_out);
    }
    return g_fail;
}

#ifdef LUMEN_TEST_MAIN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
int main(int argc, char** argv) {
    wchar_t path[260];
    if (argc > 1) MultiByteToWideChar(CP_ACP, 0, argv[1], -1, path, 260);
    else wcscpy(path, L"selftest.txt");
    return run_self_tests(path);
}
#endif

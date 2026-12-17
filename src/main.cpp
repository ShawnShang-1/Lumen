#include "ui.h"
#include "embed.h"
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <stdio.h>
#include <string.h>

static int dpi_of_widget();
static void present_widget();
static void start_timer_thread();
static void stop_timer_thread();

void sensors_open(Sample* s);
void sensors_tick(Sample* s);
void sensors_close();
void sensors_set_heavy(int on);
int procs_top(ProcRow* out, int cap, int key, int ncpu);
int procs_had_base(void);
int procs_window_ms(void);
void procs_ws(uint64_t* systemWs, uint64_t* registryWs);
int run_self_tests(const wchar_t* path);
int save_screen_bmp(const wchar_t* path);
int save_window_bmp(HWND hwnd, const wchar_t* path);
int save_dc_bmp(const wchar_t* path, HDC mem, HBITMAP bm, int w, int h);

enum { ACT_QUIT = 1, ACT_TOGGLE = 2, ACT_DETAILS = 4, ACT_HIDE = 5, ACT_DUMP = 6, ACT_SHOT = 7, ACT_SHOTDET = 8, ACT_SETTINGS = 9, ACT_SHOTSET = 10, ACT_SHOTBAR = 11 };
struct Ipc { int action; int value; wchar_t path[260]; };

static HINSTANCE g_inst;
static HWND g_widget, g_bar, g_details, g_ctl, g_settings;
static Hit g_setHits[48];
static int g_setHitN = 0;
static Embed g_embed;
static Sample g_sample;
static History g_hist;
static ProcRow g_procs[8];
static int g_procN = 0;
static int g_module = 0;
static int g_mode = kModeDesktop;
static int g_watch = 0;
static int g_quit = 0;
static DWORD g_shownAt = 0;
static COLORREF g_taskBg = RGB(16, 16, 16);
static int g_calibrated = 0;
static void present_bar();
static void show_settings();
// Start with Windows: HKCU\...\Run value "Lumen" = "<full path to Lumen.exe>".
static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static int autostart_enabled() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return 0;
    DWORD type = 0, cb = 0;
    LONG r = RegQueryValueExW(key, L"Lumen", NULL, &type, NULL, &cb);
    RegCloseKey(key);
    return r == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && cb > sizeof(wchar_t);
}

static void autostart_set(int on) {
    HKEY key;
    if (on) {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS) return;
        wchar_t exe[MAX_PATH];
        DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            wchar_t quoted[MAX_PATH + 3];
            quoted[0] = L'"';
            lstrcpyW(quoted + 1, exe);
            lstrcatW(quoted, L"\"");
            RegSetValueExW(key, L"Lumen", 0, REG_SZ, (const BYTE*)quoted, (DWORD)((lstrlenW(quoted) + 1) * sizeof(wchar_t)));
        }
        RegCloseKey(key);
    } else {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return;
        RegDeleteValueW(key, L"Lumen");
        RegCloseKey(key);
    }
}

static void apply_prefs();
enum { kSettingsH = 780 };
static void place_bar();
static void calibrate_bg();
static int g_layeredOk = 1;
static int g_overlay = 1;
static Hit g_hits[48];
static int g_hitN = 0;

// Perf / redraw control (no UI change)
static long g_wakeMode = 0, g_wakeSample = 0;
static HANDLE g_timerThread = 0;
static HANDLE g_timerStop = 0;
enum { WM_LUMEN_TICK = WM_APP + 31 };
static long g_presentWidget = 0, g_presentBar = 0, g_presentSkip = 0;
static long g_calibRuns = 0, g_modeChanges = 0;
static DWORD g_lastCalibMs = 0;
static int g_lastGameDetect = -1;
static DWORD g_lastEmbedMs = 0;

struct ShownKey {
    int cpu, gpu, mem, ctemp, gtemp, fps10;
    COLORREF bg;
    int w, h, mode;
};
static ShownKey g_widgetKey = {};
static ShownKey g_barKey = {};
static int g_widgetKeyOk = 0, g_barKeyOk = 0, g_detailsKeyOk = 0;
static ShownKey g_detailsKey = {};
static long g_presentDetails = 0, g_presentDetailsSkip = 0;
static int g_detailsMica = 0; // 1=system backdrop applied

static HDC g_wMem = 0;
static HBITMAP g_wBm = 0;
static void* g_wBits = 0;
static int g_wW = 0, g_wH = 0;
static HDC g_bMem = 0;
static HBITMAP g_bBm = 0;
static void* g_bBits = 0;
static int g_bW = 0, g_bH = 0;

static void release_layer_bufs() {
    if (g_wMem) { DeleteDC(g_wMem); g_wMem = 0; }
    if (g_wBm) { DeleteObject(g_wBm); g_wBm = 0; }
    g_wBits = 0; g_wW = g_wH = 0;
    if (g_bMem) { DeleteDC(g_bMem); g_bMem = 0; }
    if (g_bBm) { DeleteObject(g_bBm); g_bBm = 0; }
    g_bBits = 0; g_bW = g_bH = 0;
}

static int shown_i(double v, int isTemp) {
    if (isTemp) {
        if (v < 0 || v > 150) return -2; // em dash
        return (int)(v + (v >= 0 ? 0.5 : -0.5));
    }
    if (v < 0) return -2;
    if (v > 100) v = 100;
    return (int)(v + 0.5);
}

static ShownKey make_shown_key(COLORREF bg, int w, int h, int forBar) {
    ShownKey k;
    memset(&k, 0, sizeof(k));
    k.cpu = shown_i(shown_cpu(&g_sample), 0);
    k.gpu = shown_i(g_sample.gpu, 0);
    k.mem = shown_i(g_sample.memPct, 0);
    k.ctemp = shown_i(g_sample.cpuTemp, 1);
    k.gtemp = shown_i(g_sample.gpuTemp, 1);
    k.bg = bg;
    k.w = w; k.h = h;
    k.mode = g_mode;
    if (forBar) {
        double fps = ui_prefs()->fps;
        k.fps10 = (fps < 0) ? -2 : (int)(fps * 10.0 + 0.5);
    } else {
        k.fps10 = 0;
    }
    return k;
}

static int shown_key_eq(const ShownKey* a, const ShownKey* b) {
    return a->cpu == b->cpu && a->gpu == b->gpu && a->mem == b->mem &&
           a->ctemp == b->ctemp && a->gtemp == b->gtemp && a->fps10 == b->fps10 &&
           a->bg == b->bg && a->w == b->w && a->h == b->h &&
           a->mode == b->mode;
}

static int widget_w() {
    return scale_px(ui_quiet_width(), ui_dpi());
}

static void become_dpi_aware() {
    typedef BOOL (WINAPI *Fn)(HANDLE);
    Fn fn = (Fn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!fn || !fn((HANDLE)-4)) SetProcessDPIAware();
}

// Tray monitors get EcoQoS execution throttling; SetTimer then stops firing while
// the process is in the background. Keep sampling clocks reliable.
static void disable_execution_throttling() {
    typedef struct {
        ULONG Version;
        ULONG ControlMask;
        ULONG StateMask;
    } POWER_THROTTLE;
    typedef BOOL (WINAPI *SetPi)(HANDLE, int, void*, DWORD);
    SetPi setpi = (SetPi)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation");
    if (!setpi) return;
    POWER_THROTTLE s;
    s.Version = 1; // PROCESS_POWER_THROTTLING_CURRENT_VERSION
    s.ControlMask = 0x1; // PROCESS_POWER_THROTTLING_EXECUTION_SPEED
    s.StateMask = 0; // clear → not throttled
    setpi(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &s, sizeof(s));
}

static void config_paths(wchar_t* ini, int iniN, wchar_t* status, int statusN) {
    wchar_t base[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH)) lstrcpyW(base, L".");
    wchar_t dir[MAX_PATH];
    lstrcpyW(dir, base);
    lstrcatW(dir, L"\\Lumen");
    CreateDirectoryW(dir, NULL);
    lstrcpyW(ini, dir);
    lstrcatW(ini, L"\\config.ini");
    if (status && statusN > 0) {
        lstrcpyW(status, dir);
        lstrcatW(status, L"\\status.txt");
    }
    (void)iniN;
}

static void load_config() {
    wchar_t ini[MAX_PATH], buf[32];
    config_paths(ini, MAX_PATH, 0, 0);
    GetPrivateProfileStringW(L"lumen", L"overlay", L"1", buf, 32, ini);
    g_overlay = _wtoi(buf) ? 1 : 0;
    // A legacy "layout" key may remain in config.ini; there is only the quiet style now.
    UiPrefs* pref = ui_prefs();
    const wchar_t* deskKeys[5] = {L"deskCpu", L"deskGpu", L"deskMem", L"deskCpuTemp", L"deskGpuTemp"};
    const wchar_t* gameKeys[5] = {L"gameCpu", L"gameGpu", L"gameMem", L"gameCpuTemp", L"gameGpuTemp"};
    for (int i = 0; i < 5; i++) {
        GetPrivateProfileStringW(L"lumen", deskKeys[i], L"1", buf, 32, ini);
        pref->desk[i] = _wtoi(buf) ? 1 : 0;
        GetPrivateProfileStringW(L"lumen", gameKeys[i], L"1", buf, 32, ini);
        pref->game[i] = _wtoi(buf) ? 1 : 0;
    }
    GetPrivateProfileStringW(L"lumen", L"fpsDesk", L"0", buf, 32, ini);
    pref->fpsDesk = _wtoi(buf) ? 1 : 0;
    GetPrivateProfileStringW(L"lumen", L"fpsGame", L"1", buf, 32, ini);
    pref->fpsGame = _wtoi(buf) ? 1 : 0;
    GetPrivateProfileStringW(L"lumen", L"deskScale", L"100", buf, 32, ini);
    pref->deskScale = _wtoi(buf);
    GetPrivateProfileStringW(L"lumen", L"gameScale", L"100", buf, 32, ini);
    pref->gameScale = _wtoi(buf);
    if (pref->deskScale < 70 || pref->deskScale > 160) pref->deskScale = 100;
    if (pref->gameScale < 70 || pref->gameScale > 180) pref->gameScale = 100;
}
static void save_config() {
    wchar_t ini[MAX_PATH], buf[32];
    config_paths(ini, MAX_PATH, 0, 0);
    swprintf(buf, 32, L"%d", g_overlay);
    WritePrivateProfileStringW(L"lumen", L"overlay", buf, ini);
    UiPrefs* pref = ui_prefs();
    const wchar_t* deskKeys[5] = {L"deskCpu", L"deskGpu", L"deskMem", L"deskCpuTemp", L"deskGpuTemp"};
    const wchar_t* gameKeys[5] = {L"gameCpu", L"gameGpu", L"gameMem", L"gameCpuTemp", L"gameGpuTemp"};
    for (int i = 0; i < 5; i++) {
        swprintf(buf, 32, L"%d", pref->desk[i]);
        WritePrivateProfileStringW(L"lumen", deskKeys[i], buf, ini);
        swprintf(buf, 32, L"%d", pref->game[i]);
        WritePrivateProfileStringW(L"lumen", gameKeys[i], buf, ini);
    }
    swprintf(buf, 32, L"%d", pref->fpsDesk);
    WritePrivateProfileStringW(L"lumen", L"fpsDesk", buf, ini);
    swprintf(buf, 32, L"%d", pref->fpsGame);
    WritePrivateProfileStringW(L"lumen", L"fpsGame", buf, ini);
    swprintf(buf, 32, L"%d", pref->deskScale);
    WritePrivateProfileStringW(L"lumen", L"deskScale", buf, ini);
    swprintf(buf, 32, L"%d", pref->gameScale);
    WritePrivateProfileStringW(L"lumen", L"gameScale", buf, ini);
}

static void refresh_procs() {
    int key = g_module == 1 ? 2 : g_module == 2 ? 1 : 0;
    g_procN = procs_top(g_procs, 8, key, g_sample.coreCount);
}
static void settle_procs() {
    // The first sample has no previous CPU time, so every process is 0% and
    // the sort leaves NtQuerySystemInformation order. A second sample taken
    // a few milliseconds later does the same: the window is too short for
    // any process to accumulate CPU, and the stable sort keeps that order.
    refresh_procs();
    if (!procs_had_base() || procs_window_ms() < 400) {
        Sleep(520);
        refresh_procs();
    }
}

static void write_shot_procs(const wchar_t* bmpPath) {
    if (!bmpPath || !bmpPath[0]) return;
    wchar_t path[MAX_PATH];
    lstrcpynW(path, bmpPath, MAX_PATH);
    wchar_t* dot = wcsrchr(path, L'.');
    if (dot && (lstrcmpiW(dot, L".bmp") == 0 || lstrcmpiW(dot, L".png") == 0)) lstrcpyW(dot, L".procs.txt");
    else lstrcatW(path, L".procs.txt");
    FILE* f = _wfopen(path, L"w");
    if (!f) return;
    fprintf(f, "layout=%d\nmodule=%d\nwindowMs=%d\nprocCount=%d\n", 2, g_module, procs_window_ms(), g_procN);
    for (int i = 0; i < g_procN; i++) {
        char name[192];
        WideCharToMultiByte(CP_UTF8, 0, g_procs[i].name, -1, name, 192, NULL, NULL);
        for (char* p = name; *p; ++p) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
        fprintf(f, "proc%d=%s\t%.2f\t%llu\t%.2f\n", i, name, g_procs[i].cpu,
                (unsigned long long)g_procs[i].ws, g_procs[i].gpu);
    }
    fclose(f);
}

static void write_status() {
    wchar_t ini[MAX_PATH], path[MAX_PATH];
    config_paths(ini, MAX_PATH, path, MAX_PATH);
    FILE* f = _wfopen(path, L"w");
    if (!f) return;
    RECT w = {}, c = {}, p = {}, d = {};
    if (g_widget) GetWindowRect(g_widget, &w);
    if (g_embed.clock) GetWindowRect(g_embed.clock, &c);
    if (g_embed.pager) GetWindowRect(g_embed.pager, &p);
    if (g_embed.desk) GetWindowRect(g_embed.desk, &d);
    char cpu[160], gpu[160];
    WideCharToMultiByte(CP_UTF8, 0, g_sample.cpuName, -1, cpu, 160, NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, g_sample.gpuName, -1, gpu, 160, NULL, NULL);
    fprintf(f, "ready=%d\nmode=%d\noverlay=%d\nlayout=%d\nmodule=%d\n", g_sample.ready, g_mode, g_overlay, 2, g_module);
    fprintf(f, "cpuUtil=%.2f\ncpuTime=%.2f\ngpu=%.2f\ngpuCopy=%.2f\ngpuDecode=%.2f\ngpuEncode=%.2f\n",
            g_sample.cpuUtil, g_sample.cpuTime, g_sample.gpu, g_sample.gpuCopy, g_sample.gpuDecode, g_sample.gpuEncode);
    fprintf(f, "cpuWindowStart=%llu\ncpuWindowEnd=%llu\ncpuWindowMs=%d\n",
            (unsigned long long)g_sample.cpuWindowStart, (unsigned long long)g_sample.cpuWindowEnd, g_sample.cpuWindowMs);
    fprintf(f, "memPct=%.2f\nmemUsed=%llu\nmemTotal=%llu\ncpuTemp=%.2f\ngpuTemp=%.2f\n",
            g_sample.memPct, (unsigned long long)g_sample.memUsed, (unsigned long long)g_sample.memTotal,
            g_sample.cpuTemp, g_sample.gpuTemp);
    fprintf(f, "selfCpu=%.3f\nselfWs=%llu\nselfPrivate=%llu\n", g_sample.selfCpu,
            (unsigned long long)g_sample.selfWs, (unsigned long long)g_sample.selfPrivate);
    RECT n = {};
    if (g_embed.notify) GetWindowRect(g_embed.notify, &n);
    int icons = embed_anchor_x(&g_embed);
    fprintf(f, "widget=%d,%d,%d,%d\nclock=%d,%d,%d,%d\npagerL=%d\npagerR=%d\nnotifyL=%d\niconsL=%d\ndeskR=%d\n",
            w.left, w.top, w.right - w.left, w.bottom - w.top,
            c.left, c.top, c.right - c.left, c.bottom - c.top, p.left, p.right, n.left, icons, d.right);
    fprintf(f, "layered=%d\nwidgetVisible=%d\nbarVisible=%d\ndetailsVisible=%d\n", g_layeredOk,
            g_widget && IsWindowVisible(g_widget), g_bar && IsWindowVisible(g_bar), g_details && IsWindowVisible(g_details));
    fprintf(f, "fps=%.1f\nfpsState=%d\ndeskScale=%d\ngameScale=%d\nfpsSeen=%ld\nfpsSeen42=%ld\nfpsKept=%ld\nfpsLastId=%d\nfpsTarget=%lu\n", ui_prefs()->fps, ui_prefs()->fpsState, ui_prefs()->deskScale, ui_prefs()->gameScale, fps_seen(), fps_seen42(), fps_kept(), fps_last_id(), (unsigned long)fps_target());
    { char pids[256]; fps_pid_report(pids, 256); fprintf(f, "fpsPids=%s\n", pids); }
    fprintf(f, "cpuName=%s\ngpuName=%s\ngpuInstances=%d\ncoreCount=%d\n", cpu, gpu, g_sample.gpuInstances, g_sample.coreCount);
    for (int i = 0; i < g_sample.coreCount && i < 64; i++) fprintf(f, "core%d=%.2f\n", i, g_sample.cores[i]);
    uint64_t systemWs = 0, registryWs = 0;
    procs_ws(&systemWs, &registryWs);
    fprintf(f, "systemWs=%llu\nregistryWs=%llu\nprocCount=%d\n",
            (unsigned long long)systemWs, (unsigned long long)registryWs, g_procN);
    fprintf(f, "wakeMode=%ld\nwakeSample=%ld\npresentWidget=%ld\npresentBar=%ld\npresentSkip=%ld\ncalibRuns=%ld\nmodeChanges=%ld\n",
            g_wakeMode, g_wakeSample, g_presentWidget, g_presentBar, g_presentSkip, g_calibRuns, g_modeChanges);
    for (int i = 0; i < g_procN; i++) {
        char name[192];
        WideCharToMultiByte(CP_UTF8, 0, g_procs[i].name, -1, name, 192, NULL, NULL);
        for (char* p = name; *p; ++p) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
        fprintf(f, "proc%d=%s\t%.2f\t%llu\t%.2f\n", i, name, g_procs[i].cpu,
                (unsigned long long)g_procs[i].ws, g_procs[i].gpu);
    }
    fclose(f);
}

static COLORREF median_color(COLORREF* cols, int* lums, int n) {
    for (int i = 1; i < n; i++) {
        int lum = lums[i];
        COLORREF col = cols[i];
        int j = i;
        while (j > 0 && lums[j - 1] > lum) {
            lums[j] = lums[j - 1];
            cols[j] = cols[j - 1];
            j--;
        }
        lums[j] = lum;
        cols[j] = col;
    }
    return cols[n / 2];
}

static COLORREF sample_bg() {
    // Match the taskbar pixel just left of the widget. The clock is a
    // different shade, and using it paints a visible rectangle.
    RECT w;
    if (g_widget && GetWindowRect(g_widget, &w) && (w.right - w.left) > 40 && (w.bottom - w.top) > 16) {
        HDC dc = GetDC(NULL);
        COLORREF cols[6];
        int lums[6];
        int n = 0;
        int ys[2] = {w.top + 8, w.bottom - 8};
        for (int k = 0; k < 2; k++) {
            for (int dx = 6; dx <= 22; dx += 8) {
                if (n >= 6) break;
                COLORREF col = GetPixel(dc, w.left - dx, ys[k]);
                if (col == CLR_INVALID) continue;
                int r = GetRValue(col), g = GetGValue(col), b = GetBValue(col);
                int mx = r, mn = r;
                if (g > mx) mx = g;
                if (b > mx) mx = b;
                if (g < mn) mn = g;
                if (b < mn) mn = b;
                if (mx - mn > 70) continue;
                cols[n] = col;
                lums[n] = (r * 3 + g * 6 + b) / 10;
                n++;
            }
        }
        ReleaseDC(NULL, dc);
        if (n > 0) return median_color(cols, lums, n);
    }
    RECT c;
    if (g_embed.clock && GetWindowRect(g_embed.clock, &c)) {
        HDC dc = GetDC(NULL);
        COLORREF cols[9];
        int lums[9];
        int n = 0;
        int cw = c.right - c.left;
        int ch = c.bottom - c.top;
        if (cw < 8) cw = 8;
        if (ch < 8) ch = 8;
        for (int iy = 1; iy <= 3; iy++) {
            for (int ix = 1; ix <= 3; ix++) {
                COLORREF col = GetPixel(dc, c.left + cw * ix / 4, c.top + ch * iy / 4);
                if (col == CLR_INVALID) continue;
                int lum = (GetRValue(col) * 3 + GetGValue(col) * 6 + GetBValue(col)) / 10;
                cols[n] = col;
                lums[n] = lum;
                n++;
            }
        }
        ReleaseDC(NULL, dc);
        if (n > 0) return median_color(cols, lums, n);
    }
    return RGB(1, 12, 28);
}

static int window_is_game(HWND hwnd) {
    if (!hwnd) return 0;
    hwnd = GetAncestor(hwnd, GA_ROOT);
    if (!hwnd || hwnd == g_widget || hwnd == g_bar || hwnd == g_details || hwnd == g_ctl) return 0;
    wchar_t cls[128];
    if (!GetClassNameW(hwnd, cls, 128)) return 0;
    RECT wr;
    if (!GetWindowRect(hwnd, &wr)) return 0;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    IRect wnd = {wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top};
    IRect m = {mi.rcMonitor.left, mi.rcMonitor.top,
               mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top};
    return is_fullscreen_game(wnd, m, cls);
}

static int detect_game() {
    // Foreground is not enough: a borderless game can cover the screen while
    // SetForegroundWindow is denied, so also test the window under the cursor
    // position at the middle of the display.
    if (window_is_game(GetForegroundWindow())) return 1;
    POINT pt;
    pt.x = GetSystemMetrics(SM_CXSCREEN) / 2;
    pt.y = GetSystemMetrics(SM_CYSCREEN) / 2;
    return window_is_game(WindowFromPoint(pt));
}

static void place_bar() {
    HWND fg = GetForegroundWindow();
    HMONITOR mon = MonitorFromWindow(fg ? fg : g_ctl, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;
    int h = scale_px(ui_bar_height(), ui_dpi());
    SetWindowPos(g_bar, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    present_bar();
}


static DWORD g_fpsPid = 0;
static int ours(HWND h) {
    return h && (h == g_widget || h == g_bar || h == g_details || h == g_settings || h == g_ctl);
}
static void sync_fps() {
    UiPrefs* p = ui_prefs();
    int want = 0;
    if (g_mode == kModeGameBar && p->fpsGame && g_bar && IsWindowVisible(g_bar)) want = 1;
    if (!want) {
        if (fps_state() == 1) fps_stop();
        p->fps = -1;
        p->fpsState = fps_state();
        return;
    }
    HWND fg = GetForegroundWindow();
    if (fg && !ours(fg)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid) g_fpsPid = pid;
    }
    if (fps_state() != 1 && fps_state() != 2 && fps_state() != 3) fps_start();
    if (g_fpsPid) fps_set_target(g_fpsPid);
    fps_tick();
    p->fps = fps_value();
    p->fpsState = fps_state();
}

static void update_mode() {
    int game = detect_game();
    g_lastGameDetect = game;
    int mode = next_mode(game, g_overlay);
    int changed = (mode != g_mode);
    g_mode = mode;
    if (changed) g_modeChanges++;
    ui_set_dpi(dpi_of_widget());
    if (mode == kModeDesktop) {
        if (g_bar) ShowWindow(g_bar, SW_HIDE);
        int dpi = dpi_of_widget();
        ui_set_dpi(dpi);
        embed_relayout(&g_embed, g_widget, widget_w());
        g_lastEmbedMs = GetTickCount();
        if (g_widget && !IsWindowVisible(g_widget)) ShowWindow(g_widget, SW_SHOWNOACTIVATE);
        g_widgetKeyOk = 0; // force redraw after mode change
        present_widget();
    } else {
        if (g_details && IsWindowVisible(g_details)) ShowWindow(g_details, SW_HIDE);
        if (g_widget) ShowWindow(g_widget, SW_HIDE);
        embed_restore(&g_embed);
        g_barKeyOk = 0;
        if (mode == kModeGameBar) place_bar();
        else if (g_bar) ShowWindow(g_bar, SW_HIDE);
    }
    sync_fps();
}

// Fast path for the 250ms timer: only do work when the game/desktop mode flips.
static void poll_mode() {
    g_wakeMode++;
    int game = detect_game();
    if (game == g_lastGameDetect) {
        int mode = next_mode(game, g_overlay);
        if (mode == g_mode) {
            if (mode == kModeGameBar) sync_fps();
            return;
        }
    }
    update_mode();
}

static int dpi_of_widget() {
    typedef UINT (WINAPI *Fn)(HWND);
    Fn fn = (Fn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    HWND h = g_widget ? g_widget : g_ctl;
    if (fn && h) return (int)fn(h);
    return 96;
}


static void apply_details_backdrop(HWND hwnd) {
    if (!hwnd) return;
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) { g_detailsMica = 0; return; }
    typedef HRESULT (WINAPI *DwmSetAttr)(HWND, DWORD, LPCVOID, DWORD);
    DwmSetAttr setAttr = (DwmSetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (!setAttr) { FreeLibrary(dwm); g_detailsMica = 0; return; }
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20
    BOOL dark = details_light_theme() ? FALSE : TRUE;
    setAttr(hwnd, 20, &dark, sizeof(dark));
    // DWMWA_SYSTEMBACKDROP_TYPE = 38, DWMSBT_TRANSIENTWINDOW = 3 (flyout)
    int backdrop = 3;
    HRESULT hr = setAttr(hwnd, 38, &backdrop, sizeof(backdrop));
    g_detailsMica = SUCCEEDED(hr) ? 1 : 0;
    // Extend frame so DWM can composite; GDI still paints an opaque theme fill
    // on top (true mica through a full GDI buffer is not available).
    typedef struct { int cxLeftWidth, cxRightWidth, cyTopHeight, cyBottomHeight; } LumenMargins;
    typedef HRESULT (WINAPI *DwmExtend)(HWND, const LumenMargins*);
    DwmExtend ext = (DwmExtend)GetProcAddress(dwm, "DwmExtendFrameIntoClientArea");
    if (ext) {
        LumenMargins m = {0, 0, 0, 0};
        ext(hwnd, &m);
    }
    FreeLibrary(dwm);
}

static void position_details() {
    int w = kDetailsW, h = kDetailsH;
    w = scale_px(w, ui_dpi());
    h = scale_px(h, ui_dpi());
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    fit_window(&w, &h, work.right - work.left, work.bottom - work.top);
    int x, y;
    x = work.right - w - 12;
    y = work.bottom - h - 8;
    if (x < work.left + 4) x = work.left + 4;
    if (y < work.top + 4) y = work.top + 4;
    SetWindowPos(g_details, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW);
    HRGN rg = CreateRoundRectRgn(0, 0, w + 1, h + 1, 28, 28);
    if (rg) SetWindowRgn(g_details, rg, TRUE);
    g_shownAt = GetTickCount();
    SetForegroundWindow(g_details);
}

static void show_details() {
    // New details panel only needs the same sample as the taskbar; skip process
    // enumeration and heavy GPU memory PDH queries.
    sensors_set_heavy(0);
    apply_details_backdrop(g_details);
    g_detailsKeyOk = 0; // force first paint
    position_details();
    InvalidateRect(g_details, NULL, FALSE);
    UpdateWindow(g_details);
}
static void toggle_details() {
    if (g_details && IsWindowVisible(g_details)) {
        ShowWindow(g_details, SW_HIDE);
        sensors_set_heavy(0);
    } else show_details();
}
static void toggle_overlay() {
    g_overlay = g_overlay ? 0 : 1;
    save_config();
    update_mode();
}

static void request_quit() {
    if (g_quit) return;
    g_quit = 1;
    save_config();
    stop_timer_thread();
    if (g_ctl) { KillTimer(g_ctl, 1); KillTimer(g_ctl, 2); }
    UnregisterHotKey(g_ctl, 1);
    UnregisterHotKey(g_ctl, 2);
    embed_restore(&g_embed);
    release_layer_bufs();
    sensors_close();
    ui_reset_fonts();
    if (g_widget) DestroyWindow(g_widget);
    if (g_bar) DestroyWindow(g_bar);
    if (g_details) DestroyWindow(g_details);
    if (g_settings) DestroyWindow(g_settings);
    fps_stop();
    if (g_ctl) DestroyWindow(g_ctl);
    PostQuitMessage(0);
}

static void handle_ipc(const Ipc* m) {
    if (!m) return;
    if (m->action == ACT_QUIT) request_quit();
    else if (m->action == ACT_TOGGLE) toggle_overlay();
    else if (m->action == ACT_DETAILS) show_details();
    else if (m->action == ACT_HIDE) { if (g_details) ShowWindow(g_details, SW_HIDE); sensors_set_heavy(0); }
    else if (m->action == ACT_DUMP) { sensors_tick(&g_sample); write_status(); }
    else if (m->action == ACT_SHOT) {
        ui_set_dpi(dpi_of_widget());
        int w = widget_w();
        int h = 48;
        RECT nr;
        if (g_embed.notify && GetWindowRect(g_embed.notify, &nr) && nr.bottom - nr.top >= 8)
            h = nr.bottom - nr.top;
        else if (g_embed.tray && GetWindowRect(g_embed.tray, &nr) && nr.bottom - nr.top >= 8)
            h = nr.bottom - nr.top;
        h = scale_px(48, ui_dpi());
        if (g_embed.notify && GetWindowRect(g_embed.notify, &nr) && nr.bottom - nr.top >= 8)
            h = nr.bottom - nr.top;
        HDC scr = GetDC(NULL);
        HDC mem = CreateCompatibleDC(scr);
        HBITMAP bm = CreateCompatibleBitmap(scr, w, h);
        HGDIOBJ oldbm = SelectObject(mem, bm);
        RECT rc = {0, 0, w, h};
        COLORREF bg = g_taskBg;
        if (bg == 0) bg = RGB(29, 33, 41);
        paint_widget(mem, rc, &g_sample, bg);
        save_dc_bmp(m->path, mem, bm, w, h);
        SelectObject(mem, oldbm);
        DeleteObject(bm);
        DeleteDC(mem);
        ReleaseDC(NULL, scr);
    }
    else if (m->action == ACT_SHOTDET) {
        // Paint into our own bitmap. A fullscreen video covers the panel, and a
        // hidden panel has no screen pixels, so a screen copy is not the UI.
        ui_set_dpi(dpi_of_widget());
        {
            int dw = kDetailsW, dh = kDetailsH;
            dw = scale_px(dw, ui_dpi());
            dh = scale_px(dh, ui_dpi());
            SetWindowPos(g_details, NULL, 0, 0, dw, dh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        RECT rc;
        GetClientRect(g_details, &rc);
        int w = rc.right > 0 ? rc.right : 1;
        int h = rc.bottom > 0 ? rc.bottom : 1;
        HDC scr = GetDC(NULL);
        HDC mem = CreateCompatibleDC(scr);
        HBITMAP bm = CreateCompatibleBitmap(scr, w, h);
        HGDIOBJ old = SelectObject(mem, bm);
        paint_details(mem, rc, g_module, &g_sample, &g_hist, g_procs, g_procN, g_hits, &g_hitN);
        save_dc_bmp(m->path, mem, bm, w, h);
        SelectObject(mem, old);
        DeleteObject(bm);
        DeleteDC(mem);
        ReleaseDC(NULL, scr);
        write_shot_procs(m->path);
    }
    else if (m->action == ACT_SETTINGS) show_settings();
    else if (m->action == ACT_SHOTSET) {
        ui_set_dpi(dpi_of_widget());
        int w = scale_px(400, ui_dpi());
        int h = scale_px(kSettingsH, ui_dpi());
        HDC scr = GetDC(NULL);
        HDC mem = CreateCompatibleDC(scr);
        HBITMAP bm = CreateCompatibleBitmap(scr, w, h);
        HGDIOBJ old = SelectObject(mem, bm);
        RECT rc = {0, 0, w, h};
        ui_prefs()->autostart = autostart_enabled();
        paint_settings(mem, rc, g_setHits, &g_setHitN);
        save_dc_bmp(m->path, mem, bm, w, h);
        SelectObject(mem, old);
        DeleteObject(bm);
        DeleteDC(mem);
        ReleaseDC(NULL, scr);
    }
    else if (m->action == ACT_SHOTBAR) {
        ui_set_dpi(dpi_of_widget());
        int w = scale_px(900, ui_dpi());
        int h = scale_px(ui_bar_height(), ui_dpi());
        HDC scr = GetDC(NULL);
        HDC mem = CreateCompatibleDC(scr);
        HBITMAP bm = CreateCompatibleBitmap(scr, w, h);
        HGDIOBJ old = SelectObject(mem, bm);
        RECT rc = {0, 0, w, h};
        RECT bg = rc;
        HBRUSH br = CreateSolidBrush(RGB(24, 28, 36));
        FillRect(mem, &bg, br);
        DeleteObject(br);
        paint_overlay(mem, rc, &g_sample, 1);
        save_dc_bmp(m->path, mem, bm, w, h);
        SelectObject(mem, old);
        DeleteObject(bm);
        DeleteDC(mem);
        ReleaseDC(NULL, scr);
    }
}

static int ensure_widget_dib(HDC scr, int w, int h) {
    if (g_wBm && g_wBits && g_wMem && g_wW == w && g_wH == h) return 1;
    if (g_wMem) { DeleteDC(g_wMem); g_wMem = 0; }
    if (g_wBm) { DeleteObject(g_wBm); g_wBm = 0; }
    g_wBits = 0; g_wW = g_wH = 0;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_wMem = CreateCompatibleDC(scr);
    g_wBm = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &g_wBits, NULL, 0);
    if (!g_wMem || !g_wBm || !g_wBits) {
        if (g_wBm) { DeleteObject(g_wBm); g_wBm = 0; }
        if (g_wMem) { DeleteDC(g_wMem); g_wMem = 0; }
        g_wBits = 0;
        return 0;
    }
    g_wW = w; g_wH = h;
    return 1;
}

static void present_widget() {
    if (!g_widget) return;
    if (!g_layeredOk) { InvalidateRect(g_widget, NULL, FALSE); return; }
    RECT clock;
    memset(&clock, 0, sizeof(clock));
    if (g_embed.clock) GetWindowRect(g_embed.clock, &clock);
    else if (g_embed.notify) GetWindowRect(g_embed.notify, &clock);
    else if (g_embed.tray) GetWindowRect(g_embed.tray, &clock);
    else return;
    if (clock.bottom - clock.top < 8 && clock.right - clock.left < 8) return;
    int anchor = embed_anchor_x(&g_embed);
    if (anchor < 40) return;
    if (!g_embed.clock && !g_embed.pager && g_embed.notify) {
        UINT dpi = GetDpiForWindow(g_embed.notify);
        if (!dpi) dpi = 96;
        anchor += MulDiv(9, (int)dpi, 96);
    }
    int h = clock.bottom - clock.top;
    int w = widget_w();
    if (h < 8) h = 40;
    int x = anchor - kWidgetGap - w;
    int y = clock.top;
    ShownKey key = make_shown_key(g_taskBg, w, h, 0);
    if (g_widgetKeyOk && shown_key_eq(&key, &g_widgetKey)) {
        RECT cur;
        if (GetWindowRect(g_widget, &cur) && (cur.left != x || cur.top != y || cur.right - cur.left != w || cur.bottom - cur.top != h))
            SetWindowPos(g_widget, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_presentSkip++;
        return;
    }
    HDC scr = GetDC(NULL);
    if (!ensure_widget_dib(scr, w, h)) {
        g_layeredOk = 0;
        ReleaseDC(NULL, scr);
        return;
    }
    HGDIOBJ old = SelectObject(g_wMem, g_wBm);
    RECT rc = {0, 0, w, h};
    paint_widget(g_wMem, rc, &g_sample, g_taskBg);
    BYTE* px = (BYTE*)g_wBits;
    int n = w * h;
    for (int i = 0; i < n; i++) {
        px[3] = 255;
        px += 4;
    }
    {
        int line = scale_px(2, ui_dpi());
        if (line < 1) line = 1;
        if (line > h / 4) line = h / 4;
        BYTE* row = (BYTE*)g_wBits;
        for (int yy = 0; yy < line; yy++) {
            for (int xx = 0; xx < w; xx++) {
                row[0] = row[1] = row[2] = row[3] = 0;
                row += 4;
            }
        }
    }
    POINT dst = {x, y};
    SIZE sz = {w, h};
    POINT src = {0, 0};
    BLENDFUNCTION bf;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    if (!UpdateLayeredWindow(g_widget, scr, &dst, &sz, g_wMem, &src, 0, &bf, ULW_ALPHA)) {
        g_layeredOk = 0;
        LONG ex = GetWindowLongW(g_widget, GWL_EXSTYLE);
        SetWindowLongW(g_widget, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        InvalidateRect(g_widget, NULL, TRUE);
    }
    SelectObject(g_wMem, old);
    ReleaseDC(NULL, scr);
    g_widgetKey = key;
    g_widgetKeyOk = 1;
    g_presentWidget++;
}

static void paint_buf_widget(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    int w = rc.right > 0 ? rc.right : 1, h = rc.bottom > 0 ? rc.bottom : 1;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bm = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    paint_widget(mem, rc, &g_sample, g_taskBg);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem);
    EndPaint(hwnd, &ps);
}
static int ensure_bar_dib(HDC scr, int w, int h) {
    if (g_bBm && g_bBits && g_bMem && g_bW == w && g_bH == h) return 1;
    if (g_bMem) { DeleteDC(g_bMem); g_bMem = 0; }
    if (g_bBm) { DeleteObject(g_bBm); g_bBm = 0; }
    g_bBits = 0; g_bW = g_bH = 0;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_bMem = CreateCompatibleDC(scr);
    g_bBm = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &g_bBits, NULL, 0);
    if (!g_bMem || !g_bBm || !g_bBits) {
        if (g_bBm) { DeleteObject(g_bBm); g_bBm = 0; }
        if (g_bMem) { DeleteDC(g_bMem); g_bMem = 0; }
        g_bBits = 0;
        return 0;
    }
    g_bW = w; g_bH = h;
    return 1;
}

static void present_bar() {
    if (!g_bar || !IsWindowVisible(g_bar)) return;
    RECT wr;
    if (!GetWindowRect(g_bar, &wr)) return;
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (w < 8 || h < 4 || w > 8000 || h > 280) return;
    ShownKey key = make_shown_key(0, w, h, 1);
    if (g_barKeyOk && shown_key_eq(&key, &g_barKey)) {
        g_presentSkip++;
        return;
    }
    HDC scr = GetDC(NULL);
    if (!ensure_bar_dib(scr, w, h)) {
        ReleaseDC(NULL, scr);
        InvalidateRect(g_bar, NULL, FALSE);
        return;
    }
    HGDIOBJ old = SelectObject(g_bMem, g_bBm);
    RECT rc = {0, 0, w, h};
    paint_overlay(g_bMem, rc, &g_sample, 1);
    BYTE* px = (BYTE*)g_bBits;
    for (int i = 0; i < w * h; i++) {
        int b = px[0], g = px[1], r = px[2];
        int a = r;
        if (g > a) a = g;
        if (b > a) a = b;
        if (a < 8) px[0] = px[1] = px[2] = px[3] = 0;
        else px[3] = 255;
        px += 4;
    }
    POINT dst = {wr.left, wr.top};
    SIZE sz = {w, h};
    POINT src = {0, 0};
    BLENDFUNCTION bf;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_bar, scr, &dst, &sz, g_bMem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(g_bMem, old);
    ReleaseDC(NULL, scr);
    g_barKey = key;
    g_barKeyOk = 1;
    g_presentBar++;
}

static COLORREF g_lastTarget = RGB(0, 0, 0);
static void calibrate_bg() {
    if (!g_widget || !IsWindowVisible(g_widget)) return;
    DWORD now = GetTickCount();
    // After the first match, only re-sample every 5s. Taskbar theme changes
    // are rare; GetPixel is expensive relative to our budget.
    if (g_calibrated && (now - g_lastCalibMs) < 5000) return;
    COLORREF target = sample_bg();
    g_lastCalibMs = now;
    g_calibrated = 1;
    g_calibRuns++;
    g_lastTarget = target;
    if (target == g_taskBg) return;
    g_taskBg = target;
    g_widgetKeyOk = 0; // bg changed → next present redraws
}

static void paint_buf_bar(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    int w = rc.right > 0 ? rc.right : 1, h = rc.bottom > 0 ? rc.bottom : 1;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bm = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    paint_overlay(mem, rc, &g_sample, 0);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem);
    EndPaint(hwnd, &ps);
}
static void paint_buf_details(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    int w = rc.right > 0 ? rc.right : 1, h = rc.bottom > 0 ? rc.bottom : 1;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bm = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    paint_details(mem, rc, g_module, &g_sample, &g_hist, g_procs, g_procN, g_hits, &g_hitN);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem);
    ShownKey key = make_shown_key(0, w, h, 0);
    key.mode = details_light_theme();
    g_detailsKey = key;
    g_detailsKeyOk = 1;
    g_presentDetails++;
    EndPaint(hwnd, &ps);
}


static void apply_prefs() {
    save_config();
    update_mode();
    if (g_widget && IsWindowVisible(g_widget)) present_widget();
    if (g_bar && IsWindowVisible(g_bar)) {
        place_bar();
    }
    if (g_settings && IsWindowVisible(g_settings)) InvalidateRect(g_settings, NULL, FALSE);
}

static void show_settings() {
    if (!g_settings) return;
    ui_prefs()->autostart = autostart_enabled();
    int dpi = ui_dpi();
    int w = scale_px(400, dpi);
    int h = scale_px(kSettingsH, dpi);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (h > work.bottom - work.top - 16) h = work.bottom - work.top - 16;
    int x = work.right - w - 16;
    int y = work.top + 16;
    SetWindowPos(g_settings, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW);
    HRGN rg = CreateRoundRectRgn(0, 0, w + 1, h + 1, 28, 28);
    if (rg) SetWindowRgn(g_settings, rg, TRUE);
    SetForegroundWindow(g_settings);
    InvalidateRect(g_settings, NULL, FALSE);
}

static void settings_click(int id) {
    UiPrefs* p = ui_prefs();
    if (id == 10) { ShowWindow(g_settings, SW_HIDE); return; }
    if (id == 300) {
        autostart_set(!autostart_enabled());
        InvalidateRect(g_settings, NULL, FALSE);
        return;
    }
    if (id >= 100 && id <= 104) p->desk[id - 100] = !p->desk[id - 100];
    else if (id == 106) p->fpsDesk = !p->fpsDesk;
    else if (id >= 110 && id <= 114) p->game[id - 110] = !p->game[id - 110];
    else if (id == 116) p->fpsGame = !p->fpsGame;
    else if (id == 200 && p->deskScale > 70) p->deskScale -= 10;
    else if (id == 201 && p->deskScale < 160) p->deskScale += 10;
    else if (id == 210 && p->gameScale > 70) p->gameScale -= 10;
    else if (id == 211 && p->gameScale < 180) p->gameScale += 10;
    else return;
    apply_prefs();
}

static LRESULT CALLBACK settings_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        int w = rc.right > 0 ? rc.right : 1, h = rc.bottom > 0 ? rc.bottom : 1;
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bm = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old = SelectObject(mem, bm);
        ui_prefs()->autostart = autostart_enabled(); // show the real registry state
        paint_settings(mem, rc, g_setHits, &g_setHitN);
        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bm); DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_LBUTTONUP) {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        for (int i = 0; i < g_setHitN; i++) {
            if (!PtInRect(&g_setHits[i].rc, pt)) continue;
            settings_click(g_setHits[i].id);
            break;
        }
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { ShowWindow(hwnd, SW_HIDE); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_menu(HWND hwnd, int sx, int sy) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"\u6253\u5f00\u8be6\u60c5");
    AppendMenuW(menu, MF_STRING, 2, g_overlay ? L"\u5173\u95ed\u6e38\u620f\u9876\u90e8\u6761" : L"\u6253\u5f00\u6e38\u620f\u9876\u90e8\u6761");
    AppendMenuW(menu, MF_STRING, 4, L"\u8bbe\u7f6e");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 3, L"\u9000\u51fa");
    SetForegroundWindow(hwnd);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, sx, sy, 0, hwnd, NULL);
    DestroyMenu(menu);
    if (cmd == 1) show_details();
    else if (cmd == 2) toggle_overlay();
    else if (cmd == 3) request_quit();
    else if (cmd == 4) show_settings();
}

static LRESULT CALLBACK widget_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) { paint_buf_widget(hwnd); return 0; }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_NCHITTEST) return HTCLIENT;
    if (msg == WM_LBUTTONUP) { toggle_details(); return 0; }
    if (msg == WM_RBUTTONUP) {
        POINT p; GetCursorPos(&p);
        show_menu(hwnd, p.x, p.y);
        return 0;
    }
    if (msg == WM_DPICHANGED) { ui_set_dpi(HIWORD(wp)); update_mode(); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static LRESULT CALLBACK bar_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) { paint_buf_bar(hwnd); return 0; }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static LRESULT CALLBACK details_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) { paint_buf_details(hwnd); return 0; }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_LBUTTONUP) {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        for (int i = 0; i < g_hitN; i++) {
            if (!PtInRect(&g_hits[i].rc, p)) continue;
            if (g_hits[i].id == 10) {
                ShowWindow(hwnd, SW_HIDE);
                sensors_set_heavy(0);
            }
            break;
        }
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
        int ms = (int)(GetTickCount() - g_shownAt);
        if (should_close_on_deactivate(ms)) ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static DWORD WINAPI timer_thread_main(void*) {
    DWORD modeDue = GetTickCount();
    DWORD sampleDue = modeDue + 1000;
    for (;;) {
        DWORD now = GetTickCount();
        DWORD waitMode = (modeDue > now) ? (modeDue - now) : 0;
        DWORD waitSample = (sampleDue > now) ? (sampleDue - now) : 0;
        DWORD wait = waitMode < waitSample ? waitMode : waitSample;
        if (wait < 1) wait = 1;
        if (wait > 250) wait = 250;
        DWORD wr = WaitForSingleObject(g_timerStop, wait);
        if (wr == WAIT_OBJECT_0) break;
        if (!g_ctl || g_quit) continue;
        now = GetTickCount();
        if ((int)(now - modeDue) >= 0) {
            PostMessageW(g_ctl, WM_LUMEN_TICK, 1, 0);
            modeDue = now + 250;
        }
        if ((int)(now - sampleDue) >= 0) {
            PostMessageW(g_ctl, WM_LUMEN_TICK, 2, 0);
            sampleDue = now + 1000;
        }
    }
    return 0;
}

static void start_timer_thread() {
    if (g_timerThread) return;
    g_timerStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_timerThread = CreateThread(NULL, 0, timer_thread_main, NULL, 0, NULL);
}

static void stop_timer_thread() {
    if (g_timerStop) SetEvent(g_timerStop);
    if (g_timerThread) {
        WaitForSingleObject(g_timerThread, 2000);
        CloseHandle(g_timerThread);
        g_timerThread = 0;
    }
    if (g_timerStop) { CloseHandle(g_timerStop); g_timerStop = 0; }
}

static LRESULT CALLBACK ctl_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER || msg == WM_LUMEN_TICK) {
        if (wp == 1) poll_mode();
        else if (wp == 2) {
            g_wakeSample++;
            int detailsOn = g_details && IsWindowVisible(g_details);
            sensors_set_heavy(0);
            sensors_tick(&g_sample);
            // History/process list are unused by the simplified details panel.
            if (g_mode == kModeDesktop && g_widget && IsWindowVisible(g_widget)) {
                // Occasional tray re-layout in case the shell moved icons.
                DWORD now = GetTickCount();
                if (!g_lastEmbedMs || (now - g_lastEmbedMs) > 4000) {
                    embed_relayout(&g_embed, g_widget, widget_w());
                    g_lastEmbedMs = now;
                }
                calibrate_bg();
                present_widget();
            }
            sync_fps();
            if (g_bar && IsWindowVisible(g_bar)) present_bar();
            if (detailsOn) {
                RECT drc; GetClientRect(g_details, &drc);
                ShownKey dk = make_shown_key(0, drc.right, drc.bottom, 0);
                dk.mode = details_light_theme();
                if (!g_detailsKeyOk || !shown_key_eq(&dk, &g_detailsKey))
                    InvalidateRect(g_details, NULL, FALSE);
                else
                    g_presentDetailsSkip++;
            }
            if (g_watch) write_status();
        }
        return 0;
    }
    if (msg == WM_HOTKEY) {
        if (wp == 1) toggle_overlay();
        else if (wp == 2) toggle_details();
        return 0;
    }
    if (msg == WM_COPYDATA) {
        const COPYDATASTRUCT* cd = (const COPYDATASTRUCT*)lp;
        if (cd && cd->cbData == sizeof(Ipc)) handle_ipc((const Ipc*)cd->lpData);
        return 1;
    }
    if (msg == WM_DISPLAYCHANGE || msg == WM_SETTINGCHANGE) {
        g_taskBg = sample_bg();
        update_mode();
        return 0;
    }
    if (msg == WM_ENDSESSION) { embed_restore(&g_embed); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static ATOM reg_class(const wchar_t* name, WNDPROC proc, UINT style) {
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = proc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = name;
    wc.style = style;
    return RegisterClassW(&wc);
}

static int forward_or_run(int argc, wchar_t** argv) {
    Ipc m;
    memset(&m, 0, sizeof(m));
    int have = 0;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--quit")) { m.action = ACT_QUIT; have = 1; }
        else if (!wcscmp(argv[i], L"--toggle-overlay")) { m.action = ACT_TOGGLE; have = 1; }
        else if (!wcscmp(argv[i], L"--details")) { m.action = ACT_DETAILS; have = 1; }
        else if (!wcscmp(argv[i], L"--hide-details")) { m.action = ACT_HIDE; have = 1; }
        else if (!wcscmp(argv[i], L"--layout") && i + 1 < argc) { ++i; } // legacy: only one style remains
        else if (!wcscmp(argv[i], L"--dump")) { m.action = ACT_DUMP; have = 1; }
        else if (!wcscmp(argv[i], L"--shot") && i + 1 < argc) { m.action = ACT_SHOT; lstrcpynW(m.path, argv[++i], 260); have = 1; }
        else if (!wcscmp(argv[i], L"--shot-details") && i + 1 < argc) { m.action = ACT_SHOTDET; lstrcpynW(m.path, argv[++i], 260); have = 1; }
        else if (!wcscmp(argv[i], L"--settings")) { m.action = ACT_SETTINGS; have = 1; }
        else if (!wcscmp(argv[i], L"--shot-settings") && i + 1 < argc) { m.action = ACT_SHOTSET; lstrcpynW(m.path, argv[++i], 260); have = 1; }
        else if (!wcscmp(argv[i], L"--shot-bar") && i + 1 < argc) { m.action = ACT_SHOTBAR; lstrcpynW(m.path, argv[++i], 260); have = 1; }
    }
    if (!have) {
        if (argc > 1) return 0; // unknown or legacy arguments: leave the running instance alone
        m.action = ACT_SETTINGS;
    }
    HWND ctl = FindWindowW(L"LumenCtl", L"LumenCtl");
    // The running instance may still be starting up; wait briefly for its control window.
    for (int i = 0; !ctl && i < 40; i++) {
        Sleep(50);
        ctl = FindWindowW(L"LumenCtl", L"LumenCtl");
    }
    if (!ctl) return 0;
    COPYDATASTRUCT cd;
    cd.dwData = 1;
    cd.cbData = sizeof(m);
    cd.lpData = &m;
    SendMessageW(ctl, WM_COPYDATA, 0, (LPARAM)&cd);
    return 1;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    g_inst = inst;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        if (!wcscmp(argv[i], L"--self-test")) {
            const wchar_t* path = (i + 1 < argc) ? argv[i + 1] : L"selftest-result.txt";
            int rc = run_self_tests(path);
            LocalFree(argv);
            return rc;
        }
    }
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"Local\\Lumen.Monitor.Single");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        int forwarded = forward_or_run(argc, argv);
        if (argv) LocalFree(argv);
        if (mutex) CloseHandle(mutex);
        return forwarded ? 0 : 0;
    }
    for (int i = 1; argv && i < argc; i++) if (!wcscmp(argv[i], L"--watch")) g_watch = 1;
    if (argv) LocalFree(argv);

    become_dpi_aware();
    disable_execution_throttling();
    load_config();
    memset(&g_hist, 0, sizeof(g_hist));
    sensors_open(&g_sample);
    Sleep(280);
    sensors_tick(&g_sample);
    // details panel no longer needs history or process list at startup
    embed_init(&g_embed);
    g_taskBg = sample_bg();

    reg_class(L"LumenWidget", widget_proc, 0);
    reg_class(L"LumenBar", bar_proc, 0);
    reg_class(L"LumenDetails", details_proc, CS_DROPSHADOW);
    reg_class(L"LumenCtl", ctl_proc, 0);
    reg_class(L"LumenSettings", settings_proc, CS_DROPSHADOW);

    HWND parent = g_embed.notify ? g_embed.notify : HWND_MESSAGE;
    // Top-level layered popup. A child of the tray is recolored by the light
    // taskbar theme, so dark text becomes a faint accent. This window is
    // placed in the gap beside the clock and composited from our own pixels.
    (void)parent;
    g_widget = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
                               L"LumenWidget", L"Lumen",
                               WS_POPUP, 0, 0, widget_w(), 40, 0, 0, inst, 0);
    // Not layered: a layered strip keeps mouse hits even when WM_NCHITTEST returns
    // HTTRANSPARENT. The solid strip is only a few pixels tall, and clicks pass through.
    g_bar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                            L"LumenBar", L"LumenBar", WS_POPUP, 0, 0, 10, 10, 0, 0, inst, 0);
    g_details = CreateWindowExW(WS_EX_TOOLWINDOW, L"LumenDetails", L"Lumen",
                                WS_POPUP, 0, 0, 420, 660, 0, 0, inst, 0);
    g_ctl = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"LumenCtl", L"LumenCtl",
                            WS_POPUP, -32000, -32000, 1, 1, 0, 0, inst, 0);
    g_settings = CreateWindowExW(WS_EX_TOOLWINDOW, L"LumenSettings", L"Lumen",
                                 WS_POPUP, 0, 0, 400, kSettingsH, 0, 0, inst, 0);
    update_mode();
    if (g_mode == kModeDesktop && g_widget) {
        ShowWindow(g_widget, SW_SHOWNOACTIVATE);
        UpdateWindow(g_widget);
    }
    if (g_ctl) {
        // Prefer a waitable thread + PostMessage. SetTimer is coalesced/suspended
        // for background tool windows under EcoQoS even after opting out.
        start_timer_thread();
        RegisterHotKey(g_ctl, 1, MOD_CONTROL | MOD_ALT, 'L');
        RegisterHotKey(g_ctl, 2, MOD_CONTROL | MOD_ALT, 'D');
    }
    if (g_watch) write_status();
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (mutex) CloseHandle(mutex);
    return 0;
}

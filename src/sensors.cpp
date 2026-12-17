#include "logic.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <psapi.h>
#include <pdh.h>
#include <dxgi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HQUERY g_cpuQ = 0, g_gpuQ = 0;
static HCOUNTER g_cpuC = 0, g_cpuTotal = 0, g_gpuC = 0, g_dedC = 0, g_shaC = 0;
static int g_cpuOpen = 0, g_gpuOpen = 0;
static int g_heavy = 1; // details extras: dedicated/shared Mb, etc.
static BYTE* g_pdhBuf = 0;
static DWORD g_pdhCap = 0;

void sensors_set_heavy(int on) { g_heavy = on ? 1 : 0; }

static BYTE* pdh_buf(DWORD need) {
    if (need < 64) need = 64;
    if (g_pdhBuf && g_pdhCap >= need) return g_pdhBuf;
    BYTE* n = (BYTE*)realloc(g_pdhBuf, need + 64);
    if (!n) return 0;
    g_pdhBuf = n;
    g_pdhCap = need + 64;
    return g_pdhBuf;
}

struct PidGpu { unsigned pid; double v; };
static PidGpu g_pids[256];
static int g_pidN = 0;

struct PPI {
    LARGE_INTEGER IdleTime, KernelTime, UserTime, DpcTime, InterruptTime;
    ULONG InterruptCount;
};
static PPI g_prevP[64];
static int g_haveP = 0;

static uint64_t ft_u(const FILETIME& f) {
    ULARGE_INTEGER u;
    u.LowPart = f.dwLowDateTime;
    u.HighPart = f.dwHighDateTime;
    return u.QuadPart;
}
static uint64_t g_selfPrev = 0, g_wallPrev = 0;
static int g_selfHave = 0;
static uint64_t g_cpuWall = 0, g_cpuWallStart = 0;
static int g_cpuSpanMs = 0;
static double g_cpuHeld = -1;

double sensors_pid_gpu(unsigned pid) {
    for (int i = 0; i < g_pidN; i++) if (g_pids[i].pid == pid) return g_pids[i].v;
    return 0;
}

static void read_names(Sample* s) {
    DWORD n = 128;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, NULL, s->cpuName, &n) != ERROR_SUCCESS) {
        wcscpy(s->cpuName, L"CPU");
    }
    while (s->cpuName[0] && s->cpuName[wcslen(s->cpuName) - 1] == L' ') s->cpuName[wcslen(s->cpuName) - 1] = 0;
    wcscpy(s->gpuName, L"GPU");
    IDXGIFactory1* fac = 0;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) {
        IDXGIAdapter1* ad = 0;
        if (SUCCEEDED(fac->EnumAdapters1(0, &ad))) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(ad->GetDesc1(&d))) {
                wcsncpy(s->gpuName, d.Description, 127);
                s->gpuName[127] = 0;
            }
            ad->Release();
        }
        fac->Release();
    }
}

static void read_cpu_time(Sample* s, double* ntCores, int* ntN) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    typedef LONG (NTAPI *Fn)(ULONG, PVOID, ULONG, PULONG);
    Fn q = nt ? (Fn)GetProcAddress(nt, "NtQuerySystemInformation") : 0;
    *ntN = 0;
    if (!q) return;
    PPI cur[64];
    ULONG ret = 0;
    if (q(8, cur, sizeof(cur), &ret) < 0) return;
    int n = (int)(ret / sizeof(PPI));
    if (n <= 0 || n > 64) return;
    if (g_haveP) {
        double sum = 0;
        for (int i = 0; i < n; i++) {
            uint64_t idle = (uint64_t)(cur[i].IdleTime.QuadPart - g_prevP[i].IdleTime.QuadPart);
            uint64_t kern = (uint64_t)(cur[i].KernelTime.QuadPart - g_prevP[i].KernelTime.QuadPart);
            uint64_t user = (uint64_t)(cur[i].UserTime.QuadPart - g_prevP[i].UserTime.QuadPart);
            uint64_t total = kern + user;
            double pct = total ? 100.0 * (double)(total - idle) / (double)total : 0;
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            ntCores[i] = pct;
            sum += pct;
        }
        s->cpuTime = sum / n;
        *ntN = n;
    }
    memcpy(g_prevP, cur, sizeof(PPI) * n);
    g_haveP = 1;
}

static int valid_status(DWORD st) {
    return st == 0 || st == 1;
}

static void read_cpu_utility(Sample* s) {
    if (!g_cpuOpen) return;
    FILETIME nowft;
    GetSystemTimeAsFileTime(&nowft);
    uint64_t now = ft_u(nowft);
    // A second collect inside the same second publishes a short, noisy rate.
    // The PDH timestamp is not wall-clock UTC on this machine, so the hold
    // is measured from our own previous collect.
    if (g_cpuWall && g_cpuHeld >= 0 && now > g_cpuWall && (now - g_cpuWall) < 8000000ULL) {
        s->cpuUtil = g_cpuHeld;
        s->cpuWindowStart = g_cpuWallStart;
        s->cpuWindowEnd = g_cpuWall;
        s->cpuWindowMs = g_cpuSpanMs;
        return;
    }
    PdhCollectQueryData(g_cpuQ);
    DWORD sz = 0, count = 0;
    if (PdhGetFormattedCounterArrayW(g_cpuC, PDH_FMT_DOUBLE, &sz, &count, NULL) != (PDH_STATUS)0x800007D2 && sz == 0)
        return;
    if (sz < 16) return;
    BYTE* buf = pdh_buf(sz + 32);
    if (!buf) return;
    if (PdhGetFormattedCounterArrayW(g_cpuC, PDH_FMT_DOUBLE, &sz, &count, (PDH_FMT_COUNTERVALUE_ITEM_W*)buf) != ERROR_SUCCESS) {
        return;
    }
    PDH_FMT_COUNTERVALUE_ITEM_W* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf;
    for (DWORD i = 0; i < count; i++) {
        if (!valid_status(items[i].FmtValue.CStatus)) continue;
        const wchar_t* name = items[i].szName ? items[i].szName : L"";
        double v = items[i].FmtValue.doubleValue;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        if (wcsstr(name, L"_Total")) continue;
        const wchar_t* comma = wcschr(name, L',');
        if (!comma) continue;
        int idx = _wtoi(comma + 1);
        if (idx >= 0 && idx < 64) {
            s->cores[idx] = v;
            if (idx + 1 > s->coreCount) s->coreCount = idx + 1;
        }
    }
    PDH_FMT_COUNTERVALUE one;
    if (g_cpuTotal && PdhGetFormattedCounterValue(g_cpuTotal, PDH_FMT_DOUBLE, NULL, &one) == ERROR_SUCCESS && valid_status(one.CStatus)) {
        double v = one.doubleValue;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        s->cpuUtil = v;
    } else if (s->coreCount > 0) {
        double sum = 0;
        for (int i = 0; i < s->coreCount; i++) sum += s->cores[i];
        s->cpuUtil = sum / s->coreCount;
    }
    s->cpuWindowStart = g_cpuWall;
    s->cpuWindowEnd = now;
    s->cpuWindowMs = (g_cpuWall && now > g_cpuWall) ? (int)((now - g_cpuWall) / 10000ULL) : 0;
    g_cpuWallStart = g_cpuWall;
    g_cpuWall = now;
    g_cpuSpanMs = s->cpuWindowMs;
    if (s->cpuUtil >= 0) g_cpuHeld = s->cpuUtil;
}

static void add_pid(unsigned pid, double v) {
    for (int i = 0; i < g_pidN; i++) if (g_pids[i].pid == pid) { g_pids[i].v += v; if (g_pids[i].v > 100) g_pids[i].v = 100; return; }
    if (g_pidN < 256) { g_pids[g_pidN].pid = pid; g_pids[g_pidN].v = v; g_pidN++; }
}

static void read_gpu(Sample* s) {
    s->gpu = -1;
    s->gpuCopy = s->gpuDecode = s->gpuEncode = -1;
    s->dedicatedMb = s->sharedMb = -1;
    s->gpuInstances = 0;
    g_pidN = 0;
    if (!g_gpuOpen) return;
    PdhCollectQueryData(g_gpuQ);
    DWORD sz = 0, count = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(g_gpuC, PDH_FMT_DOUBLE, &sz, &count, NULL);
    if (sz < 16) {
        s->gpu = 0;
        return;
    }
    BYTE* buf = pdh_buf(sz + 64);
    if (!buf) return;
    st = PdhGetFormattedCounterArrayW(g_gpuC, PDH_FMT_DOUBLE, &sz, &count, (PDH_FMT_COUNTERVALUE_ITEM_W*)buf);
    if (st != ERROR_SUCCESS) { return; }
    struct Acc { wchar_t key[72]; int kind; double sum; };
    Acc acc[96];
    int nacc = 0;
    int saw3d = 0;
    PDH_FMT_COUNTERVALUE_ITEM_W* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf;
    for (DWORD i = 0; i < count; i++) {
        if (!items[i].szName || !valid_status(items[i].FmtValue.CStatus)) continue;
        unsigned pid = 0; wchar_t et[32], key[72];
        et[0] = 0; key[0] = 0;
        if (!parse_gpu_instance(items[i].szName, &pid, et, 32, key, 72)) continue;
        s->gpuInstances++;
        int kind = eng_kind(et);
        if (kind == 1) saw3d = 1;
        double v = items[i].FmtValue.doubleValue;
        if (v < 0) v = 0;
        int found = -1;
        for (int a = 0; a < nacc; a++) if (wcscmp(acc[a].key, key) == 0) { found = a; break; }
        if (found < 0 && nacc < 96) {
            found = nacc++;
            wcsncpy(acc[found].key, key, 71);
            acc[found].key[71] = 0;
            acc[found].kind = kind;
            acc[found].sum = 0;
        }
        if (found >= 0) acc[found].sum += v;
        if (kind == 1) add_pid(pid, v);
    }
    double m3 = 0, mc = 0, md = 0, me = 0;
    int h3 = 0, hc = 0, hd = 0, he = 0;
    for (int a = 0; a < nacc; a++) {
        double v = acc[a].sum;
        if (v > 100) v = 100;
        if (acc[a].kind == 1) { h3 = 1; if (v > m3) m3 = v; }
        if (acc[a].kind == 2) { hc = 1; if (v > mc) mc = v; }
        if (acc[a].kind == 3) { hd = 1; if (v > md) md = v; }
        if (acc[a].kind == 4) { he = 1; if (v > me) me = v; }
    }
    if (h3 || saw3d) s->gpu = m3;
    if (hc) s->gpuCopy = mc;
    if (hd) s->gpuDecode = md;
    if (he) s->gpuEncode = me;

    if (!g_heavy) {
        // Keep last known adapter memory when details are closed.
        return;
    }
    auto one = [](HCOUNTER c) -> double {
        if (!c) return -1;
        DWORD sz = 0, count = 0;
        PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &sz, &count, NULL);
        if (sz < 16) return -1;
        BYTE* b = pdh_buf(sz + 16);
        if (!b) return -1;
        double mb = -1;
        if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &sz, &count, (PDH_FMT_COUNTERVALUE_ITEM_W*)b) == ERROR_SUCCESS && count > 0) {
            PDH_FMT_COUNTERVALUE_ITEM_W* it = (PDH_FMT_COUNTERVALUE_ITEM_W*)b;
            if (valid_status(it[0].FmtValue.CStatus)) mb = it[0].FmtValue.doubleValue / (1024.0 * 1024.0);
        }
        return mb;
    };
    s->dedicatedMb = one(g_dedC);
    s->sharedMb = one(g_shaC);
}

static void read_memory(Sample* s) {
    MEMORYSTATUSEX m;
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m)) {
        s->memPct = (double)m.dwMemoryLoad;
        s->memTotal = m.ullTotalPhys;
        s->memAvail = m.ullAvailPhys;
        s->memUsed = m.ullTotalPhys > m.ullAvailPhys ? m.ullTotalPhys - m.ullAvailPhys : 0;
    }
    PERFORMANCE_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    pi.cb = sizeof(pi);
    if (GetPerformanceInfo(&pi, sizeof(pi))) {
        s->memCache = (uint64_t)pi.SystemCache * pi.PageSize;
        s->commitUsed = (uint64_t)pi.CommitTotal * pi.PageSize;
        s->commitLimit = (uint64_t)pi.CommitLimit * pi.PageSize;
    }
}

static void read_self(Sample* s) {
    FILETIME c, e, k, u, now;
    uint64_t cpu = 0;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) cpu = ft_u(k) + ft_u(u);
    GetSystemTimeAsFileTime(&now);
    uint64_t wall = ft_u(now);
    int ncpu = s->coreCount > 0 ? s->coreCount : (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (g_selfHave && wall > g_wallPrev && cpu >= g_selfPrev)
        s->selfCpu = proc_cpu_pct(cpu - g_selfPrev, wall - g_wallPrev, ncpu);
    g_selfPrev = cpu;
    g_wallPrev = wall;
    g_selfHave = 1;
    PROCESS_MEMORY_COUNTERS_EX pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) {
        s->selfWs = pmc.WorkingSetSize;
        s->selfPrivate = pmc.PrivateUsage;
    }
}

void sensors_open(Sample* s) {
    memset(s, 0, sizeof(*s));
    s->cpuUtil = s->cpuTime = s->gpu = s->cpuTemp = s->gpuTemp = -1;
    s->gpuCopy = s->gpuDecode = s->gpuEncode = -1;
    s->dedicatedMb = s->sharedMb = -1;
    s->selfCpu = -1;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    read_names(s);
    if (PdhOpenQueryW(NULL, 0, &g_cpuQ) == ERROR_SUCCESS &&
        PdhAddEnglishCounterW(g_cpuQ, L"\\Processor Information(*)\\% Processor Utility", 0, &g_cpuC) == ERROR_SUCCESS) {
        PdhAddEnglishCounterW(g_cpuQ, L"\\Processor Information(_Total)\\% Processor Utility", 0, &g_cpuTotal);
        PdhCollectQueryData(g_cpuQ);
        g_cpuOpen = 1;
    }
    if (PdhOpenQueryW(NULL, 0, &g_gpuQ) == ERROR_SUCCESS &&
        PdhAddEnglishCounterW(g_gpuQ, L"\\GPU Engine(*)\\Utilization Percentage", 0, &g_gpuC) == ERROR_SUCCESS) {
        PdhAddEnglishCounterW(g_gpuQ, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &g_dedC);
        PdhAddEnglishCounterW(g_gpuQ, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &g_shaC);
        PdhCollectQueryData(g_gpuQ);
        g_gpuOpen = 1;
    }
    // Thermal zones are queried once. This VM has the counter set and zero instances.
    HQUERY tq = 0; HCOUNTER tc = 0;
    if (PdhOpenQueryW(NULL, 0, &tq) == ERROR_SUCCESS) {
        if (PdhAddEnglishCounterW(tq, L"\\Thermal Zone Information(*)\\Temperature", 0, &tc) == ERROR_SUCCESS) {
            PdhCollectQueryData(tq);
            DWORD sz = 0, count = 0;
            PdhGetFormattedCounterArrayW(tc, PDH_FMT_DOUBLE, &sz, &count, NULL);
            if (count > 0 && sz > 16) {
                BYTE* b = (BYTE*)malloc(sz);
                if (b && PdhGetFormattedCounterArrayW(tc, PDH_FMT_DOUBLE, &sz, &count, (PDH_FMT_COUNTERVALUE_ITEM_W*)b) == ERROR_SUCCESS) {
                    PDH_FMT_COUNTERVALUE_ITEM_W* it = (PDH_FMT_COUNTERVALUE_ITEM_W*)b;
                    if (valid_status(it[0].FmtValue.CStatus)) s->cpuTemp = it[0].FmtValue.doubleValue - 273.15;
                }
                free(b);
            }
        }
        PdhCloseQuery(tq);
    }
}

void sensors_tick(Sample* s) {
    double ntCores[64];
    int ntN = 0;
    memset(ntCores, 0, sizeof(ntCores));
    s->coreCount = 0;
    read_cpu_time(s, ntCores, &ntN);
    read_cpu_utility(s);
    if (s->coreCount == 0 && ntN > 0) {
        s->coreCount = ntN;
        for (int i = 0; i < ntN; i++) s->cores[i] = ntCores[i];
    }
    read_gpu(s);
    read_memory(s);
    read_self(s);
    s->ready = (s->cpuUtil >= 0 || s->cpuTime >= 0) ? 1 : s->ready;
}

void sensors_close() {
    if (g_cpuQ) PdhCloseQuery(g_cpuQ);
    if (g_gpuQ) PdhCloseQuery(g_gpuQ);
    g_cpuQ = g_gpuQ = 0;
    free(g_pdhBuf);
    g_pdhBuf = 0;
    g_pdhCap = 0;
}

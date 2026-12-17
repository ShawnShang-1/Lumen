#include "logic.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stdlib.h>
#include <string.h>

extern double sensors_pid_gpu(unsigned pid);

struct Prev { DWORD pid; uint64_t cpu; uint64_t wall; };
static Prev g_prev[512];
static int g_prevN = 0;
static int g_hadBase = 0;
static int g_windowMs = 0;
static uint64_t g_systemWs = 0;
static uint64_t g_registryWs = 0;

int procs_had_base(void) { return g_hadBase; }
int procs_window_ms(void) { return g_windowMs; }
void procs_ws(uint64_t* systemWs, uint64_t* registryWs) {
    if (systemWs) *systemWs = g_systemWs;
    if (registryWs) *registryWs = g_registryWs;
}

static uint64_t ft_u(const FILETIME& f) {
    ULARGE_INTEGER u;
    u.LowPart = f.dwLowDateTime;
    u.HighPart = f.dwHighDateTime;
    return u.QuadPart;
}

static uint64_t prev_cpu(DWORD pid, uint64_t* wall) {
    for (int i = 0; i < g_prevN; i++) if (g_prev[i].pid == pid) { *wall = g_prev[i].wall; return g_prev[i].cpu; }
    *wall = 0;
    return 0;
}

typedef struct _LUMEN_UNICODE_STRING {
    unsigned short Length;
    unsigned short MaximumLength;
    wchar_t* Buffer;
} LUMEN_UNICODE_STRING;

typedef struct _LUMEN_SPI {
    unsigned long NextEntryOffset;
    unsigned long NumberOfThreads;
    long long WorkingSetPrivateSize;
    unsigned long HardFaultCount;
    unsigned long NumberOfThreadsHighWatermark;
    unsigned long long CycleTime;
    long long CreateTime;
    long long UserTime;
    long long KernelTime;
    LUMEN_UNICODE_STRING ImageName;
    long BasePriority;
    void* UniqueProcessId;
    void* InheritedFromUniqueProcessId;
    unsigned long HandleCount;
    unsigned long SessionId;
    unsigned long long UniqueProcessKey;
    unsigned long long PeakVirtualSize;
    unsigned long long VirtualSize;
    unsigned long PageFaultCount;
    unsigned long long PeakWorkingSetSize;
    unsigned long long WorkingSetSize;
} LUMEN_SPI;

int procs_top(ProcRow* out, int cap, int key, int ncpu) {
    if (cap <= 0) return 0;
    if (ncpu <= 0) ncpu = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    typedef long (NTAPI *NtQSI)(unsigned long, void*, unsigned long, unsigned long*);
    NtQSI q = (NtQSI)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    ProcRow tmp[400];
    uint64_t cpus[400];
    int n = 0;
    int anyBase = 0;
    uint64_t systemWs = 0, registryWs = 0;
    uint64_t baseWall = (g_prevN > 0) ? g_prev[0].wall : 0;
    FILETIME nowft;
    GetSystemTimeAsFileTime(&nowft);
    uint64_t now = ft_u(nowft);
    unsigned long bytes = 256 * 1024;
    void* buf = 0;
    long st = -1;
    if (q) {
        for (int attempt = 0; attempt < 4; attempt++) {
            buf = realloc(buf, bytes);
            if (!buf) break;
            unsigned long ret = 0;
            st = q(5, buf, bytes, &ret);
            if (st == 0) break;
            bytes *= 2;
        }
    }
    if (q && st == 0 && buf) {
        unsigned char* p = (unsigned char*)buf;
        for (;;) {
            LUMEN_SPI* sp = (LUMEN_SPI*)p;
            unsigned pid = (unsigned)(ULONG_PTR)sp->UniqueProcessId;
            if (pid != 0 && n < 400) {
                uint64_t cpu = (uint64_t)sp->KernelTime + (uint64_t)sp->UserTime;
                uint64_t prevWall = 0;
                uint64_t prev = prev_cpu(pid, &prevWall);
                double pct = 0;
                if (prevWall && now > prevWall && cpu >= prev) {
                    pct = proc_cpu_pct(cpu - prev, now - prevWall, ncpu);
                    anyBase = 1;
                }
                ProcRow& r = tmp[n];
                memset(&r, 0, sizeof(r));
                r.pid = pid;
                r.cpu = pct;
                // WorkingSetSize matches PowerShell WorkingSet64 and
                // \Process(*)\Working Set. It is not the private working set.
                r.ws = sp->WorkingSetSize;
                r.gpu = sensors_pid_gpu(pid);
                if (sp->ImageName.Buffer && sp->ImageName.Length > 0) {
                    int chars = sp->ImageName.Length / (int)sizeof(wchar_t);
                    if (chars > 63) chars = 63;
                    memcpy(r.name, sp->ImageName.Buffer, chars * sizeof(wchar_t));
                    r.name[chars] = 0;
                } else {
                    lstrcpyW(r.name, L"System");
                }
                if (pid == 4 || lstrcmpiW(r.name, L"System") == 0) systemWs = r.ws;
                if (lstrcmpiW(r.name, L"Registry") == 0) registryWs = r.ws;
                cpus[n] = cpu;
                n++;
            }
            if (!sp->NextEntryOffset) break;
            p += sp->NextEntryOffset;
        }
    }
    free(buf);
    g_hadBase = anyBase;
    g_windowMs = (baseWall && now > baseWall) ? (int)((now - baseWall) / 10000) : 0;
    g_systemWs = systemWs;
    g_registryWs = registryWs;
    if (!n) return 0;
    g_prevN = n;
    for (int i = 0; i < n; i++) {
        g_prev[i].pid = tmp[i].pid;
        g_prev[i].cpu = cpus[i];
        g_prev[i].wall = now;
    }
    sort_procs(tmp, n, key);
    int keep = n < cap ? n : cap;
    for (int i = 0; i < keep; i++) out[i] = tmp[i];
    return keep;
}

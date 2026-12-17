#include "ui.h"
#include <evntrace.h>
#include <evntcons.h>
#include <string.h>
#include <tlhelp32.h>

// In-process ETW consumer. No helper process and no injection.
// Microsoft-Windows-DXGI Present::Start is event 42.

static const GUID kDxgi = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}};
static const wchar_t* kSession = L"LumenFps";

static TRACEHANDLE g_session = 0;
static TRACEHANDLE g_trace = 0;
static HANDLE g_thread = 0;
static volatile LONG g_run = 0;
static CRITICAL_SECTION g_cs;
static int g_csReady = 0;

struct Bucket {
    DWORD pid;
    unsigned long long swap;
    int count;
    long long stamp[192];
    int stampN;
};
static Bucket g_bucket[32];
static int g_bucketN = 0;
static DWORD g_target = 0;
static DWORD g_windowStart = 0;
static double g_fps = -1;
static int g_state = 0; // 0 stopped, 1 running, 2 denied, 3 failed
static volatile LONG g_seen = 0;
static volatile LONG g_seen42 = 0;
static volatile LONG g_kept = 0;
static USHORT g_lastId = 0;
static DWORD g_pidSeen[8];
static int g_pidCount[8];
static int g_pidN = 0;

static void ensure_cs() {
    if (!g_csReady) {
        InitializeCriticalSection(&g_cs);
        g_csReady = 1;
    }
}


struct Rel { DWORD pid; int ok; };
static Rel g_rel[24];
static int g_relN = 0;
static DWORD g_relTarget = 0;
static DWORD g_relAt = 0;

static int pid_belongs_slow(DWORD pid, DWORD target) {
    if (!target || pid == target) return 1;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    DWORD cur = pid;
    int ok = 0;
    for (int depth = 0; depth < 6; depth++) {
        PROCESSENTRY32W pe;
        memset(&pe, 0, sizeof(pe));
        pe.dwSize = sizeof(pe);
        DWORD parent = 0;
        int found = 0;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ProcessID == cur) { parent = pe.th32ParentProcessID; found = 1; break; }
            } while (Process32NextW(snap, &pe));
        }
        if (!found || parent == 0 || parent == cur) break;
        if (parent == target) { ok = 1; break; }
        cur = parent;
    }
    CloseHandle(snap);
    return ok;
}

static int pid_belongs(DWORD pid, DWORD target) {
    if (!target || pid == target) return 1;
    DWORD now = GetTickCount();
    if (target != g_relTarget || now - g_relAt > 1000) {
        g_relN = 0;
        g_relTarget = target;
        g_relAt = now;
    }
    for (int i = 0; i < g_relN; i++) if (g_rel[i].pid == pid) return g_rel[i].ok;
    int ok = pid_belongs_slow(pid, target);
    if (g_relN < 24) { g_rel[g_relN].pid = pid; g_rel[g_relN].ok = ok; g_relN++; }
    return ok;
}

static void WINAPI on_event(EVENT_RECORD* rec) {
    if (!rec) return;
    InterlockedIncrement(&g_seen);
    g_lastId = rec->EventHeader.EventDescriptor.Id;
    if (rec->EventHeader.EventDescriptor.Id != 42) return;
    InterlockedIncrement(&g_seen42);
    DWORD pid = rec->EventHeader.ProcessId;
    {
        int foundPid = -1;
        for (int i = 0; i < g_pidN; i++) if (g_pidSeen[i] == pid) { foundPid = i; break; }
        if (foundPid < 0 && g_pidN < 8) { foundPid = g_pidN++; g_pidSeen[foundPid] = pid; g_pidCount[foundPid] = 0; }
        if (foundPid >= 0) g_pidCount[foundPid]++;
    }
    unsigned long long swap = 0;
    if (rec->UserData && rec->UserDataLength >= 8) {
        memcpy(&swap, rec->UserData, 8);
    }
    EnterCriticalSection(&g_cs);
    if (g_target && !pid_belongs(pid, g_target)) {
        LeaveCriticalSection(&g_cs);
        return;
    }
    int found = -1;
    for (int i = 0; i < g_bucketN; i++) {
        if (g_bucket[i].pid == pid && g_bucket[i].swap == swap) { found = i; break; }
    }
    if (found < 0 && g_bucketN < 32) {
        found = g_bucketN++;
        g_bucket[found].pid = pid;
        g_bucket[found].swap = swap;
        g_bucket[found].count = 0;
        g_bucket[found].stampN = 0;
    }
    if (found >= 0) {
        g_bucket[found].count++;
        if (g_bucket[found].stampN < 192) g_bucket[found].stamp[g_bucket[found].stampN++] = rec->EventHeader.TimeStamp.QuadPart;
        InterlockedIncrement(&g_kept);
    }
    LeaveCriticalSection(&g_cs);
}

static DWORD WINAPI trace_thread(LPVOID) {
    ProcessTrace(&g_trace, 1, NULL, NULL);
    return 0;
}

static void stop_session_named() {
    BYTE buf[sizeof(EVENT_TRACE_PROPERTIES) + 256];
    memset(buf, 0, sizeof(buf));
    EVENT_TRACE_PROPERTIES* p = (EVENT_TRACE_PROPERTIES*)buf;
    p->Wnode.BufferSize = sizeof(buf);
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    ControlTraceW(0, kSession, p, EVENT_TRACE_CONTROL_STOP);
}

void fps_start() {
    ensure_cs();
    if (g_run) return;
    stop_session_named();

    BYTE buf[sizeof(EVENT_TRACE_PROPERTIES) + 256];
    memset(buf, 0, sizeof(buf));
    EVENT_TRACE_PROPERTIES* p = (EVENT_TRACE_PROPERTIES*)buf;
    p->Wnode.BufferSize = sizeof(buf);
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1;
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    p->BufferSize = 64;
    p->MinimumBuffers = 2;
    p->MaximumBuffers = 8;

    ULONG st = StartTraceW(&g_session, kSession, p);
    if (st == ERROR_ACCESS_DENIED) { g_state = 2; g_fps = -1; return; }
    if (st != ERROR_SUCCESS) { g_state = 3; g_fps = -1; return; }

    st = EnableTraceEx2(g_session, &kDxgi, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                        TRACE_LEVEL_INFORMATION, 0, 0, 0, NULL);
    if (st != ERROR_SUCCESS) {
        stop_session_named();
        g_session = 0;
        g_state = st == ERROR_ACCESS_DENIED ? 2 : 3;
        return;
    }

    EVENT_TRACE_LOGFILEW log;
    memset(&log, 0, sizeof(log));
    log.LoggerName = (LPWSTR)kSession;
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    log.EventRecordCallback = on_event;
    g_trace = OpenTraceW(&log);
    if (g_trace == (TRACEHANDLE)INVALID_HANDLE_VALUE) {
        stop_session_named();
        g_session = 0;
        g_state = 3;
        return;
    }
    InterlockedExchange(&g_run, 1);
    g_state = 1;
    g_windowStart = GetTickCount();
    g_thread = CreateThread(NULL, 0, trace_thread, NULL, 0, NULL);
}

void fps_stop() {
    if (!g_run && !g_session) {
        g_fps = -1;
        return;
    }
    InterlockedExchange(&g_run, 0);
    if (g_trace) {
        CloseTrace(g_trace);
        g_trace = 0;
    }
    stop_session_named();
    g_session = 0;
    if (g_thread) {
        WaitForSingleObject(g_thread, 1500);
        CloseHandle(g_thread);
        g_thread = 0;
    }
    g_state = 0;
    g_fps = -1;
}

void fps_set_target(DWORD pid) {
    ensure_cs();
    EnterCriticalSection(&g_cs);
    if (pid != g_target) {
        g_target = pid;
        g_bucketN = 0;
        g_windowStart = GetTickCount();
        g_fps = -1;
    }
    LeaveCriticalSection(&g_cs);
}

void fps_tick() {
    ensure_cs();
    if (!g_run) return;
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_cs);
    DWORD dt = now - g_windowStart;
    if (dt >= 500) {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        long long newest = 0;
        for (int i = 0; i < g_bucketN; i++) {
            if (g_bucket[i].stampN > 0) {
                long long last = g_bucket[i].stamp[g_bucket[i].stampN - 1];
                if (last > newest) newest = last;
            }
        }
        double bestFps = -1;
        int bestCount = 0;
        if (newest > 0 && freq.QuadPart > 0) {
            long long span = freq.QuadPart; // one second of event time
            long long from = newest - span;
            for (int i = 0; i < g_bucketN; i++) {
                int n = 0;
                long long first = 0, last = 0;
                for (int k = 0; k < g_bucket[i].stampN; k++) {
                    long long t = g_bucket[i].stamp[k];
                    if (t < from) continue;
                    if (n == 0) first = t;
                    last = t;
                    n++;
                }
                if (n > bestCount && n >= 2 && last > first) {
                    bestCount = n;
                    bestFps = (n - 1) * (double)freq.QuadPart / (double)(last - first);
                }
                // Drop timestamps older than two seconds so the buffer stays small.
                int w = 0;
                long long keepFrom = newest - freq.QuadPart * 2;
                for (int k = 0; k < g_bucket[i].stampN; k++) {
                    if (g_bucket[i].stamp[k] >= keepFrom) g_bucket[i].stamp[w++] = g_bucket[i].stamp[k];
                }
                g_bucket[i].stampN = w;
                g_bucket[i].count = w;
            }
        }
        if (bestFps > 0) g_fps = bestFps;
        else if (dt >= 1600) g_fps = -1;
        g_windowStart = now;
    }
    LeaveCriticalSection(&g_cs);
}

double fps_value() { return g_fps; }
int fps_state() { return g_state; }
long fps_seen() { return g_seen; }
long fps_seen42() { return g_seen42; }
long fps_kept() { return g_kept; }
int fps_last_id() { return g_lastId; }
DWORD fps_target() { return g_target; }

void fps_pid_report(char* out, int n) {
    int used = 0;
    out[0] = 0;
    for (int i = 0; i < g_pidN && used < n - 24; i++) {
        used += sprintf(out + used, "%lu:%d ", (unsigned long)g_pidSeen[i], g_pidCount[i]);
    }
}

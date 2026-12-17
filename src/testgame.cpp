// Fullscreen D3D11 window used to verify the overlay. No console window.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE* g_log = 0;
static void logf(const char* s) {
    if (!g_log) return;
    fputs(s, g_log);
    fputc('\n', g_log);
    fflush(g_log);
}
static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { DestroyWindow(h); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    int seconds = 8, exclusive = 0, topmostAfter = 0, modesOnly = 0, setW = 0, setH = 0;
    wchar_t logPath[MAX_PATH];
    lstrcpyW(logPath, L"testgame.log");
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        if (!wcscmp(argv[i], L"--seconds") && i + 1 < argc) seconds = _wtoi(argv[++i]);
        else if (!wcscmp(argv[i], L"--exclusive")) exclusive = 1;
        else if (!wcscmp(argv[i], L"--topmost-after") && i + 1 < argc) topmostAfter = _wtoi(argv[++i]);
        else if (!wcscmp(argv[i], L"--log") && i + 1 < argc) lstrcpynW(logPath, argv[++i], MAX_PATH);
        else if (!wcscmp(argv[i], L"--modes")) modesOnly = 1;
        else if (!wcscmp(argv[i], L"--set") && i + 2 < argc) { setW = _wtoi(argv[++i]); setH = _wtoi(argv[++i]); }
    }
    if (argv) LocalFree(argv);
    g_log = _wfopen(logPath, L"w");
    if (setW > 0 && setH > 0) {
        DEVMODEW dm;
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        dm.dmPelsWidth = setW;
        dm.dmPelsHeight = setH;
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        LONG r = ChangeDisplaySettingsW(&dm, 0);
        char line[80];
        sprintf(line, "ChangeDisplaySettings %dx%d -> %ld", setW, setH, r);
        logf(line);
        if (g_log) fclose(g_log);
        return r == 0 ? 0 : 2;
    }
    if (modesOnly) {
        DEVMODEW dm;
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        int i = 0, unique = 0;
        char seen[64][32];
        while (EnumDisplaySettingsW(NULL, i, &dm)) {
            char row[32];
            sprintf(row, "%dx%d@%d", (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, (int)dm.dmDisplayFrequency);
            int dup = 0;
            for (int k = 0; k < unique; k++) if (!strcmp(seen[k], row)) dup = 1;
            if (!dup && unique < 64) { strcpy(seen[unique++], row); logf(row); }
            i++;
            memset(&dm, 0, sizeof(dm));
            dm.dmSize = sizeof(dm);
        }
        char head[64];
        sprintf(head, "modeCount=%d unique=%d", i, unique);
        logf(head);
        if (g_log) fclose(g_log);
        return 0;
    }
    typedef BOOL (WINAPI *Fn)(HANDLE);
    Fn dpi = (Fn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!dpi || !dpi((HANDLE)-4)) SetProcessDPIAware();

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LumenTestGame";
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    RegisterClassW(&wc);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"LumenTestGame", L"Lumen Test Game",
                                WS_POPUP | WS_VISIBLE, 0, 0, sw, sh, 0, 0, inst, 0);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);

    ID3D11Device* dev = 0;
    ID3D11DeviceContext* ctx = 0;
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   0, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    char line[160];
    sprintf(line, "D3D11CreateDevice hr=0x%08lX", (unsigned long)hr);
    logf(line);
    if (FAILED(hr)) { if (g_log) fclose(g_log); return 2; }
    IDXGIDevice* gd = 0; dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&gd);
    IDXGIAdapter* ad = 0; gd->GetAdapter(&ad);
    IDXGIFactory* fac = 0; ad->GetParent(__uuidof(IDXGIFactory), (void**)&fac);
    DXGI_ADAPTER_DESC desc; ad->GetDesc(&desc);
    char name[128];
    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, 128, NULL, NULL);
    sprintf(line, "adapter=%s vendor=%04X device=%04X", name, desc.VendorId, desc.DeviceId);
    logf(line);

    DXGI_SWAP_CHAIN_DESC sd;
    memset(&sd, 0, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Width = sw;
    sd.BufferDesc.Height = sh;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = 0;
    hr = fac->CreateSwapChain(dev, &sd, &sc);
    sprintf(line, "CreateSwapChain hr=0x%08lX", (unsigned long)hr);
    logf(line);
    if (FAILED(hr)) { if (g_log) fclose(g_log); return 3; }
    ID3D11Texture2D* bb = 0; sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    ID3D11RenderTargetView* rtv = 0; dev->CreateRenderTargetView(bb, 0, &rtv);
    ID3D11Texture2D* pat = 0;
    D3D11_TEXTURE2D_DESC td;
    bb->GetDesc(&td);
    td.BindFlags = 0;
    td.MiscFlags = 0;
    td.CPUAccessFlags = 0;
    td.Usage = D3D11_USAGE_DEFAULT;
    int filled = 0;
    if (SUCCEEDED(dev->CreateTexture2D(&td, 0, &pat))) {
        int nbytes = sw * sh * 4;
        unsigned char* pix = (unsigned char*)malloc((size_t)nbytes);
        if (pix) {
            for (int y = 0; y < sh; y++) {
                for (int x = 0; x < sw; x++) {
                    unsigned char* p = pix + ((y * sw + x) * 4);
                    int bright = x < sw / 2;
                    p[0] = bright ? 242 : 22;
                    p[1] = bright ? 238 : 22;
                    p[2] = bright ? 236 : 22;
                    p[3] = 255;
                }
            }
            ctx->UpdateSubresource(pat, 0, 0, pix, (UINT)(sw * 4), 0);
            free(pix);
            filled = 1;
            logf("pattern=left-bright-right-dark");
        }
    }
    if (!filled && pat) { pat->Release(); pat = 0; }
    if (exclusive) {
        HRESULT eh = sc->SetFullscreenState(TRUE, NULL);
        BOOL fs = FALSE; sc->GetFullscreenState(&fs, NULL);
        sprintf(line, "SetFullscreenState hr=0x%08lX fullscreen=%d", (unsigned long)eh, (int)fs);
        logf(line);
    } else {
        logf("mode=borderless-windowed");
    }
    DWORD start = GetTickCount();
    DWORD until = start + (DWORD)seconds * 1000;
    int frames = 0, raised = 0;
    MSG msg;
    int quit = 0;
    while (GetTickCount() < until && !quit) {
        while (PeekMessageW(&msg, 0, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { quit = 1; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (topmostAfter > 0 && !raised && GetTickCount() > start + (DWORD)topmostAfter * 1000) {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, sw, sh, SWP_SHOWWINDOW);
            logf("raised topmost");
            raised = 1;
        }
        if (pat) ctx->CopyResource(bb, pat);
        else {
            float c[4] = {20.f / 255.f, 70.f / 255.f, 220.f / 255.f, 1.f};
            ctx->OMSetRenderTargets(1, &rtv, 0);
            ctx->ClearRenderTargetView(rtv, c);
        }
        sc->Present(1, 0);
        frames++;
    }
    sprintf(line, "frames=%d", frames);
    logf(line);
    if (exclusive) sc->SetFullscreenState(FALSE, NULL);
    if (pat) pat->Release();
    if (bb) bb->Release();
    if (rtv) rtv->Release();
    sc->Release(); fac->Release(); ad->Release(); gd->Release(); ctx->Release(); dev->Release();
    if (g_log) fclose(g_log);
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    return 0;
}

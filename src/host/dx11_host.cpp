// Win32 + Direct3D 11 host for a Dear ImGui (1.92, docking) UI. See dx11_host.h.
//
// - Per-monitor DPI aware (v2). Window size, style sizes and style.FontSizeBase follow the monitor's DPI
//   (fonts are dynamic in 1.92, so only the base size changes; style.FontScaleDpi stays 1).
//   The frame callback gets the current dpiScale so it can size things the same way.
// - The renderer backend sets ImGuiBackendFlags_RendererHasTextures, so ImTextureData user textures work.
// - Idle: while the window is unfocused (or minimized) the loop waits for messages (~100 ms) between frames;
//   RequestRedraw() wakes it from any thread.
// - Device lost (DXGI_ERROR_DEVICE_REMOVED/RESET) recreates the device, swap chain and renderer objects.
#include "dx11_host.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace dtmm::host {

namespace {

constexpr UINT WM_HOST_WAKE = WM_APP + 0x31;     // RequestRedraw
constexpr UINT WM_HOST_FRONT = WM_APP + 0x32;    // BringToFront
constexpr UINT WM_HOST_TITLE = WM_APP + 0x33;    // SetTitle
constexpr UINT WM_HOST_OVERLAY = WM_APP + 0x34;  // ShowOverlay(wParam)
HWND g_overlayTarget = nullptr;
std::atomic<bool> g_overlayVisible{false};
bool g_overlayMode = false;
constexpr float kBaseFontSize = 17.0f;           // pixels at 100% DPI

struct State {
    HWND hwnd = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    bool flipModel = false;

    UINT pendingW = 0, pendingH = 0;  // resize request from WM_SIZE
    bool minimized = false;
    bool inSizeMove = false;
    bool inFrame = false;
    bool quit = false;
    bool occluded = false;

    float dpiScale = 1.0f;            // the DPI the style/fonts are built for
    float pendingDpi = 0.0f;          // from WM_DPICHANGED
    int minW = 900, minH = 600;       // at 100% DPI

    Fonts fonts;
    const std::function<bool(const Fonts&, float)>* frame = nullptr;
    const std::function<bool()>* onClose = nullptr;
    int exitCode = 0;
};

State g;
std::atomic<HWND> g_hwnd{nullptr};
std::mutex g_titleMutex;
std::wstring g_pendingTitle;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------------------------------------------------------------- D3D
void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g.swapChain->GetBuffer(0, IID_PPV_ARGS(&back))) && back) {
        g.device->CreateRenderTargetView(back, nullptr, &g.rtv);
        back->Release();
    }
}

void CleanupRenderTarget() { SafeRelease(g.rtv); }

void CleanupDevice() {
    CleanupRenderTarget();
    if (g.swapChain) g.swapChain->SetFullscreenState(FALSE, nullptr);
    SafeRelease(g.swapChain);
    SafeRelease(g.context);
    SafeRelease(g.device);
}

bool CreateDevice(HWND hwnd) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    UINT flags = 0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3,
                                   D3D11_SDK_VERSION, &g.device, &got, &g.context);
    if (FAILED(hr))  // e.g. no usable GPU driver: software rasterizer
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3, D3D11_SDK_VERSION,
                               &g.device, &got, &g.context);
    if (FAILED(hr)) return false;

    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory* factory = nullptr;
    if (SUCCEEDED(g.device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))))
        if (SUCCEEDED(dxgiDevice->GetParent(IID_PPV_ARGS(&adapter))))
            adapter->GetParent(IID_PPV_ARGS(&factory));
    SafeRelease(dxgiDevice);
    SafeRelease(adapter);
    if (!factory) { CleanupDevice(); return false; }

    RECT rc{};
    GetClientRect(hwnd, &rc);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = (UINT)std::max<LONG>(1, rc.right - rc.left);
    sd.BufferDesc.Height = (UINT)std::max<LONG>(1, rc.bottom - rc.top);
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.Windowed = TRUE;
    // Flip model first (Windows 10+), then the legacy blt model.
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = factory->CreateSwapChain(g.device, &sd, &g.swapChain);
    g.flipModel = SUCCEEDED(hr);
    if (FAILED(hr)) {
        sd.BufferCount = 1;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = factory->CreateSwapChain(g.device, &sd, &g.swapChain);
    }
    if (SUCCEEDED(hr)) factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    factory->Release();
    if (FAILED(hr)) { CleanupDevice(); return false; }
    CreateRenderTarget();
    return true;
}

// After DXGI_ERROR_DEVICE_REMOVED / RESET: rebuild everything the GPU owned. ImGui textures are marked destroyed
// by the backend and recreated (font atlas included) on the next frame.
bool RecreateDevice() {
    ImGui_ImplDX11_Shutdown();
    CleanupDevice();
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (CreateDevice(g.hwnd)) {
            ImGui_ImplDX11_Init(g.device, g.context);
            return true;
        }
        Sleep(250);
    }
    return false;
}

// ---------------------------------------------------------------- DPI / style / fonts
// TEST ONLY: DTMM_TEST_DPI_SCALE=1.5 makes the UI lay out as on a 150% monitor (for screenshots).
float TestDpiOverride() {
    static float v = [] {
        wchar_t buf[32];
        DWORD n = GetEnvironmentVariableW(L"DTMM_TEST_DPI_SCALE", buf, 32);
        float f = n && n < 32 ? (float)_wtof(buf) : 0.0f;
        return (f >= 0.5f && f <= 4.0f) ? f : 0.0f;
    }();
    return v;
}

float DpiScaleOf(HWND hwnd) {
    if (float t = TestDpiOverride()) return t;
    UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? dpi / 96.0f : 1.0f;
}

bool FileExists(const wchar_t* path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string FontPath(const wchar_t* file) {
    wchar_t dir[MAX_PATH] = L"C:\\Windows";
    GetWindowsDirectoryW(dir, MAX_PATH);
    std::wstring p = std::wstring(dir) + L"\\Fonts\\" + file;
    if (!FileExists(p.c_str())) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, p.c_str(), (int)p.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, p.c_str(), (int)p.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// The symbol fallback fonts are big (Segoe UI Emoji is ~13 MB): read each once and share the bytes between
// every font they are merged into (the atlas does not own them; they live for the whole process).
const std::vector<char>* SharedFontData(const wchar_t* file) {
    static std::mutex mu;
    static std::vector<std::pair<std::wstring, std::vector<char>>> cache;
    std::lock_guard<std::mutex> lock(mu);
    for (auto& e : cache)
        if (e.first == file) return e.second.empty() ? nullptr : &e.second;
    std::vector<char> data;
    std::string path = FontPath(file);
    if (!path.empty()) {
        std::wstring wp(path.size(), L'\0');
        wp.resize(MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), wp.data(), (int)wp.size()));
        HANDLE h = CreateFileW(wp.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size{};
            if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (64ll << 20)) {
                data.resize((size_t)size.QuadPart);
                DWORD got = 0;
                if (!ReadFile(h, data.data(), (DWORD)data.size(), &got, nullptr) || got != data.size()) data.clear();
            }
            CloseHandle(h);
        }
    }
    cache.emplace_back(file, std::move(data));
    return cache.back().second.empty() ? nullptr : &cache.back().second;
}

void MergeSymbols(ImFont* font, const wchar_t* file) {
    const std::vector<char>* data = SharedFontData(file);
    if (!data) return;   // not on this system: those glyphs just show as '?'
    ImFontConfig m;
    m.MergeMode = true;
    m.DstFont = font;
    m.FontDataOwnedByAtlas = false;
    // 1.92: merged sources are searched in order when a glyph is missing; no glyph ranges are needed.
    ImGui::GetIO().Fonts->AddFontFromMemoryTTF((void*)data->data(), (int)data->size(), kBaseFontSize, &m);
}

ImFont* AddFont(const wchar_t* file, bool symbols, bool emoji) {
    ImGuiIO& io = ImGui::GetIO();
    std::string path = FontPath(file);
    if (path.empty()) return nullptr;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 1;
    ImFont* font = io.Fonts->AddFontFromFileTTF(path.c_str(), kBaseFontSize, &cfg);
    if (!font) return nullptr;
    if (symbols) MergeSymbols(font, L"seguisym.ttf");
    if (emoji) MergeSymbols(font, L"seguiemj.ttf");
    return font;
}

void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    Fonts& f = g.fonts;
    f.regular = AddFont(L"segoeui.ttf", true, true);
    if (!f.regular) {
        ImFontConfig cfg;
        cfg.SizePixels = kBaseFontSize;
        f.regular = io.Fonts->AddFontDefault(&cfg);
    }
    f.bold = AddFont(L"segoeuib.ttf", true, true);
    if (!f.bold) f.bold = f.regular;
    f.black = AddFont(L"seguibl.ttf", true, false);
    if (!f.black) f.black = f.bold;
    f.mono = AddFont(L"consola.ttf", true, false);
    if (!f.mono) f.mono = f.regular;
    f.monoBold = AddFont(L"consolab.ttf", true, false);
    if (!f.monoBold) f.monoBold = f.mono;
    io.FontDefault = f.regular;
}

void ApplyDpi(float newScale) {
    if (newScale <= 0.0f) return;
    ImGuiStyle& style = ImGui::GetStyle();
    if (newScale != g.dpiScale) style.ScaleAllSizes(newScale / g.dpiScale);
    g.dpiScale = newScale;
    style.FontSizeBase = kBaseFontSize * newScale;
    style.FontScaleDpi = 1.0f;
    style._NextFrameFontSizeBase = style.FontSizeBase;
}

// ---------------------------------------------------------------- frames
void RenderOneFrame();

void ApplyPendingTitle() {
    std::wstring t;
    {
        std::lock_guard<std::mutex> lock(g_titleMutex);
        t.swap(g_pendingTitle);
    }
    if (!t.empty() && g.hwnd) SetWindowTextW(g.hwnd, t.c_str());
}

void DoBringToFront() {
    HWND h = g.hwnd;
    if (!h) return;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    else ShowWindow(h, SW_SHOW);
    if (!SetForegroundWindow(h)) {
        // Foreground lock: briefly attach to the foreground thread's input, then try again.
        HWND fg = GetForegroundWindow();
        DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        DWORD me = GetCurrentThreadId();
        if (fgThread && fgThread != me && AttachThreadInput(me, fgThread, TRUE)) {
            BringWindowToTop(h);
            SetForegroundWindow(h);
            AttachThreadInput(me, fgThread, FALSE);
        }
        if (GetForegroundWindow() != h) FlashWindow(h, TRUE);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return 1;

    switch (msg) {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            g.minimized = true;
            return 0;
        }
        g.minimized = false;
        g.pendingW = LOWORD(lParam);
        g.pendingH = HIWORD(lParam);
        if (g.inSizeMove && g.device && !g.inFrame) RenderOneFrame();   // keep painting while the user drags
        return 0;
    case WM_ENTERSIZEMOVE:
        g.inSizeMove = true;
        return 0;
    case WM_EXITSIZEMOVE:
        g.inSizeMove = false;
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lParam;
        float s = g.hwnd ? DpiScaleOf(hwnd) : g.dpiScale;
        RECT r{0, 0, (LONG)(g.minW * s), (LONG)(g.minH * s)};
        AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), FALSE,
                                 (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), (UINT)(s * 96));
        mmi->ptMinTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_DPICHANGED: {
        g.pendingDpi = TestDpiOverride() ? TestDpiOverride() : HIWORD(wParam) / 96.0f;
        const RECT* r = (const RECT*)lParam;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;   // no ALT application menu
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_CLOSE:
        if (g_overlayMode && lParam != 0x0DEAD) { PostMessageW(hwnd, WM_HOST_OVERLAY, 0, 0); return 0; }   // the X hides it
        if (g.onClose && *g.onClose && !(*g.onClose)()) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g.quit = true;
        PostQuitMessage(0);
        return 0;
    case WM_HOST_WAKE:
        return 0;
    case WM_HOST_FRONT:
        DoBringToFront();
        return 0;
    case WM_HOST_TITLE:
        ApplyPendingTitle();
        return 0;
    case WM_HOST_OVERLAY: {
        if (wParam) {
            // over the game's monitor, 86% x 88% of it, centred
            HWND t = g_overlayTarget && IsWindow(g_overlayTarget) ? g_overlayTarget : GetForegroundWindow();
            HMONITOR mon = MonitorFromWindow(t, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi{sizeof(mi)};
            GetMonitorInfoW(mon, &mi);
            int mw = mi.rcMonitor.right - mi.rcMonitor.left, mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
            int w = (int)(mw * 0.86f), h = (int)(mh * 0.88f);
            SetWindowPos(hwnd, HWND_TOPMOST, mi.rcMonitor.left + (mw - w) / 2, mi.rcMonitor.top + (mh - h) / 2, w, h, SWP_SHOWWINDOW);
            g_overlayVisible = true;
            DoBringToFront();
        } else {
            g_overlayVisible = false;
            ShowWindow(hwnd, SW_HIDE);
            if (g_overlayTarget && IsWindow(g_overlayTarget)) SetForegroundWindow(g_overlayTarget);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void RenderOneFrame() {
    if (!g.device || g.quit) return;
    g.inFrame = true;

    if (g.pendingDpi > 0.0f) {
        ApplyDpi(g.pendingDpi);
        g.pendingDpi = 0.0f;
    }
    if (g.pendingW && g.pendingH) {
        CleanupRenderTarget();
        HRESULT hr = g.swapChain->ResizeBuffers(0, g.pendingW, g.pendingH, DXGI_FORMAT_UNKNOWN, 0);
        g.pendingW = g.pendingH = 0;
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            if (!RecreateDevice()) { g.exitCode = 3; g.quit = true; g.inFrame = false; return; }
        } else {
            CreateRenderTarget();
        }
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    bool keep = (*g.frame)(g.fonts, g.dpiScale);
    ImGui::Render();

    const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    const float clear[4] = {bg.x, bg.y, bg.z, 1.0f};
    g.context->OMSetRenderTargets(1, &g.rtv, nullptr);
    g.context->ClearRenderTargetView(g.rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    HRESULT hr = g.swapChain->Present(1, 0);   // vsync
    g.occluded = (hr == DXGI_STATUS_OCCLUDED);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        if (!RecreateDevice()) { g.exitCode = 3; g.quit = true; }
    }

    g.inFrame = false;
    if (!keep && g.hwnd) {
        g.quit = true;
        DestroyWindow(g.hwnd);
    }
}

}  // namespace

// ---------------------------------------------------------------- API
int Run(const WindowOptions& opts, const std::function<bool(const Fonts&, float dpiScale)>& frame,
        const std::function<bool()>& onClose) {
    // Per-monitor v2 (harmless if the manifest already set it; then this fails with ACCESS_DENIED).
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    g = State{};
    g.frame = &frame;
    g.onClose = onClose ? &onClose : nullptr;
    g.minW = opts.minWidth;
    g.minH = opts.minHeight;

    HINSTANCE inst = GetModuleHandleW(nullptr);
    HICON icon = nullptr, iconSm = nullptr;
    if (opts.iconResourceId) {
        icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(opts.iconResourceId), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                 GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
        iconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(opts.iconResourceId), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    }
    if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = icon;
    wc.hIconSm = iconSm ? iconSm : icon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DirtTownModManagerHost";
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!opts.resizable) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    DWORD exStyle = 0;
    g_overlayMode = opts.overlay;
    g_overlayTarget = (HWND)opts.overlayTarget;
    g_overlayVisible = false;
    if (opts.overlay) { style = WS_POPUP; exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST; }

    // Size for the monitor the window will open on (the one under the cursor).
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    // Create hidden at the monitor's origin first so GetDpiForWindow reports that monitor's DPI.
    HWND hwnd = CreateWindowExW(exStyle, wc.lpszClassName, opts.title.c_str(), style, mi.rcWork.left, mi.rcWork.top, 100,
                                100, nullptr, nullptr, inst, nullptr);
    if (!hwnd) {
        UnregisterClassW(wc.lpszClassName, inst);
        return 2;
    }
    g.hwnd = hwnd;
    float scale = DpiScaleOf(hwnd);
    {
        RECT r{0, 0, (LONG)(opts.width * scale), (LONG)(opts.height * scale)};
        if (!opts.overlay) AdjustWindowRectExForDpi(&r, style, FALSE, 0, (UINT)(scale * 96));
        int w = r.right - r.left, h = r.bottom - r.top;
        int workW = mi.rcWork.right - mi.rcWork.left, workH = mi.rcWork.bottom - mi.rcWork.top;
        w = std::min(w, workW);
        h = std::min(h, workH);
        int x = mi.rcWork.left + (workW - w) / 2, y = mi.rcWork.top + (workH - h) / 2;
        SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    scale = DpiScaleOf(hwnd);

    if (!CreateDevice(hwnd)) {
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, inst);
        g = State{};
        MessageBoxW(nullptr, L"Could not start Direct3D 11.", opts.title.c_str(), MB_ICONERROR);
        return 2;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g.device, g.context);   // sets ImGuiBackendFlags_RendererHasTextures
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    LoadFonts();
    g.dpiScale = 1.0f;
    ApplyDpi(scale);
    g_hwnd = hwnd;

    if (!opts.overlay) {
        ShowWindow(hwnd, SW_SHOWDEFAULT);
        UpdateWindow(hwnd);
        SetForegroundWindow(hwnd);
    }

    int burst = 3;   // render a few frames after any wake so ImGui settles (hover states, animations)
    while (!g.quit) {
        if (g_overlayMode && !g_overlayVisible) {
            // hidden: only messages (the hotkey thread shows it)
            MsgWaitForMultipleObjectsEx(0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            MSG m2;
            while (PeekMessageW(&m2, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m2); DispatchMessageW(&m2);
                if (m2.message == WM_QUIT) g.quit = true;
            }
            continue;
        }
        bool idle = g.minimized || g.occluded || GetForegroundWindow() != hwnd;
        if (idle && burst <= 0) {
            // Nothing is happening: sleep until a message arrives (input, RequestRedraw, ...) or ~100 ms pass.
            DWORD timeout = (g.minimized || g.occluded) ? 250 : 100;
            MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        MSG msg;
        bool got = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            got = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g.quit = true;
        }
        if (g.quit) break;
        if (got) burst = 3;
        else if (burst > 0) --burst;
        if (g.minimized) continue;
        RenderOneFrame();
    }

    g_hwnd = nullptr;
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, inst);
    // drain a pending WM_QUIT so a later message loop in the process isn't cut short
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {}
    int code = g.exitCode;
    g = State{};
    return code;
}

void BringToFront() {
    if (HWND h = g_hwnd.load()) PostMessageW(h, WM_HOST_FRONT, 0, 0);
}

void RequestRedraw() {
    if (HWND h = g_hwnd.load()) PostMessageW(h, WM_HOST_WAKE, 0, 0);
}

void* WindowHandle() { return g_hwnd.load(); }

void ShowOverlay(bool show) {
    if (HWND h = g_hwnd.load()) PostMessageW(h, WM_HOST_OVERLAY, show ? 1 : 0, 0);
}
bool OverlayVisible() { return g_overlayVisible.load(); }

void SetTitle(const std::wstring& title) {
    {
        std::lock_guard<std::mutex> lock(g_titleMutex);
        g_pendingTitle = title.empty() ? L" " : title;
    }
    if (HWND h = g_hwnd.load()) PostMessageW(h, WM_HOST_TITLE, 0, 0);
}

}  // namespace dtmm::host

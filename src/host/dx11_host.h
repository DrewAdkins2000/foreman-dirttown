// A desktop window that runs a Dear ImGui UI (Win32 + Direct3D 11 backends): used by the desktop app and the setup.
// The ImGui context it makes has the backend flag RendererHasTextures, so ImTextureData user textures work the same
// way as in the game.
#pragma once
#include <functional>
#include <string>

struct ImFont;

namespace dtmm::host {

struct Fonts {
    ImFont* regular = nullptr;     // Segoe UI
    ImFont* bold = nullptr;        // Segoe UI Bold
    ImFont* black = nullptr;       // Segoe UI Black (falls back to bold)
    ImFont* mono = nullptr;        // Consolas
    ImFont* monoBold = nullptr;    // Consolas Bold
};

struct WindowOptions {
    std::wstring title = L"Foreman - Dirt Town Mod Manager";
    int width = 1280, height = 820;          // client size at 100% DPI (scaled by the monitor's DPI)
    int minWidth = 900, minHeight = 600;
    bool resizable = true;
    int iconResourceId = 0;                  // RT_GROUP_ICON in the exe (0 = default)
    // Overlay: a borderless always-on-top window over another window (the game), hidden until ShowOverlay(true).
    bool overlay = false;
    void* overlayTarget = nullptr;           // HWND it sits over
    // Called when another instance (or the pipe) asks this window to come to the front.
};

// Creates the window, the D3D11 device and an ImGui context (fonts loaded from C:\Windows\Fonts, sized for the
// window's DPI), then calls frame() once per frame between NewFrame and Render until frame returns false or the
// window is closed. onClose (optional) is asked when the user closes the window: return false to keep it open.
// Returns the process exit code.
int Run(const WindowOptions& opts, const std::function<bool(const Fonts&, float dpiScale)>& frame,
        const std::function<bool()>& onClose = nullptr);

void BringToFront();               // thread-safe: restore + foreground the window
void RequestRedraw();              // thread-safe: wake the loop (it sleeps while idle and unfocused)
void* WindowHandle();              // HWND
void SetTitle(const std::wstring& title);
void ShowOverlay(bool show);       // thread-safe (overlay mode)
bool OverlayVisible();

}  // namespace dtmm::host

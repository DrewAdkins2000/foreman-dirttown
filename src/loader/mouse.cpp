// A free mouse for Foreman's and mods' windows in a site. In a site the game holds the mouse for its camera: it clips
// and re-centres the cursor and reads raw mouse input, so the game's Dear ImGui sees no cursor and no clicks. While a
// window asks for the mouse (FreeMouse), Foreman
//   - lets the cursor go: the game's ClipCursor and SetCursorPos do nothing (its imports, patched in dirttown.exe),
//   - keeps the camera still: mouse moves, buttons and wheel in the game's raw input are emptied,
//   - gives ImGui the real cursor, buttons and wheel itself, before each frame.
// When no window asks any more, everything goes back to the game as it was.
#include "fm_internal.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

typedef unsigned __int64 QWORD;   // NEXTRAWINPUTBLOCK uses it

namespace fm {

namespace {

std::mutex g_mu;
std::map<std::string, bool> g_askers;    // mod -> wants the mouse
std::atomic<bool> g_free{false};
std::atomic<int> g_wheel{0};             // wheel steps (x120) taken from the game while free
bool g_patched = false;

using ClipCursorFn = BOOL(WINAPI*)(const RECT*);
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using GetRawInputBufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
ClipCursorFn o_ClipCursor = ::ClipCursor;
SetCursorPosFn o_SetCursorPos = ::SetCursorPos;
GetRawInputDataFn o_GetRawInputData = ::GetRawInputData;
GetRawInputBufferFn o_GetRawInputBuffer = ::GetRawInputBuffer;

void Quiet(RAWINPUT* ri) {
    if (!ri || ri->header.dwType != RIM_TYPEMOUSE) return;
    RAWMOUSE& m = ri->data.mouse;
    if (m.usButtonFlags & RI_MOUSE_WHEEL) g_wheel += (short)m.usButtonData;
    m.lLastX = 0;
    m.lLastY = 0;
    m.usButtonFlags = 0;
    m.usButtonData = 0;
    m.ulRawButtons = 0;
}

BOOL WINAPI H_ClipCursor(const RECT* r) {
    if (g_free.load() && r) return o_ClipCursor(nullptr);
    return o_ClipCursor(r);
}
BOOL WINAPI H_SetCursorPos(int x, int y) {
    if (g_free.load()) return TRUE;
    return o_SetCursorPos(x, y);
}
UINT WINAPI H_GetRawInputData(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    UINT r = o_GetRawInputData(h, cmd, data, size, header);
    if (g_free.load() && cmd == RID_INPUT && data && r != (UINT)-1 && r >= sizeof(RAWINPUTHEADER)) Quiet((RAWINPUT*)data);
    return r;
}
UINT WINAPI H_GetRawInputBuffer(PRAWINPUT data, PUINT size, UINT header) {
    UINT r = o_GetRawInputBuffer(data, size, header);
    if (g_free.load() && data && r != (UINT)-1) {
        RAWINPUT* ri = data;
        for (UINT i = 0; i < r && ri; i++) { Quiet(ri); ri = NEXTRAWINPUTBLOCK(ri); }
    }
    return r;
}

// dirttown.exe's import of user32!name -> fn (the previous one in *orig)
bool PatchImport(uint8_t* base, const char* name, void* fn, void** orig) {
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
        if (_stricmp((const char*)(base + imp->Name), "user32.dll") != 0) continue;
        auto thunk = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        auto names = (IMAGE_THUNK_DATA*)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; names->u1.AddressOfData; names++, thunk++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, name) != 0) continue;
            DWORD old;
            if (!VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) return false;
            *orig = (void*)thunk->u1.Function;
            thunk->u1.Function = (ULONG_PTR)fn;
            VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}

}  // namespace

void SetupMouse() {
    if (g_patched) return;
    g_patched = true;
    uint8_t* base = S().base;
    bool a = PatchImport(base, "ClipCursor", (void*)&H_ClipCursor, (void**)&o_ClipCursor);
    bool b = PatchImport(base, "SetCursorPos", (void*)&H_SetCursorPos, (void**)&o_SetCursorPos);
    bool c = PatchImport(base, "GetRawInputData", (void*)&H_GetRawInputData, (void**)&o_GetRawInputData);
    bool d = PatchImport(base, "GetRawInputBuffer", (void*)&H_GetRawInputBuffer, (void**)&o_GetRawInputBuffer);
    Log("free mouse: ClipCursor %s, SetCursorPos %s, GetRawInputData %s, GetRawInputBuffer %s", a ? "yes" : "no", b ? "yes" : "no",
        c ? "yes" : "no", d ? "yes" : "no");
}

void FreeMouse(const char* mod, int on) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_askers[mod ? mod : "?"] = on != 0;
    bool any = false;
    for (auto& kv : g_askers) any = any || kv.second;
    if (any != g_free.load()) {
        g_free = any;
        g_wheel = 0;
        if (any) o_ClipCursor(nullptr);
    }
}

bool MouseFree() { return g_free.load(); }

// before each of the game's frames (its UI thread): the real cursor, buttons and wheel for ImGui
void FeedMouse(void* context, void* hwnd) {
    auto ctx = (ImGuiContext*)context;
    if (!g_free.load() || !ctx || !hwnd) return;
    ImGuiIO& io = ctx->IO;
    POINT p;
    RECT rc;
    if (!GetCursorPos(&p) || !ScreenToClient((HWND)hwnd, &p) || !GetClientRect((HWND)hwnd, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
    float sx = io.DisplaySize.x / (float)rc.right, sy = io.DisplaySize.y / (float)rc.bottom;
    // the game turns ImGui's mouse off while it holds the mouse in a site: on again while a window has it
    static bool told = false;
    int flagsBefore = io.ConfigFlags;
    io.ConfigFlags &= ~(ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange);
    io.AddMousePosEvent(p.x * sx, p.y * sy);
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    bool front = pid == GetCurrentProcessId();
    if (!told) {
        told = true;
        Log("free mouse: first frame: ImGui flags 0x%x (no mouse %s), cursor %ld,%ld in %ldx%ld, display %.0fx%.0f, game in front %s",
            flagsBefore, (flagsBefore & ImGuiConfigFlags_NoMouse) ? "yes" : "no", p.x, p.y, rc.right, rc.bottom, io.DisplaySize.x,
            io.DisplaySize.y, front ? "yes" : "no");
    }
    io.AddMouseButtonEvent(0, front && (GetAsyncKeyState(VK_LBUTTON) & 0x8000));
    io.AddMouseButtonEvent(1, front && (GetAsyncKeyState(VK_RBUTTON) & 0x8000));
    io.AddMouseButtonEvent(2, front && (GetAsyncKeyState(VK_MBUTTON) & 0x8000));
    int w = g_wheel.exchange(0);
    if (w) io.AddMouseWheelEvent(0, w / 120.0f);
    o_ClipCursor(nullptr);   // also against a clip set before the patch, or by another route
}

}  // namespace fm

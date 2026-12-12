// dt_modmanager.dll: the in-game Mod Manager, a code mod run by the Dirt Town Mod Loader (mods\mod_manager).
// It asks the loader for the "frame" event and draws its window with the game's own Dear ImGui (1.92.9 docking,
// built with sdk/imconfig_game.h). It never patches the game. The work (Nexus, downloads, installs) runs on its own
// threads; the frame callback only draws.
#include "foreman.h"
#include "modloader.h"

#include "imgui.h"
#include "imgui_internal.h"

#include "../core/manager.h"
#include "../core/overlay_link.h"
#include "../core/util.h"
#include "../ui/manager_ui.h"

#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>

#include <atomic>
#include <string>
#include <vector>

#pragma comment(lib, "comdlg32.lib")

using namespace dtmm;

namespace {

constexpr const char* kMod = "mod_manager";
constexpr const char* kKeyOpen = "open mod manager";
constexpr const char* kKeySpawner = "open spawner";
const MLApi* ml = nullptr;
const FmApi* fmapi = nullptr;   // Foreman, the manager's own loader (preferred)
std::atomic<bool> g_open{false};
std::atomic<bool> g_spawnerOpen{false};
bool g_spawnerKey = false;          // the spawner's key went down this frame
char g_spawnerKeyName[32] = "F10";
std::atomic<bool> g_menuHidden{false};
float g_ticketTop = 0, g_chitX = 0;   // the Job Ticket's top and the "More options" sheet's left edge (0 = unknown)
std::vector<ImRect> g_gameRects;     // the game's own menu windows this frame (the slips keep clear of them)
float SlipBottom(float x, float w, float y, float bottom);
std::atomic<bool> g_started{false};
bool g_mouseFreed = false;
char g_keyName[32] = "Ctrl+M";

fs::path GameDir() {
    fs::path exe = ExePath();
    return exe.parent_path();
}

void StartOverlay() {
    // the companion that shows the manager over the game where the loader's frame event does not run
    fs::path exe = DesktopAppPath();
    std::error_code ec;
    if (exe.empty() || !fs::is_regular_file(exe, ec)) { Log("overlay: the desktop app is not installed"); return; }
    std::wstring cmd = L"\"" + exe.wstring() + L"\" --overlay " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr,
                       exe.parent_path().c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        Log("overlay companion started");
    } else Log("overlay: could not start %s (error %lu)", U(exe).c_str(), GetLastError());
}

DWORD WINAPI StartThread(void*) {
    LogInit("game");
    Manager::Get().Start(Host::Game, GameDir());
    g_started = true;
    StartOverlay();
    return 0;
}

std::string PickFile(bool folder) {
    // a normal Windows dialog over the game (the game keeps running behind it)
    std::string out;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
        if (!folder) {
            COMDLG_FILTERSPEC spec[] = {{L"Mod archives", L"*.zip;*.7z;*.rar;*.tar;*.tar.gz;*.tgz"}, {L"All files", L"*.*"}};
            dlg->SetFileTypes(2, spec);
            dlg->SetTitle(L"Install a mod from a file");
        }
        HWND owner = GetForegroundWindow();
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = U(std::wstring(p)); CoTaskMemFree(p); }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    return out;
}

bool OnMainMenu(ImGuiContext* ctx, float* rightEdge = nullptr);
void DrawMenuButton(ImFont* bold, float k);

// one frame of the manager, with the game's ImGui context and fonts already in hand
void DrawFrame(void* ctx, void* alloc, void* freeFn, void* user, void* fr, void* fb, void* fk, void* fmono, float scale,
               bool keyPressed) {
    static bool allocSet = false;
    if (!allocSet) { ImGui::SetAllocatorFunctions((ImGuiMemAllocFunc)alloc, (ImGuiMemFreeFunc)freeFn, user); allocSet = true; }
    ImGui::SetCurrentContext((ImGuiContext*)ctx);
    link::Heartbeat();
    if (!g_started) return;

    ui::UiFonts fonts;
    fonts.regular = (ImFont*)fr;
    fonts.bold = (ImFont*)fb;
    fonts.black = (ImFont*)fk;
    fonts.mono = (ImFont*)fmono;
    fonts.scale = scale > 0 ? scale : 1.0f;
    ui::UiHost host;
    host.inGame = true;
    host.openKey = g_keyName;
    host.onClose = [] { g_open = false; };
    host.pickArchive = [] { return PickFile(false); };
    host.pickFolder = [] { return PickFile(true); };
    static std::string logo = U(ModulePath((void*)&DrawFrame).parent_path() / L"finepoint_logo.png");
    host.logoPath = logo;

    ImGuiIO& io = ImGui::GetIO();
    float edge = 0;
    bool menu = OnMainMenu((ImGuiContext*)ctx, &edge);
    Manager::Get().SetGameState(menu ? "menu" : "site");
    if (menu) {
        // the main menu: the manager sits open in the free space on the left (logo above, buttons below, the Site
        // Register to the right). X or the key puts it away to a tab; the tab brings it back.
        if (keyPressed) { g_open = false; g_menuHidden = !g_menuHidden.load(); }
        g_spawnerOpen = false;
        if (g_mouseFreed) {   // back on the menu: the game has the mouse again
            if (fmapi && fmapi->version >= 2 && fmapi->FreeMouse) fmapi->FreeMouse(kMod, 0);
            else if (ml && !fmapi) ml->FreeMouse(kMod, 0);
            g_mouseFreed = false;
        }
        link::SetInGameOpen(!g_menuHidden.load());
        const ImGuiStyle& st = ImGui::GetStyle();
        float u = st.FontSizeBase > 1 ? st.FontSizeBase / 21.0f : io.DisplaySize.y / 1080.0f;
        if (!g_menuHidden.load()) {
            host.docked = true;
            host.dockX = std::floor(30 * u);
            host.dockY = std::floor(200 * u);
            host.dockW = std::floor(std::max(700 * u, edge - 40 * u) - host.dockX);
            // stop above the game's Job Ticket (its PLAY / CONTINUE buttons must stay free)
            float bottom = io.DisplaySize.y - 82 * u;
            if (g_ticketTop > host.dockY + 300 * u) bottom = std::min(bottom, g_ticketTop - 60 * u);
            host.dockH = std::floor(bottom - host.dockY);
            // the messages for players go below it, left of the Job Ticket (about 490 units left of "More options")
            float slipW = host.dockW, slipY = host.dockY + host.dockH + 14 * u, slipBottom = io.DisplaySize.y - 82 * u;
            if (g_chitX > 0) slipW = std::min(slipW, g_chitX - 520 * u - host.dockX);
            if (!Manager::Get().Messages().empty() && slipBottom - slipY < 200 * u) {
                float need = 200 * u - (slipBottom - slipY);
                host.dockH = std::max(320 * u, host.dockH - need);
                slipY = host.dockY + host.dockH + 14 * u;
            }
            host.onClose = [] { g_menuHidden = true; };
            ui::DrawManager(fonts, host);
            slipBottom = SlipBottom(host.dockX, slipW, slipY, slipBottom);
            ui::DrawMessageSlips(fonts, host, host.dockX, slipY, slipW, slipBottom - slipY);
        } else {
            DrawMenuButton(fonts.bold ? fonts.bold : ImGui::GetFont(), fonts.scale);
            float sy = std::floor(300 * u), sw = std::floor(560 * u);
            ui::DrawMessageSlips(fonts, host, std::floor(34 * u), sy, sw, SlipBottom(std::floor(34 * u), sw, sy, io.DisplaySize.y - 82 * u) - sy);
            ui::DrawClosedBadge(fonts, host);
        }
        return;
    }
    // in a site: the key opens it in the middle of the screen
    if (keyPressed) g_open = !g_open.load();
    bool hasSpawner = fmapi && fmapi->version >= 2 && fmapi->SpawnerState;
    if (g_spawnerKey && hasSpawner) g_spawnerOpen = !g_spawnerOpen.load();
    bool open = g_open.load(), spawner = hasSpawner && g_spawnerOpen.load();
    link::SetInGameOpen(open);
    bool freeMouse = open || spawner;
    if (freeMouse != g_mouseFreed) {
        if (fmapi && fmapi->version >= 2 && fmapi->FreeMouse) fmapi->FreeMouse(kMod, freeMouse ? 1 : 0);
        else if (ml && !fmapi) ml->FreeMouse(kMod, freeMouse ? 1 : 0);
        g_mouseFreed = freeMouse;
    }
    io.MouseDrawCursor = freeMouse;   // the game may hide the cursor: draw ImGui's while a window is open
    if (spawner) {
        ui::SpawnerView v;
        char buf[512] = "";
        v.state = fmapi->SpawnerState(buf, sizeof buf);
        v.why = buf;
        static std::vector<ui::SpawnerView::Entry> classes;
        static int64_t classesAt = 0;
        int64_t now = (int64_t)GetTickCount64();
        if (classes.empty() || now - classesAt > 5000) {
            int need = fmapi->SpawnerClasses(nullptr, 0);
            std::string all(need > 0 ? need : 1, '\0');
            fmapi->SpawnerClasses(all.data(), (int)all.size());
            classes.clear();
            for (auto& line : Split(all.c_str(), '\n')) {
                if (line.empty()) continue;
                auto f = Split(line.c_str(), '\t');
                ui::SpawnerView::Entry e;
                e.cls = f.size() > 0 ? f[0] : "";
                e.mod = f.size() > 1 ? f[1] : "";
                std::string kind = f.size() > 2 ? f[2] : "";
                e.kind = kind == "attachment" ? 1 : kind == "trailer" ? 2 : 0;
                if (!e.cls.empty()) classes.push_back(e);
            }
            classesAt = now;
        }
        v.classes = classes;
        char res[512] = "";
        fmapi->SpawnResult(res, sizeof res);
        v.result = res;
        v.key = g_spawnerKeyName;
        v.spawn = [](const std::string& c) { return fmapi->Spawn(kMod, c.c_str()) != 0; };
        if (fmapi->version >= 3 && fmapi->SendBack) v.remove = [](const std::string& c) { return fmapi->SendBack(kMod, c.c_str()) != 0; };
        if (!ui::DrawSpawner(fonts, host, v)) g_spawnerOpen = false;
    }
    if (open) {
        if (!ui::DrawManager(fonts, host)) g_open = false;
    } else if (!spawner) {
        ui::DrawClosedBadge(fonts, host);
    }
}

// the main menu is the game's "start screen" window (a site shows "balance", "brief", "mission"...). *rightEdge gets the
// left edge of its Site Register sheet (the free space on the left ends there).
bool OnMainMenu(ImGuiContext* ctx, float* rightEdge) {
    bool menu = false;
    float edge = ctx->IO.DisplaySize.x * 0.62f;
    g_ticketTop = 0; g_chitX = 0;
    g_gameRects.clear();
    for (ImGuiWindow* w : ctx->Windows) {
        if (!w->WasActive || w->Hidden) continue;
        if (strncmp(w->Name, "##dtmm", 6) && strncmp(w->Name, "##fm", 4) && strcmp(w->Name, "start screen") &&
            !(w->Flags & ImGuiWindowFlags_ChildWindow) && !(w->Flags & ImGuiWindowFlags_Tooltip) && w->Size.x < ctx->IO.DisplaySize.x * 0.9f)
            g_gameRects.push_back(w->Rect());   // a crash notice, a dialog...
        if (!strcmp(w->Name, "start screen")) menu = true;
        if (!strncmp(w->Name, "start screen/register", 21)) edge = w->Pos.x;
        if (!strncmp(w->Name, "start screen/chit", 17)) { g_ticketTop = w->Pos.y; g_chitX = w->Pos.x; }   // the ticket sits left of it
    }
    if (rightEdge) *rightEdge = edge;
    return menu;
}

// The slips go down from y to at most bottom, but stop above a game window that sits in their column below y.
float SlipBottom(float x, float w, float y, float bottom) {
    for (const ImRect& r : g_gameRects)
        if (r.Max.x > x && r.Min.x < x + w && r.Min.y > y && r.Min.y < bottom) bottom = r.Min.y - 10;
    return bottom;
}

// The main menu's "MOD MANAGER" button: on the left of the screen, under the DIRT TOWN logo, in the game's paper
// look. The game lays its menu out in units of its font size / 21 (21 px at 1080 lines).
void DrawMenuButton(ImFont* bold, float) {
    constexpr ImU32 kInk = IM_COL32(42, 35, 22, 255), kMuted = IM_COL32(112, 98, 62, 255), kRed = IM_COL32(178, 59, 40, 255);
    constexpr ImU32 kPaperTop = IM_COL32(244, 236, 206, 255), kPaperBot = IM_COL32(232, 220, 178, 255);
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiStyle& st = ImGui::GetStyle();
    float u = st.FontSizeBase > 1 ? st.FontSizeBase / 21.0f : io.DisplaySize.y / 1080.0f;
    float gs = st.FontScaleMain * st.FontScaleDpi; if (gs < 0.05f) gs = 1.0f;
    ImVec2 size(std::floor(290 * u), std::floor(64 * u));
    ImVec2 pos(std::floor(34 * u), std::floor(205 * u));
    ImGui::SetNextWindowPos(ImVec2(pos.x - 8 * u, pos.y - 8 * u));
    ImGui::SetNextWindowSize(ImVec2(size.x + 24 * u, size.y + 24 * u));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * u, 8 * u));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##dtmm_menu_button", nullptr, fl)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::SetCursorScreenPos(pos);
        bool click = ImGui::InvisibleButton("open", size);
        bool hov = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        float lift = hov && !held ? -2 * u : 0;
        ImVec2 a(pos.x, pos.y + lift), b(pos.x + size.x, pos.y + size.y + lift);
        dl->AddRectFilled(ImVec2(a.x + 4 * u, a.y + 6 * u), ImVec2(b.x + 4 * u, b.y + 6 * u), IM_COL32(0, 0, 0, hov ? 60 : 40));
        dl->AddRectFilledMultiColor(a, b, kPaperTop, kPaperTop, kPaperBot, kPaperBot);
        float t = std::max(2.0f, std::floor(3.0f * u));
        dl->AddRect(ImVec2(a.x + t * 0.5f, a.y + t * 0.5f), ImVec2(b.x - t * 0.5f, b.y - t * 0.5f), hov ? kRed : kInk, 0, 0, t);
        dl->AddRectFilled(ImVec2(a.x + t, a.y + t), ImVec2(a.x + t + 8 * u, b.y - t), kRed);        // the red edge, like a tab
        ImGui::PushFont(bold, 22.0f * u / gs);
        dl->AddText(ImVec2(a.x + 26 * u, a.y + 8 * u), hov ? kRed : kInk, "FOREMAN");
        ImGui::PopFont();
        ImGui::PushFont(bold, 14.0f * u / gs);
        dl->AddText(ImVec2(a.x + 26 * u, a.y + 38 * u), kMuted, "Dirt Town Mod Manager");
        ImGui::PopFont();
        if (click) g_menuHidden = false;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void OnFmFrame(void*) {
    FmImGui g{};
    if (!fmapi->ImGui(&g) || !g.context) return;
    bool pressed = fmapi->KeyPressed(kMod, kKeyOpen) != 0;
    fmapi->KeyName(kMod, kKeyOpen, g_keyName, sizeof g_keyName);
    g_spawnerKey = fmapi->KeyPressed(kMod, kKeySpawner) != 0;
    fmapi->KeyName(kMod, kKeySpawner, g_spawnerKeyName, sizeof g_spawnerKeyName);
    DrawFrame(g.context, (void*)g.alloc, (void*)g.free, g.user, g.font_regular, g.font_bold, g.font_black, g.font_mono, g.scale, pressed);
}

void OnFrame(uintptr_t site) {
    (void)site;
    MLImGui g;
    if (!ml || !ml->ImGui(&g) || !g.context) return;
    bool pressed = ml->KeyPressed(kMod, kKeyOpen) != 0;
    ml->KeyName(kMod, kKeyOpen, g_keyName, sizeof g_keyName);
    DrawFrame(g.context, (void*)g.alloc, (void*)g.free, g.user, g.font_regular, g.font_bold, g.font_black, g.font_mono, g.scale, pressed);
}

}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID reserved) {
    (void)reserved;
    if (why == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        fmapi = FmBind();
        if (fmapi) {
            // Foreman: frame events on the main menu and in sites, on any game build with the game's ImGui
            fmapi->Subscribe(kMod, FM_FRAME, (void*)&OnFmFrame, nullptr);
            fmapi->Log(kMod, "Foreman - Dirt Town Mod Manager %s loaded (loader %s)", kVersion, fmapi->loader_version);
        } else {
            ml = MLBind();
            if (!ml) return TRUE;                              // no loader: stay out of the way
            if (!ml->Subscribe(kMod, ML_FRAME, (void*)&OnFrame))
                ml->Log(kMod, "the frame event is not available on this game build: the overlay takes over");
            ml->Log(kMod, "Foreman - Dirt Town Mod Manager %s loaded (Dirt Town Mod Loader %s)", kVersion, ml->loader_version ? ml->loader_version : "?");
        }
        HANDLE t = CreateThread(nullptr, 0, StartThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}

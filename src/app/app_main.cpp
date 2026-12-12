// DirtTownModManager.exe: the desktop Mod Manager (the same window as in the game), and two helpers:
//   DirtTownModManager.exe nxm://dirttown/mods/...    a "Mod Manager Download" link: handed to the running manager
//                                                     (in the game or this app), else this app opens and installs it
//   DirtTownModManager.exe --apply <pid> [--relaunch] waits for the game to close, applies the changes that had to
//                                                     wait for it, and starts it again
//   DirtTownModManager.exe --register-nxm             takes the nxm:// links
#include "../core/manager.h"
#include "../core/overlay_link.h"
#include "../core/util.h"
#include "../host/dx11_host.h"
#include "../ui/manager_ui.h"

#include "imgui.h"

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

using namespace dtmm;

static std::string PickPath(bool folder) {
    std::string out;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
        if (!folder) {
            COMDLG_FILTERSPEC spec[] = {{L"Mod archives", L"*.zip;*.7z;*.rar;*.tar;*.tar.gz;*.tgz"}, {L"All files", L"*.*"}};
            dlg->SetFileTypes(2, spec);
            dlg->SetTitle(L"Install a mod from a file");
        } else {
            dlg->SetTitle(L"The Dirt Town folder (with dirttown.exe)");
        }
        if (SUCCEEDED(dlg->Show((HWND)host::WindowHandle()))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = U(std::wstring(p)); CoTaskMemFree(p); }
                item->Release();
            }
        }
        dlg->Release();
    }
    return out;
}

static int Apply(uint32_t pid, bool relaunch) {
    LogInit("applier");
    if (pid) {
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (h) {
            DWORD r = WaitForSingleObject(h, 10 * 60 * 1000);
            CloseHandle(h);
            if (r != WAIT_OBJECT_0) { Log("the game did not close; nothing applied"); return 1; }
        }
    }
    Sleep(1500);   // let Windows release the game's files
    fs::path game = P(RegGet("GameDir"));
    if (game.empty() || !IsGameDir(game)) game = FindGame().dir;
    ModLibrary lib;
    if (!lib.SetGameDir(game)) { Log("game folder not found"); return 1; }
    int left = 0;
    for (int attempt = 0; attempt < 5; attempt++) {
        std::vector<std::string> log;
        left = lib.ApplyPending(&log);
        for (auto& l : log) Log("%s", l.c_str());
        if (!left) break;
        Sleep(1000);
    }
    if (relaunch) {
        Sleep(1500);   // Steam needs a moment to see the game closed
        LaunchGame();
    }
    return left ? 2 : 0;
}

// ---- the overlay over the game: started by the game's code mod, ends with the game
static HWND FindGameWindow(uint32_t pid) {
    struct Ctx { uint32_t pid; HWND found; } c{pid, nullptr};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p == c->pid && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) { c->found = h; return FALSE; }
        return TRUE;
    }, (LPARAM)&c);
    return c.found;
}

static std::string ReadOpenKey(const fs::path& game) {
    for (auto& s : ModLibrary::ReadIni(game / L"mod_configs" / L"mod_manager.ini"))
        if (s.key == "open mod manager" && !s.value.empty()) return s.value;
    return "Ctrl+M";
}

static int RunOverlay(uint32_t pid) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\DirtTownModManagerOverlay");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    LogInit("overlay");
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!proc) return 1;
    HWND game = nullptr;
    for (int i = 0; i < 600 && !game; i++) {                // the game makes its window after loading mods
        if (WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) return 0;
        game = FindGameWindow(pid);
        if (!game) Sleep(100);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    Manager& M = Manager::Get();
    M.Start(Host::Desktop, {});
    fs::path gameDir = M.Library().GameDir();
    std::atomic<bool> done{false};
    std::string key = ReadOpenKey(gameDir);
    std::thread hot([&] {
        // the key as a hotkey, registered only while the game (or this overlay) is in front, so other programs keep it
        static std::vector<link::Combo> combos;
        combos = link::ParseCombos(key);
        bool registered = false;
        auto unregisterAll = [&] { for (int i = 0; i < 4; i++) UnregisterHotKey(nullptr, 0x4D00 + i); registered = false; };
        auto registerAll = [&] {
            int n = 0;
            for (auto& c : combos) {
                if (n >= 4) break;
                UINT mods = MOD_NOREPEAT | (c.ctrl ? MOD_CONTROL : 0) | (c.alt ? MOD_ALT : 0) | (c.shift ? MOD_SHIFT : 0);
                if (!RegisterHotKey(nullptr, 0x4D00 + n, mods, (UINT)c.vk)) Log("overlay: the key could not be registered (%lu)", GetLastError());
                n++;
            }
            registered = true;
        };
        int tick = 0;
        while (!done) {
            DWORD r = MsgWaitForMultipleObjects(1, &proc, FALSE, 100, QS_ALLINPUT);
            if (r == WAIT_OBJECT_0) {                                    // the game closed: so do we
                if (HWND w = (HWND)host::WindowHandle()) PostMessageW(w, WM_CLOSE, 0, 0x0DEAD);
                break;
            }
            {
                HWND fg = GetForegroundWindow();
                bool front = fg && (fg == game || fg == (HWND)host::WindowHandle());
                if (front && !registered) registerAll();
                else if (!front && registered) unregisterAll();
            }
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message != WM_HOTKEY) continue;
                HWND fg = GetForegroundWindow();
                HWND me = (HWND)host::WindowHandle();
                bool vis = host::OverlayVisible();
                if (vis && (fg == me || fg == game)) host::ShowOverlay(false);
                else if (!vis && fg == game && link::HeartbeatAgeMs() > 700 && !link::InGameOpen()) {
                    // the in-game window is not running here (main menu, or a game build the loader does not know)
                    host::ShowOverlay(true);
                }
            }
            if (++tick % 20 == 0) {
                std::string k2 = ReadOpenKey(gameDir);
                if (k2 != key) { key = k2; combos = link::ParseCombos(key); if (registered) { unregisterAll(); registerAll(); } }
            }
        }
        if (registered) unregisterAll();
    });
    host::WindowOptions opts;
    opts.title = L"Foreman (in game)";
    opts.iconResourceId = 1;
    opts.overlay = true;
    opts.overlayTarget = game;
    int64_t lastGen = -1;
    int code = host::Run(opts, [&](const host::Fonts& f, float dpi) {
        ui::UiFonts fonts;
        fonts.regular = f.regular; fonts.bold = f.bold; fonts.black = f.black; fonts.mono = f.mono;
        fonts.scale = dpi * M.GetSettings().uiScale;
        ui::UiHost h;
        h.fullWindow = true;
        h.closeButton = true;
        h.logoPath = U(ExePath().parent_path() / L"finepoint_logo.png");
        h.openKey = key;
        h.onClose = [] { host::ShowOverlay(false); };
        h.pickArchive = [] { return PickPath(false); };
        h.pickFolder = [] { return PickPath(true); };
        ui::DrawManager(fonts, h);
        int64_t gen = M.StateGeneration();
        if (gen != lastGen) { lastGen = gen; host::RequestRedraw(); }
        for (auto& j : M.Jobs()) if (j.active()) { host::RequestRedraw(); break; }
        return true;
    });
    done = true;
    if (hot.joinable()) hot.join();
    ui::ReleaseTextures();
    M.Stop();
    CloseHandle(proc);
    if (single) CloseHandle(single);
    return code;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.push_back(U(std::wstring(argvW[i])));
    LocalFree(argvW);

    std::string nxm, installFile, gameDirArg;
    bool updatedNow = false;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a == "--apply") {
            uint32_t pid = i + 1 < args.size() ? (uint32_t)strtoul(args[i + 1].c_str(), nullptr, 10) : 0;
            bool relaunch = false;
            for (auto& x : args) if (x == "--relaunch") relaunch = true;
            return Apply(pid, relaunch);
        }
        if (a == "--overlay" && i + 1 < args.size()) return RunOverlay((uint32_t)strtoul(args[i + 1].c_str(), nullptr, 10));
        if (a == "--background-update") {
            // the daily scheduled task: only when neither Foreman's window nor the game (which updates Foreman itself) runs
            HANDLE open = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\DirtTownModManagerDesktop");
            if (open) { CloseHandle(open); return 0; }
            if (FindGameProcess()) return 0;
            return Manager::Get().BackgroundForemanUpdate();
        }
        if (a == "--register-nxm") {
            std::string prev;
            bool ok = RegisterNxmHandler(ExePath(), &prev);
            if (ok && !prev.empty()) RegSet("PrevNxm", prev);
            return ok ? 0 : 1;
        }
        if (StartsWith(Lower(a), "nxm://")) nxm = a;
        if (a == "--install" && i + 1 < args.size()) {
            // a mod archive ("Open with", or the command line): the running manager takes it, else this app opens with it
            std::string file = U(fs::absolute(P(args[i + 1])).wstring());
            if (PipeSend("install " + file, 3000)) return 0;
            installFile = file;
        }
        if (a == "--tab" && i + 1 < args.size()) ui::SelectTab(atoi(args[i + 1].c_str()));
        if (a == "--updated") updatedNow = true;
        if (a == "--select-mod" && i + 1 < args.size()) ui::SelectInstalled(args[i + 1]);
        if (a == "--select-nexus" && i + 1 < args.size()) ui::SelectNexus(atoi(args[i + 1].c_str()));
        if (a == "--game-dir" && i + 1 < args.size()) gameDirArg = args[i + 1];
    }

    // an nxm link: the manager that runs (the game's or this app's) takes it
    if (!nxm.empty() && PipeSend("nxm " + nxm, 3000)) return 0;

    // one desktop window
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\DirtTownModManagerDesktop");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND w = FindWindowW(nullptr, L"Foreman - Dirt Town Mod Manager");
        if (w) { ShowWindow(w, SW_RESTORE); SetForegroundWindow(w); }
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    LogInit("desktop");
    Manager& M = Manager::Get();
    M.Start(Host::Desktop, gameDirArg.empty() ? fs::path() : P(gameDirArg));
    if (!nxm.empty()) M.HandleNxm(nxm);
    if (!installFile.empty()) { M.InstallLocalFile(P(installFile)); ui::SelectTab(2); }
    if (updatedNow) M.Notify(1, std::string("Foreman updated to ") + kVersion + ".");

    host::WindowOptions opts;
    opts.title = L"Foreman - Dirt Town Mod Manager";
    opts.iconResourceId = 1;
    int64_t lastGen = -1;
    int code = host::Run(opts, [&](const host::Fonts& f, float dpi) {
        ui::UiFonts fonts;
        fonts.regular = f.regular;
        fonts.bold = f.bold;
        fonts.black = f.black;
        fonts.mono = f.mono;
        fonts.scale = dpi * M.GetSettings().uiScale;
        ui::UiHost h;
        h.inGame = false;
        h.fullWindow = true;
        h.logoPath = U(ExePath().parent_path() / L"finepoint_logo.png");
        h.pickArchive = [] { return PickPath(false); };
        h.pickFolder = [] { return PickPath(true); };
        ui::DrawManager(fonts, h);
        // keep drawing while things move (downloads, spinners); the host sleeps when idle
        int64_t gen = M.StateGeneration();
        if (gen != lastGen) { lastGen = gen; host::RequestRedraw(); }
        for (auto& j : M.Jobs()) if (j.active()) { host::RequestRedraw(); break; }
        if (M.CheckingUpdates() || M.Browse().loading) host::RequestRedraw();
        return !M.QuitRequested();   // INSTALL NOW: the app closes so the installer can replace it
    });
    ui::ReleaseTextures();
    M.Stop();
    if (single) CloseHandle(single);
    CoUninitialize();
    return code;
}

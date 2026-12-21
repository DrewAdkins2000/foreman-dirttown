// Foreman's own update: checked ~10 s after start, downloaded, checked against its sha256 and put in place in the
// game folder (loaded DLLs are moved aside to mods\.manager\trash).
//   autoupdate_test.exe <game folder>   (FOREMAN_UPDATE_URL points at a local test manifest; use a copy of the game
//                                        folder: the test really replaces version.dll and mods\mod_manager there)
#include "../../src/core/manager.h"
#include "../../src/core/util.h"
#include <cstdio>
#include <thread>
using namespace dtmm;
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    Manager& M = Manager::Get();
    auto t0 = std::chrono::steady_clock::now();
    M.Start(argv[1]);
    std::string last;
    for (int i = 0; i < 600; i++) {
        std::string s = M.ForemanUpdate().state;
        if (s != last) { printf("%5.1fs state=%s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), s.c_str()); last = s; }
        if (s == "installed" || s == "failed" || s == "current") break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    SelfUpdate u = M.ForemanUpdate();
    printf("version=%s error='%s'\n", u.version.c_str(), u.error.c_str());
    printf("version.dll in the game folder: %s\n", FileVersionString(fs::path(argv[1]) / L"version.dll").c_str());
    for (auto& t : M.Toasts(0)) if (t.text.find("Foreman") != std::string::npos) printf("note: %s\n", t.text.c_str());
    M.Stop();
    return u.state == "failed" ? 1 : 0;
}

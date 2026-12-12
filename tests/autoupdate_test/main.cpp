// Foreman's own update: checked ~10 s after start, and in the desktop app handed to the installer when the window closes.
//   autoupdate_test.exe <game folder>   (FOREMAN_UPDATE_URL points at a local test manifest)
#include "../../src/core/manager.h"
#include "../../src/core/util.h"
#include <cstdio>
#include <thread>
using namespace dtmm;
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    Manager& M = Manager::Get();
    if (argc > 2 && std::wstring(argv[2]) == L"--background") {   // the scheduled task's run
        int r = M.BackgroundForemanUpdate();
        SelfUpdate u = M.ForemanUpdate();
        printf("background: exit %d, state=%s version=%s error='%s'\n", r, u.state.c_str(), u.version.c_str(), u.error.c_str());
        return r;
    }
    auto t0 = std::chrono::steady_clock::now();
    M.Start(Host::Desktop, argv[1]);
    std::string last;
    for (int i = 0; i < 600; i++) {
        std::string s = M.ForemanUpdate().state;
        if (s != last) { printf("%5.1fs state=%s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), s.c_str()); last = s; }
        if (s == "ready" || s == "failed" || s == "waiting") break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    SelfUpdate u = M.ForemanUpdate();
    printf("version=%s error='%s'\n", u.version.c_str(), u.error.c_str());
    for (auto& t : M.Toasts(0)) if (t.text.find("Foreman") != std::string::npos) printf("note: %s\n", t.text.c_str());
    M.Stop();   // the window closing
    printf("after Stop: state=%s\n", M.ForemanUpdate().state.c_str());
    return 0;
}

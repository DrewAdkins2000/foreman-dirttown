// Both "check" buttons give an answer: the mods' update check and Foreman's own.
//   check_test.exe <game folder>
#include "../../src/core/manager.h"
#include "../../src/core/util.h"
#include <cstdio>
#include <thread>
using namespace dtmm;
template <class F> static bool WaitFor(F f, int seconds) {
    for (int i = 0; i < seconds * 10; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
    return false;
}
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    Manager& M = Manager::Get();
    M.Start(Host::Desktop, argv[1]);
    WaitFor([&] { return !M.Library().Mods().empty(); }, 20);
    WaitFor([&] { return !M.CheckingUpdates(); }, 60);   // a start-up check, if any
    int64_t since = 0;
    for (auto& t : M.Toasts(0)) since = std::max(since, t.id);
    printf("mods %zu\n", M.Library().Mods().size());

    M.CheckForUpdates(true);
    printf("right after the click: checking=%d\n", M.CheckingUpdates());
    bool done = WaitFor([&] { return !M.CheckingUpdates(); }, 120);
    printf("mod check done=%d result: %s\n", done, M.LastCheckResult().c_str());

    M.CheckForemanUpdate();
    printf("right after the click: foreman state=%s\n", M.ForemanUpdate().state.c_str());
    WaitFor([&] { auto s = M.ForemanUpdate().state; return s != "checking"; }, 30);
    SelfUpdate u = M.ForemanUpdate();
    printf("foreman check: state=%s latest=%s this=%s error='%s'\n", u.state.c_str(), u.version.c_str(), kVersion, u.error.c_str());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    for (auto& t : M.Toasts(since)) printf("note (level %d): %s\n", t.level, t.text.c_str());
    M.Stop();
    return 0;
}

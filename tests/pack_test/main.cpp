// Share codes and the update guard against the showcase game folder and a local copy of the site:
//   set DTMM_TELEMETRY_URL=http://127.0.0.1:8787 ; pack_test.exe <showcase game folder>
#include "../../src/core/manager.h"
#include "../../src/core/util.h"
#include <cstdio>
#include <thread>
using namespace dtmm;
static const char* St(PackEntry::Status s) {
    switch (s) { case PackEntry::Have: return "have"; case PackEntry::HaveOff: return "have, off"; case PackEntry::OtherVersion: return "other version";
                 case PackEntry::Missing: return "missing"; default: return "not on Nexus"; }
}
template <class F> static bool WaitFor(F f, int seconds) {
    for (int i = 0; i < seconds * 10; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
    return false;
}
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    Manager& M = Manager::Get();
    M.UpdateSettings([](Settings& s) { s.knownGameBuild = "aaaaaaaaaaaa"; s.guardEnabled = true; s.shareUsage = false; s.autoUpdate = AutoUpdate::Off; });
    M.Start(Host::Desktop, argv[1]);
    WaitFor([&] { return !M.Library().Mods().empty(); }, 20);
    printf("primary %d, mods %zu, build on disk '%s'\n", M.IsPrimary(), M.Library().Mods().size(), M.GameBuildOnDisk().c_str());

    // 1. make a code with settings, read it back: everything is "have"
    M.CreatePack(true, "Showcase");
    WaitFor([&] { auto s = M.Pack().state; return s == "created" || s == "failed"; }, 20);
    PackState p = M.Pack();
    printf("create: %s %s %s\n", p.state.c_str(), p.code.c_str(), p.error.c_str());
    M.LoadPack(p.code);
    WaitFor([&] { auto s = M.Pack().state; return s == "ready" || s == "failed"; }, 20);
    p = M.Pack();
    printf("load: %s, %zu mods, %zu extra\n", p.state.c_str(), p.mods.size(), p.extra.size());
    int settings = 0;
    for (auto& e : p.mods) { printf("   %-28s %-10s nexus %-4d %s%s\n", e.name.c_str(), e.version.c_str(), e.nexusId, St(e.status), e.settings.empty() ? "" : " +settings"); settings += !e.settings.empty(); }
    printf("with settings: %d\n", settings);

    // 2. a friend's code (made by the caller): statuses for missing / other version / not on Nexus
    if (argc > 2) {
        M.LoadPack(U(std::wstring(argv[2])));
        WaitFor([&] { auto s = M.Pack().state; return s == "ready" || s == "failed"; }, 20);
        p = M.Pack();
        printf("friend %s: %s, extra %zu\n", p.code.c_str(), p.state.c_str(), p.extra.size());
        for (auto& e : p.mods) printf("   %-28s %-10s nexus %-4d %s (you: %s)\n", e.name.c_str(), e.version.c_str(), e.nexusId, St(e.status), e.haveVersion.c_str());
        // settings only (no downloads in a test)
        M.ApplyPack(false, false, false, true);
        WaitFor([&] { return M.Pack().state == "applied"; }, 20);
        printf("apply (settings only): %s\n", M.Pack().state.c_str());
    }

    // 3. the update guard: the known build differs from the exe's, so it opens and reads the reports
    WaitFor([&] { GuardState g = M.Guard(); return g.active && !g.loading && g.fetchedAt; }, 60);
    GuardState g = M.Guard();
    printf("guard: active %d, %s -> %s, %zu rows, error '%s'\n", g.active, g.fromBuild.c_str(), g.toBuild.c_str(), g.rows.size(), g.error.c_str());
    for (auto& r : g.rows) printf("   %-28s ok %d fail %d %-34s local '%s' %s\n", r.name.c_str(), r.ok, r.fail, r.reason.c_str(), r.local.c_str(), r.suggestOff ? "SWITCH OFF" : "");
    M.DismissGuard();
    printf("after dismiss: active %d, known %s\n", M.Guard().active, M.GetSettings().knownGameBuild.c_str());
    M.Stop();
    return 0;
}

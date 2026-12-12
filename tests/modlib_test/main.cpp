#include <windows.h>
#include "../../src/core/modlib.h"
#include "../../src/core/util.h"
#include <cstdio>
using namespace dtmm;
int main() {
    SetConsoleOutputCP(65001);
    ModLibrary lib;
    if (!lib.SetGameDir(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dirt Town")) { printf("no game\n"); return 1; }
    auto L = lib.Loader();
    printf("loader %s ours=%d pending=%s game %s %s branch %s notices=%zu\n", L.version.c_str(), L.isOurLoader, L.pendingVersion.c_str(), L.gameVersion.c_str(), L.gameBuild.c_str(), L.steamBranch.c_str(), L.notices.size());
    for (auto& m : lib.Mods()) {
        printf("%-28s %-26s v%-10s on=%d sys=%d toml=%d dll=%d ovr=%d files=%zu size=%s ini=%d | %s %s %s\n", m.diskName.c_str(), m.displayName().c_str(), m.version.c_str(), m.enabled(), m.system, m.hasToml, m.hasDll, m.hasOverride, m.servedFiles.size(), FormatSize(m.sizeBytes).c_str(), !m.configIni.empty(), m.logStatus.c_str(), m.problem.c_str(), m.conflictsWith.empty() ? "" : ("CONFLICT with " + m.conflictsWith[0]).c_str());
    }
    for (auto& n : L.notices) printf("NOTICE: %s\n---\n", n.c_str());
    auto ini = ModLibrary::ReadIni(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dirt Town\\mod_configs\\heavy_haul.ini");
    for (auto& s : ini) printf("INI %s = %s  (%s)\n", s.key.c_str(), s.value.c_str(), s.help.c_str());
    printf("mojibake: %s\n", FixMojibake("335F Excavator \xC3\xA2\xE2\x82\xAC\xE2\x80\x9C 35-tonne, d\xC3\x83\xC2\xA9pos\xC3\x83\xC2\xA9 caf\xC3\xA9").c_str());
    printf("ver %d %d %d\n", CompareVersions("2.3.1","2.10"), CompareVersions("v1.0","1.0.0"), CompareVersions("0.5.0","0.4.0"));
    return 0;
}

// Foreman 2.0 game mods: the [[mod_off]] text edits, [[requires]], feature detection and a scan of a made-up profile.
// gamemods_test <scratch folder> <staging game dir> <public game dir>
#include "../../src/core/modlib.h"
#include "../../src/core/util.h"
#include <cstdio>

using namespace dtmm;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } else printf("ok   %s\n", #c); } while (0)

static void Put(const fs::path& p, const std::string& t) { fs::create_directories(p.parent_path()); WriteFileAtomic(p, t); }

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) { printf("gamemods_test <scratch> <staging game> <public game>\n"); return 2; }
    fs::path tmp = argv[1], staging = argv[2], pub = argv[3];
    LogInit("gamemods_test");

    // ---- [[mod_off]] text, as the game writes it
    std::string base = "width = 1600\n\n[camera_distance]\n\"dozer\" = 1.25\n";
    std::string off = SetModOffText(base, "paver_6908_v1_mod", false);
    CHECK(off == base + "\n[[mod_off]]\nid = 'paver_6908_v1_mod'\n");
    std::string two = SetModOffText(off, "heavy_haul", false);
    CHECK(two.find("id = 'heavy_haul'") != std::string::npos && two.find("id = 'paver_6908_v1_mod'") != std::string::npos);
    std::string back = SetModOffText(two, "paver_6908_v1_mod", true);
    CHECK(back.find("paver") == std::string::npos && back.find("id = 'heavy_haul'") != std::string::npos);
    CHECK(SetModOffText(SetModOffText(base, "x", false), "x", true) == base);
    CHECK(SetModOffText(base, "it's", false).find("id = \"it's\"") != std::string::npos);
    // the same id twice (an older write) goes in one go
    CHECK(SetModOffText(base + "\n[[mod_off]]\nid = 'a'\n\n[[mod_off]]\nid = \"a\"\n", "a", true) == base);

    // ---- [[requires]]
    auto req = TomlRequires("format = 2\nid = \"x\"\n[[item]]\nid = \"not_this\"\n[[requires]]\nid = \"base_pack\"\n\n[[requires]]\nid = 'other' # c\n");
    CHECK(req.size() == 2 && req[0] == "base_pack" && req[1] == "other");

    // ---- the game builds
    GameFeatures fs2 = ReadGameFeatures(staging), fp = ReadGameFeatures(pub);
    CHECK(fs2.modOff && fs2.workshop && fs2.needs);
    CHECK(!fp.modOff && !fp.workshop && !fp.needs);

    // ---- a made-up profile: two Workshop snapshots, the player's mod, a Foreman copy
    fs::path prof = tmp / L"profile", game = tmp / L"game";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    Put(prof / L"workshop-mods" / L"3412345678" / L"mod.toml", "format = 2\nid = \"ws_dozer\"\nname = \"WS Dozer\"\nauthor = \"someone\"\nversion = 4\n[[item]]\nid = \"wsd\"\nfile = \"wsd.toml\"\n[[requires]]\nid = \"base_pack\"\n");
    Put(prof / L"workshop-mods" / L"3412345678" / L"workshop.toml", "item = \"00000000cb64434e\"\nversion = 4\nhash = \"abc\"\n");
    Put(prof / L"workshop-mods" / L"3499999999" / L"mod.toml", "format = 2\nid = \"ws_truck\"\nname = \"WS Truck\"\nversion = 1\n");
    Put(prof / L"mods" / L"cat_d6xe" / L"mod.toml", "format = 2\nid = \"cat_d6xe\"\nname = \"Cat D6XE\"\nversion = 3\n");
    Put(prof / L"mods" / L"heavy_haul" / L"mod.toml", "format = 2\nid = \"heavy_haul\"\nname = \"Heavy Haul\"\nversion = 230\n[[requires]]\nid = \"ws_truck\"\n");
    Put(prof / L"settings.machine.toml", SetModOffText(base, "ws_truck", false));
    Put(game / L"mods" / L".foreman" / L"copies.txt", U(prof / L"mods" / L"heavy_haul") + "\n");
    std::vector<ModEntry> foreman(1);
    foreman[0].folder = "heavy_haul"; foreman[0].gameIds = {"heavy_haul"};
    std::vector<PendingOp> pending;
    auto g = ScanGameMods(prof, game, foreman, pending);
    CHECK(g.size() == 4);
    auto find = [&](const std::string& id) -> GameMod* { for (auto& x : g) if (x.id == id) return &x; return nullptr; };
    GameMod* d = find("ws_dozer"); GameMod* t = find("ws_truck"); GameMod* c = find("cat_d6xe"); GameMod* h = find("heavy_haul");
    CHECK(d && d->source == GameMod::Workshop && d->workshopItem == 3412345678ULL && d->key() == "workshop:3412345678");
    CHECK(d && d->on && d->missing.size() == 1 && d->missing[0] == "base_pack" && d->items == 1);
    CHECK(t && t->source == GameMod::Workshop && t->workshopItem == 3499999999ULL && !t->on);
    CHECK(c && c->source == GameMod::Player && c->on);
    CHECK(h && h->source == GameMod::Foreman && h->copyOf == "heavy_haul" && h->missing.size() == 1 && h->missing[0] == "ws_truck");
    CHECK(!foreman[0].gameOff);
    CHECK(g[0].source == GameMod::Workshop);
    // a switch that waits: shown as it will be
    pending.push_back({"game_mod", "ws_truck", "on", U(prof)});
    g = ScanGameMods(prof, game, foreman, pending);
    t = find("ws_truck"); h = find("heavy_haul");
    CHECK(t && t->on && t->switchWaits && h && h->missing.empty());
    // the game switched off Foreman's copy
    pending.clear();
    std::string err;
    CHECK(WriteModOff(prof, "heavy_haul", false, &err));
    g = ScanGameMods(prof, game, foreman, pending);
    CHECK(foreman[0].gameOff);
    CHECK(WriteModOff(prof, "heavy_haul", true, &err) && WriteModOff(prof, "ws_truck", true, &err));
    std::string s; ReadFileText(prof / L"settings.machine.toml", s);
    CHECK(s == base);
    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}

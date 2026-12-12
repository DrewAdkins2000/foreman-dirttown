// Throwaway console test for src/core/nexus.cpp and src/core/platform.cpp (live API + this PC).
#include "../../src/core/http.h"
#include "../../src/core/nexus.h"
#include "../../src/core/platform.h"
#include "../../src/core/util.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <thread>

using namespace dtmm;
using namespace dtmm::nexus;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static void PrintMods(const SearchResult& r, size_t n = 5) {
    printf("  total=%d got=%zu err='%s'\n", r.total, r.mods.size(), r.error.c_str());
    for (size_t i = 0; i < r.mods.size() && i < n; i++)
        printf("   #%d %s v%s by %s [%s] end=%lld dl=%lld upd=%s\n", r.mods[i].modId, r.mods[i].name.c_str(), r.mods[i].version.c_str(),
               r.mods[i].author.c_str(), r.mods[i].category.c_str(), (long long)r.mods[i].endorsements, (long long)r.mods[i].downloads,
               FormatDate(r.mods[i].updatedAt).c_str());
}

static void TestNexus() {
    printf("== Search (default)\n");
    SearchResult r = Search({});
    PrintMods(r);
    CHECK(r.error.empty() && r.total > 50 && r.mods.size() == 20);
    for (size_t i = 1; i < r.mods.size(); i++) CHECK(r.mods[i - 1].endorsements >= r.mods[i].endorsements);

    for (const char* t : {"dump", "cat", "dump truck", "dum", "excav", "zzzqqq"}) {
        printf("== Search '%s' (relevance)\n", t);
        SearchQuery q; q.text = t; q.sort = Sort::Relevance;
        r = Search(q);
        PrintMods(r);
        CHECK(r.error.empty());
        if (std::string(t) != "zzzqqq") CHECK(r.total > 0);
        else CHECK(r.total == 0);
    }
    printf("== Search page 2, sort by name\n");
    SearchQuery q; q.sort = Sort::Name; q.offset = 5; q.count = 5;
    r = Search(q);
    PrintMods(r);
    CHECK(r.mods.size() == 5);
    printf("== Search category Miscellaneous, newest, adult included\n");
    q = {}; q.category = "Miscellaneous"; q.sort = Sort::Newest; q.includeAdult = true;
    r = Search(q);
    PrintMods(r, 3);
    CHECK(r.error.empty() && r.total > 0);
    printf("== Search bogus category\n");
    q = {}; q.category = "No Such Category";
    r = Search(q);
    PrintMods(r, 3);
    CHECK(r.error.empty() && r.total == 0);

    printf("== AllMods\n");
    std::vector<ModSummary> all;
    std::string err;
    CHECK(AllMods(all, &err));
    printf("  %zu mods, err='%s'\n", all.size(), err.c_str());
    CHECK(all.size() > 50 && (int)all.size() == Search({}).total);
    int nonAscii = 0, mojibake = 0;
    for (auto& m : all) {
        std::string t = m.name + m.summary;
        for (unsigned char c : t) if (c >= 0x80) { nonAscii++; break; }
        if (t.find("\xC3\xA2\xE2\x82\xAC") != std::string::npos) { mojibake++; printf("  mojibake left in #%d: %s\n", m.modId, t.c_str()); }
    }
    printf("  mods with non-ASCII text: %d, with mojibake left: %d\n", nonAscii, mojibake);
    CHECK(mojibake == 0);

    printf("== Categories\n");
    auto cats = Categories(&err);
    for (auto& c : cats) printf("  %s\n", c.c_str());
    CHECK(!cats.empty());

    printf("== GetMod 87\n");
    ModDetails d;
    CHECK(GetMod(87, d, &err));
    printf("  %s v%s by %s / %s, %zu chars of description, %zu requirements, mentioned:", d.name.c_str(), d.version.c_str(),
           d.author.c_str(), d.uploader.c_str(), d.descriptionBBCode.size(), d.requirements.size());
    for (int id : d.mentionedModIds) printf(" %d", id);
    printf("\n  thumb %s\n", d.thumbnailUrl.c_str());
    CHECK(d.modId == 87 && !d.descriptionBBCode.empty());
    for (int id : d.mentionedModIds) CHECK(id != 87);
    printf("== GetMod 110 (links to 87 and 139)\n");
    CHECK(GetMod(110, d, &err));
    printf("  %s mentioned:", d.name.c_str());
    for (int id : d.mentionedModIds) printf(" %d", id);
    printf("\n");
    // find a mod with requirements
    for (auto& m : all) {
        ModDetails x;
        if (GetMod(m.modId, x, &err) && !x.requirements.empty()) {
            printf("  #%d %s requires:", x.modId, x.name.c_str());
            for (auto& rq : x.requirements) printf(" [%d %s ext=%d %s]", rq.modId, rq.name.c_str(), rq.external, rq.url.c_str());
            printf("\n");
            break;
        }
    }
    printf("== GetMod 999999\n");
    err.clear();
    CHECK(!GetMod(999999, d, &err));
    printf("  err='%s'\n", err.c_str());

    printf("== GetFiles 87\n");
    std::vector<ModFile> files;
    CHECK(GetFiles(87, files, &err));
    for (size_t i = 0; i < files.size() && i < 4; i++)
        printf("  file %d %s v%s %s(%d) primary=%d %s %s current=%d\n", files[i].fileId, files[i].name.c_str(), files[i].version.c_str(),
               files[i].category.c_str(), files[i].categoryId, files[i].primary, FormatDate(files[i].date).c_str(),
               FormatSize(files[i].sizeBytes).c_str(), files[i].isCurrent());
    CHECK(!files.empty());
    for (size_t i = 1; i < files.size(); i++) CHECK(files[i - 1].date >= files[i].date);

    printf("== v1 with a bogus key\n");
    Account a = Validate("not-a-real-key-0123456789");
    printf("  valid=%d err='%s' daily=%d\n", a.valid, a.error.c_str(), DailyRequestsLeft());
    CHECK(!a.valid && IContains(a.error, "not accepted"));
    std::vector<std::string> urls;
    bool web = false;
    err.clear();
    CHECK(!DownloadLinks("", 87, 1, "", 0, urls, &web, &err));
    printf("  DownloadLinks(no key): '%s'\n", err.c_str());

    printf("== ParseNxm\n");
    NxmLink l = ParseNxm("nxm://DirtTown/mods/104/files/356?key=ab%2Bc%3D&expires=1796868478&user_id=123");
    printf("  valid=%d dom=%s mod=%d file=%d key=%s exp=%lld user=%d\n", l.valid, l.domain.c_str(), l.modId, l.fileId, l.key.c_str(),
           (long long)l.expires, l.userId);
    CHECK(l.valid && l.domain == "dirttown" && l.modId == 104 && l.fileId == 356 && l.key == "ab+c=" && l.expires == 1796868478 && l.userId == 123);
    CHECK(ParseNxm("nxm://dirttown/mods/5/files/7").valid);
    CHECK(!ParseNxm("nxm://skyrim/mods/5/files/7").valid);
    CHECK(!ParseNxm("nxm://dirttown/mods/x/files/7").valid);
    CHECK(!ParseNxm("http://dirttown/mods/5/files/7").valid);
    CHECK(!ParseNxm("nxm://dirttown/mods/5").valid);
    printf("  %s\n  %s\n  %s\n", ModPage(87).c_str(), FileDownloadPage(87, 120).c_str(), ApiKeyPage().c_str());
    CHECK(ModPage(87) == "https://www.nexusmods.com/dirttown/mods/87");
    CHECK(FileDownloadPage(87, 120) == "https://www.nexusmods.com/dirttown/mods/87?tab=files&file_id=120&nmm=1");
    err.clear();
    CHECK(SignIn("", 5, &err).empty() && !err.empty());
}

static void TestPlatform(const fs::path& work) {
    printf("== FindGame\n");
    GameInstall g = FindGame();
    printf("  dir='%s' branch='%s' build='%s' isGameDir=%d\n", U(g.dir).c_str(), g.branch.c_str(), g.steamBuildId.c_str(), IsGameDir(g.dir));
    CHECK(IsGameDir(g.dir) && !g.branch.empty() && !g.steamBuildId.empty());
    CHECK(!IsGameDir(work));
    printf("  game process pid: %u\n", FindGameProcess());
    CHECK(!AskGameToClose(0));

    printf("== IsArchiveName\n");
    CHECK(IsArchiveName("a.ZIP") && IsArchiveName("x.7z") && IsArchiveName("y.Rar") && IsArchiveName("z.tar.gz") &&
          IsArchiveName("q.tgz") && IsArchiveName("w.tar.xz") && IsArchiveName("e.tar.bz2") && IsArchiveName("r.tar"));
    CHECK(!IsArchiveName("a.dll") && !IsArchiveName("zip") && !IsArchiveName("a.gz"));

    printf("== ExtractArchive\n");
    std::string err;
    fs::path zip = work / L"sample été.zip";
    fs::path dest = work / L"out dést";
    RemoveTree(dest);
    bool ok = ExtractArchive(zip, dest, &err);
    printf("  ok=%d err='%s'\n", ok, err.c_str());
    CHECK(ok);
    std::error_code ec;
    int n = 0;
    for (auto& e : fs::recursive_directory_iterator(dest, ec)) { printf("   %s\n", U(fs::relative(e.path(), dest)).c_str()); n++; }
    CHECK(n >= 3);
    std::string text;
    CHECK(ReadFileText(dest / L"mods" / L"möd" / L"readme.txt", text) && StartsWith(text, "hello"));
    err.clear();
    CHECK(!ExtractArchive(work / L"bogus.zip", work / L"bogus_out", &err));
    printf("  bogus: '%s'\n", err.c_str());
    err.clear();
    CHECK(!ExtractArchive(work / L"missing.zip", work / L"bogus_out", &err));
    printf("  missing: '%s'\n", err.c_str());
    if (fs::exists(work / L"evil.tar")) {
        err.clear();
        RemoveTree(work / L"evil_out");
        CHECK(!ExtractArchive(work / L"evil.tar", work / L"evil_out" / L"inner", &err));
        printf("  evil: '%s'\n", err.c_str());
        CHECK(!fs::exists(work / L"evil_out" / L"escaped.txt"));
    }

    printf("== DecodeImage\n");
    HttpResponse r = HttpRequest("GET", "https://staticdelivery.nexusmods.com/mods/11121/images/thumbnails/87/87-1796661043-313235456.jpg");
    printf("  thumbnail: status %d, %zu bytes\n", r.status, r.body.size());
    std::vector<uint8_t> bytes(r.body.begin(), r.body.end());
    ImageRGBA img;
    CHECK(DecodeImage(bytes, 10000, 10000, img));
    printf("  full: %dx%d\n", img.w, img.h);
    int fw = img.w, fh = img.h;
    CHECK(DecodeImage(bytes, 128, 128, img));
    printf("  fit 128: %dx%d (%zu bytes) first px %d,%d,%d,%d\n", img.w, img.h, img.pixels.size(), img.pixels[0], img.pixels[1], img.pixels[2], img.pixels[3]);
    CHECK(img.w <= 128 && img.h <= 128 && (img.w == 128 || img.h == 128) && img.pixels.size() == (size_t)img.w * img.h * 4);
    CHECK(fw > 0 && abs((double)img.w / img.h - (double)fw / fh) < 0.05);
    CHECK(DecodeImage(bytes, 0, 0, img) && img.w == fw);
    std::vector<uint8_t> png;
    if (ReadFileBytes(work / L"alpha.png", png)) {
        CHECK(DecodeImage(png, 4, 4, img));
        printf("  png: %dx%d px0=%d,%d,%d,%d\n", img.w, img.h, img.pixels[0], img.pixels[1], img.pixels[2], img.pixels[3]);
    }
    std::vector<uint8_t> junk = {1, 2, 3, 4, 5};
    CHECK(!DecodeImage(junk, 10, 10, img));
    // on an STA thread too
    std::thread([&] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ImageRGBA i2;
        CHECK(DecodeImage(bytes, 64, 64, i2));
        printf("  STA thread: %dx%d\n", i2.w, i2.h);
        CoUninitialize();
    }).join();

    printf("== nxm handler (read only)\n");
    printf("  command: '%s' isUs(test exe)=%d\n", NxmHandlerCommand().c_str(), NxmHandlerIsUs(ExePath()));

    printf("== RegGet/RegSet\n");
    const char* name = "CoreTestThrowaway";
    CHECK(RegSet(name, "héllo wörld"));
    printf("  read back: '%s'\n", RegGet(name).c_str());
    CHECK(RegGet(name) == "héllo wörld");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\DirtTownModManager", L"CoreTestThrowaway");
    CHECK(RegGet(name).empty());
    printf("  InstallDir='%s' GameDir='%s' DesktopAppPath='%s'\n", RegGet("InstallDir").c_str(), RegGet("GameDir").c_str(), U(DesktopAppPath()).c_str());

    printf("== Pipe\n");
    CHECK(!PipeSend("show", 300));   // nobody listens
    std::atomic<int> count{0};
    std::string last;
    PipeServer s;
    CHECK(s.Start([&](const std::string& line) { last = line; count++; }));
    PipeServer s2;
    CHECK(!s2.Start([](const std::string&) {}));
    for (int i = 0; i < 5; i++) CHECK(PipeSend(Fmt("nxm nxm://dirttown/mods/87/files/%d?key=x", i)));
    std::string big(100000, 'x');
    CHECK(PipeSend("show\r\n" + big));
    for (int i = 0; i < 50 && count < 6; i++) Sleep(20);
    printf("  messages=%d last='%s'\n", count.load(), last.c_str());
    CHECK(count == 6 && last == "show");
    // concurrent senders
    std::atomic<int> okCount{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; i++) ts.emplace_back([&] { if (PipeSend("show", 3000)) okCount++; });
    for (auto& t : ts) t.join();
    for (int i = 0; i < 50 && count < 14; i++) Sleep(20);
    printf("  concurrent ok=%d messages=%d\n", okCount.load(), count.load());
    CHECK(okCount == 8 && count == 14);
    s.Stop();
    CHECK(!PipeSend("show", 300));
    CHECK(s.Start([&](const std::string&) { count++; }));   // can start again after Stop
    CHECK(PipeSend("show"));
    s.Stop();
    // Stop from inside the handler
    PipeServer* self = new PipeServer;
    std::atomic<bool> stopped{false};
    CHECK(self->Start([&](const std::string&) { self->Stop(); stopped = true; }));
    CHECK(PipeSend("show"));
    for (int i = 0; i < 50 && !stopped; i++) Sleep(20);
    Sleep(100);
    CHECK(stopped && !PipeSend("show", 300));
    delete self;

    printf("== StartApplier\n");
    if (DesktopAppPath().empty() && !fs::exists(ExePath().parent_path() / L"DirtTownModManager.exe")) {
        CHECK(!StartApplier(1234, false));
        printf("  no desktop app installed: false as expected\n");
    } else printf("  skipped (a desktop app exists; would launch it)\n");
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    fs::path work = argc > 1 ? fs::path(W(argv[1])) : fs::current_path();
    bool netOnly = argc > 2 && std::string(argv[2]) == "nexus";
    bool platOnly = argc > 2 && std::string(argv[2]) == "platform";
    if (!platOnly) TestNexus();
    if (!netOnly) TestPlatform(work);
    printf("\n%s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail ? 1 : 0;
}

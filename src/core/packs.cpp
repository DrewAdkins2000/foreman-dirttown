// Share codes and the game-update guard.
//
// Share codes: "Share my mods" sends the list of mods that are on (Nexus ids, files, versions, names; and, if the player
// ticks it, each mod's settings file) to finepointinteractive.com, which answers a short code (FM-XXXXXX). "Use a share
// code" reads that list back, shows what this player has and lacks, and installs the rest through the usual Nexus
// downloads (with the mods they need). No files are kept anywhere but Nexus.
//
// The update guard: Steam updates Dirt Town under the player. Foreman reads the build id inside dirttown.exe on disk,
// and when it differs from the build the player last confirmed, it shows how each mod that is on does on the new build:
// what other Foreman players' last starts on it say (counts only, from finepointinteractive.com) and what this PC's last
// start said. It switches off the ones that fail only when the player clicks for it.
//
// Steam Workshop mods (staging2 on) go in both as "workshop:<item>": a share code lists them for the friend to
// subscribe to on Steam (Foreman opens each item's page), and the guard shows how they do on the new build.
#include "manager.h"

#include "http.h"
#include "json.h"
#include "i18n.h"
#include "util.h"

#include <windows.h>

#include <algorithm>

namespace dtmm {

static std::string SiteUrl(const std::string& path) {
    wchar_t buf[512];
    DWORD n = GetEnvironmentVariableW(L"DTMM_TELEMETRY_URL", buf, 512);   // a test server ("http://127.0.0.1:8787")
    std::string base = n && n < 512 ? U(std::wstring(buf, n)) : "https://finepointinteractive.com";
    return base + path;
}

static std::string NormalCode(std::string code) {
    std::string out;
    for (char c : code) if (isalnum((unsigned char)c)) out += (char)toupper((unsigned char)c);
    if (out.rfind("FM", 0) == 0 && out.size() == 8) out = out.substr(2);
    return out;
}

// ================================================================================================ share codes
PackState Manager::Pack() const { std::lock_guard<std::mutex> lk(mu_); return pack_; }

void Manager::ClosePack() {
    { std::lock_guard<std::mutex> lk(mu_); pack_ = PackState(); }
    bump();
}

void Manager::CreatePack(bool withSettings, const std::string& title) {
    { std::lock_guard<std::mutex> lk(mu_); pack_ = PackState(); pack_.state = "creating"; }
    bump();
    post(0, [this, withSettings, title] {
        Json b = Json::object();
        b.set("foremanVersion", kVersion);
        LoaderInfo li = lib_.Loader();
        if (!li.gameVersion.empty()) b.set("gameVersion", li.gameVersion);
        std::string build = GameBuildOnDisk();
        if (!build.empty()) b.set("gameBuild", build);
        if (!title.empty()) b.set("title", title);
        Json mods = Json::array();
        for (auto& m : lib_.Mods()) {
            if (m.system || !m.enabled()) continue;
            Json o = Json::object();
            o.set("folder", m.folder);
            o.set("name", m.displayName());
            if (!m.version.empty()) o.set("version", m.version);
            if (m.linked && m.nexus.modId) {
                o.set("nexusId", m.nexus.modId);
                if (m.nexus.fileId) o.set("fileId", m.nexus.fileId);
            }
            std::string ini;
            if (withSettings && !m.configIni.empty() && ReadFileText(m.configIni, ini) && ini.size() < 16384) o.set("settings", ini);
            mods.push(o);
        }
        for (auto& g : lib_.GameMods()) {
            if (g.source != GameMod::Workshop || !g.on || !g.workshopItem) continue;
            Json o = Json::object();
            o.set("folder", g.key());
            o.set("name", g.displayName());
            if (!g.version.empty()) o.set("version", g.version);
            mods.push(o);
        }
        std::string err;
        std::string code;
        if (!mods.size()) err = "No mods are switched on to share.";
        else {
            b.set("mods", mods);
            HttpResponse r = HttpRequest("POST", SiteUrl("/api/foreman/packs"), {{"Content-Type", "application/json"}}, b.dump(), 15000);
            Json j = Json::parse(r.body);
            if (r.ok() && j["code"].isString()) code = j["code"].str();
            else err = r.status ? Fmt(TR("finepointinteractive.com answered: %s"), j["error"].str(Fmt("HTTP %d", r.status)).c_str()) : Fmt(TR("No connection: %s"), r.error.c_str());
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            pack_.state = code.empty() ? "failed" : "created";
            pack_.code = code.empty() ? "" : "FM-" + code;
            pack_.error = err;
        }
        if (!code.empty()) Log("share code FM-%s made (%zu mods%s)", code.c_str(), mods.size(), withSettings ? ", with settings" : "");
        bump();
    });
}

void Manager::LoadPack(const std::string& raw) {
    std::string code = NormalCode(raw);
    { std::lock_guard<std::mutex> lk(mu_); pack_ = PackState(); pack_.state = "loading"; pack_.code = "FM-" + code; }
    bump();
    post(0, [this, code] {
        PackState p;
        p.code = "FM-" + code;
        if (code.size() != 6) { p.state = "failed"; p.error = "A share code has 6 letters and digits after FM-."; }
        else {
            HttpResponse r = HttpRequest("GET", SiteUrl("/api/foreman/packs/" + code), {}, "", 15000);
            Json j = Json::parse(r.body);
            if (r.status == 404) { p.state = "failed"; p.error = "There is no setup with this code. Check it for typos."; }
            else if (!r.ok() || !j["pack"].isObject()) { p.state = "failed"; p.error = r.status ? Fmt("finepointinteractive.com answered HTTP %d.", r.status) : Fmt(TR("No connection: %s"), r.error.c_str()); }
            else {
                const Json& pk = j["pack"];
                p.state = "ready";
                p.game = pk["game"].str();
                p.build = pk["build"].str();
                p.title = pk["title"].str();
                p.uses = j["uses"].i32();
                auto mine = lib_.Mods();
                auto games = lib_.GameMods();
                std::set<std::string> matched;
                for (auto& o : pk["mods"].items()) {
                    PackEntry e;
                    e.folder = o["folder"].str();
                    e.name = o["name"].str(e.folder);
                    e.version = o["version"].str();
                    e.nexusId = o["nexusId"].i32();
                    e.fileId = o["fileId"].i32();
                    e.settings = o["settings"].str();
                    if (StartsWith(e.folder, "workshop:")) {
                        e.workshopItem = _strtoui64(e.folder.c_str() + 9, nullptr, 10);
                        e.settings.clear();
                        const GameMod* g = nullptr;
                        for (auto& x : games) if (x.workshopItem && x.workshopItem == e.workshopItem) { g = &x; break; }
                        if (g) {
                            matched.insert(g->key());
                            e.haveFolder = g->key();
                            e.haveVersion = g->version;
                            e.status = g->on ? PackEntry::Have : PackEntry::HaveOff;
                        } else e.status = PackEntry::Missing;
                        if (e.workshopItem) p.mods.push_back(e);
                        continue;
                    }
                    const ModEntry* have = nullptr;
                    for (auto& m : mine) if (!m.system && e.nexusId && m.linked && m.nexus.modId == e.nexusId) { have = &m; break; }
                    if (!have) for (auto& m : mine) if (!m.system && Lower(m.folder) == Lower(e.folder)) { have = &m; break; }
                    if (have) {
                        matched.insert(have->folder);
                        e.haveFolder = have->folder;
                        e.haveVersion = have->version;
                        bool sameVersion = e.version.empty() || have->version.empty() || CompareVersions(e.version, have->version) == 0;
                        e.status = !sameVersion && e.nexusId ? PackEntry::OtherVersion : (have->enabled() ? PackEntry::Have : PackEntry::HaveOff);
                    } else {
                        e.status = e.nexusId ? PackEntry::Missing : PackEntry::NotOnNexus;
                    }
                    p.mods.push_back(e);
                }
                for (auto& m : mine) if (!m.system && m.enabled() && !matched.count(m.folder)) p.extra.push_back(m.folder);
                for (auto& g : games) if (g.source == GameMod::Workshop && g.on && !matched.count(g.key())) p.extra.push_back(g.key());
            }
        }
        { std::lock_guard<std::mutex> lk(mu_); pack_ = p; }
        bump();
    });
}

void Manager::ApplyPack(bool installMissing, bool updateDifferent, bool switchOffOthers, bool applySettings) {
    PackState p = Pack();
    if (p.state != "ready") return;
    { std::lock_guard<std::mutex> lk(mu_); pack_.state = "applying"; }
    bump();
    post(0, [this, p, installMissing, updateDifferent, switchOffOthers, applySettings] {
        int installs = 0, switched = 0, settings = 0, subscribe = 0;
        for (auto& e : p.mods) {
            if (e.workshopItem) {
                // Steam Workshop: the friend subscribes on Steam (its page opens in the Steam client); on/off is the game's
                if (e.status == PackEntry::Missing && installMissing && subscribe < 12) {
                    OpenUrl("steam://url/CommunityFilePage/" + std::to_string(e.workshopItem));
                    subscribe++;
                }
                if (e.status == PackEntry::HaveOff) { SetGameModOn(e.haveFolder, true); switched++; }
                continue;
            }
            bool get = (e.status == PackEntry::Missing && installMissing) || (e.status == PackEntry::OtherVersion && updateDifferent);
            if (get && e.nexusId) {
                // the shared file when Nexus still has it, else the mod's current file
                int fileId = 0;
                if (e.fileId) {
                    std::vector<nexus::ModFile> files;
                    std::string err;
                    if (nexus::GetFiles(e.nexusId, files, &err))
                        for (auto& f : files) if (f.fileId == e.fileId) fileId = f.fileId;
                }
                Install(e.nexusId, fileId, e.status == PackEntry::OtherVersion, false, p.code);
                installs++;
            }
            if (e.status == PackEntry::HaveOff && !e.haveFolder.empty()) { SetEnabled(e.haveFolder, true); switched++; }
            if (applySettings && !e.settings.empty()) {
                std::string folder = e.haveFolder.empty() ? e.folder : e.haveFolder;
                if (folder.find_first_of("\\/:") != std::string::npos || folder.find("..") != std::string::npos) continue;
                fs::path ini = lib_.ConfigsDir() / P(folder + ".ini");
                std::error_code ec;
                fs::create_directories(lib_.ConfigsDir(), ec);
                if (fs::exists(ini, ec)) fs::copy_file(ini, P(U(ini.wstring()) + ".bak"), fs::copy_options::overwrite_existing, ec);
                if (WriteFileAtomic(ini, e.settings)) settings++;
            }
        }
        if (switchOffOthers)
            for (auto& f : p.extra) { if (StartsWith(f, "workshop:")) SetGameModOn(f, false); else SetEnabled(f, false); switched++; }
        { std::lock_guard<std::mutex> lk(mu_); pack_.state = "applied"; }
        std::string what = p.code + ": " + Fmt(TRN("%d download started", "%d downloads started", installs), installs);
        if (switched) what += ", " + Fmt(TRN("%d mod switched", "%d mods switched", switched), switched);
        if (settings) what += ", " + Fmt(TRN("settings of %d mod copied", "settings of %d mods copied", settings), settings);
        if (subscribe) what += ", " + Fmt(TRN("%d Steam Workshop page opened: subscribe there", "%d Steam Workshop pages opened: subscribe there", subscribe), subscribe);
        Notify(1, what + (installs ? std::string(". ") + TR("Click \"Manual download\" on each Nexus page that opens.") : std::string(".")));
        Log("share code %s used: %d installs, %d switched, %d settings", p.code.c_str(), installs, switched, settings);
        bump();
    });
}

// ================================================================================================ the update guard
// "--version\0" "<12 hex digits>\0" "0.2.0\0" in the exe's data (the same place the loader reads it)
std::string Manager::GameBuildOnDisk() {
    fs::path exe = lib_.GameDir() / L"dirttown.exe";
    std::error_code ec;
    auto size = fs::file_size(exe, ec);
    if (ec) return "";
    auto stamp = (int64_t)fs::last_write_time(exe, ec).time_since_epoch().count() ^ (int64_t)size;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stamp == diskBuildStamp_) return diskBuild_;
    }
    std::vector<uint8_t> data;
    std::string build;
    if (ReadFileBytes(exe, data)) {
        static const char key[] = "--version";
        for (size_t i = 0; i + sizeof key + 13 < data.size(); i++) {
            if (data[i] != '-' || memcmp(data.data() + i, key, sizeof key) != 0) continue;
            const char* id = (const char*)data.data() + i + sizeof key;
            bool hex = strnlen(id, 13) == 12;
            for (int k = 0; hex && k < 12; k++) hex = isxdigit((unsigned char)id[k]) != 0;
            if (hex) { build = Lower(std::string(id, 12)); break; }
        }
    }
    std::lock_guard<std::mutex> lk(mu_);
    diskBuild_ = build;
    diskBuildStamp_ = stamp;
    return build;
}

GuardState Manager::Guard() const { std::lock_guard<std::mutex> lk(mu_); return guard_; }

// every few minutes from the ticker (and right after start): has Steam changed the game?
void Manager::checkGuard() {
    if (!lib_.Valid()) return;
    std::string build = GameBuildOnDisk();
    if (build.empty()) return;
    Settings s = GetSettings();
    if (s.knownGameBuild.empty()) {               // the first time: this build is the known one
        UpdateSettings([&](Settings& x) { x.knownGameBuild = build; });
        return;
    }
    if (!s.guardEnabled || Lower(s.knownGameBuild) == build) {
        bool was;
        { std::lock_guard<std::mutex> lk(mu_); was = guard_.active; guard_ = GuardState(); }
        if (was) bump();
        return;
    }
    bool fresh;
    {
        std::lock_guard<std::mutex> lk(mu_);
        fresh = !guard_.active || guard_.toBuild != build;
        if (fresh) { guard_ = GuardState(); guard_.active = true; guard_.fromBuild = Lower(s.knownGameBuild); guard_.toBuild = build; }
    }
    if (fresh) {
        Log("update guard: the game changed from %s to %s", s.knownGameBuild.c_str(), build.c_str());
        Notify(2, "Dirt Town has updated. Foreman is checking how your mods do on the new version: see Installed.");
    }
    fetchGuard(build);
}

void Manager::RefreshGuard() { post(0, [this] { std::string b = GameBuildOnDisk(); if (!b.empty()) fetchGuard(b); }); }

void Manager::fetchGuard(const std::string& build) {
    { std::lock_guard<std::mutex> lk(mu_); guard_.loading = true; }
    bump();
    HttpResponse r = HttpRequest("GET", SiteUrl("/api/foreman/modhealth?build=" + build), {}, "", 15000);
    Json j = Json::parse(r.body);
    LoaderInfo li = lib_.Loader();
    bool startedOnIt = Lower(li.gameBuild) == build;
    std::vector<GuardRow> rows;
    for (auto& m : lib_.Mods()) {
        if (m.system || !m.enabled()) continue;
        GuardRow row;
        row.folder = m.folder;
        row.name = m.displayName();
        row.version = m.version;
        for (auto& h : j["mods"].items()) {
            bool same = (m.linked && m.nexus.modId && h["nexusId"].i32() == m.nexus.modId) || Lower(h["folder"].str()) == Lower(m.folder);
            if (!same) continue;
            row.ok = h["ok"].i32();
            row.fail = h["fail"].i32();
            row.reason = h["reason"].str();
        }
        if (startedOnIt && m.logLevel == 3) row.local = "failed: " + m.logStatus;
        else if (startedOnIt && m.logLevel == 1) row.local = "loaded";
        row.suggestOff = StartsWith(row.local, "failed") || (row.local.empty() && row.fail > 0 && row.fail > row.ok);
        rows.push_back(row);
    }
    // Steam Workshop mods that are on (what the game's own log said at its last start)
    for (auto& g : lib_.GameMods()) {
        if (g.source != GameMod::Workshop || !g.on || !g.workshopItem) continue;
        GuardRow row;
        row.folder = g.key();
        row.name = g.displayName() + " (Steam Workshop)";
        row.version = g.version;
        for (auto& h : j["mods"].items()) {
            if (h["folder"].str() != row.folder) continue;
            row.ok = h["ok"].i32();
            row.fail = h["fail"].i32();
            row.reason = h["reason"].str();
        }
        if (startedOnIt && g.level == 3) row.local = "failed: " + g.status;
        else if (startedOnIt && g.level == 1) row.local = "loaded";
        row.suggestOff = StartsWith(row.local, "failed") || (row.local.empty() && row.fail > 0 && row.fail > row.ok);
        rows.push_back(row);
    }
    std::sort(rows.begin(), rows.end(), [](const GuardRow& a, const GuardRow& b) {
        if (a.suggestOff != b.suggestOff) return a.suggestOff;
        return Lower(a.name) < Lower(b.name);
    });
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (guard_.toBuild == build) {
            guard_.rows = rows;
            guard_.loading = false;
            guard_.fetchedAt = NowUnix();
            guard_.error = r.ok() ? "" : (r.status ? Fmt("Reports could not be read (HTTP %d).", r.status) : "No connection: reports from other players are not shown.");
        }
    }
    bump();
}

int Manager::GuardSwitchOffFailing() {
    GuardState g = Guard();
    int n = 0;
    for (auto& r : g.rows) {
        if (!r.suggestOff) continue;
        if (StartsWith(r.folder, "workshop:")) SetGameModOn(r.folder, false); else SetEnabled(r.folder, false);
        n++;
    }
    if (n) {
        Notify(1, Fmt(TRN("Switched off %d mod that does not work on this Dirt Town version. Switch it on again in Installed once it is updated.",
                          "Switched off %d mods that do not work on this Dirt Town version. Switch them on again in Installed once they are updated.", n), n));
    }
    return n;
}

void Manager::DismissGuard() {
    GuardState g = Guard();
    if (!g.toBuild.empty()) UpdateSettings([&](Settings& s) { s.knownGameBuild = g.toBuild; });
    { std::lock_guard<std::mutex> lk(mu_); guard_ = GuardState(); }
    bump();
}

}  // namespace dtmm

// The game's own mods: what Dirt Town's Mods page lists, Steam Workshop mods included, and its On/Off switch.
//
// From staging2 (3c3449b46d64) on, Dirt Town:
//   - reads mods from %APPDATA%\Dirt Town\<id>\mods\<folder> and from \workshop-mods\<item>, its snapshots of the
//     Steam Workshop items the player subscribed to (each with a workshop.toml: item, version, hash);
//   - keeps the Mods page's On/Off in <profile>\settings.machine.toml as [[mod_off]] id = '<mod id>' tables, read
//     at its start and written back whenever a setting changes;
//   - lets a mod.toml name the mods it needs: [[requires]] id = "<mod id>";
//   - logs each mod in %APPDATA%\Dirt Town\dirttown.log: "mod: loaded '<id>' <version> from <path>",
//     "mod: refused <what>: <why>", "mod: '<id>' switched off", "workshop mod <item> refused: <why>".
// The public build (0.2.0 5c25db8fe242) has none of this: ReadGameFeatures says so and the rest stays off.
#include "i18n.h"
#include "modlib.h"
#include "util.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <set>

namespace dtmm {

std::string GameMod::key() const { return workshopItem ? "workshop:" + std::to_string(workshopItem) : "game:" + id; }
std::string GameMod::steamUrl() const {
    return workshopItem ? "https://steamcommunity.com/sharedfiles/filedetails/?id=" + std::to_string(workshopItem) : "";
}

// ------------------------------------------------------------------------------------------------ the game build
GameFeatures ReadGameFeatures(const fs::path& gameDir) {
    static std::mutex mu;
    static int64_t lastStamp = 0;
    static fs::path lastExe;
    static GameFeatures last;
    fs::path exe = gameDir / L"dirttown.exe";
    std::error_code ec;
    auto size = fs::file_size(exe, ec);
    if (ec) return {};
    int64_t stamp = (int64_t)fs::last_write_time(exe, ec).time_since_epoch().count() ^ (int64_t)size;
    {
        std::lock_guard<std::mutex> lk(mu);
        if (stamp == lastStamp && exe == lastExe) return last;
    }
    std::string data;
    GameFeatures f;
    if (ReadFileText(exe, data)) {
        f.modOff = data.find(std::string("\n[[mod_off]]\nid = ")) != std::string::npos;
        f.workshop = data.find(std::string("/workshop-mods\0", 15)) != std::string::npos;
        f.needs = data.find(std::string("[[requires]] id")) != std::string::npos;
    }
    Log("game: Mods page On/Off %s, Workshop mods %s, [[requires]] %s", f.modOff ? "yes" : "no", f.workshop ? "yes" : "no",
        f.needs ? "yes" : "no");
    std::lock_guard<std::mutex> lk(mu);
    lastStamp = stamp; lastExe = exe; last = f;
    return f;
}

static fs::path DirtTownRoaming() {
    wchar_t* roaming = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) return {};
    fs::path base = fs::path(roaming) / L"Dirt Town";
    CoTaskMemFree(roaming);
    return base;
}

fs::path FindGameProfile() {
    std::error_code ec;
    fs::path best;
    int64_t bestTime = -1;
    for (auto& e : fs::directory_iterator(DirtTownRoaming(), ec)) {
        if (!e.is_directory(ec)) continue;
        fs::path p = e.path();
        if (!fs::exists(p / L"player", ec) && !fs::exists(p / L"saves", ec) && !fs::exists(p / L"mods", ec)) continue;
        int64_t t = 0;
        for (const wchar_t* f : {L"settings.machine.toml", L"imgui.ini"}) {
            auto w = fs::last_write_time(p / f, ec);
            if (!ec) t = std::max<int64_t>(t, (int64_t)w.time_since_epoch().count());
        }
        if (t > bestTime) { bestTime = t; best = p; }
    }
    return best;
}

// ------------------------------------------------------------------------------------------------ toml bits
static std::string Unquote(const std::string& v) {
    std::string s = Trim(v);
    size_t h = std::string::npos;
    if (!s.empty() && (s[0] == '"' || s[0] == '\'')) {
        size_t e = s.find(s[0], 1);
        return s.substr(1, e == std::string::npos ? std::string::npos : e - 1);
    }
    if ((h = s.find('#')) != std::string::npos) s = Trim(s.substr(0, h));
    return s;
}

std::vector<std::string> TomlRequires(const std::string& text) {
    std::vector<std::string> out;
    bool in = false;
    for (auto& raw : Split(Replace(text, "\r", ""), '\n')) {
        std::string l = Trim(raw);
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') { in = StartsWith(l, "[[requires]]"); continue; }
        if (!in) continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos || Trim(l.substr(0, eq)) != "id") continue;
        std::string id = Unquote(l.substr(eq + 1));
        if (!id.empty() && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    }
    return out;
}

// The [[mod_off]] tables as the game writes them: "[[mod_off]]" on its own line, then "id = '<id>'".
static std::set<std::string> ModOffIds(const std::string& text) {
    std::set<std::string> ids;
    bool in = false;
    for (auto& raw : Split(Replace(text, "\r", ""), '\n')) {
        std::string l = Trim(raw);
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') { in = l == "[[mod_off]]"; continue; }
        size_t eq = l.find('=');
        if (in && eq != std::string::npos && Trim(l.substr(0, eq)) == "id") ids.insert(Unquote(l.substr(eq + 1)));
    }
    return ids;
}

std::string SetModOffText(const std::string& text, const std::string& id, bool on) {
    // drop every [[mod_off]] table of this id (the header, its keys and the blank line before it)
    auto lines = Split(Replace(text, "\r", ""), '\n');
    std::vector<std::string> keep;
    for (size_t i = 0; i < lines.size(); i++) {
        if (Trim(lines[i]) == "[[mod_off]]") {
            size_t j = i + 1;
            std::string thisId;
            bool other = false;
            for (; j < lines.size(); j++) {
                std::string l = Trim(lines[j]);
                if (!l.empty() && l[0] == '[') break;
                size_t eq = l.find('=');
                if (eq == std::string::npos) continue;
                if (Trim(l.substr(0, eq)) == "id") thisId = Unquote(l.substr(eq + 1)); else other = true;
            }
            if (thisId == id && !other) {
                while (!keep.empty() && Trim(keep.back()).empty()) keep.pop_back();
                i = j - 1;
                continue;
            }
        }
        keep.push_back(lines[i]);
    }
    while (!keep.empty() && Trim(keep.back()).empty()) keep.pop_back();
    std::string out;
    for (auto& l : keep) out += l + "\n";
    if (!on) {
        bool literal = id.find('\'') == std::string::npos;
        out += "\n[[mod_off]]\nid = " + (literal ? "'" + id + "'" : "\"" + Replace(Replace(id, "\\", "\\\\"), "\"", "\\\"") + "\"") + "\n";
    }
    return out;
}

bool WriteModOff(const fs::path& profile, const std::string& id, bool on, std::string* err) {
    if (profile.empty() || id.empty()) { if (err) *err = "no game profile"; return false; }
    fs::path f = profile / L"settings.machine.toml";
    std::string text;
    ReadFileText(f, text);   // missing: the game has not saved settings yet
    if (ModOffIds(text).count(id) == !on) return true;   // already so
    if (!WriteFileAtomic(f, SetModOffText(text, id, on))) { if (err) *err = "could not write " + U(f); return false; }
    Log("game mod %s switched %s in %s", id.c_str(), on ? "on" : "off", U(f).c_str());
    return true;
}

// ------------------------------------------------------------------------------------------------ the game's log
struct GameLog {
    std::map<std::string, std::string> loaded;     // id -> version
    std::map<std::string, std::string> refused;    // what (id, path or folder, lower case) -> why
    std::map<uint64_t, std::string> wsRefused;     // workshop item -> why
    std::set<std::string> off;                     // ids
    int64_t time = 0;
};

static GameLog ReadGameLog() {
    GameLog g;
    fs::path f = DirtTownRoaming() / L"dirttown.log";
    std::string text;
    if (!ReadFileText(f, text)) return g;
    std::error_code ec;
    auto w = fs::last_write_time(f, ec);
    if (!ec) g.time = (int64_t)w.time_since_epoch().count();
    for (auto& raw : Split(Replace(text, "\r", ""), '\n')) {
        std::string l = Trim(raw);
        if (StartsWith(l, "mod: loaded '")) {
            size_t e = l.find('\'', 13);
            if (e == std::string::npos) continue;
            std::string id = l.substr(13, e - 13);
            std::string rest = Trim(l.substr(e + 1));
            g.loaded[id] = rest.substr(0, rest.find(' '));
        } else if (StartsWith(l, "mod: refused ")) {
            std::string rest = l.substr(13);
            size_t c = rest.find(": ");
            std::string what = c == std::string::npos ? rest : rest.substr(0, c);
            std::string why = c == std::string::npos ? "" : rest.substr(c + 2);
            g.refused[Lower(Replace(what, "\\", "/"))] = why;
        } else if (StartsWith(l, "mod: '") && EndsWith(l, "' switched off")) {
            g.off.insert(l.substr(6, l.size() - 6 - 14));
        } else if (StartsWith(l, "workshop mod ")) {
            size_t r = l.find(" refused: ");
            if (r != std::string::npos) g.wsRefused[_strtoui64(l.c_str() + 13, nullptr, 10)] = l.substr(r + 10);
        }
    }
    return g;
}

// ------------------------------------------------------------------------------------------------ scan
static uint64_t WorkshopItemOf(const fs::path& snapshot) {
    std::string t;
    if (ReadFileText(snapshot / L"workshop.toml", t)) {
        for (auto& raw : Split(Replace(t, "\r", ""), '\n')) {
            std::string l = Trim(raw);
            size_t eq = l.find('=');
            if (eq == std::string::npos || Trim(l.substr(0, eq)) != "item") continue;
            std::string v = Unquote(l.substr(eq + 1));
            bool hex16 = v.size() == 16 && std::all_of(v.begin(), v.end(), [](char c) { return isxdigit((unsigned char)c) != 0; });
            uint64_t n = hex16 ? _strtoui64(v.c_str(), nullptr, 16) : _strtoui64(v.c_str(), nullptr, 10);
            if (StartsWith(Lower(v), "0x")) n = _strtoui64(v.c_str() + 2, nullptr, 16);
            if (n) return n;
        }
    }
    std::string name = U(snapshot.filename());
    if (!name.empty() && std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return _strtoui64(name.c_str(), nullptr, 10);
    return 0;
}

static bool ReadGameMod(const fs::path& dir, GameMod& m) {
    fs::path d = dir;
    std::error_code ec;
    if (!fs::exists(d / L"mod.toml", ec)) {   // one folder deeper (a Workshop item packed with its folder)
        d.clear();
        for (auto& s : fs::directory_iterator(dir, ec)) if (s.is_directory(ec) && fs::exists(s.path() / L"mod.toml", ec)) { d = s.path(); break; }
        if (d.empty()) return false;
    }
    std::string text;
    if (!ReadFileText(d / L"mod.toml", text)) return false;
    TomlInfo t = ParseModToml(text);
    m.path = dir;
    m.id = t.keys["id"];
    if (m.id.empty()) m.id = U(dir.filename());
    m.name = t.keys["name"];
    m.author = t.keys["author"];
    m.version = t.keys["version"];
    m.format = atoi(t.keys["format"].c_str());
    m.items = t.tableCounts["item"];
    m.needIds = TomlRequires(text);
    m.sizeBytes = DirectorySize(dir);
    return true;
}

std::vector<GameMod> ScanGameMods(const fs::path& profile, const fs::path& gameDir, std::vector<ModEntry>& foreman,
                                  const std::vector<PendingOp>& pending) {
    std::vector<GameMod> out;
    if (profile.empty()) return out;
    std::error_code ec;
    // the copies Foreman made of mods' official folders (mods\.foreman\copies.txt) and whose they are
    std::set<std::string> copies;
    {
        std::string t;
        if (ReadFileText(gameDir / L"mods" / L".foreman" / L"copies.txt", t))
            for (auto& l : Split(Replace(t, "\r", ""), '\n')) if (!Trim(l).empty()) copies.insert(Lower(Replace(Trim(l), "/", "\\")));
    }
    std::map<std::string, std::string> idToForeman;
    for (auto& f : foreman) for (auto& id : f.gameIds) idToForeman[id] = f.folder;

    for (auto& e : fs::directory_iterator(profile / L"mods", ec)) {
        if (!e.is_directory(ec)) continue;
        std::string n = U(e.path().filename());
        if (n.empty() || n[0] == '.' || n[0] == '_') continue;
        GameMod m;
        if (!ReadGameMod(e.path(), m)) continue;
        bool copy = copies.count(Lower(Replace(U(e.path()), "/", "\\"))) > 0;
        auto it = idToForeman.find(m.id);
        if (copy || it != idToForeman.end()) { m.source = GameMod::Foreman; if (it != idToForeman.end()) m.copyOf = it->second; }
        out.push_back(m);
    }
    for (auto& e : fs::directory_iterator(profile / L"workshop-mods", ec)) {
        if (!e.is_directory(ec)) continue;
        std::string n = U(e.path().filename());
        if (n.empty() || n[0] == '.') continue;
        GameMod m;
        if (!ReadGameMod(e.path(), m)) continue;
        m.source = GameMod::Workshop;
        m.workshopItem = WorkshopItemOf(e.path());
        out.push_back(m);
    }

    // On/Off: the game's list, then the switches that wait for the game to close
    std::string settings;
    ReadFileText(profile / L"settings.machine.toml", settings);
    std::set<std::string> off = ModOffIds(settings);
    std::map<std::string, bool> waits;
    for (auto& p : pending) if (p.op == "game_mod") waits[p.from] = p.to == "on";
    GameLog log = ReadGameLog();
    for (auto& m : out) {
        m.on = !off.count(m.id);
        auto w = waits.find(m.id);
        if (w != waits.end()) { m.on = w->second; m.switchWaits = true; }
        // what the game's last start said
        std::string why;
        auto r = log.refused.find(Lower(m.id));
        if (r == log.refused.end()) r = log.refused.find(Lower(Replace(U(m.path), "\\", "/")));
        if (r == log.refused.end()) r = log.refused.find(Lower(U(m.path.filename())));
        if (r != log.refused.end()) why = r->second;
        if (m.workshopItem && log.wsRefused.count(m.workshopItem)) why = log.wsRefused[m.workshopItem];
        if (log.loaded.count(m.id)) { m.status = "loaded"; m.level = 1; }
        else if (!why.empty()) { m.status = "not loaded: " + why; m.level = 3; }
        else if (log.off.count(m.id)) m.status = "switched off";
        else if (log.time) m.status = m.on ? "loads at the next game start" : "";
    }
    // [[requires]]: met by a mod the game has that is on
    std::set<std::string> onIds;
    for (auto& m : out) if (m.on) onIds.insert(m.id);
    for (auto& m : out) {
        if (!m.on) continue;
        for (auto& r : m.needIds) if (!onIds.count(r)) m.missing.push_back(r);
    }
    // Foreman's mods whose copies the game switched off
    for (auto& f : foreman)
        for (auto& id : f.gameIds) if (off.count(id) && !(waits.count(id) && waits[id])) f.gameOff = true;

    std::sort(out.begin(), out.end(), [](const GameMod& a, const GameMod& b) {
        if (a.source != b.source) return a.source == GameMod::Workshop;
        return Lower(a.displayName()) < Lower(b.displayName());
    });
    return out;
}

// ------------------------------------------------------------------------------------------------ ModLibrary
std::vector<GameMod> ModLibrary::GameMods() const { std::lock_guard<std::mutex> lk(mu_); return gameMods_; }
GameFeatures ModLibrary::Features() const { std::lock_guard<std::mutex> lk(mu_); return features_; }
fs::path ModLibrary::GameProfile() const { std::lock_guard<std::mutex> lk(mu_); return profile_; }
bool ModLibrary::FindGameMod(const std::string& key, GameMod& out) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& m : gameMods_) if (m.key() == key || m.id == key) { out = m; return true; }
    return false;
}

bool ModLibrary::SetGameModOn(const std::string& id, bool on, bool gameRunning, std::string* msg) {
    fs::path profile = GameProfile();
    GameFeatures f = Features();
    if (!f.modOff) { if (msg) *msg = "This Dirt Town version has no On/Off switch for its mods."; return false; }
    if (profile.empty()) { if (msg) *msg = "Dirt Town's player folder was not found. Start the game once."; return false; }
    std::string err;
    if (!WriteModOff(profile, id, on, &err)) { if (msg) *msg = Fmt(TR("Could not switch it: %s"), err.c_str()); return false; }
    GameMod m;
    std::string name = FindGameMod(id, m) ? m.displayName() : id;
    if (gameRunning) {
        // the game writes its settings back on its own: write it again once it has closed
        {
            std::lock_guard<std::mutex> lk(mu_);
            pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const PendingOp& o) { return o.op == "game_mod" && o.from == id; }), pending_.end());
        }
        queue({"game_mod", id, on ? "on" : "off", U(profile)});
        if (msg) *msg = Fmt(TR(on ? "%s is on from the next game start (or use the game's Mods page to change it now)." : "%s is off from the next game start (or use the game's Mods page to change it now)."), name.c_str());
    } else if (msg) *msg = Fmt(TR(on ? "%s is on." : "%s is off."), name.c_str());
    Scan();
    return true;
}

}  // namespace dtmm

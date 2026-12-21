#include "modlib.h"
#include "util.h"
#include "i18n.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <set>

namespace dtmm {

// ================================================================================================ mod.toml
static std::string TomlUnquote(const std::string& v) {
    std::string s = Trim(v);
    if (s.size() >= 2 && s[0] == '"') {
        std::string out;
        for (size_t i = 1; i < s.size(); i++) {
            char c = s[i];
            if (c == '"') break;
            if (c == '\\' && i + 1 < s.size()) {
                char e = s[++i];
                if (e == 'n') out += '\n'; else if (e == 't') out += '\t'; else out += e;
                continue;
            }
            out += c;
        }
        return out;
    }
    if (s.size() >= 2 && s[0] == '\'') {
        size_t e = s.find('\'', 1);
        return s.substr(1, e == std::string::npos ? std::string::npos : e - 1);
    }
    // bare value: cut a trailing comment
    size_t h = s.find('#');
    if (h != std::string::npos) s = Trim(s.substr(0, h));
    return s;
}

TomlInfo ParseModToml(const std::string& text) {
    TomlInfo t;
    t.ok = true;
    bool topLevel = true;
    auto lines = Split(text, '\n');
    for (size_t li = 0; li < lines.size(); li++) {
        std::string line = Trim(lines[li]);
        if (line.empty() || line[0] == '#') continue;
        if (StartsWith(line, "[[")) {
            size_t e = line.find("]]");
            if (e == std::string::npos) { t.ok = false; t.error = Fmt("line %zu: a [[table]] without ]]", li + 1); continue; }
            t.tableCounts[Trim(line.substr(2, e - 2))]++;
            topLevel = false;
            continue;
        }
        if (line[0] == '[') { topLevel = false; continue; }
        if (!topLevel) continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) { t.ok = false; t.error = Fmt("line %zu: no '='", li + 1); continue; }
        std::string key = TomlUnquote(Trim(line.substr(0, eq)));
        std::string val = Trim(line.substr(eq + 1));
        if (!val.empty() && val[0] == '[') {
            // an array: may run over several lines
            std::string raw = val;
            int depth = 0; bool inStr = false;
            auto scan = [&](const std::string& s) {
                for (size_t i = 0; i < s.size(); i++) {
                    char c = s[i];
                    if (inStr) { if (c == '\\') i++; else if (c == '"') inStr = false; continue; }
                    if (c == '"') inStr = true;
                    else if (c == '[') depth++;
                    else if (c == ']') depth--;
                    else if (c == '#') break;
                }
            };
            scan(val);
            while (depth > 0 && li + 1 < lines.size()) { li++; raw += "\n" + lines[li]; scan(lines[li]); }
            t.keys[key] = raw;
        } else if (StartsWith(val, "\"\"\"")) {
            std::string raw = val.substr(3);
            while (raw.find("\"\"\"") == std::string::npos && li + 1 < lines.size()) { li++; raw += "\n" + lines[li]; }
            size_t e = raw.find("\"\"\"");
            t.keys[key] = Trim(raw.substr(0, e));
        } else {
            t.keys[key] = TomlUnquote(val);
        }
    }
    return t;
}

std::vector<std::string> TomlStringArray(const std::string& raw) {
    std::vector<std::string> out;
    bool inStr = false; std::string cur; char q = 0;
    for (size_t i = 0; i < raw.size(); i++) {
        char c = raw[i];
        if (inStr) {
            if (c == '\\' && q == '"' && i + 1 < raw.size()) { cur += raw[++i]; continue; }
            if (c == q) { out.push_back(cur); cur.clear(); inStr = false; continue; }
            cur += c;
        } else if (c == '"' || c == '\'') { inStr = true; q = c; }
        else if (c == '#') { while (i < raw.size() && raw[i] != '\n') i++; }
    }
    return out;
}

std::string SetTomlEnabled(const std::string& text, bool enabled) {
    auto lines = Split(text, '\n');
    std::string val = enabled ? "true" : "false";
    int firstTable = -1;
    for (size_t i = 0; i < lines.size(); i++) {
        std::string t = Trim(lines[i]);
        if (!t.empty() && t[0] == '[') { firstTable = (int)i; break; }
        if (StartsWith(t, "enabled") ) {
            std::string rest = Trim(t.substr(7));
            if (!rest.empty() && rest[0] == '=') {
                bool cr = !lines[i].empty() && lines[i].back() == '\r';
                lines[i] = "enabled = " + val + (cr ? "\r" : "");
                std::string out;
                for (size_t j = 0; j < lines.size(); j++) { if (j) out += '\n'; out += lines[j]; }
                return out;
            }
        }
    }
    // no enabled line: add one before the first table (or at the end)
    bool crlf = text.find("\r\n") != std::string::npos;
    std::string ins = "enabled = " + val + (crlf ? "\r" : "");
    if (firstTable < 0) {
        std::string out = text;
        if (!out.empty() && out.back() != '\n') out += crlf ? "\r\n" : "\n";
        return out + ins + "\n";
    }
    // put it after the last top-level key line before the table
    int at = firstTable;
    while (at > 0 && (Trim(lines[at - 1]).empty() || Trim(lines[at - 1])[0] == '#')) at--;
    lines.insert(lines.begin() + at, ins);
    std::string out;
    for (size_t j = 0; j < lines.size(); j++) { if (j) out += '\n'; out += lines[j]; }
    return out;
}

// ================================================================================================ archive plans
static bool HasTopDll(const fs::path& dir) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string n = Lower(U(e.path().filename()));
        if (EndsWith(n, ".dll") && n != "version.dll") return true;
    }
    return false;
}
static bool IsModFolder(const fs::path& dir) {
    std::error_code ec;
    return fs::is_regular_file(dir / L"mod.toml", ec) || fs::is_directory(dir / L"override", ec) ||
           fs::is_directory(dir / L"sites", ec) || HasTopDll(dir);
}
static bool LooksLikeLoaderDll(const fs::path& dll) {
    std::string prod = Lower(FileProductName(dll));
    if (prod.find("mod loader") != std::string::npos) return true;
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(dll, bytes)) return false;
    static const char kExport[] = "ModLoaderApi";
    return std::search(bytes.begin(), bytes.end(), kExport, kExport + sizeof kExport - 1) != bytes.end();
}

ArchivePlan PlanArchive(const fs::path& staged, const std::string& suggestedName) {
    ArchivePlan plan;
    std::error_code ec;
    // the loader: version.dll at the root, or in a single top folder
    fs::path root = staged;
    {
        std::vector<fs::path> dirs; int files = 0;
        for (auto& e : fs::directory_iterator(staged, ec)) {
            if (e.is_directory(ec)) dirs.push_back(e.path()); else files++;
        }
        if (files == 0 && dirs.size() == 1 && !IsModFolder(dirs[0]) && fs::is_regular_file(dirs[0] / L"version.dll", ec)) root = dirs[0];
    }
    if (fs::is_regular_file(root / L"version.dll", ec) && LooksLikeLoaderDll(root / L"version.dll")) {
        plan.hasLoader = true;
        plan.loaderRoot = root;
    }
    std::function<void(const fs::path&, int)> walk = [&](const fs::path& dir, int depth) {
        if (depth > 5) return;
        std::string dn = Lower(U(dir.filename()));
        if (plan.hasLoader && (dn == "mod_loader" || dn == ".cache" || dn == ".unpacked" || dn == ".manager")) return;
        bool isRoot = dir == staged || dir == root;
        if (!(isRoot && plan.hasLoader) && IsModFolder(dir)) {
            std::string name = (dir == staged || (dir == root && root != staged)) ? suggestedName : U(dir.filename());
            if (dir == root && root != staged && !suggestedName.empty()) name = U(dir.filename());
            plan.mods.push_back({dir, SanitizeFolderName(name), false});
            return;
        }
        std::vector<fs::path> subs;
        for (auto& e : fs::directory_iterator(dir, ec)) if (e.is_directory(ec)) subs.push_back(e.path());
        std::sort(subs.begin(), subs.end());
        for (auto& s : subs) {
            std::string n = Lower(U(s.filename()));
            if (n == "docs" || n == "__macosx") continue;
            walk(s, depth + 1);
        }
    };
    walk(staged, 0);
    // a mod folder that is only "parked" in the archive (_name) keeps its real name
    for (auto& m : plan.mods) while (!m.name.empty() && (m.name[0] == '_' || m.name[0] == '.')) m.name.erase(0, 1);
    if (plan.mods.empty()) {
        // zips inside the archive: each one is a mod as it is
        for (auto it = fs::recursive_directory_iterator(staged, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file(ec) && Lower(U(it->path().extension())) == ".zip")
                plan.mods.push_back({it->path(), SanitizeFolderName(U(it->path().stem())), true});
        }
    }
    // the same name twice (two folders named "mod"): number them
    std::set<std::string> seen;
    for (auto& m : plan.mods) {
        std::string base = m.name, n = base;
        for (int i = 2; seen.count(Lower(n)); i++) n = base + "_" + std::to_string(i);
        m.name = n;
        seen.insert(Lower(n));
    }
    if (plan.mods.empty() && !plan.hasLoader) {
        bool data = false;
        for (auto it = fs::recursive_directory_iterator(staged, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::string ext = Lower(U(it->path().extension()));
            if (ext == ".toml" || ext == ".mesh" || ext == ".luau") { data = true; break; }
        }
        plan.error = data ? "This download has game files but no mod.toml, so the Dirt Town Mod Loader would not read it. "
                            "Check the mod's page for install steps (it may be made for the game's own MODS menu)."
                          : "This download does not contain a Dirt Town mod (no mod.toml, override, sites or DLL).";
    }
    return plan;
}

// ================================================================================================ library
bool ModLibrary::SetGameDir(const fs::path& gameDir) {
    std::error_code ec;
    if (!fs::is_regular_file(gameDir / L"dirttown.exe", ec)) return false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        game_ = gameDir;
        fs::create_directories(DataDir(), ec);
    }
    loadLinks();
    loadPending();
    Scan();
    return true;
}

std::string ModLibrary::rel(const fs::path& p) const {
    std::error_code ec;
    auto r = fs::relative(p, game_, ec);
    return ec ? U(p) : U(r.generic_wstring());
}
fs::path ModLibrary::abs(const std::string& r) const {
    fs::path p = P(r);
    return p.is_absolute() ? p : game_ / p;
}

void ModLibrary::loadLinks() {
    std::string text;
    std::map<std::string, NexusLink> links;
    if (ReadFileText(DataDir() / L"installed.json", text)) {
        Json j = Json::parse(text);
        for (auto& kv : j["mods"].members()) {
            const Json& m = kv.second;
            NexusLink l;
            l.modId = m["modId"].i32(); l.fileId = m["fileId"].i32();
            l.version = m["version"].str(); l.fileName = m["fileName"].str(); l.modName = m["modName"].str();
            l.installedAt = m["installedAt"].i64(); l.fileDate = m["fileDate"].i64();
            l.autoUpdate = m["autoUpdate"].boolean(true); l.archive = m["archive"].str();
            if (l.modId > 0) links[kv.first] = l;
        }
    }
    std::lock_guard<std::mutex> lk(mu_);
    links_ = links;
}
void ModLibrary::saveLinks() {
    Json j = Json::object();
    j.set("format", 1);
    Json& mods = j.at("mods");
    mods = Json::object();
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& kv : links_) {
            const NexusLink& l = kv.second;
            Json m = Json::object();
            m.set("modId", l.modId); m.set("fileId", l.fileId); m.set("version", l.version); m.set("fileName", l.fileName);
            m.set("modName", l.modName); m.set("installedAt", l.installedAt); m.set("fileDate", l.fileDate);
            m.set("autoUpdate", l.autoUpdate); m.set("archive", l.archive);
            mods.set(kv.first, m);
        }
    }
    WriteFileAtomic(DataDir() / L"installed.json", j.dump(true));
}
void ModLibrary::loadPending() {
    std::string text;
    std::vector<PendingOp> ops;
    if (ReadFileText(DataDir() / L"pending.json", text)) {
        Json j = Json::parse(text);
        for (auto& o : j["ops"].items()) ops.push_back({o["op"].str(), o["from"].str(), o["to"].str(), o["note"].str()});
    }
    std::lock_guard<std::mutex> lk(mu_);
    pending_ = ops;
}
void ModLibrary::savePending() {
    Json j = Json::object();
    Json& ops = j.at("ops");
    ops = Json::array();
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& o : pending_) {
            Json x = Json::object();
            x.set("op", o.op); x.set("from", o.from); x.set("to", o.to); x.set("note", o.note);
            ops.push(x);
        }
    }
    std::error_code ec;
    if (ops.size() == 0) { fs::remove(DataDir() / L"pending.json", ec); return; }
    WriteFileAtomic(DataDir() / L"pending.json", j.dump(true));
}
void ModLibrary::queue(const PendingOp& op) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        pending_.push_back(op);
    }
    savePending();
    Log("queued for the next game start: %s %s -> %s (%s)", op.op.c_str(), op.from.c_str(), op.to.c_str(), op.note.c_str());
}
std::vector<PendingOp> ModLibrary::Pending() const { std::lock_guard<std::mutex> lk(mu_); return pending_; }
bool ModLibrary::HasPending() const { std::lock_guard<std::mutex> lk(mu_); return !pending_.empty(); }
void ModLibrary::ClearPending() { { std::lock_guard<std::mutex> lk(mu_); pending_.clear(); } savePending(); }

int ApplyPendingOps(const fs::path& game, std::vector<PendingOp>& ops, std::vector<std::string>* log) {
    std::vector<PendingOp> left;
    fs::path data = game / L"mods" / L".manager";
    auto abs = [&](const std::string& r) { fs::path p = P(r); return p.is_absolute() ? p : game / p; };
    for (auto& o : ops) {
        std::string err;
        bool ok = false;
        fs::path from = abs(o.from), to = o.to.empty() ? fs::path() : abs(o.to);
        std::error_code ec;
        if (o.op == "game_mod") {
            // the game's On/Off of one of its mods, written again before the game reads it
            ok = WriteModOff(P(o.note), o.from, o.to == "on", &err);
        } else if (o.op == "delete") {
            ok = !fs::exists(from, ec) || RecycleTree(from);
        } else if (o.op == "rename") {
            ok = !fs::exists(from, ec) ? fs::exists(to, ec) : MoveReplace(from, to, &err);
        } else if (o.op == "replace") {
            if (!fs::exists(from, ec)) ok = true;   // nothing staged any more
            else {
                if (fs::exists(to, ec)) {
                    fs::path bak = data / L"backups" / (to.filename().wstring() + L"-" + std::to_wstring(NowUnix()));
                    fs::create_directories(bak.parent_path(), ec);
                    if (!MoveReplace(to, bak, &err)) { left.push_back(o); if (log) log->push_back("still locked: " + o.to + " (" + err + ")"); continue; }
                }
                ok = MoveReplace(from, to, &err);
            }
        }
        if (log) log->push_back(Fmt("%s %s%s%s: %s", o.op.c_str(), o.from.c_str(), o.to.empty() ? "" : " -> ", o.to.c_str(), ok ? "done" : ("failed: " + err).c_str()));
        if (!ok) left.push_back(o);
    }
    ops = left;
    return (int)left.size();
}

int ModLibrary::ApplyPending(std::vector<std::string>* log) {
    std::vector<PendingOp> ops = Pending();
    std::vector<std::string> lines;
    ApplyPendingOps(game_, ops, &lines);
    for (auto& l : lines) Log("pending %s", l.c_str());
    if (log) log->insert(log->end(), lines.begin(), lines.end());
    {
        std::lock_guard<std::mutex> lk(mu_);
        pending_ = ops;
    }
    savePending();
    Scan();
    return (int)ops.size();
}

bool ReplaceInUse(const fs::path& src, const fs::path& dst, const fs::path& trashDir, std::string* err) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
    DWORD e = GetLastError();
    if (!IsLockedError(e) && e != ERROR_ACCESS_DENIED) { if (err) *err = Fmt("Windows error %lu", e); return false; }
    // a loaded DLL can't be overwritten, but it can be renamed: move it aside (it is deleted at the next game start)
    fs::create_directories(trashDir, ec);
    static std::atomic<int> n{0};
    fs::path aside = trashDir / (dst.filename().wstring() + L"-" + std::to_wstring(NowUnix()) + L"-" + std::to_wstring(++n));
    if (!MoveFileExW(dst.c_str(), aside.c_str(), 0)) { if (err) *err = Fmt("in use (Windows error %lu)", GetLastError()); return false; }
    if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
    e = GetLastError();
    MoveFileExW(aside.c_str(), dst.c_str(), 0);   // put the old one back
    if (err) *err = Fmt("Windows error %lu", e);
    return false;
}

void EmptyTrash(const fs::path& game) {
    std::error_code ec;
    fs::path trash = game / L"mods" / L".manager" / L"trash";
    if (!fs::is_directory(trash, ec)) return;
    for (auto& e : fs::directory_iterator(trash, ec)) RemoveTree(e.path());
}

bool ModLibrary::renameOrQueue(const fs::path& from, const fs::path& to, bool gameRunning, std::string* msg, bool* queued) {
    if (queued) *queued = false;
    std::error_code ec;
    if (fs::exists(to, ec)) { if (msg) *msg = Fmt(TR("There is already a mod named %s."), U(to.filename()).c_str()); return false; }
    if (MoveFileExW(from.c_str(), to.c_str(), 0)) return true;
    DWORD e = GetLastError();
    if (gameRunning && IsLockedError(e)) {
        queue({"rename", rel(from), rel(to), "files in use by the game"});
        if (queued) *queued = true;
        return true;
    }
    if (msg) *msg = Fmt("Could not rename %s (Windows error %lu).", U(from.filename()).c_str(), e);
    return false;
}
bool ModLibrary::deleteOrQueue(const fs::path& p, bool gameRunning, std::string* msg, bool* queued) {
    if (queued) *queued = false;
    // try to move it out of the way first: a locked DLL makes the move fail without deleting half of it
    fs::path trash = DataDir() / L"trash" / (p.filename().wstring() + L"-" + std::to_wstring(NowUnix()));
    std::error_code ec;
    fs::create_directories(trash.parent_path(), ec);
    if (MoveFileExW(p.c_str(), trash.c_str(), 0)) {
        if (!RecycleTree(trash)) RemoveTree(trash);
        return true;
    }
    DWORD e = GetLastError();
    if (gameRunning && IsLockedError(e)) {
        queue({"delete", rel(p), "", "files in use by the game"});
        if (queued) *queued = true;
        return true;
    }
    if (RecycleTree(p)) return true;
    if (msg) *msg = Fmt("Could not remove %s (Windows error %lu).", U(p.filename()).c_str(), e);
    return false;
}

// ------------------------------------------------------------------------------------------------ scan
namespace {

struct LogData {
    int64_t time = 0;
    std::string loaderVersion, gameVersion, gameBuild, branch;
    std::map<std::string, std::vector<std::string>> byFolder;   // lower-case folder -> lines
    std::map<std::string, std::vector<std::string>> byName;     // lower-case display name -> "kit mod" lines
    std::set<std::string> seenFolders, codeLoaded;
    std::vector<std::string> notices;
    bool crashed = false;
    std::string crashLine;
    bool frameEvents = false, fileOverrides = false;
};

bool IsLogLineStart(const std::string& l) {
    static const char* pre[] = {"mod ", "kit", "luau", "game", "mod_configs", "file reader", "spawner", "code mod", "notice for", "mod_loader",
                                "CONFLICT", "CRASH", "  machines/", "  ui/", "Dirt Town Mod Loader"};
    for (auto p : pre) if (StartsWith(l, p)) return true;
    // "<folder>: text" lines of code mods
    size_t c = l.find(": ");
    if (c != std::string::npos && c < 40) {
        bool word = true;
        for (size_t i = 0; i < c; i++) { char ch = l[i]; if (!(isalnum((unsigned char)ch) || ch == '_' || ch == '-' || ch == ' ' || ch == '.')) { word = false; break; } }
        if (word && islower((unsigned char)l[0])) return true;
    }
    return false;
}

LogData ReadLoaderLog(const fs::path& log) {
    LogData d;
    std::string text;
    if (!ReadFileText(log, text)) return d;
    std::error_code ec;
    auto ft = fs::last_write_time(log, ec);
    if (!ec) d.time = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(ft).time_since_epoch()).count();
    auto lines = Split(Replace(text, "\r", ""), '\n');
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string& l = lines[i];
        if (i == 0 && (StartsWith(l, "Dirt Town Mod Loader ") || StartsWith(l, "Foreman Mod Loader "))) {
            std::string v = l.substr(StartsWith(l, "Foreman") ? 19 : 21);
            d.loaderVersion = v.substr(0, v.find(','));
            continue;
        }
        if (StartsWith(l, "game UI: frame events on")) { d.frameEvents = true; continue; }
        if (StartsWith(l, "file reader hooked")) { d.fileOverrides = true; continue; }
        if (StartsWith(l, "game: Dirt Town ")) {
            // "game: Dirt Town 0.2.0 48a77946f76f, Steam branch staging, Steam build 27267753"
            auto parts = Split(l.substr(16), ',');
            auto vb = Split(Trim(parts[0]), ' ');
            if (vb.size() >= 2) { d.gameVersion = vb[0]; d.gameBuild = vb[1]; }
            for (auto& p : parts) if (StartsWith(Trim(p), "Steam branch ")) d.branch = Trim(Trim(p).substr(13));
            continue;
        }
        if (StartsWith(l, "mod folder ")) {
            std::string path = l.substr(11);
            size_t s = path.find_last_of("/\\");
            d.seenFolders.insert(Lower(s == std::string::npos ? path : path.substr(s + 1)));
            continue;
        }
        if (StartsWith(l, "code mod loaded: ")) {
            std::string path = l.substr(17);
            auto segs = Split(Replace(path, "\\", "/"), '/');
            if (segs.size() >= 2) { d.codeLoaded.insert(Lower(segs[segs.size() - 2])); d.byFolder[Lower(segs[segs.size() - 2])].push_back(l); }
            continue;
        }
        if (StartsWith(l, "CRASH")) { d.crashed = true; d.crashLine = l; continue; }
        if (StartsWith(l, "notice for the player: ")) {
            std::string n = l.substr(23);
            while (i + 1 < lines.size() && !IsLogLineStart(lines[i + 1])) { i++; n += "\n" + lines[i]; }
            d.notices.push_back(Trim(n));
            continue;
        }
        if (StartsWith(l, "kit mod ")) {
            // "kit mod Heavy haul 2.2: 45 file(s), ..." or "kit mod Heavy haul: 5 catalog entries not used: ..."
            std::string rest = l.substr(8);
            size_t c = rest.find(": ");
            if (c != std::string::npos) d.byName[Lower(rest.substr(0, c))].push_back(l);
            continue;
        }
        if (StartsWith(l, "mod ")) {
            std::string rest = l.substr(4);
            size_t c = rest.find(": ");
            if (c != std::string::npos) d.byFolder[Lower(rest.substr(0, c))].push_back(l);
            continue;
        }
        if (StartsWith(l, "CONFLICT")) { d.byFolder["*conflict"].push_back(l); continue; }
        size_t c = l.find(": ");
        if (c != std::string::npos && c < 40 && islower((unsigned char)l[0])) {
            std::string who = Lower(l.substr(0, c));
            if (who.find(' ') == std::string::npos) d.byFolder[who].push_back(l);
        }
    }
    return d;
}

int64_t FileTimeUnix(const fs::path& p) {
    std::error_code ec;
    auto ft = fs::last_write_time(p, ec);
    if (ec) return 0;
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(ft).time_since_epoch()).count();
}

void ReadContents(ModEntry& m, const fs::path& dir) {
    std::error_code ec;
    m.hasOverride = fs::is_directory(dir / L"override", ec);
    m.hasSites = fs::is_directory(dir / L"sites", ec);
    m.hasOfficial = fs::is_directory(dir / L"official", ec);
    m.hasMachines = fs::is_directory(dir / L"machines", ec) || fs::is_directory(dir / L"override" / L"machines", ec);
    for (auto& e : fs::directory_iterator(dir, ec)) {
        std::string n = U(e.path().filename()), ln = Lower(n);
        if (e.is_regular_file(ec)) {
            if (EndsWith(ln, ".dll") && ln != "version.dll") { m.hasDll = true; m.dlls.push_back(n); }
            if (ln == "readme.txt" || ln == "readme.md" || (m.readme.empty() && StartsWith(ln, "readme"))) m.readme = e.path();
            if (StartsWith(ln, "preview.") || StartsWith(ln, "thumbnail.")) m.preview = e.path();
        }
    }
    if (m.hasSites)
        for (auto& e : fs::directory_iterator(dir / L"sites", ec)) if (e.is_directory(ec)) m.sites.push_back(U(e.path().filename()));
    // the data files it serves to the game (for conflicts)
    auto add = [&](const fs::path& base) {
        for (auto it = fs::recursive_directory_iterator(base, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            auto r = fs::relative(it->path(), base, ec);
            std::string s = Lower(U(r.generic_wstring()));
            m.servedFiles.push_back(s);
        }
    };
    if (m.hasOverride) add(dir / L"override");
    else if (m.hasToml) {
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            auto r = fs::relative(it->path(), dir, ec);
            std::string s = Lower(U(r.generic_wstring()));
            std::string top = s.substr(0, s.find('/'));
            if (it->is_directory(ec)) {
                if (top == "docs" || top == "loader" || top == "official" || top == "sites" || top == ".git") it.disable_recursion_pending();
                continue;
            }
            if (s.find('/') == std::string::npos) {
                if (s == "mod.toml" || StartsWith(s, "readme") || EndsWith(s, ".dll") || EndsWith(s, ".zip") || EndsWith(s, ".pdb") ||
                    StartsWith(s, "preview.") || StartsWith(s, "license") || StartsWith(s, "changelog"))
                    continue;
            }
            m.servedFiles.push_back(s);
        }
    }
    m.sizeBytes = DirectorySize(dir, &m.fileCount);
}

}  // namespace

void ModLibrary::Scan() {
    fs::path game;
    std::map<std::string, NexusLink> links;
    std::map<std::string, int> sugg;
    std::map<std::string, UpdInfo> upd;
    {
        std::lock_guard<std::mutex> lk(mu_);
        game = game_;
        links = links_;
        sugg = suggestions_;
        upd = updates_;
    }
    if (game.empty()) return;
    fs::path mods = game / L"mods";
    std::error_code ec;
    LogData log = ReadLoaderLog(LoaderLog());
    std::vector<ModEntry> out;
    for (auto& e : fs::directory_iterator(mods, ec)) {
        std::string disk = U(e.path().filename());
        if (disk.empty() || disk[0] == '.') continue;                       // the loader's and our own data
        bool isDir = e.is_directory(ec);
        bool isZip = !isDir && Lower(U(e.path().extension())) == ".zip";
        if (!isDir && !isZip) continue;
        ModEntry m;
        m.diskName = disk;
        m.path = e.path();
        m.isZip = isZip;
        std::string base = isZip ? U(e.path().stem()) : disk;
        m.parked = base[0] == '_';
        while (!base.empty() && base[0] == '_') base.erase(0, 1);
        m.folder = base;
        std::string lf = Lower(base);
        m.system = lf == kLoaderFolder || lf == kManagerFolder || lf == "foreman";
        m.modified = FileTimeUnix(e.path());
        fs::path dir = e.path();
        if (isZip) {
            // the loader unpacks zips to mods\.unpacked\<name>
            fs::path un = mods / L".unpacked" / P(base);
            m.sizeBytes = fs::file_size(e.path(), ec);
            m.fileCount = 1;
            if (fs::is_directory(un, ec)) dir = un; else dir.clear();
        }
        if (!dir.empty()) {
            std::string toml;
            if (ReadFileText(dir / L"mod.toml", toml)) {
                m.hasToml = true;
                TomlInfo t = ParseModToml(toml);
                m.name = t.keys["name"]; m.version = t.keys["version"]; m.author = t.keys["author"];
                m.description = t.keys["description"]; m.loaderVersion = t.keys["loader"];
                if (t.keys.count("enabled")) m.tomlDisabled = Lower(t.keys["enabled"]) == "false";
                if (t.keys.count("game")) m.gameBuilds = TomlStringArray(t.keys["game"]);
                if (t.keys.count("needs")) m.needs = TomlStringArray(t.keys["needs"]);
                if (t.keys.count("events")) m.events = TomlStringArray(t.keys["events"]);
                m.catalogRows = t.tableCounts["catalog"]; m.settings = t.tableCounts["setting"];
                m.siteEdits = t.tableCounts["site_edit"]; m.buckets = t.tableCounts["excavator_bucket"];
                if (!t.ok) { m.problem = "mod.toml is not valid (" + t.error + "): the loader skips its files."; }
            }
            if (!isZip) ReadContents(m, dir);
            else { ModEntry tmp = m; ReadContents(tmp, dir); m.hasDll = tmp.hasDll; m.dlls = tmp.dlls; m.hasOverride = tmp.hasOverride;
                   m.hasSites = tmp.hasSites; m.hasOfficial = tmp.hasOfficial; m.hasMachines = tmp.hasMachines; m.servedFiles = tmp.servedFiles;
                   m.readme = tmp.readme; m.sites = tmp.sites; }
            // the ids of the game's own mods it gives (official\<x>\mod.toml)
            if (m.hasOfficial)
                for (auto& o : fs::directory_iterator(dir / L"official", ec)) {
                    std::string ot;
                    if (!o.is_directory(ec) || !ReadFileText(o.path() / L"mod.toml", ot)) continue;
                    std::string id = ParseModToml(ot).keys["id"];
                    m.gameIds.push_back(id.empty() ? U(o.path().filename()) : id);
                }
            if (!isZip && !m.system && !IsModFolder(dir)) {
                m.readable = false;
                // a mod one folder too deep?
                std::string inner;
                for (auto& s : fs::directory_iterator(dir, ec)) if (s.is_directory(ec) && IsModFolder(s.path())) { inner = U(s.path().filename()); break; }
                m.problem = inner.empty() ? "No mod.toml: the Dirt Town Mod Loader does not read this folder."
                                          : "The mod is one folder too deep (" + inner + "): the loader does not see it. Reinstall it, or move that folder up into mods.";
            }
        }
        if (lf == kLoaderFolder) {
            m.name = "Dirt Town Mod Loader notes";
            m.description = "Notes and SDK of the community loader. Foreman runs mods made for it; this folder is not used.";
            for (auto& e : fs::directory_iterator(game, ec)) {
                std::string n = Lower(U(e.path().filename()));
                if (e.is_regular_file(ec) && n.rfind("foreman_chain_", 0) == 0 && EndsWith(n, ".dll") && IContains(FileProductName(e.path()), "Dirt Town Mod Loader")) {
                    m.name = "Dirt Town Mod Loader " + FileVersionString(e.path());
                    m.description = "Runs alongside Foreman for mods made for it (its Luau libraries, site edits and settings in mod_configs\\mod_loader.ini). Foreman keeps its manager and the F10 spawner.";
                    m.version = FileVersionString(e.path());
                }
            }
            m.readable = true; m.problem.clear();
        }
        if (lf == "foreman") {
            m.name = "Foreman Mod Loader";
            m.description = "Foreman's loader (version.dll next to dirttown.exe). This folder holds its SDK, notes and a spare copy.";
            m.readable = true; m.problem.clear();
        }
        fs::path ini = game / L"mod_configs" / (P(base).wstring() + L".ini");
        if (fs::is_regular_file(ini, ec)) m.configIni = ini;

        // the loader's log
        auto fl = log.byFolder.find(lf);
        if (fl != log.byFolder.end()) m.logLines = fl->second;
        std::string ln = Lower(m.displayName());
        for (auto& kv : log.byName) {
            if (kv.first == ln || StartsWith(kv.first, ln + " ")) m.logLines.insert(m.logLines.end(), kv.second.begin(), kv.second.end());
        }
        if (log.time) {
            bool newer = m.modified > log.time + 2;
            if (!m.enabled()) { m.logStatus = "off"; m.logLevel = 0; }
            else if (!m.readable) { m.logStatus = "not read by the loader"; m.logLevel = 3; }
            else if (newer) { m.logStatus = "new since the last game start"; m.logLevel = 0; }
            else {
                std::string bad;
                for (auto& l : m.logLines) {
                    std::string ll = Lower(l);
                    if (ll.find("not loaded") != std::string::npos || ll.find("skipped") != std::string::npos ||
                        ll.find("refused") != std::string::npos || ll.find("failed") != std::string::npos ||
                        ll.find("needs a newer loader") != std::string::npos) {
                        if (ll.find("enabled = false") != std::string::npos) continue;
                        if (ll.find("catalog entries not used") != std::string::npos) continue;   // normal on staging
                        bad = l;
                        break;
                    }
                }
                if (!bad.empty()) {
                    std::string reason = bad;
                    size_t c = reason.find(": ");
                    if (c != std::string::npos && StartsWith(reason, "mod ")) reason = reason.substr(c + 2);
                    m.logStatus = "not loaded: " + reason;
                    m.logLevel = 3;
                } else if (log.seenFolders.count(lf) || log.codeLoaded.count(lf) || !m.logLines.empty()) {
                    m.logStatus = log.codeLoaded.count(lf) ? "loaded (code)" : "loaded";
                    m.logLevel = 1;
                } else if (isZip) {
                    m.logStatus = "loaded"; m.logLevel = 1;
                } else if (!m.readable) {
                    m.logStatus = "not read by the loader"; m.logLevel = 3;
                }
            }
        }

        auto li = links.find(base);
        if (li != links.end()) { m.linked = true; m.nexus = li->second; }
        auto si = sugg.find(base);
        if (si != sugg.end()) m.suggestedNexusId = si->second;
        auto ui = upd.find(base);
        if (ui != upd.end()) { m.update = ui->second.s; m.latestVersion = ui->second.latest; m.latestFileId = ui->second.fileId; m.updateError = ui->second.err; }
        else m.update = m.linked ? UpdateState::Unknown : UpdateState::NotLinked;
        out.push_back(std::move(m));
    }

    // conflicts between enabled mods: the folder sorting last wins; files next to a mod.toml beat override folders
    std::map<std::string, std::vector<size_t>> owners;
    for (size_t i = 0; i < out.size(); i++) {
        if (!out[i].enabled() || out[i].system) continue;
        for (auto& f : out[i].servedFiles) owners[f].push_back(i);
    }
    for (auto& kv : owners) {
        if (kv.second.size() < 2) continue;
        auto& v = kv.second;
        size_t win = v[0];
        auto rank = [&](size_t i) { return std::make_pair(out[i].hasOverride ? 0 : 1, Lower(out[i].diskName)); };
        for (size_t i : v) if (rank(i) > rank(win)) win = i;
        for (size_t i : v) {
            out[i].conflictFiles++;
            if (i == win) out[i].winsConflicts = true;
            for (size_t j : v) if (j != i) {
                auto& cw = out[i].conflictsWith;
                if (std::find(cw.begin(), cw.end(), out[j].folder) == cw.end()) cw.push_back(out[j].folder);
            }
        }
    }

    std::sort(out.begin(), out.end(), [](const ModEntry& a, const ModEntry& b) {
        if (a.system != b.system) return a.system;
        return Lower(a.displayName()) < Lower(b.displayName());
    });

    LoaderInfo li;
    fs::path vd = game / L"version.dll";
    li.installed = fs::is_regular_file(vd, ec);
    if (li.installed) {
        li.version = FileVersionString(vd);
        li.name = FileProductName(vd);
        li.isForeman = IContains(li.name, "Foreman");
        li.isOurLoader = li.isForeman || LooksLikeLoaderDll(vd);
        if (li.name.empty()) li.name = "version.dll";
    }
    for (auto& e : fs::directory_iterator(game, ec)) {
        std::string n = Lower(U(e.path().filename()));
        if (!e.is_regular_file(ec) || n.rfind("foreman_chain_", 0) != 0 || !EndsWith(n, ".dll")) continue;
        std::string prod = FileProductName(e.path()), ver = FileVersionString(e.path());
        li.chained.push_back((prod.empty() ? U(e.path().filename()) : prod) + (ver.empty() ? "" : " " + ver));
        if (IContains(prod, "Dirt Town Mod Loader") && li.chainedMlVersion.empty()) li.chainedMlVersion = ver;
    }
    li.frameEvents = log.frameEvents;
    li.fileOverrides = log.fileOverrides;
    if (!log.loaderVersion.empty() && li.version.empty()) li.version = log.loaderVersion;

    li.gameVersion = log.gameVersion; li.gameBuild = log.gameBuild; li.steamBranch = log.branch;
    li.logTime = log.time; li.notices = log.notices; li.crashed = log.crashed; li.crashLine = log.crashLine;

    // the game's own mods (Steam Workshop, its Mods page's On/Off): only on a game build that has them
    GameFeatures feat = ReadGameFeatures(game);
    fs::path profile;
    std::vector<GameMod> gmods;
    if (feat.workshop || feat.modOff) {
        profile = FindGameProfile();
        gmods = ScanGameMods(profile, game, out, Pending());
    }

    std::lock_guard<std::mutex> lk(mu_);
    mods_ = std::move(out);
    gameMods_ = std::move(gmods);
    features_ = feat;
    profile_ = profile;
    loader_ = li;
    generation_++;
}

std::vector<ModEntry> ModLibrary::Mods() const { std::lock_guard<std::mutex> lk(mu_); return mods_; }
LoaderInfo ModLibrary::Loader() const { std::lock_guard<std::mutex> lk(mu_); return loader_; }
bool ModLibrary::Find(const std::string& folder, ModEntry& out) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& m : mods_) if (Lower(m.folder) == Lower(folder)) { out = m; return true; }
    return false;
}

// ------------------------------------------------------------------------------------------------ changes
bool ModLibrary::SetEnabled(const std::string& folder, bool on, bool gameRunning, std::string* msg) {
    ModEntry m;
    if (!Find(folder, m)) { if (msg) *msg = Fmt(TR("No mod named %s"), folder.c_str()); return false; }
    if (m.system) { if (msg) *msg = Fmt(TR("%s is part of the mod setup and stays on."), m.displayName().c_str()); return false; }
    bool ok = true, queued = false;
    if (on) {
        if (m.parked) {
            fs::path to = m.path.parent_path() / P(m.folder + (m.isZip ? ".zip" : ""));
            ok = renameOrQueue(m.path, to, gameRunning, msg, &queued);
            if (ok && !queued) m.path = to;
        }
        if (ok && m.tomlDisabled && !m.isZip) {
            std::string t;
            if (ReadFileText(m.path / L"mod.toml", t)) ok = WriteFileAtomic(m.path / L"mod.toml", SetTomlEnabled(t, true));
            if (!ok && msg) *msg = "Could not write mod.toml";
        }
    } else if (!m.parked) {
        fs::path to = m.path.parent_path() / P("_" + m.diskName);
        if (MoveFileExW(m.path.c_str(), to.c_str(), 0)) ok = true;
        else if (m.hasToml && !m.isZip) {
            // in use by the game (its DLL is loaded): mod.toml's enabled = false does the same without a rename
            std::string t;
            ok = ReadFileText(m.path / L"mod.toml", t) && WriteFileAtomic(m.path / L"mod.toml", SetTomlEnabled(t, false));
            if (!ok && msg) *msg = "Could not switch it off (its files are in use).";
        } else {
            ok = renameOrQueue(m.path, to, gameRunning, msg, &queued);
        }
    }
    if (ok) Log("%s %s%s", on ? "enabled" : "disabled", folder.c_str(), queued ? " (at the next game start)" : "");
    if (ok && msg && msg->empty()) *msg = Fmt(TR(on ? "%s is on." : "%s is off."), m.displayName().c_str()) +
                                         (gameRunning ? std::string(" ") + TR("Restart the game for it to take effect.") : std::string());
    Scan();
    return ok;
}

bool ModLibrary::Uninstall(const std::string& folder, bool gameRunning, std::string* msg) {
    ModEntry m;
    if (!Find(folder, m)) { if (msg) *msg = Fmt(TR("No mod named %s"), folder.c_str()); return false; }
    if (m.system) { if (msg) *msg = Fmt(TR("%s is part of the mod setup."), m.displayName().c_str()); return false; }
    bool queued = false;
    bool ok = deleteOrQueue(m.path, gameRunning, msg, &queued);
    if (ok && queued && m.hasToml && !m.isZip) {
        std::string t;   // off now, gone at the next game start
        if (ReadFileText(m.path / L"mod.toml", t)) WriteFileAtomic(m.path / L"mod.toml", SetTomlEnabled(t, false));
    }
    if (ok) {
        { std::lock_guard<std::mutex> lk(mu_); links_.erase(m.folder); updates_.erase(m.folder); }
        saveLinks();
        if (msg) *msg = Fmt(TR(queued ? "%s is switched off and will be removed at the next game start." : "%s was moved to the Recycle Bin."), m.displayName().c_str());
        Log("uninstalled %s%s", folder.c_str(), queued ? " (queued)" : "");
    }
    Scan();
    return ok;
}

// After "Access is denied": what the player can do about it.
static std::string DeniedHint(unsigned long winErr, const fs::path& mods) {
    if (winErr != ERROR_ACCESS_DENIED && winErr != ERROR_SHARING_VIOLATION) return "";
    return " " + Fmt(TR("Windows did not let Foreman write to %s. If your antivirus blocked it, allow Foreman (or the mod's "
                        "folder) and press RETRY; if it happens every time, the game folder may be read-only for your account: "
                        "right-click it, Properties > Security, and give your account Modify."), U(mods.wstring()).c_str());
}

// <game>\foreman_chain_<its product name>.dll: another loader Foreman starts alongside itself
static fs::path ChainPathFor(const fs::path& game, const std::string& prod) {
    std::string name;
    for (char c : Lower(prod.empty() ? std::string("loader") : prod)) {
        if (isalnum((unsigned char)c)) name += c;
        else if (!name.empty() && name.back() != '-') name += '-';
    }
    while (!name.empty() && name.back() == '-') name.pop_back();
    if (name.size() > 40) name.resize(40);
    return game / P("foreman_chain_" + (name.empty() ? std::string("loader") : name) + ".dll");
}

InstallResult ModLibrary::InstallStaged(const fs::path& staged, const std::string& suggestedName, const NexusLink& link, bool gameRunning) {
    InstallResult r;
    ArchivePlan plan = PlanArchive(staged, suggestedName.empty() ? "mod" : suggestedName);
    if (!plan.error.empty()) { r.error = plan.error; return r; }
    std::error_code ec;
    fs::path mods = ModsDir();
    fs::create_directories(mods, ec);
    std::vector<ModEntry> existing = Mods();
    auto existingFor = [&](const std::string& name) -> const ModEntry* {
        for (auto& m : existing) if (Lower(m.folder) == Lower(name)) return &m;
        return nullptr;
    };

    if (plan.hasLoader && IContains(FileProductName(plan.loaderRoot / L"version.dll"), "Foreman")) {
        std::string m;
        r.ok = InstallForeman(plan.loaderRoot, &m);
        if (!r.ok) { r.error = m; return r; }
        r.messages.push_back(m);
        r.loaderUpdated = true;
        r.needsRestart = true;
        r.folders.push_back(kLoaderFolder);
        if (link.modId) { { std::lock_guard<std::mutex> lk(mu_); links_[kLoaderFolder] = link; } saveLinks(); }
        return r;
    }
    bool foreman = IContains(FileProductName(game_ / L"version.dll"), "Foreman");
    if (plan.hasLoader && foreman) {
        // the Dirt Town Mod Loader runs alongside Foreman (foreman_chain_<name>.dll): mods made for its newer versions
        // (Luau libraries, site edits, its settings) get the real thing, and Foreman keeps its manager and spawner
        fs::path dll = plan.loaderRoot / L"version.dll";
        std::string prod = FileProductName(dll), newV = FileVersionString(dll);
        fs::path chain = ChainPathFor(game_, prod);
        std::string err;
        bool queuedIt = false;
        if (!gameRunning && CopyFileW(dll.c_str(), chain.c_str(), FALSE)) {
        } else {
            fs::path stage = DataDir() / L"staged" / P("chain-" + std::to_string(NowUnix()) + ".dll");
            std::error_code ec2;
            fs::create_directories(stage.parent_path(), ec2);
            if (!CopyFileW(dll.c_str(), stage.c_str(), FALSE)) { r.error = Fmt("Could not stage the loader (Windows error %lu).", GetLastError()); return r; }
            queue({"replace", rel(stage), rel(chain), "the Dirt Town Mod Loader alongside Foreman"});
            queuedIt = true;
            r.pending = true;
        }
        for (auto& e : fs::directory_iterator(plan.loaderRoot, ec)) {
            std::string n = Lower(U(e.path().filename()));
            if (e.is_regular_file(ec) && (EndsWith(n, ".txt") || EndsWith(n, ".md")) && n.find("readme") != std::string::npos)
                CopyFileW(e.path().c_str(), (game_ / e.path().filename()).c_str(), FALSE);
        }
        fs::create_directories(mods / L"mod_loader", ec);
        r.loaderUpdated = true;
        r.needsRestart = true;
        r.folders.push_back(kLoaderFolder);
        r.messages.push_back((prod.empty() ? std::string("The mod loader") : prod) + " " + newV + " runs alongside Foreman from the next game start" +
                             (queuedIt ? " (it goes in at the next game start)" : "") + ": mods made for it get its Luau, site edits and settings.");
        if (link.modId) { std::lock_guard<std::mutex> lk(mu_); links_[kLoaderFolder] = link; }
        Log("%s %s set up alongside Foreman as %s%s", prod.c_str(), newV.c_str(), U(chain.filename()).c_str(), queuedIt ? " (queued)" : "");
        plan.hasLoader = false;
        if (plan.mods.empty()) { saveLinks(); r.ok = true; Scan(); return r; }
    }
    if (plan.hasLoader) {
        // the Dirt Town Mod Loader: version.dll next to dirttown.exe, its notes in mods\mod_loader
        fs::path dll = plan.loaderRoot / L"version.dll";
        std::string newV = FileVersionString(dll);
        fs::path spareDir = mods / L"mod_loader" / L"loader";
        fs::create_directories(spareDir, ec);
        std::string err;
        // the spare copy: the loader itself swaps it in at the next start when it is newer
        if (!CopyTree(dll, spareDir / L"version.dll", &err)) { r.error = Fmt(TR("Could not write the loader's spare copy: %s"), err.c_str()); return r; }
        if (!gameRunning) {
            if (!CopyFileW(dll.c_str(), (game_ / L"version.dll").c_str(), FALSE)) {
                r.messages.push_back("version.dll is in use; the loader will update itself at the next start.");
                r.needsRestart = true;
            }
        } else {
            r.needsRestart = true;
            r.messages.push_back("Mod Loader " + newV + " is ready and takes over at the next game start.");
        }
        fs::path notes = plan.loaderRoot / L"mods" / L"mod_loader";
        if (fs::is_directory(notes, ec)) CopyTree(notes, mods / L"mod_loader", nullptr);
        for (auto& e : fs::directory_iterator(plan.loaderRoot, ec)) {
            std::string n = Lower(U(e.path().filename()));
            if (e.is_regular_file(ec) && (EndsWith(n, ".txt") || EndsWith(n, ".md")) && n.find("readme") != std::string::npos)
                CopyFileW(e.path().c_str(), (game_ / e.path().filename()).c_str(), FALSE);
        }
        r.loaderUpdated = true;
        r.folders.push_back(kLoaderFolder);
        r.messages.push_back("Installed the Dirt Town Mod Loader " + newV + ".");
        if (link.modId) { std::lock_guard<std::mutex> lk(mu_); links_[kLoaderFolder] = link; }
    }

    for (auto& item : plan.mods) {
        std::string name = item.name;
        const ModEntry* old = existingFor(name);
        if (old && old->linked && link.modId && old->nexus.modId != link.modId) {
            // a different Nexus mod already uses this folder name: keep both
            name = name + "_" + std::to_string(link.modId);
            old = existingFor(name);
        }
        bool keepParked = old && old->parked;
        fs::path target = mods / P((keepParked ? "_" : "") + name + (item.isZip ? ".zip" : ""));
        if (old && old->isZip != item.isZip) {
            // the layout changed (zip <-> folder): the old one goes
            bool q = false; std::string m;
            deleteOrQueue(old->path, gameRunning, &m, &q);
            if (q) r.pending = true;
        }
        std::string err;
        bool exists = fs::exists(target, ec);
        if (!exists) {
            if (!MoveReplace(item.src, target, &err)) {
                DWORD werr = GetLastError();
                r.error = Fmt(TR("Could not install %s: %s"), name.c_str(), err.c_str()) + DeniedHint(werr, mods);
                return r;
            }
        } else {
            // update: old copy to backups (keeps the two latest), new one in its place
            fs::path bakDir = DataDir() / L"backups";
            fs::create_directories(bakDir, ec);
            fs::path bak = bakDir / P(name + "-" + std::to_string(NowUnix()));
            if (MoveFileExW(target.c_str(), bak.c_str(), MOVEFILE_COPY_ALLOWED)) {
                if (!MoveReplace(item.src, target, &err)) {
                    DWORD werr = GetLastError();
                    MoveFileExW(bak.c_str(), target.c_str(), 0);   // put the old one back
                    r.error = Fmt(TR("Could not install %s: %s"), name.c_str(), err.c_str()) + DeniedHint(werr, mods);
                    return r;
                }
                // prune old backups of this mod
                std::vector<fs::path> baks;
                for (auto& e : fs::directory_iterator(bakDir, ec))
                    if (StartsWith(Lower(U(e.path().filename())), Lower(name) + "-")) baks.push_back(e.path());
                std::sort(baks.begin(), baks.end());
                while (baks.size() > 2) { RemoveTree(baks.front()); baks.erase(baks.begin()); }
            } else if (gameRunning && IsLockedError(GetLastError())) {
                // its DLL is loaded: stage the new copy; Foreman swaps it in at the next game start
                fs::path stage = DataDir() / L"staged" / P(name + "-" + std::to_string(NowUnix()));
                if (!MoveReplace(item.src, stage, &err)) { r.error = Fmt(TR("Could not stage %s: %s"), name.c_str(), err.c_str()); return r; }
                queue({"replace", rel(stage), rel(target), "update of " + name});
                r.pending = true;
                r.messages.push_back(name + " is in use by the game: the update is put in place at the next game start.");
            } else {
                r.error = Fmt("Could not replace %s (Windows error %lu).", name.c_str(), GetLastError());
                return r;
            }
        }
        r.folders.push_back(name);
        if (link.modId) { std::lock_guard<std::mutex> lk(mu_); links_[name] = link; updates_.erase(name); }
        r.messages.push_back((exists ? "Updated " : "Installed ") + name + (keepParked ? " (kept switched off)" : "") + ".");
    }
    saveLinks();
    r.ok = true;
    if (gameRunning) r.needsRestart = true;
    Log("installed from %s: %zu mod(s)%s", U(staged).c_str(), r.folders.size(), r.pending ? ", some queued" : "");
    Scan();
    return r;
}

fs::path ModLibrary::LoaderLog() const {
    std::error_code ec;
    fs::path f = game_ / L"mods" / L"foreman.log", k = game_ / L"mods" / L"modloader.log";
    if (!fs::exists(k, ec)) return f;
    if (!fs::exists(f, ec)) return k;
    return fs::last_write_time(f, ec) >= fs::last_write_time(k, ec) ? f : k;   // the one the last start wrote
}

// Another loader in Foreman's place (version.dll next to dirttown.exe) keeps running alongside Foreman as
// foreman_chain_<its name>.dll. A loaded DLL can be renamed, so this works while the game runs.
static void KeepOtherLoader(const fs::path& game) {
    std::error_code ec;
    fs::path dst = game / L"version.dll";
    if (!fs::is_regular_file(dst, ec) || IContains(FileProductName(dst), "Foreman")) return;
    std::string prod = FileProductName(dst);
    fs::path chain = ChainPathFor(game, prod);
    if (MoveFileExW(dst.c_str(), chain.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
        Log("kept %s running alongside Foreman (%s)", prod.c_str(), U(chain.filename()).c_str());
}

bool ModLibrary::RepairLoader(std::string* msg) {
    std::error_code ec;
    fs::path spare = LoaderSpare(), dst = game_ / L"version.dll";
    if (!fs::is_regular_file(spare, ec)) { if (msg) *msg = "Foreman's spare copy is missing: extract the Foreman download into the game folder again."; return false; }
    KeepOtherLoader(game_);
    std::string err;
    if (!ReplaceInUse(spare, dst, DataDir() / L"trash", &err)) {
        if (msg) *msg = Fmt(TR("Could not write version.dll (%s)."), err.c_str());
        return false;
    }
    if (msg) *msg = Fmt(TR("Foreman %s is in place. It takes over at the next game start."), FileVersionString(dst).c_str());
    Log("loader restored from its spare copy");
    Scan();
    return true;
}

bool ModLibrary::InstallForeman(const fs::path& root, std::string* msg) {
    // root is a Foreman download: version.dll, mods\foreman, mods\mod_manager, laid out like the game folder
    std::error_code ec;
    if (!fs::is_regular_file(root / L"version.dll", ec) || !fs::is_directory(root / L"mods" / L"mod_manager", ec)) {
        if (msg) *msg = "This is not a Foreman download.";
        return false;
    }
    std::string newV = FileVersionString(root / L"version.dll");
    KeepOtherLoader(game_);
    fs::path trash = DataDir() / L"trash";
    int files = 0;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        fs::path rel = fs::relative(it->path(), root, ec);
        if (ec || rel.empty() || *rel.begin() == L"..") continue;
        std::string err;
        if (!ReplaceInUse(it->path(), game_ / rel, trash, &err)) {
            if (msg) *msg = Fmt(TR("Could not update Foreman's %s: %s."), U(rel.wstring()).c_str(), err.c_str());
            Log("Foreman %s: %s failed: %s", newV.c_str(), U(rel.wstring()).c_str(), err.c_str());
            return false;
        }
        files++;
    }
    Log("Foreman %s put in place (%d files)", newV.c_str(), files);
    if (msg) *msg = Fmt(TR("Foreman %s is in place: it takes over at the next game start."), newV.c_str());
    Scan();
    return true;
}

bool ModLibrary::LinkToNexus(const std::string& folder, const NexusLink& link) {
    { std::lock_guard<std::mutex> lk(mu_); links_[folder] = link; updates_.erase(folder); }
    saveLinks();
    Scan();
    return true;
}
bool ModLibrary::Unlink(const std::string& folder) {
    { std::lock_guard<std::mutex> lk(mu_); links_.erase(folder); updates_.erase(folder); }
    saveLinks();
    Scan();
    return true;
}
bool ModLibrary::SetAutoUpdate(const std::string& folder, bool on) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = links_.find(folder);
        if (it == links_.end()) return false;
        it->second.autoUpdate = on;
    }
    saveLinks();
    Scan();
    return true;
}
void ModLibrary::SetUpdateState(const std::string& folder, UpdateState s, const std::string& latest, int fileId, const std::string& err) {
    std::lock_guard<std::mutex> lk(mu_);
    updates_[folder] = {s, latest, fileId, err};
    for (auto& m : mods_) if (m.folder == folder) { m.update = s; m.latestVersion = latest; m.latestFileId = fileId; m.updateError = err; }
    generation_++;
}
void ModLibrary::SetSuggestions(const std::map<std::string, int>& s) {
    std::lock_guard<std::mutex> lk(mu_);
    suggestions_ = s;
    for (auto& m : mods_) { auto it = s.find(m.folder); m.suggestedNexusId = it == s.end() ? 0 : it->second; }
    generation_++;
}

// ------------------------------------------------------------------------------------------------ profiles
static Json LoadProfiles(const fs::path& f) {
    std::string t;
    if (!ReadFileText(f, t)) return Json::object();
    Json j = Json::parse(t);
    return j.isObject() ? j : Json::object();
}
std::vector<std::string> ModLibrary::Profiles() const {
    std::vector<std::string> out;
    Json j = LoadProfiles(DataDir() / L"profiles.json");
    for (auto& kv : j["profiles"].members()) out.push_back(kv.first);
    return out;
}
bool ModLibrary::SaveProfile(const std::string& name) {
    Json j = LoadProfiles(DataDir() / L"profiles.json");
    Json list = Json::array();
    for (auto& m : Mods()) if (m.enabled() && !m.system) list.push(m.folder);
    j.at("profiles").set(name, list);
    return WriteFileAtomic(DataDir() / L"profiles.json", j.dump(true));
}
bool ModLibrary::DeleteProfile(const std::string& name) {
    Json j = LoadProfiles(DataDir() / L"profiles.json");
    j.at("profiles").erase(name);
    return WriteFileAtomic(DataDir() / L"profiles.json", j.dump(true));
}
bool ModLibrary::ApplyProfile(const std::string& name, bool gameRunning, std::string* msg) {
    Json j = LoadProfiles(DataDir() / L"profiles.json");
    const Json& list = j["profiles"][name.c_str()];
    if (!list.isArray()) { if (msg) *msg = Fmt(TR("No profile named %s"), name.c_str()); return false; }
    std::set<std::string> want;
    for (auto& f : list.items()) want.insert(Lower(f.str()));
    int changed = 0, failed = 0;
    for (auto& m : Mods()) {
        if (m.system) continue;
        bool should = want.count(Lower(m.folder)) > 0;
        if (should != m.enabled()) {
            std::string e;
            if (SetEnabled(m.folder, should, gameRunning, &e)) changed++; else failed++;
        }
    }
    if (msg) *msg = Fmt(TRN("Profile \"%s\": %d mod switched", "Profile \"%s\": %d mods switched", changed), name.c_str(), changed) +
                    (failed ? Fmt(TR(", %d failed"), failed) : std::string()) + "." +
                    (gameRunning && changed ? std::string(" ") + TR("Restart the game for it to take effect.") : std::string());
    return failed == 0;
}

// ------------------------------------------------------------------------------------------------ ini
std::vector<IniSetting> ModLibrary::ReadIni(const fs::path& ini) {
    std::vector<IniSetting> out;
    std::string text;
    if (!ReadFileText(ini, text)) return out;
    auto lines = Split(Replace(text, "\r", ""), '\n');
    std::string help;
    for (size_t i = 0; i < lines.size(); i++) {
        std::string l = Trim(lines[i]);
        if (l.empty()) { help.clear(); continue; }
        if (l[0] == '#' || l[0] == ';') {
            std::string c = Trim(l.substr(1));
            help += (help.empty() ? "" : " ") + c;
            continue;
        }
        if (l[0] == '[') { help.clear(); continue; }
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        IniSetting s;
        s.key = Trim(l.substr(0, eq));
        s.value = Trim(l.substr(eq + 1));
        s.help = help;
        s.line = (int)i;
        out.push_back(s);
        help.clear();
    }
    return out;
}
bool ModLibrary::WriteIniValue(const fs::path& ini, const std::string& key, const std::string& value) {
    std::string text;
    ReadFileText(ini, text);
    bool crlf = text.find("\r\n") != std::string::npos;
    auto lines = Split(Replace(text, "\r", ""), '\n');
    bool done = false;
    for (auto& l : lines) {
        std::string t = Trim(l);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        size_t eq = t.find('=');
        if (eq != std::string::npos && Trim(t.substr(0, eq)) == key) { l = key + " = " + value; done = true; break; }
    }
    if (!done) {
        if (!lines.empty() && !lines.back().empty()) lines.push_back("");
        lines.push_back(key + " = " + value);
    }
    std::string out;
    for (size_t i = 0; i < lines.size(); i++) { if (i) out += crlf ? "\r\n" : "\n"; out += lines[i]; }
    return WriteFileAtomic(ini, out);
}

}  // namespace dtmm

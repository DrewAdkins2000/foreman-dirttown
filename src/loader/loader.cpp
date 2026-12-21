// Foreman: start-up, the mods folder, data file overrides, settings, maps, official-format machines, code mods.
//
// Windows loads <game>\version.dll (this) before the game runs. DllMain only points the game's entry point at
// EntryHook; when the process is fully set up the entry point runs it: Foreman reads the mods, puts its file hook
// in, copies maps and official-format machines into the player's profiles, writes the settings files and loads the
// code mods, then hands over to the game. The frame hook (frame.cpp) follows once the game's UI is up.
#include "fm_internal.h"

#include "../core/modlib.h"
#include "../core/keys.h"
#include "../core/util.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdarg>
#include <set>

namespace fm {

State& S() { static State s; return s; }
std::recursive_mutex& Mutex() { static std::recursive_mutex m; return m; }

static HMODULE g_self = nullptr;
static FILE* g_log = nullptr;

std::string U8(const fs::path& p) { return dtmm::U(p.wstring()); }
std::string U8(const std::wstring& w) { return dtmm::U(w); }
std::wstring Wide(const std::string& s) { return dtmm::W(s); }
std::string Lower(std::string s) { return dtmm::Lower(std::move(s)); }

void Log(const char* fmt, ...) {
    char buf[4096];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    if (!g_log) return;
    fputs(buf, g_log);
    fputc('\n', g_log);
    fflush(g_log);
}

// ================================================================================================ the game
static void ReadGameInfo() {
    State& s = S();
    // the build id is the string after "--version" in the exe's data: "--version\0" "5c25db8fe242\0" "0.2.0\0"
    auto dos = (IMAGE_DOS_HEADER*)s.base;
    auto nt = (IMAGE_NT_HEADERS*)(s.base + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    static const char key[] = "--version";
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
        uint8_t* p = s.base + sec->VirtualAddress;
        size_t n = sec->Misc.VirtualSize;
        for (size_t j = 0; j + 40 < n; j++) {
            if (p[j] != '-' || memcmp(p + j, key, sizeof key) != 0) continue;
            const char* id = (const char*)p + j + sizeof key;
            size_t len = strnlen(id, 32);
            bool hex = len == 12;
            for (size_t k = 0; hex && k < len; k++) hex = isxdigit((unsigned char)id[k]) != 0;
            if (!hex) continue;
            s.gameId = id;
            const char* ver = id + len + 1;
            if (strnlen(ver, 16) < 16 && isdigit((unsigned char)ver[0])) s.gameVersion = ver;
            break;
        }
        if (!s.gameId.empty()) break;
    }
    // the Steam branch: steamapps\appmanifest_5275590.acf next to steamapps\common\Dirt Town
    fs::path acf = s.gameDir.parent_path().parent_path() / L"appmanifest_5275590.acf";
    std::string text;
    if (dtmm::ReadFileText(acf, text)) {
        auto val = [&](const char* k) -> std::string {
            size_t p = text.find(std::string("\"") + k + "\"");
            if (p == std::string::npos) return "";
            size_t a = text.find('"', p + strlen(k) + 2), b = a == std::string::npos ? a : text.find('"', a + 1);
            return a == std::string::npos || b == std::string::npos ? "" : text.substr(a + 1, b - a - 1);
        };
        s.steamBranch = val("BetaKey");
        if (s.steamBranch.empty()) s.steamBranch = "public";
        s.steamBuild = val("buildid");
    }
}

// ================================================================================================ settings
static std::map<std::string, std::vector<Setting>> g_settingRows;     // mod -> its [[setting]] rows

static std::vector<Setting> ParseSettings(const std::string& toml) {
    std::vector<Setting> out;
    Setting* cur = nullptr;
    for (auto& raw : dtmm::Split(dtmm::Replace(toml, "\r", ""), '\n')) {
        std::string l = dtmm::Trim(raw);
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') {
            if (l == "[[setting]]") { out.push_back({}); cur = &out.back(); }
            else cur = nullptr;
            continue;
        }
        if (!cur) continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = dtmm::Trim(l.substr(0, eq)), v = dtmm::Trim(l.substr(eq + 1));
        if (v.size() >= 2 && v[0] == '"') { size_t e = v.find('"', 1); v = v.substr(1, e == std::string::npos ? std::string::npos : e - 1); }
        else { size_t h = v.find('#'); if (h != std::string::npos) v = dtmm::Trim(v.substr(0, h)); }
        if (k == "name") cur->name = v; else if (k == "default") cur->def = v; else if (k == "help") cur->help = v;
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const Setting& s) { return s.name.empty(); }), out.end());
    return out;
}

static void WriteIni(const Mod& m) {
    if (m.settings.empty()) return;
    fs::path ini = S().configsDir / (Wide(m.folder) + L".ini");
    std::error_code ec;
    fs::create_directories(ini.parent_path(), ec);
    auto have = dtmm::ModLibrary::ReadIni(ini);
    std::string text;
    bool exists = dtmm::ReadFileText(ini, text);
    std::string add;
    int added = 0;
    for (auto& st : m.settings) {
        bool found = false;
        for (auto& h : have) if (h.key == st.name) found = true;
        if (found) continue;
        if (!st.help.empty()) add += "\r\n# " + st.help + "\r\n";
        else add += "\r\n";
        add += st.name + " = " + st.def + "\r\n";
        added++;
    }
    if (!added) return;
    if (!exists) {
        text = "# " + (m.name.empty() ? m.folder : m.name) + "\r\n#\r\n"
               "# Change a value after the = sign and save the file. The game picks it up within a second.\r\n"
               "# Keys: a letter or number (L, 7), F1 to F24, PageUp, PageDown, Home, End, Insert, Delete, Up, Down, Left, Right,\r\n"
               "# Space, Tab, Enter, with Ctrl+, Alt+ or Shift+ in front (Ctrl+M), two keys for one job (Up or O), or none.\r\n"
               "# Delete this file to get the defaults back: Foreman writes it again at the next start.\r\n";
    }
    text += add;
    dtmm::WriteFileAtomic(ini, text);
    Log("mod_configs: %s %s.ini (%d setting(s))", exists ? "added to" : "wrote", m.folder.c_str(), added);
}

struct IniCache { int64_t mtime = -1; ULONGLONG checked = 0; std::map<std::string, std::string> values; };
static std::map<std::string, IniCache> g_ini;

bool SettingValue(const std::string& mod, const std::string& name, std::string& out) {
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    IniCache& c = g_ini[mod];
    ULONGLONG now = GetTickCount64();
    if (now - c.checked > 500) {
        c.checked = now;
        fs::path ini = S().configsDir / (Wide(mod) + L".ini");
        std::error_code ec;
        auto t = fs::last_write_time(ini, ec);
        int64_t mt = ec ? 0 : (int64_t)t.time_since_epoch().count();
        if (mt != c.mtime) {
            c.mtime = mt;
            c.values.clear();
            for (auto& s : dtmm::ModLibrary::ReadIni(ini)) c.values[s.key] = s.value;
        }
    }
    auto it = c.values.find(name);
    if (it != c.values.end()) { out = it->second; return true; }
    auto rows = g_settingRows.find(mod);
    if (rows != g_settingRows.end())
        for (auto& r : rows->second) if (r.name == name) { out = r.def; return true; }
    return false;
}
bool SetSettingValue(const std::string& mod, const std::string& name, const std::string& value) {
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    bool ok = dtmm::ModLibrary::WriteIniValue(S().configsDir / (Wide(mod) + L".ini"), name, value);
    g_ini[mod].checked = 0;
    return ok;
}

static HWND GameWindowInFront() {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId() ? fg : nullptr;
}
bool KeyDown(const std::string& combo) {
    if (!GameWindowInFront()) return false;
    std::string c = dtmm::Trim(combo);
    if (c.empty() || Lower(c) == "none") return false;
    return dtmm::keys::ComboDown(c);
}
bool KeyPressedEdge(const std::string& mod, const std::string& name) {
    static std::map<std::string, bool> was;
    std::string combo;
    if (!SettingValue(mod, name, combo)) return false;
    bool down = KeyDown(combo);
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    bool& w = was[mod + "\x01" + name];
    bool pressed = down && !w;
    w = down;
    return pressed;
}

// ================================================================================================ the mods folder
static bool ZipUnpack(const fs::path& zip, const fs::path& dest) {
    // unpack again only when the zip changed (size and time in a stamp file)
    std::error_code ec;
    std::string stamp = dtmm::Fmt("%llu %lld", (unsigned long long)fs::file_size(zip, ec), (long long)fs::last_write_time(zip, ec).time_since_epoch().count());
    std::string old;
    if (dtmm::ReadFileText(dest / L".foreman_stamp", old) && old == stamp) return true;
    dtmm::RemoveTree(dest);
    fs::create_directories(dest, ec);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + zip.wstring() + L"\" -C \"" + dest.wstring() + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0) { dtmm::RemoveTree(dest); return false; }
    dtmm::WriteFileAtomic(dest / L".foreman_stamp", stamp);
    return true;
}

static bool GameMatches(const std::vector<std::string>& games) {
    if (games.empty()) return true;
    for (auto& g : games) {
        std::string l = Lower(dtmm::Trim(g));
        if (l == "any" || l == "*") return true;
        if (l.size() >= 7 && Lower(S().gameId).rfind(l, 0) == 0) return true;
    }
    return false;
}

static void ScanMods() {
    State& s = S();
    std::error_code ec;
    struct Item { std::string folder; fs::path dir; };
    std::vector<Item> items;
    std::set<std::string> folderNames;
    std::vector<fs::path> zips;
    for (auto& e : fs::directory_iterator(s.modsDir, ec)) {
        std::string n = U8(e.path().filename());
        if (n.empty() || n[0] == '_' || n[0] == '.') continue;          // parked, or the loaders' own data
        if (e.is_directory(ec)) {
            if (Lower(n) == "mod_loader" || Lower(n) == "foreman") continue;   // loaders' notes, Foreman's own SDK
            items.push_back({n, e.path()});
            folderNames.insert(Lower(n));
        } else if (Lower(U8(e.path().extension())) == ".zip") zips.push_back(e.path());
    }
    for (auto& z : zips) {
        std::string stem = U8(z.stem());
        if (folderNames.count(Lower(stem))) { Log("mod %s: the folder beats the zip of the same name", stem.c_str()); continue; }
        fs::path dest = s.modsDir / L".unpacked" / z.stem();
        if (!ZipUnpack(z, dest)) { Log("mod %s: the zip could not be unpacked: skipped", stem.c_str()); s.notices.push_back(stem + ": its zip is damaged"); continue; }
        auto plan = dtmm::PlanArchive(dest, stem);
        for (auto& it : plan.mods) {
            if (it.isZip) continue;
            items.push_back({it.name, it.src});
        }
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return Lower(a.folder) < Lower(b.folder); });

    for (auto& it : items) {
        Mod m;
        m.folder = it.folder;
        m.dir = it.dir;
        std::string toml;
        bool hasToml = dtmm::ReadFileText(it.dir / L"mod.toml", toml);
        bool hasOverride = fs::is_directory(it.dir / L"override", ec);
        if (hasToml) {
            auto t = dtmm::ParseModToml(toml);
            if (!t.ok) { Log("mod %s: mod.toml is not valid (%s): its files are not used", m.folder.c_str(), t.error.c_str()); }
            m.name = t.keys["name"];
            m.version = t.keys["version"];
            m.loaderNeeds = t.keys["loader"];
            if (t.keys.count("game")) m.games = dtmm::TomlStringArray(t.keys["game"]);
            if (t.keys.count("events")) m.events = dtmm::TomlStringArray(t.keys["events"]);
            if (Lower(t.keys["enabled"]) == "false") { m.skipped = "enabled = false"; Log("mod %s: enabled = false, not loaded", m.folder.c_str()); s.mods.push_back(m); continue; }
            m.settings = ParseSettings(toml);
            // a mod in the game's own format (format = 2, [[item]] machines) put straight into this folder: the game
            // reads those from the player's profile, so it is copied there like a mod's official\<folder>
            if (atoi(t.keys["format"].c_str()) > 0 && toml.find("[[item]]") != std::string::npos) m.gameFormat = atoi(t.keys["format"].c_str());
        }
        for (auto& f : fs::directory_iterator(it.dir, ec)) {
            std::string ln = Lower(U8(f.path().filename()));
            if (f.is_regular_file(ec) && dtmm::EndsWith(ln, ".dll") && ln != "version.dll") m.dlls.push_back(f.path());
        }
        if (!hasToml && !hasOverride && m.dlls.empty() && !fs::is_directory(it.dir / L"sites", ec)) {
            m.skipped = "no mod.toml";
            Log("mod %s: no mod.toml, override, sites or DLL: not a mod folder, not read", m.folder.c_str());
            s.mods.push_back(m);
            continue;
        }
        if (!GameMatches(m.games)) {
            m.skipped = "made for another game build";
            std::string list;
            for (auto& g : m.games) list += (list.empty() ? "" : ", ") + g;
            Log("mod %s: made for game %s, this is %s: not loaded", m.folder.c_str(), list.c_str(), s.gameId.c_str());
            s.notices.push_back(m.folder + " is made for another game version (" + list + ")");
            s.mods.push_back(m);
            continue;
        }
        if (!m.loaderNeeds.empty() && dtmm::CompareVersions(m.loaderNeeds, kCompatVersion) > 0) {
            // made for a newer Dirt Town Mod Loader: Foreman still runs it. Mods read only the API fields of the
            // version the table reports (5), so newer calls they would use are simply not there for them.
            Log("mod %s: made for Dirt Town Mod Loader %s; Foreman runs it with that loader's API up to %s", m.folder.c_str(),
                m.loaderNeeds.c_str(), kCompatVersion);
        }
        m.loaded = true;
        Log("mod folder %s", dtmm::Replace(U8(it.dir), "\\", "/").c_str());
        g_settingRows[m.folder] = m.settings;
        s.mods.push_back(m);
    }
}

// ------------------------------------------------------------------------------------------------ data files
static void BuildOverrides() {
    State& s = S();
    std::error_code ec;
    // override\ folders first, then files next to mod.toml (those win); within each, the folder sorting last wins
    std::map<std::string, std::pair<std::string, std::string>> map;   // path -> (abs, mod)
    auto add = [&](const Mod& m, const fs::path& base, bool skipTop) {
        for (auto it = fs::recursive_directory_iterator(base, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            auto rel = fs::relative(it->path(), base, ec);
            std::string r = Lower(dtmm::U(rel.generic_wstring()));
            std::string top = r.substr(0, r.find('/'));
            if (it->is_directory(ec)) {
                if (skipTop && (top == "docs" || top == "loader" || top == "official" || top == "sites" || top == "override" || top == ".git"))
                    it.disable_recursion_pending();
                continue;
            }
            if (skipTop && r.find('/') == std::string::npos) {
                if (r == "mod.toml" || dtmm::StartsWith(r, "readme") || dtmm::EndsWith(r, ".dll") || dtmm::EndsWith(r, ".zip") ||
                    dtmm::EndsWith(r, ".pdb") || r == ".foreman_stamp")
                    continue;
            }
            auto old = map.find(r);
            if (old != map.end() && old->second.second != m.folder)
                Log("CONFLICT %s: %s replaces %s's copy", r.c_str(), m.folder.c_str(), old->second.second.c_str());
            map[r] = {dtmm::Replace(U8(it->path()), "\\", "/"), m.folder};
        }
    };
    for (auto& m : s.mods) if (m.loaded && fs::is_directory(m.dir / L"override", ec)) add(m, m.dir / L"override", false);
    for (auto& m : s.mods)
        if (m.loaded && !m.gameFormat && !fs::is_directory(m.dir / L"override", ec) && fs::is_regular_file(m.dir / L"mod.toml", ec)) add(m, m.dir, true);
    int count = 0;
    std::map<std::string, int> perMod;
    for (auto& kv : map) { s.overrides[kv.first] = kv.second.first; perMod[kv.second.second]++; count++; }
    for (auto& kv : perMod) Log("mod %s: %d data file(s)", kv.first.c_str(), kv.second);
    Log("data files from mods: %d", count);
}

// The game reads every data file through one function, bool ReadFile(const std::string& path, Out* out), the path
// a libstdc++ string. Found by its first bytes (its pushes and stack frame) on any build that keeps them.
struct GccString { const char* p; size_t n; union { char local[16]; size_t cap; }; };
using ReadFn = uintptr_t(__fastcall*)(const GccString*, void*);
static ReadFn g_readOrig = nullptr;
static std::set<std::string> g_readSeen;

static uintptr_t __fastcall ReadHook(const GccString* path, void* out) {
    if (path && path->p && path->n > 6 && path->n < 4096) {
        std::string p(path->p, path->n);
        std::string l = Lower(dtmm::Replace(p, "\\", "/"));
        size_t at = l.rfind("/data/");
        if (at != std::string::npos) {
            std::string rel = l.substr(at + 6);
            g_dataReads++;
            SpawnerNoteFile(rel);
            std::string alt;
            {
                std::lock_guard<std::recursive_mutex> lk(Mutex());
                auto it = S().overrides.find(rel);
                if (it != S().overrides.end()) alt = it->second;
            }
            if (!alt.empty()) {
                static thread_local std::string keep;
                keep = alt;
                GccString s{};
                s.p = keep.c_str();
                s.n = keep.size();
                s.cap = keep.size();
                uintptr_t r = g_readOrig(&s, out);
                std::lock_guard<std::recursive_mutex> lk(Mutex());
                if (g_readSeen.insert(rel).second) Log("override %s <- %s%s", rel.c_str(), alt.c_str(), (r & 0xff) ? "" : " (FAILED: the game's copy is used)");
                if (r & 0xff) { SpawnerNoteData(rel, out); return r; }
            }
            uintptr_t r = g_readOrig(path, out);
            if (r & 0xff) SpawnerNoteData(rel, out);
            return r;
        }
    }
    return g_readOrig(path, out);
}

static uint8_t* FindPattern(const char* pattern) {
    std::vector<int> pat;
    for (const char* p = pattern; *p;) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (*p == '?') { pat.push_back(-1); p += (p[1] == '?') ? 2 : 1; continue; }
        pat.push_back((int)strtoul(std::string(p, 2).c_str(), nullptr, 16));
        p += 2;
    }
    uint8_t* base = S().base;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    uint8_t* found = nullptr;
    int hits = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* s = base + sec->VirtualAddress;
        size_t n = sec->Misc.VirtualSize;
        for (size_t j = 0; j + pat.size() <= n; j++) {
            if (s[j] != pat[0]) continue;
            size_t k = 1;
            for (; k < pat.size(); k++) if (pat[k] >= 0 && s[j + k] != pat[k]) break;
            if (k == pat.size()) { if (!found) found = s + j; hits++; }
        }
    }
    return hits == 1 ? found : nullptr;
}

static void* AllocNear(void* where, size_t size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t a = (uintptr_t)where, gran = si.dwAllocationGranularity;
    for (uintptr_t off = gran; off < 0x70000000; off += gran) {
        for (int dir = -1; dir <= 1; dir += 2) {
            uintptr_t p = dir < 0 ? (a > off ? a - off : 0) : a + off;
            if (!p) continue;
            p &= ~(gran - 1);
            void* r = VirtualAlloc((void*)p, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (r) return r;
        }
    }
    return nullptr;
}
static void WriteAbsJump(uint8_t* at, const void* to) {
    at[0] = 0xFF; at[1] = 0x25; *(uint32_t*)(at + 2) = 0; *(const void**)(at + 6) = to;
}

static void HookReader() {
    // push r15 r14 r13 r12 rbp rdi rsi rbx; sub rsp, imm32; lea rdi,[rsp+imm32]; mov r12,rcx; lea rsi,[rsp+imm8]; mov rbx,rdx
    // FOREMAN_TEST_SKIP_PATTERN=1 (a test): as on a game build where the exact bytes changed
    bool skip = GetEnvironmentVariableW(L"FOREMAN_TEST_SKIP_PATTERN", nullptr, 0) > 0;
    uint8_t* fn = skip ? nullptr : FindPattern("41 57 41 56 41 55 41 54 55 57 56 53 48 81 EC ?? ?? 00 00 48 8D BC 24 ?? ?? 00 00 49 89 CC 48 8D 74 24 ?? 48 89 D3");
    std::string how = "pattern";
    if (!fn) {
        int callers = 0;
        fn = FindReaderByShape(&callers);
        how = "shape";
        if (fn) Log("file reader: found by its shape (called from %d places)", callers);
    }
    if (!fn) {
        uint32_t rva = CompatRva("reader", "rva");
        static const uint8_t prologue[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x55, 0x57, 0x56, 0x53, 0x48, 0x81, 0xEC};
        if (rva && IsFunctionStart(rva) && memcmp(S().base + rva, prologue, sizeof prologue) == 0) { fn = S().base + rva; how = "remote"; }
        else if (rva) Log("compat: reader.rva +0x%x is not the expected function start: not used", rva);
    }
    if (!fn) {
        SetHealth([](Health& h) { h.reader = "off"; if (h.compat.empty()) h.compat = "missing"; });
        Log("the game's file reader was not found on this build: data file overrides are off (code mods and maps still load)");
        return;
    }
    const size_t stolen = 19;   // the eight pushes (12 bytes) and sub rsp, imm32 (7): no rip-relative bytes
    auto tramp = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) return;
    memcpy(tramp, fn, stolen);
    WriteAbsJump(tramp + stolen, fn + stolen);
    g_readOrig = (ReadFn)tramp;
    DWORD old;
    VirtualProtect(fn, stolen, PAGE_EXECUTE_READWRITE, &old);
    WriteAbsJump(fn, (void*)&ReadHook);
    for (size_t i = 14; i < stolen; i++) fn[i] = 0x90;
    VirtualProtect(fn, stolen, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, stolen);
    S().readerHooked = true;
    SetHealth([&](Health& h) { h.reader = how; });
    Log("file reader hooked at dirttown.exe+0x%llx (%s)", (unsigned long long)(fn - S().base), how.c_str());
}

// ------------------------------------------------------------------------------------------------ maps, machines
std::vector<fs::path> Profiles() {
    std::vector<fs::path> out;
    wchar_t* roaming = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) return out;
    fs::path base = fs::path(roaming) / L"Dirt Town";
    CoTaskMemFree(roaming);
    std::error_code ec;
    for (auto& e : fs::directory_iterator(base, ec))
        if (e.is_directory(ec) && (fs::exists(e.path() / L"player", ec) || fs::exists(e.path() / L"saves", ec) || fs::exists(e.path() / L"sites", ec)))
            out.push_back(e.path());
    return out;
}

// What the manager could not do while the game ran (mods\.manager\pending.json): updates of mods whose DLLs were
// loaded, removals, renames, and the game's own On/Off switches (the game wrote its settings back from memory when it
// closed, so they go in again now, before it reads them). This runs first, before any mod or chained loader loads.
// Files the manager moved aside to replace them while they were in use (mods\.manager\trash) are deleted.
static void ApplyPendingChanges() {
    State& s = S();
    dtmm::EmptyTrash(s.gameDir);
    fs::path f = s.modsDir / L".manager" / L"pending.json";
    std::string text;
    if (!dtmm::ReadFileText(f, text)) return;
    dtmm::Json j = dtmm::Json::parse(text);
    std::vector<dtmm::PendingOp> ops;
    for (auto& o : j["ops"].items()) ops.push_back({o["op"].str(), o["from"].str(), o["to"].str(), o["note"].str()});
    if (ops.empty()) return;
    size_t before = ops.size();
    std::vector<std::string> log;
    dtmm::ApplyPendingOps(s.gameDir, ops, &log);
    for (auto& l : log) Log("pending change: %s", l.c_str());
    if (ops.size() == before) return;
    std::error_code ec;
    if (ops.empty()) { fs::remove(f, ec); return; }
    dtmm::Json left = dtmm::Json::array();
    for (auto& o : ops) {
        dtmm::Json x = dtmm::Json::object();
        x.set("op", o.op); x.set("from", o.from); x.set("to", o.to); x.set("note", o.note);
        left.push(x);
    }
    dtmm::Json out = dtmm::Json::object();
    out.at("ops") = left;
    dtmm::WriteFileAtomic(f, out.dump(true));
}

static void CopyIntoProfiles() {
    State& s = S();
    std::error_code ec;
    fs::path record = s.modsDir / L".foreman" / L"copies.txt";
    std::string old;
    dtmm::ReadFileText(record, old);
    std::set<std::string> before, now;
    for (auto& l : dtmm::Split(dtmm::Replace(old, "\r", ""), '\n')) if (!l.empty()) before.insert(l);
    // the game's own mod format: what the game says it reads, else a number in the settings (older installs saved 2
    // there), else the fix-up file, else 2
    int officialFormat = OfficialFormatOfGame();
    std::string from = officialFormat > 0 ? "game" : "";
    if (!officialFormat) { std::string v; if (SettingValue("foreman", "official format", v) && atoi(v.c_str()) > 0) { officialFormat = atoi(v.c_str()); from = "setting"; } }
    if (!officialFormat && (officialFormat = CompatInt("game", "official_format")) > 0) from = "remote";
    if (!officialFormat) { officialFormat = 2; from = "default"; }
    SetHealth([&](Health& h) { h.format = officialFormat; h.formatFrom = from; });
    Log("game: reads mods in its own format %d (%s)", officialFormat, from.c_str());
    auto profiles = Profiles();
    for (auto& m : s.mods) {
        if (!m.loaded) continue;
        // sites\<site>: a map, into every profile's sites folder
        for (auto& e : fs::directory_iterator(m.dir / L"sites", ec)) {
            if (!e.is_directory(ec)) continue;
            for (auto& p : profiles) {
                fs::path to = p / L"sites" / e.path().filename();
                dtmm::CopyTree(e.path(), to);
                now.insert(U8(to));
            }
            Log("mod %s: site %s in %zu profile(s)", m.folder.c_str(), U8(e.path().filename()).c_str(), profiles.size());
        }
        // the mod itself in the game's own format: into every profile's mods folder, unless the profile has that mod
        // (its id) already in a folder of its own (the player's copy, or one the game took from the Workshop)
        if (m.gameFormat) {
            if (m.gameFormat != officialFormat) {
                Log("mod %s: it is the game's mod format %d, this game reads %d: not copied", m.folder.c_str(), m.gameFormat, officialFormat);
                s.notices.push_back(m.folder + ": it is in another format of the game's mods");
            } else {
                std::string t;
                dtmm::ReadFileText(m.dir / L"mod.toml", t);
                std::string id = dtmm::ParseModToml(t).keys["id"];
                std::string folder = dtmm::SanitizeFolderName(id.empty() ? m.folder : id);
                int copies = 0;
                for (auto& p : profiles) {
                    fs::path to = p / L"mods" / dtmm::P(folder);
                    std::string other;
                    for (auto& e : fs::directory_iterator(p / L"mods", ec)) {
                        if (!e.is_directory(ec) || before.count(U8(e.path())) || now.count(U8(e.path()))) continue;
                        std::string ot;
                        if (!dtmm::ReadFileText(e.path() / L"mod.toml", ot)) continue;
                        std::string oid = dtmm::ParseModToml(ot).keys["id"];
                        if ((!id.empty() && oid == id) || Lower(U8(e.path().filename())) == Lower(folder)) { other = U8(e.path().filename()); break; }
                    }
                    if (!other.empty()) { Log("mod %s: the profile has it already (%s): not copied", m.folder.c_str(), other.c_str()); continue; }
                    dtmm::CopyTree(m.dir, to);
                    now.insert(U8(to));
                    copies++;
                }
                if (copies) Log("mod %s: the game's own format, in %d profile(s) as %s", m.folder.c_str(), copies, folder.c_str());
            }
        }
        // official\<folder>: machines in the game's own mod format, into every profile's mods folder
        for (auto& e : fs::directory_iterator(m.dir / L"official", ec)) {
            if (!e.is_directory(ec)) continue;
            std::string t;
            int format = 0;
            if (dtmm::ReadFileText(e.path() / L"mod.toml", t)) format = atoi(dtmm::ParseModToml(t).keys["format"].c_str());
            if (format != officialFormat) {
                Log("mod %s: official\\%s is the game's mod format %d, this game reads %d: not copied", m.folder.c_str(), U8(e.path().filename()).c_str(), format, officialFormat);
                s.notices.push_back(m.folder + ": its machines are in an older format of the game's mods");
                continue;
            }
            for (auto& p : profiles) {
                fs::path to = p / L"mods" / e.path().filename();
                dtmm::CopyTree(e.path(), to);
                now.insert(U8(to));
            }
            Log("mod %s: official\\%s in %zu profile(s)", m.folder.c_str(), U8(e.path().filename()).c_str(), profiles.size());
        }
    }
    // what we copied before for a mod that is gone or off now: take it out again
    for (auto& b : before) if (!now.count(b)) { dtmm::RemoveTree(dtmm::P(b)); Log("removed %s (its mod is gone or off)", b.c_str()); }
    std::string rec;
    for (auto& n : now) rec += n + "\n";
    fs::create_directories(record.parent_path(), ec);
    dtmm::WriteFileAtomic(record, rec);
}

// ------------------------------------------------------------------------------------------------ code mods
static void LoadCodeMods() {
    State& s = S();
    for (auto& m : s.mods) {
        if (!m.loaded) continue;
        for (auto& d : m.dlls) {
            HMODULE h = LoadLibraryW(d.c_str());
            if (h) { s.codeMods++; Log("code mod loaded: %s", dtmm::Replace(U8(d), "\\", "/").c_str()); }
            else Log("code mod FAILED to load (error %lu): %s", GetLastError(), U8(d).c_str());
        }
    }
}

bool ModIsLoaded(const std::string& folder) {
    for (auto& m : S().mods) if (Lower(m.folder) == Lower(folder)) return m.loaded;
    return false;
}

// ------------------------------------------------------------------------------------------------ HookCall
static std::map<uint32_t, void*> g_hooked;   // call site -> current target

static int HookCallAt(const char* mod, uint32_t site, uint32_t target, void* fn, void** orig, bool over) {
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    uint8_t* at = S().base + site;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(at, &mbi, sizeof mbi) || !(mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE))) {
        Log("%s: HookCall at +0x%x: not code", mod, site);
        return 0;
    }
    if (at[0] != 0xE8 && at[0] != 0xE9) { Log("%s: HookCall at +0x%x: not a call or jmp (another game build?)", mod, site); return 0; }
    uint8_t* cur = at + 5 + *(int32_t*)(at + 1);
    auto prev = g_hooked.find(site);
    bool theirs = false;
    if (prev == g_hooked.end() && cur != S().base + target) {
        // outside the game's code: another loader's hook (its thunk lies near the game, not in it)
        auto nt = (IMAGE_NT_HEADERS*)(S().base + ((IMAGE_DOS_HEADER*)S().base)->e_lfanew);
        bool inGame = cur >= S().base && cur < S().base + nt->OptionalHeader.SizeOfImage;
        if (!over || inGame) {
            Log("%s: HookCall at +0x%x: it calls +0x%llx, not +0x%x (another game build?)", mod, site, (unsigned long long)(cur - S().base), target);
            return 0;
        }
        theirs = true;
    }
    // the previous target: the game's function, the mod that hooked this call before, or another loader's hook
    void* before = theirs ? (void*)cur : prev == g_hooked.end() ? (void*)(S().base + target) : prev->second;
    if (theirs) Log("%s: the call at dirttown.exe+0x%x is hooked by another loader already: Foreman's hook calls theirs", mod, site);
    auto thunk = (uint8_t*)AllocNear(at, 64);
    if (!thunk) { Log("%s: HookCall: no memory near the game", mod); return 0; }
    WriteAbsJump(thunk, fn);
    if (orig) *orig = before;
    DWORD old;
    VirtualProtect(at + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    *(int32_t*)(at + 1) = (int32_t)(thunk - (at + 5));
    VirtualProtect(at + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    g_hooked[site] = fn;
    Log("%s: hooked the call at dirttown.exe+0x%x", mod, site);
    return 1;
}

int HookCallImpl(const char* mod, uint32_t site, uint32_t target, void* fn, void** orig) { return HookCallAt(mod, site, target, fn, orig, false); }
int HookCallOver(const char* mod, uint32_t site, uint32_t target, void* fn, void** orig) { return HookCallAt(mod, site, target, fn, orig, true); }

// ------------------------------------------------------------------------------------------------ crash note
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* e) {
    void* addr = e->ExceptionRecord->ExceptionAddress;
    HMODULE h = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &h))
        GetModuleFileNameW(h, name, MAX_PATH);
    Log("CRASH %08lx at %s+0x%llx", e->ExceptionRecord->ExceptionCode, U8(fs::path(name).filename()).c_str(),
        (unsigned long long)((uint8_t*)addr - (uint8_t*)h));
    // the calls that led there (module+offset), so a report says which code ran; repeats are counted, not listed
    {
        static char line[2048];   // static: a stack overflow leaves little room
        CONTEXT c = *e->ContextRecord;
        int n = 0, len = 0, rep = 0;
        DWORD64 last = 0;
        line[0] = 0;
        for (int i = 0; i < 256 && c.Rip && len < (int)sizeof line - 80; i++) {
            DWORD64 imageBase = 0;
            auto fe = RtlLookupFunctionEntry(c.Rip, &imageBase, nullptr);
            if (c.Rip == last) rep++;
            else {
                if (rep) len += _snprintf_s(line + len, sizeof line - len, _TRUNCATE, " (x%d)", rep + 1);
                rep = 0;
                HMODULE m = nullptr;
                char mn[MAX_PATH] = "?";
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)c.Rip, &m)) {
                    GetModuleFileNameA(m, mn, MAX_PATH);
                    char* b = strrchr(mn, '\\');
                    if (b) memmove(mn, b + 1, strlen(b));
                }
                if (n++ < 24) len += _snprintf_s(line + len, sizeof line - len, _TRUNCATE, "%s%s+0x%llx", n > 1 ? " < " : "", mn,
                                                 (unsigned long long)(c.Rip - (DWORD64)m));
            }
            last = c.Rip;
            if (!fe) { c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8; continue; }   // a leaf function
            void* hd = nullptr; DWORD64 fr = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, c.Rip, fe, &c, &hd, &fr, nullptr);
        }
        if (rep) _snprintf_s(line + len, sizeof line - len, _TRUNCATE, " (x%d)", rep + 1);
        Log("CRASH calls: %s", line);
    }
    return g_prevFilter ? g_prevFilter(e) : EXCEPTION_CONTINUE_SEARCH;
}

// ------------------------------------------------------------------------------------------------ other loaders
// <game>\foreman_chain_*.dll: loaders that were installed before Foreman (the installer keeps them running). They load
// first, so they set themselves up as they always did; one that answers the Dirt Town Mod Loader's API keeps handling
// the mods folder (files, maps, machines, code mods) and Foreman does not do that work a second time.
static void LoadChain() {
    State& s = S();
    std::error_code ec;
    std::vector<fs::path> dlls;
    for (auto& e : fs::directory_iterator(s.gameDir, ec)) {
        std::string n = Lower(U8(e.path().filename()));
        if (e.is_regular_file(ec) && n.rfind("foreman_chain_", 0) == 0 && dtmm::EndsWith(n, ".dll")) dlls.push_back(e.path());
    }
    std::sort(dlls.begin(), dlls.end());
    for (auto& d : dlls) {
        std::string prod = dtmm::FileProductName(d), ver = dtmm::FileVersionString(d);
        HMODULE h = LoadLibraryW(d.c_str());
        if (!h) { Log("chain: %s could not be loaded (error %lu)", U8(d.filename()).c_str(), GetLastError()); continue; }
        s.chain.push_back(h);
        bool ml = GetProcAddress(h, "ModLoaderApi") != nullptr;
        Log("chain: %s loaded (%s %s)%s", U8(d.filename()).c_str(), prod.empty() ? "a loader" : prod.c_str(), ver.c_str(),
            ml ? ", it answers the Dirt Town Mod Loader's API" : "");
        if (ml && !s.chainMl) { s.chainMl = h; s.chainMlName = prod.empty() ? U8(d.filename()) : prod + " " + ver; }
    }
    if (s.chainMl) Log("chain: %s handles the mods folder; Foreman adds its own window and API", s.chainMlName.c_str());
}

// ================================================================================================ start
static void Start() {
    State& s = S();
    wchar_t exe[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    s.gameDir = fs::path(exe).parent_path();
    s.modsDir = s.gameDir / L"mods";
    s.configsDir = s.gameDir / L"mod_configs";
    s.gameDirW = s.gameDir.wstring();
    s.modsDirW = s.modsDir.wstring();
    std::error_code ec;
    fs::create_directories(s.modsDir, ec);
    g_log = _wfsopen((s.modsDir / L"foreman.log").c_str(), L"wb", _SH_DENYWR);
    ReadGameInfo();
    Log("%s %s, game folder %s", kName, kVersion, dtmm::Replace(U8(s.gameDir), "\\", "/").c_str());
    Log("game: Dirt Town %s %s, Steam branch %s, Steam build %s", s.gameVersion.c_str(), s.gameId.c_str(), s.steamBranch.c_str(), s.steamBuild.c_str());
    g_prevFilter = SetUnhandledExceptionFilter(CrashFilter);
    // Foreman's own settings
    {
        Mod self;
        self.folder = "foreman";
        self.name = "Foreman Mod Loader";
        self.settings = {{"official format", "auto", "The game's own mod format that machines in mods' official folders must have to be copied. auto: the one the game says it reads."},
                         {"show notes", "true", "true: notes from Foreman and mods at the top of the screen."}};
        g_settingRows["foreman"] = self.settings;
        WriteIni(self);
    }
    ApplyPendingChanges();
    LoadChain();
    ScanMods();
    InitApis();
    if (!s.chainMl) {
        for (auto& m : s.mods) if (m.loaded) WriteIni(m);
        BuildOverrides();
        HookReader();
        SetupSpawner();          // before the code mods, so a mod's hook on the same call chains onto Foreman's
        SetupMouse();
        CopyIntoProfiles();
        LoadCodeMods();
    } else {
        // the other loader runs the mods; Foreman only makes sure its own manager is in
        for (auto& m : s.mods) {
            if (!m.loaded || Lower(m.folder) != "mod_manager") continue;
            WriteIni(m);
            for (auto& d : m.dlls) if (LoadLibraryW(d.c_str())) { s.codeMods++; Log("code mod loaded: %s", dtmm::Replace(U8(d), "\\", "/").c_str()); }
        }
        // Foreman's windows need the mouse (on top of the other loader's own cursor hooks, if it has any)
        SetupMouse();
        // the F10 spawner is Foreman's own: set it up too, a little later, once the other loader's mods made their hooks
        HANDLE t = CreateThread(nullptr, 0, [](void*) -> DWORD {
            Sleep(10 * 1000);
            SetupSpawner();
            return 0;
        }, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    StartFrameHook();
    {
        HANDLE t = CreateThread(nullptr, 0, [](void*) -> DWORD {
            Sleep(90 * 1000);
            SetHealth([](Health& h) { h.reads = g_dataReads.load(); });
            Log("health: reader %s (%d data reads), game UI %s, spawner %s, mod format %d (%s)%s", HealthNow().reader.c_str(), HealthNow().reads,
                HealthNow().ui.c_str(), HealthNow().spawner.c_str(), HealthNow().format, HealthNow().formatFrom.c_str(),
                HealthNow().compat.empty() ? "" : (", fix-up file " + HealthNow().compat).c_str());
            return 0;
        }, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    int loaded = 0;
    for (auto& m : s.mods) if (m.loaded) loaded++;
    Log("ready: %d mod(s), %d code mod DLL(s)", loaded, s.codeMods);
    if (!s.notices.empty())
        for (auto& n : s.notices) Log("notice for the player: %s", n.c_str());
}

// the game's entry point runs this first (DllMain must not load libraries or start threads that wait on it)
static uint8_t g_entrySaved[14];
static uint8_t* g_entry = nullptr;

static DWORD WINAPI EntryHook(void* arg) {
    DWORD old;
    VirtualProtect(g_entry, sizeof g_entrySaved, PAGE_EXECUTE_READWRITE, &old);
    memcpy(g_entry, g_entrySaved, sizeof g_entrySaved);
    VirtualProtect(g_entry, sizeof g_entrySaved, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_entry, sizeof g_entrySaved);
    __try { Start(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("Foreman: start failed (exception %08lx); the game starts without mods", GetExceptionCode()); }
    return ((DWORD(WINAPI*)(void*))g_entry)(arg);
}

static void HookEntry() {
    uint8_t* base = (uint8_t*)GetModuleHandleW(nullptr);
    S().base = base;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    g_entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    memcpy(g_entrySaved, g_entry, sizeof g_entrySaved);
    DWORD old;
    VirtualProtect(g_entry, sizeof g_entrySaved, PAGE_EXECUTE_READWRITE, &old);
    WriteAbsJump(g_entry, (void*)&EntryHook);
    VirtualProtect(g_entry, sizeof g_entrySaved, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_entry, sizeof g_entrySaved);
}

}  // namespace fm

// ================================================================================================ version.dll
// Every function of Windows' version.dll, passed on to the real one in System32.
static HMODULE RealVersion() {
    static HMODULE h = [] {
        wchar_t p[MAX_PATH];
        GetSystemDirectoryW(p, MAX_PATH);
        wcscat_s(p, L"\\version.dll");
        return LoadLibraryW(p);
    }();
    return h;
}
using Any8 = intptr_t (WINAPI*)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t);
#define FM_FORWARD(name)                                                                                            \
    extern "C" intptr_t WINAPI P_##name(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e, intptr_t f,       \
                                        intptr_t g, intptr_t h) {                                                    \
        static Any8 fn = (Any8)(void*)GetProcAddress(RealVersion(), #name);                                          \
        return fn ? fn(a, b, c, d, e, f, g, h) : 0;                                                                  \
    }
FM_FORWARD(GetFileVersionInfoA)
FM_FORWARD(GetFileVersionInfoByHandle)
FM_FORWARD(GetFileVersionInfoExA)
FM_FORWARD(GetFileVersionInfoExW)
FM_FORWARD(GetFileVersionInfoSizeA)
FM_FORWARD(GetFileVersionInfoSizeExA)
FM_FORWARD(GetFileVersionInfoSizeExW)
FM_FORWARD(GetFileVersionInfoSizeW)
FM_FORWARD(GetFileVersionInfoW)
FM_FORWARD(VerFindFileA)
FM_FORWARD(VerFindFileW)
FM_FORWARD(VerInstallFileA)
FM_FORWARD(VerInstallFileW)
FM_FORWARD(VerLanguageNameA)
FM_FORWARD(VerLanguageNameW)
FM_FORWARD(VerQueryValueA)
FM_FORWARD(VerQueryValueW)

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        fm::g_self = h;
        // only in the game itself (other programs that load a version.dll from this folder are left alone)
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring n = fm::fs::path(exe).filename().wstring();
        for (auto& c : n) c = towlower(c);
        // only as the game's own version.dll (a copy loaded from elsewhere, say by another loader, stays idle)
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(h, self, MAX_PATH);
        fm::fs::path me(self);
        std::error_code ec;
        bool ours = fm::fs::equivalent(me, fm::fs::path(exe).parent_path() / L"version.dll", ec);
        if (n == L"dirttown.exe" && ours) fm::HookEntry();
    }
    return TRUE;
}

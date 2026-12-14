// Foreman's spawner: puts any machine, attachment or trailer the game knows beside the player, with the game's own
// "spawn beside" routine (the one its forward station and respawn use), so the machine is a normal one: it is the
// player's, it is saved, and in a multiplayer game a guest's request goes to the host like the game's own.
//
// Nothing is pinned to a game build. At start Foreman finds, in the loaded game:
//   SpawnBeside  the function that uses the text "spawn beside: %s asked of the host"
//                int SpawnBeside(Site*, const std::string& cls, std::string* why_not, bool)  (-1 refused, -2 asked the host)
//   Step         the site's step: the one function that calls two or more of SpawnBeside's callers
//   the call     the place that calls Step (dirttown.exe+0x8a5021 on 0.2.0 5c25db8fe242), hooked like a mod's HookCall
// Spawns asked for from the UI wait in a queue and run right after the site's next step, on the game's thread.
//
// Removing uses the game's own "send back" the same way:
//   SendBack     the function that uses the text "send back: %s asked of the host"
//                int SendBack(Site*, const std::string& cls, std::string* why_not)  (-1 refused, -2 asked the host)
//                It takes the first of the player's machines of that class on the site (game or mod machine alike).
#include "fm_internal.h"

#include "../core/util.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace fm {

namespace {

struct GccStr {                       // a libstdc++ std::string, as the game's code expects it
    char* p;
    size_t n;
    union { char local[16]; size_t cap; };
};

using SpawnFn = int(__fastcall*)(void* site, const GccStr* cls, GccStr* whyNot, uint8_t flag);
using StepFn = uintptr_t(__fastcall*)(void* site);
using SendBackFn = int(__fastcall*)(void* site, const GccStr* cls, GccStr* whyNot);

SpawnFn g_spawn = nullptr;
SendBackFn g_sendBack = nullptr;
StepFn g_stepOrig = nullptr;
void* g_site = nullptr;               // the site of the last step (null: no site yet)
int64_t g_siteTick = 0;
std::string g_status = "it is still starting, try again in a few seconds";  // why the spawner is off, when it is (under g_statusMu: the UI reads it)
std::mutex g_statusMu;
void SetStatus(const std::string& s) { std::lock_guard<std::mutex> lk(g_statusMu); g_status = s; }

std::mutex g_mu;
struct Ask { bool remove; std::string cls; };
std::deque<Ask> g_queue;              // spawns and send-backs waiting for the next step
std::string g_result;                 // the last spawn's answer, for the UI
int g_resultSerial = 0;
std::set<std::string> g_classes;      // machines/<class>.toml the game has read
std::map<std::string, int> g_kinds;   // class -> 0 vehicle, 1 attachment, 2 trailer (from its file, or its mod's type)
struct ModItem { std::string id, label; int kind = -1; };
std::vector<ModItem> g_modItems;      // [[item]] ids of the game's own mods in the profiles
int64_t g_modItemsAt = 0;

// The game's own list of what its spawn takes (the one its "spawnable: ..." log line prints): the station's catalog,
// game machines and mods' items alike, each asked "can it be spawned". Found by that log line; when it is not there,
// the list falls back to the machine files the game has read.
struct CatSpan { const uint8_t* data; int64_t count; };     // 32-byte rows: const char* class at +0, 1 at +0x18 for an implement
struct CatView { size_t len; const char* p; };              // a std::string_view as the game passes it
using CatalogFn = CatSpan*(__fastcall*)(CatSpan* out);
using SpawnableFn = bool(__fastcall*)(const CatView* cls);
// Putting a spawned machine beside the player. The game's spawn is a delivery: it builds the machine, then puts it
// down at the forward station's delivery area. Its dirt bike call puts one beside the player instead; Foreman does
// the same for the machine it just spawned, with the call's own parts (found in the call routine, the one that logs
// "called: %s for player %d at ..."):
//   Lookup   A(&site->players, player + site->base)  and  Walker = B(site, that)   (the player's figure)
//   SpotNear(out, site, walker, machine)             out: three floats (x and the other ground axis first), 1 at +0xc when there is clear ground
//   PutDown(site, machine, player, const float* xyz, int)   the one that logs "put down: %s at ..."
using LookupFn = void*(__fastcall*)(void* players, int64_t key);
using WalkerFn = void*(__fastcall*)(void* site, void* entry);
using SpotFn = void(__fastcall*)(void* out, void* site, void* walker, int machine);
using PutDownFn = bool(__fastcall*)(void* site, size_t machine, int player, const float* xyz, int flag);
LookupFn g_lookup = nullptr;
WalkerFn g_walker = nullptr;
SpotFn g_spot = nullptr;
PutDownFn g_putDown = nullptr;
uint32_t g_offPlayers = 0, g_offBase = 0, g_offPlayer = 0;   // site->players, site->base, site->the local player

CatalogFn g_catalog = nullptr;
SpawnableFn g_spawnable = nullptr;
struct CatRow { std::string cls; bool vehicle; };
std::vector<CatRow> g_catRows;        // the game's spawnable classes (empty: not read yet, or not found)
bool g_catOk = false;
int64_t g_catAt = 0;

// the machines of the game's own mods (format 2: <profile>\mods\<mod>\mod.toml, [[item]] id = "..."), by item id
void ScanModItems() {
    std::vector<ModItem> items;
    std::set<std::string> seen;
    std::error_code ec;
    for (auto& prof : Profiles()) {
        for (auto& e : std::filesystem::directory_iterator(prof / L"mods", ec)) {
            std::string text;
            if (!e.is_directory(ec) || !dtmm::ReadFileText(e.path() / L"mod.toml", text)) continue;
            std::string modName, cur;
            bool inItem = false, inCatalog = false;
            std::vector<std::pair<std::string, int>> ids;
            for (auto line : dtmm::Split(dtmm::Replace(text, "\r", ""), '\n')) {
                line = dtmm::Trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') { inItem = line == "[[item]]" || line == "[[catalog]]"; inCatalog = line == "[[catalog]]"; continue; }
                size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string key = dtmm::Trim(line.substr(0, eq)), val = dtmm::Trim(line.substr(eq + 1));
                if (val.size() >= 2 && (val.front() == '"' || val.front() == '\'')) val = val.substr(1, val.find(val.front(), 1) - 1);
                else if (val.find('#') != std::string::npos) val = dtmm::Trim(val.substr(0, val.find('#')));
                if (!inItem && key == "name") modName = val;
                if (inItem && (key == "id" || (inCatalog && key == "name")) && !val.empty()) ids.push_back({val, -1});
                if (inItem && (key == "type" || key == "kind") && !ids.empty()) {
                    std::string t = dtmm::Lower(val);
                    ids.back().second = t == "attachment" ? 1 : (t == "towed" || t == "trailer") ? 2 : (t == "machine" || t == "vehicle") ? 0 : -1;
                }
            }
            if (modName.empty()) modName = U8(e.path().filename());
            for (auto& id : ids)
                if (seen.insert(id.first).second) items.push_back({id.first, modName, id.second});
        }
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_modItems = items;
}

struct Image {
    uint8_t* base = nullptr;
    std::vector<std::pair<uint8_t*, size_t>> code, all;
};
Image Img() {
    Image im;
    im.base = S().base;
    auto nt = (IMAGE_NT_HEADERS*)(im.base + ((IMAGE_DOS_HEADER*)im.base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        std::pair<uint8_t*, size_t> r{im.base + sec->VirtualAddress, sec->Misc.VirtualSize};
        im.all.push_back(r);
        if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) im.code.push_back(r);
    }
    return im;
}

// the start of the function an address is in (from the exception tables; chained parts lead to their function)
uint8_t* FunctionOf(uint8_t* at) {
    DWORD64 base = 0;
    auto rf = RtlLookupFunctionEntry((DWORD64)at, &base, nullptr);
    for (int guard = 0; rf && guard < 8; guard++) {
        auto ui = (uint8_t*)(base + rf->UnwindData);
        uint8_t flags = ui[0] >> 3, codes = ui[2];
        if (!(flags & UNW_FLAG_CHAININFO)) return (uint8_t*)(base + rf->BeginAddress);
        rf = (PRUNTIME_FUNCTION)(ui + 4 + ((codes + 1) & ~1) * 2);
    }
    return rf ? (uint8_t*)(base + rf->BeginAddress) : nullptr;
}

uint8_t* FindString(const Image& im, const char* s) {
    size_t n = strlen(s) + 1;                  // with its terminating zero: the whole text, not a longer one's start
    for (auto& r : im.all) {
        if (r.second < n) continue;
        for (size_t i = 0; i + n <= r.second; i++)
            if (r.first[i] == (uint8_t)s[0] && memcmp(r.first + i, s, n) == 0 && (i == 0 || r.first[i - 1] == 0)) return r.first + i;
    }
    return nullptr;
}

// every lea reg, [rip+x] that loads target
std::vector<uint8_t*> LeasOf(const Image& im, uint8_t* target) {
    std::vector<uint8_t*> out;
    for (auto& r : im.code)
        for (size_t i = 0; i + 7 <= r.second; i++) {
            uint8_t* p = r.first + i;
            if ((p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 0x05 && p + 7 + *(int32_t*)(p + 3) == target)
                out.push_back(p);
        }
    return out;
}

// every call rel32 to target
std::vector<uint8_t*> CallsTo(const Image& im, uint8_t* target) {
    std::vector<uint8_t*> out;
    for (auto& r : im.code)
        for (size_t i = 0; i + 5 <= r.second; i++) {
            uint8_t* p = r.first + i;
            if (p[0] == 0xE8 && p + 5 + *(int32_t*)(p + 1) == target) out.push_back(p);
        }
    return out;
}

void Answer(const std::string& text) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_result = text;
    g_resultSerial++;
}

std::string Pretty(const std::string& cls) {
    std::string s = cls;
    std::replace(s.begin(), s.end(), '_', ' ');
    if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}

// the game's call, apart (a fault in it must not take the game down with it)
int CallSpawn(void* site, const GccStr* name, GccStr* why, bool* faulted) {
    __try {
        return g_spawn(site, name, why, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *faulted = true;
        return -1;
    }
}

// the spawned machine beside the player: 1 put down there, 0 no clear ground, -1 a fault (the parts are dropped)
int PutBeside(void* site, int machine, float* at) {
    __try {
        uint8_t* st = (uint8_t*)site;
        int player = *(int*)(st + g_offPlayer);
        void* entry = g_lookup(st + g_offPlayers, (int64_t)player + *(int64_t*)(st + g_offBase));
        void* walker = entry ? g_walker(site, entry) : nullptr;
        if (!walker) return 0;
        alignas(16) uint8_t out[64] = {};
        g_spot(out, site, walker, machine);
        if (!out[0xc]) return 0;
        memcpy(at, out, 12);
        return g_putDown(site, (size_t)machine, player, (const float*)out, 1) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void RunSpawn(void* site, const std::string& cls) {
    // the class: a short one lives in the string's own buffer, a longer one in ours (the game only reads it)
    static thread_local std::string keep;
    keep = cls;
    GccStr name{};
    if (cls.size() < 16) {
        memcpy(name.local, cls.c_str(), cls.size() + 1);
        name.p = name.local;
    } else {
        name.p = keep.data();
        name.cap = keep.size();
    }
    name.n = cls.size();
    GccStr why{};
    why.p = why.local;
    why.n = 0;
    why.local[0] = 0;
    bool faulted = false;
    int r = CallSpawn(site, &name, &why, &faulted);
    if (faulted) {
        Log("spawner: %s: the game's spawn stopped with an error; the spawner is off until the game restarts", cls.c_str());
        g_spawn = nullptr;
        SetStatus("the game's spawn did not work on this build");
        Answer(Pretty(cls) + ": the game's spawn did not work on this game version. The spawner is off.");
        return;
    }
    // a longer reason sits in memory the game gave it; it stays (a few bytes, only when a spawn is refused)
    std::string reason = why.p && why.n && why.n < 512 ? std::string(why.p, why.n) : "";
    if (r == -1) {
        Log("spawner: %s refused: %s", cls.c_str(), reason.c_str());
        Answer(Pretty(cls) + " was not spawned: " + (reason.empty() ? "the game refused it" : reason) + ".");
    } else if (r == -2) {
        Log("spawner: %s asked of the host", cls.c_str());
        Answer(Pretty(cls) + ": asked the host of this game; it comes in a moment.");
    } else {
        // the game delivers it to the forward station; put it beside the player like the dirt bike's call
        int put = 0;
        float at[3] = {};
        if (g_putDown && g_spot && g_walker && g_lookup) {
            put = PutBeside(site, r, at);
            if (put < 0) {
                Log("spawner: putting %s beside the player stopped with an error: spawns stay at the forward station", cls.c_str());
                g_putDown = nullptr;
            }
        }
        if (put > 0) {
            Log("spawner: %s spawned beside the player (%d) at (%.1f, %.1f)", cls.c_str(), r, at[0], at[1]);
            Answer(Pretty(cls) + " is beside you.");
        } else {
            Log("spawner: %s spawned (%d) at the forward station%s", cls.c_str(), r, put == 0 && g_putDown ? ": no clear ground beside the player" : "");
            Answer(Pretty(cls) + " is at the forward station" + (put == 0 && g_putDown ? " (no clear ground beside you)." : "."));
        }
    }
}

int CallSendBack(void* site, const GccStr* name, GccStr* why, bool* faulted) {
    __try {
        return g_sendBack(site, name, why);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *faulted = true;
        return -1;
    }
}

void RunSendBack(void* site, const std::string& cls) {
    static thread_local std::string keep;
    keep = cls;
    GccStr name{};
    if (cls.size() < 16) {
        memcpy(name.local, cls.c_str(), cls.size() + 1);
        name.p = name.local;
    } else {
        name.p = keep.data();
        name.cap = keep.size();
    }
    name.n = cls.size();
    GccStr why{};
    why.p = why.local;
    why.n = 0;
    why.local[0] = 0;
    bool faulted = false;
    int r = CallSendBack(site, &name, &why, &faulted);
    if (faulted) {
        Log("spawner: %s: the game's send back stopped with an error; removing is off until the game restarts", cls.c_str());
        g_sendBack = nullptr;
        Answer(Pretty(cls) + ": the game's send back did not work on this game version. Removing is off.");
        return;
    }
    std::string reason = why.p && why.n && why.n < 512 ? std::string(why.p, why.n) : "";
    if (r == -1) {
        Log("spawner: send back %s refused: %s", cls.c_str(), reason.c_str());
        Answer(Pretty(cls) + " was not removed: " + (reason.empty() ? "the game refused it" : reason) + ".");
    } else if (r == -2) {
        Log("spawner: send back %s asked of the host", cls.c_str());
        Answer(Pretty(cls) + ": asked the host of this game to remove it.");
    } else {
        Log("spawner: %s sent back (%d)", cls.c_str(), r);
        Answer(Pretty(cls) + " was removed.");
    }
}

// the game's catalog, read apart (no C++ objects: a wrong guess at its layout only faults inside the __try)
struct CatOut { char cls[64]; uint8_t vehicle; };
static int ReadCatalog(CatOut* out, int cap) {
    __try {
        CatSpan span{};
        CatSpan* s = g_catalog(&span);
        if (!s || !s->data || s->count <= 0 || s->count > 4096) return -1;
        int n = 0;
        for (int64_t i = 0; i < s->count && n < cap; i++) {
            const uint8_t* row = s->data + i * 32;
            const char* name = *(const char* const*)row;
            if (!name) continue;
            size_t len = strnlen(name, 64);
            if (!len || len >= 64) continue;
            CatView v{len, name};
            if (!g_spawnable(&v)) continue;
            memcpy(out[n].cls, name, len);
            out[n].cls[len] = 0;
            out[n].vehicle = row[0x18] == 0;     // the station's mark: 1 an implement (bucket, breaker), 0 a machine
            n++;
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -2;
    }
}

void RefreshCatalog() {
    static CatOut rows[512];
    int n = ReadCatalog(rows, 512);
    if (n < 0) {
        Log("spawner: the game's list of spawnable machines could not be read (%d): the list comes from the files the game read", n);
        g_catalog = nullptr;
        g_spawnable = nullptr;
        std::lock_guard<std::mutex> lk(g_mu);
        g_catOk = false;
        g_catRows.clear();
        return;
    }
    std::vector<CatRow> list;
    for (int i = 0; i < n; i++) {
        std::string c = rows[i].cls;
        bool clean = std::all_of(c.begin(), c.end(), [](char ch) { return ch > ' ' && ch < 127 && ch != '\t'; });
        if (clean) list.push_back({c, rows[i].vehicle != 0});
    }
    std::lock_guard<std::mutex> lk(g_mu);
    bool changed = !g_catOk || list.size() != g_catRows.size();
    for (size_t i = 0; !changed && i < list.size(); i++) changed = list[i].cls != g_catRows[i].cls;
    g_catRows = list;
    g_catOk = true;
    if (changed) {
        std::string names;
        for (auto& r : list) names += (names.empty() ? "" : ", ") + r.cls;
        Log("spawner: the game spawns %zu machine(s): %s", list.size(), names.c_str());
    }
}

uintptr_t __fastcall StepHook(void* site) {
    uintptr_t r = g_stepOrig(site);      // the game's step (and any mod's hook on it) first, untouched
    g_site = site;
    g_siteTick = (int64_t)GetTickCount64();
    if (g_catalog && g_spawnable && g_siteTick - g_catAt > 5000) {   // on the game's thread; a few times a minute
        g_catAt = g_siteTick;
        RefreshCatalog();
    }
    std::deque<Ask> todo;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        todo.swap(g_queue);
    }
    for (auto& a : todo) {
        if (a.remove) { if (g_sendBack) RunSendBack(site, a.cls); }
        else if (g_spawn) RunSpawn(site, a.cls);
    }
    return r;
}

}  // namespace

void SpawnerNoteFile(const std::string& rel) {
    // "machines/<class>.toml" (not "machines/<class>.walk.toml" or a subfolder)
    if (rel.rfind("machines/", 0) != 0 || rel.size() < 15) return;
    std::string name = rel.substr(9);
    if (name.size() < 6 || name.compare(name.size() - 5, 5, ".toml") != 0) return;
    name.resize(name.size() - 5);
    if (name.empty() || name.find('/') != std::string::npos || name.find('.') != std::string::npos) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_classes.insert(name);
}

// the bytes the game read (no C++ objects here: a bad guess at its layout only faults inside the __try)
static size_t CopyRead(const void* out, char* buf, size_t cap) {
    __try {
        const char* p = ((const char* const*)out)[0];
        uintptr_t x = ((const uintptr_t*)out)[1];
        size_t n = x < (1u << 26) ? (size_t)x : (x > (uintptr_t)p && x - (uintptr_t)p < (1u << 26)) ? (size_t)(x - (uintptr_t)p) : 0;
        if (!p || !n) return 0;
        if (n > cap) n = cap;
        memcpy(buf, p, n);
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// What a machine file makes: a vehicle (a seat or an engine), a trailer (none, but an eye to hitch to, or wheels) or an
// attachment (the rest: buckets, boxes). The game read it into a libstdc++ string or a byte vector: {data, size} or
// {begin, end}; anything else is left alone.
void SpawnerNoteData(const std::string& rel, const void* out) {
    if (!out || rel.rfind("machines/", 0) != 0 || rel.size() < 15 || rel.compare(rel.size() - 5, 5, ".toml") != 0) return;
    std::string name = rel.substr(9, rel.size() - 14);
    if (name.empty() || name.find('/') != std::string::npos || name.find('.') != std::string::npos) return;
    static thread_local std::vector<char> buf(1 << 20);
    size_t got = CopyRead(out, buf.data(), buf.size());
    if (!got) return;
    std::string text(buf.data(), got);
    auto has = [&](const char* sec) { return text.find(sec) != std::string::npos; };
    // the game's own files: a machine has [drive] (and most a [cab]); a mod's may name its seat or engine instead
    bool driven = has("[drive]") || has("[cab]") || has("[[seat]]") || has("[[engine]]") || has("[[driver]]") || has("[engine]") ||
                  has("[[wheel_drive]]");
    // <class>_rig.toml: the tracks, hoses and cylinders of a machine's animation, nothing to spawn
    // (public 0.2.0 rigs have [path]; staging2 3c3449b46d64 rewrote them as [[posed]] [[road_wheel]] [[beam]] [[pinned_ram]] [[chain]])
    bool bodyless = !has("[body]") && !has("[mesh]") && !has("[frame]");
    bool rigName = name.size() > 4 && name.compare(name.size() - 4, 4, "_rig") == 0;
    bool rig = bodyless && (rigName || has("[path]") || has("[[posed]]") || has("[[pinned_ram]]") || has("[[beam]]") ||
                            has("[[chain]]") || has("[[road_wheel]]") || has("[[rigid_axle]]"));
    bool eye = false;
    for (auto& line : dtmm::Split(text, '\n')) { std::string t = dtmm::Trim(line); if (t.rfind("eye", 0) == 0 && t.find('=') != std::string::npos && dtmm::Trim(t.substr(3, t.find('=') - 3)).empty()) { eye = true; break; } }
    bool rolls = has("[wheels]") || has("[[axle]]") || has("[[bogie]]");
    int kind = rig ? 3 : driven ? 0 : (eye || rolls) ? 2 : 1;
    std::string secs;
    for (auto& line : dtmm::Split(text, '\n')) {
        std::string t = dtmm::Trim(line);
        if (t.size() > 2 && t[0] == '[' && (isalpha((unsigned char)t[1]) || t[1] == '[') && secs.size() < 160 && secs.find(t) == std::string::npos) secs += t + " ";
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_kinds.count(name) && g_kinds[name] == kind) return;
    g_kinds[name] = kind;
    Log("spawner: %s: %s (%s)", name.c_str(), kind == 0 ? "vehicle" : kind == 1 ? "attachment" : kind == 2 ? "trailer" : "a rig, not listed", secs.c_str());
}

// The spawn routine, the site's step and the call of the step from the fix-up file (all checked against the game).
static bool SpawnerFromCompat(const Image& im, uint8_t** spawn, uint8_t** step, uint8_t** call) {
    uint32_t sp = CompatRva("spawner", "spawn_rva"), st = CompatRva("spawner", "step_rva"), ca = CompatRva("spawner", "step_call_rva");
    if (!sp || !st || !ca) return false;
    uint8_t* c = im.base + ca;
    bool ok = IsFunctionStart(sp) && IsFunctionStart(st) && c[0] == 0xE8 && c + 5 + *(int32_t*)(c + 1) == im.base + st;
    if (!ok) { Log("compat: the spawner's addresses do not match this game: not used"); return false; }
    *spawn = im.base + sp; *step = im.base + st; *call = c;
    return true;
}

void SetupSpawner() {
    Image im = Img();
    uint8_t* text = FindString(im, "spawn beside: %s asked of the host at tick %d");
    if (!text) text = FindString(im, "spawn beside: %s asked of the host");
    auto leas = text ? LeasOf(im, text) : std::vector<uint8_t*>{};
    uint8_t* spawn = leas.size() == 1 ? FunctionOf(leas[0]) : nullptr;
    uint8_t* step = nullptr;
    std::vector<uint8_t*> stepCalls;
    std::string how = "ok";
    if (spawn) {
        // its callers, and the step that calls two or more of them
        std::set<uint8_t*> callers;
        for (auto c : CallsTo(im, spawn)) if (auto f = FunctionOf(c)) callers.insert(f);
        std::map<uint8_t*, std::set<uint8_t*>> stepOf;
        for (auto c : callers)
            for (auto call : CallsTo(im, c))
                if (auto f = FunctionOf(call)) stepOf[f].insert(c);
        for (auto& kv : stepOf)
            if (kv.second.size() >= 2) {
                if (step) { step = nullptr; break; }        // two candidates: not sure which
                step = kv.first;
            }
        if (step) stepCalls = CallsTo(im, step);
        if (!step || stepCalls.empty())
            Log("spawner: the site's step was not found by itself (%zu caller(s) of the spawn routine)", callers.size());
    } else {
        Log("spawner: the game's \"spawn beside\" routine was not found by itself (text %s, %zu use(s))", text ? "found" : "missing", leas.size());
    }
    if (!spawn || !step || stepCalls.empty()) {
        uint8_t *sp = nullptr, *st = nullptr, *ca = nullptr;
        if (SpawnerFromCompat(im, &sp, &st, &ca)) { spawn = sp; step = st; stepCalls = {ca}; how = "remote"; }
        else {
            g_spawn = nullptr;
            SetStatus("the game's spawn routine was not found on this game version");
            SetHealth([](Health& h) { h.spawner = "off"; if (h.compat.empty()) h.compat = "missing"; });
            Log("spawner: off on this game version");
            return;
        }
    }
    g_spawn = (SpawnFn)spawn;
    // the game's send back, found the same way (removing is off without it; spawning still works)
    {
        uint8_t* sbText = FindString(im, "send back: %s asked of the host at tick %d");
        if (!sbText) sbText = FindString(im, "send back: %s asked of the host");
        auto sbLeas = sbText ? LeasOf(im, sbText) : std::vector<uint8_t*>{};
        uint8_t* sb = sbLeas.size() == 1 ? FunctionOf(sbLeas[0]) : nullptr;
        g_sendBack = (SendBackFn)sb;
        if (sb) Log("spawner: send back +0x%llx", (unsigned long long)(sb - im.base));
        else Log("spawner: the game's \"send back\" was not found (text %s, %zu use(s)): removing is off", sbText ? "found" : "missing", sbLeas.size());
    }
    // the game's list of spawnable machines: in the function that logs "... spawnable: %s", the catalog call and the
    // "can it be spawned" call (the one of its callees that itself starts by calling the catalog)
    {
        uint8_t* logText = FindString(im, "spawn: %s is not spawned: %s, with %zu of the grains' %u containers taken; spawnable: %s");
        auto logLeas = logText ? LeasOf(im, logText) : std::vector<uint8_t*>{};
        uint8_t* fn = logLeas.size() == 1 ? FunctionOf(logLeas[0]) : nullptr;
        std::vector<uint8_t*> targets;
        if (fn && logLeas[0] > fn && logLeas[0] - fn < 0x4000)
            for (uint8_t* p = fn; p + 5 <= logLeas[0]; p++)
                if (p[0] == 0xE8) {
                    uint8_t* t = p + 5 + *(int32_t*)(p + 1);
                    if (t >= im.base && FunctionOf(t) == t && std::find(targets.begin(), targets.end(), t) == targets.end()) targets.push_back(t);
                }
        uint8_t *cat = nullptr, *can = nullptr;
        int pairs = 0;
        for (auto t : targets)
            for (uint8_t* p = t; p < t + 0x30; p++)
                if (p[0] == 0xE8) {
                    uint8_t* c = p + 5 + *(int32_t*)(p + 1);
                    if (c != t && std::find(targets.begin(), targets.end(), c) != targets.end()) { cat = c; can = t; pairs++; break; }
                }
        if (pairs == 1) {
            g_catalog = (CatalogFn)cat;
            g_spawnable = (SpawnableFn)can;
            Log("spawner: the game's spawnable list +0x%llx, check +0x%llx", (unsigned long long)(cat - im.base), (unsigned long long)(can - im.base));
        } else {
            Log("spawner: the game's spawnable list was not found (text %s, %zu use(s), %d candidate(s)): the list comes from the files the game read",
                logText ? "found" : "missing", logLeas.size(), pairs);
        }
    }
    // the parts that put a machine beside the player (see PutBeside)
    {
        auto match = [](const uint8_t* p, const char* pat) {        // "49 8D 8E ?? ..." (?? any byte)
            for (; *pat; pat++) {
                if (*pat == ' ') continue;
                if (pat[0] == '?') { pat++; p++; continue; }
                if (*p++ != (uint8_t)strtoul(std::string(pat, 2).c_str(), nullptr, 16)) return false;
                pat++;
            }
            return true;
        };
        auto rel = [](const uint8_t* call) { return (uint8_t*)call + 5 + *(int32_t*)(call + 1); };
        uint8_t* calledText = FindString(im, "called: %s for player %d at (%.1f, %.1f) at tick %d");
        uint8_t* putText = FindString(im, "put down: %s at (%.1f, %.1f) at tick %d");
        auto cl = calledText ? LeasOf(im, calledText) : std::vector<uint8_t*>{};
        auto pl = putText ? LeasOf(im, putText) : std::vector<uint8_t*>{};
        uint8_t* bring = cl.size() == 1 ? FunctionOf(cl[0]) : nullptr;
        uint8_t* put = pl.size() == 1 ? FunctionOf(pl[0]) : nullptr;
        uint8_t *lookup = nullptr, *walker = nullptr, *spot = nullptr;
        uint32_t offPlayers = 0, offBase = 0, offPlayer = 0;
        if (bring && cl[0] > bring && cl[0] - bring < 0x1000) {
            for (uint8_t* p = bring; p < cl[0] && !(lookup && spot); p++) {
                // lea rcx,[r14+players]; add rdx,[r14+base]; call A; mov rdx,rax; mov rcx,r14; call B
                if (!lookup && match(p, "49 8D 8E ?? ?? ?? ?? 49 03 96 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 89 C2 4C 89 F1 E8")) {
                    offPlayers = *(uint32_t*)(p + 3); offBase = *(uint32_t*)(p + 10);
                    lookup = rel(p + 14); walker = rel(p + 25);
                }
                // cmp byte [rsp+0x280],0; je ..; lea rcx,[rsp+0x110]; mov r9d,eax; mov r8,<walker>; mov rdx,r14; call SpotNear
                if (!spot && match(p, "80 BC 24 80 02 00 00 00 0F 84 ?? ?? ?? ?? 48 8D 8C 24 10 01 00 00 41 89 C1 4D 89 ?? 4C 89 F2 E8"))
                    spot = rel(p + 31);
            }
        }
        // the local player: SpawnBeside passes mov edx,[r10+player] to the call routine
        for (uint8_t* p = spawn; p && p < spawn + 0x200; p++)
            if (match(p, "41 8B 92 ?? ?? ?? ??")) { offPlayer = *(uint32_t*)(p + 3); break; }
        auto fn = [&](uint8_t* f) { return f && f >= im.base && FunctionOf(f) == f; };
        if (fn(put) && fn(lookup) && fn(walker) && fn(spot) && offPlayers && offBase && offPlayer && offPlayers < 0x100000 && offBase < 0x100000 && offPlayer < 0x100000) {
            g_lookup = (LookupFn)lookup; g_walker = (WalkerFn)walker; g_spot = (SpotFn)spot; g_putDown = (PutDownFn)put;
            g_offPlayers = offPlayers; g_offBase = offBase; g_offPlayer = offPlayer;
            Log("spawner: beside the player: put down +0x%llx, spot +0x%llx, figure +0x%llx/+0x%llx, offsets %x %x %x",
                (unsigned long long)(put - im.base), (unsigned long long)(spot - im.base), (unsigned long long)(lookup - im.base),
                (unsigned long long)(walker - im.base), offPlayers, offBase, offPlayer);
        } else {
            Log("spawner: the parts that put a machine beside the player were not found (call %s, put down %s, figure %s, spot %s): spawns stay at the forward station",
                bring ? "found" : "missing", put ? "found" : "missing", lookup ? "found" : "missing", spot ? "found" : "missing");
        }
    }
    int hooked = 0;
    for (auto call : stepCalls) {
        void* orig = nullptr;
        auto hook = S().chainMl ? HookCallOver : HookCallImpl;      // with another loader: on top of its hook, if it has one here
        if (hook("foreman", (uint32_t)(call - im.base), (uint32_t)(step - im.base), (void*)&StepHook, &orig)) {
            if (!g_stepOrig) g_stepOrig = (StepFn)orig;
            hooked++;
            break;                                       // one site step a frame is enough
        }
    }
    if (!hooked || !g_stepOrig) {
        g_spawn = nullptr;
        SetStatus("the site's step could not be hooked");
        SetHealth([](Health& h) { h.spawner = "off"; });
        Log("spawner: off: the call of the site's step could not be hooked");
        return;
    }
    SetStatus("");
    SetHealth([&](Health& h) { h.spawner = how; });
    Log("spawner: ready (spawn beside +0x%llx, step +0x%llx%s)", (unsigned long long)(spawn - im.base), (unsigned long long)(step - im.base),
        how == "remote" ? ", from the fix-up file" : "");
}

// ---------------------------------------------------------------- the API's side (any thread)
int SpawnerState(char* out, int n) {
    // 1 ready in a site, 0 ready but no site, -1 off (out: why)
    std::string why;
    { std::lock_guard<std::mutex> lk(g_statusMu); why = g_status; }
    int state = !g_spawn ? -1 : (g_site && (int64_t)GetTickCount64() - g_siteTick < 3000) ? 1 : 0;
    if (state == 0) why = "load into a site first";
    if (out && n > 0) { strncpy_s(out, n, why.c_str(), _TRUNCATE); }
    return state;
}

// one line each: "class\tmod name\tkind" (mod name empty for the game's own; kind vehicle, attachment or trailer)
int SpawnerClasses(char* out, int n) {
    if ((int64_t)GetTickCount64() - g_modItemsAt > 10000) { g_modItemsAt = (int64_t)GetTickCount64(); ScanModItems(); }
    std::string all;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        std::set<std::string> mine;
        static const char* kKind[] = {"vehicle", "attachment", "trailer"};
        auto kindOf = [&](const std::string& c, int fromMod) {
            if (fromMod >= 0) return kKind[fromMod];
            auto it = g_kinds.find(c);
            return it == g_kinds.end() || it->second > 2 ? kKind[0] : kKind[it->second];
        };
        if (g_catOk) {
            // exactly what the game's spawn takes; the mod's name from its mod.toml, the kind from the mod, the
            // machine's file, or the game's own vehicle / implement mark
            std::map<std::string, const ModItem*> byId;
            for (auto& m : g_modItems) byId[m.id] = &m;
            for (auto& r : g_catRows) {
                auto it = byId.find(r.cls);
                const char* kind;
                if (it != byId.end() && it->second->kind >= 0) kind = kKind[it->second->kind];
                else if (it == byId.end() && g_kinds.count(r.cls) && g_kinds[r.cls] <= 2) kind = kKind[g_kinds[r.cls]];   // its file, once read (a crusher with an engine is a vehicle)
                else kind = r.vehicle ? kKind[0] : kKind[1];
                all += r.cls + "\t" + (it != byId.end() ? it->second->label : "") + "\t" + kind + "\n";
            }
            if (out && n > 0) strncpy_s(out, n, all.c_str(), _TRUNCATE);
            return (int)all.size() + 1;
        }
        for (auto& m : g_modItems) { all += m.id + "\t" + m.label + "\t" + kindOf(m.id, m.kind) + "\n"; mine.insert(m.id); }
        for (auto& c : g_classes) {
            auto it = g_kinds.find(c);
            if (mine.count(c) || (it != g_kinds.end() && it->second == 3)) continue;   // a mod's row, or a rig
            all += c + "\t\t" + kindOf(c, -1) + "\n";
        }
    }
    if (out && n > 0) strncpy_s(out, n, all.c_str(), _TRUNCATE);
    return (int)all.size() + 1;
}

int SpawnerSpawn(const char* mod, const char* cls) {
    if (!g_spawn || !cls || !*cls || strlen(cls) > 120) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_queue.size() >= 8) return 0;
    g_queue.push_back({false, cls});
    Log("spawner: %s asked for %s", mod ? mod : "?", cls);
    return 1;
}

int SpawnerSendBack(const char* mod, const char* cls) {
    if (!g_sendBack || !g_stepOrig || !cls || !*cls || strlen(cls) > 120) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_queue.size() >= 8) return 0;
    g_queue.push_back({true, cls});
    Log("spawner: %s asked to send back %s", mod ? mod : "?", cls);
    return 1;
}

int SpawnerResult(char* out, int n) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (out && n > 0) strncpy_s(out, n, g_result.c_str(), _TRUNCATE);
    return g_resultSerial;
}

}  // namespace fm

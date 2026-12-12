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

SpawnFn g_spawn = nullptr;
StepFn g_stepOrig = nullptr;
void* g_site = nullptr;               // the site of the last step (null: no site yet)
int64_t g_siteTick = 0;
std::string g_status = "not set up";  // why the spawner is off, when it is

std::mutex g_mu;
std::deque<std::string> g_queue;      // classes waiting for the next step
std::string g_result;                 // the last spawn's answer, for the UI
int g_resultSerial = 0;
std::set<std::string> g_classes;      // machines/<class>.toml the game has read
struct ModItem { std::string id, label; };
std::vector<ModItem> g_modItems;      // [[item]] ids of the game's own mods in the profiles
int64_t g_modItemsAt = 0;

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
            bool inItem = false;
            std::vector<std::string> ids;
            for (auto line : dtmm::Split(dtmm::Replace(text, "\r", ""), '\n')) {
                line = dtmm::Trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') { inItem = line == "[[item]]"; continue; }
                size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string key = dtmm::Trim(line.substr(0, eq)), val = dtmm::Trim(line.substr(eq + 1));
                if (val.size() >= 2 && val.front() == '"') val = val.substr(1, val.find('"', 1) - 1);
                if (!inItem && key == "name") modName = val;
                if (inItem && key == "id" && !val.empty()) ids.push_back(val);
            }
            if (modName.empty()) modName = U8(e.path().filename());
            for (auto& id : ids)
                if (seen.insert(id).second) items.push_back({id, modName});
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
        g_status = "the game's spawn did not work on this build";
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
        Log("spawner: %s spawned beside the player (%d)", cls.c_str(), r);
        Answer(Pretty(cls) + " is beside you.");
    }
}

uintptr_t __fastcall StepHook(void* site) {
    uintptr_t r = g_stepOrig(site);      // the game's step (and any mod's hook on it) first, untouched
    g_site = site;
    g_siteTick = (int64_t)GetTickCount64();
    std::deque<std::string> todo;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        todo.swap(g_queue);
    }
    for (auto& c : todo) if (g_spawn) RunSpawn(site, c);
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
            g_status = "the game's spawn routine was not found on this game version";
            SetHealth([](Health& h) { h.spawner = "off"; if (h.compat.empty()) h.compat = "missing"; });
            Log("spawner: off on this game version");
            return;
        }
    }
    g_spawn = (SpawnFn)spawn;
    int hooked = 0;
    for (auto call : stepCalls) {
        void* orig = nullptr;
        if (HookCallImpl("foreman", (uint32_t)(call - im.base), (uint32_t)(step - im.base), (void*)&StepHook, &orig)) {
            if (!g_stepOrig) g_stepOrig = (StepFn)orig;
            hooked++;
            break;                                       // one site step a frame is enough
        }
    }
    if (!hooked || !g_stepOrig) {
        g_spawn = nullptr;
        g_status = "the site's step could not be hooked";
        SetHealth([](Health& h) { h.spawner = "off"; });
        Log("spawner: off: the call of the site's step could not be hooked");
        return;
    }
    g_status.clear();
    SetHealth([&](Health& h) { h.spawner = how; });
    Log("spawner: ready (spawn beside +0x%llx, step +0x%llx%s)", (unsigned long long)(spawn - im.base), (unsigned long long)(step - im.base),
        how == "remote" ? ", from the fix-up file" : "");
}

// ---------------------------------------------------------------- the API's side (any thread)
int SpawnerState(char* out, int n) {
    // 1 ready in a site, 0 ready but no site, -1 off (out: why)
    std::string why = g_status;
    int state = !g_spawn ? -1 : (g_site && (int64_t)GetTickCount64() - g_siteTick < 3000) ? 1 : 0;
    if (state == 0) why = "load into a site first";
    if (out && n > 0) { strncpy_s(out, n, why.c_str(), _TRUNCATE); }
    return state;
}

// one line each: "class\tmod name" (mod name empty for the game's own)
int SpawnerClasses(char* out, int n) {
    if ((int64_t)GetTickCount64() - g_modItemsAt > 10000) { g_modItemsAt = (int64_t)GetTickCount64(); ScanModItems(); }
    std::string all;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        std::set<std::string> mine;
        for (auto& m : g_modItems) { all += m.id + "\t" + m.label + "\n"; mine.insert(m.id); }
        for (auto& c : g_classes) if (!mine.count(c)) { all += c; all += "\t\n"; }
    }
    if (out && n > 0) strncpy_s(out, n, all.c_str(), _TRUNCATE);
    return (int)all.size() + 1;
}

int SpawnerSpawn(const char* mod, const char* cls) {
    if (!g_spawn || !cls || !*cls || strlen(cls) > 120) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_queue.size() >= 8) return 0;
    g_queue.push_back(cls);
    Log("spawner: %s asked for %s", mod ? mod : "?", cls);
    return 1;
}

int SpawnerResult(char* out, int n) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (out && n > 0) strncpy_s(out, n, g_result.c_str(), _TRUNCATE);
    return g_resultSerial;
}

}  // namespace fm

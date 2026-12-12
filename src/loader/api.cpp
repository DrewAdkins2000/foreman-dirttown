// Foreman's APIs: its own (foreman.h, ForemanApi) and the Dirt Town Mod Loader's (modloader.h, ModLoaderApi), so
// code mods made for that loader run on Foreman. Both are tables of plain C functions; every mod callback is called
// through a guard that switches it off after five faults.
#include "fm_internal.h"

#include "modloader.h"
#include "imgui.h"

#include <windows.h>

#include <cstdarg>
#include <cstring>

namespace fm {

// ================================================================================================ subscribers
struct Sub { std::string mod; void* fn; void* user; int faults = 0; bool off = false; };
static std::vector<Sub> g_subs[EvCount];

static bool CallGuarded(Ev ev, void* fn, void* user) {
    __try {
        switch (ev) {
            case EvMlFrame: ((void (*)(uintptr_t))fn)(0); break;
            default: ((void (*)(void*))fn)(user); break;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void Dispatch(Ev ev) {
    std::vector<Sub>* list = &g_subs[ev];
    for (size_t i = 0; i < list->size(); i++) {
        Sub& s = (*list)[i];
        if (s.off) continue;
        if (!CallGuarded(ev, s.fn, s.user)) {
            if (++s.faults >= 5) { s.off = true; Log("%s: its callback faulted five times: switched off", s.mod.c_str()); }
            else Log("%s: its callback faulted (%d)", s.mod.c_str(), s.faults);
        }
    }
}

static int SubscribeEv(const char* mod, Ev ev, void* fn, void* user) {
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    g_subs[ev].push_back({mod ? mod : "?", fn, user});
    return 1;
}

static void LogV(const char* mod, const char* fmt, va_list ap) {
    char buf[2048];
    vsnprintf(buf, sizeof buf, fmt, ap);
    Log("%s: %s", mod ? mod : "?", buf);
}

static int CopyOut(const std::string& s, char* out, int n) {
    if (!out || n <= 0) return (int)s.size();
    strncpy_s(out, (size_t)n, s.c_str(), _TRUNCATE);
    return (int)std::min<size_t>(s.size(), (size_t)n - 1);
}

// ================================================================================================ Foreman's API
static FmApi g_fm;

static void Fm_Log(const char* mod, const char* fmt, ...) { va_list ap; va_start(ap, fmt); LogV(mod, fmt, ap); va_end(ap); }
static int Fm_Subscribe(const char* mod, int event, void* fn, void* user) {
    if (!fn) return 0;
    switch (event) {
        case FM_FRAME: return SubscribeEv(mod, EvFrame, fn, user);
        case FM_FRAME_START: return SubscribeEv(mod, EvFrameStart, fn, user);
        case FM_GAME_READY: return SubscribeEv(mod, EvReady, fn, user);
    }
    return 0;
}
static int Fm_Setting(const char* mod, const char* name, char* out, int n) {
    std::string v;
    if (!mod || !name || !SettingValue(mod, name, v)) { if (out && n > 0) out[0] = 0; return 0; }
    return CopyOut(v, out, n);
}
static int Fm_SetSetting(const char* mod, const char* name, const char* value) {
    return mod && name && value && SetSettingValue(mod, name, value) ? 1 : 0;
}
static int Fm_KeyHeld(const char* mod, const char* name) {
    std::string v;
    return mod && name && SettingValue(mod, name, v) && KeyDown(v) ? 1 : 0;
}
static int Fm_KeyPressed(const char* mod, const char* name) { return mod && name && KeyPressedEdge(mod, name) ? 1 : 0; }
static int Fm_KeyName(const char* mod, const char* name, char* out, int n) {
    std::string v;
    if (!mod || !name || !SettingValue(mod, name, v) || Lower(v) == "none") v.clear();
    v = std::string(v);
    if (Lower(v) == "pageup") v = "PgUp"; else if (Lower(v) == "pagedown") v = "PgDn";
    return CopyOut(v, out, n);
}
static void Fm_Toast(const char* mod, const char* text) { if (text) { Toast(text); Log("%s: note: %s", mod ? mod : "?", text); } }
static int Fm_ImGui(FmImGui* out) {
    if (!out || !InFrame() || !GameImGuiContext()) return 0;
    void* fonts[4];
    FillImGui(&out->context, fonts, &out->scale);
    ImGuiMemAllocFunc a; ImGuiMemFreeFunc f; void* u;
    ImGui::GetAllocatorFunctions(&a, &f, &u);
    out->alloc = a; out->free = f; out->user = u;
    out->font_regular = fonts[0]; out->font_bold = fonts[1]; out->font_black = fonts[2]; out->font_mono = fonts[3];
    return 1;
}
static int Fm_DataOverride(const char* path, char* out, int n) {
    if (!path) return 0;
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    auto it = S().overrides.find(Lower(path));
    if (it == S().overrides.end()) { if (out && n > 0) out[0] = 0; return 0; }
    return CopyOut(it->second, out, n);
}
static int Fm_ModEnabled(const char* mod) { return mod && ModIsLoaded(mod) ? 1 : 0; }

// ================================================================================================ the Dirt Town Mod Loader's API
static MLApi g_ml;

static void Ml_Log(const char* mod, const char* fmt, ...) { va_list ap; va_start(ap, fmt); LogV(mod, fmt, ap); va_end(ap); }
static int Ml_Subscribe(const char* mod, int event, void* fn) {
    if (!fn) return 0;
    if (event == ML_FRAME) return SubscribeEv(mod, EvMlFrame, fn, nullptr);
    // events inside the game's own code (tick, physics, draw items, panels, camera...) need that loader's
    // build-specific hooks: not available here, as on a game build that loader does not know
    static const char* names[] = {"", "tick", "frame", "draw_item", "trailer_item", "trailer_mask", "physics_step", "machine_panel", "cab_screen", "camera"};
    Log("%s: asked for the %s event: not available in Foreman (the mod keeps its other parts)", mod ? mod : "?",
        event > 0 && event < (int)(sizeof names / sizeof names[0]) ? names[event] : "?");
    return 0;
}
static void Ml_Card(const MLCard* c) {
    if (!c) return;
    CardData d;
    d.title = c->title ? c->title : "";
    d.state = c->state ? c->state : "";
    d.hint = c->hint ? c->hint : "";
    d.keys = std::min(3, std::max(0, c->keys));
    for (int i = 0; i < d.keys; i++) { d.key[i] = c->key[i] ? c->key[i] : ""; d.what[i] = c->what[i] ? c->what[i] : ""; }
    Card(d);
}
static void Ml_Toast(const char* text) { if (text) Toast(text); }
static void Ml_FreeMouse(const char* mod, int on) { FreeMouse(mod, on); }
static int Ml_ImGui(MLImGui* out) {
    if (!out) return 0;
    FmImGui f{};
    if (!Fm_ImGui(&f)) return 0;
    out->context = f.context; out->alloc = f.alloc; out->free = f.free; out->user = f.user;
    out->font_bold = f.font_bold; out->font_regular = f.font_regular; out->font_black = f.font_black;
    out->font_mono = f.font_mono; out->font_mono_bold = f.font_mono; out->scale = f.scale;
    return 1;
}
static float Ml_NoticeBottom() { return NoticeBottom(); }
static uintptr_t Ml_Controlled(uintptr_t) { return 0; }
static int Ml_PlayerPos(uintptr_t, double xyz[3]) { if (xyz) xyz[0] = xyz[1] = xyz[2] = 0; return 0; }
static int Ml_MachineName(uintptr_t, char* out, int n) { if (out && n > 0) out[0] = 0; return 0; }
static int Ml_LuauFunction(const char* mod, const char*, const char* name, int (*)(void*)) {
    Log("%s: Luau function %s: the game's Luau is not opened by Foreman", mod ? mod : "?", name ? name : "?");
    return 0;
}
static int Ml_Session(int* player) { if (player) *player = 0; return 0; }
static int Ml_Simulator(uintptr_t, uintptr_t) { return -1; }

void InitApis() {
    State& s = S();
    g_fm.version = FM_API_VERSION;
    g_fm.loader_version = kVersion;
    g_fm.game = s.base;
    g_fm.game_id = s.gameId.c_str();
    g_fm.game_version = s.gameVersion.c_str();
    g_fm.steam_branch = s.steamBranch.c_str();
    g_fm.game_dir = s.gameDirW.c_str();
    g_fm.mods_dir = s.modsDirW.c_str();
    g_fm.Log = Fm_Log;
    g_fm.Subscribe = Fm_Subscribe;
    g_fm.Setting = Fm_Setting;
    g_fm.SetSetting = Fm_SetSetting;
    g_fm.KeyHeld = Fm_KeyHeld;
    g_fm.KeyPressed = Fm_KeyPressed;
    g_fm.KeyName = Fm_KeyName;
    g_fm.Toast = Fm_Toast;
    g_fm.ImGui = Fm_ImGui;
    g_fm.DataOverride = Fm_DataOverride;
    g_fm.ModEnabled = Fm_ModEnabled;
    g_fm.HookCall = HookCallImpl;
    g_fm.SpawnerState = SpawnerState;
    g_fm.SpawnerClasses = SpawnerClasses;
    g_fm.Spawn = SpawnerSpawn;
    g_fm.SpawnResult = SpawnerResult;
    g_fm.SendBack = SpawnerSendBack;
    g_fm.FreeMouse = FreeMouse;

    g_ml.version = 5;
    g_ml.loader_version = kCompatVersion;
    g_ml.game = s.base;
    g_ml.Log = Ml_Log;
    g_ml.Subscribe = Ml_Subscribe;
    g_ml.KeyHeld = Fm_KeyHeld;
    g_ml.KeyPressed = Fm_KeyPressed;
    g_ml.KeyName = Fm_KeyName;
    g_ml.Setting = Fm_Setting;
    g_ml.SetSetting = Fm_SetSetting;
    g_ml.Card = Ml_Card;
    g_ml.Toast = Ml_Toast;
    g_ml.FreeMouse = Ml_FreeMouse;
    g_ml.ImGui = Ml_ImGui;
    g_ml.NoticeBottom = Ml_NoticeBottom;
    g_ml.Controlled = Ml_Controlled;
    g_ml.PlayerPos = Ml_PlayerPos;
    g_ml.MachineName = Ml_MachineName;
    g_ml.HookCall = HookCallImpl;
    g_ml.game_id = s.gameId.c_str();
    g_ml.game_version = s.gameVersion.c_str();
    g_ml.steam_branch = s.steamBranch.c_str();
    g_ml.engine = 1;           // frame events, settings, keys and files work; the mod checks game_id for its own addresses
    g_ml.luau = nullptr;
    g_ml.LuauFunction = Ml_LuauFunction;
    g_ml.Session = Ml_Session;
    g_ml.Simulator = Ml_Simulator;
}

}  // namespace fm

// ================================================================================================ exports
extern "C" __declspec(dllexport) const FmApi* ForemanApi(int version) {
    return version >= 1 ? &fm::g_fm : nullptr;
}
// A loader running alongside (foreman_chain_*.dll) that answers this API and knows this game build gives mods its own
// table: they get everything it does (its events, spawner, machines). On a build it does not know (its "engine" is 0),
// Foreman's table answers instead, so the mods still get settings, keys, files and frame events.
static const MLApi* ChainedMl(int version) {
    static thread_local bool inside = false;
    void* h = fm::S().chainMl;
    if (!h || inside) return nullptr;
    auto fn = (const MLApi* (*)(int))(void*)GetProcAddress((HMODULE)h, "ModLoaderApi");
    if (!fn) return nullptr;
    inside = true;
    const MLApi* t = nullptr;
    __try { t = fn(version); } __except (EXCEPTION_EXECUTE_HANDLER) { t = nullptr; }
    inside = false;
    if (!t) return nullptr;
    if (t->version >= 3 && !t->engine) return nullptr;    // that loader does not know this game build
    return t;
}
extern "C" __declspec(dllexport) const MLApi* ModLoaderApi(int version) {
    if (version < 1) return nullptr;
    if (const MLApi* t = ChainedMl(version)) {
        static bool told = false;
        if (!told) { told = true; fm::Log("mods asking for the Dirt Town Mod Loader's API get %s's own", fm::S().chainMlName.c_str()); }
        return t;
    }
    // a mod built for API version N reads the table up to its own fields; ours has them all (v5)
    return &fm::g_ml;
}
extern "C" __declspec(dllexport) float ModLoaderNoticeBottom(void) {
    if (ChainedMl(5)) {
        auto fn = (float (*)())(void*)GetProcAddress((HMODULE)fm::S().chainMl, "ModLoaderNoticeBottom");
        if (fn) return fn();
    }
    return fm::NoticeBottom();
}
extern "C" __declspec(dllexport) const char* ModLoaderVersion(void) {
    if (const MLApi* t = ChainedMl(5)) return t->loader_version;
    return fm::kCompatVersion;
}
extern "C" __declspec(dllexport) const char* ForemanVersion(void) { return fm::kVersion; }

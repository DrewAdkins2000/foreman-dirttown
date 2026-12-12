// Foreman: the Dirt Town mod loader of Foreman - Dirt Town Mod Manager.
//
// One file, version.dll, next to dirttown.exe. It changes nothing on disk in the game. At start it reads
// <game>\mods (the same mod format the community uses: a folder or zip with a mod.toml, override\ files, sites\
// maps, official\ machines in the game's own format, and code: top-level .dll files), serves the mods' data files to
// the game, writes each mod's settings file (mod_configs\<mod>.ini), and loads the code mods.
//
// A code mod includes this header and asks for the API:
//
//     #include "foreman.h"
//     static const FmApi* fm;
//     static void OnFrame(void* user) { if (fm->KeyPressed("my_mod", "open")) fm->Toast("my_mod", "Hello"); }
//     BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
//         if (why == DLL_PROCESS_ATTACH && (fm = FmBind())) fm->Subscribe("my_mod", FM_FRAME, (void*)&OnFrame, 0);
//         return TRUE;
//     }
//
// Mods made for the Dirt Town Mod Loader (keem631's modloader.h, MLBind / ModLoaderApi) also run on Foreman: it
// exports the same table. Everything that does not depend on the game's code works the same (settings, keys, log,
// files, notes on screen, the game's Dear ImGui in the frame event, HookCall); the events Foreman cannot deliver on
// a build answer "not available" (0) to Subscribe, as that loader does on a build it does not know.
//
// Plain C, any compiler. Callbacks run on the game's main thread (inside its Dear ImGui frame for FM_FRAME); Foreman
// guards each call and switches a callback off after five faults.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FM_API_VERSION 3

typedef enum FmEvent {
    FM_FRAME = 1,          // void (void* user): every frame, inside the game's Dear ImGui frame (main menu and sites)
    FM_FRAME_START,        // void (void* user): every frame, right after the game's ImGui NewFrame (read input here)
    FM_GAME_READY,         // void (void* user): once, when the game's UI is up (its ImGui context was found)
    FM_EVENT_COUNT
} FmEvent;

typedef struct FmImGui {
    void* context;                                       // ImGuiContext* (Dear ImGui 1.92.9 docking; null outside FM_FRAME*)
    void* (*alloc)(size_t, void*);
    void (*free)(void*, void*);
    void* user;
    void* font_regular;                                  // ImFont*: the game's Roboto-Regular, -Bold, -Black, CourierPrime
    void* font_bold;
    void* font_black;
    void* font_mono;
    float scale;                                         // 1 at 1080 lines
} FmImGui;

typedef struct FmApi {
    int version;                                         // FM_API_VERSION
    const char* loader_version;                          // "1.1.0"
    uint8_t* game;                                       // dirttown.exe in memory
    const char* game_id;                                 // the game's build id, 12 hex digits ("5c25db8fe242"); "" unknown
    const char* game_version;                            // "0.2.0"
    const char* steam_branch;                            // "public", "staging" ("" unknown)
    const wchar_t* game_dir;                             // the folder of dirttown.exe
    const wchar_t* mods_dir;                             // <game>\mods

    void (*Log)(const char* mod, const char* fmt, ...);  // a line in mods\foreman.log
    int (*Subscribe)(const char* mod, int event, void* fn, void* user);   // 1 = it will be called, 0 = not available

    // mod_configs\<mod>.ini, from the mod's [[setting]] rows. Keys: "F10", "Ctrl+M", "Up or O", "none".
    int (*Setting)(const char* mod, const char* name, char* out, int n);
    int (*SetSetting)(const char* mod, const char* name, const char* value);
    int (*KeyHeld)(const char* mod, const char* name);    // down now, and the game's window is in front
    int (*KeyPressed)(const char* mod, const char* name); // went down since this mod last asked
    int (*KeyName)(const char* mod, const char* name, char* out, int n);

    // on screen
    void (*Toast)(const char* mod, const char* text);    // a note at the top for a few seconds
    int (*ImGui)(FmImGui* out);                          // the game's Dear ImGui; 0 outside FM_FRAME / FM_FRAME_START

    // data files: the file a mod serves for a game data path ("props.toml" -> "C:\...\mods\x\override\props.toml")
    int (*DataOverride)(const char* data_path, char* out, int n);
    int (*ModEnabled)(const char* mod);                  // 1 when that mod folder is loaded

    // Send one call in the game's code to fn (the instruction at site_rva must be a 5-byte E8/E9 to
    // expected_target_rva, offsets from the game's base). *orig gets what fn calls to run the original (mods chain).
    int (*HookCall)(const char* mod, uint32_t site_rva, uint32_t expected_target_rva, void* fn, void** orig);

    // ---- version 2: the spawner (the game's own "spawn beside", so a spawned machine is a normal one: yours, saved)
    // 1 ready in a site, 0 ready but no site loaded, -1 off on this game version (out: why).
    int (*SpawnerState)(char* out, int n);
    // the machine, attachment and trailer classes the game has read ("dozer\ndirtbike\n..."); returns the size needed
    int (*SpawnerClasses)(char* out, int n);
    // put one beside the player at the site's next step; 0 when it cannot be asked now
    int (*Spawn)(const char* mod, const char* cls);
    // the last spawn's answer ("Dozer is beside you."); returns a number that changes with each answer
    int (*SpawnResult)(char* out, int n);
    // a window of this mod needs the mouse (1) or no longer (0): in a site the cursor is let go and the camera stays still
    void (*FreeMouse)(const char* mod, int on);

    // ---- version 3: the game's own "send back" (the machine leaves the site, like the game's own send back)
    // sends back one of the player's machines of that class at the site's next step; 0 when it cannot be asked now.
    // The answer comes through SpawnResult. The game refuses machines that are not the player's ("it is the host's").
    int (*SendBack)(const char* mod, const char* cls);
} FmApi;

typedef const FmApi* (*FmGetApiFn)(int version);

#ifdef __cplusplus
}
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// Foreman's table, or null without Foreman (the game folder's version.dll exports ForemanApi).
static inline const FmApi* FmBind(void) {
    wchar_t p[MAX_PATH + 16];
    DWORD n = GetModuleFileNameW(NULL, p, MAX_PATH);
    if (!n || n >= MAX_PATH) return 0;
    while (n && p[n - 1] != L'\\' && p[n - 1] != L'/') n--;
    const wchar_t* tail = L"version.dll";
    for (int i = 0; tail[i]; i++) p[n++] = tail[i];
    p[n] = 0;
    HMODULE h = GetModuleHandleW(p);
    FmGetApiFn get = h ? (FmGetApiFn)(void*)GetProcAddress(h, "ForemanApi") : 0;
    return get ? get(FM_API_VERSION) : 0;
}
#endif

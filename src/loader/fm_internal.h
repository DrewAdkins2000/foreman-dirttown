// Foreman's parts talk through this header: loader.cpp (start, mods, files, settings, code mods), frame.cpp (the
// game's Dear ImGui: frame events, notes on screen), api.cpp (Foreman's API and the Dirt Town Mod Loader-compatible
// one).
#pragma once
#include <cstdint>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "foreman.h"

namespace fm {

namespace fs = std::filesystem;

constexpr const char* kName = "Foreman Mod Loader";
constexpr const char* kVersion = "3.0.0";
constexpr const char* kCompatVersion = "2.3.1";   // the Dirt Town Mod Loader API level it answers to (MLApi v5)

struct Setting { std::string name, def, help; };

struct Mod {
    std::string folder;                  // "heavy_haul"
    fs::path dir;                        // its files (for a zip: mods\.unpacked\<name>)
    std::string name, version, loaderNeeds;
    std::vector<std::string> games;      // game = [...]
    std::vector<std::string> events;
    std::vector<Setting> settings;
    std::vector<fs::path> dlls;
    bool loaded = false;
    std::string skipped;                 // why it is not loaded
    int gameFormat = 0;                  // mod.toml's format = N with [[item]]s: the game's own kind of mod, put in its folder as it is
};

struct State {
    uint8_t* base = nullptr;
    fs::path gameDir, modsDir, configsDir;
    std::string gameId, gameVersion, steamBranch, steamBuild;
    std::wstring gameDirW, modsDirW;
    std::vector<Mod> mods;
    std::map<std::string, std::string> overrides;   // lower-case data path -> absolute path (UTF-8)
    std::vector<std::string> notices;              // shown once on screen at start
    std::vector<void*> chain;            // other loaders running alongside (foreman_chain_*.dll), loaded first
    void* chainMl = nullptr;             // the first of them that exports ModLoaderApi (it handles the mods folder)
    std::string chainMlName;
    bool readerHooked = false;
    bool frameHooked = false;
    int codeMods = 0;
};
State& S();
std::recursive_mutex& Mutex();

void Log(const char* fmt, ...);
std::string U8(const fs::path& p);
std::string U8(const std::wstring& w);
std::wstring Wide(const std::string& s);
std::string Lower(std::string s);

// settings and keys (loader.cpp)
bool SettingValue(const std::string& mod, const std::string& name, std::string& out);
bool SetSettingValue(const std::string& mod, const std::string& name, const std::string& value);
bool KeyDown(const std::string& combo);        // the game's window must be in front
bool KeyPressedEdge(const std::string& mod, const std::string& name);
bool ModIsLoaded(const std::string& folder);
int HookCallImpl(const char* mod, uint32_t site, uint32_t target, void* fn, void** orig);
// as HookCallImpl, but when another loader (one Foreman chains) already hooked this call, Foreman's hook goes on top
// and calls theirs
int HookCallOver(const char* mod, uint32_t site, uint32_t target, void* fn, void** orig);

std::vector<std::filesystem::path> Profiles();   // the game's player profiles (%APPDATA%\Dirt Town\<id>)

// compat.cpp: keeping Foreman working across game updates
struct Health {
    std::string reader = "off";      // how the file reader was found: "pattern", "shape", "remote", "off"
    int reads = 0;                   // data files the game read through it in the first minute and a half
    std::string ui = "starting";     // "ok", "imgui <version>" (not the 1.92.9 Foreman is built with), "off"
    std::string spawner = "off";     // "ok", "remote", "off"
    int format = 0;                  // the game's own mod format
    std::string formatFrom;          // "game", "remote", "setting", "default"
    std::string compat;              // "" none needed, "used", "missing"
};
Health& HealthNow();
void SetHealth(const std::function<void(Health&)>& fn);
void WriteHealth();
uint8_t* FindReaderByShape(int* callers);
int OfficialFormatOfGame();
std::string ImGuiVersionOfGame(int* num);
bool IsFunctionStart(uint32_t rva);
uint32_t CompatRva(const char* section, const char* key);   // 0: none
int CompatInt(const char* section, const char* key);
extern std::atomic<int> g_dataReads;

// mouse.cpp
void SetupMouse();
void FreeMouse(const char* mod, int on);
bool MouseFree();
void FeedMouse(void* imguiContext, void* hwnd);

// spawner.cpp
void SetupSpawner();
void SpawnerNoteFile(const std::string& dataPath);
void SpawnerNoteData(const std::string& dataPath, const void* out);   // after the game read it: what kind of machine
int SpawnerState(char* out, int n);
int SpawnerClasses(char* out, int n);
int SpawnerSpawn(const char* mod, const char* cls);
int SpawnerResult(char* out, int n);
int SpawnerSendBack(const char* mod, const char* cls);

// frame (frame.cpp)
void StartFrameHook();
bool InFrame();
void* GameImGuiContext();
void FillImGui(void** ctx, void** fonts4, float* scale);
void Toast(const std::string& text);
float NoticeBottom();
struct CardData {
    std::string title, state, hint;
    int keys = 0;
    std::string key[3], what[3];
};
void Card(const CardData& c);

// subscribers (api.cpp)
enum Ev { EvFrame, EvFrameStart, EvReady, EvMlFrame, EvMlTick, EvCount };
void Dispatch(Ev ev);
void InitApis();

}  // namespace fm

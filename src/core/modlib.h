// The mods folder (<game>\mods) as the Dirt Town Mod Loader reads it, and every change the manager makes to it.
//
// Loader rules this follows (mods\mod_loader\MOD_FORMAT.txt):
//   mods\<name>\ or mods\<name>.zip     a mod;   mods\_<name>, mods\.<name>   parked (not loaded)
//   a mod folder holds a mod.toml, an override\, sites\ or loader\ folder, or a .dll other than version.dll
//   mod.toml "enabled = false" also keeps it from loading; settings live in <game>\mod_configs\<folder>.ini
// Our own data lives in mods\.manager\ (a dot folder: the loader skips it).
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "json.h"

namespace dtmm {

namespace fs = std::filesystem;

struct NexusLink {
    int modId = 0, fileId = 0;
    std::string version;          // the Nexus file version installed
    std::string fileName;         // the Nexus file's name ("AutoDump")
    std::string modName;          // the Nexus page's name
    int64_t installedAt = 0;      // unix seconds
    int64_t fileDate = 0;         // the Nexus file's upload time
    bool autoUpdate = true;       // false: the player pinned this version
    std::string archive;          // the archive it came from (in the downloads folder)
};

enum class UpdateState { Unknown, NotLinked, Checking, UpToDate, Available, Updating, Failed };

struct ModEntry {
    std::string folder;           // the mod's name without a parking prefix ("heavy_haul")
    std::string diskName;         // as on disk ("_heavy_haul", "heavy_haul.zip")
    fs::path path;
    bool isZip = false;
    bool parked = false;          // "_" or "." prefix
    bool tomlDisabled = false;    // mod.toml enabled = false
    bool enabled() const { return !parked && !tomlDisabled; }
    bool system = false;          // the loader's notes folder or this manager: not to be switched off here
    bool readable = true;         // false: the loader will not read it (problem says why)
    std::string problem;

    // mod.toml
    bool hasToml = false;
    std::string name, version, author, description, loaderVersion;
    std::vector<std::string> gameBuilds;   // game = [...]
    std::vector<std::string> needs;
    std::vector<std::string> events;
    int catalogRows = 0, settings = 0, siteEdits = 0, buckets = 0;

    // contents
    bool hasDll = false, hasOverride = false, hasSites = false, hasOfficial = false, hasMachines = false;
    std::vector<std::string> dlls;
    std::vector<std::string> sites;
    std::vector<std::string> servedFiles;   // data paths it gives the game ("machines/x.mesh"), lower case, '/'
    uint64_t sizeBytes = 0;
    int fileCount = 0;
    int64_t modified = 0;
    fs::path readme;              // README.txt / README.md
    fs::path preview;             // preview.png / .jpg
    fs::path configIni;           // <game>\mod_configs\<folder>.ini when it exists

    // from mods\modloader.log (last game start)
    std::string logStatus;        // "loaded", "not loaded: made for another game build", ...
    int logLevel = 0;             // 0 none/info, 1 ok, 2 warning, 3 error
    std::vector<std::string> logLines;

    std::vector<std::string> conflictsWith;   // other mods giving the same data files
    int conflictFiles = 0;
    bool winsConflicts = false;

    // the game's own mods it gives (official\<x>\mod.toml ids; the loader copies them into the player's profile)
    std::vector<std::string> gameIds;
    bool gameOff = false;         // one of them is switched off on the game's Mods page

    // Nexus
    bool linked = false;
    NexusLink nexus;
    int suggestedNexusId = 0;     // a likely match on Nexus for an unlinked mod
    UpdateState update = UpdateState::Unknown;
    std::string latestVersion;
    int latestFileId = 0;
    std::string updateError;

    std::string displayName() const { return name.empty() ? folder : name; }
};

struct LoaderInfo {
    bool installed = false;       // <game>\version.dll
    bool isOurLoader = false;     // a mod loader (Foreman, or the Dirt Town Mod Loader)
    bool isForeman = false;       // Foreman, the manager's own
    std::string name;             // "Foreman Mod Loader", "Dirt Town Mod Loader", or another version.dll's name
    bool frameEvents = false;     // Foreman: the game's UI hooked at the last start
    bool fileOverrides = false;   // the game's file reader hooked at the last start
    std::vector<std::string> chained;   // other loaders running alongside Foreman ("Dirt Town Mod Loader 2.4.0")
    std::string chainedMlVersion;       // the Dirt Town Mod Loader running alongside Foreman ("4.0.1"), if it is
    std::string version;          // "2.3.1"
    std::string pendingVersion;   // mods\mod_loader\loader\version.dll when newer (applied at next start)
    std::string gameVersion, gameBuild, steamBranch;   // from the log: "0.2.0", "48a77946f76f", "staging"
    int64_t logTime = 0;
    std::vector<std::string> notices;     // "notice for the player" blocks of the last start
    bool crashed = false;
    std::string crashLine;
};

struct IniSetting {
    std::string key, value, help;   // help: the comment lines above it
    int line = -1;
};

// The game's own mods (gamemods.cpp): what its Mods page lists. Dirt Town reads them from the player's profile,
// %APPDATA%\Dirt Town\<id>\mods\<folder> (the player's, and the copies Foreman makes of mods' official folders) and,
// from staging2 (3c3449b46d64) on, \workshop-mods\<item> (its snapshots of the Steam Workshop items the player
// subscribed to). The game's On/Off switch is a [[mod_off]] id = '<id>' table in the profile's settings.machine.toml.
struct GameMod {
    enum Source { Player, Workshop, Foreman } source = Player;
    std::string id, name, author, version;    // mod.toml
    int format = 0, items = 0;                // format = 2, [[item]] count
    uint64_t workshopItem = 0;
    std::string copyOf;                       // Foreman: the mod folder whose official copy this is
    fs::path path;
    uint64_t sizeBytes = 0;
    bool on = true;                           // not in the game's [[mod_off]] list (or a switch waiting says so)
    bool switchWaits = false;                 // a switch waits for the next game start
    std::vector<std::string> needIds;         // [[requires]] ids
    std::vector<std::string> missing;         // of those, the ones no mod that is on gives
    std::string status;                       // from the game's log: "loaded", "not loaded: ...", "switched off"
    int level = 0;                            // 0 none, 1 ok, 3 error
    std::string key() const;                 // "workshop:<item>" (share codes, reports) or "game:<id>"
    std::string displayName() const { return name.empty() ? id : name; }
    std::string steamUrl() const;             // the Workshop page ("" when not from the Workshop)
};

// What the Dirt Town build on disk can do (read from dirttown.exe; the public 0.2.0 build has none of it)
struct GameFeatures {
    bool modOff = false;      // the Mods page's On/Off switch ([[mod_off]])
    bool workshop = false;    // Steam Workshop mods (workshop-mods)
    bool needs = false;       // [[requires]] in mod.toml
};

// A change that has to wait for the next game start (a mod's DLLs are locked while the game runs). Foreman's loader
// applies them at the start, before any mod loads.
struct PendingOp {
    std::string op;               // "rename" (from -> to), "delete" (from), "replace" (from staged -> to), "game_mod"
    std::string from, to;         // paths relative to <game> (UTF-8)
    std::string note;
};

struct InstallResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> folders;      // the mods' folders it installed or updated
    std::vector<std::string> messages;
    bool loaderUpdated = false;
    bool needsRestart = false;             // it takes effect at the next game start
    bool pending = false;                  // some of it is queued for the next game start
};

class ModLibrary {
public:
    bool SetGameDir(const fs::path& gameDir);
    fs::path GameDir() const { return game_; }
    fs::path ModsDir() const { return game_ / L"mods"; }
    fs::path DataDir() const { return game_ / L"mods" / L".manager"; }
    fs::path ConfigsDir() const { return game_ / L"mod_configs"; }
    bool Valid() const { return !game_.empty(); }

    // Reads the folder, the mods' tomls, our Nexus links and the loader's log. Thread-safe (takes the lock).
    void Scan();
    std::vector<ModEntry> Mods() const;                 // a copy
    LoaderInfo Loader() const;
    int64_t ScanGeneration() const { return generation_; }
    bool Find(const std::string& folder, ModEntry& out) const;

    // ---- changes (each rescans). gameRunning: the game process runs (locked files are queued, not failed).
    bool SetEnabled(const std::string& folder, bool on, bool gameRunning, std::string* msg);
    bool Uninstall(const std::string& folder, bool gameRunning, std::string* msg);   // to the Recycle Bin
    // Installs an extracted archive (stagedDir). link: where it came from (modId 0 = a local file).
    InstallResult InstallStaged(const fs::path& stagedDir, const std::string& suggestedName, const NexusLink& link,
                                bool gameRunning);
    bool LinkToNexus(const std::string& folder, const NexusLink& link);
    bool Unlink(const std::string& folder);
    bool SetAutoUpdate(const std::string& folder, bool on);
    void SetUpdateState(const std::string& folder, UpdateState s, const std::string& latestVersion, int latestFileId,
                        const std::string& error);
    void SetSuggestions(const std::map<std::string, int>& folderToNexusId);

    // ---- the game's own mods (gamemods.cpp; read by Scan)
    std::vector<GameMod> GameMods() const;              // a copy; empty when the game has neither Workshop nor On/Off
    GameFeatures Features() const;
    fs::path GameProfile() const;                       // the player's profile folder the game uses ("" unknown)
    bool FindGameMod(const std::string& key, GameMod& out) const;   // by key() or by id
    // The game's On/Off of one of its mods (by mod.toml id). While the game runs it reads the file only at its start
    // and writes it back on its own: the switch is written now and again once the game has closed.
    bool SetGameModOn(const std::string& id, bool on, bool gameRunning, std::string* msg);

    // ---- profiles: named sets of enabled mods
    std::vector<std::string> Profiles() const;
    bool SaveProfile(const std::string& name);
    bool ApplyProfile(const std::string& name, bool gameRunning, std::string* msg);
    bool DeleteProfile(const std::string& name);

    // ---- settings files (mod_configs\<folder>.ini)
    static std::vector<IniSetting> ReadIni(const fs::path& ini);
    static bool WriteIniValue(const fs::path& ini, const std::string& key, const std::string& value);

    // ---- pending changes
    std::vector<PendingOp> Pending() const;
    bool HasPending() const;
    void ReloadPending() { loadPending(); }   // what another Foreman (the game's) queued since
    // Applies what it can (call with the game closed). Returns the number left (0 = all done).
    int ApplyPending(std::vector<std::string>* log);
    void ClearPending();

    // ---- loader
    fs::path LoaderLog() const;       // mods\foreman.log (Foreman), else mods\modloader.log
    fs::path LoaderSpare() const { return game_ / L"mods" / L"foreman" / L"version.dll.spare"; }
    // Puts Foreman's spare copy (mods\foreman\version.dll.spare) back next to dirttown.exe; another loader there keeps
    // running alongside Foreman. Works while the game runs (the loaded DLL is moved aside); takes over at the next start.
    bool RepairLoader(std::string* msg);
    // Puts a Foreman download (version.dll, mods\foreman, mods\mod_manager, laid out like the game folder) in place,
    // while the game runs. The new version takes over at the next game start.
    bool InstallForeman(const fs::path& root, std::string* msg);

private:
    mutable std::mutex mu_;
    fs::path game_;
    std::vector<ModEntry> mods_;
    LoaderInfo loader_;
    std::map<std::string, NexusLink> links_;            // folder -> link (mods\.manager\installed.json)
    std::map<std::string, int> suggestions_;
    struct UpdInfo { UpdateState s = UpdateState::Unknown; std::string latest; int fileId = 0; std::string err; };
    std::map<std::string, UpdInfo> updates_;
    std::vector<PendingOp> pending_;
    int64_t generation_ = 0;
    std::vector<GameMod> gameMods_;
    GameFeatures features_;
    fs::path profile_;

    void loadLinks();
    void saveLinks();
    void loadPending();
    void savePending();
    void queue(const PendingOp& op);
    bool renameOrQueue(const fs::path& from, const fs::path& to, bool gameRunning, std::string* msg, bool* queued);
    bool deleteOrQueue(const fs::path& p, bool gameRunning, std::string* msg, bool* queued);
    std::string rel(const fs::path& p) const;
    fs::path abs(const std::string& r) const;
};

// Pending changes without a ModLibrary (Foreman's loader runs them at the game's start, before any mod loads).
// ops: in, all of them; out, the ones that are left. Returns how many are left.
int ApplyPendingOps(const fs::path& game, std::vector<PendingOp>& ops, std::vector<std::string>* log);
// Copies src over dst; when dst is a loaded DLL it is renamed into trashDir first (Windows allows that).
bool ReplaceInUse(const fs::path& src, const fs::path& dst, const fs::path& trashDir, std::string* err);
// Deletes what ReplaceInUse moved aside (<game>\mods\.manager\trash), at the game's start.
void EmptyTrash(const fs::path& game);

// Parses the top-level keys of a mod.toml (enough for the manager) and counts its [[tables]].
struct TomlInfo {
    bool ok = false;
    std::map<std::string, std::string> keys;            // strings unquoted; arrays kept as raw text
    std::map<std::string, int> tableCounts;             // "catalog" -> 2
    std::string error;
};
TomlInfo ParseModToml(const std::string& text);
std::vector<std::string> TomlStringArray(const std::string& raw);   // ["a", "b"] -> {a, b}
// Rewrites (or adds) the top-level "enabled = ..." line of a mod.toml, keeping everything else.
std::string SetTomlEnabled(const std::string& text, bool enabled);

// gamemods.cpp
GameFeatures ReadGameFeatures(const fs::path& gameDir);           // cached by the exe's time and size
fs::path FindGameProfile();                                       // %APPDATA%\Dirt Town\<id> the game used last
// Reads the profile's mods and Workshop snapshots, the game's log and its On/Off list; marks Foreman's mods whose
// official copies the game switched off. pending: the switches that wait for the game to close.
std::vector<GameMod> ScanGameMods(const fs::path& profile, const fs::path& gameDir, std::vector<ModEntry>& foreman,
                                  const std::vector<PendingOp>& pending);
// Adds or removes the [[mod_off]] table of one id in <profile>\settings.machine.toml (everything else kept)
bool WriteModOff(const fs::path& profile, const std::string& id, bool on, std::string* err);
std::string SetModOffText(const std::string& text, const std::string& id, bool on);
std::vector<std::string> TomlRequires(const std::string& modToml);   // [[requires]] id = "..."

// Where the mod folders are inside an extracted archive (the loader's own rules), for the installer.
struct ArchivePlan {
    struct Item { fs::path src; std::string name; bool isZip = false; };
    std::vector<Item> mods;
    bool hasLoader = false;            // the archive is (or carries) the Dirt Town Mod Loader (version.dll at its root)
    fs::path loaderRoot;               // the folder that holds that version.dll
    std::string error;
};
ArchivePlan PlanArchive(const fs::path& stagedDir, const std::string& suggestedName);

}  // namespace dtmm

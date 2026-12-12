// Windows plumbing: finding the game, the game process, archives, images, the nxm:// handler, and the pipe that
// hands nxm links and commands to the running manager (in the game or the desktop app).
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dtmm {

namespace fs = std::filesystem;

// ---- the game
struct GameInstall {
    fs::path dir;                // the folder with dirttown.exe ("" when not found)
    std::string branch;          // Steam beta key: "public" or "staging" ...
    std::string steamBuildId;    // Steam's build id
};
GameInstall FindGame();          // registry (our own GameDir, then Steam's library folders + appmanifest_5275590.acf)
bool IsGameDir(const fs::path& dir);                        // has dirttown.exe
uint32_t FindGameProcess();                                 // pid of dirttown.exe, 0 when not running
void LaunchGame();                                          // steam://rungameid/5275590
bool AskGameToClose(uint32_t pid);                          // WM_CLOSE to its windows

// ---- archives (.zip, .7z, .rar, .tar.*) through Windows' own bsdtar (System32\tar.exe, libarchive)
bool ExtractArchive(const fs::path& archive, const fs::path& destDir, std::string* error);
bool IsArchiveName(const std::string& fileName);

// ---- images: decode PNG/JPEG/WebP/GIF/BMP (Windows Imaging Component) to RGBA, scaled to fit maxW x maxH
struct ImageRGBA { int w = 0, h = 0; std::vector<uint8_t> pixels; };
bool DecodeImage(const std::vector<uint8_t>& bytes, int maxW, int maxH, ImageRGBA& out);

// ---- nxm:// handler (HKCU\Software\Classes\nxm)
std::string NxmHandlerCommand();                             // what is registered now ("" = nothing)
bool NxmHandlerIsUs(const fs::path& exe);
bool RegisterNxmHandler(const fs::path& exe, std::string* previous);   // previous: the command it replaced
bool RestoreNxmHandler(const std::string& previous);                    // put back what was there (or remove ours)

// ---- our registry key: HKCU\Software\DirtTownModManager (InstallDir, GameDir, PrevNxm)
std::string RegGet(const char* name);
bool RegSet(const char* name, const std::string& value);
fs::path DesktopAppPath();                                  // InstallDir\DirtTownModManager.exe ("" unknown)

// ---- the pipe: one manager listens; the nxm handler (or a second desktop app) sends it one line.
//   "nxm <url>"   install from an nxm link       "show"   bring the window up / open the in-game manager
class PipeServer {
public:
    // Starts a thread that calls onMessage for each line. False when another manager already listens.
    bool Start(std::function<void(const std::string&)> onMessage);
    void Stop();
    ~PipeServer() { Stop(); }
private:
    void* thread_ = nullptr;
    void* stop_ = nullptr;
};
bool PipeSend(const std::string& line, int timeoutMs = 1500);   // false: no manager is listening

// ---- pending changes: things that could not be done while the game runs (a loaded DLL is locked). The desktop
// app applies them after the game exits ("DirtTownModManager.exe --apply <pid> [--relaunch]").
bool StartApplier(uint32_t gamePid, bool relaunch);

}  // namespace dtmm

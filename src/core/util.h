// Small helpers shared by every part of Foreman - Dirt Town Mod Manager: text, paths, files, time, logging.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace dtmm {

namespace fs = std::filesystem;

constexpr const char* kProductName = "Foreman - Dirt Town Mod Manager";
constexpr const char* kVersion = "3.0.0";
constexpr const char* kGameDomain = "dirttown";
constexpr int kGameId = 11121;                 // Nexus Mods' id for Dirt Town
constexpr int kSteamAppId = 5275590;
constexpr int kLoaderNexusId = 87;             // "Dirt Town Mod Loader" on Nexus Mods
constexpr const char* kManagerFolder = "mod_manager";   // our code mod's folder in <game>\mods
constexpr const char* kLoaderFolder = "mod_loader";     // the loader's notes folder in <game>\mods
constexpr const char* kPipeName = "\\\\.\\pipe\\DirtTownModManager";

// ---- text
std::wstring W(const std::string& s);
std::string U(const std::wstring& s);
std::string U(const fs::path& p);
fs::path P(const std::string& utf8);
std::string Lower(std::string s);
std::string Trim(const std::string& s);
bool StartsWith(const std::string& s, const std::string& p);
bool EndsWith(const std::string& s, const std::string& p);
bool IContains(const std::string& hay, const std::string& needle);
std::vector<std::string> Split(const std::string& s, char sep);
std::string Replace(std::string s, const std::string& from, const std::string& to);
std::string Fmt(const char* fmt, ...);
std::string FormatSize(uint64_t bytes);
std::string FormatCount(int64_t n);            // 11792 -> "11.8k"
std::string FormatAgo(int64_t unixTime);       // "3 days ago"
std::string FormatDate(int64_t unixTime);      // "2026-12-10"
int64_t ParseIsoTime(const std::string& iso);  // "2026-12-09T20:19:06Z" -> unix seconds
int64_t NowUnix();
std::string FixMojibake(const std::string& s); // "Ã¢â‚¬â€œ" (UTF-8 read as cp1252, written back as UTF-8) -> "â€“"
std::string SanitizeFolderName(const std::string& name);
int CompareVersions(const std::string& a, const std::string& b);   // <0, 0, >0 ("2.3.1" vs "2.10")
std::string RandomId();                        // 32 hex chars

// ---- files
bool ReadFileText(const fs::path& p, std::string& out);
bool ReadFileBytes(const fs::path& p, std::vector<uint8_t>& out);
bool WriteFileAtomic(const fs::path& p, const std::string& data);
uint64_t DirectorySize(const fs::path& p, int* fileCount = nullptr);
bool MoveReplace(const fs::path& from, const fs::path& to, std::string* err = nullptr);   // file or folder
bool CopyTree(const fs::path& from, const fs::path& to, std::string* err = nullptr);
bool RemoveTree(const fs::path& p, std::string* err = nullptr);
bool RecycleTree(const fs::path& p);           // to the Recycle Bin (falls back to RemoveTree)
bool IsLockedError(unsigned long winErr);
fs::path AppDataDir();                         // <game>\mods\.manager: the manager's settings, log and caches (made when missing)
fs::path OldAppDataDir();                      // %LOCALAPPDATA%\DirtTownModManager, where Foreman 2.x kept them
fs::path ExePath();                            // this process's exe
fs::path ModulePath(void* addressInModule);    // the dll/exe that holds this address
std::string FileVersionString(const fs::path& p);   // "2.3.1" from the version resource ("" when none)
std::string FileProductName(const fs::path& p);

// ---- the shell
void OpenUrl(const std::string& url);
void OpenFolder(const fs::path& p, bool select = false);
void OpenFile(const fs::path& p);
bool SetClipboardText(const std::string& text);

// ---- secrets: the Nexus API key, encrypted for this Windows user (DPAPI)
std::string ProtectString(const std::string& plain);      // -> base64
std::string UnprotectString(const std::string& b64);
std::string Base64Encode(const uint8_t* data, size_t n);
std::vector<uint8_t> Base64Decode(const std::string& s);
std::string Md5Hex(const fs::path& file);
std::string Sha1Hex(const std::string& data);
std::string Sha256FileHex(const fs::path& file);
// A zip, 7z or rar whose end is there (its directory or end marker): false for a download still being written or cut
// short. Other files: true.
bool ArchiveLooksComplete(const fs::path& file);   // "" when it cannot be read

// ---- log: %LOCALAPPDATA%\DirtTownModManager\manager.log (and a callback the UI can show)
void LogInit(const char* who);
void Log(const char* fmt, ...);
std::vector<std::string> RecentLogLines(size_t n);

}  // namespace dtmm

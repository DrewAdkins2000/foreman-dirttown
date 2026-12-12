// Foreman - Dirt Town Mod Manager Setup (ForemanSetup.exe): a single exe with a Dear ImGui wizard and the payload embedded (RCDATA "PAYLOAD",
// written by tools\pack_payload.cpp). The same exe, copied to the install folder as
// "Uninstall Foreman.exe" (older installs: "Uninstall Dirt Town Mod Manager.exe"), is the uninstaller.
// Product name shown to players: "Foreman - Dirt Town Mod Manager". Internal ids are unchanged: DirtTownModManager.exe,
// %LOCALAPPDATA%\DirtTownModManager, HKCU\Software\DirtTownModManager, the Uninstall key name, the install folder.
//
// Command line
//   (none)                          the install wizard
//   --uninstall                     the uninstall wizard (also when the exe's name starts with "Uninstall")
//   --silent                        no UI; exit code 0 = success (1 failure, 2 bad arguments / game not found,
//                                   3 game still running, 5 access denied)
//   --game "<dir>"                  the game folder (default: FindGame())
//   --install-dir "<dir>"           where the desktop app goes (default %LOCALAPPDATA%\Programs\Dirt Town Mod Manager)
//   --no-loader                     TEST ONLY: don't install Foreman (version.dll); normally it is always installed
//   --no-nxm                        don't register as the nxm:// handler
//   --no-shortcuts                  no Start menu / desktop shortcuts (install), don't delete them (uninstall)
//   --desktop-shortcut              silent install: also make a desktop shortcut
//   --no-usage-stats                install: write "shareUsage": false to the manager's settings.json (the wizard has a
//                                   checkbox, on by default; a silent reinstall keeps the value already saved)
//   --replace-other-loader          install: move another (non-Foreman) version.dll to mods\.foreman\replaced instead of
//                                   keeping it running alongside Foreman as <game>\foreman_chain_<name>.dll (default)
//   --remove-loader, --remove-cache silent uninstall: also remove Foreman (version.dll; restores the newest backup from
//                                   mods\.foreman\replaced) / %LOCALAPPDATA%\DirtTownModManager
//   --payload-dir "<dir>"           use a loose folder (same layout as the payload) instead of the embedded blob
//   --no-registry                   TEST ONLY: skip every registry write/delete (our key, nxm, Apps & features)
//   --log "<file>"                  log file (default %TEMP%\DirtTownModManagerSetup.log)
//   --settings-dir "<dir>"          TEST ONLY: the folder of the manager's settings.json instead of
//                                   %LOCALAPPDATA%\DirtTownModManager (install removes an old saved "apiKey" from it)
//   --test-page game|options        TEST ONLY: open the install wizard on that page (for screenshots)
//   --from-temp "<dir>"             accepted for compatibility; ignored (see ScheduleRemoveDir)
#include <windows.h>
#include <compressapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <taskschd.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/http.h"
#include "../core/json.h"
#include "../core/platform.h"
#include "../core/util.h"
#include "../host/dx11_host.h"
#include "imgui.h"

#pragma comment(lib, "cabinet.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "advapi32.lib")

using namespace dtmm;

namespace {

constexpr const char* kBundledLoaderFallback = "1.3.2";   // Foreman Mod Loader (our version.dll proxy)
constexpr const wchar_t* kUninstallExeName = L"Uninstall Foreman.exe";
constexpr const wchar_t* kOldUninstallExeName = L"Uninstall Dirt Town Mod Manager.exe";   // before the rename
constexpr const char* kShownName = "Foreman - Dirt Town Mod Manager";
constexpr const wchar_t* kAppExeName = L"DirtTownModManager.exe";
constexpr const wchar_t* kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DirtTownModManager";
constexpr const wchar_t* kOurKey = L"Software\\DirtTownModManager";
constexpr const wchar_t* kShortcutName = L"Foreman - Dirt Town Mod Manager.lnk";
constexpr const wchar_t* kOldShortcutName = L"Dirt Town Mod Manager.lnk";   // before the rename

// ================================================================================================ arguments
struct Args {
    bool uninstall = false, silent = false, noLoader = false, noNxm = false, noShortcuts = false, noRegistry = false;
    bool desktopShortcut = false, removeLoader = false, removeCache = false, replaceOtherLoader = false;
    bool noUsageStats = false;
    bool update = false, relaunch = false;   // --update: Foreman updating itself (keep every choice); --relaunch: start the app after
    std::wstring testTaskExe;
    bool testRemoveTask = false;
    std::vector<DWORD> waitPids;             // --wait-pid N: wait for these processes to end first
    std::wstring game, installDir, payloadDir, logFile, testPage, settingsDir;
} g_args;

bool ParseArgs() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    bool ok = true;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        auto value = [&](std::wstring& out) {
            if (i + 1 < argc) out = argv[++i];
            else ok = false;
        };
        std::wstring ignored;
        if (a == L"--uninstall") g_args.uninstall = true;
        else if (a == L"--silent") g_args.silent = true;
        else if (a == L"--update") { g_args.update = true; g_args.silent = true; }
        else if (a == L"--relaunch") g_args.relaunch = true;
        else if (a == L"--wait-pid") { std::wstring v; value(v); if (DWORD pid = (DWORD)wcstoul(v.c_str(), nullptr, 10)) g_args.waitPids.push_back(pid); }
        else if (a == L"--no-loader") g_args.noLoader = true;
        else if (a == L"--no-nxm") g_args.noNxm = true;
        else if (a == L"--no-shortcuts") g_args.noShortcuts = true;
        else if (a == L"--no-registry") g_args.noRegistry = true;
        else if (a == L"--desktop-shortcut") g_args.desktopShortcut = true;
        else if (a == L"--remove-loader") g_args.removeLoader = true;
        else if (a == L"--remove-cache") g_args.removeCache = true;
        else if (a == L"--replace-other-loader") g_args.replaceOtherLoader = true;
        else if (a == L"--no-usage-stats") g_args.noUsageStats = true;
        else if (a == L"--game") value(g_args.game);
        else if (a == L"--install-dir") value(g_args.installDir);
        else if (a == L"--payload-dir") value(g_args.payloadDir);
        else if (a == L"--log") value(g_args.logFile);
        else if (a == L"--test-page") value(g_args.testPage);
        else if (a == L"--settings-dir") value(g_args.settingsDir);
        else if (a == L"--test-add-update-task") value(g_args.testTaskExe);       // TEST ONLY: add the daily task for that exe
        else if (a == L"--test-remove-update-task") g_args.testRemoveTask = true; // TEST ONLY: remove it
        else ok = false;
    }
    LocalFree(argv);
    // run as "Uninstall Foreman.exe" (or the old "Uninstall Dirt Town Mod Manager.exe"): uninstall mode
    std::wstring self = ExePath().filename().wstring();
    if (_wcsnicmp(self.c_str(), L"Uninstall", 9) == 0) g_args.uninstall = true;
    return ok;
}

// ================================================================================================ small helpers
fs::path KnownFolder(REFKNOWNFOLDERID id) {
    wchar_t* p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}

fs::path DefaultInstallDir() { return KnownFolder(FOLDERID_LocalAppData) / L"Programs" / L"Dirt Town Mod Manager"; }
fs::path CacheDir() { return KnownFolder(FOLDERID_LocalAppData) / L"DirtTownModManager"; }   // not AppDataDir(): it creates it
fs::path StartMenuShortcut() { return KnownFolder(FOLDERID_Programs) / kShortcutName; }
fs::path DesktopShortcut() { return KnownFolder(FOLDERID_Desktop) / kShortcutName; }
fs::path OldStartMenuShortcut() { return KnownFolder(FOLDERID_Programs) / kOldShortcutName; }
fs::path OldDesktopShortcut() { return KnownFolder(FOLDERID_Desktop) / kOldShortcutName; }

std::string WinErr(DWORD code) {
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   code, 0, (LPWSTR)&buf, 0, nullptr);
    std::string s = buf ? Trim(U(std::wstring(buf))) : Fmt("error %lu", code);
    if (buf) LocalFree(buf);
    return s;
}

// Win32 file calls without the 260-character limit (long Steam library / test paths): "\\?\C:\..."
std::wstring LongPath(const fs::path& p) {
    std::error_code ec;
    std::wstring w = fs::absolute(p, ec).lexically_normal().wstring();
    if (w.empty()) w = p.wstring();
    if (w.size() < 240 || w.rfind(L"\\\\", 0) == 0) return w;
    std::replace(w.begin(), w.end(), L'/', L'\\');
    return L"\\\\?\\" + w;
}

bool Exists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(fs::path(LongPath(p)), ec);
}

std::wstring NormLower(const fs::path& p) {
    std::error_code ec;
    fs::path a = fs::absolute(p, ec).lexically_normal();
    std::wstring s = a.wstring();
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

bool SamePath(const fs::path& a, const fs::path& b) { return NormLower(a) == NormLower(b); }

bool IsInside(const fs::path& child, const fs::path& dir) {
    std::wstring c = NormLower(child), d = NormLower(dir);
    return c.size() > d.size() && c.compare(0, d.size(), d) == 0 && (c[d.size()] == L'\\' || c[d.size()] == L'/');
}

// A string from a file's version resource (first translation), "" when none.
std::string VersionField(const fs::path& p, const wchar_t* key) {
    DWORD dummy = 0, n = GetFileVersionInfoSizeW(p.c_str(), &dummy);
    if (!n) return {};
    std::vector<uint8_t> buf(n);
    if (!GetFileVersionInfoW(p.c_str(), 0, n, buf.data())) return {};
    struct Lang { WORD lang, cp; }* langs = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&langs, &len) || len < sizeof(Lang)) return {};
    wchar_t path[128];
    swprintf(path, 128, L"\\StringFileInfo\\%04x%04x\\%ls", langs[0].lang, langs[0].cp, key);
    wchar_t* val = nullptr;
    if (!VerQueryValueW(buf.data(), path, (void**)&val, &len) || !val) return {};
    return U(std::wstring(val));
}

// Foreman Mod Loader: our version.dll proxy (ProductName "Foreman Mod Loader").
bool IsForeman(const fs::path& dll) { return IContains(FileProductName(fs::path(LongPath(dll))), "Foreman"); }

// "Dirt Town Mod Loader 2.3.1", "Foreman Mod Loader 1.0.0", "an unknown version.dll"
std::string DescribeDll(const fs::path& dll) {
    const fs::path lp(LongPath(dll));
    std::string name = Trim(FileProductName(lp)), ver = FileVersionString(lp);
    if (name.empty()) return ver.empty() ? "an unknown version.dll" : "an unknown version.dll " + ver;
    return ver.empty() ? name : name + " " + ver;
}

std::string Timestamp() {   // 20261210-141530
    SYSTEMTIME st;
    GetLocalTime(&st);
    return Fmt("%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

fs::path ReplacedDir(const fs::path& game) { return game / L"mods" / L".foreman" / L"replaced"; }

// The newest version.dll.<timestamp>.bak in mods\.foreman\replaced ("" when none).
fs::path NewestReplacedBackup(const fs::path& game) {
    fs::path best;
    std::string bestName;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(ReplacedDir(game), ec)) {
        std::string n = U(e.path().filename());
        if (!e.is_regular_file() || !StartsWith(Lower(n), "version.dll.") || !EndsWith(Lower(n), ".bak")) continue;
        // a backup of Foreman itself (from an earlier install) is never "the loader Foreman replaced"
        if (IContains(FileProductName(fs::path(LongPath(e.path()))), "Foreman")) continue;
        if (n > bestName) { bestName = n; best = e.path(); }   // timestamps sort as text
    }
    return best;
}

// ---- chain-loading: Foreman loads every <game>\foreman_chain_*.dll (sorted) at start, so another loader that was
// version.dll keeps running alongside it.
std::string ChainName(const fs::path& dll) {   // "Dirt Town Mod Loader" -> "dirt-town-mod-loader"
    const fs::path lp(LongPath(dll));
    std::string src = Trim(FileProductName(lp));
    if (src.empty()) src = Trim(VersionField(lp, L"FileDescription"));
    std::string out;
    for (char ch : Lower(src)) {
        bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
        if (ok) out += ch;
        else if (!out.empty() && out.back() != '-') out += '-';
    }
    if (out.size() > 40) out.resize(40);
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "loader" : out;
}

fs::path ChainFileFor(const fs::path& game, const fs::path& dll) {
    return game / (L"foreman_chain_" + W(ChainName(dll)) + L".dll");
}

std::vector<fs::path> ChainFiles(const fs::path& game) {   // sorted by name, as Foreman loads them
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(game, ec)) {
        std::string n = Lower(U(e.path().filename()));
        if (e.is_regular_file() && StartsWith(n, "foreman_chain_") && EndsWith(n, ".dll")) out.push_back(e.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool SameFileContents(const fs::path& a, const fs::path& b) {
    std::error_code e1, e2;
    if (fs::file_size(fs::path(LongPath(a)), e1) != fs::file_size(fs::path(LongPath(b)), e2) || e1 || e2) return false;
    std::string ha = Md5Hex(fs::path(LongPath(a))), hb = Md5Hex(fs::path(LongPath(b)));
    return !ha.empty() && ha == hb;
}

// ================================================================================================ log
std::mutex g_logMu;
std::vector<std::string> g_log;
fs::path g_logPath;

void Say(const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    {
        std::lock_guard<std::mutex> lock(g_logMu);
        g_log.push_back(buf);
        if (!g_logPath.empty()) {
            if (FILE* f = _wfsopen(g_logPath.c_str(), L"ab", _SH_DENYNO)) {
                SYSTEMTIME st;
                GetLocalTime(&st);
                fprintf(f, "%02d:%02d:%02d %s\r\n", st.wHour, st.wMinute, st.wSecond, buf);
                fclose(f);
            }
        }
    }
    host::RequestRedraw();
}

// ================================================================================================ payload
struct PayloadFile {
    std::string rel;              // "game/mods/mod_manager/mod.toml"
    std::vector<uint8_t> data;
};
std::vector<PayloadFile> g_payload;

bool ParseBody(const uint8_t* p, size_t n, std::string& err) {
    size_t at = 0;
    auto need = [&](size_t k) { return at + k <= n; };
    if (!need(4)) { err = "payload is truncated"; return false; }
    uint32_t count;
    memcpy(&count, p + at, 4);
    at += 4;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t len;
        uint64_t size;
        if (!need(4)) { err = "payload is truncated"; return false; }
        memcpy(&len, p + at, 4);
        at += 4;
        if (!need(len + 8)) { err = "payload is truncated"; return false; }
        PayloadFile f;
        f.rel.assign((const char*)p + at, len);
        at += len;
        memcpy(&size, p + at, 8);
        at += 8;
        if (!need((size_t)size)) { err = "payload is truncated"; return false; }
        f.data.assign(p + at, p + at + size);
        at += (size_t)size;
        if (f.rel.find("..") != std::string::npos || f.rel.empty() || f.rel[0] == '/') {
            err = "payload has a bad path: " + f.rel;
            return false;
        }
        g_payload.push_back(std::move(f));
    }
    return true;
}

bool LoadPayloadBlob(const uint8_t* p, size_t n, std::string& err) {
    if (n < 28 || memcmp(p, "DTMMPAY1", 8) != 0) { err = "the embedded payload is missing or damaged"; return false; }
    uint32_t flags;
    uint64_t bodySize, storedSize;
    memcpy(&flags, p + 8, 4);
    memcpy(&bodySize, p + 12, 8);
    memcpy(&storedSize, p + 20, 8);
    if (28 + storedSize > n) { err = "the embedded payload is truncated"; return false; }
    const uint8_t* stored = p + 28;
    if (!(flags & 1)) return ParseBody(stored, (size_t)storedSize, err);
    DECOMPRESSOR_HANDLE d = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d)) { err = "cannot start the decompressor: " + WinErr(GetLastError()); return false; }
    std::vector<uint8_t> body((size_t)bodySize);
    SIZE_T got = 0;
    BOOL ok = Decompress(d, stored, (SIZE_T)storedSize, body.data(), body.size(), &got);
    DWORD e = GetLastError();
    CloseDecompressor(d);
    if (!ok || got != body.size()) { err = "cannot unpack the payload: " + WinErr(e); return false; }
    return ParseBody(body.data(), body.size(), err);
}

// Opened from inside the zip (Explorer runs it from %TEMP%\Temp1_<name>.zip\..., 7-Zip from 7zO..., WinRAR from
// Rar$EX...): Windows hands it none of its other files.
bool RunningFromZip() {
    std::wstring p = ExePath().wstring();
    std::transform(p.begin(), p.end(), p.begin(), ::towlower);
    return p.find(L".zip\\") != std::wstring::npos || p.find(L"\\temp1_") != std::wstring::npos ||
           p.find(L"\\7zo") != std::wstring::npos || p.find(L"\\rar$ex") != std::wstring::npos;
}

// The same release's files from finepointinteractive.com: used only when the ForemanSetup.exe in that download is
// this very file (same SHA-256), so they can only be this release's.
bool FetchPayloadFromSite(std::string& err) {
    std::string url = std::string("https://finepointinteractive.com/projects/dirttown/foreman/download/Foreman-") + kVersion + ".zip";
    {
        // FOREMAN_SETUP_FILES_URL (tests): the release zip from a local test server
        wchar_t t[512];
        DWORD n = GetEnvironmentVariableW(L"FOREMAN_SETUP_FILES_URL", t, 512);
        std::string test = n && n < 512 ? U(std::wstring(t, n)) : "";
        if (StartsWith(test, "http://127.0.0.1:")) url = test;
    }
    fs::path dir = fs::temp_directory_path() / W(std::string("ForemanSetup-") + kVersion);
    std::error_code ec;
    RemoveTree(dir);
    fs::create_directories(dir, ec);
    fs::path zip = dir / L"Foreman.zip", files = dir / L"files";
    std::string e;
    Say("downloading this release's files from %s", url.c_str());
    if (!HttpDownload(url, zip, {}, nullptr, nullptr, &e)) { err = "could not download them from finepointinteractive.com (" + e + ")"; return false; }
    if (!ExtractArchive(zip, files, &e)) { err = "could not unpack the download (" + e + ")"; return false; }
    std::string mine = Lower(Sha256FileHex(ExePath()));
    for (auto it = fs::recursive_directory_iterator(files, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (Lower(U(it->path().filename().wstring())) != "foremansetup.exe") continue;
        fs::path beside = it->path().parent_path() / L"Foreman files";
        if (Lower(Sha256FileHex(it->path())) == mine && fs::is_directory(beside / L"game", ec)) {
            g_args.payloadDir = beside.wstring();
            return true;
        }
    }
    err = "the files on finepointinteractive.com are not this setup's release";
    return false;
}

bool LoadPayload(std::string& err) {
    g_payload.clear();
    if (!g_args.payloadDir.empty()) {
        fs::path root = g_args.payloadDir;
        std::error_code ec;
        if (!fs::is_directory(root, ec)) { err = "payload folder not found: " + U(root); return false; }
        for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file()) continue;
            PayloadFile f;
            f.rel = U(fs::relative(it->path(), root).wstring());
            std::replace(f.rel.begin(), f.rel.end(), '\\', '/');
            if (!ReadFileBytes(it->path(), f.data)) { err = "cannot read " + U(it->path()); return false; }
            g_payload.push_back(std::move(f));
        }
        if (g_payload.empty()) { err = "the payload folder is empty"; return false; }
        return true;
    }
    // the Nexus download: setup and its files side by side in the zip ("Foreman files\game", "Foreman files\app")
    {
        wchar_t self[MAX_PATH];
        DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::error_code ec;
        fs::path beside = n && n < MAX_PATH ? fs::path(self).parent_path() / L"Foreman files" : fs::path();
        if (!beside.empty() && fs::is_directory(beside / L"game", ec) && fs::is_directory(beside / L"app", ec)) {
            g_args.payloadDir = beside.wstring();
            return LoadPayload(err);
        }
    }
    HRSRC r = FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA);
    HGLOBAL h = r ? LoadResource(nullptr, r) : nullptr;
    const uint8_t* p = h ? (const uint8_t*)LockResource(h) : nullptr;
    if (!p) {
        // no files beside it (opened inside the zip, or only the exe copied): fetch this release's files once
        static bool tried = false;
        std::string fetchErr;
        if (!tried) { tried = true; if (FetchPayloadFromSite(fetchErr)) return LoadPayload(err); }
        if (RunningFromZip())
            err = "You opened ForemanSetup.exe inside the zip, so Windows gave it none of its other files (and they could not be "
                  "downloaded: " + fetchErr + "). Right-click the zip, choose Extract All, then run ForemanSetup.exe from the "
                  "folder it makes.";
        else
            err = "The \"Foreman files\" folder is not next to ForemanSetup.exe (and the files could not be downloaded: " + fetchErr +
                  "). Unzip the whole download, then run ForemanSetup.exe from that folder.";
        return false;
    }
    return LoadPayloadBlob(p, SizeofResource(nullptr, r), err);
}

const PayloadFile* FindPayload(const char* rel) {
    for (auto& f : g_payload)
        if (_stricmp(f.rel.c_str(), rel) == 0) return &f;
    return nullptr;
}

std::string BundledLoaderVersion() {
    static std::string v;
    if (!v.empty()) return v;
    v = kBundledLoaderFallback;
    const PayloadFile* f = FindPayload("game/version.dll");
    if (!f) return v;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    fs::path p = fs::path(tmp) / (L"dtmm-loader-" + std::to_wstring(GetCurrentProcessId()) + L".dll");
    if (WriteFileAtomic(p, std::string(f->data.begin(), f->data.end()))) {
        std::string got = FileVersionString(p);
        if (!got.empty()) v = got;
    }
    std::error_code ec;
    fs::remove(p, ec);
    return v;
}

// ================================================================================================ the job (worker thread)
struct StepError {
    std::string message;
    bool accessDenied = false;
};

[[noreturn]] void Fail(const std::string& what, DWORD code) {
    StepError e;
    e.message = what + ": " + WinErr(code);
    e.accessDenied = (code == ERROR_ACCESS_DENIED || code == ERROR_PRIVILEGE_NOT_HELD);
    throw e;
}

struct Progress {
    uint64_t total = 1, done = 0;
    std::atomic<float>* out = nullptr;
    void Add(uint64_t n) {
        done += n;
        if (out) out->store(std::min(1.0f, (float)((double)done / (double)std::max<uint64_t>(1, total))));
        host::RequestRedraw();
    }
};

void MakeDirs(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) Fail("Cannot create " + U(dir), (DWORD)ec.value());
}

// Write a file; when the old one is in use (a running exe), rename it aside first (allowed for running images).
void WriteOut(const fs::path& path, const uint8_t* data, size_t size) {
    MakeDirs(path.parent_path());
    SetFileAttributesW(LongPath(path).c_str(), FILE_ATTRIBUTE_NORMAL);
    HANDLE h = CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if ((e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION) && Exists(path)) {
            fs::path aside = path;
            aside += L"." + W(RandomId().substr(0, 8)) + L".dtmm-old";
            if (MoveFileExW(LongPath(path).c_str(), LongPath(aside).c_str(), MOVEFILE_REPLACE_EXISTING)) {
                MoveFileExW(LongPath(aside).c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);   // best effort (needs admin)
                h = CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h == INVALID_HANDLE_VALUE) e = GetLastError();
            }
        }
        if (h == INVALID_HANDLE_VALUE) Fail("Cannot write " + U(path), e);
    }
    size_t at = 0;
    while (at < size) {
        DWORD chunk = (DWORD)std::min<size_t>(size - at, 1 << 24), wrote = 0;
        if (!WriteFile(h, data + at, chunk, &wrote, nullptr)) {
            DWORD e = GetLastError();
            CloseHandle(h);
            Fail("Cannot write " + U(path), e);
        }
        at += wrote;
    }
    CloseHandle(h);
}

void DeleteLeftovers(const fs::path& dir) {   // *.dtmm-old files from an earlier update
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file() && EndsWith(U(it->path().filename()), ".dtmm-old")) {
            std::error_code e2;
            fs::remove(it->path(), e2);
        }
}

// Processes named exeName whose image is inside dir. Setup only ever looks at (and offers to close) the game
// running from the folder it is installing into - never a dirttown.exe from some other folder.
std::vector<DWORD> FindProcessesIn(const wchar_t* exeName, const fs::path& dir) {
    std::vector<DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{sizeof pe};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId()) continue;
        if (_wcsicmp(pe.szExeFile, exeName) != 0) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(p, 0, path, &n) && IsInside(fs::path(path), dir)) out.push_back(pe.th32ProcessID);
        CloseHandle(p);
    }
    CloseHandle(snap);
    return out;
}

// Desktop app processes running from installDir (they lock the exe).
std::vector<DWORD> FindAppProcesses(const fs::path& installDir) { return FindProcessesIn(kAppExeName, installDir); }

// dirttown.exe running from this game folder (0 = not running there)
uint32_t GameProcessIn(const fs::path& game) {
    if (game.empty()) return 0;
    auto pids = FindProcessesIn(L"dirttown.exe", game);
    return pids.empty() ? 0 : pids.front();
}

void CloseApp(const fs::path& installDir, bool force) {
    auto pids = FindAppProcesses(installDir);
    if (pids.empty()) return;
    Say("Closing the running desktop app...");
    for (DWORD pid : pids) AskGameToClose(pid);
    for (int i = 0; i < 40 && !FindAppProcesses(installDir).empty(); ++i) Sleep(200);
    if (force)
        for (DWORD pid : FindAppProcesses(installDir))
            if (HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid)) {
                TerminateProcess(p, 0);
                WaitForSingleObject(p, 3000);
                CloseHandle(p);
            }
}

void CreateShortcut(const fs::path& lnk, const fs::path& target, const fs::path& workDir, const wchar_t* desc) {
    MakeDirs(lnk.parent_path());
    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (FAILED(hr)) Fail("Cannot create a shortcut", (DWORD)hr);
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetDescription(desc);
    link->SetIconLocation(target.c_str(), 0);
    IPersistFile* file = nullptr;
    hr = link->QueryInterface(IID_PPV_ARGS(&file));
    if (SUCCEEDED(hr)) {
        hr = file->Save(lnk.c_str(), TRUE);
        file->Release();
    }
    link->Release();
    if (FAILED(hr)) Fail("Cannot save " + U(lnk), HRESULT_CODE(hr) ? (DWORD)HRESULT_CODE(hr) : (DWORD)hr);
}

void RegWriteStr(HKEY key, const wchar_t* name, const std::wstring& v) {
    LONG r = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    if (r != ERROR_SUCCESS) Fail("Cannot write the registry", (DWORD)r);
}
void RegWriteDword(HKEY key, const wchar_t* name, DWORD v) {
    LONG r = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v);
    if (r != ERROR_SUCCESS) Fail("Cannot write the registry", (DWORD)r);
}

struct InstallOptions {
    fs::path gameDir, installDir;
    bool loader = true, nxm = true, startMenu = true, desktop = false, registry = true;
    bool touchShortcuts = true;   // false with --no-shortcuts: never touch any .lnk
    bool replaceOther = false;    // another version.dll: replace it (backup) instead of chain-loading it
    bool shareUsage = true;       // "shareUsage" in the manager's settings.json
};

void UpdateSettings(bool shareUsage);   // below, with the other settings.json code

struct InstallSummary {
    std::vector<std::string> lines;
} g_summary;

bool RegisterUpdateTask(const fs::path& exe);
void RemoveUpdateTask();

void RunInstall(const InstallOptions& o, Progress& prog) {
    g_summary.lines.clear();
    const fs::path game = o.gameDir, app = o.installDir;
    if (!IsGameDir(game)) Fail("No dirttown.exe in " + U(game), ERROR_FILE_NOT_FOUND);
    if (GameProcessIn(game)) Fail("Dirt Town is running; close it first", ERROR_SHARING_VIOLATION);

    // Foreman's files: version.dll next to the game and its docs/headers in mods\foreman
    auto isLoaderFile = [](const std::string& rel) {
        return _stricmp(rel.c_str(), "game/version.dll") == 0 || _strnicmp(rel.c_str(), "game/mods/foreman/", 18) == 0;
    };
    // Foreman is always installed (o.loader is false only with the --no-loader test switch); an installed Foreman
    // that is newer than ours is kept.
    const fs::path dll = game / L"version.dll";
    const std::string bundled = BundledLoaderVersion();
    bool writeLoader = o.loader;
    std::string keptNewer;
    if (writeLoader && Exists(dll) && IsForeman(dll)) {
        std::string have = FileVersionString(dll);
        if (!have.empty() && CompareVersions(have, bundled) > 0) {
            writeLoader = false;
            keptNewer = have;
        }
    }
    fs::path self = ExePath();
    std::error_code ec;
    prog.total = fs::file_size(self, ec);
    for (auto& f : g_payload)
        if (StartsWith(f.rel, "app/") || (StartsWith(f.rel, "game/") && (writeLoader || !isLoaderFile(f.rel))))
            prog.total += f.data.size() + 1;

    // (a) the desktop app
    Say("Installing the desktop app to %s", U(app).c_str());
    CloseApp(app, false);
    MakeDirs(app);
    DeleteLeftovers(app);
    for (auto& f : g_payload) {
        if (!StartsWith(f.rel, "app/")) continue;
        fs::path dst = app / P(f.rel.substr(4));
        WriteOut(dst, f.data.data(), f.data.size());
        Say("  %s", f.rel.substr(4).c_str());
        prog.Add(f.data.size() + 1);
    }
    fs::path uninst = app / kUninstallExeName;
    if (!SamePath(self, uninst)) {
        std::vector<uint8_t> bytes;
        if (!ReadFileBytes(self, bytes)) Fail("Cannot read " + U(self), GetLastError());
        WriteOut(uninst, bytes.data(), bytes.size());
        Say("  %s", U(uninst.filename()).c_str());
    }
    fs::path oldUninst = app / kOldUninstallExeName;
    if (!SamePath(self, oldUninst) && Exists(oldUninst)) {
        std::error_code e2;
        if (fs::remove(oldUninst, e2)) Say("  removed the old %s", U(oldUninst.filename()).c_str());
    }
    prog.Add(fs::file_size(self, ec));
    g_summary.lines.push_back("Desktop app installed in " + U(app));

    // (b) Foreman Mod Loader (version.dll). Any other version.dll (keem631's Dirt Town Mod Loader or anything else)
    // is by default kept running alongside Foreman as <game>\foreman_chain_<name>.dll (its other files stay where
    // they are); with replaceOther it is moved to mods\.foreman\replaced instead. Uninstalling Foreman puts it back.
    fs::path mods = game / L"mods";
    MakeDirs(mods);
    if (writeLoader) {
        if (Exists(dll) && !IsForeman(dll) && !o.replaceOther) {
            std::string what = DescribeDll(dll);
            fs::path chain = ChainFileFor(game, dll);
            if (Exists(chain) && SameFileContents(chain, dll)) {
                Say("%s is already running alongside Foreman as %s", what.c_str(), U(chain.filename()).c_str());
            } else {
                bool replacing = Exists(chain);
                if (!MoveFileExW(LongPath(dll).c_str(), LongPath(chain).c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
                    Fail("Cannot move " + U(dll) + " to " + U(chain.filename()), GetLastError());
                if (replacing) Say("Updated %s with the newer copy from version.dll", U(chain.filename()).c_str());
            }
            Say("Kept %s running alongside Foreman (%s)", what.c_str(), U(chain.filename()).c_str());
            g_summary.lines.push_back("Kept " + what + " running alongside Foreman (" + U(chain.filename()) + ")");
        } else if (Exists(dll) && !IsForeman(dll)) {
            std::string what = DescribeDll(dll);
            fs::path dir = ReplacedDir(game);
            MakeDirs(dir);
            fs::path bak = dir / (L"version.dll." + W(Timestamp()) + L".bak");
            for (int i = 2; Exists(bak); ++i) bak = dir / (L"version.dll." + W(Timestamp()) + L"-" + std::to_wstring(i) + L".bak");
            if (!MoveFileExW(LongPath(dll).c_str(), LongPath(bak).c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
                Fail("Cannot move the old " + U(dll) + " aside", GetLastError());
            Say("Replaced %s with Foreman %s (old one kept as mods\\.foreman\\replaced\\%s)", what.c_str(), bundled.c_str(),
                U(bak.filename()).c_str());
            g_summary.lines.push_back("Replaced " + what + " with Foreman " + bundled + " (the old version.dll is kept in mods\\.foreman\\replaced)");
        }
        // the spare copy is now mods\foreman\version.dll.spare (other loaders loaded a .dll there as a code mod)
        fs::path oldSpare = game / L"mods" / L"foreman" / L"version.dll";
        if (Exists(oldSpare)) {
            std::error_code e2;
            if (fs::remove(fs::path(LongPath(oldSpare)), e2)) Say("Removed the old spare copy mods\\foreman\\version.dll");
            else Fail("Cannot remove " + U(oldSpare), (DWORD)e2.value());
        }
        Say("Installing the Foreman Mod Loader %s", bundled.c_str());
        for (auto& f : g_payload) {
            if (!StartsWith(f.rel, "game/") || !isLoaderFile(f.rel)) continue;
            WriteOut(game / P(f.rel.substr(5)), f.data.data(), f.data.size());
            Say("  %s", f.rel.substr(5).c_str());
            prog.Add(f.data.size() + 1);
        }
        g_summary.lines.push_back("Foreman Mod Loader " + bundled + " installed (version.dll) - runs your mods");
    } else if (!keptNewer.empty()) {
        Say("Keeping the installed Foreman %s (newer than %s)", keptNewer.c_str(), bundled.c_str());
        g_summary.lines.push_back("Kept your newer Foreman Mod Loader " + keptNewer);
    } else {
        Say("Not installing Foreman (--no-loader)");
    }

    // (c) the in-game manager (and any other game files in the payload)
    Say("Installing the in-game mod manager");
    for (auto& f : g_payload) {
        if (!StartsWith(f.rel, "game/") || isLoaderFile(f.rel)) continue;
        WriteOut(game / P(f.rel.substr(5)), f.data.data(), f.data.size());
        Say("  %s", f.rel.substr(5).c_str());
        prog.Add(f.data.size() + 1);
    }
    MakeDirs(mods / L".manager");
    UpdateSettings(o.shareUsage);
    g_summary.lines.push_back("In-game mod manager installed in " + U(mods / kManagerFolder));

    // (d) registry: our key + nxm://
    if (o.registry) {
        Say("Saving settings");
        if (!RegSet("InstallDir", U(app)) || !RegSet("GameDir", U(game)) || !RegSet("Version", kVersion))
            Fail("Cannot write HKCU\\Software\\DirtTownModManager", GetLastError());
        if (o.nxm) {
            std::string prev;
            if (!RegisterNxmHandler(app / kAppExeName, &prev)) Fail("Cannot register the nxm:// handler", GetLastError());
            if (!prev.empty()) RegSet("PrevNxm", prev);   // empty = it was us already: keep what we saved before
            Say("Registered for nxm:// links (Mod Manager Download)");
            g_summary.lines.push_back("Handles \"Mod Manager Download\" buttons on Nexus Mods");
        }
        if (RegisterUpdateTask(app / kAppExeName)) {
            Say("Added the daily update task (Task Scheduler: \"Foreman Update\")");
            g_summary.lines.push_back("Keeps itself up to date once a day, also when you do not open it");
        }
    } else {
        Say("Skipping the registry (--no-registry)");
    }

    // (e) shortcuts (the ones named before the rename go away)
    if (o.touchShortcuts) {
        for (const fs::path& old : {OldStartMenuShortcut(), OldDesktopShortcut()}) {
            std::error_code e2;
            if (fs::remove(old, e2)) Say("Removed the old shortcut %s", U(old).c_str());
        }
    }
    if (o.startMenu) {
        CreateShortcut(StartMenuShortcut(), app / kAppExeName, app, L"Manage Dirt Town mods");
        Say("Start menu shortcut added");
    }
    if (o.desktop) {
        CreateShortcut(DesktopShortcut(), app / kAppExeName, app, L"Manage Dirt Town mods");
        Say("Desktop shortcut added");
    }

    // (f) Apps & features
    if (o.registry) {
        HKEY k = nullptr;
        LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr);
        if (r != ERROR_SUCCESS) Fail("Cannot write the uninstall entry", (DWORD)r);
        try {
            uint64_t kb = (DirectorySize(app) + DirectorySize(mods / kManagerFolder)) / 1024;
            RegWriteStr(k, L"DisplayName", L"Foreman - Dirt Town Mod Manager");
            RegWriteStr(k, L"DisplayVersion", W(kVersion));
            RegWriteStr(k, L"Publisher", L"Foreman");
            RegWriteStr(k, L"DisplayIcon", (app / kAppExeName).wstring() + L",0");
            RegWriteStr(k, L"InstallLocation", app.wstring());
            RegWriteStr(k, L"UninstallString", L"\"" + uninst.wstring() + L"\" --uninstall");
            RegWriteStr(k, L"QuietUninstallString", L"\"" + uninst.wstring() + L"\" --uninstall --silent");
            RegWriteDword(k, L"NoModify", 1);
            RegWriteDword(k, L"NoRepair", 1);
            RegWriteDword(k, L"EstimatedSize", (DWORD)std::min<uint64_t>(kb, 0xFFFFFFFF));
        } catch (...) {
            RegCloseKey(k);
            throw;
        }
        RegCloseKey(k);
        Say("Added to Apps & features");
    }
    if (prog.out) prog.out->store(1.0f);
    Say("Done.");
}

// ------------------------------------------------------------------------------------------------ uninstall
struct UninstallOptions {
    fs::path gameDir, installDir;
    bool removeLoader = false, removeCache = false, shortcuts = true, registry = true;
};

fs::path g_removeDirAtExit;   // the install folder, when we run from inside it

// A folder we are sure is ours (never rmdir something else because of a bad registry value).
bool LooksLikeInstallDir(const fs::path& dir) {
    if (dir.empty() || dir == dir.root_path()) return false;
    std::string name = U(dir.filename());
    return IContains(name, "Dirt Town Mod Manager") || IContains(name, "Foreman") || Exists(dir / kAppExeName) ||
           Exists(dir / kUninstallExeName) || Exists(dir / kOldUninstallExeName);
}

void RemovePath(const fs::path& p) {
    std::string err;
    if (!RemoveTree(p, &err)) {
        DWORD e = GetLastError();
        Fail("Cannot remove " + U(p), e ? e : ERROR_ACCESS_DENIED);
    }
}

// The daily "Foreman Update" task (Task Scheduler, this user only, no admin): DirtTownModManager.exe --background-update
// keeps Foreman up to date also when nobody opens it. It runs at a random time of day, or at the next chance when the PC
// was off, does nothing while Foreman or the game is open (they update it themselves) or with "update Foreman" off.
static const wchar_t* kUpdateTask = L"Foreman Update";

static ITaskFolder* TaskRoot(ITaskService** svcOut) {
    ITaskService* svc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService, (void**)&svc))) return nullptr;
    VARIANT none{};
    if (FAILED(svc->Connect(none, none, none, none))) { svc->Release(); return nullptr; }
    ITaskFolder* root = nullptr;
    BSTR path = SysAllocString(L"\\");
    HRESULT hr = svc->GetFolder(path, &root);
    SysFreeString(path);
    if (FAILED(hr)) { svc->Release(); return nullptr; }
    *svcOut = svc;
    return root;
}

static std::wstring XmlEscape(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'&') o += L"&amp;"; else if (c == L'<') o += L"&lt;"; else if (c == L'>') o += L"&gt;"; else if (c == L'"') o += L"&quot;"; else o += c;
    }
    return o;
}

bool RegisterUpdateTask(const fs::path& exe) {
    ITaskService* svc = nullptr;
    ITaskFolder* root = TaskRoot(&svc);
    if (!root) return false;
    SYSTEMTIME now;
    GetLocalTime(&now);
    // a time of day of its own for each PC (10:00-21:59), so not every Foreman asks at once
    unsigned r = (unsigned)GetTickCount64() ^ (unsigned)GetCurrentProcessId() * 2654435761u;
    int hour = 10 + (int)(r % 12), minute = (int)((r / 12) % 60);
    wchar_t start[32];
    swprintf_s(start, L"%04d-%02d-%02dT%02d:%02d:00", now.wYear, now.wMonth, now.wDay, hour, minute);
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
        L"<RegistrationInfo><Author>Foreman</Author><Description>Keeps Foreman - Dirt Town Mod Manager up to date. "
        L"It checks finepointinteractive.com once a day and installs a new version when Dirt Town and Foreman are closed. "
        L"Turn it off in Foreman: Settings, Foreman itself.</Description></RegistrationInfo>"
        L"<Triggers><CalendarTrigger><StartBoundary>" + std::wstring(start) + L"</StartBoundary><Enabled>true</Enabled>"
        L"<ScheduleByDay><DaysInterval>1</DaysInterval></ScheduleByDay></CalendarTrigger></Triggers>"
        L"<Principals><Principal id=\"Author\"><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><StartWhenAvailable>true</StartWhenAvailable>"
        L"<RunOnlyIfNetworkAvailable>true</RunOnlyIfNetworkAvailable><ExecutionTimeLimit>PT1H</ExecutionTimeLimit>"
        L"<Enabled>true</Enabled><Hidden>false</Hidden></Settings>"
        L"<Actions Context=\"Author\"><Exec><Command>" + XmlEscape(exe.wstring()) + L"</Command><Arguments>--background-update</Arguments>"
        L"<WorkingDirectory>" + XmlEscape(exe.parent_path().wstring()) + L"</WorkingDirectory></Exec></Actions></Task>";
    BSTR name = SysAllocString(kUpdateTask), text = SysAllocString(xml.c_str());
    VARIANT none{};
    IRegisteredTask* task = nullptr;
    HRESULT hr = root->RegisterTask(name, text, TASK_CREATE_OR_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN, none, &task);
    SysFreeString(name);
    SysFreeString(text);
    if (task) task->Release();
    root->Release();
    svc->Release();
    if (FAILED(hr)) Say("Could not add the daily update task (0x%08lx); Foreman still updates itself when it runs", (unsigned long)hr);
    return SUCCEEDED(hr);
}

void RemoveUpdateTask() {
    ITaskService* svc = nullptr;
    ITaskFolder* root = TaskRoot(&svc);
    if (!root) return;
    BSTR name = SysAllocString(kUpdateTask);
    if (SUCCEEDED(root->DeleteTask(name, 0))) Say("Removed the daily update task");
    SysFreeString(name);
    root->Release();
    svc->Release();
}

void RunUninstall(const UninstallOptions& o, Progress& prog) {
    prog.total = 6;
    const fs::path game = o.gameDir, app = o.installDir;
    if (GameProcessIn(game)) Fail("Dirt Town is running; close it first", ERROR_SHARING_VIOLATION);

    // read what we need from the registry before deleting it
    std::string prevNxm = o.registry ? RegGet("PrevNxm") : std::string();

    if (!game.empty() && IsGameDir(game)) {
        fs::path mm = game / L"mods" / kManagerFolder;
        if (Exists(mm)) {
            RemovePath(mm);
            Say("Removed %s", U(mm).c_str());
        }
        if (o.removeLoader) {
            fs::path dll = game / L"version.dll";
            if (Exists(dll) && IsForeman(dll)) {
                RemovePath(dll);
                Say("Removed Foreman (%s)", U(dll).c_str());
                // a loader that ran alongside Foreman becomes version.dll again (the newest one by file time)
                fs::path chain;
                fs::file_time_type newest{};
                for (const fs::path& c : ChainFiles(game)) {
                    std::error_code ec;
                    auto t = fs::last_write_time(fs::path(LongPath(c)), ec);
                    if (!ec && (chain.empty() || t > newest)) { chain = c; newest = t; }
                }
                fs::path bak = chain.empty() ? NewestReplacedBackup(game) : fs::path();
                if (!chain.empty()) {
                    if (!MoveFileExW(LongPath(chain).c_str(), LongPath(dll).c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
                        Fail("Cannot restore " + U(chain), GetLastError());
                    Say("Restored %s as version.dll (it ran alongside Foreman as %s)", DescribeDll(dll).c_str(),
                        U(chain.filename()).c_str());
                } else if (!bak.empty()) {
                    if (!MoveFileExW(LongPath(bak).c_str(), LongPath(dll).c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
                        Fail("Cannot restore " + U(bak), GetLastError());
                    Say("Restored the version.dll Foreman replaced (%s, from %s)", DescribeDll(dll).c_str(),
                        U(bak.filename()).c_str());
                }
            } else if (Exists(dll)) {
                Say("Leaving %s: it is not Foreman (%s)", U(dll).c_str(), DescribeDll(dll).c_str());
            }
            fs::path docs = game / L"mods" / L"foreman";
            if (Exists(docs)) {
                RemovePath(docs);
                Say("Removed %s", U(docs).c_str());
            }
        }
    } else {
        Say("Game folder not found; nothing to remove there");
    }
    prog.Add(1);

    if (o.removeCache) {
        fs::path cache = CacheDir();
        if (Exists(cache)) {
            RemovePath(cache);
            Say("Removed the download cache %s", U(cache).c_str());
        }
    }
    prog.Add(1);

    if (o.registry) {
        if (NxmHandlerIsUs(app / kAppExeName) || IContains(NxmHandlerCommand(), "DirtTownModManager")) {
            RestoreNxmHandler(prevNxm);
            Say(prevNxm.empty() ? "Removed the nxm:// handler" : "Gave nxm:// links back to the previous handler");
        }
        RemoveUpdateTask();
        RegDeleteTreeW(HKEY_CURRENT_USER, kOurKey);
        RegDeleteKeyW(HKEY_CURRENT_USER, kOurKey);
        RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
        RegDeleteKeyW(HKEY_CURRENT_USER, kUninstallKey);
        Say("Removed registry entries");
    } else {
        Say("Skipping the registry (--no-registry)");
    }
    prog.Add(1);

    if (o.shortcuts) {
        for (const fs::path& lnk : {StartMenuShortcut(), DesktopShortcut(), OldStartMenuShortcut(), OldDesktopShortcut()}) {
            std::error_code ec;
            if (fs::remove(lnk, ec)) Say("Removed %s", U(lnk).c_str());
        }
    }
    prog.Add(1);

    if (!app.empty() && Exists(app)) {
        if (!LooksLikeInstallDir(app)) {
            Say("Not removing %s: it does not look like our install folder", U(app).c_str());
        } else {
            CloseApp(app, true);
            fs::path self = ExePath();
            if (IsInside(self, app)) {
                // we run from it: delete everything but ourselves now, the rest once we exit
                std::error_code ec;
                for (auto& e : fs::directory_iterator(app, ec)) {
                    if (SamePath(e.path(), self)) continue;
                    std::string err;
                    RemoveTree(e.path(), &err);
                }
                g_removeDirAtExit = app;
                Say("Removing %s (finishes when setup closes)", U(app).c_str());
            } else {
                RemovePath(app);
                Say("Removed %s", U(app).c_str());
            }
        }
    }
    prog.Add(2);
    Say("Done.");
}

// Runs after the process exits: cmd retries rmdir for ~30 s (the exe stays locked until we are gone).
void ScheduleRemoveDir(const fs::path& dir) {
    std::wstring d = dir.wstring();
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmdExe = std::wstring(sys) + L"\\cmd.exe";
    std::wstring cmd = L"\"" + cmdExe + L"\" /d /c \"for /l %i in (1,1,30) do @(ping -n 2 127.0.0.1 >nul & rmdir /s /q \"" + d +
                       L"\" 2>nul & if not exist \"" + d + L"\" exit)\"";
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(cmdExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                       tmp, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// ================================================================================================ job runner
struct Job {
    std::atomic<int> state{0};   // 0 idle, 1 running, 2 done, 3 failed
    std::atomic<float> progress{0};
    std::mutex mu;
    std::string error;
    bool accessDenied = false;
    std::thread thread;

    void Start(std::function<void(Progress&)> work) {
        if (thread.joinable()) thread.join();
        state = 1;
        progress = 0;
        {
            std::lock_guard<std::mutex> lock(mu);
            error.clear();
            accessDenied = false;
        }
        thread = std::thread([this, work] {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            Progress p;
            p.out = &progress;
            try {
                work(p);
                state = 2;
            } catch (const StepError& e) {
                Say("ERROR: %s", e.message.c_str());
                std::lock_guard<std::mutex> lock(mu);
                error = e.message;
                accessDenied = e.accessDenied;
                state = 3;
            } catch (const std::exception& e) {
                Say("ERROR: %s", e.what());
                std::lock_guard<std::mutex> lock(mu);
                error = e.what();
                state = 3;
            }
            CoUninitialize();
            host::RequestRedraw();
        });
    }
    void Join() {
        if (thread.joinable()) thread.join();
    }
} g_job;

// Silent mode never closes the game itself: it reports and fails (exit code 3).
bool GameIsClosed(const fs::path& game) {
    if (!GameProcessIn(game)) return true;
    Say("ERROR: Dirt Town is running from %s - close it and run setup again", U(game).c_str());
    return false;
}

// ================================================================================================ manager settings
// Foreman no longer uses a Nexus Mods API key: an "apiKey" saved by an older version is removed from
// %LOCALAPPDATA%\DirtTownModManager\settings.json (every other field is kept).
fs::path SettingsFile() {
    if (!g_args.settingsDir.empty()) return fs::path(g_args.settingsDir) / L"settings.json";
    return CacheDir() / L"settings.json";   // == AppDataDir() without creating the folder
}

// "shareUsage" from settings.json: 1 true, 0 false, -1 not set (or no file)
int SavedShareUsage() {
    std::string text;
    if (!ReadFileText(SettingsFile(), text)) return -1;
    Json j = Json::parse(text);
    if (!j.isObject() || !j.has("shareUsage")) return -1;
    return j["shareUsage"].boolean(true) ? 1 : 0;
}

// Writes "shareUsage" and drops an old "apiKey"; every other field is kept. An unreadable settings.json is kept as
// settings.json.bad and a new one is started.
void UpdateSettings(bool shareUsage) {
    fs::path file = SettingsFile();
    Json j = Json::object();
    std::string text;
    if (ReadFileText(file, text) && !Trim(text).empty()) {
        Json old = Json::parse(text);
        if (old.isObject()) j = old;
        else {
            fs::path bad = file;
            bad += L".bad";
            std::error_code ec;
            fs::copy_file(file, bad, fs::copy_options::overwrite_existing, ec);
            Say("settings.json could not be read; kept it as settings.json.bad");
        }
    }
    bool hadKey = j.has("apiKey");
    if (hadKey) j.erase("apiKey");
    j.set("shareUsage", shareUsage);
    if (!WriteFileAtomic(file, j.dump(true))) {
        Say("Could not update %s", U(file).c_str());
        return;
    }
    if (hadKey) Say("Removed the saved Nexus API key (Foreman no longer uses one)");
    Say("Anonymous usage statistics: %s", shareUsage ? "on" : "off");
}

// ================================================================================================ silent mode
int RunSilent() {
    Say("%s setup %s (silent %s)", kShownName, kVersion, g_args.uninstall ? "uninstall" : g_args.update ? "update" : "install");
    fs::path game = g_args.game;
    fs::path app = g_args.installDir;
    bool registry = !g_args.noRegistry;
    if (game.empty() && registry) game = P(RegGet("GameDir"));
    if (game.empty()) game = FindGame().dir;
    if (g_args.update) {
        // Foreman updating itself: one at a time; wait for the game and the app that started us; keep every choice
        HANDLE one = CreateMutexW(nullptr, TRUE, L"Local\\ForemanSelfUpdate");
        if (one && GetLastError() == ERROR_ALREADY_EXISTS) { Say("another update is already running"); return 0; }
        if (app.empty() && registry) app = P(RegGet("InstallDir"));
        for (DWORD pid : g_args.waitPids)
            if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
                Say("waiting for process %lu to end", pid);
                WaitForSingleObject(h, INFINITE);
                CloseHandle(h);
            }
        // the game started again meanwhile, or the desktop app is still open: wait for those too (up to a day)
        for (int i = 0; i < 24 * 60 * 6 && (GameProcessIn(game) || !FindAppProcesses(app.empty() ? DefaultInstallDir() : app).empty()); i++) {
            if (i == 0) Say("waiting for Dirt Town and Foreman's app to close");
            Sleep(10000);
        }
        Sleep(1500);   // let the game's files go
    }

    if (g_args.uninstall) {
        if (app.empty() && registry) app = P(RegGet("InstallDir"));
        if (app.empty() && _wcsnicmp(ExePath().filename().c_str(), L"Uninstall", 9) == 0) app = ExePath().parent_path();
        if (!GameIsClosed(game)) return 3;
        UninstallOptions o;
        o.gameDir = game;
        o.installDir = app;
        o.removeLoader = g_args.removeLoader;
        o.removeCache = g_args.removeCache;
        o.shortcuts = !g_args.noShortcuts;
        o.registry = registry;
        g_job.Start([o](Progress& p) { RunUninstall(o, p); });
    } else {
        std::string err;
        if (!LoadPayload(err)) { Say("ERROR: %s", err.c_str()); return 1; }
        if (game.empty() || !IsGameDir(game)) { Say("ERROR: Dirt Town not found (use --game \"<folder>\")"); return 2; }
        if (!GameIsClosed(game)) return 3;
        InstallOptions o;
        o.gameDir = game;
        o.installDir = app.empty() ? DefaultInstallDir() : app;
        o.loader = !g_args.noLoader;   // a newer installed Foreman is kept by RunInstall
        o.replaceOther = g_args.replaceOtherLoader;
        o.shareUsage = g_args.noUsageStats ? false : SavedShareUsage() != 0;   // default on; keep a saved "off"
        o.registry = registry;
        o.nxm = !g_args.noNxm && registry;
        o.startMenu = !g_args.noShortcuts;
        o.desktop = !g_args.noShortcuts && g_args.desktopShortcut;
        o.touchShortcuts = !g_args.noShortcuts && !g_args.update;   // an update leaves the player's shortcuts as they are
        if (g_args.update) {
            std::error_code e;
            o.startMenu = fs::exists(StartMenuShortcut(), e);       // refreshed only where the player still has one
            o.desktop = fs::exists(DesktopShortcut(), e);
        }
        g_job.Start([o](Progress& p) { RunInstall(o, p); });
    }
    g_job.Join();
    if (g_job.state != 2) return g_job.accessDenied ? 5 : 1;
    if (g_args.update && g_args.relaunch) {
        fs::path exe = (app.empty() ? DefaultInstallDir() : app) / kAppExeName;
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + exe.wstring() + L"\" --updated";
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, exe.parent_path().c_str(), &si, &pi)) {
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
    }
    return 0;
}

// ================================================================================================ UI
namespace col {
ImVec4 Rgb(int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); }
const ImVec4 paper = Rgb(236, 220, 160);
const ImVec4 paperLight = Rgb(246, 237, 200);
const ImVec4 paperDark = Rgb(223, 204, 141);
const ImVec4 paperDarker = Rgb(208, 187, 120);
const ImVec4 ink = Rgb(42, 35, 22);
const ImVec4 inkMuted = Rgb(42, 35, 22, 0.66f);
const ImVec4 inkFaint = Rgb(42, 35, 22, 0.40f);
const ImVec4 accent = Rgb(178, 59, 40);
const ImVec4 accentHover = Rgb(198, 76, 54);
const ImVec4 accentActive = Rgb(150, 45, 30);
const ImVec4 good = Rgb(58, 104, 42);
}  // namespace col

float S = 1.0f;   // dpi scale
float g_themeDpi = 0;
host::Fonts F;

void ApplyTheme(float s) {
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(12 * s, 7 * s);
    st.ItemSpacing = ImVec2(10 * s, 8 * s);
    st.ItemInnerSpacing = ImVec2(9 * s, 6 * s);
    st.ScrollbarSize = 12 * s;
    st.GrabMinSize = 12 * s;
    st.WindowRounding = st.ChildRounding = st.FrameRounding = st.PopupRounding = st.ScrollbarRounding = st.GrabRounding =
        st.TabRounding = 0;
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1.0f * s;
    st.FrameBorderSize = 1.0f * s;
    st.PopupBorderSize = 1.0f * s;
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = col::ink;
    c[ImGuiCol_TextDisabled] = col::inkFaint;
    c[ImGuiCol_WindowBg] = col::paper;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = col::paperLight;
    c[ImGuiCol_Border] = col::Rgb(42, 35, 22, 0.45f);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = col::paperLight;
    c[ImGuiCol_FrameBgHovered] = col::Rgb(250, 243, 214);
    c[ImGuiCol_FrameBgActive] = col::Rgb(253, 248, 228);
    c[ImGuiCol_Button] = col::paperDark;
    c[ImGuiCol_ButtonHovered] = col::paperDarker;
    c[ImGuiCol_ButtonActive] = col::Rgb(190, 168, 100);
    c[ImGuiCol_CheckMark] = col::accent;
    c[ImGuiCol_CheckboxSelectedBg] = col::paperLight;
    c[ImGuiCol_InputTextCursor] = col::ink;
    c[ImGuiCol_TextLink] = col::accent;
    c[ImGuiCol_SeparatorHovered] = col::accent;
    c[ImGuiCol_SeparatorActive] = col::accentActive;
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripActive] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = col::paperDark;
    c[ImGuiCol_MenuBarBg] = col::paperDark;
    c[ImGuiCol_ModalWindowDimBg] = col::Rgb(42, 35, 22, 0.35f);
    c[ImGuiCol_SliderGrab] = col::accent;
    c[ImGuiCol_SliderGrabActive] = col::accentActive;
    c[ImGuiCol_Header] = col::paperDark;
    c[ImGuiCol_HeaderHovered] = col::paperDarker;
    c[ImGuiCol_HeaderActive] = col::paperDarker;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = col::Rgb(42, 35, 22, 0.30f);
    c[ImGuiCol_ScrollbarGrabHovered] = col::Rgb(42, 35, 22, 0.45f);
    c[ImGuiCol_ScrollbarGrabActive] = col::Rgb(42, 35, 22, 0.60f);
    c[ImGuiCol_PlotHistogram] = col::accent;
    c[ImGuiCol_Separator] = col::Rgb(42, 35, 22, 0.35f);
    c[ImGuiCol_TextSelectedBg] = col::Rgb(178, 59, 40, 0.30f);
    c[ImGuiCol_NavCursor] = col::accent;
}

void PushSize(ImFont* f, float px) { ImGui::PushFont(f, px * S); }
void Pop() { ImGui::PopFont(); }

void Heading(const char* text) {
    PushSize(F.black, 30);
    ImGui::TextUnformatted(text);
    Pop();
    ImGui::Dummy(ImVec2(0, 4 * S));
}

void SubHeading(const char* text) {
    PushSize(F.bold, 18);
    ImGui::TextUnformatted(text);
    Pop();
}

void Para(const char* text) { ImGui::TextWrapped("%s", text); }

void Muted(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col::inkMuted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void Bullet(const char* title, const char* text) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float sq = 7 * S, lh = ImGui::GetTextLineHeight();
    dl->AddRectFilled(ImVec2(p.x + 2 * S, p.y + lh * 0.5f - sq * 0.5f), ImVec2(p.x + 2 * S + sq, p.y + lh * 0.5f + sq * 0.5f),
                      ImGui::GetColorU32(col::accent));
    ImGui::Indent(22 * S);
    PushSize(F.bold, 17);
    ImGui::TextUnformatted(title);
    Pop();
    ImGui::PushStyleColor(ImGuiCol_Text, col::inkMuted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::Unindent(22 * S);
    ImGui::Dummy(ImVec2(0, 2 * S));
}

// A box with a bar on the left: kind 0 = note (ink), 1 = warning (red)
void Callout(int kind, const char* text, const std::function<void()>& extra = nullptr) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x;
    float pad = 14 * S, bar = 5 * S;
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(p.x + bar + pad, p.y + pad));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + w - bar - 2 * pad);
    if (kind == 1) PushSize(F.bold, 17);
    ImGui::TextUnformatted(text);
    if (kind == 1) Pop();
    ImGui::PopTextWrapPos();
    if (extra) extra();
    ImGui::EndGroup();
    ImVec2 end = ImGui::GetItemRectMax();
    dl->ChannelsSetCurrent(0);
    ImVec4 bg = kind == 1 ? col::Rgb(178, 59, 40, 0.10f) : col::Rgb(42, 35, 22, 0.06f);
    dl->AddRectFilled(p, ImVec2(p.x + w, end.y + pad), ImGui::GetColorU32(bg));
    dl->AddRectFilled(p, ImVec2(p.x + bar, end.y + pad), ImGui::GetColorU32(kind == 1 ? col::accent : col::ink));
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(ImVec2(p.x, end.y + pad));
    ImGui::Dummy(ImVec2(w, 0));
    ImGui::Dummy(ImVec2(0, 2 * S));
}

bool Btn(const char* label, bool primary = false, float width = 0) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, col::accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col::accentHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, col::accentActive);
        ImGui::PushStyleColor(ImGuiCol_Text, col::paperLight);
        ImGui::PushStyleColor(ImGuiCol_Border, col::accentActive);
        PushSize(F.bold, 17);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(18 * S, 9 * S));
    bool r = ImGui::Button(label, ImVec2(width, 0));
    ImGui::PopStyleVar();
    if (primary) {
        Pop();
        ImGui::PopStyleColor(5);
    }
    return r;
}

bool Check(const char* label, bool* v) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * S, 4 * S));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, col::Rgb(252, 246, 222));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, col::paperDark);
    bool r = ImGui::Checkbox(label, v);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    return r;
}

float BtnWidth(const char* label, bool primary = false) {
    if (primary) PushSize(F.bold, 17);
    float w = ImGui::CalcTextSize(label, nullptr, true).x + 36 * S;
    if (primary) Pop();
    return w;
}

// ------------------------------------------------------------------------------------------------ wizard state
enum Page { kWelcome, kGame, kOptions, kInstall, kDone, kUninstallOptions, kUninstalling, kUninstalled };
Page g_page = kWelcome;
bool g_quit = false;

struct UiState {
    // game
    char gamePath[1024] = {};
    std::string detectedBranch;
    bool detected = false;
    uint32_t gamePid = 0;
    ULONGLONG lastPidCheck = 0;
    bool askedToClose = false;
    // options
    bool loader = true, nxm = true, startMenu = true, desktop = false, launch = false;
    bool shareUsage = true;            // anonymous usage statistics (settings.json "shareUsage")
    std::string loaderStatus;          // what happens to version.dll (informational)
    std::string otherLoader;           // another (non-Foreman) version.dll in the game folder: its description
    std::string otherChain;            // the foreman_chain_*.dll name it would get
    int otherChoice = 0;               // 0 keep it running alongside Foreman (default), 1 replace it
    std::vector<std::string> chainList;   // foreman_chain_*.dll already there
    std::string nxmStatus;
    std::string optionsForGame;        // the game path the option texts were computed for
    fs::path installDir;
    // uninstall
    bool removeLoader = false, removeCache = false;
    fs::path uninstallGame;
    fs::path replacedBackup;           // newest mods\.foreman\replaced backup (restored if Foreman is removed)
    std::string replacedBackupDesc;
    bool launchedOnce = false;
    std::string payloadError;
} ui;

fs::path GamePathFromUi() { return P(Trim(ui.gamePath)); }

void RefreshGamePid() {
    ULONGLONG now = GetTickCount64();
    if (now - ui.lastPidCheck < 1000 && ui.lastPidCheck) return;
    ui.lastPidCheck = now;
    ui.gamePid = GameProcessIn(g_args.uninstall ? ui.uninstallGame : GamePathFromUi());
    if (!ui.gamePid) ui.askedToClose = false;
}

void ComputeOptionTexts() {
    fs::path game = GamePathFromUi();
    ui.optionsForGame = ui.gamePath;
    std::string bundled = BundledLoaderVersion();
    fs::path dll = game / L"version.dll";
    ui.otherLoader.clear();
    ui.otherChain.clear();
    ui.chainList.clear();
    if (IsGameDir(game)) {
        if (Exists(dll) && !IsForeman(dll)) {
            ui.otherLoader = DescribeDll(dll);
            ui.otherChain = U(ChainFileFor(game, dll).filename());
        }
        for (const fs::path& c : ChainFiles(game)) ui.chainList.push_back(U(c.filename()) + " (" + DescribeDll(c) + ")");
    }
    ui.otherChoice = g_args.replaceOtherLoader ? 1 : 0;
    if (g_args.noLoader) {
        ui.loaderStatus = "Not installed this time (--no-loader test switch).";
    } else if (!Exists(dll)) {
        ui.loaderStatus = "Will be installed as version.dll next to dirttown.exe.";
    } else if (!IsForeman(dll)) {
        ui.loaderStatus = "Another mod loader is installed: " + DescribeDll(dll) + ". Uninstalling Foreman puts it back.";
    } else {
        std::string have = FileVersionString(dll);
        int cmp = have.empty() ? -1 : CompareVersions(have, bundled);
        if (cmp == 0) ui.loaderStatus = "Already installed - up to date.";
        else if (cmp < 0) ui.loaderStatus = "Updates the installed Foreman " + (have.empty() ? std::string("(unknown version)") : have) + ".";
        else ui.loaderStatus = "You have a newer Foreman (" + have + "); it is kept.";
    }
    std::string cmd = NxmHandlerCommand();
    if (cmd.empty()) ui.nxmStatus = "No program handles nxm:// links right now.";
    else if (IContains(cmd, "DirtTownModManager")) ui.nxmStatus = "Foreman already handles them.";
    else if (IContains(cmd, "Vortex")) ui.nxmStatus = "Vortex handles them now. Uninstalling gives them back to Vortex.";
    else if (IContains(cmd, "ModOrganizer") || IContains(cmd, "nxmhandler"))
        ui.nxmStatus = "Mod Organizer handles them now. Uninstalling gives them back.";
    else ui.nxmStatus = "Now handled by: " + cmd + " (given back when you uninstall).";
}

void StartInstall() {
    {
        std::lock_guard<std::mutex> lock(g_logMu);
        g_log.clear();
    }
    InstallOptions o;
    o.gameDir = GamePathFromUi();
    o.installDir = ui.installDir;
    o.loader = ui.loader;
    o.replaceOther = ui.otherChoice == 1;
    o.shareUsage = ui.shareUsage;
    o.nxm = ui.nxm && !g_args.noRegistry;
    o.startMenu = ui.startMenu && !g_args.noShortcuts;
    o.desktop = ui.desktop && !g_args.noShortcuts;
    o.touchShortcuts = !g_args.noShortcuts;
    o.registry = !g_args.noRegistry;
    g_job.Start([o](Progress& p) { RunInstall(o, p); });
    g_page = kInstall;
}

void StartUninstall() {
    {
        std::lock_guard<std::mutex> lock(g_logMu);
        g_log.clear();
    }
    UninstallOptions o;
    o.gameDir = ui.uninstallGame;
    o.installDir = ui.installDir;
    o.removeLoader = ui.removeLoader;
    o.removeCache = ui.removeCache;
    o.shortcuts = !g_args.noShortcuts;
    o.registry = !g_args.noRegistry;
    g_job.Start([o](Progress& p) { RunUninstall(o, p); });
    g_page = kUninstalling;
}

bool RestartAsAdmin() {
    std::wstring params = PathGetArgsW(GetCommandLineW());
    if (g_args.game.empty() && ui.gamePath[0]) params += L" --game \"" + GamePathFromUi().wstring() + L"\"";
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.lpVerb = L"runas";
    std::wstring exe = ExePath().wstring();
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

std::wstring PickFolder(const std::wstring& start) {
    std::wstring out;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return out;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Choose the Dirt Town folder (the one with dirttown.exe)");
    if (!start.empty()) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            dlg->SetFolder(item);
            item->Release();
        }
    }
    if (SUCCEEDED(dlg->Show((HWND)host::WindowHandle()))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            wchar_t* p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

// ------------------------------------------------------------------------------------------------ layout pieces
const char* kInstallSteps[] = {"Welcome", "Game", "Options", "Install", "Done"};
const char* kUninstallSteps[] = {"Options", "Remove", "Done"};

void Header() {
    const float margin = 40 * S;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos();
    float w = ImGui::GetWindowWidth();
    ImGui::SetCursorPos(ImVec2(margin, 22 * S));
    PushSize(F.black, 34);
    ImGui::TextUnformatted("FOREMAN");
    Pop();
    ImGui::SetCursorPos(ImVec2(margin, 64 * S));
    PushSize(F.bold, 14);
    ImGui::PushStyleColor(ImGuiCol_Text, col::accent);
    ImGui::TextUnformatted(g_args.uninstall ? "DIRT TOWN MOD MANAGER  -  UNINSTALL" : "DIRT TOWN MOD MANAGER  -  SETUP");
    ImGui::PopStyleColor();
    Pop();

    // steps, right aligned on the title line
    const char** steps = g_args.uninstall ? kUninstallSteps : kInstallSteps;
    int n = g_args.uninstall ? 3 : 5;
    int cur = g_args.uninstall ? (int)g_page - (int)kUninstallOptions : (int)g_page;
    PushSize(F.bold, 15);
    float gap = 22 * S, total = 0;
    std::vector<std::string> labels;
    for (int i = 0; i < n; ++i) {
        labels.push_back(Fmt("%d  %s", i + 1, steps[i]));
        total += ImGui::CalcTextSize(labels.back().c_str()).x + (i ? gap : 0);
    }
    float x = w - margin - total, y = 56 * S;
    for (int i = 0; i < n; ++i) {
        ImVec4 c = i == cur ? col::accent : (i < cur ? col::ink : col::inkFaint);
        ImVec2 sz = ImGui::CalcTextSize(labels[i].c_str());
        dl->AddText(ImVec2(wp.x + x, wp.y + y), ImGui::GetColorU32(c), labels[i].c_str());
        if (i == cur)
            dl->AddRectFilled(ImVec2(wp.x + x, wp.y + y + sz.y + 3 * S), ImVec2(wp.x + x + sz.x, wp.y + y + sz.y + 6 * S),
                              ImGui::GetColorU32(col::accent));
        x += sz.x + gap;
    }
    Pop();
    float ly = wp.y + 96 * S;
    dl->AddRectFilled(ImVec2(wp.x + margin, ly), ImVec2(wp.x + w - margin, ly + 2.5f * S), ImGui::GetColorU32(col::ink));
}

// Footer: left / right button rows. Returns nothing; the callbacks draw buttons.
void Footer(const std::function<void()>& left, const std::function<void(float rightEdge)>& right) {
    const float margin = 40 * S;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos();
    float w = ImGui::GetWindowWidth(), h = ImGui::GetWindowHeight();
    float top = h - 78 * S;
    dl->AddRectFilled(ImVec2(wp.x + margin, wp.y + top), ImVec2(wp.x + w - margin, wp.y + top + 1.0f * S),
                      ImGui::GetColorU32(col::inkFaint));
    ImGui::SetCursorPos(ImVec2(margin, top + 20 * S));
    if (left) left();
    if (right) right(w - margin);
}

// right-aligned buttons helper: call with the labels in display order
int RightButtons(float rightEdge, const std::vector<std::pair<const char*, int>>& buttons, float y) {
    // second: flags (1 primary, 2 disabled)
    float total = 0;
    for (size_t i = 0; i < buttons.size(); ++i) total += BtnWidth(buttons[i].first, buttons[i].second & 1) + (i ? 10 * S : 0);
    float x = rightEdge - total;
    int clicked = -1;
    for (size_t i = 0; i < buttons.size(); ++i) {
        ImGui::SetCursorPos(ImVec2(x, y));
        bool dis = buttons[i].second & 2;
        if (dis) ImGui::BeginDisabled();
        if (Btn(buttons[i].first, buttons[i].second & 1)) clicked = (int)i;
        if (dis) ImGui::EndDisabled();
        x += BtnWidth(buttons[i].first, buttons[i].second & 1) + 10 * S;
    }
    return clicked;
}

void LogView(float height) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::paperLight);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * S, 10 * S));
    if (ImGui::BeginChild("log", ImVec2(0, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding)) {
        PushSize(F.mono, 14);
        std::lock_guard<std::mutex> lock(g_logMu);
        for (auto& l : g_log) {
            bool err = StartsWith(l, "ERROR");
            if (err) ImGui::PushStyleColor(ImGuiCol_Text, col::accent);
            ImGui::TextUnformatted(l.c_str());
            if (err) ImGui::PopStyleColor();
        }
        Pop();
        if (g_job.state == 1 || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void GameRunningWarning() {
    RefreshGamePid();
    if (!ui.gamePid) return;
    Callout(1, "Dirt Town is running. Setup can't change its files while it runs - close the game to continue.", [] {
        ImGui::Dummy(ImVec2(0, 2 * S));
        if (ui.askedToClose) {
            ImGui::PushStyleColor(ImGuiCol_Text, col::inkMuted);
            ImGui::TextUnformatted("Waiting for the game to close... (save your site first if it asks)");
            ImGui::PopStyleColor();
        } else if (Btn("Close the game")) {
            AskGameToClose(ui.gamePid);
            ui.askedToClose = true;
        }
    });
}

// ------------------------------------------------------------------------------------------------ pages
void PageWelcome() {
    Heading("Welcome");
    Para("This sets up Foreman, the Dirt Town Mod Manager. It installs:");
    ImGui::Dummy(ImVec2(0, 2 * S));
    Bullet("The in-game mod manager",
           "Installs mods from Nexus Mods: click Install, download the file on Nexus, and Foreman installs it. Switch "
           "mods on or off without leaving the game.");
    Bullet("The Foreman Mod Loader",
           "Our mod loader (version.dll), part of the Mod Manager. It runs code mods - including mods made for the Dirt Town "
           "Mod Loader - and keeps any other loader you already have running alongside it.");
    Bullet("The desktop app and one-click installs",
           "Manage mods while the game is closed, and use the \"Mod Manager Download\" buttons on Nexus Mods (nxm:// links).");
    ImGui::Dummy(ImVec2(0, 6 * S));
    SubHeading("Licenses");
    Muted("Foreman - Dirt Town Mod Manager and the Foreman Mod Loader: all rights reserved. Free to use; do not reupload or "
          "redistribute (see LICENSE.txt in mods\\foreman). Uses Dear ImGui (MIT).");
    ImGui::Dummy(ImVec2(0, 6 * S));
    Muted("Installs for your Windows account only - no administrator rights needed. Nothing changes until you press "
          "Install, and your own mods are never touched.");
}

void PageGame() {
    Heading("Where is Dirt Town?");
    if (!g_args.game.empty())
        Muted("Game folder given on the command line.");
    else if (ui.detected)
        Muted(Fmt("Found through Steam%s.", ui.detectedBranch.empty() ? "" : (" (branch: " + ui.detectedBranch + ")").c_str()).c_str());
    else
        Muted("Couldn't find Dirt Town through Steam. Choose the game's folder - the one with dirttown.exe in it.");
    ImGui::Dummy(ImVec2(0, 4 * S));
    SubHeading("Game folder");
    float bw = BtnWidth("Browse...");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - 10 * S);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * S, 9 * S));
    ImGui::InputText("##game", ui.gamePath, sizeof ui.gamePath);
    ImGui::PopStyleVar();
    ImGui::SameLine();
    if (Btn("Browse...")) {
        std::wstring picked = PickFolder(W(ui.gamePath));
        if (!picked.empty()) snprintf(ui.gamePath, sizeof ui.gamePath, "%s", U(picked).c_str());
    }
    bool valid = IsGameDir(GamePathFromUi());
    if (valid) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::good);
        ImGui::TextUnformatted("âœ“ dirttown.exe found");
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, col::accent);
        ImGui::TextUnformatted(ui.gamePath[0] ? "âœ— No dirttown.exe in this folder" : "Choose a folder");
    }
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 8 * S));
    GameRunningWarning();
}

void PageOptions() {
    if (ui.optionsForGame != ui.gamePath) ComputeOptionTexts();
    Heading("Options");
    auto note = [](const std::string& s) {
        ImGui::Indent(ImGui::GetFontSize() + 8 * S + ImGui::GetStyle().ItemInnerSpacing.x);
        Muted(s.c_str());
        ImGui::Unindent(ImGui::GetFontSize() + 8 * S + ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::Dummy(ImVec2(0, 2 * S));
    };
    // Foreman is part of the Mod Manager and always installed: no checkbox, just say what happens.
    Callout(0, ("Foreman Mod Loader " + BundledLoaderVersion() +
                " (built in): runs mods, including mods made for the Dirt Town Mod Loader.\n" + ui.loaderStatus).c_str());
    if (!ui.otherLoader.empty() && !g_args.noLoader) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * S, 4 * S));
        ImGui::RadioButton("Keep it running alongside Foreman - recommended", &ui.otherChoice, 0);
        ImGui::PopStyleVar();
        note("Your installed mods keep working as they do now. It becomes " + ui.otherChain +
             "; its other files stay where they are.");
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * S, 4 * S));
        ImGui::RadioButton("Replace it with Foreman (moved to mods\\.foreman\\replaced)", &ui.otherChoice, 1);
        ImGui::PopStyleVar();
        ImGui::Dummy(ImVec2(0, 2 * S));
    }
    if (!ui.chainList.empty()) {
        std::string list;
        for (auto& c : ui.chainList) list += (list.empty() ? "" : ", ") + c;
        Muted(("Already running alongside Foreman: " + list + ".").c_str());
        ImGui::Dummy(ImVec2(0, 4 * S));
    }

    if (g_args.noRegistry) ImGui::BeginDisabled();
    Check("Open \"Mod Manager Download\" links from Nexus Mods (nxm://)", &ui.nxm);
    if (g_args.noRegistry) ImGui::EndDisabled();
    note(g_args.noRegistry ? std::string("Disabled by --no-registry.") : ui.nxmStatus);

    Check("Add a Start menu shortcut", &ui.startMenu);
    ImGui::SameLine(0, 28 * S);
    Check("Add a desktop shortcut", &ui.desktop);
    Check("Start Dirt Town when setup is done", &ui.launch);
    Check("Share anonymous usage statistics", &ui.shareUsage);
    note("A random install number (not linked to you or your accounts), Foreman and game versions, whether the game is "
         "running, which mods are on, and your country. No IP address, name or Steam/Nexus account is stored. Turn it "
         "off any time in Foreman: Settings > Privacy.");
    ImGui::Dummy(ImVec2(0, 8 * S));
    Muted(("Desktop app folder: " + U(ui.installDir)).c_str());
    ImGui::Dummy(ImVec2(0, 4 * S));
    GameRunningWarning();
}

void ProgressPage(const char* running, const char* ok, const char* failed) {
    int st = g_job.state;
    Heading(st == 1 ? running : st == 2 ? ok : failed);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, col::paperLight);
    ImGui::ProgressBar(g_job.progress.load(), ImVec2(-FLT_MIN, 14 * S), "");
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 4 * S));
    if (st == 3) {
        std::string err, msg;
        bool denied;
        {
            std::lock_guard<std::mutex> lock(g_job.mu);
            err = g_job.error;
            denied = g_job.accessDenied;
        }
        msg = err + (denied ? "\n\nWindows refused access. You can try again as administrator." : "");
        Callout(1, msg.c_str());
    }
    float avail = ImGui::GetContentRegionAvail().y;
    LogView(std::max(120 * S, avail - 4 * S));
}

void PageDone() {
    if (!ui.launchedOnce) {
        ui.launchedOnce = true;
        if (ui.launch) LaunchGame();
    }
    Heading("All set");
    for (auto& l : g_summary.lines) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::good);
        ImGui::TextUnformatted("âœ“");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", l.c_str());
    }
    ImGui::Dummy(ImVec2(0, 8 * S));
    Callout(0, "In the game: press Ctrl+M (main menu or a site) to open the mod manager.\n"
               "The desktop app works any time, even while the game is closed - find it in the Start menu.");
    ImGui::Dummy(ImVec2(0, 6 * S));
    if (Btn("Launch Dirt Town", true)) LaunchGame();
    ImGui::SameLine();
    fs::path exe = ui.installDir / kAppExeName;
    bool have = Exists(exe);
    if (!have) ImGui::BeginDisabled();
    if (Btn("Open Mod Manager")) ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, ui.installDir.c_str(), SW_SHOWNORMAL);
    if (!have) ImGui::EndDisabled();
}

void PageUninstallOptions() {
    Heading("Uninstall");
    Para("Removes Foreman - Dirt Town Mod Manager from this PC.");
    ImGui::Dummy(ImVec2(0, 4 * S));
    bool always = true;
    ImGui::BeginDisabled();
    Check("Remove the in-game mod manager and the desktop app", &always);
    ImGui::EndDisabled();
    Check("Also remove Foreman (version.dll)", &ui.removeLoader);
    ImGui::Indent(ImGui::GetFontSize() + 8 * S + ImGui::GetStyle().ItemInnerSpacing.x);
    Muted(ui.replacedBackup.empty()
              ? "Your code mods need it - keep it if you use any."
              : ("Your code mods need it - keep it if you use any. If removed, the version.dll it replaced (" +
                 ui.replacedBackupDesc + ") is put back.").c_str());
    ImGui::Unindent(ImGui::GetFontSize() + 8 * S + ImGui::GetStyle().ItemInnerSpacing.x);
    Check("Delete downloaded files and the manager's cache", &ui.removeCache);
    ImGui::Indent(ImGui::GetFontSize() + 8 * S + ImGui::GetStyle().ItemInnerSpacing.x);
    Muted(U(CacheDir()).c_str());
    ImGui::Unindent(ImGui::GetFontSize() + 8 * S + ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::Dummy(ImVec2(0, 8 * S));
    if (ui.uninstallGame.empty())
        Muted("The game folder wasn't found, so only the desktop app is removed.");
    else
        Muted(("Your mods in " + U(ui.uninstallGame / L"mods") + " are left alone.").c_str());
    ImGui::Dummy(ImVec2(0, 4 * S));
    GameRunningWarning();
}

void PageUninstalled() {
    Heading("Removed");
    Para("Foreman - Dirt Town Mod Manager was removed. Your mods were left in place.");
    if (!ui.removeLoader) {
        ImGui::Dummy(ImVec2(0, 4 * S));
        Muted("Foreman stays installed, so your code mods keep working.");
    }
}

bool Frame(const host::Fonts& fonts, float dpi) {
    F = fonts;
    S = dpi;
    if (g_themeDpi != dpi) {
        ApplyTheme(dpi);
        g_themeDpi = dpi;
    }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##setup", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
    Header();

    // job finished -> next page
    if (g_page == kInstall && g_job.state == 2) g_page = kDone;
    if (g_page == kUninstalling && g_job.state == 2) g_page = kUninstalled;

    const float margin = 40 * S;
    ImGui::SetCursorPos(ImVec2(margin, 118 * S));
    float contentH = ImGui::GetWindowHeight() - 118 * S - 78 * S - 14 * S;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("content", ImVec2(ImGui::GetWindowWidth() - 2 * margin, contentH), ImGuiChildFlags_None,
                      g_page == kInstall || g_page == kUninstalling ? ImGuiWindowFlags_NoScrollbar : 0);
    if (!ui.payloadError.empty() && !g_args.uninstall) {
        Heading(RunningFromZip() ? "Unzip Foreman first" : "Setup can't find its files");
        Callout(1, ui.payloadError.c_str());
    } else {
        switch (g_page) {
        case kWelcome: PageWelcome(); break;
        case kGame: PageGame(); break;
        case kOptions: PageOptions(); break;
        case kInstall: ProgressPage("Installing...", "Installed", "Setup hit a problem"); break;
        case kDone: PageDone(); break;
        case kUninstallOptions: PageUninstallOptions(); break;
        case kUninstalling: ProgressPage("Removing...", "Removed", "Uninstall hit a problem"); break;
        case kUninstalled: PageUninstalled(); break;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    // footer
    float btnY = ImGui::GetWindowHeight() - 78 * S + 20 * S;
    bool running = g_job.state == 1;
    Footer(
        [&] {
            bool canCancel = !running && g_page != kDone && g_page != kUninstalled;
            if (canCancel && Btn("Cancel")) g_quit = true;
        },
        [&](float right) {
            int c;
            if (!ui.payloadError.empty() && !g_args.uninstall) {
                if (RightButtons(right, {{"Close", 1}}, btnY) == 0) g_quit = true;
                return;
            }
            switch (g_page) {
            case kWelcome:
                if (RightButtons(right, {{"Next", 1}}, btnY) == 0) g_page = kGame;
                break;
            case kGame: {
                RefreshGamePid();
                bool ok = IsGameDir(GamePathFromUi()) && !ui.gamePid;
                c = RightButtons(right, {{"Back", 0}, {"Next", ok ? 1 : 3}}, btnY);
                if (c == 0) g_page = kWelcome;
                if (c == 1) { ComputeOptionTexts(); g_page = kOptions; }
                break;
            }
            case kOptions: {
                RefreshGamePid();
                bool ok = IsGameDir(GamePathFromUi()) && !ui.gamePid;
                c = RightButtons(right, {{"Back", 0}, {"Install", ok ? 1 : 3}}, btnY);
                if (c == 0) g_page = kGame;
                if (c == 1) StartInstall();
                break;
            }
            case kInstall: {
                if (g_job.state == 3) {
                    bool denied;
                    {
                        std::lock_guard<std::mutex> lock(g_job.mu);
                        denied = g_job.accessDenied;
                    }
                    std::vector<std::pair<const char*, int>> b = {{"Back", 0}};
                    if (denied) b.push_back({"Restart as administrator", 0});
                    b.push_back({"Retry", 1});
                    c = RightButtons(right, b, btnY);
                    if (c == 0) g_page = kOptions;
                    else if (denied && c == 1) { if (RestartAsAdmin()) g_quit = true; }
                    else if (c == (int)b.size() - 1) { RefreshGamePid(); StartInstall(); }
                } else {
                    RightButtons(right, {{"Next", 3}}, btnY);
                }
                break;
            }
            case kDone:
                if (RightButtons(right, {{"Close", 0}}, btnY) == 0) g_quit = true;
                break;
            case kUninstallOptions: {
                RefreshGamePid();
                bool ok = !ui.gamePid || ui.uninstallGame.empty();
                if (RightButtons(right, {{"Uninstall", ok ? 1 : 3}}, btnY) == 0) StartUninstall();
                break;
            }
            case kUninstalling: {
                if (g_job.state == 3) {
                    bool denied;
                    {
                        std::lock_guard<std::mutex> lock(g_job.mu);
                        denied = g_job.accessDenied;
                    }
                    std::vector<std::pair<const char*, int>> b;
                    if (denied) b.push_back({"Restart as administrator", 0});
                    b.push_back({"Retry", 1});
                    c = RightButtons(right, b, btnY);
                    if (denied && c == 0) { if (RestartAsAdmin()) g_quit = true; }
                    else if (c == (int)b.size() - 1) StartUninstall();
                } else {
                    RightButtons(right, {{"Close", 3}}, btnY);
                }
                break;
            }
            case kUninstalled:
                if (RightButtons(right, {{"Close", 1}}, btnY) == 0) g_quit = true;
                break;
            }
        });
    ImGui::End();
    return !g_quit;
}

int RunUi() {
    if (g_args.uninstall) {
        fs::path app = g_args.installDir;
        if (app.empty() && !g_args.noRegistry) app = P(RegGet("InstallDir"));
        if (app.empty() && _wcsnicmp(ExePath().filename().c_str(), L"Uninstall", 9) == 0) app = ExePath().parent_path();
        ui.installDir = app;
        fs::path game = g_args.game;
        if (game.empty() && !g_args.noRegistry) game = P(RegGet("GameDir"));
        if (game.empty()) game = FindGame().dir;
        if (!IsGameDir(game)) game.clear();
        ui.uninstallGame = game;
        if (!game.empty()) {
            ui.replacedBackup = NewestReplacedBackup(game);
            if (!ui.replacedBackup.empty()) ui.replacedBackupDesc = DescribeDll(ui.replacedBackup);
        }
        g_page = kUninstallOptions;
    } else {
        std::string err;
        if (!LoadPayload(err)) ui.payloadError = err;
        ui.installDir = g_args.installDir.empty() ? DefaultInstallDir() : fs::path(g_args.installDir);
        if (!g_args.game.empty()) {
            snprintf(ui.gamePath, sizeof ui.gamePath, "%s", U(std::wstring(g_args.game)).c_str());
        } else {
            GameInstall gi = FindGame();
            if (!gi.dir.empty()) {
                ui.detected = true;
                ui.detectedBranch = gi.branch;
                snprintf(ui.gamePath, sizeof ui.gamePath, "%s", U(gi.dir).c_str());
            }
        }
        if (g_args.noLoader) ui.loader = false;   // test switch only: Foreman is otherwise always installed
        if (g_args.noNxm || g_args.noRegistry) ui.nxm = false;
        if (g_args.noShortcuts) ui.startMenu = false;
        ui.shareUsage = g_args.noUsageStats ? false : SavedShareUsage() != 0;   // reinstall: show the saved choice
        if (g_args.testPage == L"game") g_page = kGame;
        if (g_args.testPage == L"options") { ComputeOptionTexts(); g_page = kOptions; }
    }

    host::WindowOptions wo;
    wo.title = g_args.uninstall ? L"Uninstall Foreman - Dirt Town Mod Manager" : L"Foreman - Dirt Town Mod Manager Setup";
    wo.width = 900;
    wo.height = 680;
    wo.minWidth = 780;
    wo.minHeight = 600;
    wo.iconResourceId = 1;
    int code = host::Run(wo, Frame, [] { return g_job.state != 1; });   // can't close while working
    g_job.Join();
    return code;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool argsOk = ParseArgs();
    if (!g_args.logFile.empty()) g_logPath = g_args.logFile;
    else {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        g_logPath = fs::path(tmp) / L"DirtTownModManagerSetup.log";
    }
    if (g_args.uninstall) {   // never keep the install folder busy as our current directory
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        SetCurrentDirectoryW(tmp);
    }
    int code;
    if (!argsOk) {
        Say("ERROR: unknown or incomplete command-line arguments");
        if (!g_args.silent)
            MessageBoxW(nullptr,
                        L"Unknown command-line arguments.\n\nSupported: --uninstall --silent --game <dir> --install-dir <dir> "
                        L"--no-loader --no-nxm --no-shortcuts --desktop-shortcut --remove-loader --remove-cache "
                        L"--payload-dir <dir> --no-registry --log <file>",
                        L"Foreman - Dirt Town Mod Manager Setup", MB_ICONERROR);
        code = 2;
    } else if (!g_args.testTaskExe.empty() || g_args.testRemoveTask) {
        if (g_args.testRemoveTask) RemoveUpdateTask();
        code = g_args.testTaskExe.empty() ? 0 : RegisterUpdateTask(fs::path(g_args.testTaskExe)) ? 0 : 1;
        Say("Exit code %d", code);
    } else if (g_args.silent) {
        code = RunSilent();
        Say("Exit code %d", code);
    } else {
        code = RunUi();
    }
    if (!g_removeDirAtExit.empty()) ScheduleRemoveDir(g_removeDirAtExit);
    CoUninitialize();
    return code;
}

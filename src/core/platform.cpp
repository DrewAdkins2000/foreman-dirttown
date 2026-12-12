#include "platform.h"

#include "util.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wincodec.h>

#include <algorithm>
#include <map>
#include <memory>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace dtmm {

namespace {

constexpr const wchar_t* kOurKey = L"Software\\DirtTownModManager";
constexpr const wchar_t* kNxmKey = L"Software\\Classes\\nxm";
constexpr const wchar_t* kNxmCommandKey = L"Software\\Classes\\nxm\\shell\\open\\command";
constexpr const wchar_t* kExeName = L"DirtTownModManager.exe";

struct HandleCloser {
    HANDLE h = nullptr;
    explicit HandleCloser(HANDLE x = nullptr) : h(x) {}
    ~HandleCloser() { reset(); }
    void reset(HANDLE x = nullptr) { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = x; }
    HandleCloser(const HandleCloser&) = delete;
    HandleCloser& operator=(const HandleCloser&) = delete;
};

template <class T> struct ComPtr {
    T* p = nullptr;
    ~ComPtr() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() const { return p; }
    operator T*() const { return p; }
};

// A string value from the registry ("" when missing). name nullptr = the default value.
std::wstring RegRead(HKEY root, const wchar_t* key, const wchar_t* name, REGSAM extra = 0) {
    HKEY k;
    if (RegOpenKeyExW(root, key, 0, KEY_QUERY_VALUE | extra, &k) != ERROR_SUCCESS) return {};
    std::wstring out;
    DWORD type = 0, size = 0;
    if (RegQueryValueExW(k, name, nullptr, &type, nullptr, &size) == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
        DWORD sz = (DWORD)(buf.size() * sizeof(wchar_t));
        if (RegQueryValueExW(k, name, nullptr, &type, (BYTE*)buf.data(), &sz) == ERROR_SUCCESS) {
            buf.resize(sz / sizeof(wchar_t));
            while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
            if (type == REG_EXPAND_SZ) {
                wchar_t exp[4096];
                DWORD n = ExpandEnvironmentStringsW(buf.c_str(), exp, 4096);
                if (n && n <= 4096) buf = exp;
            }
            out = buf;
        }
    }
    RegCloseKey(k);
    return out;
}

bool RegWrite(HKEY root, const wchar_t* key, const wchar_t* name, const std::wstring& value) {
    HKEY k;
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

// ---- Valve KeyValues (.vdf / .acf): flattened into "a/b/c" (lower-case keys) -> value
std::map<std::string, std::string> ParseVdf(const std::string& text, std::vector<std::pair<std::string, std::string>>* all = nullptr) {
    std::map<std::string, std::string> out;
    std::vector<std::string> stack;
    std::string pendingKey;
    bool haveKey = false;
    size_t i = 0, n = text.size();
    auto readString = [&](std::string& s) {
        i++;   // opening quote
        while (i < n && text[i] != '"') {
            if (text[i] == '\\' && i + 1 < n) {
                char e = text[i + 1];
                s += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                i += 2;
            } else s += text[i++];
        }
        i++;   // closing quote
    };
    auto path = [&](const std::string& leaf) {
        std::string p;
        for (auto& s : stack) p += s + "/";
        return p + Lower(leaf);
    };
    while (i < n) {
        char c = text[i];
        if (c == '"') {
            std::string s;
            readString(s);
            if (!haveKey) { pendingKey = s; haveKey = true; }
            else {
                out[path(pendingKey)] = s;
                if (all) all->emplace_back(Lower(pendingKey), s);
                haveKey = false;
            }
        } else if (c == '{') {
            stack.push_back(haveKey ? Lower(pendingKey) : std::string());
            haveKey = false;
            i++;
        } else if (c == '}') {
            if (!stack.empty()) stack.pop_back();
            haveKey = false;
            i++;
        } else if (c == '/' && i + 1 < n && text[i + 1] == '/') {
            while (i < n && text[i] != '\n') i++;
        } else i++;
    }
    return out;
}

std::vector<fs::path> SteamRoots() {
    std::vector<fs::path> roots;
    auto add = [&](const std::wstring& p) {
        if (p.empty()) return;
        fs::path path = fs::path(p).lexically_normal();
        std::error_code ec;
        if (!fs::is_directory(path, ec)) return;
        for (auto& r : roots) if (Lower(U(r)) == Lower(U(path))) return;
        roots.push_back(path);
    };
    add(RegRead(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"));
    add(RegRead(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"));
    add(RegRead(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath"));
    wchar_t pf[MAX_PATH];
    if (GetEnvironmentVariableW(L"ProgramFiles(x86)", pf, MAX_PATH)) add(std::wstring(pf) + L"\\Steam");
    return roots;
}

std::vector<fs::path> SteamLibraries() {
    std::vector<fs::path> libs;
    auto add = [&](const fs::path& p) {
        fs::path n = p.lexically_normal();
        for (auto& l : libs) if (Lower(U(l)) == Lower(U(n))) return;
        libs.push_back(n);
    };
    for (auto& root : SteamRoots()) {
        add(root);
        std::string text;
        if (!ReadFileText(root / "steamapps" / "libraryfolders.vdf", text) && !ReadFileText(root / "config" / "libraryfolders.vdf", text))
            continue;
        std::vector<std::pair<std::string, std::string>> all;
        ParseVdf(text, &all);
        for (auto& kv : all) {
            if (kv.first == "path") add(P(kv.second));
            else if (kv.second.size() > 2 && kv.second[1] == ':' && kv.first.find_first_not_of("0123456789") == std::string::npos)
                add(P(kv.second));   // old format: "1" "D:\\SteamLibrary"
        }
    }
    return libs;
}

// Fill branch/build from the appmanifest in `steamapps`; returns the install folder ("" if no manifest).
fs::path ReadManifest(const fs::path& steamapps, GameInstall& g) {
    std::string text;
    if (!ReadFileText(steamapps / Fmt("appmanifest_%d.acf", kSteamAppId), text)) return {};
    auto kv = ParseVdf(text);
    std::string installdir = kv["appstate/installdir"];
    g.steamBuildId = kv["appstate/buildid"];
    std::string beta = kv["appstate/userconfig/betakey"];
    if (beta.empty()) beta = kv["appstate/mountedconfig/betakey"];
    g.branch = beta.empty() ? "public" : beta;
    if (installdir.empty()) return {};
    return steamapps / "common" / P(installdir);
}

std::wstring Quote(const fs::path& p) {
    std::wstring s = p.wstring();
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return L"\"" + s + L"\"";
}

// The exe path at the start of a command line ("\"C:\\x\\a.exe\" \"%1\"" -> C:\x\a.exe).
fs::path CommandExe(const std::string& cmd) {
    std::string c = Trim(cmd);
    if (c.empty()) return {};
    if (c[0] == '"') {
        size_t e = c.find('"', 1);
        return P(c.substr(1, e == std::string::npos ? std::string::npos : e - 1));
    }
    size_t lower = Lower(c).find(".exe");
    if (lower != std::string::npos) return P(c.substr(0, lower + 4));
    return P(c.substr(0, c.find(' ')));
}

bool SamePath(const fs::path& a, const fs::path& b) {
    if (a.empty() || b.empty()) return false;
    std::error_code ec;
    if (fs::equivalent(a, b, ec)) return true;
    return Lower(U(fs::absolute(a, ec).lexically_normal())) == Lower(U(fs::absolute(b, ec).lexically_normal()));
}

bool PointsAtAManager(const std::string& cmd) {
    fs::path exe = CommandExe(cmd);
    return !exe.empty() && Lower(U(exe.filename())) == Lower(U(fs::path(kExeName)));
}

void NotifyAssoc() { SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }

// Run a program hidden, collect its stdout+stderr (up to a limit) and exit code.
bool RunHidden(const fs::path& exe, const std::wstring& args, std::string& output, DWORD& exitCode, std::string* error) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { if (error) *error = Fmt("CreatePipe failed (%lu)", GetLastError()); return false; }
    HandleCloser rdC(rd), wrC(wr);
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HandleCloser nulC(nul);

    // inherit only these handles (other threads may be starting processes at the same time)
    HANDLE inherit[2] = {wr, nul};
    DWORD inheritCount = nul != INVALID_HANDLE_VALUE ? 2 : 1;
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<uint8_t> attrBuf(attrSize);
    auto attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)attrBuf.data();
    bool haveAttrs = InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize) &&
                     UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, inheritCount * sizeof(HANDLE), nullptr, nullptr);

    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = haveAttrs ? sizeof si : sizeof si.StartupInfo;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = SW_HIDE;
    si.StartupInfo.hStdInput = nul != INVALID_HANDLE_VALUE ? nul : nullptr;
    si.StartupInfo.hStdOutput = wr;
    si.StartupInfo.hStdError = wr;
    if (haveAttrs) si.lpAttributeList = attrs;

    std::wstring cmd = Quote(exe) + L" " + args;
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | (haveAttrs ? EXTENDED_STARTUPINFO_PRESENT : 0),
                             nullptr, nullptr, &si.StartupInfo, &pi);
    DWORD createErr = GetLastError();
    if (haveAttrs) DeleteProcThreadAttributeList(attrs);
    wrC.reset();   // our copy of the write end: reading ends when the child exits
    nulC.reset();
    if (!ok) { if (error) *error = Fmt("could not start %s (error %lu)", U(exe.filename()).c_str(), createErr); return false; }
    HandleCloser proc(pi.hProcess), thread(pi.hThread);
    char buf[4096];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(rd, buf, sizeof buf, &got, nullptr) || got == 0) break;
        if (output.size() < 64 * 1024) output.append(buf, got);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    return true;
}

fs::path SystemTar() {
    wchar_t dir[MAX_PATH];
    UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    fs::path sys = n && n < MAX_PATH ? fs::path(dir) : fs::path(L"C:\\Windows\\System32");
    BOOL wow = FALSE;
    if (IsWow64Process(GetCurrentProcess(), &wow) && wow) {   // a 32-bit build: System32 is redirected
        wchar_t win[MAX_PATH];
        if (GetWindowsDirectoryW(win, MAX_PATH)) {
            fs::path native = fs::path(win) / L"Sysnative" / L"tar.exe";
            std::error_code ec;
            if (fs::exists(native, ec)) return native;
        }
    }
    return sys / L"tar.exe";
}

// A path from an archive listing that would land outside the destination.
bool UnsafeEntry(std::string e) {
    e = Trim(e);
    if (e.empty()) return false;
    std::replace(e.begin(), e.end(), '\\', '/');
    if (e[0] == '/' || (e.size() > 1 && e[1] == ':')) return true;
    for (auto& part : Split(e, '/')) if (part == "..") return true;
    return false;
}

// bsdtar's messages, cleaned up for a person: "tar.exe: Error opening archive: ..." -> "Error opening archive: ..."
std::string CleanTarMessage(const std::string& out) {
    std::string msg;
    for (auto& line : Split(out, '\n')) {
        std::string l = Trim(line);
        if (l.empty()) continue;
        if (StartsWith(Lower(l), "tar.exe: ")) l = l.substr(9);
        else if (StartsWith(Lower(l), "tar: ")) l = l.substr(5);
        if (!msg.empty()) msg += "\n";
        msg += l;
        if (msg.size() > 1500) break;
    }
    return msg;
}

}  // namespace

// ------------------------------------------------------------------------------------------------ the game
bool IsGameDir(const fs::path& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    return fs::is_regular_file(dir / L"dirttown.exe", ec);
}

GameInstall FindGame() {
    GameInstall g;
    std::string own = RegGet("GameDir");
    if (!own.empty() && IsGameDir(P(own))) {
        g.dir = P(own);
        // <library>\steamapps\common\<folder>: read its manifest for the branch and build
        fs::path steamapps = g.dir.parent_path().parent_path();
        GameInstall m;
        fs::path mdir = ReadManifest(steamapps, m);
        if (!mdir.empty() && SamePath(mdir, g.dir)) { g.branch = m.branch; g.steamBuildId = m.steamBuildId; }
        return g;
    }
    for (auto& lib : SteamLibraries()) {
        GameInstall m;
        fs::path dir = ReadManifest(lib / "steamapps", m);
        if (!dir.empty() && IsGameDir(dir)) {
            std::error_code ec;
            fs::path real = fs::canonical(dir, ec);   // Steam keeps a lower-case SteamPath: get the real spelling
            m.dir = ec || real.empty() ? dir : real;
            return m;
        }
    }
    return g;
}

uint32_t FindGameProcess() {
    HandleCloser snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (snap.h == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe = {sizeof pe};
    for (BOOL ok = Process32FirstW(snap.h, &pe); ok; ok = Process32NextW(snap.h, &pe))
        if (_wcsicmp(pe.szExeFile, L"dirttown.exe") == 0) return pe.th32ProcessID;
    return 0;
}

void LaunchGame() {
    std::wstring url = L"steam://rungameid/" + std::to_wstring(kSteamAppId);
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool AskGameToClose(uint32_t pid) {
    if (!pid) return false;
    struct Ctx { DWORD pid; int posted; } ctx = {pid, 0};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto c = (Ctx*)lp;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p == c->pid && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) {
            if (PostMessageW(h, WM_CLOSE, 0, 0)) c->posted++;
        }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.posted > 0;
}

// ------------------------------------------------------------------------------------------------ archives
bool IsArchiveName(const std::string& fileName) {
    std::string n = Lower(fileName);
    for (const char* ext : {".zip", ".7z", ".rar", ".tar", ".tar.gz", ".tgz", ".tar.xz", ".tar.bz2"})
        if (EndsWith(n, ext)) return true;
    return false;
}

bool ExtractArchive(const fs::path& archive, const fs::path& destDir, std::string* error) {
    std::error_code ec;
    std::string name = U(archive.filename());
    if (!fs::is_regular_file(archive, ec)) { if (error) *error = "The archive " + name + " does not exist"; return false; }
    fs::create_directories(destDir, ec);
    if (!fs::is_directory(destDir, ec)) { if (error) *error = "Could not create the folder " + U(destDir); return false; }
    fs::path tar = SystemTar();
    if (!fs::exists(tar, ec)) { if (error) *error = "Windows' archive tool (System32\\tar.exe) is missing; it needs Windows 10 1803 or newer"; return false; }

    // List first: refuse archives with absolute paths or ".." (bsdtar would skip those entries; we refuse the whole archive).
    std::string out;
    DWORD code = 1;
    if (!RunHidden(tar, L"-tf " + Quote(archive), out, code, error)) return false;
    if (code != 0) {
        std::string m = CleanTarMessage(out);
        if (error) *error = "Could not open " + name + (m.empty() ? std::string(" (not an archive, or damaged)") : ": " + m);
        return false;
    }
    for (auto& line : Split(out, '\n'))
        if (UnsafeEntry(line)) {
            if (error) *error = "The archive " + name + " contains a file that would be written outside its folder (" + Trim(line) + "); it was not extracted";
            return false;
        }

    out.clear();
    code = 1;
    // no -P: bsdtar refuses absolute paths, ".." and writing through symlinks
    if (!RunHidden(tar, L"-xf " + Quote(archive) + L" -C " + Quote(destDir), out, code, error)) return false;
    if (code != 0) {
        std::string m = CleanTarMessage(out);
        if (error) *error = "Could not extract " + name + (m.empty() ? Fmt(" (tar exit code %lu)", code) : ": " + m);
        return false;
    }
    // Links in the extracted tree could point anywhere: mods do not need them, remove them.
    std::vector<fs::path> links;
    for (auto it = fs::recursive_directory_iterator(destDir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        DWORD attr = GetFileAttributesW(it->path().c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            links.push_back(it->path());
            if (it->is_directory(ec)) it.disable_recursion_pending();
        }
    }
    for (auto& l : links) {
        DWORD attr = GetFileAttributesW(l.c_str());
        if (attr & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(l.c_str());
        else DeleteFileW(l.c_str());
        Log("extract %s: removed link %s", name.c_str(), U(l).c_str());
    }
    return true;
}

// ------------------------------------------------------------------------------------------------ images
bool DecodeImage(const std::vector<uint8_t>& bytes, int maxW, int maxH, ImageRGBA& out) {
    out = ImageRGBA();
    if (bytes.empty() || bytes.size() > 0x7FFFFFFF) return false;
    HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(init);   // RPC_E_CHANGED_MODE: COM is already up (STA) on this thread, use it as it is
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) return false;
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> premul, conv;
        ComPtr<IWICBitmapScaler> scaler;
        UINT w = 0, h = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), (DWORD)bytes.size())) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0 &&
            w <= 32768 && h <= 32768) {
            double scale = 1.0;
            if (maxW > 0) scale = std::min(scale, (double)maxW / w);
            if (maxH > 0) scale = std::min(scale, (double)maxH / h);
            UINT tw = std::max<UINT>(1, (UINT)(w * scale + 0.5)), th = std::max<UINT>(1, (UINT)(h * scale + 0.5));
            if (maxW > 0) tw = std::min<UINT>(tw, (UINT)maxW);
            if (maxH > 0) th = std::min<UINT>(th, (UINT)maxH);
            IWICBitmapSource* src = frame;
            bool good = true;
            if (tw != w || th != h) {
                // scale premultiplied so transparent edges do not bleed colour
                good = SUCCEEDED(factory->CreateFormatConverter(&premul)) &&
                       SUCCEEDED(premul->Initialize(frame, GUID_WICPixelFormat32bppPRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                                    WICBitmapPaletteTypeCustom)) &&
                       SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
                       SUCCEEDED(scaler->Initialize(premul, tw, th, WICBitmapInterpolationModeFant));
                src = scaler;
            } else {
                tw = w;
                th = h;
            }
            if (good && SUCCEEDED(factory->CreateFormatConverter(&conv)) &&
                SUCCEEDED(conv->Initialize(src, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                           WICBitmapPaletteTypeCustom))) {
                out.w = (int)tw;
                out.h = (int)th;
                out.pixels.resize((size_t)tw * th * 4);
                ok = SUCCEEDED(conv->CopyPixels(nullptr, tw * 4, (UINT)out.pixels.size(), out.pixels.data()));
            }
        }
    }
    if (uninit) CoUninitialize();
    if (!ok) out = ImageRGBA();
    return ok;
}

// ------------------------------------------------------------------------------------------------ nxm handler
std::string NxmHandlerCommand() { return U(RegRead(HKEY_CURRENT_USER, kNxmCommandKey, nullptr)); }

bool NxmHandlerIsUs(const fs::path& exe) { return SamePath(CommandExe(NxmHandlerCommand()), exe); }

bool RegisterNxmHandler(const fs::path& exe, std::string* previous) {
    std::string prev = NxmHandlerCommand();
    // a command that already points at a Dirt Town Mod Manager is ours: nothing to give back later
    if (previous) *previous = PointsAtAManager(prev) ? std::string() : prev;
    std::wstring e = exe.wstring();
    bool ok = RegWrite(HKEY_CURRENT_USER, kNxmKey, nullptr, L"URL:NXM Protocol") &&
              RegWrite(HKEY_CURRENT_USER, kNxmKey, L"URL Protocol", L"") &&
              RegWrite(HKEY_CURRENT_USER, L"Software\\Classes\\nxm\\DefaultIcon", nullptr, L"\"" + e + L"\",0") &&
              RegWrite(HKEY_CURRENT_USER, kNxmCommandKey, nullptr, L"\"" + e + L"\" \"%1\"");
    NotifyAssoc();
    return ok;
}

bool RestoreNxmHandler(const std::string& previous) {
    std::string now = NxmHandlerCommand();
    bool ours = PointsAtAManager(now);
    if (!now.empty() && !ours) return true;   // another program took nxm:// over since: leave it to them
    bool ok = true;
    if (previous.empty()) {
        if (ours) {
            LONG r = RegDeleteTreeW(HKEY_CURRENT_USER, kNxmKey);
            ok = r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
        }
    } else {
        ok = RegWrite(HKEY_CURRENT_USER, kNxmKey, nullptr, L"URL:NXM Protocol") &&
             RegWrite(HKEY_CURRENT_USER, kNxmKey, L"URL Protocol", L"") &&
             RegWrite(HKEY_CURRENT_USER, kNxmCommandKey, nullptr, W(previous));
        fs::path exe = CommandExe(previous);
        if (!exe.empty()) RegWrite(HKEY_CURRENT_USER, L"Software\\Classes\\nxm\\DefaultIcon", nullptr, L"\"" + exe.wstring() + L"\",0");
    }
    NotifyAssoc();
    return ok;
}

// ------------------------------------------------------------------------------------------------ our registry key
std::string RegGet(const char* name) { return U(RegRead(HKEY_CURRENT_USER, kOurKey, W(name ? name : "").c_str())); }

bool RegSet(const char* name, const std::string& value) {
    return RegWrite(HKEY_CURRENT_USER, kOurKey, W(name ? name : "").c_str(), W(value));
}

fs::path DesktopAppPath() {
    std::string dir = RegGet("InstallDir");
    if (dir.empty()) return {};
    fs::path p = P(dir) / kExeName;
    std::error_code ec;
    return fs::is_regular_file(p, ec) ? p : fs::path();
}

// ------------------------------------------------------------------------------------------------ the pipe
namespace {

constexpr DWORD kPipeBuf = 64 * 1024;

struct PipeCtx {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE stop = nullptr;
    std::function<void(const std::string&)> onMessage;
};

// Wait for an overlapped operation; false when stopped, failed or timed out (the I/O is cancelled then).
bool WaitIo(HANDLE h, OVERLAPPED& ov, HANDLE stop, DWORD timeoutMs, DWORD& got, DWORD* err = nullptr) {
    HANDLE events[2] = {stop, ov.hEvent};
    DWORD w = WaitForMultipleObjects(stop ? 2 : 1, stop ? events : events + 1, FALSE, timeoutMs);
    if (w != (stop ? WAIT_OBJECT_0 + 1 : WAIT_OBJECT_0)) {
        CancelIoEx(h, &ov);
        GetOverlappedResult(h, &ov, &got, TRUE);
        if (err) *err = ERROR_OPERATION_ABORTED;
        return false;
    }
    if (!GetOverlappedResult(h, &ov, &got, FALSE)) { if (err) *err = GetLastError(); return false; }
    if (err) *err = 0;
    return true;
}

// Start an overlapped read/write and wait for it.
bool PipeIo(bool write, HANDLE h, void* buf, DWORD len, HANDLE stop, DWORD timeoutMs, DWORD& got, DWORD* err = nullptr) {
    OVERLAPPED ov = {};
    HandleCloser ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    ov.hEvent = ev.h;
    got = 0;
    BOOL ok = write ? WriteFile(h, buf, len, nullptr, &ov) : ReadFile(h, buf, len, nullptr, &ov);
    if (!ok) {
        DWORD e = GetLastError();
        if (e == ERROR_MORE_DATA) {   // a message bigger than buf: this part was read
            GetOverlappedResult(h, &ov, &got, FALSE);
            if (err) *err = e;
            return false;
        }
        if (e != ERROR_IO_PENDING) { if (err) *err = e; return false; }
    }
    return WaitIo(h, ov, stop, timeoutMs, got, err);
}

DWORD WINAPI PipeThread(void* arg) {
    std::unique_ptr<PipeCtx> ctx((PipeCtx*)arg);
    HANDLE pipe = ctx->pipe;
    std::vector<char> buf(kPipeBuf);
    while (WaitForSingleObject(ctx->stop, 0) != WAIT_OBJECT_0) {
        OVERLAPPED ov = {};
        HandleCloser ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        ov.hEvent = ev.h;
        bool connected = false;
        if (ConnectNamedPipe(pipe, &ov)) connected = true;
        else {
            DWORD e = GetLastError();
            if (e == ERROR_PIPE_CONNECTED) connected = true;
            else if (e == ERROR_IO_PENDING) {
                DWORD got = 0;
                connected = WaitIo(pipe, ov, ctx->stop, INFINITE, got);
            } else if (e == ERROR_NO_DATA) {   // the client already left
                DisconnectNamedPipe(pipe);
                continue;
            }
        }
        if (WaitForSingleObject(ctx->stop, 0) == WAIT_OBJECT_0) { if (connected) DisconnectNamedPipe(pipe); break; }
        if (!connected) { DisconnectNamedPipe(pipe); Sleep(50); continue; }

        // one message (a line, up to 64 KB; the rest of a bigger one is dropped)
        std::string line;
        for (;;) {
            DWORD got = 0, err = 0;
            bool ok = PipeIo(false, pipe, buf.data(), (DWORD)buf.size(), ctx->stop, 5000, got, &err);
            if (line.size() < kPipeBuf) line.append(buf.data(), std::min<size_t>(got, kPipeBuf - line.size()));
            if (ok || err != ERROR_MORE_DATA) break;
        }
        size_t nl = line.find_first_of("\r\n");
        if (nl != std::string::npos) line.resize(nl);
        DWORD wrote = 0;
        char reply[] = "ok";
        PipeIo(true, pipe, reply, 2, ctx->stop, 2000, wrote);
        // let the client read the reply and hang up before we disconnect (that would discard it)
        DWORD got = 0;
        char drain[16];
        PipeIo(false, pipe, drain, sizeof drain, ctx->stop, 1000, got);
        DisconnectNamedPipe(pipe);
        line = Trim(line);
        if (!line.empty() && ctx->onMessage) {
            try { ctx->onMessage(line); } catch (...) { Log("pipe: a message handler threw"); }
        }
    }
    CloseHandle(pipe);
    CloseHandle(ctx->stop);
    return 0;
}

}  // namespace

// FOREMAN_TEST_PIPE: tests run their own Foreman beside the player's open one
static std::wstring PipeName() {
    wchar_t buf[128];
    DWORD n = GetEnvironmentVariableW(L"FOREMAN_TEST_PIPE", buf, 128);
    if (n && n < 128) return L"\\\\.\\pipe\\" + std::wstring(buf, n);
    return W(kPipeName);
}

bool PipeServer::Start(std::function<void(const std::string&)> onMessage) {
    if (thread_) return true;
    std::wstring name = PipeName();
    HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                   PIPE_UNLIMITED_INSTANCES, 4096, kPipeBuf, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return false;   // ERROR_ACCESS_DENIED: another manager listens
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop) { CloseHandle(pipe); return false; }
    HANDLE threadStop = nullptr;   // the thread's own handle, so Stop() can close ours even when called from onMessage
    if (!DuplicateHandle(GetCurrentProcess(), stop, GetCurrentProcess(), &threadStop, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        CloseHandle(pipe); CloseHandle(stop); return false;
    }
    auto ctx = new PipeCtx{pipe, threadStop, std::move(onMessage)};
    HANDLE th = CreateThread(nullptr, 0, PipeThread, ctx, 0, nullptr);
    if (!th) { delete ctx; CloseHandle(pipe); CloseHandle(stop); CloseHandle(threadStop); return false; }
    thread_ = th;
    stop_ = stop;
    return true;
}

void PipeServer::Stop() {
    if (!thread_) return;
    SetEvent((HANDLE)stop_);
    if (GetThreadId((HANDLE)thread_) != GetCurrentThreadId()) WaitForSingleObject((HANDLE)thread_, INFINITE);
    // (Stop from inside onMessage: the thread ends by itself after the handler returns)
    CloseHandle((HANDLE)thread_);
    thread_ = nullptr;
    CloseHandle((HANDLE)stop_);   // the thread has its own handle to the event
    stop_ = nullptr;
}

bool PipeSend(const std::string& line, int timeoutMs) {
    std::wstring name = PipeName();
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)std::max(1, timeoutMs);
    HANDLE h = INVALID_HANDLE_VALUE;
    for (;;) {
        h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        DWORD e = GetLastError();
        ULONGLONG now = GetTickCount64();
        if (e != ERROR_PIPE_BUSY || now >= deadline) return false;   // ERROR_FILE_NOT_FOUND: nobody listens
        if (!WaitNamedPipeW(name.c_str(), (DWORD)(deadline - now))) return false;
    }
    HandleCloser hc(h);
    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(h, &mode, nullptr, nullptr);
    std::string msg = line;
    if (msg.size() > kPipeBuf - 1) msg.resize(kPipeBuf - 1);
    msg += "\n";
    DWORD n = 0;
    DWORD left = (DWORD)std::max<LONGLONG>(1, (LONGLONG)(deadline - std::min(deadline, GetTickCount64())));
    if (!PipeIo(true, h, msg.data(), (DWORD)msg.size(), nullptr, std::max<DWORD>(left, 500), n) || n != msg.size()) return false;
    char reply[64] = {};
    DWORD got = 0, err = 0;
    left = (DWORD)std::max<LONGLONG>(1, (LONGLONG)(deadline - std::min(deadline, GetTickCount64())));
    if (!PipeIo(false, h, reply, sizeof reply - 1, nullptr, std::max<DWORD>(left, 500), got, &err) && err != ERROR_MORE_DATA) return false;
    return got >= 2 && reply[0] == 'o' && reply[1] == 'k';
}

// ------------------------------------------------------------------------------------------------ the applier
bool StartApplier(uint32_t gamePid, bool relaunch) {
    fs::path exe = DesktopAppPath();
    std::error_code ec;
    if (exe.empty()) {
        fs::path here = ModulePath((void*)&StartApplier).parent_path() / kExeName;
        if (fs::is_regular_file(here, ec)) exe = here;
    }
    if (exe.empty()) return false;
    std::wstring cmd = Quote(exe) + L" --apply " + std::to_wstring(gamePid) + (relaunch ? L" --relaunch" : L"");
    std::wstring dir = exe.parent_path().wstring();
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    // break away from the game's job (if it has one that allows it) so the applier outlives the game
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_BREAKAWAY_FROM_JOB,
                             nullptr, dir.c_str(), &si, &pi);
    if (!ok) {
        std::wstring cmd2 = cmd;
        ok = CreateProcessW(exe.c_str(), cmd2.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, dir.c_str(), &si, &pi);
    }
    if (!ok) { Log("StartApplier: could not start %s (error %lu)", U(exe).c_str(), GetLastError()); return false; }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace dtmm

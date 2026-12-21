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

void QuitGame() {
    // the game's own top-level windows get WM_CLOSE, as if the player closed the window
    DWORD pid = GetCurrentProcessId();
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p == (DWORD)lp && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) PostMessageW(h, WM_CLOSE, 0, 0);
        return TRUE;
    }, (LPARAM)pid);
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

// ------------------------------------------------------------------------------------------------ the old desktop app
// Foreman 2.x came with an installer, a desktop app (DirtTownModManager.exe), the nxm:// link handler, a daily
// "Foreman Update" task and Start menu shortcuts. Foreman 3 is only the mod in the game folder: this takes the rest
// away once, without touching the game folder (the old uninstaller would remove mods\mod_manager, so it must not run).
namespace {

std::wstring OurReg(const wchar_t* name) { return RegRead(HKEY_CURRENT_USER, kOurKey, name); }

bool DesktopAppRunning(const fs::path& dir) {
    HandleCloser snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (snap.h == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {sizeof pe};
    for (BOOL ok = Process32FirstW(snap.h, &pe); ok; ok = Process32NextW(snap.h, &pe)) {
        if (_wcsicmp(pe.szExeFile, kExeName) != 0) continue;
        HandleCloser h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID));
        wchar_t path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        if (!h.h || !QueryFullProcessImageNameW(h.h, 0, path, &n)) return true;   // can't tell: assume it is ours
        if (dir.empty() || SamePath(fs::path(path).parent_path(), dir)) return true;
    }
    return false;
}

fs::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

}  // namespace

bool DesktopAppLeftovers() {
    std::error_code ec;
    if (!OurReg(L"InstallDir").empty()) return true;
    if (PointsAtAManager(U(RegRead(HKEY_CURRENT_USER, kNxmCommandKey, nullptr)))) return true;
    fs::path def = KnownFolder(FOLDERID_LocalAppData) / L"Programs" / L"Dirt Town Mod Manager";
    return fs::exists(def / kExeName, ec);
}

int RetireDesktopApp(std::vector<std::string>* log) {
    auto say = [&](const std::string& s) { if (log) log->push_back(s); Log("retire desktop app: %s", s.c_str()); };
    int left = 0;
    std::error_code ec;
    fs::path app = P(U(OurReg(L"InstallDir")));
    if (app.empty()) app = KnownFolder(FOLDERID_LocalAppData) / L"Programs" / L"Dirt Town Mod Manager";

    // nxm:// links: back to the program that had them before Foreman (or nobody)
    std::string nxm = U(RegRead(HKEY_CURRENT_USER, kNxmCommandKey, nullptr));
    if (PointsAtAManager(nxm)) {
        std::string prev = U(OurReg(L"PrevNxm"));
        bool ok;
        if (prev.empty()) {
            LONG r = RegDeleteTreeW(HKEY_CURRENT_USER, kNxmKey);
            ok = r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
        } else {
            ok = RegWrite(HKEY_CURRENT_USER, kNxmCommandKey, nullptr, W(prev));
            fs::path exe = CommandExe(prev);
            if (ok && !exe.empty()) RegWrite(HKEY_CURRENT_USER, L"Software\\Classes\\nxm\\DefaultIcon", nullptr, L"\"" + exe.wstring() + L"\",0");
        }
        NotifyAssoc();
        say(ok ? (prev.empty() ? "removed the nxm:// link handler" : "gave nxm:// links back to " + prev) : "could not change the nxm:// link handler");
        if (!ok) left++;
    }

    // the daily "Foreman Update" task
    {
        wchar_t sys[MAX_PATH];
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (n && n < MAX_PATH) {
            std::string out;
            DWORD code = 1;
            if (RunHidden(fs::path(sys) / L"schtasks.exe", L"/Delete /TN \"Foreman Update\" /F", out, code, nullptr) && code == 0)
                say("removed the daily \"Foreman Update\" task");
        }
    }

    // shortcuts (current and older names)
    for (const wchar_t* name : {L"Foreman - Dirt Town Mod Manager.lnk", L"Dirt Town Mod Manager.lnk"})
        for (const fs::path& dir : {KnownFolder(FOLDERID_Programs), KnownFolder(FOLDERID_Desktop)})
            if (!dir.empty() && fs::remove(dir / name, ec)) say("removed the shortcut " + U(dir / name));

    // the app's folder (only when it looks like ours) and its Apps & features entry
    bool appGone = true;
    if (fs::exists(app / kExeName, ec)) {
        if (DesktopAppRunning(app)) { say("the desktop app is open: it is removed at a later game start"); appGone = false; left++; }
        else {
            for (auto& e : fs::directory_iterator(app, ec)) {
                std::string n = Lower(U(e.path().filename()));
                bool ours = n == "dirttownmodmanager.exe" || n == "finepoint_logo.png" || n == "readme.txt" || n == "license.txt" ||
                            StartsWith(n, "uninstall ") || EndsWith(n, ".log") || EndsWith(n, ".pdb");
                if (ours) { std::error_code e2; fs::remove(e.path(), e2); }
            }
            std::error_code e2;
            fs::remove(app, e2);   // only when empty: anything else the player put there stays
            appGone = !fs::exists(app / kExeName, e2);
            say(appGone ? "removed the desktop app from " + U(app) : "could not remove " + U(app / kExeName));
            if (!appGone) left++;
        }
    }
    if (appGone) {
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DirtTownModManager");
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DirtTownModManager");
        if (left == 0) {
            RegDeleteTreeW(HKEY_CURRENT_USER, kOurKey);
            RegDeleteKeyW(HKEY_CURRENT_USER, kOurKey);
        }
    }
    return left;
}

}  // namespace dtmm

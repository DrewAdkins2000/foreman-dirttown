#include "util.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "i18n.h"
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <random>
#include <sstream>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "ole32.lib")

namespace dtmm {

// ------------------------------------------------------------------------------------------------ text
std::wstring W(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::string U(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::string U(const fs::path& p) { return U(p.wstring()); }
fs::path P(const std::string& utf8) { return fs::path(W(utf8)); }

std::string Lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}
bool StartsWith(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool EndsWith(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
bool IContains(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    return Lower(hay).find(Lower(needle)) != std::string::npos;
}
std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    for (;;) {
        size_t b = s.find(sep, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}
std::string Replace(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) { s.replace(pos, from.size(), to); pos += to.size(); }
    return s;
}
std::string Fmt(const char* fmt, ...) {
    char buf[2048];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < (int)sizeof buf) return std::string(buf, n < 0 ? 0 : n);
    std::string big(n + 1, '\0');
    va_start(ap, fmt); vsnprintf(big.data(), big.size(), fmt, ap); va_end(ap);
    big.resize(n);
    return big;
}
std::string FormatSize(uint64_t b) {
    if (b < 1024) return Fmt("%llu B", (unsigned long long)b);
    if (b < 1024ull * 1024) return Fmt("%.1f KB", b / 1024.0);
    if (b < 1024ull * 1024 * 1024) return Fmt("%.1f MB", b / (1024.0 * 1024.0));
    return Fmt("%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
}
std::string FormatCount(int64_t n) {
    if (n < 1000) return Fmt("%lld", (long long)n);
    if (n < 1000000) return Fmt("%.1fk", n / 1000.0);
    return Fmt("%.1fM", n / 1000000.0);
}
int64_t NowUnix() { return (int64_t)time(nullptr); }
std::string FormatAgo(int64_t t) {
    if (t <= 0) return "-";
    int64_t d = NowUnix() - t;
    if (d < 0) d = 0;
    if (d < 60) return TR("just now");
    if (d < 3600) return Fmt(TR("%lld min ago"), (long long)(d / 60));
    if (d < 86400) return Fmt(TR("%lld h ago"), (long long)(d / 3600));
    if (d < 86400 * 2) return TR("yesterday");
    if (d < 86400 * 30) return Fmt(TRN("%lld day ago", "%lld days ago", d / 86400), (long long)(d / 86400));
    return FormatDate(t);
}
std::string FormatDate(int64_t t) {
    if (t <= 0) return "-";
    time_t tt = (time_t)t; struct tm tmv; localtime_s(&tmv, &tt);
    char b[32]; strftime(b, sizeof b, "%Y-%m-%d", &tmv);
    return b;
}
int64_t ParseIsoTime(const std::string& iso) {
    int Y, M, D, h = 0, m = 0, s = 0;
    if (sscanf_s(iso.c_str(), "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &s) < 3) return 0;
    struct tm tmv = {};
    tmv.tm_year = Y - 1900; tmv.tm_mon = M - 1; tmv.tm_mday = D; tmv.tm_hour = h; tmv.tm_min = m; tmv.tm_sec = s;
    return (int64_t)_mkgmtime(&tmv);
}

// UTF-8 text that was decoded as Windows-1252 and encoded to UTF-8 again: map each code point back to its cp1252 byte
// and, when the bytes form valid UTF-8 with at least one multi-byte sequence, use them. Text that is fine stays as is.
std::string FixMojibake(const std::string& s) {
    if (s.find("\xC3") == std::string::npos && s.find("\xC2") == std::string::npos && s.find("\xC5") == std::string::npos &&
        s.find("\xE2\x80") == std::string::npos && s.find("\xC6") == std::string::npos)
        return s;
    std::wstring w = W(s);
    static const wchar_t* k80 = L"€\x81‚ƒ„…†‡ˆ‰Š‹Œ\x8DŽ\x8F"
                                L"\x90‘’“”•–—˜™š›œ\x9DžŸ";
    std::string out;
    out.reserve(s.size());
    std::string run;   // bytes of a candidate cp1252 run
    auto flush = [&](bool tryFix) {
        if (run.empty()) return;
        bool fixed = false;
        if (tryFix) {
            // valid UTF-8 with a multi-byte sequence?
            int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, run.data(), (int)run.size(), nullptr, 0);
            bool multi = false;
            for (unsigned char c : run) if (c >= 0x80) { multi = true; break; }
            if (n > 0 && multi) { out += run; fixed = true; }
        }
        if (!fixed) {
            // put the run back as the original code points
            std::wstring back;
            for (unsigned char c : run) {
                if (c >= 0x80 && c < 0xA0) back += k80[c - 0x80];
                else back += (wchar_t)c;
            }
            out += U(back);
        }
        run.clear();
    };
    for (wchar_t c : w) {
        int b = -1;
        if (c < 0x80) b = c;
        else if (c >= 0xA0 && c <= 0xFF) b = c;
        else for (int i = 0; i < 32; i++) if (k80[i] == c) { b = 0x80 + i; break; }
        if (b < 0) { flush(true); out += U(std::wstring(1, c)); continue; }
        if (b < 0x80) {   // ASCII ends a run (ASCII is the same both ways)
            flush(true);
            out += (char)b;
            continue;
        }
        run += (char)b;
    }
    flush(true);
    return out;
}

std::string SanitizeFolderName(const std::string& name) {
    std::string out;
    for (unsigned char c : name) {
        if (c < 32 || strchr("<>:\"/\\|?*", c)) out += '_';
        else out += (char)c;
    }
    out = Trim(out);
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && (out[0] == '_' || out[0] == '.')) out.erase(0, 1);   // those prefixes park a mod
    if (out.empty()) out = "mod";
    if (out.size() > 80) out.resize(80);
    return out;
}

int CompareVersions(const std::string& a, const std::string& b) {
    // compare dot/dash separated parts: numbers numerically, others as text ("1.0a" > "1.0")
    auto parts = [](const std::string& v) {
        std::vector<std::string> p; std::string cur;
        for (char c : v) {
            if (c == '.' || c == '-' || c == '_' || c == ' ' || c == '+') { if (!cur.empty()) p.push_back(cur); cur.clear(); }
            else if (!cur.empty() && (isdigit((unsigned char)c) != 0) != (isdigit((unsigned char)cur.back()) != 0)) { p.push_back(cur); cur = c; }
            else cur += c;
        }
        if (!cur.empty()) p.push_back(cur);
        return p;
    };
    std::string va = Lower(Trim(a)), vb = Lower(Trim(b));
    if (!va.empty() && va[0] == 'v') va.erase(0, 1);
    if (!vb.empty() && vb[0] == 'v') vb.erase(0, 1);
    auto pa = parts(va), pb = parts(vb);
    size_t n = std::max(pa.size(), pb.size());
    for (size_t i = 0; i < n; i++) {
        std::string x = i < pa.size() ? pa[i] : "0", y = i < pb.size() ? pb[i] : "0";
        bool nx = !x.empty() && isdigit((unsigned char)x[0]), ny = !y.empty() && isdigit((unsigned char)y[0]);
        if (nx && ny) {
            unsigned long long ix = strtoull(x.c_str(), nullptr, 10), iy = strtoull(y.c_str(), nullptr, 10);
            if (ix != iy) return ix < iy ? -1 : 1;
        } else if (nx != ny) {
            return nx ? 1 : -1;                      // "1.0" > "1.0beta"... a number beats a word
        } else if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return 0;
}

std::string RandomId() {
    std::random_device rd;
    std::string s;
    for (int i = 0; i < 32; i++) s += "0123456789abcdef"[rd() & 15];
    return s;
}

// ------------------------------------------------------------------------------------------------ files
bool ReadFileText(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss; ss << f.rdbuf();
    out = ss.str();
    if (out.size() >= 3 && (unsigned char)out[0] == 0xEF && (unsigned char)out[1] == 0xBB && (unsigned char)out[2] == 0xBF) out.erase(0, 3);
    return true;
}
bool ReadFileBytes(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    auto n = (size_t)f.tellg();
    f.seekg(0);
    out.resize(n);
    if (n) f.read((char*)out.data(), n);
    return true;
}
bool WriteFileAtomic(const fs::path& p, const std::string& data) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p; tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), data.size());
        if (!f) return false;
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}
uint64_t DirectorySize(const fs::path& p, int* fileCount) {
    uint64_t total = 0; int n = 0;
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) { if (fileCount) *fileCount = 1; return fs::file_size(p, ec); }
    for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec)) { total += it->file_size(ec); n++; }
    }
    if (fileCount) *fileCount = n;
    return total;
}
bool IsLockedError(unsigned long e) {
    return e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_USER_MAPPED_FILE;
}
static std::string WinErr(DWORD e) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0,
                   (LPWSTR)&msg, 0, nullptr);
    std::string s = msg ? Trim(U(std::wstring(msg))) : Fmt("error %lu", e);
    if (msg) LocalFree(msg);
    return s;
}
bool MoveReplace(const fs::path& from, const fs::path& to, std::string* err) {
    std::error_code ec;
    if (fs::exists(to, ec)) {
        if (!RemoveTree(to, err)) return false;
    }
    fs::create_directories(to.parent_path(), ec);
    bool dir = fs::is_directory(from, ec);
    DWORD e = 0;
    // Antivirus (Windows Defender) reads files just unpacked from a download, and a folder with a file open cannot be
    // moved: "Access is denied" or "in use" for a moment. Try again for a few seconds, then copy instead of moving.
    for (int attempt = 0; attempt < 12; attempt++) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) return true;
        e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION && e != ERROR_LOCK_VIOLATION) break;
        Sleep(attempt < 4 ? 250 : 500);
    }
    if (dir || e == ERROR_NOT_SAME_DEVICE) {
        std::string copyErr;
        if (CopyTree(from, to, &copyErr)) { RemoveTree(from, nullptr); return true; }
        RemoveTree(to, nullptr);   // no half-copied mod left behind
        if (err) *err = copyErr.empty() ? WinErr(e) : copyErr;
        SetLastError(e ? e : ERROR_ACCESS_DENIED);
        return false;
    }
    if (err) *err = WinErr(e);
    SetLastError(e);
    return false;
}
bool CopyTree(const fs::path& from, const fs::path& to, std::string* err) {
    std::error_code ec;
    if (fs::is_directory(from, ec)) {
        fs::create_directories(to, ec);
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    } else {
        fs::create_directories(to.parent_path(), ec);
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) { if (err) *err = ec.message(); return false; }
    return true;
}
bool RemoveTree(const fs::path& p, std::string* err) {
    std::error_code ec;
    if (!fs::exists(p, ec)) return true;
    // clear read-only flags first (some zips carry them)
    if (fs::is_directory(p, ec)) {
        for (auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            SetFileAttributesW(it->path().c_str(), FILE_ATTRIBUTE_NORMAL);
    }
    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
    fs::remove_all(p, ec);
    if (ec) { if (err) *err = ec.message(); SetLastError((DWORD)ec.value()); return false; }
    return true;
}
bool RecycleTree(const fs::path& p) {
    std::wstring from = p.wstring();
    from.push_back(L'\0'); from.push_back(L'\0');
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        std::error_code ec;
        if (!fs::exists(p, ec)) return true;
    }
    return RemoveTree(p, nullptr);
}
fs::path AppDataDir() {
    // Foreman lives in the game folder like any mod: its settings, log, downloads and caches sit in <game>\mods\.manager
    fs::path dir = ExePath().parent_path() / L"mods" / L".manager";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}
fs::path OldAppDataDir() {
    wchar_t* base = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) dir = fs::path(base) / L"DirtTownModManager";
    if (base) CoTaskMemFree(base);
    return dir;
}
fs::path ExePath() {
    wchar_t b[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 2);
    return fs::path(std::wstring(b, n));
}
fs::path ModulePath(void* addr) {
    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &h);
    wchar_t b[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(h, b, MAX_PATH * 2);
    return fs::path(std::wstring(b, n));
}
static std::string VersionValue(const fs::path& p, const wchar_t* key) {
    DWORD dummy = 0, n = GetFileVersionInfoSizeW(p.c_str(), &dummy);
    if (!n) return {};
    std::vector<uint8_t> buf(n);
    if (!GetFileVersionInfoW(p.c_str(), 0, n, buf.data())) return {};
    struct LangCp { WORD lang, cp; }* tr = nullptr; UINT trn = 0;
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &trn) && trn >= sizeof(LangCp)) {
        wchar_t q[128];
        swprintf_s(q, L"\\StringFileInfo\\%04x%04x\\%s", tr[0].lang, tr[0].cp, key);
        wchar_t* v = nullptr; UINT vn = 0;
        if (VerQueryValueW(buf.data(), q, (void**)&v, &vn) && vn) return Trim(U(std::wstring(v)));
    }
    if (!wcscmp(key, L"FileVersion")) {
        VS_FIXEDFILEINFO* fi = nullptr; UINT fn = 0;
        if (VerQueryValueW(buf.data(), L"\\", (void**)&fi, &fn) && fi)
            return Fmt("%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS));
    }
    return {};
}
std::string FileVersionString(const fs::path& p) {
    std::string v = VersionValue(p, L"ProductVersion");
    if (v.empty()) v = VersionValue(p, L"FileVersion");
    // "2, 3, 1, 0" -> "2.3.1"
    v = Replace(v, ", ", ".");
    while (EndsWith(v, ".0") && std::count(v.begin(), v.end(), '.') > 2) v.resize(v.size() - 2);
    return v;
}
std::string FileProductName(const fs::path& p) { return VersionValue(p, L"ProductName"); }

// ------------------------------------------------------------------------------------------------ shell
void OpenUrl(const std::string& url) {
    if (!(StartsWith(url, "https://") || StartsWith(url, "http://") || StartsWith(url, "steam://"))) return;
    ShellExecuteW(nullptr, L"open", W(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
void OpenFolder(const fs::path& p, bool select) {
    if (select) {
        std::wstring args = L"/select,\"" + p.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}
void OpenFile(const fs::path& p) { ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
bool SetClipboardText(const std::string& text) {
    std::wstring w = W(text);
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (h) {
        memcpy(GlobalLock(h), w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        SetClipboardData(CF_UNICODETEXT, h);
    }
    CloseClipboard();
    return h != nullptr;
}

// ------------------------------------------------------------------------------------------------ secrets, hashes
std::string Base64Encode(const uint8_t* data, size_t n) {
    DWORD len = 0;
    CryptBinaryToStringA(data, (DWORD)n, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &len);
    std::string s(len, '\0');
    CryptBinaryToStringA(data, (DWORD)n, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, s.data(), &len);
    s.resize(len);
    return s;
}
std::vector<uint8_t> Base64Decode(const std::string& s) {
    DWORD len = 0;
    if (!CryptStringToBinaryA(s.c_str(), (DWORD)s.size(), CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr)) return {};
    std::vector<uint8_t> out(len);
    CryptStringToBinaryA(s.c_str(), (DWORD)s.size(), CRYPT_STRING_BASE64, out.data(), &len, nullptr, nullptr);
    out.resize(len);
    return out;
}
std::string ProtectString(const std::string& plain) {
    if (plain.empty()) return {};
    DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()}, out{};
    if (!CryptProtectData(&in, L"DirtTownModManager", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::string s = Base64Encode(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
}
std::string UnprotectString(const std::string& b64) {
    if (b64.empty()) return {};
    auto bytes = Base64Decode(b64);
    DATA_BLOB in{(DWORD)bytes.size(), bytes.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::string s((char*)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
}
static std::string HashHex(LPCWSTR alg, const std::function<bool(BCRYPT_HASH_HANDLE)>& feed) {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    std::string out;
    if (BCryptOpenAlgorithmProvider(&a, alg, nullptr, 0) != 0) return out;
    DWORD hl = 0, cb = 0;
    BCryptGetProperty(a, BCRYPT_HASH_LENGTH, (PUCHAR)&hl, sizeof hl, &cb, 0);
    if (BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) == 0) {
        if (feed(h)) {
            std::vector<UCHAR> d(hl);
            if (BCryptFinishHash(h, d.data(), hl, 0) == 0)
                for (UCHAR c : d) out += Fmt("%02x", c);
        }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(a, 0);
    return out;
}
std::string Md5Hex(const fs::path& file) {
    return HashHex(BCRYPT_MD5_ALGORITHM, [&](BCRYPT_HASH_HANDLE h) {
        std::ifstream f(file, std::ios::binary);
        if (!f) return false;
        std::vector<char> buf(1 << 20);
        while (f) {
            f.read(buf.data(), buf.size());
            auto n = f.gcount();
            if (n > 0) BCryptHashData(h, (PUCHAR)buf.data(), (ULONG)n, 0);
        }
        return true;
    });
}
std::string Sha1Hex(const std::string& data) {
    return HashHex(BCRYPT_SHA1_ALGORITHM, [&](BCRYPT_HASH_HANDLE h) {
        BCryptHashData(h, (PUCHAR)data.data(), (ULONG)data.size(), 0);
        return true;
    });
}

std::string Sha256FileHex(const fs::path& file) {
    FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return "";
    std::string r = HashHex(BCRYPT_SHA256_ALGORITHM, [&](BCRYPT_HASH_HANDLE h) {
        std::vector<unsigned char> buf(1 << 16);
        size_t n;
        while ((n = fread(buf.data(), 1, buf.size(), f)) > 0) BCryptHashData(h, buf.data(), (ULONG)n, 0);
        return true;
    });
    fclose(f);
    return r;
}

bool ArchiveLooksComplete(const fs::path& file) {
    FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END);
    int64_t size = _ftelli64(f);
    auto readAt = [&](int64_t at, size_t n) {
        std::string b(n, '\0');
        _fseeki64(f, at, SEEK_SET);
        b.resize(fread(b.data(), 1, n, f));
        return b;
    };
    bool ok = true;
    std::string head = readAt(0, 32);
    if (size <= 0) ok = false;
    else if (head.compare(0, 2, "PK") == 0) {
        // zip: the end-of-central-directory record (PK 5 6) in the last 64 KB, its directory inside the file
        int64_t from = std::max<int64_t>(0, size - 65557);
        std::string tail = readAt(from, (size_t)(size - from));
        size_t at = tail.rfind(std::string("PK\x05\x06", 4));
        ok = at != std::string::npos && at + 22 <= tail.size();
        if (ok) {
            uint32_t cdSize = *(const uint32_t*)(tail.data() + at + 12), cdOff = *(const uint32_t*)(tail.data() + at + 16);
            ok = cdOff == 0xFFFFFFFF || (int64_t)cdOff + cdSize <= from + (int64_t)at;   // zip64 (0xFFFFFFFF): trust the record
        }
    } else if (head.size() >= 32 && head.compare(0, 6, std::string("7z\xBC\xAF\x27\x1C", 6)) == 0) {
        // 7z: the start header points at the end header; both are written last
        uint64_t off = *(const uint64_t*)(head.data() + 12), n = *(const uint64_t*)(head.data() + 20);
        ok = (off || n) && 32 + off + n <= (uint64_t)size;
    } else if (head.compare(0, 6, "Rar!\x1A\x07") == 0) {
        // rar 5 / rar 4: the end-of-archive block is the file's last bytes
        std::string tail = readAt(std::max<int64_t>(0, size - 32), 32);
        bool rar5 = head.size() > 6 && head[6] == '\x01';
        ok = rar5 ? tail.find(std::string("\x1D\x77\x56\x51\x03\x05\x04\x00", 8)) != std::string::npos
                  : tail.find(std::string("\xC4\x3D\x7B\x00\x40\x07\x00", 7)) != std::string::npos;
    }
    fclose(f);
    return ok;
}

// ------------------------------------------------------------------------------------------------ log
static std::mutex g_logMu;
static std::deque<std::string> g_recent;
static fs::path g_logPath;
static std::string g_who = "manager";

void LogInit(const char* who) {
    std::lock_guard<std::mutex> lk(g_logMu);
    g_who = who;
    g_logPath = AppDataDir() / L"manager.log";
    std::error_code ec;
    if (fs::exists(g_logPath, ec) && fs::file_size(g_logPath, ec) > 2 * 1024 * 1024) {
        fs::path old = g_logPath; old += L".old";
        MoveFileExW(g_logPath.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}
void Log(const char* fmt, ...) {
    char buf[2048];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    std::string line = Fmt("%04d-%02d-%02d %02d:%02d:%02d [%s] %s", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                           st.wSecond, g_who.c_str(), buf);
    std::lock_guard<std::mutex> lk(g_logMu);
    g_recent.push_back(line);
    while (g_recent.size() > 400) g_recent.pop_front();
    if (!g_logPath.empty()) {
        FILE* f = _wfsopen(g_logPath.c_str(), L"ab", _SH_DENYNO);
        if (f) { fputs(line.c_str(), f); fputs("\r\n", f); fclose(f); }
    }
}
std::vector<std::string> RecentLogLines(size_t n) {
    std::lock_guard<std::mutex> lk(g_logMu);
    std::vector<std::string> out;
    size_t start = g_recent.size() > n ? g_recent.size() - n : 0;
    for (size_t i = start; i < g_recent.size(); i++) out.push_back(g_recent[i]);
    return out;
}

}  // namespace dtmm

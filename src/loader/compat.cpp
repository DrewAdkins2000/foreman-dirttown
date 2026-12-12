// Keeping Foreman working when Dirt Town updates, without a Foreman update.
//
//  1. Each hook finds its place in the game by itself, in more than one way (exact pattern, then the function's
//     shape and how the game uses it). Nothing is tied to one game build.
//  2. What the game says about itself is read from the game: its build id, its Dear ImGui version, the mod format it
//     reads ("..., this game reads 2").
//  3. When a hook still cannot be found on a new build, Foreman asks finepointinteractive.com for that build's
//     fix-up file, projects/dirttown/foreman/compat/<build id>.json, and keeps a copy in mods\.foreman\compat. The
//     file holds addresses (offsets in dirttown.exe), byte patterns and numbers only, never code, and every value is
//     checked against the game before it is used (a function start in the game's own tables, a call to the expected
//     place). Nothing is asked of the site while the game's own discovery works.
//  4. mods\.foreman\health.json says what was found and how; the manager sends it with its usage check-in (when
//     usage statistics are on) so a game update that breaks something shows on the Foreman panel.
#include "fm_internal.h"

#include "../core/json.h"
#include "../core/util.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <mutex>

#pragma comment(lib, "winhttp.lib")

namespace fm {

namespace {

std::mutex g_mu;
Health g_health;
bool g_compatTried = false;
dtmm::Json g_compat;          // this build's fix-up file (null: none)

// ---------------------------------------------------------------- the game image
struct Range { uint8_t* p; size_t n; };
std::vector<Range> CodeRanges() {
    std::vector<Range> out;
    uint8_t* base = S().base;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
        if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) out.push_back({base + sec->VirtualAddress, sec->Misc.VirtualSize});
    return out;
}
std::vector<Range> DataRanges() {
    std::vector<Range> out;
    uint8_t* base = S().base;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) out.push_back({base + sec->VirtualAddress, sec->Misc.VirtualSize});
    return out;
}

// the game's function table (.pdata): every function's start
std::vector<uint32_t> FunctionStarts() {
    std::vector<uint32_t> out;
    uint8_t* base = S().base;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (!dir.VirtualAddress || !dir.Size) return out;
    auto rf = (RUNTIME_FUNCTION*)(base + dir.VirtualAddress);
    size_t n = dir.Size / sizeof(RUNTIME_FUNCTION);
    out.reserve(n);
    for (size_t i = 0; i < n; i++) out.push_back(rf[i].BeginAddress);
    return out;
}

const char* FindText(const char* prefix) {
    size_t n = strlen(prefix);
    for (auto& r : DataRanges())
        for (size_t i = 0; i + n + 1 < r.n; i++)
            if (r.p[i] == (uint8_t)prefix[0] && memcmp(r.p + i, prefix, n) == 0 && (i == 0 || r.p[i - 1] == 0)) return (const char*)r.p + i;
    return nullptr;
}

// ---------------------------------------------------------------- the fix-up file
std::string HttpGet(const std::wstring& host, const std::wstring& path, int* status) {
    std::string body;
    *status = 0;
    HINTERNET s = WinHttpOpen(L"Foreman", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return body;
    WinHttpSetTimeouts(s, 2500, 2500, 2500, 3000);
    HINTERNET c = WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
        DWORD code = 0, len = sizeof code;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
        *status = (int)code;
        for (;;) {
            DWORD avail = 0, got = 0;
            if (!WinHttpQueryDataAvailable(r, &avail) || !avail || body.size() > 256 * 1024) break;
            std::string chunk(avail, '\0');
            if (!WinHttpReadData(r, chunk.data(), avail, &got) || !got) break;
            body.append(chunk.data(), got);
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return body;
}

bool ValidBuildId(const std::string& id) {
    if (id.size() != 12) return false;
    for (char c : id) if (!isxdigit((unsigned char)c)) return false;
    return true;
}

}  // namespace

// The fix-up file for this game build: the copy in mods\.foreman\compat, else the site's (asked once a start, only when
// something was not found). Returns the value at "section.key" (null when there is none).
dtmm::Json CompatValue(const char* section, const char* key) {
    std::lock_guard<std::mutex> lk(g_mu);
    State& s = S();
    if (!g_compatTried) {
        g_compatTried = true;
        if (ValidBuildId(s.gameId)) {
            fs::path dir = s.modsDir / L".foreman" / L"compat";
            fs::path file = dir / Wide(s.gameId + ".json");
            std::string text;
            bool cached = dtmm::ReadFileText(file, text);
            std::error_code ec;
            bool stale = cached && fs::last_write_time(file, ec) < fs::file_time_type::clock::now() - std::chrono::hours(24);
            if (!cached || stale) {
                int status = 0;
                std::string body = HttpGet(L"finepointinteractive.com", Wide("/projects/dirttown/foreman/compat/" + s.gameId + ".json"), &status);
                if (status == 200 && !body.empty() && dtmm::Json::parse(body).isObject()) {
                    fs::create_directories(dir, ec);
                    dtmm::WriteFileAtomic(file, body);
                    text = body;
                    cached = true;
                    Log("compat: fix-up file for game %s fetched from finepointinteractive.com", s.gameId.c_str());
                } else if (!cached) {
                    Log("compat: no fix-up file for game %s on finepointinteractive.com (HTTP %d)", s.gameId.c_str(), status);
                }
            }
            if (cached) {
                g_compat = dtmm::Json::parse(text);
                std::string forBuild = g_compat["game_id"].str();
                if (!forBuild.empty() && Lower(forBuild) != Lower(s.gameId)) { Log("compat: the fix-up file is for game %s, not this one: not used", forBuild.c_str()); g_compat = dtmm::Json(); }
            }
        }
    }
    if (!g_compat.isObject()) return dtmm::Json();
    return g_compat[section][key];
}

uint32_t ParseRva(const dtmm::Json& v) {
    std::string t = v.str();   // "0x12c0cc0" or a number
    return t.empty() ? 0 : (uint32_t)strtoull(t.c_str(), nullptr, 0);
}

uint32_t CompatRva(const char* section, const char* key) {
    dtmm::Json v = CompatValue(section, key);
    uint32_t r = v.isNull() ? 0 : ParseRva(v);
    if (r) SetHealth([](Health& h) { h.compat = "used"; });
    return r;
}
int CompatInt(const char* section, const char* key) {
    dtmm::Json v = CompatValue(section, key);
    return v.isNull() ? 0 : v.i32();
}
std::atomic<int> g_dataReads{0};

bool IsFunctionStart(uint32_t rva) {
    static std::vector<uint32_t> starts = FunctionStarts();
    return rva && std::binary_search(starts.begin(), starts.end(), rva);
}

// ---------------------------------------------------------------- the file reader, without its exact bytes
// The reader keeps all eight saved registers and a large frame (push r15..rbx; sub rsp, imm32), takes the path in rcx
// and the output in rdx into saved registers, and is called from far more places than any other function of that
// shape (62 on 0.2.0 5c25db8fe242; the only other function of that shape has 3).
uint8_t* FindReaderByShape(int* callers) {
    static const uint8_t prologue[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x55, 0x57, 0x56, 0x53, 0x48, 0x81, 0xEC};
    uint8_t* base = S().base;
    // right after the prologue, instruction by instruction (any registers):
    //   lea r64,[rsp+disp32] ; mov <saved>,rcx ; lea r64,[rsp+disp8/32] ; mov <saved>,rdx
    auto leaRsp = [](const uint8_t* b) -> int {
        if ((b[0] != 0x48 && b[0] != 0x4C) || b[1] != 0x8D || (b[2] & 7) != 4 || b[3] != 0x24) return 0;
        int mod = b[2] >> 6;
        return mod == 2 ? 8 : mod == 1 ? 5 : 0;
    };
    auto movSaved = [](const uint8_t* b, int src) -> int {
        if ((b[0] != 0x48 && b[0] != 0x49) || b[1] != 0x89 || (b[2] & 0xC0) != 0xC0 || ((b[2] >> 3) & 7) != src) return 0;
        int dst = b[2] & 7;
        bool saved = b[0] == 0x49 ? dst >= 4 : (dst == 3 || dst >= 5);
        return saved ? 3 : 0;
    };
    std::vector<uint8_t*> shaped;
    for (uint32_t rva : FunctionStarts()) {
        uint8_t* f = base + rva;
        if (memcmp(f, prologue, sizeof prologue) != 0) continue;
        const uint8_t* p = f + 19;
        int n = leaRsp(p);
        if (n != 8) continue;
        p += n;
        if (!(n = movSaved(p, 1))) continue;
        p += n;
        if (!(n = leaRsp(p))) continue;
        p += n;
        if (!(n = movSaved(p, 2))) continue;
        shaped.push_back(f);
    }
    if (shaped.empty()) return nullptr;
    std::map<uint8_t*, int> count;
    for (auto f : shaped) count[f] = 0;
    for (auto& r : CodeRanges())
        for (size_t i = 0; i + 5 <= r.n; i++)
            if (r.p[i] == 0xE8) {
                auto it = count.find(r.p + i + 5 + *(int32_t*)(r.p + i + 1));
                if (it != count.end()) it->second++;
            }
    std::vector<std::pair<int, uint8_t*>> ranked;
    for (auto& kv : count) ranked.push_back({kv.second, kv.first});
    std::sort(ranked.rbegin(), ranked.rend());
    int top = ranked[0].first, next = ranked.size() > 1 ? ranked[1].first : 0;
    if (callers) *callers = top;
    if (top >= 20 && top >= next * 3) return ranked[0].second;
    Log("file reader: no clear match by shape (%zu of that shape, most called %d times, next %d)", shaped.size(), top, next);
    return nullptr;
}

// ---------------------------------------------------------------- what the game says about itself
int OfficialFormatOfGame() {
    // "mod.toml: written for mod format " ... ", this game reads 2"
    const char* t = FindText(", this game reads ");
    if (!t) return 0;
    int n = atoi(t + strlen(", this game reads "));
    return n > 0 && n < 100 ? n : 0;
}

std::string ImGuiVersionOfGame(int* num) {
    // "Dear ImGui 1.92.9 (19290)"
    *num = 0;
    const char* t = FindText("Dear ImGui 1.");
    if (!t) return "";
    std::string s(t, strnlen(t, 64));
    size_t a = s.find('('), b = s.find(')');
    if (a != std::string::npos && b != std::string::npos) *num = atoi(s.c_str() + a + 1);
    return s.substr(11, a == std::string::npos ? std::string::npos : a - 12);
}

// ---------------------------------------------------------------- health
Health& HealthNow() { return g_health; }

void WriteHealth() {
    State& s = S();
    Health h;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        h = g_health;
    }
    dtmm::Json j = dtmm::Json::object();
    j.set("foreman", kVersion);
    j.set("game_id", s.gameId);
    j.set("game_version", s.gameVersion);
    j.set("reader", h.reader);
    j.set("reads", h.reads);
    j.set("ui", h.ui);
    j.set("spawner", h.spawner);
    j.set("format", h.format);
    j.set("format_from", h.formatFrom);
    j.set("compat", h.compat);
    j.set("at", (int64_t)time(nullptr));
    std::error_code ec;
    fs::create_directories(s.modsDir / L".foreman", ec);
    dtmm::WriteFileAtomic(s.modsDir / L".foreman" / L"health.json", j.dump());
}

void SetHealth(const std::function<void(Health&)>& fn) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        fn(g_health);
    }
    WriteHealth();
}

}  // namespace fm

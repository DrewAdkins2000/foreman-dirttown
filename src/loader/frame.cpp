// Foreman and the game's Dear ImGui, without any address of the game's code:
//   1. The game's ImGuiContext is found by what it is: a pointer in the exe's data whose context points back at
//      itself (ImGuiIO::Ctx == the context), checked with this Dear ImGui's own layout (1.92.9 docking, the game's).
//   2. On the game's UI thread (a one-shot message hook on its window), two context hooks go into that context:
//      ImGui calls them itself every frame, on the main menu and in a site, on any game build with this ImGui.
//   3. In them Foreman runs the mods' frame events and draws its notes on screen.
#include "fm_internal.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <deque>

namespace fm {

static std::atomic<ImGuiContext*> g_ctx{nullptr};
static std::atomic<bool> g_installed{false};
static std::atomic<void*> g_wnd{nullptr};   // the game's window
static thread_local bool t_inFrame = false;
static ImFont *g_fRegular, *g_fBold, *g_fBlack, *g_fMono;
static bool g_fontsFound = false;

struct Note { std::string text; ULONGLONG until; };
static std::deque<Note> g_notes;
static std::vector<CardData> g_cards;      // this frame's cards
static ULONGLONG g_cardsAt = 0;
static float g_noticeBottom = -1;

bool InFrame() { return t_inFrame; }
void* GameImGuiContext() { return g_ctx.load(); }

void Toast(const std::string& text) {
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    g_notes.push_back({text, GetTickCount64() + 4000});
    while (g_notes.size() > 5) g_notes.pop_front();
}
float NoticeBottom() { return g_noticeBottom; }
void Card(const CardData& c) {
    std::lock_guard<std::recursive_mutex> lk(Mutex());
    if (GetTickCount64() - g_cardsAt > 300) g_cards.clear();
    g_cards.push_back(c);
    g_cardsAt = GetTickCount64();
}

void FillImGui(void** ctx, void** fonts4, float* scale) {
    *ctx = g_ctx.load();
    fonts4[0] = g_fRegular; fonts4[1] = g_fBold; fonts4[2] = g_fBlack; fonts4[3] = g_fMono;
    ImGuiContext* c = g_ctx.load();
    *scale = c && c->IO.DisplaySize.y > 0 ? c->IO.DisplaySize.y / 1080.0f : 1.0f;
}

// ------------------------------------------------------------------------------------------------ finding it
static bool Readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (uintptr_t)p + n <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
}

static ImGuiContext* CheckCandidate(void* v) {
    __try {
        auto* c = (ImGuiContext*)v;
        if (!Readable(c, sizeof(ImGuiContext))) return nullptr;
        if (c->IO.Ctx != c || !c->Initialized) return nullptr;
        if (c->IO.DisplaySize.x <= 0 || c->IO.DisplaySize.y <= 0 || c->IO.DisplaySize.x > 20000) return nullptr;
        if (!c->IO.Fonts) return nullptr;
        return c;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static ImGuiContext* FindContext() {
    uint8_t* base = S().base;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;   // .data / .bss
        uintptr_t* p = (uintptr_t*)(base + sec->VirtualAddress);
        size_t n = sec->Misc.VirtualSize / sizeof(uintptr_t);
        for (size_t j = 0; j < n; j++) {
            uintptr_t v = p[j];
            if (v < 0x10000 || (v & 7) || v > 0x7FFFFFFFFFFF) continue;
            if (v >= (uintptr_t)base && v < (uintptr_t)base + nt->OptionalHeader.SizeOfImage) continue;   // heap only
            if (ImGuiContext* c = CheckCandidate((void*)v)) return c;
        }
    }
    return nullptr;
}

static HWND FindGameWindow() {
    struct C { DWORD pid; HWND h; } c{GetCurrentProcessId(), nullptr};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (C*)lp;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p == c->pid && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) { c->h = h; return FALSE; }
        return TRUE;
    }, (LPARAM)&c);
    return c.h;
}

// ------------------------------------------------------------------------------------------------ drawing
static constexpr ImU32 kInk = IM_COL32(42, 35, 22, 255), kMuted = IM_COL32(112, 98, 62, 255), kRed = IM_COL32(178, 59, 40, 255);
static constexpr ImU32 kPaperTop = IM_COL32(240, 224, 166, 255), kPaperBot = IM_COL32(222, 202, 130, 255);

static void FindFonts() {
    if (g_fontsFound) return;
    g_fontsFound = true;
    auto find = [](const char* file) -> ImFont* {
        for (ImFont* f : ImGui::GetIO().Fonts->Fonts)
            for (ImFontConfig* c : f->Sources)
                if (c && !_strnicmp(c->Name, file, strlen(file))) return f;
        return nullptr;
    };
    ImFont* def = ImGui::GetFont();
    g_fBold = find("Roboto-Bold"); g_fRegular = find("Roboto-Regular"); g_fBlack = find("Roboto-Black"); g_fMono = find("CourierPrime-Regular");
    Log("game UI: fonts %s; backend flags 0x%x", g_fBold ? "found" : "not found (the default font is used)", (unsigned)ImGui::GetIO().BackendFlags);
    if (!g_fRegular) g_fRegular = def;
    if (!g_fBold) g_fBold = g_fRegular;
    if (!g_fBlack) g_fBlack = g_fBold;
    if (!g_fMono) g_fMono = g_fRegular;
}

static void Slip(ImDrawList* dl, float cx, float y, const std::string& text, float k, float* bottom) {
    const ImGuiStyle& st = ImGui::GetStyle();
    float g = st.FontScaleMain * st.FontScaleDpi; if (g < 0.05f) g = 1.0f;
    ImGui::PushFont(g_fBold, 17.0f * k / g);
    ImVec2 ts = ImGui::CalcTextSize(text.c_str());
    float w = ts.x + 40 * k, h = ts.y + 18 * k, x = cx - w * 0.5f;
    dl->AddRectFilled(ImVec2(x + 3 * k, y + 4 * k), ImVec2(x + w + 3 * k, y + h + 4 * k), IM_COL32(0, 0, 0, 40));
    dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), kPaperTop, kPaperTop, kPaperBot, kPaperBot);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), kInk, 0, 0, std::max(1.0f, 1.5f * k));
    dl->AddText(ImVec2(x + 20 * k, y + 9 * k), kInk, text.c_str());
    ImGui::PopFont();
    *bottom = y + h + 6 * k;
}

static void DrawCards(ImDrawList* dl, float k) {
    std::vector<CardData> cards;
    {
        std::lock_guard<std::recursive_mutex> lk(Mutex());
        if (GetTickCount64() - g_cardsAt > 300) g_cards.clear();
        cards = g_cards;
    }
    if (cards.empty()) return;
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiStyle& st = ImGui::GetStyle();
    float g = st.FontScaleMain * st.FontScaleDpi; if (g < 0.05f) g = 1.0f;
    float y = io.DisplaySize.y - 30 * k;
    for (auto it = cards.rbegin(); it != cards.rend(); ++it) {
        const CardData& c = *it;
        float w = 360 * k, lineH = 24 * k;
        float h = 56 * k + c.keys * lineH + (c.hint.empty() ? 0 : 20 * k);
        float x = io.DisplaySize.x * 0.5f - w * 0.5f;
        y -= h;
        dl->AddRectFilled(ImVec2(x + 3 * k, y + 4 * k), ImVec2(x + w + 3 * k, y + h + 4 * k), IM_COL32(0, 0, 0, 40));
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), kPaperTop, kPaperTop, kPaperBot, kPaperBot);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), kInk, 0, 0, std::max(1.0f, 1.5f * k));
        ImGui::PushFont(g_fBlack, 15.0f * k / g);
        dl->AddText(ImVec2(x + 16 * k, y + 10 * k), kInk, c.title.c_str());
        ImGui::PopFont();
        ImGui::PushFont(g_fRegular, 15.0f * k / g);
        dl->AddText(ImVec2(x + 16 * k, y + 30 * k), kMuted, c.state.c_str());
        for (int i = 0; i < c.keys && i < 3; i++) {
            float ly = y + 54 * k + i * lineH;
            ImVec2 ks = ImGui::CalcTextSize(c.key[i].c_str());
            dl->AddRect(ImVec2(x + 16 * k, ly), ImVec2(x + 28 * k + ks.x, ly + ks.y + 4 * k), kInk, 0, 0, std::max(1.0f, k));
            dl->AddText(ImVec2(x + 22 * k, ly + 2 * k), kInk, c.key[i].c_str());
            dl->AddText(ImVec2(x + 40 * k + ks.x, ly + 2 * k), kInk, c.what[i].c_str());
        }
        if (!c.hint.empty()) dl->AddText(ImVec2(x + 16 * k, y + h - 22 * k), kMuted, c.hint.c_str());
        ImGui::PopFont();
        y -= 10 * k;
    }
}

static void DrawNotes() {
    ImGuiIO& io = ImGui::GetIO();
    float k = io.DisplaySize.y / 1080.0f;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    std::vector<Note> notes;
    {
        std::lock_guard<std::recursive_mutex> lk(Mutex());
        ULONGLONG now = GetTickCount64();
        while (!g_notes.empty() && g_notes.front().until < now) g_notes.pop_front();
        notes.assign(g_notes.begin(), g_notes.end());
    }
    std::string show;
    SettingValue("foreman", "show notes", show);
    float y = 14 * k, bottom = 0;
    if (Lower(show) != "false")
        for (auto& n : notes) { Slip(dl, io.DisplaySize.x * 0.5f, y, n.text, k, &bottom); y = bottom; }
    g_noticeBottom = bottom > 0 ? bottom : 0;
    DrawCards(dl, k);
}

// ------------------------------------------------------------------------------------------------ the hooks
static void OnNewFramePre(ImGuiContext* ctx, ImGuiContextHook*) { FeedMouse(ctx, g_wnd.load()); }

static void OnNewFramePost(ImGuiContext* ctx, ImGuiContextHook*) {
    ImGui::SetCurrentContext(ctx);
    t_inFrame = true;
    Dispatch(EvFrameStart);
    t_inFrame = false;
}

static void OnEndFramePre(ImGuiContext* ctx, ImGuiContextHook*) {
    if (!ctx->WithinFrameScope) return;
    ImGui::SetCurrentContext(ctx);
    FindFonts();
    t_inFrame = true;
    // the mods draw in a paper look of their own: no rounding, ink text, no window background (as their loader did)
    ImGuiStyle saved = ImGui::GetStyle();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = st.ChildRounding = st.FrameRounding = st.PopupRounding = st.GrabRounding = st.ScrollbarRounding = st.TabRounding = 0;
    st.Colors[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(kInk);
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);
    static bool readySent = false;
    if (!readySent) { readySent = true; Dispatch(EvReady); }
    Dispatch(EvMlFrame);
    Dispatch(EvFrame);
    st = saved;
    DrawNotes();
    t_inFrame = false;
}

static HHOOK g_msgHook = nullptr;

static LRESULT CALLBACK GetMsgProc(int code, WPARAM w, LPARAM l) {
    if (code >= 0 && !g_installed.load()) {
        ImGuiContext* ctx = g_ctx.load();
        if (ctx && !ctx->WithinFrameScope) {
            // on the game's UI thread, between two frames
            ImGui::SetCurrentContext(ctx);
            ImGuiContextHook a;
            a.Type = ImGuiContextHookType_NewFramePost;
            a.Owner = ImHashStr("foreman");
            a.Callback = OnNewFramePost;
            ImGui::AddContextHook(ctx, &a);
            ImGuiContextHook b;
            b.Type = ImGuiContextHookType_EndFramePre;
            b.Owner = a.Owner;
            b.Callback = OnEndFramePre;
            ImGui::AddContextHook(ctx, &b);
            ImGuiContextHook c;
            c.Type = ImGuiContextHookType_NewFramePre;
            c.Owner = a.Owner;
            c.Callback = OnNewFramePre;
            ImGui::AddContextHook(ctx, &c);
            g_installed = true;
        }
    }
    return CallNextHookEx(g_msgHook, code, w, l);
}

static DWORD WINAPI FrameThread(void*) {
    // Foreman's windows use the game's Dear ImGui directly, so both must be the same version: on another one they stay
    // off (the game and the mods' files still work) instead of reading the game's memory with the wrong layout.
    int gameNum = 0;
    std::string gameVer = ImGuiVersionOfGame(&gameNum);
    if (gameNum && gameNum != IMGUI_VERSION_NUM) {
        SetHealth([&](Health& h) { h.ui = "imgui " + gameVer; });
        Log("game UI: the game uses Dear ImGui %s (%d), Foreman is built with %s (%d): windows and notes on screen stay off until a Foreman update",
            gameVer.c_str(), gameNum, IMGUI_VERSION, IMGUI_VERSION_NUM);
        return 0;
    }
    ULONGLONG start = GetTickCount64();
    ImGuiContext* ctx = nullptr;
    while (!ctx && GetTickCount64() - start < 5 * 60 * 1000) {
        Sleep(250);
        ctx = FindContext();
    }
    if (!ctx) {
        SetHealth([](Health& h) { h.ui = "off"; });
        Log("game UI: the game's Dear ImGui context was not found (another ImGui version?): no frame events, no notes on screen");
        return 0;
    }
    g_ctx = ctx;
    Log("game UI: Dear ImGui context at %p (found by its own layout, no game address)", (void*)ctx);
    HWND wnd = nullptr;
    for (int i = 0; i < 600 && !wnd; i++) { wnd = FindGameWindow(); if (!wnd) Sleep(100); }
    if (!wnd) { Log("game UI: no game window"); return 0; }
    g_wnd = wnd;
    DWORD tid = GetWindowThreadProcessId(wnd, nullptr);
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&FrameThread, &self);
    g_msgHook = SetWindowsHookExW(WH_GETMESSAGE, GetMsgProc, self, tid);
    for (int i = 0; i < 200 && !g_installed.load(); i++) { PostMessageW(wnd, WM_NULL, 0, 0); Sleep(50); }
    if (g_msgHook) { UnhookWindowsHookEx(g_msgHook); g_msgHook = nullptr; }
    if (!g_installed.load()) { Log("game UI: could not reach the game's UI thread: no frame events"); return 0; }
    S().frameHooked = true;
    SetHealth([](Health& h) { h.ui = "ok"; });
    Log("game UI: frame events on (main menu and sites)");
    int loaded = 0;
    for (auto& m : S().mods) if (m.loaded) loaded++;
    Toast(std::string(kName) + " " + kVersion + " loaded  ·  " + std::to_string(loaded) + " mod" + (loaded == 1 ? "" : "s"));
    for (auto& n : S().notices) Toast(n);
    return 0;
}

void StartFrameHook() {
    HANDLE t = CreateThread(nullptr, 0, FrameThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

}  // namespace fm

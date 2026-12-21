#include "manager_ui.h"
#include "textures.h"
#include "../core/i18n.h"
#include "../core/manager.h"
#include "../core/util.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace dtmm::ui {

// ================================================================================================ look
namespace {

constexpr ImU32 kInk = IM_COL32(42, 35, 22, 255);
constexpr ImU32 kMuted = IM_COL32(112, 98, 62, 255);
constexpr ImU32 kRed = IM_COL32(178, 59, 40, 255);
constexpr ImU32 kGreen = IM_COL32(44, 112, 52, 255);
constexpr ImU32 kAmber = IM_COL32(176, 112, 16, 255);
constexpr ImU32 kBlue = IM_COL32(32, 74, 150, 255);
constexpr ImU32 kPaperTop = IM_COL32(240, 224, 166, 255);
constexpr ImU32 kPaperBot = IM_COL32(226, 206, 136, 255);
constexpr ImU32 kPaper = IM_COL32(236, 220, 160, 255);
constexpr ImU32 kPaperDark = IM_COL32(222, 202, 136, 255);
constexpr ImU32 kRule = IM_COL32(170, 150, 96, 255);

const UiFonts* F = nullptr;
const UiHost* H = nullptr;
TextureCache g_tex;

float K() { return F ? F->scale : 1.0f; }
ImU32 A(ImU32 c, float a) { ImVec4 v = ImGui::ColorConvertU32ToFloat4(c); v.w *= a; return ImGui::ColorConvertFloat4ToU32(v); }
ImVec4 V(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

struct Font {
    Font(ImFont* f, float px) {
        const ImGuiStyle& st = ImGui::GetStyle();
        float g = st.FontScaleMain * st.FontScaleDpi;
        if (g < 0.05f) g = 1.0f;
        ImGui::PushFont(f ? f : ImGui::GetFont(), px * K() / g);
    }
    ~Font() { Pop(); }
    // Pop early, before an End()/EndPopup()/EndGroup() that closes the window or group the font was pushed in.
    void Pop() { if (on) { ImGui::PopFont(); on = false; } }
    bool on = true;
};
ImFont* FR() { return F && F->regular ? F->regular : ImGui::GetFont(); }
ImFont* FB() { return F && F->bold ? F->bold : FR(); }
ImFont* FK() { return F && F->black ? F->black : FB(); }
ImFont* FM() { return F && F->mono ? F->mono : FR(); }

// The text helpers below show the player's language (TR): an English text a language file has is translated.
void Colored(ImU32 c, const char* text) { ImGui::PushStyleColor(ImGuiCol_Text, c); ImGui::TextUnformatted(TR(text)); ImGui::PopStyleColor(); }
// word wrap of our own (the game's Dear ImGui build breaks lines inside words): whole words per line, up to maxLines
std::vector<std::string> WrapLines(const std::string& text, float width, int maxLines = 0) {
    std::vector<std::string> out;
    for (auto& para : Split(text, '\n')) {
        std::string line;
        size_t i = 0;
        while (i <= para.size()) {
            size_t sp = para.find(' ', i);
            if (sp == std::string::npos) sp = para.size();
            std::string word = para.substr(i, sp - i);
            std::string trial = line.empty() ? word : line + " " + word;
            if (!line.empty() && ImGui::CalcTextSize(trial.c_str()).x > width) {
                out.push_back(line);
                line = word;
            } else line = trial;
            // a single word wider than the line: cut it
            while (ImGui::CalcTextSize(line.c_str()).x > width && line.size() > 1) {
                size_t cut = line.size() - 1;
                while (cut > 1 && ImGui::CalcTextSize(line.substr(0, cut).c_str()).x > width) cut--;
                while (cut > 1 && ((unsigned char)line[cut] & 0xC0) == 0x80) cut--;
                out.push_back(line.substr(0, cut));
                line = line.substr(cut);
            }
            i = sp + 1;
        }
        out.push_back(line);
    }
    if (maxLines > 0 && (int)out.size() > maxLines) {
        out.resize(maxLines);
        std::string& last = out.back();
        while (!last.empty() && ImGui::CalcTextSize((last + "...").c_str()).x > width) {
            last.pop_back();
            while (!last.empty() && ((unsigned char)last.back() & 0xC0) == 0x80) last.pop_back();
        }
        last += "...";
    }
    return out;
}
void ColoredWrapped(ImU32 c, const std::string& text, float width = 0, int maxLines = 0) {
    if (width <= 0) width = std::max(40.0f, ImGui::GetContentRegionAvail().x);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    for (auto& l : WrapLines(TR(text), width, maxLines)) ImGui::TextUnformatted(l.empty() ? " " : l.c_str());
    ImGui::PopStyleColor();
}
void Wrapped(const std::string& text) { ColoredWrapped(kInk, text); }

enum BtnKind { Normal, Primary, Subtle, Danger, Good };
bool Btn(const char* label, BtnKind kind = Normal, ImVec2 size = ImVec2(0, 0), bool enabled = true) {
    ImU32 bg = A(kPaperDark, 0.0f), hov = A(kInk, 0.12f), act = A(kInk, 0.22f), text = kInk, border = kInk;
    if (kind == Primary) { bg = kRed; hov = IM_COL32(196, 72, 50, 255); act = IM_COL32(150, 46, 30, 255); text = IM_COL32(250, 242, 220, 255); border = kRed; }
    if (kind == Good) { bg = kGreen; hov = IM_COL32(56, 130, 64, 255); act = IM_COL32(34, 90, 40, 255); text = IM_COL32(250, 242, 220, 255); border = kGreen; }
    if (kind == Danger) { text = kRed; border = kRed; hov = A(kRed, 0.12f); act = A(kRed, 0.22f); }
    if (kind == Subtle) { border = A(kInk, 0.0f); text = kBlue; }
    if (!enabled) { bg = A(bg, 0.4f); text = A(text, 0.45f); border = A(border, 0.4f); }
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, enabled ? hov : bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, enabled ? act : bg);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, kind == Subtle ? 0.0f : std::max(1.0f, 1.5f * K()));
    bool r;
    {
        Font f(FB(), 15.0f);
        r = ImGui::Button(TR(label), size);
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    return r && enabled;
}

void Chip(const char* text, ImU32 color, bool filled = false) {
    Font f(FB(), 11.5f);
    text = TR(text);
    ImVec2 ts = ImGui::CalcTextSize(text);
    float px = 6 * K(), py = 2 * K();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 b(p.x + ts.x + px * 2, p.y + ts.y + py * 2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (filled) dl->AddRectFilled(p, b, color);
    else { dl->AddRectFilled(p, b, A(color, 0.10f)); dl->AddRect(p, b, color, 0, 0, std::max(1.0f, K())); }
    dl->AddText(ImVec2(p.x + px, p.y + py), filled ? IM_COL32(250, 242, 220, 255) : color, text);
    ImGui::Dummy(ImVec2(b.x - p.x, b.y - p.y));
}

void Rule(float alpha = 0.5f) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 2 * K()), ImVec2(p.x + w, p.y + 2 * K()), A(kRule, alpha), std::max(1.0f, K()));
    ImGui::Dummy(ImVec2(w, 5 * K()));
}

void Progress(float frac, ImVec2 size, const char* overlay = nullptr) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    if (size.x <= 0) size.x = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(p.x + size.x, p.y + size.y);
    dl->AddRectFilled(p, b, A(kInk, 0.08f));
    if (frac < 0) {   // indeterminate: a moving block
        float t = (float)fmod(ImGui::GetTime() * 0.8, 1.0);
        float w = size.x * 0.25f, x = p.x + (size.x + w) * t - w;
        dl->PushClipRect(p, b, true);
        dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + w, b.y), kRed);
        dl->PopClipRect();
    } else {
        dl->AddRectFilled(p, ImVec2(p.x + size.x * std::clamp(frac, 0.0f, 1.0f), b.y), kRed);
    }
    dl->AddRect(p, b, kInk, 0, 0, std::max(1.0f, K()));
    if (overlay) {
        Font f(FB(), 11.5f);
        ImVec2 ts = ImGui::CalcTextSize(overlay);
        dl->AddText(ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f), kInk, overlay);
    }
    ImGui::Dummy(size);
}

void Tooltip(const std::string& t) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) return;
    ImGui::BeginTooltip();
    {
        Font f(FR(), 14.0f);                        // pushed and popped inside the tooltip window
        ColoredWrapped(kInk, t, 380 * K());
    }
    ImGui::EndTooltip();
}

void Spinner(float radius) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float t = (float)ImGui::GetTime() * 6.0f;
    ImVec2 c(p.x + radius, p.y + radius);
    dl->PathArcTo(c, radius * 0.8f, t, t + 4.2f, 16);
    dl->PathStroke(kRed, 0, std::max(1.5f, 2.0f * K()));
    ImGui::Dummy(ImVec2(radius * 2, radius * 2));
}

// a picture from the web, fitted in a box; a placeholder while it loads
void WebImage(const std::string& url, ImVec2 box, int maxW, int maxH) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 sz;
    ImTextureData* t = g_tex.Get(url, maxW, maxH, &sz);
    dl->AddRectFilled(p, ImVec2(p.x + box.x, p.y + box.y), A(kInk, 0.10f));
    if (t && sz.x > 0 && sz.y > 0) {
        float s = std::min(box.x / sz.x, box.y / sz.y);
        ImVec2 d(sz.x * s, sz.y * s);
        ImVec2 o(p.x + (box.x - d.x) * 0.5f, p.y + (box.y - d.y) * 0.5f);
        dl->AddImage(t->GetTexRef(), o, ImVec2(o.x + d.x, o.y + d.y));
    } else {
        Font f(FK(), 20.0f);
        const char* m = "DT";
        ImVec2 ts = ImGui::CalcTextSize(m);
        dl->AddText(ImVec2(p.x + (box.x - ts.x) * 0.5f, p.y + (box.y - ts.y) * 0.5f), A(kInk, 0.25f), m);
    }
    dl->AddRect(p, ImVec2(p.x + box.x, p.y + box.y), A(kInk, 0.5f), 0, 0, std::max(1.0f, K()));
    ImGui::Dummy(box);
}

void RichText(const std::vector<RichLine>& lines) {
    for (auto& l : lines) {
        switch (l.kind) {
            case RichLine::Blank: ImGui::Dummy(ImVec2(1, 6 * K())); break;
            case RichLine::Rule: Rule(0.4f); break;
            default: {
                std::string text;
                std::vector<std::pair<std::string, std::string>> links;
                bool allBold = !l.spans.empty();
                for (auto& s : l.spans) {
                    if (!s.link.empty()) {
                        std::string label = Trim(s.text);
                        if (label.empty() || label == s.link) label = s.link;
                        if (label != "[picture]") text += label;
                        links.push_back({label, s.link});
                    } else text += s.text;
                    if (!s.bold) allBold = false;
                }
                bool heading = l.kind == RichLine::Heading || (allBold && text.size() < 60);
                if (l.kind == RichLine::Bullet) {
                    ImGui::Indent((12 + 12 * l.indent) * K());
                    Font f(FR(), 15.0f);
                    ImVec2 bp = ImGui::GetCursorScreenPos();
                    float fs = ImGui::GetFontSize();
                    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(bp.x + fs * 0.3f, bp.y + fs * 0.55f), fs * 0.16f, kInk);
                    ImGui::Indent(fs * 0.9f);
                    Wrapped(text);
                    ImGui::Unindent(fs * 0.9f);
                    ImGui::Unindent((12 + 12 * l.indent) * K());
                } else if (!Trim(text).empty()) {
                    Font f(heading ? FB() : FR(), heading ? 16.5f : 15.0f);
                    Wrapped(text);
                }
                for (auto& lk : links) {
                    if (lk.first == "[picture]" || lk.first == "[video]") continue;
                    if (!StartsWith(lk.second, "http")) continue;
                    Font f(FR(), 13.0f);
                    ImGui::PushID(&lk);
                    ImGui::PushStyleColor(ImGuiCol_TextLink, V(kBlue));
                    std::string shown = lk.second.size() > 70 ? lk.second.substr(0, 67) + "..." : lk.second;
                    if (ImGui::TextLink(shown.c_str())) OpenUrl(lk.second);
                    ImGui::PopStyleColor();
                    ImGui::PopID();
                }
            }
        }
    }
}

std::string Clip(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t cut = n;
    while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;   // whole UTF-8 characters
    return s.substr(0, cut) + "...";
}

// ================================================================================================ state
struct UiState {
    int tab = 0;
    int selectedNexus = 0;
    std::string selectedFolder;
    char search[160] = {};
    char lastSearch[160] = {};
    double searchEditTime = 0;
    char filter[128] = {};
    char apiKey[160] = {};
    char profileName[64] = {};
    char linkId[32] = {};
    int installedFilter = 0;        // 0 all, 1 updates, 2 problems, 3 off
    bool shareOpen = false, useOpen = false, guardOpen = false;   // the share-code and update-guard windows
    char packCode[24] = {}, packTitle[64] = {};
    bool packWithSettings = false, packInstall = true, packUpdate = true, packOff = false, packSettings = true;
    std::string confirmUninstall;
    std::map<std::string, std::string> iniEdits;   // "folder\x01key" -> value being edited
    std::string iniFolder;
    std::vector<IniSetting> ini;
    int64_t iniGen = -1;
    int64_t lastToast = 0;
    struct Shown { std::string text; int level; double until; };
    std::vector<Shown> toasts;
    bool restartHint = false;
    std::map<int, std::vector<RichLine>> descCache;
    std::string loaderLog;
    double loaderLogRead = -100;
    char logFilter[64] = {};
    bool logErrorsOnly = false;
    int64_t lastJobsDone = 0;
    std::set<int> seenDone;
    int pendingTab = -1;
};
UiState S;

const char* JobStateText(JobState s) {
    switch (s) {
        case JobState::Queued: return "Waiting";
        case JobState::Resolving: return "Finding the file";
        case JobState::WaitingForBrowser: return "Waiting for the Nexus page";
        case JobState::Downloading: return "Downloading";
        case JobState::Extracting: return "Unpacking";
        case JobState::Installing: return "Installing";
        case JobState::Done: return "Done";
        case JobState::Failed: return "Failed";
        case JobState::Cancelled: return "Cancelled";
    }
    return "";
}

// what the installed mods know about a Nexus mod
struct InstalledInfo { bool installed = false, update = false, guess = false; std::string version, folder; bool enabled = true; };
std::map<int, InstalledInfo> InstalledByNexusId(const std::vector<ModEntry>& mods) {
    std::map<int, InstalledInfo> r;
    for (auto& m : mods) {
        if (!m.linked && m.suggestedNexusId && !r.count(m.suggestedNexusId)) {
            auto& g = r[m.suggestedNexusId];
            g.installed = true; g.guess = true; g.folder = m.folder; g.version = m.version; g.enabled = m.enabled();
        }
        if (!m.linked) continue;
        auto& i = r[m.nexus.modId];
        i.guess = false;
        i.installed = true;
        i.update = i.update || m.update == UpdateState::Available;
        i.version = Lower(m.folder) == kLoaderFolder ? Manager::Get().Library().Loader().version : m.nexus.version;
        i.folder = m.folder;
        i.enabled = m.enabled();
    }
    return r;
}

const Job* ActiveJobFor(const std::vector<Job>& jobs, int modId) {
    for (auto& j : jobs) if (j.modId == modId && j.active()) return &j;
    return nullptr;
}

void JobInline(const Job& j, float width) {
    float frac = j.state == JobState::Downloading && j.total ? (float)j.done / (float)j.total : -1.0f;
    std::string label = TR(JobStateText(j.state));
    if (j.state == JobState::Downloading && j.total) label += Fmt(" %d%%", (int)(frac * 100));
    Progress(frac, ImVec2(width, 18 * K()), label.c_str());
}

// ================================================================================================ header, tabs, footer
void DrawHeader() {
    Manager& M = Manager::Get();
    LoaderInfo li = M.Library().Loader();
    {
        Font f(FK(), 26.0f);
        ImGui::TextUnformatted("FOREMAN");
    }
    ImGui::SameLine();
    {
        Font f(FR(), 13.0f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10 * K());
        Colored(kMuted, Fmt(TR("Dirt Town Mod Manager  ·  Nexus Mods  ·  v%s"), kVersion).c_str());
    }
    // right side: account, close
    float right = ImGui::GetWindowContentRegionMax().x;
    float closeW = 34 * K();
    {
        ImGui::SameLine(right - closeW);
        if (Btn("X##close", Normal, ImVec2(closeW, closeW * 0.85f))) { if (H->onClose) H->onClose(); }
        Tooltip(H->openKey.empty() ? std::string(TR("Close")) : Fmt(TR("Close (%s)"), H->openKey.c_str()));
    }
    // the status line
    Font f(FR(), 13.5f);
    std::string status;
    if (!M.GameDirError().empty()) status = M.GameDirError();
    else {
        status = !li.installed ? std::string(TR("Loader NOT INSTALLED")) : li.isForeman ? "Foreman " + li.version : Fmt(TR("%s %s (not Foreman)"), li.name.c_str(), li.version.c_str());
        if (!li.gameBuild.empty()) status += Fmt(TR("  ·  Game %s %s"), li.gameVersion.c_str(), li.gameBuild.c_str()) + (li.steamBranch.empty() ? "" : " (" + li.steamBranch + ")");
        auto mods = M.Library().Mods();
        int on = 0; for (auto& m : mods) if (!m.system && m.enabled()) on++;
        status += Fmt(TRN("  ·  %d mod on", "  ·  %d mods on", on), on);
        if (M.CheckingUpdates()) status += TR("  ·  checking for updates...");
        else if (M.LastUpdateCheck()) status += Fmt(TR("  ·  updates checked %s"), FormatAgo(M.LastUpdateCheck()).c_str());
    }
    Colored(!M.GameDirError().empty() || !li.installed ? kRed : kMuted, status.c_str());
    if (!li.installed && M.GameDirError().empty() && ImGui::IsItemClicked()) S.tab = 3;
    if (!li.installed && M.GameDirError().empty()) Tooltip("Click: the Mod Loader tab, to repair or install it.");
}

void DrawTabs() {
    Manager& M = Manager::Get();
    auto mods = M.Library().Mods();
    auto jobs = M.Jobs();
    int updates = 0, active = 0;
    for (auto& m : mods) if (m.update == UpdateState::Available) updates++;
    for (auto& j : jobs) if (j.active()) active++;
    auto games = M.Library().GameMods();
    int gameCount = (int)std::count_if(games.begin(), games.end(), [](const GameMod& g) { return g.source != GameMod::Foreman; });
    std::string names[5] = {TR("BROWSE NEXUS"), Fmt(TR("INSTALLED (%d)"), gameCount + (int)std::count_if(mods.begin(), mods.end(), [](const ModEntry& m) { return !m.system; })),
                            active ? Fmt(TR("DOWNLOADS (%d)"), active) : std::string(TR("DOWNLOADS")), TR("MOD LOADER"), TR("SETTINGS")};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 start = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    for (int i = 0; i < 5; i++) {
        if (i) ImGui::SameLine(0, 22 * K());
        Font f(FK(), 15.0f);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec2 ts = ImGui::CalcTextSize(names[i].c_str());
        ImGui::PushID(i);
        bool click = ImGui::InvisibleButton("tab", ImVec2(ts.x, ts.y + 10 * K()));
        bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        dl->AddText(ImVec2(p.x, p.y + 2 * K()), S.tab == i ? kInk : (hov ? kInk : kMuted), names[i].c_str());
        if (S.tab == i) dl->AddRectFilled(ImVec2(p.x, p.y + ts.y + 6 * K()), ImVec2(p.x + ts.x, p.y + ts.y + 9 * K()), kRed);
        if (i == 1 && updates) {
            std::string b = Fmt("%d", updates);
            ImVec2 bs = ImGui::CalcTextSize(b.c_str());
            ImVec2 c(p.x + ts.x + 4 * K(), p.y - 2 * K());
            dl->AddRectFilled(c, ImVec2(c.x + bs.x + 8 * K(), c.y + bs.y + 2 * K()), kRed);
            dl->AddText(ImVec2(c.x + 4 * K(), c.y + 1 * K()), IM_COL32(250, 242, 220, 255), b.c_str());
        }
        if (click) S.tab = i;
    }
    dl->AddLine(ImVec2(start.x, ImGui::GetCursorScreenPos().y), ImVec2(start.x + w, ImGui::GetCursorScreenPos().y), A(kRule, 0.8f), std::max(1.0f, K()));
    ImGui::Dummy(ImVec2(1, 6 * K()));
}

// The language's letters must be in the game's font, or the text shows as boxes: then Foreman stays in English.
void CheckLanguageFont() {
    static std::string checked;
    std::string sample = i18n::Sample(), lang = i18n::Current();
    if (sample.empty() || lang == checked) return;
    checked = lang;
    ImFont* font = FR();
    std::wstring w = W(sample);
    bool any = false;
    for (wchar_t c : w) if (c > 127 && font->IsGlyphInFont((ImWchar)c)) { any = true; break; }
    if (!any) { i18n::UseEnglish(true); checked.clear(); }
}

bool NeedsRestart() {
    Manager& M = Manager::Get();
    if (!M.GameRunning()) return false;
    if (M.Library().HasPending() || S.restartHint) return true;
    for (auto& j : M.Jobs()) if (j.state == JobState::Done && j.needsRestart) return true;
    return false;
}

// "Foreman by" and the Finepoint Interactive logo, a link to finepointinteractive.com (the only place the name shows)
float FooterCredit(float rightEdge) {
    float k = K();
    float logoH = std::floor(22 * k), logoW = std::floor(logoH * 556.0f / 120.0f);
    ImVec2 sz;
    ImTextureData* t = H->logoPath.empty() ? nullptr : g_tex.Get("file:" + H->logoPath, 556, 120, &sz);
    float textW;
    { Font f(FR(), 13.0f); textW = ImGui::CalcTextSize("Foreman by").x; }
    float w = textW + 8 * k + (t ? logoW : 0);
    if (!t) { Font f(FB(), 13.0f); w = textW + 8 * k + ImGui::CalcTextSize("Finepoint Interactive").x; }
    float x = rightEdge - w;
    ImGui::SameLine(x);
    float y0 = ImGui::GetCursorPosY();
    { Font f(FR(), 13.0f); ImGui::SetCursorPosY(y0 + 4 * k); Colored(kMuted, "Foreman by"); }
    ImGui::SameLine(0, 8 * k);
    ImGui::SetCursorPosY(y0);
    bool click;
    if (t) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        click = ImGui::InvisibleButton("##finepoint", ImVec2(logoW, logoH));
        ImGui::GetWindowDrawList()->AddImage(t->GetTexRef(), p, ImVec2(p.x + logoW, p.y + logoH), ImVec2(0, 0), ImVec2(1, 1),
                                             ImGui::IsItemHovered() ? IM_COL32(178, 59, 40, 255) : IM_COL32(255, 255, 255, 255));
    } else {
        Font f(FB(), 13.0f);
        ImGui::SetCursorPosY(y0 + 4 * k);
        ImGui::PushStyleColor(ImGuiCol_TextLink, V(kInk));
        click = ImGui::TextLink("Finepoint Interactive");
        ImGui::PopStyleColor();
    }
    Tooltip("finepointinteractive.com");
    if (click) OpenUrl("https://finepointinteractive.com");
    return w;
}

void DrawFooter() {
    Manager& M = Manager::Get();
    Rule(0.6f);
    Font f(FR(), 14.0f);
    if (NeedsRestart()) {
        auto pend = M.Library().Pending();
        std::string t = TR("Changes are ready: they take effect when the game restarts.");
        if (!pend.empty()) t += Fmt(TR(" (%d go in at the next start.)"), (int)pend.size());
        Colored(kRed, t.c_str());
        float credit = FooterCredit(ImGui::GetWindowContentRegionMax().x);
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - credit - 150 * K());
        if (Btn("QUIT GAME", Primary, ImVec2(130 * K(), 0))) M.QuitGame();
        Tooltip("Closes Dirt Town. Start it again from Steam: Foreman puts the changes in before any mod loads.");
    } else {
        Colored(kMuted, "Installs and updates load at the next game start. Settings changes apply at once.");
        FooterCredit(ImGui::GetWindowContentRegionMax().x);
    }
}

void DrawToasts(ImVec2 winPos, ImVec2 winSize) {
    Manager& M = Manager::Get();
    for (auto& t : M.Toasts(S.lastToast)) {
        S.lastToast = t.id;
        S.toasts.push_back({t.text, t.level, ImGui::GetTime() + (t.level >= 2 ? 8.0 : 5.0)});
    }
    double now = ImGui::GetTime();
    S.toasts.erase(std::remove_if(S.toasts.begin(), S.toasts.end(), [&](const UiState::Shown& s) { return s.until < now; }), S.toasts.end());
    if (S.toasts.size() > 4) S.toasts.erase(S.toasts.begin(), S.toasts.end() - 4);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float y = winPos.y + 70 * K();
    Font f(FB(), 14.0f);
    float maxW = 420 * K();
    for (auto& t : S.toasts) {
        ImVec2 ts = ImGui::CalcTextSize(t.text.c_str(), nullptr, false, maxW);
        float w = ts.x + 24 * K(), h = ts.y + 16 * K();
        float x = winPos.x + winSize.x - w - 18 * K();
        ImU32 edge = t.level == 1 ? kGreen : t.level == 2 ? kAmber : t.level == 3 ? kRed : kInk;
        dl->AddRectFilled(ImVec2(x + 3 * K(), y + 4 * K()), ImVec2(x + w + 3 * K(), y + h + 4 * K()), IM_COL32(0, 0, 0, 40));
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), kPaperTop, kPaperTop, kPaperBot, kPaperBot);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 5 * K(), y + h), edge);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), A(kInk, 0.6f), 0, 0, std::max(1.0f, K()));
        dl->AddText(nullptr, 0.0f, ImVec2(x + 14 * K(), y + 8 * K()), kInk, t.text.c_str(), nullptr, maxW);
        y += h + 8 * K();
    }
}

// ================================================================================================ browse
void InstallButtonFor(int modId, const std::map<int, InstalledInfo>& inst, const std::vector<Job>& jobs, float width, bool small) {
    Manager& M = Manager::Get();
    const Job* j = ActiveJobFor(jobs, modId);
    if (modId == kLoaderNexusId && !j && M.Library().Loader().chainedMlVersion.empty() && !inst.count(modId)) {
        // not running alongside Foreman yet: only needed for mods made for its version 2.4 or newer
        if (Btn(small ? "ADD" : "RUN ALONGSIDE", Normal, ImVec2(width, 0))) M.Install(modId, 0);
        Tooltip("Foreman's own loader runs mods made for the Dirt Town Mod Loader up to 2.3. Mods made for 2.4 and newer (Luau "
                "libraries, site edits) need the real one: Foreman installs it to run alongside itself and keeps its manager "
                "and F10 spawner. Foreman does this by itself when you install such a mod.");
        return;
    }
    ImGui::PushID(modId);
    if (j) {
        if (j->state == JobState::WaitingForBrowser) {
            if (Btn("OPEN NEXUS PAGE", Normal, ImVec2(width, 0))) M.OpenDownloadPage(j->id);
            Tooltip("Click \"Manual download\" on the page; Foreman installs the file when your browser has saved it.");
        } else JobInline(*j, width);
    } else {
        auto it = inst.find(modId);
        if (it != inst.end() && it->second.update) {
            if (Btn(small ? "UPDATE" : "UPDATE NOW", Primary, ImVec2(width, 0))) M.Install(modId, 0, true);
        } else if (it != inst.end()) {
            if (Btn("REINSTALL", Normal, ImVec2(width, 0))) M.Install(modId, 0, true);
            Tooltip(std::string(TR("Installed")) + (it->second.version.empty() ? std::string() : " (" + it->second.version + ")") + ". " + TR("Download it again and replace the installed copy."));
        } else {
            if (Btn("INSTALL", Primary, ImVec2(width, 0))) M.Install(modId, 0);
            Tooltip("Opens the mod's Nexus page: click \"Manual download\" there and Foreman installs the file your browser saves.");
        }
    }
    ImGui::PopID();
}

void DrawModCard(const nexus::ModSummary& m, const std::map<int, InstalledInfo>& inst, const std::vector<Job>& jobs) {
    float k = K();
    float h = 104 * k;
    ImGui::PushID(m.modId);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    bool selected = S.selectedNexus == m.modId;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetNextItemAllowOverlap();   // the buttons drawn on top of it take their own clicks
    ImGui::InvisibleButton("card", ImVec2(w, h));
    bool hov = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) S.selectedNexus = m.modId;
    if (selected) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), A(kInk, 0.09f));
    else if (hov) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), A(kInk, 0.05f));
    if (selected) dl->AddRectFilled(p, ImVec2(p.x + 4 * k, p.y + h), kRed);
    ImVec2 after = ImGui::GetCursorScreenPos();

    // picture
    ImGui::SetCursorScreenPos(ImVec2(p.x + 10 * k, p.y + 8 * k));
    WebImage(m.thumbnailUrl, ImVec2(155 * k, 88 * k), 400, 225);
    // text
    float tx = p.x + 178 * k, tw = w - 178 * k - 130 * k;
    ImGui::SetCursorScreenPos(ImVec2(tx, p.y + 6 * k));
    ImGui::PushClipRect(ImVec2(tx, p.y), ImVec2(tx + tw, p.y + h), true);
    {
        Font f(FB(), 16.5f);
        ImGui::TextUnformatted(m.name.c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(tx, ImGui::GetCursorScreenPos().y));
    {
        Font f(FR(), 13.0f);
        Colored(kMuted, Fmt(TR("by %s  ·  v%s  ·  updated %s"), m.author.empty() ? m.uploader.c_str() : m.author.c_str(), m.version.c_str(), FormatAgo(m.updatedAt).c_str()).c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(tx, ImGui::GetCursorScreenPos().y + 2 * k));
    {
        Font f(FR(), 14.0f);
        float y0 = ImGui::GetCursorScreenPos().y;
        for (auto& l : WrapLines(m.summary, tw - 8 * k, 3)) {
            ImGui::SetCursorScreenPos(ImVec2(tx, y0));
            Colored(kInk, l.c_str());
            y0 = ImGui::GetCursorScreenPos().y;
        }
    }
    ImGui::PopClipRect();
    // right column: stats, badge, button
    float rx = p.x + w - 122 * k;
    ImGui::SetCursorScreenPos(ImVec2(rx, p.y + 8 * k));
    {
        Font f(FB(), 13.0f);
        Colored(kInk, Fmt(TR("%s downloads"), FormatCount(m.downloads).c_str()).c_str());
        ImGui::SetCursorScreenPos(ImVec2(rx, ImGui::GetCursorScreenPos().y));
        Colored(kInk, Fmt(TR("%s endorsements"), FormatCount(m.endorsements).c_str()).c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(rx, ImGui::GetCursorScreenPos().y + 3 * k));
    auto it = inst.find(m.modId);
    if (it != inst.end()) {
        if (it->second.update) Chip("UPDATE", kRed, true);
        else if (it->second.guess) { Chip("INSTALLED?", kAmber); Tooltip(Fmt(TR("A mod in your mods folder (%s) looks like this one. Link it on the Installed tab to get its updates."), it->second.folder.c_str())); }
        else Chip("INSTALLED", kGreen);
    } else if (m.modId == kLoaderNexusId) {
        if (!Manager::Get().Library().Loader().chainedMlVersion.empty()) Chip("ALONGSIDE FOREMAN", kGreen);
        else Chip("FOREMAN DOES THIS", kGreen);
    }
    else ImGui::Dummy(ImVec2(1, 18 * k));
    ImGui::SetCursorScreenPos(ImVec2(rx, p.y + h - 32 * k));
    InstallButtonFor(m.modId, inst, jobs, 112 * k, true);
    ImGui::SetCursorScreenPos(after);
    dl->AddLine(ImVec2(p.x, p.y + h), ImVec2(p.x + w, p.y + h), A(kRule, 0.5f), std::max(1.0f, k));
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::PopID();
}

void DrawModDetail(int modId, const std::map<int, InstalledInfo>& inst, const std::vector<Job>& jobs) {
    Manager& M = Manager::Get();
    float k = K();
    DetailState d = M.Detail(modId);
    nexus::ModSummary sum;
    bool have = M.FindNexusMod(modId, sum);
    if (d.loaded) sum = d.mod, have = true;
    if (!have) {
        if (d.loading) { Spinner(12 * k); ImGui::SameLine(); Colored(kMuted, "Loading..."); }
        else ColoredWrapped(kRed, d.error.empty() ? "Could not load this mod." : d.error);
        return;
    }
    float w = ImGui::GetContentRegionAvail().x;
    WebImage(sum.pictureUrl.empty() ? sum.thumbnailUrl : sum.pictureUrl, ImVec2(w, std::min(w * 9.0f / 16.0f, 300 * k)), 960, 540);
    ImGui::Dummy(ImVec2(1, 4 * k));
    {
        Font f(FK(), 22.0f);
        ColoredWrapped(kInk, sum.name);
    }
    {
        Font f(FR(), 13.5f);
        Colored(kMuted, Fmt(TR("by %s  ·  version %s  ·  %s downloads  ·  %s endorsements"), (sum.author.empty() ? sum.uploader : sum.author).c_str(),
                            sum.version.c_str(), FormatCount(sum.downloads).c_str(), FormatCount(sum.endorsements).c_str()).c_str());
        Colored(kMuted, Fmt(TR("Added %s  ·  updated %s  ·  %s"), FormatDate(sum.createdAt).c_str(), FormatAgo(sum.updatedAt).c_str(), sum.category.c_str()).c_str());
    }
    ImGui::Dummy(ImVec2(1, 4 * k));
    InstallButtonFor(modId, inst, jobs, 150 * k, false);
    ImGui::SameLine();
    if (Btn("OPEN ON NEXUS", Normal)) OpenUrl(nexus::ModPage(modId));
    auto it = inst.find(modId);
    if (it != inst.end()) {
        ImGui::SameLine();
        if (Btn("SHOW INSTALLED", Subtle)) { S.tab = 1; S.selectedFolder = it->second.folder; }
    }
    if (it != inst.end()) {
        Font f(FB(), 13.5f);
        if (it->second.update) Colored(kRed, Fmt(TR("Update available. You have %s."), it->second.version.c_str()).c_str());
        else Colored(kGreen, (std::string(TR("Installed and up to date")) + (it->second.version.empty() ? std::string(".") : " (" + it->second.version + ").")).c_str());
    }
    ImGui::Dummy(ImVec2(1, 6 * k));

    // requirements
    auto mods = M.Library().Mods();
    std::vector<std::pair<int, std::string>> reqs;
    for (auto& r : d.mod.requirements) if (r.modId && !r.external) reqs.push_back({r.modId, r.name});
    for (int id : RequiredModsFromDescription(d.mod.descriptionBBCode, modId)) {
        bool dup = false; for (auto& r : reqs) if (r.first == id) dup = true;
        nexus::ModSummary s2;
        if (!dup) reqs.push_back({id, M.FindNexusMod(id, s2) ? s2.name : Fmt(TR("Nexus mod %d"), id)});
    }
    bool needsLoader = modId != kLoaderNexusId;
    for (auto& r : reqs) if (r.first == kLoaderNexusId) needsLoader = false;
    if (needsLoader) reqs.insert(reqs.begin(), {kLoaderNexusId, "A mod loader"});
    std::vector<int> mentioned;
    for (int id : d.mod.mentionedModIds) {
        bool dup = id == kLoaderNexusId;
        for (auto& r : reqs) if (r.first == id) dup = true;
        if (!dup) mentioned.push_back(id);
    }
    {
        Font f(FK(), 14.0f);
        ImGui::TextUnformatted(TR("REQUIREMENTS"));
    }
    for (auto& r : reqs) {
        ImGui::PushID(r.first);
        bool ok = inst.count(r.first) > 0 || (r.first == kLoaderNexusId && M.Library().Loader().isOurLoader);
        Font f(FR(), 14.5f);
        Colored(ok ? kGreen : kRed, ok ? "OK" : "MISSING");
        ImGui::SameLine(60 * k);
        ImGui::TextUnformatted(r.second.c_str());
        if (r.first == kLoaderNexusId) {
            ImGui::SameLine();
            Colored(kMuted, M.Library().Loader().chainedMlVersion.empty() ? "(Foreman runs it; mods made for its 2.4 or newer bring it in alongside Foreman)"
                                                                          : "(it runs alongside Foreman)");
        }
        if (!ok) { ImGui::SameLine(); if (Btn("INSTALL", Primary)) M.Install(r.first, 0); }
        ImGui::PopID();
    }
    if (!mentioned.empty()) {
        Font f(FR(), 13.5f);
        Colored(kMuted, "Also linked from its description (may be needed):");
        for (int id : mentioned) {
            ImGui::PushID(id + 1000000);
            nexus::ModSummary s2;
            std::string name = M.FindNexusMod(id, s2) ? s2.name : Fmt(TR("Nexus mod %d"), id);
            bool ok = inst.count(id) > 0;
            Colored(ok ? kGreen : kAmber, ok ? "OK" : "--");
            ImGui::SameLine(60 * k);
            ImGui::PushStyleColor(ImGuiCol_TextLink, V(kBlue));
            if (ImGui::TextLink(name.c_str())) S.selectedNexus = id;
            ImGui::PopStyleColor();
            if (!ok) { ImGui::SameLine(); if (Btn("INSTALL", Normal)) M.Install(id, 0); }
            ImGui::PopID();
        }
    }
    ImGui::Dummy(ImVec2(1, 6 * k));

    // files
    {
        Font f(FK(), 14.0f);
        ImGui::TextUnformatted(TR("FILES"));
    }
    if (d.filesLoading && d.files.empty()) { Spinner(9 * k); }
    bool showOld = false;
    static std::set<int> showOldFor;
    showOld = showOldFor.count(modId) > 0;
    int hidden = 0;
    for (auto& f : d.files) {
        if (!f.isCurrent() && !showOld) { hidden++; continue; }
        ImGui::PushID(f.fileId);
        Rule(0.3f);
        {
            Font fn(FB(), 14.5f);
            ImGui::TextUnformatted((f.name + "  " + f.version).c_str());
        }
        ImGui::SameLine();
        Chip(f.category.c_str(), f.categoryId == 1 ? kInk : f.isCurrent() ? kBlue : kMuted);
        if (f.primary) { ImGui::SameLine(); Chip("PRIMARY", kRed); }
        {
            Font fn(FR(), 13.0f);
            Colored(kMuted, Fmt("%s  ·  %s", FormatDate(f.date).c_str(), FormatSize(f.sizeBytes).c_str()).c_str());
            if (!f.description.empty()) ColoredWrapped(kInk, BBCodeToPlain(f.description), 0, 6);
        }
        if (!ActiveJobFor(jobs, modId)) {
            if (Btn("INSTALL THIS FILE", f.isCurrent() ? Normal : Subtle)) M.Install(modId, f.fileId, inst.count(modId) > 0);
        }
        ImGui::PopID();
    }
    if (hidden) {
        if (Btn(Fmt(TRN("Show %d older file", "Show %d older files", hidden), hidden).c_str(), Subtle)) showOldFor.insert(modId);
    }
    ImGui::Dummy(ImVec2(1, 6 * k));
    {
        Font f(FK(), 14.0f);
        ImGui::TextUnformatted(TR("DESCRIPTION"));
    }
    if (d.loading && !d.loaded) Spinner(9 * k);
    else {
        auto c = S.descCache.find(modId);
        if (c == S.descCache.end()) c = S.descCache.emplace(modId, ParseBBCode(d.mod.descriptionBBCode)).first;
        RichText(c->second);
    }
    ImGui::Dummy(ImVec2(1, 12 * k));
}

void DrawBrowse() {
    Manager& M = Manager::Get();
    float k = K();
    BrowseState b = M.Browse();
    auto mods = M.Library().Mods();
    auto inst = InstalledByNexusId(mods);
    auto jobs = M.Jobs();

    // toolbar
    {
        Font f(FR(), 15.0f);
        ImGui::SetNextItemWidth(320 * k);
        bool enter = ImGui::InputTextWithHint("##search", TR("Search Dirt Town mods..."), S.search, sizeof S.search, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsItemEdited()) S.searchEditTime = ImGui::GetTime();
        bool debounce = S.searchEditTime > 0 && ImGui::GetTime() - S.searchEditTime > 0.5;
        if ((enter || debounce) && strcmp(S.search, S.lastSearch) != 0) {
            strcpy_s(S.lastSearch, S.search);
            nexus::SearchQuery q = b.query;
            q.text = Trim(S.search);
            if (!q.text.empty() && q.sort == nexus::Sort::Endorsements && b.query.text.empty()) q.sort = nexus::Sort::Relevance;
            if (q.text.empty() && q.sort == nexus::Sort::Relevance) q.sort = nexus::Sort::Endorsements;
            M.Search(q);
            S.searchEditTime = 0;
        }
        ImGui::SameLine();
        const char* sorts[] = {"Most endorsed", "Most downloaded", "Recently updated", "Newest", "Name", "Best match"};
        int cur = (int)b.query.sort;
        ImGui::SetNextItemWidth(170 * k);
        if (ImGui::Combo("##sort", &cur, sorts, IM_ARRAYSIZE(sorts))) {
            nexus::SearchQuery q = b.query;
            q.sort = (nexus::Sort)cur;
            M.Search(q);
        }
        ImGui::SameLine();
        if (Btn("REFRESH")) M.Search(b.query);
        ImGui::SameLine();
        if (b.loading) { Spinner(9 * k); ImGui::SameLine(); }
        Colored(kMuted, b.error.empty() ? Fmt(TRN("%d mod on Nexus", "%d mods on Nexus", b.total), b.total).c_str() : "");
        ImGui::SameLine();
        Colored(kMuted, "Installs via the Nexus website");
    }
    if (!b.error.empty()) ColoredWrapped(kRed, Fmt(TR("Nexus Mods: %s"), b.error.c_str()));
    ImGui::Dummy(ImVec2(1, 4 * k));

    float avail = ImGui::GetContentRegionAvail().x;
    float listW = S.selectedNexus ? std::floor(avail * 0.56f) : avail;
    float h = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##list", ImVec2(listW, h), ImGuiChildFlags_None);
    if (b.mods.empty() && b.loading) {
        for (int i = 0; i < 5; i++) { Progress(-1, ImVec2(0, 3 * k)); ImGui::Dummy(ImVec2(1, 90 * k)); }
    } else if (b.mods.empty()) {
        ImGui::Dummy(ImVec2(1, 30 * k));
        Font f(FB(), 16.0f);
        Colored(kMuted, b.query.text.empty() ? "No mods to show." : "No mods match that search.");
    }
    for (auto& m : b.mods) DrawModCard(m, inst, jobs);
    if ((int)b.mods.size() < b.total) {
        ImGui::Dummy(ImVec2(1, 6 * k));
        if (b.loading) Spinner(10 * k);
        else if (Btn(Fmt(TR("LOAD MORE (%d of %d)"), (int)b.mods.size(), b.total).c_str(), Normal, ImVec2(-1, 0))) M.LoadMore();
        // load the next page as the list nears its end
        if (!b.loading && ImGui::GetScrollY() > 0 && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 150 * k) M.LoadMore();
    }
    ImGui::EndChild();
    if (S.selectedNexus) {
        ImGui::SameLine(0, 12 * k);
        ImGui::BeginChild("##detail", ImVec2(0, h), ImGuiChildFlags_None);
        if (Btn("< CLOSE", Subtle)) S.selectedNexus = 0;
        if (S.selectedNexus) DrawModDetail(S.selectedNexus, inst, jobs);
        ImGui::EndChild();
    }
}

// ================================================================================================ installed
const char* UpdateText(const ModEntry& m, ImU32& c) {
    switch (m.update) {
        case UpdateState::UpToDate: c = kGreen; return "Up to date";
        case UpdateState::Available: c = kRed; return "Update available";
        case UpdateState::Checking: c = kMuted; return "Checking...";
        case UpdateState::Updating: c = kAmber; return "Updating...";
        case UpdateState::Failed: c = kAmber; return "Check failed";
        case UpdateState::NotLinked: c = kMuted; return "Not from Nexus";
        default: c = kMuted; return m.linked ? "Not checked yet" : "Not from Nexus";
    }
}

void DrawIniEditor(const ModEntry& m) {
    float k = K();
    int64_t gen = Manager::Get().Library().ScanGeneration();
    if (S.iniFolder != m.folder || S.iniGen < 0 || gen - S.iniGen > 20) {
        S.iniFolder = m.folder;
        S.ini = ModLibrary::ReadIni(m.configIni);
        S.iniGen = gen;
    }
    {
        Font f(FK(), 14.0f);
        ImGui::TextUnformatted(TR("SETTINGS"));
    }
    {
        Font f(FR(), 13.0f);
        Colored(kMuted, ("mod_configs\\" + m.folder + ".ini  ·  " + TR("saved at once; the game picks it up within a second")).c_str());
    }
    Font f(FR(), 14.5f);
    for (auto& s : S.ini) {
        ImGui::PushID(s.key.c_str());
        std::string id = m.folder + "\x01" + s.key;
        auto it = S.iniEdits.find(id);
        if (it == S.iniEdits.end()) it = S.iniEdits.emplace(id, s.value).first;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(s.key.c_str());
        if (!s.help.empty()) Tooltip(s.help);
        ImGui::SameLine(std::max(200 * k, ImGui::GetContentRegionAvail().x * 0.42f));
        char buf[256];
        strncpy_s(buf, it->second.c_str(), _TRUNCATE);
        bool isBool = s.value == "true" || s.value == "false";
        if (isBool) {
            bool v = it->second == "true";
            if (ImGui::Checkbox("##b", &v)) {
                it->second = v ? "true" : "false";
                ModLibrary::WriteIniValue(m.configIni, s.key, it->second);
                s.value = it->second;
            }
        } else {
            ImGui::SetNextItemWidth(std::min(220 * k, ImGui::GetContentRegionAvail().x - 70 * k));
            if (ImGui::InputText("##v", buf, sizeof buf)) it->second = buf;
            bool changed = it->second != s.value;
            if (ImGui::IsItemDeactivatedAfterEdit() && changed) {
                ModLibrary::WriteIniValue(m.configIni, s.key, it->second);
                s.value = it->second;
                Manager::Get().Notify(1, m.displayName() + ": " + s.key + " = " + it->second);
            }
            if (changed) { ImGui::SameLine(); Colored(kAmber, "edited"); }
        }
        if (!s.help.empty()) {
            Font fh(FR(), 12.5f);
            ImGui::Indent(10 * k);
            ColoredWrapped(kMuted, s.help);
            ImGui::Unindent(10 * k);
        }
        ImGui::PopID();
    }
    if (Btn("OPEN THE FILE")) OpenFile(m.configIni);
}

void DrawInstalledDetail(const ModEntry& m) {
    Manager& M = Manager::Get();
    float k = K();
    {
        Font f(FK(), 22.0f);
        ColoredWrapped(kInk, m.displayName());
    }
    {
        Font f(FR(), 13.5f);
        std::string meta = m.version.empty() ? "" : Fmt(TR("version %s"), m.version.c_str());
        if (!m.author.empty()) meta += Fmt(TR(meta.empty() ? "by %s" : "  ·  by %s"), m.author.c_str());
        meta += (meta.empty() ? "" : "  ·  ") + FormatSize(m.sizeBytes);
        if (!m.loaderVersion.empty()) meta += Fmt(TR("  ·  needs loader %s"), m.loaderVersion.c_str());
        Colored(kMuted, meta.c_str());
        Colored(kMuted, ("mods\\" + m.diskName).c_str());
    }
    ImGui::Dummy(ImVec2(1, 4 * k));
    if (!m.description.empty()) { Font f(FR(), 15.0f); Wrapped(m.description); ImGui::Dummy(ImVec2(1, 4 * k)); }

    // what it adds
    {
        if (m.hasDll) { Chip("CODE", kInk); ImGui::SameLine(); }
        if (m.hasSites) { Chip("MAP", kInk); ImGui::SameLine(); }
        if (m.catalogRows || m.hasMachines) { Chip("MACHINES", kInk); ImGui::SameLine(); }
        if (m.hasOverride || !m.servedFiles.empty()) { Chip("GAME FILES", kInk); ImGui::SameLine(); }
        if (m.hasOfficial) { Chip("OFFICIAL FORMAT", kInk); ImGui::SameLine(); }
        if (m.isZip) { Chip("ZIP", kInk); ImGui::SameLine(); }
        ImGui::NewLine();
    }
    // status
    Font f(FR(), 14.5f);
    if (!m.problem.empty()) ColoredWrapped(kRed, m.problem);
    if (!m.logStatus.empty()) {
        ImU32 c = m.logLevel == 3 ? kRed : m.logLevel == 1 ? kGreen : kMuted;
        ColoredWrapped(c, Fmt(TR("Last game start: %s"), m.logStatus.c_str()));
    }
    if (!m.conflictsWith.empty()) {
        std::string t = Fmt(TRN("%d game file also comes from: ", "%d game files also come from: ", m.conflictFiles), m.conflictFiles);
        for (size_t i = 0; i < m.conflictsWith.size(); i++) t += (i ? ", " : "") + m.conflictsWith[i];
        t += m.winsConflicts ? ". This mod's copy is used." : ". The other mod's copy is used.";
        ColoredWrapped(kAmber, t);
    }
    ImGui::Dummy(ImVec2(1, 6 * k));

    // actions
    if (!m.system) {
        if (Btn(m.enabled() ? "SWITCH OFF" : "SWITCH ON", m.enabled() ? Normal : Good)) {
            M.SetEnabled(m.folder, !m.enabled());
            if (M.GameRunning()) S.restartHint = true;
        }
        ImGui::SameLine();
    }
    if (Btn("OPEN FOLDER")) OpenFolder(m.path, m.isZip);
    if (!m.readme.empty()) { ImGui::SameLine(); if (Btn("README")) OpenFile(m.readme); }
    if (!m.system) {
        ImGui::SameLine();
        if (Btn("UNINSTALL", Danger)) {
            if (M.GetSettings().confirmUninstall) S.confirmUninstall = m.folder;
            else { M.Uninstall(m.folder); S.selectedFolder.clear(); if (M.GameRunning()) S.restartHint = true; }
        }
    }
    ImGui::Dummy(ImVec2(1, 8 * k));

    // Nexus
    {
        Font fh(FK(), 14.0f);
        ImGui::TextUnformatted(TR("NEXUS MODS"));
    }
    if (m.linked) {
        nexus::ModSummary s;
        std::string name = M.FindNexusMod(m.nexus.modId, s) ? s.name : (m.nexus.modName.empty() ? Fmt("mod %d", m.nexus.modId) : m.nexus.modName);
        ImGui::PushStyleColor(ImGuiCol_TextLink, V(kBlue));
        if (ImGui::TextLink((name + Fmt("  (#%d)", m.nexus.modId)).c_str())) { S.tab = 0; S.selectedNexus = m.nexus.modId; }
        ImGui::PopStyleColor();
        std::string inst = m.nexus.fileId ? Fmt(TR("Installed file: %s %s, %s"), m.nexus.fileName.c_str(), m.nexus.version.c_str(), FormatAgo(m.nexus.installedAt).c_str())
                                          : "Linked by hand: the installed file is not known yet.";
        Colored(kMuted, inst.c_str());
        ImU32 c;
        const char* ut = UpdateText(m, c);
        std::string line = TR(ut);
        if (m.update == UpdateState::Available && !m.latestVersion.empty()) line += ": " + m.latestVersion;
        if (m.update == UpdateState::UpToDate && !m.latestVersion.empty()) line += Fmt(TR(" (%s on Nexus)"), m.latestVersion.c_str());
        if (m.update == UpdateState::Failed) line += ": " + m.updateError;
        Colored(c, line.c_str());
        auto jobs = M.Jobs();
        const Job* j = ActiveJobFor(jobs, m.nexus.modId);
        if (j) JobInline(*j, 260 * k);
        else if (m.update == UpdateState::Available) { if (Btn("UPDATE NOW", Primary)) M.UpdateMod(m.folder); ImGui::SameLine(); }
        if (!j) {
            if (Btn("CHECK NOW")) M.CheckForUpdates(true);
            ImGui::SameLine();
            if (Btn("OPEN ON NEXUS")) OpenUrl(nexus::ModPage(m.nexus.modId));
        }
        if (!m.system) { if (Btn("UNLINK", Subtle)) M.LinkMod(m.folder, 0); }
    } else {
        Colored(kMuted, "Not linked to a Nexus Mods page, so it cannot be updated from here.");
        if (m.suggestedNexusId) {
            nexus::ModSummary s;
            if (M.FindNexusMod(m.suggestedNexusId, s)) {
                Wrapped(Fmt(TR("This looks like \"%s\" by %s on Nexus."), s.name.c_str(), (s.author.empty() ? s.uploader : s.author).c_str()));
                if (Btn("YES, LINK IT", Good)) M.LinkMod(m.folder, m.suggestedNexusId);
                ImGui::SameLine();
            }
        }
        ImGui::SetNextItemWidth(150 * k);
        ImGui::InputTextWithHint("##link", TR("Nexus mod id or URL"), S.linkId, sizeof S.linkId);
        ImGui::SameLine();
        if (Btn("LINK")) {
            std::string t = S.linkId;
            size_t p = t.find("/mods/");
            int id = atoi(p != std::string::npos ? t.c_str() + p + 6 : t.c_str());
            if (id > 0) { M.LinkMod(m.folder, id); S.linkId[0] = 0; }
        }
    }
    ImGui::Dummy(ImVec2(1, 8 * k));
    if (!m.configIni.empty()) { DrawIniEditor(m); ImGui::Dummy(ImVec2(1, 8 * k)); }
    if (!m.logLines.empty()) {
        Font fh(FK(), 14.0f);
        ImGui::TextUnformatted(TR("FROM THE LOADER'S LOG"));
        Font fm(FM(), 12.5f);
        for (auto& l : m.logLines) ColoredWrapped(kInk, l);
    }
    ImGui::Dummy(ImVec2(1, 12 * k));
}

// ---- share codes
void DrawShareWindows() {
    Manager& M = Manager::Get();
    float k = K();
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings;
    PackState p = M.Pack();

    if (S.shareOpen) ImGui::OpenPopup("Share my mods");
    ImGui::SetNextWindowSize(ImVec2(520 * k, 0));
    if (ImGui::BeginPopupModal("Share my mods", nullptr, fl)) {
        { Font f(FK(), 18.0f); ImGui::TextUnformatted(TR("SHARE MY MODS")); }
        Font base(FR(), 15.0f);
        if (p.state == "idle" || p.state == "failed") {
            Wrapped("A share code lists the mods you have switched on (with their Nexus pages and versions). A friend types it in "
                    "Foreman and gets the same setup. Mods not on Nexus are listed by name only.");
            ImGui::Dummy(ImVec2(1, 4 * k));
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##ptitle", TR("A name for it (optional), e.g. \"Quarry crew\""), S.packTitle, sizeof S.packTitle);
            ImGui::Checkbox(TR("Include my settings for these mods (keys and options)"), &S.packWithSettings);
            if (p.state == "failed") ColoredWrapped(kRed, p.error);
            ImGui::Dummy(ImVec2(1, 6 * k));
            if (Btn("MAKE THE CODE", Primary, ImVec2(160 * k, 0))) M.CreatePack(S.packWithSettings, Trim(S.packTitle));
            ImGui::SameLine();
            if (Btn("CANCEL", Normal, ImVec2(110 * k, 0))) { S.shareOpen = false; M.ClosePack(); ImGui::CloseCurrentPopup(); }
        } else if (p.state == "creating") {
            Spinner(9 * k); ImGui::SameLine(); Colored(kMuted, "Making the code...");
        } else {
            Wrapped("Your share code:");
            { Font f(FK(), 34.0f); Colored(kInk, p.code.c_str()); }
            std::string link = "https://finepointinteractive.com/projects/dirttown/foreman/pack/?c=" + p.code.substr(3);
            if (Btn("COPY THE CODE", Primary)) ImGui::SetClipboardText(p.code.c_str());
            ImGui::SameLine();
            if (Btn("COPY A LINK")) ImGui::SetClipboardText(link.c_str());
            ImGui::SameLine();
            if (Btn("OPEN THE PAGE", Subtle)) OpenUrl(link);
            ColoredWrapped(kMuted, "Anyone with the code can see the list. Post the link in Discord: the page shows the mods and how to use the code.");
            ImGui::Dummy(ImVec2(1, 6 * k));
            if (Btn("DONE", Normal, ImVec2(110 * k, 0))) { S.shareOpen = false; M.ClosePack(); ImGui::CloseCurrentPopup(); }
        }
        base.Pop();
        ImGui::EndPopup();
    }

    if (S.useOpen) ImGui::OpenPopup("Use a share code");
    ImGui::SetNextWindowSize(ImVec2(640 * k, 0));
    if (ImGui::BeginPopupModal("Use a share code", nullptr, fl)) {
        { Font f(FK(), 18.0f); ImGui::TextUnformatted(TR("USE A SHARE CODE")); }
        Font base(FR(), 15.0f);
        bool ready = p.state == "ready" || p.state == "applying" || p.state == "applied";
        if (!ready) {
            ImGui::SetNextItemWidth(220 * k);
            bool enter = ImGui::InputTextWithHint("##pcode", TR("FM-XXXXXX"), S.packCode, sizeof S.packCode, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
            ImGui::SameLine();
            if ((Btn("LOOK IT UP", Primary) || enter) && S.packCode[0]) M.LoadPack(S.packCode);
            if (p.state == "loading") { Spinner(9 * k); ImGui::SameLine(); Colored(kMuted, "Reading the code..."); }
            if (p.state == "failed") ColoredWrapped(kRed, p.error);
            ImGui::Dummy(ImVec2(1, 6 * k));
            if (Btn("CANCEL", Normal, ImVec2(110 * k, 0))) { S.useOpen = false; M.ClosePack(); ImGui::CloseCurrentPopup(); }
        } else {
            int missing = 0, other = 0, off = 0, notNexus = 0, withSettings = 0, wsMissing = 0;
            for (auto& e : p.mods) {
                if (e.workshopItem && e.status == PackEntry::Missing) { wsMissing++; continue; }
                missing += e.status == PackEntry::Missing; other += e.status == PackEntry::OtherVersion;
                off += e.status == PackEntry::HaveOff; notNexus += e.status == PackEntry::NotOnNexus; withSettings += !e.settings.empty();
            }
            { Font f(FB(), 16.0f); Colored(kInk, (p.code + (p.title.empty() ? "" : "  " + p.title)).c_str()); }
            Colored(kMuted, (Fmt(TRN("%d mod", "%d mods", p.mods.size()), (int)p.mods.size()) + (p.game.empty() ? std::string() : Fmt(TR(", made on Dirt Town %s"), p.game.c_str()))).c_str());
            ImGui::BeginChild("##plist", ImVec2(0, std::min(320 * k, (float)p.mods.size() * 30 * k + 8 * k)), ImGuiChildFlags_Borders);
            for (auto& e : p.mods) {
                ImU32 c = kGreen;
                std::string what = "you have it";
                if (e.status == PackEntry::HaveOff) { c = kAmber; what = "you have it, switched off: switches on"; }
                if (e.status == PackEntry::OtherVersion) { c = kAmber; what = Fmt(TR("you have %s: updates"), e.haveVersion.empty() ? TR("another version") : e.haveVersion.c_str()); }
                if (e.status == PackEntry::Missing) { c = kRed; what = "missing: installs"; }
                if (e.status == PackEntry::NotOnNexus) { c = kMuted; what = "not on Nexus: ask whoever shared it"; }
                if (e.workshopItem && e.status == PackEntry::Missing) { c = kRed; what = "Steam Workshop: subscribe on Steam"; }
                if (e.workshopItem && e.status == PackEntry::HaveOff) { c = kAmber; what = "you have it (Workshop), off: switches on"; }
                { Font f(FB(), 14.5f); Colored(kInk, (e.name + (e.version.empty() ? "" : "  " + e.version)).c_str()); }
                ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.55f);
                Colored(c, what.c_str());
            }
            ImGui::EndChild();
            if (p.state == "ready") {
                if (missing || wsMissing) {
                    std::string l = missing ? Fmt(TRN("Install the %d missing mod (and what it needs)", "Install the %d missing mods (and what they need)", missing), missing) : std::string();
                    if (wsMissing) l += (missing ? std::string(", ") : std::string()) + Fmt(TRN("open the Steam Workshop page of %d mod to subscribe", "open the Steam Workshop pages of %d mods to subscribe", wsMissing), wsMissing);
                    ImGui::Checkbox(l.c_str(), &S.packInstall);
                }
                if (other) ImGui::Checkbox(Fmt(TRN("Get the shared version of %d mod", "Get the shared version of %d mods", other), other).c_str(), &S.packUpdate);
                if (withSettings) ImGui::Checkbox(Fmt(TRN("Use their settings for %d mod (yours are kept as .ini.bak)", "Use their settings for %d mods (yours are kept as .ini.bak)", withSettings), withSettings).c_str(), &S.packSettings);
                if (!p.extra.empty()) ImGui::Checkbox(Fmt(TRN("Switch off my %d other mod for an exact match", "Switch off my %d other mods for an exact match", p.extra.size()), (int)p.extra.size()).c_str(), &S.packOff);
                if (notNexus) ColoredWrapped(kMuted, Fmt(TRN("%d mod is not on Nexus: Foreman cannot get it for you.", "%d mods are not on Nexus: Foreman cannot get them for you.", notNexus), notNexus));
                ColoredWrapped(kMuted, "Each download opens its Nexus page: click \"Manual download\" there and Foreman installs it.");
                ImGui::Dummy(ImVec2(1, 6 * k));
                bool any = ((missing || wsMissing) && S.packInstall) || (other && S.packUpdate) || off || (withSettings && S.packSettings) || (S.packOff && !p.extra.empty());
                if (Btn("GET THIS SETUP", Primary, ImVec2(170 * k, 0), any)) M.ApplyPack(S.packInstall, S.packUpdate, S.packOff, S.packSettings);
                ImGui::SameLine();
            } else if (p.state == "applying") {
                Spinner(9 * k); ImGui::SameLine(); Colored(kMuted, "Starting the downloads...");
            } else {
                ColoredWrapped(kGreen, "Done: follow the downloads on the Downloads tab. New mods load at the next game start.");
                if (Btn("SHOW DOWNLOADS", Primary)) { S.tab = 2; S.useOpen = false; M.ClosePack(); ImGui::CloseCurrentPopup(); }
                ImGui::SameLine();
            }
            if (Btn("CLOSE", Normal, ImVec2(110 * k, 0))) { S.useOpen = false; M.ClosePack(); ImGui::CloseCurrentPopup(); }
        }
        base.Pop();
        ImGui::EndPopup();
    }
}

// ---- the update guard's list
void DrawGuardWindow() {
    Manager& M = Manager::Get();
    float k = K();
    if (S.guardOpen) ImGui::OpenPopup("Dirt Town has updated");
    ImGui::SetNextWindowSize(ImVec2(700 * k, 0));
    if (!ImGui::BeginPopupModal("Dirt Town has updated", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) return;
    GuardState g = M.Guard();
    { Font f(FK(), 18.0f); ImGui::TextUnformatted(TR("DIRT TOWN HAS UPDATED")); }
    Font base(FR(), 15.0f);
    ColoredWrapped(kMuted, Fmt(TR("Game version %s is now %s. How your mods do on it: what other Foreman players' "
                              "last starts on this version say, and what your own last start said."), g.fromBuild.c_str(), g.toBuild.c_str()));
    if (!g.error.empty()) ColoredWrapped(kAmber, g.error);
    ImGui::BeginChild("##glist", ImVec2(0, std::min(360 * k, (float)g.rows.size() * 44 * k + 10 * k)), ImGuiChildFlags_Borders);
    int bad = 0;
    for (auto& r : g.rows) {
        bad += r.suggestOff;
        { Font f(FB(), 15.0f); Colored(r.suggestOff ? kRed : kInk, (r.name + (r.version.empty() ? "" : "  " + r.version)).c_str()); }
        std::string others = r.ok + r.fail == 0 ? std::string(TR("no reports from other players yet"))
                           : Fmt(TRN("works for %d player, fails for %d", "works for %d players, fails for %d", r.ok), r.ok, r.fail) + (r.reason.empty() ? "" : " (" + r.reason + ")");
        std::string mine = r.local.empty() ? std::string(TR("you have not started this version yet")) : Fmt(TR("your last start: %s"), r.local.c_str());
        { Font f(FR(), 13.5f); ColoredWrapped(kMuted, others + "  ·  " + mine); }
    }
    ImGui::EndChild();
    if (g.loading) { Spinner(9 * k); ImGui::SameLine(); Colored(kMuted, "Checking..."); }
    ImGui::Dummy(ImVec2(1, 6 * k));
    if (bad && Btn(Fmt(TRN("SWITCH OFF THE %d THAT FAILS", "SWITCH OFF THE %d THAT FAIL", bad), bad).c_str(), Primary)) {
        M.GuardSwitchOffFailing();
        M.DismissGuard();
        S.guardOpen = false;
        ImGui::CloseCurrentPopup();
    }
    if (bad) ImGui::SameLine();
    if (Btn("KEEP ALL AS THEY ARE", Normal)) { M.DismissGuard(); S.guardOpen = false; ImGui::CloseCurrentPopup(); }
    ImGui::SameLine();
    if (Btn("CHECK AGAIN", Subtle)) M.RefreshGuard();
    ImGui::SameLine();
    if (Btn("CLOSE", Subtle)) { S.guardOpen = false; ImGui::CloseCurrentPopup(); }
    base.Pop();
    ImGui::EndPopup();
}

// ---- the game's own mods (Steam Workshop and the player's own folder), below Foreman's on the Installed tab
static std::string JoinIds(const std::vector<std::string>& v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}
int DrawGameModRows(const std::vector<GameMod>& games, const GameFeatures& feat, const std::string& filt) {
    Manager& M = Manager::Get();
    float k = K();
    std::vector<const GameMod*> list;
    for (auto& g : games) {
        if (g.source == GameMod::Foreman) continue;   // shown as Foreman's own mod above
        if (!filt.empty() && !IContains(g.displayName(), filt) && !IContains(g.id, filt) && !IContains(g.author, filt)) continue;
        if (S.installedFilter == 1) continue;
        if (S.installedFilter == 2 && g.level != 3 && g.missing.empty()) continue;
        if (S.installedFilter == 3 && g.on) continue;
        list.push_back(&g);
    }
    if (list.empty() && !feat.workshop) return 0;
    // header
    ImGui::Dummy(ImVec2(1, 10 * k));
    {
        Font f(FK(), 14.5f);
        Colored(kInk, feat.workshop ? "STEAM WORKSHOP AND THE GAME'S MODS PAGE" : "ON THE GAME'S MODS PAGE");
    }
    if (feat.workshop) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 170 * k);
        Font f(FR(), 13.5f);
        if (Btn("BROWSE THE WORKSHOP", Subtle, ImVec2(170 * k, 0))) OpenUrl("steam://url/SteamWorkshopPage/5275590");
        Tooltip("Opens Dirt Town's Steam Workshop in Steam. Mods you subscribe to there show here after Dirt Town has copied them.");
    }
    {
        Font f(FR(), 13.5f);
        ColoredWrapped(kMuted, feat.modOff ? "Dirt Town reads these itself. Their switch is the game's own On/Off: the same as on its Mods page."
                                           : "Dirt Town reads these itself.");
    }
    ImGui::Dummy(ImVec2(1, 2 * k));
    if (list.empty()) {
        Font f(FR(), 14.0f);
        Colored(kMuted, feat.workshop ? "No Workshop mods yet. Subscribe to one on Steam and start Dirt Town." : "None.");
        return 0;
    }
    for (const GameMod* gp : list) {
        const GameMod& g = *gp;
        ImGui::PushID(g.key().c_str());
        float rowH = 58 * k;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("row", ImVec2(w, rowH));
        if (ImGui::IsItemHovered()) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH), A(kInk, 0.05f));
        ImVec2 after = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(p.x + 10 * k, p.y + 16 * k));
        if (feat.modOff) {
            bool on = g.on;
            ImGui::PushStyleColor(ImGuiCol_CheckMark, V(kRed));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, A(kPaper, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, kInk);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.0f, 1.5f * k));
            if (ImGui::Checkbox("##on", &on)) { M.SetGameModOn(g.key(), on); if (M.GameRunning()) S.restartHint = true; }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            Tooltip(on ? "On (the game's own switch). Click to switch it off." : "Off on the game's Mods page. Click to switch it on.");
        } else {
            Chip("GAME", kMuted);
        }
        float tx = p.x + 56 * k;
        ImGui::SetCursorScreenPos(ImVec2(tx, p.y + 7 * k));
        {
            Font f(FB(), 16.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, g.on ? kInk : A(kInk, 0.5f));
            ImGui::TextUnformatted(g.displayName().c_str());
            ImGui::PopStyleColor();
            ImGui::SameLine();
            Font f2(FR(), 13.0f);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2 * k);
            std::string sub = (g.version.empty() ? std::string() : "v" + g.version + "  ") + (g.author.empty() ? std::string() : Fmt(TR("by %s"), g.author.c_str()));
            Colored(kMuted, sub.c_str());
        }
        ImGui::SetCursorScreenPos(ImVec2(tx, ImGui::GetCursorScreenPos().y + 1 * k));
        {
            Font f(FR(), 13.0f);
            std::string st = g.source == GameMod::Workshop ? "Steam Workshop" : "the game's mods folder";
            ImU32 c = kMuted;
            if (g.switchWaits) { st += TR(g.on ? "  ·  switches on at the next game start" : "  ·  switches off at the next game start"); c = kAmber; }
            else if (!g.missing.empty()) { st += Fmt(TR("  ·  needs %s, which is not on"), JoinIds(g.missing).c_str()); c = kRed; }
            else if (!g.status.empty()) { st += "  ·  " + g.status; c = g.level == 3 ? kRed : g.level == 1 ? kGreen : kMuted; }
            else if (!g.on) st += "  ·  off";
            ImGui::PushClipRect(ImVec2(tx, p.y), ImVec2(p.x + w - 150 * k, p.y + rowH), true);
            Colored(c, Clip(st, 110).c_str());
            ImGui::PopClipRect();
            std::string tip = Fmt(TR("Mod id %s"), g.id.c_str()) + "  ·  " + FormatSize(g.sizeBytes) + (g.items ? "  ·  " + Fmt(TRN("%d item", "%d items", g.items), g.items) : "");
            if (!g.needIds.empty()) tip += "\n" + Fmt(TR("Needs: %s"), JoinIds(g.needIds).c_str());
            if (g.level == 3) tip += "\n" + g.status;
            Tooltip(tip);
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - 140 * k, p.y + 14 * k));
        {
            Font f(FR(), 13.5f);
            if (g.source == GameMod::Workshop && g.workshopItem) {
                if (Btn("STEAM PAGE", Normal, ImVec2(130 * k, 0))) OpenUrl("steam://url/CommunityFilePage/" + std::to_string(g.workshopItem));
                Tooltip("Its Workshop page in Steam: updates come from Steam by themselves. Unsubscribe there to remove it.");
            } else if (Btn("OPEN FOLDER", Normal, ImVec2(130 * k, 0))) OpenFolder(g.path);
        }
        ImGui::SetCursorScreenPos(after);
        dl->AddLine(ImVec2(p.x, p.y + rowH), ImVec2(p.x + w, p.y + rowH), A(kRule, 0.45f), std::max(1.0f, k));
        ImGui::Dummy(ImVec2(1, 1));
        ImGui::PopID();
    }
    return (int)list.size();
}

void DrawInstalled() {
    Manager& M = Manager::Get();
    float k = K();
    // the update guard: Dirt Town changed since the player last confirmed it
    {
        GuardState g = M.Guard();
        if (g.active) {
            int bad = 0;
            for (auto& r : g.rows) if (r.suggestOff) bad++;
            ImVec2 p = ImGui::GetCursorScreenPos();
            float w = ImGui::GetContentRegionAvail().x, h = 52 * k;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), A(bad ? kRed : kAmber, 0.14f));
            dl->AddRectFilled(p, ImVec2(p.x + 5 * k, p.y + h), bad ? kRed : kAmber);
            ImGui::SetCursorScreenPos(ImVec2(p.x + 16 * k, p.y + 8 * k));
            ImGui::BeginGroup();
            { Font f(FB(), 15.5f); Colored(kInk, "Dirt Town has updated"); }
            {
                Font f(FR(), 14.0f);
                std::string t = g.loading && g.rows.empty() ? "Checking how your mods do on the new version..."
                              : bad ? Fmt(TR("%d of your mods may not work on the new version."), bad)
                                    : "No problems known with your mods on the new version yet.";
                Colored(kMuted, t.c_str());
            }
            ImGui::EndGroup();
            ImGui::SameLine(w - 230 * k);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2 * k);
            if (Btn("REVIEW", bad ? Primary : Normal, ImVec2(110 * k, 0))) S.guardOpen = true;
            ImGui::SameLine();
            if (Btn("DISMISS", Subtle, ImVec2(100 * k, 0))) M.DismissGuard();
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 8 * k));
            ImGui::Dummy(ImVec2(1, 0));
        }
    }
    auto mods = M.Library().Mods();
    auto jobs = M.Jobs();
    auto games = M.Library().GameMods();
    GameFeatures feat = M.Library().Features();
    std::map<std::string, std::vector<std::string>> needsOf;   // Foreman mod -> ids its official copies need and lack
    int updates = 0, problems = 0, off = 0, gameCount = 0;
    for (auto& g : games) {
        if (g.source == GameMod::Foreman) { if (!g.copyOf.empty()) for (auto& x : g.missing) needsOf[g.copyOf].push_back(x); continue; }
        gameCount++;
        if (g.level == 3 || !g.missing.empty()) problems++;
        if (!g.on) off++;
    }
    for (auto& m : mods) {
        if (m.update == UpdateState::Available) updates++;
        if (m.logLevel == 3 || !m.problem.empty() || needsOf.count(m.folder)) problems++;
        if (!m.enabled() || m.gameOff) off++;
    }
    // toolbar
    {
        Font f(FR(), 15.0f);
        ImGui::SetNextItemWidth(220 * k);
        ImGui::InputTextWithHint("##filter", TR("Filter installed mods..."), S.filter, sizeof S.filter);
        ImGui::SameLine();
        const char* filters[] = {"All", "Updates", "Problems", "Switched off"};
        std::string labels[4] = {Fmt(TR("All (%d)"), (int)mods.size() + gameCount), Fmt(TR("Updates (%d)"), updates), Fmt(TR("Problems (%d)"), problems), Fmt(TR("Off (%d)"), off)};
        (void)filters;
        for (int i = 0; i < 4; i++) {
            ImGui::SameLine(0, 4 * k);
            if (Btn(labels[i].c_str(), S.installedFilter == i ? Primary : Normal)) S.installedFilter = i;
        }
        ImGui::SameLine(0, 16 * k);
        if (M.CheckingUpdates()) { Spinner(9 * k); ImGui::SameLine(); Colored(kMuted, "Checking..."); }
        else if (Btn("CHECK FOR UPDATES")) M.CheckForUpdates(true);
        if (updates) { ImGui::SameLine(); if (Btn(Fmt(TR("UPDATE ALL (%d)"), updates).c_str(), Primary)) M.UpdateAll(); }
    }
    if (!M.CheckingUpdates() && M.LastUpdateCheck()) {
        std::string r = M.LastCheckResult();
        if (!r.empty()) { Font f(FR(), 14.0f); Colored(updates ? kGreen : kMuted, (r + "  " + Fmt(TR("Checked %s."), FormatAgo(M.LastUpdateCheck()).c_str())).c_str()); }
    }
    {
        Font f(FR(), 15.0f);
        if (Btn("INSTALL FROM FILE...") && H->pickArchive) {
            std::string p = H->pickArchive();
            if (!p.empty()) { M.InstallLocalFile(P(p)); S.tab = 2; }
        }
        ImGui::SameLine();
        if (Btn("OPEN MODS FOLDER")) OpenFolder(M.Library().ModsDir());
        ImGui::SameLine();
        if (Btn("RESCAN")) M.Rescan();
        ImGui::SameLine(0, 16 * k);
        if (Btn("SHARE MY MODS")) { M.ClosePack(); S.shareOpen = true; }
        Tooltip("Make a share code for the mods you have on, so a friend gets the same setup.");
        ImGui::SameLine();
        if (Btn("USE A SHARE CODE")) { M.ClosePack(); S.packCode[0] = 0; S.useOpen = true; }
        Tooltip("Get someone's setup from their share code (FM-XXXXXX).");
        // profiles
        ImGui::SameLine(0, 16 * k);
        auto profiles = M.Library().Profiles();
        ImGui::SetNextItemWidth(170 * k);
        if (ImGui::BeginCombo("##profiles", TR("Profiles..."))) {
            for (auto& p : profiles) {
                ImGui::PushID(p.c_str());
                if (ImGui::Selectable(Fmt(TR("Use \"%s\""), p.c_str()).c_str())) { M.ApplyProfile(p); if (M.GameRunning()) S.restartHint = true; }
                ImGui::SameLine(ImGui::GetContentRegionAvail().x - 20 * k);
                if (ImGui::SmallButton("x")) M.Library().DeleteProfile(p);
                ImGui::PopID();
            }
            if (profiles.empty()) Colored(kMuted, "No profiles yet.");
            ImGui::Separator();
            ImGui::SetNextItemWidth(150 * k);
            ImGui::InputTextWithHint("##pn", TR("Name"), S.profileName, sizeof S.profileName);
            ImGui::SameLine();
            if (ImGui::SmallButton("Save current") && S.profileName[0]) {
                M.Library().SaveProfile(Trim(S.profileName));
                M.Notify(1, Fmt(TR("Saved profile \"%s\": the mods switched on now."), S.profileName));
                S.profileName[0] = 0;
            }
            ImGui::EndCombo();
        }
        Tooltip("A profile remembers which mods are on, for example one set for the public branch and one for staging.");
    }
    ImGui::Dummy(ImVec2(1, 4 * k));

    float avail = ImGui::GetContentRegionAvail().x;
    float listW = S.selectedFolder.empty() ? avail : std::floor(avail * 0.52f);
    float h = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##ilist", ImVec2(listW, h));
    std::string filt = S.filter;
    int shown = 0;
    for (auto& m : mods) {
        if (!filt.empty() && !IContains(m.displayName(), filt) && !IContains(m.folder, filt) && !IContains(m.author, filt)) continue;
        if (S.installedFilter == 1 && m.update != UpdateState::Available) continue;
        if (S.installedFilter == 2 && m.logLevel != 3 && m.problem.empty() && !needsOf.count(m.folder)) continue;
        if (S.installedFilter == 3 && m.enabled() && !m.gameOff) continue;
        shown++;
        ImGui::PushID(m.folder.c_str());
        float rowH = 58 * k;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        bool sel = S.selectedFolder == m.folder;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::SetNextItemAllowOverlap();   // the buttons drawn on top of it take their own clicks
        ImGui::InvisibleButton("row", ImVec2(w, rowH));
        if (ImGui::IsItemClicked()) S.selectedFolder = sel ? std::string() : m.folder;
        bool hov = ImGui::IsItemHovered();
        if (sel) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH), A(kInk, 0.09f));
        else if (hov) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH), A(kInk, 0.05f));
        if (sel) dl->AddRectFilled(p, ImVec2(p.x + 4 * k, p.y + rowH), kRed);
        ImVec2 after = ImGui::GetCursorScreenPos();
        // switch
        ImGui::SetCursorScreenPos(ImVec2(p.x + 10 * k, p.y + 16 * k));
        if (m.system) {
            Chip("CORE", kMuted);
        } else {
            bool on = m.enabled() && !m.gameOff;   // off on the game's Mods page: off here too, a click puts it on in both
            ImGui::PushStyleColor(ImGuiCol_CheckMark, V(kRed));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, A(kPaper, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, kInk);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.0f, 1.5f * k));
            if (ImGui::Checkbox("##on", &on)) { M.SetEnabled(m.folder, on); if (M.GameRunning()) S.restartHint = true; }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            Tooltip(on ? "On: loads with the game. Click to switch it off." : "Off: not loaded. Click to switch it on.");
        }
        float tx = p.x + 56 * k;
        ImGui::SetCursorScreenPos(ImVec2(tx, p.y + 7 * k));
        {
            Font f(FB(), 16.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, m.enabled() ? kInk : A(kInk, 0.5f));
            ImGui::TextUnformatted(m.displayName().c_str());
            ImGui::PopStyleColor();
            if (!m.version.empty()) {
                ImGui::SameLine();
                Font f2(FR(), 13.0f);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2 * k);
                Colored(kMuted, ("v" + m.version).c_str());
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(tx, ImGui::GetCursorScreenPos().y + 1 * k));
        {
            Font f(FR(), 13.0f);
            std::string st;
            ImU32 c = kMuted;
            if (!m.problem.empty()) { st = m.problem; c = kRed; }
            else if (!m.logStatus.empty()) { st = m.logStatus; c = m.logLevel == 3 ? kRed : m.logLevel == 1 ? kGreen : kMuted; }
            else st = m.enabled() ? "on" : "off";
            if (m.enabled() && m.gameOff && m.problem.empty()) { st = "switched off on the game's Mods page"; c = kAmber; }
            else if (m.enabled() && needsOf.count(m.folder) && m.problem.empty()) { st = Fmt(TR("the game says it needs %s, which is not on"), JoinIds(needsOf[m.folder]).c_str()); c = kRed; }
            if (!m.conflictsWith.empty() && m.problem.empty() && m.logLevel != 3) { st += Fmt(TRN("  ·  shares %d file with %s", "  ·  shares %d files with %s", m.conflictFiles), m.conflictFiles, m.conflictsWith[0].c_str()); if (c != kRed) c = kAmber; }
            ImGui::PushClipRect(ImVec2(tx, p.y), ImVec2(p.x + w - 150 * k, p.y + rowH), true);
            Colored(c, Clip(st, 110).c_str());
            ImGui::PopClipRect();
        }
        // right: update state
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - 140 * k, p.y + 9 * k));
        {
            const Job* j = m.linked ? ActiveJobFor(jobs, m.nexus.modId) : nullptr;
            if (j) JobInline(*j, 130 * k);
            else if (m.system) {
                Font f(FB(), 13.0f);
                Colored(kGreen, "Part of the manager");
            } else {
                ImU32 c;
                const char* t = UpdateText(m, c);
                Font f(FB(), 13.0f);
                Colored(c, t);
                ImGui::SetCursorScreenPos(ImVec2(p.x + w - 140 * k, ImGui::GetCursorScreenPos().y + 2 * k));
                if (m.update == UpdateState::Available) {
                    if (Btn(Fmt(TR("UPDATE %s"), Clip(m.latestVersion, 10).c_str()).c_str(), Primary, ImVec2(130 * k, 0))) M.UpdateMod(m.folder);
                } else if (!m.linked && m.suggestedNexusId) {
                    Font f2(FR(), 12.5f);
                    Colored(kBlue, "Nexus match found");
                }
            }
        }
        ImGui::SetCursorScreenPos(after);
        dl->AddLine(ImVec2(p.x, p.y + rowH), ImVec2(p.x + w, p.y + rowH), A(kRule, 0.45f), std::max(1.0f, k));
        ImGui::Dummy(ImVec2(1, 1));
        ImGui::PopID();
    }
    int gameShown = (feat.workshop || feat.modOff) ? DrawGameModRows(games, feat, filt) : 0;
    if (!shown && !gameShown) {
        ImGui::Dummy(ImVec2(1, 20 * k));
        Font f(FB(), 15.0f);
        Colored(kMuted, mods.empty() ? "No mods installed yet. Find some on the Browse Nexus tab." : "Nothing matches.");
    }
    ImGui::EndChild();
    if (!S.selectedFolder.empty()) {
        ModEntry m;
        if (M.Library().Find(S.selectedFolder, m)) {
            ImGui::SameLine(0, 12 * k);
            ImGui::BeginChild("##idetail", ImVec2(0, h));
            if (Btn("< CLOSE", Subtle)) S.selectedFolder.clear();
            DrawInstalledDetail(m);
            ImGui::EndChild();
        } else S.selectedFolder.clear();
    }

    DrawShareWindows();
    DrawGuardWindow();

    // confirm uninstall
    if (!S.confirmUninstall.empty()) ImGui::OpenPopup("Uninstall?");
    ImGui::SetNextWindowSize(ImVec2(440 * k, 0));
    if (ImGui::BeginPopupModal("Uninstall?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) {
        ModEntry m;
        M.Library().Find(S.confirmUninstall, m);
        { Font f(FK(), 18.0f); ImGui::TextUnformatted(TR("UNINSTALL")); }
        { Font f(FR(), 15.0f); Wrapped(Fmt(TR("Remove %s? Its folder goes to the Recycle Bin (its settings file in mod_configs stays)."), m.displayName().c_str())); }
        ImGui::Dummy(ImVec2(1, 8 * k));
        if (Btn("UNINSTALL", Primary, ImVec2(140 * k, 0))) {
            M.Uninstall(S.confirmUninstall);
            if (M.GameRunning()) S.restartHint = true;
            S.selectedFolder.clear();
            S.confirmUninstall.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (Btn("CANCEL", Normal, ImVec2(110 * k, 0))) { S.confirmUninstall.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

// ================================================================================================ downloads
void DrawDownloads() {
    Manager& M = Manager::Get();
    float k = K();
    auto jobs = M.Jobs();
    {
        Font f(FR(), 15.0f);
        if (Btn("CLEAR FINISHED")) M.ClearFinishedJobs();
        ImGui::SameLine();
        if (Btn("OPEN DOWNLOADS FOLDER")) OpenFolder(M.DownloadsDir());
        ImGui::SameLine();
        if (Btn("CLEAR CACHE")) M.ClearDownloadCache();
        Tooltip("Deletes the downloaded archives kept for reinstalling, and the picture cache.");
    }
    ImGui::Dummy(ImVec2(1, 6 * k));
    ImGui::BeginChild("##jobs");
    if (jobs.empty()) {
        ImGui::Dummy(ImVec2(1, 20 * k));
        Font f(FB(), 15.0f);
        Colored(kMuted, "Nothing downloading. Installs and updates show here.");
    }
    for (auto it = jobs.rbegin(); it != jobs.rend(); ++it) {
        const Job& j = *it;
        ImGui::PushID(j.id);
        ImVec2 p = ImGui::GetCursorScreenPos();
        WebImage(j.thumbnailUrl, ImVec2(96 * k, 54 * k), 400, 225);
        ImGui::SameLine(0, 12 * k);
        ImGui::BeginGroup();
        {
            Font f(FB(), 16.0f);
            ImGui::TextUnformatted((j.modName + (j.version.empty() ? "" : "  " + j.version)).c_str());
        }
        Font f(FR(), 13.5f);
        std::string kind = j.localArchive.empty() ? (j.isUpdate ? std::string(TR(j.automatic ? "Automatic update" : "Update")) : (j.requiredBy.empty() ? std::string(TR("Install")) : Fmt(TR("Needed by %s"), j.requiredBy.c_str()))) : Fmt(TR("From file %s"), j.fileName.c_str());
        ImU32 c = j.state == JobState::Failed ? kRed : j.state == JobState::Done ? kGreen : kMuted;
        std::string st = kind + "  ·  " + TR(JobStateText(j.state));
        if (j.state == JobState::Downloading) st += Fmt(TR("  ·  %s of %s  ·  %s/s"), FormatSize(j.done).c_str(), j.total ? FormatSize(j.total).c_str() : "?", FormatSize((uint64_t)j.bytesPerSec).c_str());
        Colored(c, st.c_str());
        if (j.active() && j.state != JobState::WaitingForBrowser) {
            float frac = j.state == JobState::Downloading && j.total ? (float)j.done / j.total : -1.0f;
            Progress(frac, ImVec2(std::min(420 * k, ImGui::GetContentRegionAvail().x - 120 * k), 14 * k));
        }
        if (j.state == JobState::WaitingForBrowser) {
            ColoredWrapped(kInk, "On the Nexus page that opened, click \"Manual download\", then \"Slow download\". When your browser has saved "
                                 "the file to your Downloads folder, Foreman installs it by itself.");
            if (Btn("OPEN THE PAGE AGAIN")) M.OpenDownloadPage(j.id);
            ImGui::SameLine();
        }
        if (!j.error.empty()) ColoredWrapped(kRed, j.error);
        for (auto& msg : j.messages) ColoredWrapped(kInk, msg);
        if (j.active()) { if (Btn("CANCEL", Danger)) M.CancelJob(j.id); }
        else if (j.state == JobState::Failed || j.state == JobState::Cancelled) { if (Btn("RETRY")) M.RetryJob(j.id); }
        f.Pop();
        ImGui::EndGroup();
        ImGui::Dummy(ImVec2(1, 4 * k));
        (void)p;
        Rule(0.4f);
        ImGui::PopID();
    }
    ImGui::EndChild();
}

// ================================================================================================ loader
void DrawLoader() {
    Manager& M = Manager::Get();
    float k = K();
    LoaderInfo li = M.Library().Loader();
    ImGui::BeginChild("##loader");
    {
        Font f(FK(), 20.0f);
        ImGui::TextUnformatted(TR("FOREMAN MOD LOADER"));
    }
    {
        Font f(FR(), 14.5f);
        Wrapped("Foreman's loader is one file, version.dll, next to dirttown.exe. It reads the mods folder, serves "
                "mods' game files, copies maps and the game's own-format machines into your profile, writes each mod's settings "
                "file and runs code mods - also mods made for the Dirt Town Mod Loader. The game's files are never changed. "
                "It is installed and kept up to date with Foreman.");
    }
    ImGui::Dummy(ImVec2(1, 6 * k));
    ImGui::PushFont(FR(), 15.0f * K() / std::max(0.05f, ImGui::GetStyle().FontScaleMain * ImGui::GetStyle().FontScaleDpi));
    auto row = [&](const char* label, const std::string& value, ImU32 c) {
        Colored(kMuted, label);
        ImGui::SameLine(200 * k);
        Colored(c, value.c_str());
    };
    if (!li.installed) row("Installed", "NO: mods do not load", kRed);
    else if (li.isForeman) row("Installed", "Foreman " + li.version, kGreen);
    else row("Installed", Fmt(TR("%s %s (not Foreman)"), li.name.c_str(), li.version.c_str()), kAmber);
    if (li.isForeman && li.logTime) {
        row("Game UI (frame events)", li.frameEvents ? "on, at the last start" : "off at the last start (see the log)", li.frameEvents ? kGreen : kAmber);
        row("Mods' game files", li.fileOverrides ? "on, at the last start" : "off at the last start (this game build)", li.fileOverrides ? kGreen : kAmber);
    }
    if (!li.chained.empty()) {
        std::string list;
        for (auto& c : li.chained) list += (list.empty() ? "" : ", ") + c;
        row("Running alongside", list, kInk);
    }
    if (li.isForeman && li.chainedMlVersion.empty()) {
        // mods made for the Dirt Town Mod Loader 2.4 or newer need it alongside Foreman
        std::string newer;
        for (auto& m : M.Library().Mods())
            if (!m.loaderVersion.empty() && CompareVersions(m.loaderVersion, "2.4") >= 0) newer += (newer.empty() ? "" : ", ") + m.displayName();
        if (!newer.empty()) {
            ImGui::Dummy(ImVec2(1, 4 * k));
            ColoredWrapped(kAmber, Fmt(TR("Made for Dirt Town Mod Loader 2.4 or newer: %s. They need that loader's Luau libraries and "
                                          "site edits: add it to run alongside Foreman (Foreman keeps its manager and F10 spawner)."), newer.c_str()));
            if (Btn("ADD THE DIRT TOWN MOD LOADER", Primary)) M.Install(kLoaderNexusId, 0);
            ImGui::Dummy(ImVec2(1, 4 * k));
        }
    }
    if (!li.chainedMlVersion.empty()) {
        // its own settings: extended Luau is off on a new install, and some mods need it
        fs::path ini = M.Library().GameDir() / L"mod_configs" / L"mod_loader.ini";
        std::string t;
        if (ReadFileText(ini, t)) {
            bool ext = t.find("extended luau = true") != std::string::npos;
            row("Extended Luau", ext ? "on" : "off", ext ? kAmber : kInk);
            ImGui::SameLine();
            if (Btn(ext ? "TURN OFF##extluau" : "TURN ON##extluau", ext ? Normal : Normal)) {
                std::string from = ext ? "extended luau = true" : "extended luau = false", to = ext ? "extended luau = false" : "extended luau = true";
                size_t at = t.find(from);
                if (at != std::string::npos) { t.replace(at, from.size(), to); WriteFileAtomic(ini, t); }
                M.Notify(1, TR(ext ? "Extended Luau is off: restart the game for it to take effect." : "Extended Luau is on: restart the game for it to take effect."));
            }
            Tooltip("The Dirt Town Mod Loader's extra world and terrain calls for scripts. Some mods (CZ 580 Asphalt, for one) need "
                    "it. It applies to every script, also those from a multiplayer host: turn it off before joining a session you do not trust.");
        }
    }
    if (!li.gameBuild.empty()) row("Game", Fmt(TR("%s build %s"), li.gameVersion.c_str(), li.gameBuild.c_str()) + (li.steamBranch.empty() ? std::string() : Fmt(TR(", Steam branch %s"), li.steamBranch.c_str())), kInk);
    if (li.logTime) row("Last game start", FormatAgo(li.logTime), kInk);
    ImGui::Dummy(ImVec2(1, 6 * k));
    std::error_code sec;
    bool spare = fs::is_regular_file(M.Library().LoaderSpare(), sec);
    if (!li.isForeman) {
        ColoredWrapped(li.installed ? kAmber : kRed, li.installed
            ? "Another loader is in Foreman's place. USE FOREMAN puts Foreman back and keeps that loader running alongside it, so your mods keep working as they do now."
            : "The loader is missing from the game folder (deleted, or removed by a Steam file check).");
        if (spare) { if (Btn(li.installed ? "USE FOREMAN" : "REPAIR FOREMAN", Primary)) M.RepairLoader(); }
        else ColoredWrapped(kRed, "Foreman's spare copy is missing: extract the Foreman download into the game folder again.");
        ImGui::SameLine();
    } else if (spare) {
        if (Btn("REPAIR")) M.RepairLoader();
        Tooltip("Puts Foreman's spare copy (mods\\foreman\\version.dll.spare) in place again. It takes over at the next game start.");
        ImGui::SameLine();
    }
    if (Btn("OPEN THE LOG")) OpenFile(M.Library().LoaderLog());
    ImGui::SameLine();
    if (Btn("COPY THE LOG")) { std::string t; ReadFileText(M.Library().LoaderLog(), t); SetClipboardText(t); M.Notify(1, "Copied the loader's log: paste it when you ask for help."); }
    ImGui::SameLine();
    if (Btn("SDK FOLDER")) OpenFolder(M.Library().ModsDir() / L"foreman");
    Tooltip("foreman.h (Foreman's API) and modloader.h (the Dirt Town Mod Loader's API, which Foreman also answers) for mod makers.");
    if (li.crashed) { ImGui::Dummy(ImVec2(1, 4 * k)); ColoredWrapped(kRed, Fmt(TR("The game crashed last time: %s"), li.crashLine.c_str())); }
    if (!li.notices.empty()) {
        ImGui::Dummy(ImVec2(1, 8 * k));
        Font fh(FK(), 14.0f);
        ImGui::TextUnformatted(TR("NOTICES FROM THE LAST GAME START"));
        for (auto& n : li.notices) {
            Font fn(FR(), 14.0f);
            Rule(0.3f);
            ColoredWrapped(kInk, n);
        }
    }
    ImGui::Dummy(ImVec2(1, 8 * k));
    {
        Font fh(FK(), 14.0f);
        ImGui::TextUnformatted(U(M.Library().LoaderLog().filename()).c_str());
    }
    if (ImGui::GetTime() - S.loaderLogRead > 3.0) { ReadFileText(M.Library().LoaderLog(), S.loaderLog); S.loaderLogRead = ImGui::GetTime(); }
    ImGui::SetNextItemWidth(220 * k);
    ImGui::InputTextWithHint("##lf", TR("Filter lines..."), S.logFilter, sizeof S.logFilter);
    ImGui::SameLine();
    ImGui::Checkbox(TR("Problems only"), &S.logErrorsOnly);
    ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_Borders);
    {
        Font fm(FM(), 12.5f);
        for (auto& l : Split(Replace(S.loaderLog, "\r", ""), '\n')) {
            if (S.logFilter[0] && !IContains(l, S.logFilter)) continue;
            std::string ll = Lower(l);
            bool bad = ll.find("not loaded") != std::string::npos || ll.find("skipped") != std::string::npos || ll.find("failed") != std::string::npos ||
                       ll.find("crash") != std::string::npos || ll.find("conflict") != std::string::npos || ll.find("not available") != std::string::npos ||
                       ll.find("faulted") != std::string::npos;
            if (S.logErrorsOnly && !bad) continue;
            ColoredWrapped(bad ? kRed : kInk, l);
        }
    }
    ImGui::EndChild();
    ImGui::PopFont();
    ImGui::EndChild();
}

// ================================================================================================ settings
void DrawSettings() {
    Manager& M = Manager::Get();
    float k = K();
    Settings s = M.GetSettings();
    ImGui::BeginChild("##settings");
    float col = 230 * k;
    auto section = [&](const char* t) { ImGui::Dummy(ImVec2(1, 8 * k)); Font f(FK(), 15.0f); ImGui::TextUnformatted(TR(t)); Rule(0.5f); };

    section("DOWNLOADS FROM NEXUS MODS");
    {
        Font f(FR(), 15.0f);
        ColoredWrapped(kInk, "INSTALL opens the mod's page on nexusmods.com. Click \"Manual download\" there (then \"Slow download\" if Nexus asks). "
                             "When your browser saves the file to your Downloads folder, Foreman installs it by itself, with the mods it needs. "
                             "A mod you downloaded before is installed straight from Downloads, without the website.");
    }

    section("PRIVACY");
    {
        Font f(FR(), 15.0f);
        bool share = s.shareUsage;
        if (ImGui::Checkbox(TR("Share anonymous usage statistics"), &share)) M.SetShareUsage(share);
        ColoredWrapped(kMuted, "A random install number (not linked to you or your accounts), Foreman and game versions, whether the game is "
                               "running, which mods are on, and your country. No IP address, name or Steam/Nexus account is stored. "
                               "Switching it off also deletes what was collected for this install.");
    }

    auto msgs = M.Messages();
    if (!msgs.empty()) {
        section("MESSAGES");
        Font f(FR(), 15.0f);
        for (auto& m : msgs) {
            ImGui::PushID(m.id);
            ImU32 c = m.level == "good" ? kGreen : m.level == "warn" ? kAmber : m.level == "alert" ? kRed : kInk;
            { Font fb(FB(), 15.5f); Colored(c, m.title.c_str()); }
            ColoredWrapped(kInk, m.body);
            if (!m.link.empty()) { if (Btn("OPEN THE LINK", Subtle)) OpenUrl(m.link); ImGui::SameLine(); }
            if (m.dismissible) { if (Btn("DISMISS", Subtle)) M.DismissMessage(m.id); }
            Colored(kMuted, FormatAgo(m.time).c_str());
            Rule(0.3f);
            ImGui::PopID();
        }
    }

    section("UPDATES");
    {
        Font f(FR(), 15.0f);
        int mode = s.autoUpdate == AutoUpdate::Off ? 0 : 1;
        bool ch = false;
        ch |= ImGui::RadioButton(TR("Check for updates and tell me"), &mode, 1);
        ch |= ImGui::RadioButton(TR("Don't check for updates"), &mode, 0);
        if (ch) M.UpdateSettings([&](Settings& x) { x.autoUpdate = mode ? AutoUpdate::Notify : AutoUpdate::Off; });
        ColoredWrapped(kMuted, "UPDATE opens the new file's page on Nexus; download it there and Foreman puts it in place.");
        int iv = s.checkIntervalMin;
        ImGui::SetNextItemWidth(200 * k);
        if (ImGui::SliderInt("Check every (minutes)", &iv, 10, 360)) M.UpdateSettings([&](Settings& x) { x.checkIntervalMin = iv; });
        Colored(kMuted, Fmt(TR("Last check: %s"), (M.CheckingUpdates() ? std::string(TR("checking now...")) : M.LastUpdateCheck() ? FormatAgo(M.LastUpdateCheck()) + ". " + M.LastCheckResult() : std::string(TR("not yet"))).c_str()).c_str());
        ImGui::SameLine();
        if (Btn("CHECK NOW")) M.CheckForUpdates(true);
        ColoredWrapped(kMuted, "An update of a mod whose code is running is put in place at the next game start; its settings file is kept.");
    }

    section("FOREMAN ITSELF");
    {
        Font f(FR(), 15.0f);
        bool b = s.updateForeman;
        if (ImGui::Checkbox(TR("Keep Foreman up to date"), &b)) M.UpdateSettings([&](Settings& x) { x.updateForeman = b; });
        Tooltip("New versions come from finepointinteractive.com and are checked against their published checksum. Foreman puts them in place while you play and they take over at the next game start. Your settings and mods stay.");
        SelfUpdate u = M.ForemanUpdate();
        std::string line;
        ImU32 c = kMuted;
        if (u.state == "checking") line = "Checking for a new version...";
        else if (u.state == "current") line = Fmt(TR("Foreman %s is the latest version (checked %s)."), kVersion, FormatAgo(u.checkedAt).c_str());
        else if (u.state == "downloading") line = Fmt(TR("Downloading Foreman %s..."), u.version.c_str());
        else if (u.state == "installed") { line = Fmt(TR("Foreman %s is installed: it takes over the next time you start the game."), u.version.c_str()); c = kGreen; }
        else if (u.state == "failed") { line = Fmt(TR("Could not update Foreman: %s"), TR(u.error).c_str()) + (u.checkedAt ? " (" + FormatAgo(u.checkedAt) + ")" : ""); c = kRed; }
        else line = Fmt(TR("Foreman %s. Not checked for a new version yet."), kVersion);
        ColoredWrapped(c, line);
        if (!u.notes.empty() && u.state == "installed") ColoredWrapped(kMuted, u.notes);
        if (u.state == "installed") {
            if (Btn("QUIT GAME")) M.QuitGame();
            Tooltip("Closes Dirt Town. Start it again from Steam to use the new Foreman.");
        } else if (u.state != "checking" && u.state != "downloading" && Btn("CHECK FOR A NEW VERSION")) M.CheckForemanUpdate();
    }

    section("GENERAL");
    {
        Font f(FR(), 15.0f);
        // the language: Windows' display language, or one the player picks (mods\mod_manager\lang\<code>.json)
        {
            auto langs = i18n::Available();
            auto shown = [](const i18n::Language& l) { return l.english.empty() || l.english == l.name ? l.name : l.name + " (" + l.english + ")"; };
            std::string preview = Fmt(TR("Automatic (Windows: %s)"), i18n::WindowsLanguage().c_str());
            for (auto& l : langs) if (Lower(l.code) == Lower(s.language)) preview = shown(l);
            Colored(kInk, "Language");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(300 * k);
            if (ImGui::BeginCombo("##language", preview.c_str())) {
                if (ImGui::Selectable(Fmt(TR("Automatic (Windows: %s)"), i18n::WindowsLanguage().c_str()).c_str(), s.language == "auto"))
                    M.UpdateSettings([](Settings& x) { x.language = "auto"; });
                for (auto& l : langs)
                    if (ImGui::Selectable(shown(l).c_str(), Lower(l.code) == Lower(s.language))) { std::string c = l.code; M.UpdateSettings([c](Settings& x) { x.language = c; }); }
                ImGui::EndCombo();
            }
            if (s.language != "en" && i18n::Current() == "en" && Lower(s.language) != "auto")
                ColoredWrapped(kMuted, "The game's font has no letters for this language, so Foreman stays in English.");
        }
        bool b = s.showAdult;
        if (ImGui::Checkbox(TR("Show adult-content mods"), &b)) {
            M.UpdateSettings([&](Settings& x) { x.showAdult = b; });
            nexus::SearchQuery q = M.Browse().query; q.includeAdult = b; M.Search(q);
        }
        b = s.confirmUninstall;
        if (ImGui::Checkbox(TR("Ask before uninstalling"), &b)) M.UpdateSettings([&](Settings& x) { x.confirmUninstall = b; });
        b = s.autoRequirements;
        if (ImGui::Checkbox(TR("Install the mods a mod needs, automatically"), &b)) M.UpdateSettings([&](Settings& x) { x.autoRequirements = b; });
        bool gd = s.guardEnabled;
        if (ImGui::Checkbox(TR("After a game update, show how my mods do on the new version"), &gd)) M.UpdateSettings([&](Settings& x) { x.guardEnabled = gd; });
        Tooltip("Reads the mod's requirements on Nexus, and the lines of its description that say which mods it needs.");
        b = s.notifyInGame;
        if (ImGui::Checkbox(TR("Notes in the game about updates and installs"), &b)) M.UpdateSettings([&](Settings& x) { x.notifyInGame = b; });
        ColoredWrapped(kMuted, Fmt(TR("The key that opens this window (%s) is in mod_configs\\mod_manager.ini, or Installed > Foreman > Settings."), H->openKey.c_str()));
    }

    section("GAME FOLDER");
    {
        Font f(FR(), 15.0f);
        std::string dir = U(M.Library().GameDir());
        Colored(dir.empty() ? kRed : kInk, dir.empty() ? "Not found" : dir.c_str());
        if (!M.GameDirError().empty()) ColoredWrapped(kRed, M.GameDirError());
        if (Btn("OPEN GAME FOLDER")) OpenFolder(M.Library().GameDir());
        ImGui::SameLine();
        if (Btn("OPEN MOD SETTINGS FOLDER")) OpenFolder(M.Library().ConfigsDir());
    }

    section("ABOUT");
    {
        Font f(FR(), 14.0f);
        ColoredWrapped(kMuted, Fmt(TR("Foreman - Dirt Town Mod Manager %s. Browses and installs mods from Nexus Mods (nexusmods.com/dirttown) and keeps them up to date. "
                                      "Its log: %s"), kVersion, U(AppDataDir() / L"manager.log").c_str()));
        if (Btn("OPEN THE MANAGER'S LOG")) OpenFile(AppDataDir() / L"manager.log");
    }
    ImGui::Dummy(ImVec2(1, 20 * k));
    (void)col;
    ImGui::EndChild();
}

void PushPaperStyle() {
    float k = K();
    ImGui::PushStyleColor(ImGuiCol_Text, kInk);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, kMuted);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, A(kPaper, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, A(kPaper, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, kPaper);
    ImGui::PushStyleColor(ImGuiCol_Border, A(kInk, 0.6f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, A(IM_COL32(255, 250, 230, 255), 0.75f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, A(IM_COL32(255, 250, 230, 255), 0.95f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255, 252, 238, 255));
    ImGui::PushStyleColor(ImGuiCol_Header, A(kInk, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, A(kInk, 0.18f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, A(kInk, 0.25f));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, kRed);
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, kRed);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, IM_COL32(150, 46, 30, 255));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, A(kInk, 0.05f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, A(kInk, 0.35f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, A(kInk, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, A(kInk, 0.6f));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, A(kRed, 0.3f));
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(20, 16, 8, 110));
    ImGui::PushStyleColor(ImGuiCol_Separator, A(kRule, 0.7f));
    ImGui::PushStyleColor(ImGuiCol_TextLink, kBlue);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, A(kRed, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, A(kInk, 0.10f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, A(kInk, 0.18f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, A(kInk, 0.26f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8 * k, 5 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * k, 6 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * k, 16 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 12 * k);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.0f, k));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, std::max(1.0f, 1.5f * k));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
}
void PopPaperStyle() {
    ImGui::PopStyleVar(13);
    ImGui::PopStyleColor(27);
}

void DrawSheetBackground(ImVec2 a, ImVec2 b) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float k = K();
    for (int i = 4; i >= 1; --i)
        dl->AddRectFilled(ImVec2(a.x - i + 4 * k, a.y - i + 6 * k), ImVec2(b.x + i + 4 * k, b.y + i + 6 * k), IM_COL32(0, 0, 0, 22), 3.0f);
    dl->AddRectFilledMultiColor(a, b, kPaperTop, kPaperTop, kPaperBot, kPaperBot);
    float step = 21.0f * k;
    for (float x = a.x + step; x < b.x - 2; x += step)
        dl->AddLine(ImVec2(std::floor(x) + 0.5f, a.y), ImVec2(std::floor(x) + 0.5f, b.y), IM_COL32(120, 96, 30, 11));
    dl->AddRect(a, b, A(kInk, 0.7f), 0, 0, std::max(1.0f, 1.5f * k));
}

}  // namespace

// ================================================================================================ entry points
void SelectTab(int tab) { S.pendingTab = tab; }
void SelectInstalled(const std::string& folder) { S.selectedFolder = folder; }
void SelectNexus(int modId) { S.selectedNexus = modId; }

bool DrawManager(const UiFonts& fonts, const UiHost& host) {
    F = &fonts;
    H = &host;
    CheckLanguageFont();
    float k = K();
    if (S.pendingTab >= 0) { S.tab = S.pendingTab; S.pendingTab = -1; }
    ImGuiIO& io = ImGui::GetIO();
    ImVec2 size, pos;
    if (host.docked) {
        pos = ImVec2(host.dockX, host.dockY);
        size = ImVec2(host.dockW, host.dockH);
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
    } else {
        size = ImVec2(std::min(1240 * k, io.DisplaySize.x * 0.94f), std::min(800 * k, io.DisplaySize.y * 0.9f));
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints(ImVec2(760 * k, 480 * k), io.DisplaySize);
    }
    PushPaperStyle();
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (host.docked) fl |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    bool open = true;
    if (ImGui::Begin("##dtmm_manager", nullptr, fl)) {
        pos = ImGui::GetWindowPos();
        size = ImGui::GetWindowSize();
        DrawSheetBackground(pos, ImVec2(pos.x + size.x, pos.y + size.y));
        Font base(FR(), 15.0f);
        DrawHeader();
        ImGui::Dummy(ImVec2(1, 4 * k));
        DrawTabs();
        float footer = 44 * k;
        ImGui::BeginChild("##body", ImVec2(0, ImGui::GetContentRegionAvail().y - footer));
        switch (S.tab) {
            case 0: DrawBrowse(); break;
            case 1: DrawInstalled(); break;
            case 2: DrawDownloads(); break;
            case 3: DrawLoader(); break;
            default: DrawSettings(); break;
        }
        ImGui::EndChild();
        DrawFooter();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) open = false;
    }
    ImGui::End();
    DrawToasts(pos, size);
    PopPaperStyle();
    g_tex.Collect();
    if (!open && host.onClose) host.onClose();
    return open;
}

// "large_loader_2" -> "Large loader 2"
static std::string PrettyClass(const std::string& c) {
    std::string s = c;
    std::replace(s.begin(), s.end(), '_', ' ');
    if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}

bool DrawSpawner(const UiFonts& fonts, const UiHost& host, SpawnerView& v) {
    F = &fonts;
    CheckLanguageFont();
    H = &host;
    float k = K();
    ImGuiIO& io = ImGui::GetIO();
    static char filter[64] = "";
    static std::string lastAsked;
    static int tab = 0;                    // 0 vehicles, 1 attachments, 2 trailers
    ImVec2 size(std::min(620 * k, io.DisplaySize.x * 0.9f), std::min(760 * k, io.DisplaySize.y * 0.86f));
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - size.x - 40 * k, io.DisplaySize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(420 * k, 360 * k), io.DisplaySize);
    PushPaperStyle();
    bool open = true;
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##dtmm_spawner", nullptr, fl)) {
        ImVec2 pos = ImGui::GetWindowPos(), sz = ImGui::GetWindowSize();
        DrawSheetBackground(pos, ImVec2(pos.x + sz.x, pos.y + sz.y));
        Font base(FR(), 15.0f);
        { Font f(FK(), 30.0f); Colored(kInk, "SPAWNER"); }
        ImGui::SameLine();
        { Font f(FR(), 13.5f); ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 12 * k); Colored(kMuted, Fmt(TR("%s opens and closes it"), v.key.c_str()).c_str()); }
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 30 * k);
        if (Btn("x##spclose", Subtle, ImVec2(28 * k, 26 * k))) open = false;
        Rule(1.0f);
        if (v.state < 0) {
            ColoredWrapped(kRed, Fmt(TR("The spawner is off: %s. The rest of Foreman and your mods work as usual."), v.why.c_str()));
        } else if (v.state == 0) {
            ColoredWrapped(kMuted, "Load into a site, then pick a machine.");
        } else {
            ColoredWrapped(kMuted, "Spawns it beside you with the game's own delivery: it is yours and saved, like a machine from the forward station. Step out of your seat first.");
            if (v.remove) ColoredWrapped(kMuted, "REMOVE sends one of your machines of that kind back with the game's own send back. Machines that came with the site are the site's, and the game keeps them.");
        }
        ImGui::Dummy(ImVec2(1, 4 * k));
        {
            static const char* kTabs[] = {"VEHICLES", "ATTACHMENTS", "TRAILERS"};
            int count[3] = {0, 0, 0};
            for (auto& e : v.classes) count[std::clamp(e.kind, 0, 2)]++;
            for (int t = 0; t < 3; t++) {
                if (t) ImGui::SameLine(0, 6 * k);
                if (Btn(Fmt("%s (%d)##sptab%d", TR(kTabs[t]), count[t], t).c_str(), tab == t ? Primary : Normal)) tab = t;
            }
        }
        ImGui::Dummy(ImVec2(1, 2 * k));
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##spfilter", TR(tab == 0 ? "Filter vehicles..." : tab == 1 ? "Filter attachments..." : "Filter trailers..."), filter, sizeof filter);
        ImGui::Dummy(ImVec2(1, 2 * k));
        float bottom = 58 * k;
        ImGui::BeginChild("##splist", ImVec2(0, ImGui::GetContentRegionAvail().y - bottom));
        std::string f = Lower(filter);
        int shown = 0;
        int section = -1;
        for (auto& e : v.classes) {
            if (std::clamp(e.kind, 0, 2) != tab) continue;
            const std::string& c = e.cls;
            std::string name = PrettyClass(c);
            if (!f.empty() && Lower(c).find(f) == std::string::npos && Lower(name).find(f) == std::string::npos &&
                Lower(e.mod).find(f) == std::string::npos)
                continue;
            int sec = e.mod.empty() ? 1 : 0;
            if (sec != section) {
                section = sec;
                ImGui::Dummy(ImVec2(1, shown ? 8 * k : 0));
                Font fb(FB(), 13.5f);
                Colored(kRed, sec == 0 ? "FROM MODS" : "THE GAME'S OWN");
                Rule(0.6f);
            }
            shown++;
            ImGui::PushID(c.c_str());
            float rowY = ImGui::GetCursorPosY();
            { Font fb(FB(), 15.5f); ImGui::SetCursorPosY(rowY + 4 * k); Colored(kInk, name.c_str()); }
            ImGui::SameLine();
            { Font fm(FM(), 13.0f); ImGui::SetCursorPosY(rowY + 6 * k); Colored(kMuted, (e.mod.empty() ? c : e.mod).c_str()); }
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - (v.remove ? 212 : 110) * k);
            ImGui::SetCursorPosY(rowY);
            if (v.remove) {
                if (Btn("REMOVE", Normal, ImVec2(96 * k, 0), v.state == 1) && v.remove(c)) lastAsked = name + ": " + TR("removing");
                Tooltip(Fmt(TR("Sends one of your %s machines back (the game's own send back)."), name.c_str()));
                ImGui::SameLine(0, 6 * k);
            }
            if (Btn("SPAWN", Primary, ImVec2(104 * k, 0), v.state == 1) && v.spawn) {
                if (v.spawn(c)) lastAsked = name + ": " + TR("on its way");
            }
            ImGui::PopID();
            Rule(0.35f);
        }
        if (!shown) {
            if (v.classes.empty()) ColoredWrapped(kMuted, "The game has not loaded its machines yet: load into a site.");
            else if (filter[0]) Colored(kMuted, "Nothing matches the filter.");
            else Colored(kMuted, tab == 1 ? "No attachments loaded yet." : tab == 2 ? "No trailers loaded yet." : "No vehicles loaded yet.");
        }
        ImGui::EndChild();
        Rule(0.6f);
        std::string line = !v.result.empty() ? v.result : (!lastAsked.empty() ? lastAsked + "..." : "");
        bool bad = line.find("not spawned") != std::string::npos || line.find("not removed") != std::string::npos || line.find("did not work") != std::string::npos;
        if (!line.empty()) ColoredWrapped(bad ? kRed : kGreen, line);
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive()) open = false;
    }
    ImGui::End();
    PopPaperStyle();
    return open;
}

void DrawClosedBadge(const UiFonts& fonts, const UiHost& host) {
    F = &fonts;
    CheckLanguageFont();
    H = &host;
    Manager& M = Manager::Get();
    float k = K();
    int updates = 0, active = 0;
    for (auto& m : M.Library().Mods()) if (m.update == UpdateState::Available) updates++;
    for (auto& j : M.Jobs()) if (j.active()) active++;
    // pick up notes (and show them briefly in the corner)
    for (auto& t : M.Toasts(S.lastToast)) { S.lastToast = t.id; S.toasts.push_back({t.text, t.level, ImGui::GetTime() + 6.0}); }
    double now = ImGui::GetTime();
    S.toasts.erase(std::remove_if(S.toasts.begin(), S.toasts.end(), [&](const UiState::Shown& s) { return s.until < now; }), S.toasts.end());
    if (!updates && !active && S.toasts.empty() && !NeedsRestart()) return;
    std::string line;
    if (active) line = Fmt(TRN("Foreman: %d download running", "Foreman: %d downloads running", active), active);
    else if (NeedsRestart()) line = "Foreman: restart the game to load your changes";
    else if (updates) line = Fmt(TRN("Foreman: %d update available", "Foreman: %d updates available", updates), updates);
    if (!host.openKey.empty() && !line.empty()) line += "  (" + host.openKey + ")";
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    float y = io.DisplaySize.y - 60 * k;
    Font f(FB(), 14.0f);
    auto slip = [&](const std::string& t, ImU32 edge) {
        ImVec2 ts = ImGui::CalcTextSize(t.c_str(), nullptr, false, 460 * k);
        float x = 18 * k, w = ts.x + 26 * k, h = ts.y + 14 * k;
        y -= h;
        dl->AddRectFilled(ImVec2(x + 3 * k, y + 4 * k), ImVec2(x + w + 3 * k, y + h + 4 * k), IM_COL32(0, 0, 0, 40));
        dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), kPaperTop, kPaperTop, kPaperBot, kPaperBot);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 5 * k, y + h), edge);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), A(kInk, 0.6f), 0, 0, std::max(1.0f, k));
        dl->AddText(nullptr, 0.0f, ImVec2(x + 15 * k, y + 7 * k), kInk, t.c_str(), nullptr, 460 * k);
        y -= 8 * k;
    };
    if (!line.empty()) slip(line, NeedsRestart() || updates ? kRed : kInk);
    if (M.GetSettings().notifyInGame)
        for (auto it = S.toasts.rbegin(); it != S.toasts.rend(); ++it)
            slip(it->text, it->level == 1 ? kGreen : it->level == 2 ? kAmber : it->level == 3 ? kRed : kInk);
}

float DrawMessageSlips(const UiFonts& fonts, const UiHost& host, float x, float y, float w, float maxH) {
    F = &fonts;
    CheckLanguageFont();
    H = &host;
    Manager& M = Manager::Get();
    auto msgs = M.Messages();
    if (msgs.empty() || maxH < 40 || w < 120) return 0;
    float k = K();
    PushPaperStyle();
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, maxH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing |
                          ImGuiWindowFlags_AlwaysAutoResize;
    float used = 0;
    if (ImGui::Begin("##dtmm_messages", nullptr, fl)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (auto& m : msgs) {
            ImGui::PushID(m.id);
            ImU32 edge = m.level == "good" ? kGreen : m.level == "warn" ? kAmber : m.level == "alert" ? kRed : kInk;
            float pad = 14 * k, textW = w - pad * 2 - 10 * k - (m.dismissible ? 30 * k : 0);
            std::vector<std::string> titleLines, bodyLines;
            float lineT, lineB;
            { Font f(FB(), 16.0f); titleLines = WrapLines(m.title, textW, 2); lineT = ImGui::GetTextLineHeightWithSpacing(); }
            { Font f(FR(), 14.5f); bodyLines = WrapLines(m.body, textW, 6); lineB = ImGui::GetTextLineHeightWithSpacing(); }
            float h = pad * 2 + titleLines.size() * lineT + bodyLines.size() * lineB + (m.link.empty() ? 0 : 30 * k);
            if (used + h > maxH) { ImGui::PopID(); break; }
            ImVec2 p = ImGui::GetCursorScreenPos();
            dl->AddRectFilled(ImVec2(p.x + 3 * k, p.y + 4 * k), ImVec2(p.x + w + 3 * k, p.y + h + 4 * k), IM_COL32(0, 0, 0, 40));
            dl->AddRectFilledMultiColor(p, ImVec2(p.x + w, p.y + h), kPaperTop, kPaperTop, kPaperBot, kPaperBot);
            dl->AddRectFilled(p, ImVec2(p.x + 6 * k, p.y + h), edge);
            dl->AddRect(p, ImVec2(p.x + w, p.y + h), A(kInk, 0.7f), 0, 0, std::max(1.0f, 1.5f * k));
            ImGui::SetCursorScreenPos(ImVec2(p.x + pad + 6 * k, p.y + pad));
            ImGui::BeginGroup();
            { Font f(FB(), 16.0f); for (auto& l : titleLines) Colored(edge == kInk ? kInk : edge, l.c_str()); }
            { Font f(FR(), 14.5f); for (auto& l : bodyLines) Colored(kInk, l.empty() ? " " : l.c_str()); }
            if (!m.link.empty()) { if (Btn("OPEN THE LINK", Subtle)) OpenUrl(m.link); }
            ImGui::EndGroup();
            if (m.dismissible) {
                ImGui::SetCursorScreenPos(ImVec2(p.x + w - 34 * k, p.y + 8 * k));
                if (Btn("x##dismiss", Subtle, ImVec2(26 * k, 24 * k))) M.DismissMessage(m.id);
                Tooltip("Dismiss");
            }
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 10 * k));
            ImGui::Dummy(ImVec2(w, 0));
            used += h + 10 * k;
            ImGui::PopID();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    PopPaperStyle();
    return used;
}

void ReleaseTextures() { g_tex.Clear(); }

}  // namespace dtmm::ui

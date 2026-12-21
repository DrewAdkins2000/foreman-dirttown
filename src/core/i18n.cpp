#include "i18n.h"
#include "json.h"
#include "util.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace dtmm::i18n {

namespace {

struct Pack { Language lang; std::unordered_map<std::string, std::string> strings; std::unordered_map<std::string, std::vector<std::string>> plurals; };

std::shared_mutex g_mu;
std::filesystem::path g_dir;
std::vector<Language> g_langs;                         // the files found (not English)
std::string g_current = "en";
bool g_english = false;                               // the font can't draw it
std::unordered_map<std::string, std::string> g_table; // english -> translated, for the current language
std::unordered_map<std::string, std::string> g_ids;   // "label##id" -> "translated##id"
std::string g_sample;
std::unordered_map<std::string, std::vector<std::string>> g_plural;   // english plural -> the language's forms

std::string Norm(std::string c) {
    std::replace(c.begin(), c.end(), '_', '-');
    return Lower(Trim(c));
}

bool LoadFile(const std::filesystem::path& f, Pack& out) {
    std::string text;
    if (!ReadFileText(f, text)) return false;
    Json j = Json::parse(text);
    if (!j.isObject()) return false;
    out.lang.code = U(f.stem().wstring());
    out.lang.name = j["language"].str();
    out.lang.english = j["english"].str();
    out.lang.sample = j["sample"].str();
    if (out.lang.name.empty()) out.lang.name = out.lang.code;
    for (auto& kv : j["strings"].members()) {
        if (kv.second.isArray()) {
            std::vector<std::string> forms;
            for (auto& f : kv.second.items()) forms.push_back(f.str());
            if (!forms.empty()) out.plurals[kv.first] = forms;
        } else if (!kv.second.str().empty()) out.strings[kv.first] = kv.second.str();
    }
    return true;
}

// the file for a choice: "pt-BR" -> pt-BR.json, else pt.json, else any pt-*.json
std::filesystem::path FileFor(const std::string& choice) {
    std::string want = Norm(choice);
    if (want.empty() || want == "en" || want.rfind("en-", 0) == 0) return {};
    std::string base = want.substr(0, want.find('-'));
    std::filesystem::path exact, baseOnly, sameBase;
    for (auto& l : g_langs) {
        std::string c = Norm(l.code);
        auto p = g_dir / (W(l.code) + L".json");
        if (c == want) exact = p;
        else if (c == base) baseOnly = p;
        else if (c.rfind(base + "-", 0) == 0 && sameBase.empty()) sameBase = p;
    }
    return !exact.empty() ? exact : !baseOnly.empty() ? baseOnly : sameBase;
}

void Apply(const std::string& choice) {
    // caller holds g_mu exclusively
    g_table.clear();
    g_ids.clear();
    g_plural.clear();
    g_current = "en";
    g_sample.clear();
    std::string c = choice.empty() || Norm(choice) == "auto" ? WindowsLanguage() : choice;
    std::filesystem::path f = FileFor(c);
    Pack p;
    if (f.empty() || !LoadFile(f, p)) {
        Log("language: English (%s has no language file)", c.c_str());
        return;
    }
    g_table = std::move(p.strings);
    g_plural = std::move(p.plurals);
    g_current = p.lang.code;
    g_sample = p.lang.sample;
    Log("language: %s (%s), %zu texts", p.lang.name.c_str(), p.lang.code.c_str(), g_table.size());
}

}  // namespace

std::string WindowsLanguage() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    LANGID ui = GetUserDefaultUILanguage();
    if (LCIDToLocaleName(MAKELCID(ui, SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0) > 0) return U(std::wstring(name));
    if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) > 0) return U(std::wstring(name));
    return "en-US";
}

void Init(const std::filesystem::path& dir, const std::string& choice) {
    std::unique_lock<std::shared_mutex> lk(g_mu);
    g_dir = dir;
    g_langs.clear();
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec) || Lower(U(e.path().extension().wstring())) != ".json") continue;
        Pack p;
        if (LoadFile(e.path(), p) && Norm(p.lang.code) != "en") g_langs.push_back(p.lang);
    }
    std::sort(g_langs.begin(), g_langs.end(), [](const Language& a, const Language& b) { return a.code < b.code; });
    Apply(choice);
}

void SetLanguage(const std::string& choice) {
    std::unique_lock<std::shared_mutex> lk(g_mu);
    g_english = false;
    Apply(choice);
}

std::vector<Language> Available() {
    std::shared_lock<std::shared_mutex> lk(g_mu);
    std::vector<Language> out{{"en", "English", "English", ""}};
    out.insert(out.end(), g_langs.begin(), g_langs.end());
    return out;
}
std::string Current() { std::shared_lock<std::shared_mutex> lk(g_mu); return g_english ? "en" : g_current; }
std::string Sample() { std::shared_lock<std::shared_mutex> lk(g_mu); return g_english ? "" : g_sample; }
void UseEnglish(bool on) {
    std::unique_lock<std::shared_mutex> lk(g_mu);
    if (g_english != on) Log("language: %s", on ? "the game's font has no letters for it: English" : "back on");
    g_english = on;
}

const char* T(const char* english) {
    if (!english || !*english) return english;
    {
        std::shared_lock<std::shared_mutex> lk(g_mu);
        if (g_english || g_table.empty()) return english;
        auto it = g_table.find(english);
        if (it != g_table.end()) return it->second.c_str();
        const char* id = strstr(english, "##");
        if (!id) return english;
        auto hit = g_ids.find(english);
        if (hit != g_ids.end()) return hit->second.c_str();
    }
    // "LABEL##id": translate the label, keep the id
    std::unique_lock<std::shared_mutex> lk(g_mu);
    const char* id = strstr(english, "##");
    auto it = g_table.find(std::string(english, id - english));
    if (it == g_table.end()) return english;
    if (g_ids.size() > 4000) g_ids.clear();   // labels made on the fly: keep the cache small
    auto& slot = g_ids[english];
    slot = it->second + id;
    return slot.c_str();
}
std::string T(const std::string& english) { return T(english.c_str()); }

// which plural form, by the language's rule (the CLDR rules for whole numbers)
static size_t PluralForm(const std::string& code, long long n) {
    std::string base = Lower(code.substr(0, code.find('-')));
    long long a = n < 0 ? -n : n, d = a % 10, h = a % 100;
    if (base == "ru" || base == "uk" || base == "be") return d == 1 && h != 11 ? 0 : d >= 2 && d <= 4 && (h < 12 || h > 14) ? 1 : 2;
    if (base == "pl") return a == 1 ? 0 : d >= 2 && d <= 4 && (h < 12 || h > 14) ? 1 : 2;
    if (base == "cs" || base == "sk") return a == 1 ? 0 : a >= 2 && a <= 4 ? 1 : 2;
    if (base == "fr" || Lower(code) == "pt-br") return a <= 1 ? 0 : 1;
    if (base == "zh" || base == "ja" || base == "ko" || base == "tr" || base == "vi" || base == "th") return 0;
    return a == 1 ? 0 : 1;
}

const char* N(const char* one, const char* other, long long n) {
    {
        std::shared_lock<std::shared_mutex> lk(g_mu);
        if (!g_english) {
            auto it = g_plural.find(other);
            if (it != g_plural.end()) {
                size_t f = std::min(PluralForm(g_current, n), it->second.size() - 1);
                return it->second[f].c_str();
            }
        }
    }
    return n == 1 ? T(one) : T(other);
}

}  // namespace dtmm::i18n

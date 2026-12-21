// Foreman's languages. The English text is the key (gettext style): TR("Install") gives the player's language, or
// the English text itself when the language has no entry for it. Languages are JSON files in
// mods\mod_manager\lang\<code>.json:
//   {"language": "Deutsch", "english": "German", "sample": "äöüß", "strings": {"Install": "Installieren", ...,
//    "%d mods": ["%d Mod", "%d Mods"]}}
// "sample" holds letters the language needs; when the game's font has none of them the manager stays in English.
// A text with "##" (a Dear ImGui label with an id) has only the part before "##" translated.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace dtmm::i18n {

struct Language { std::string code, name, english, sample; };

// Reads the language files in dir. choice: a code ("de", "pt-BR"), or "auto"/"" for the Windows display language.
void Init(const std::filesystem::path& dir, const std::string& choice);
void SetLanguage(const std::string& choice);       // switches at once ("auto" = Windows' language)
std::vector<Language> Available();                  // English first, then the files found
std::string Current();                              // the code in use ("en" when none)
std::string WindowsLanguage();                      // "de-DE", "pt-BR"... the Windows display language
// The letters the current language needs (UTF-8), "" for English / none given.
std::string Sample();
// The game's font can't draw this language: show English (the UI calls this after a font check).
void UseEnglish(bool on);

// The text in the player's language. The pointer stays valid until the language changes.
const char* T(const char* english);
std::string T(const std::string& english);
// A text with a number: the English singular and plural, the number picks the form. In a language file the plural
// is the key and its value is a list of forms, in the language's order (Russian/Polish: one, few, many).
// Returns the form to pass to Fmt.
const char* N(const char* one, const char* other, long long n);

}  // namespace dtmm::i18n

#define TR(s) ::dtmm::i18n::T(s)
#define TRN(one, other, n) ::dtmm::i18n::N(one, other, (long long)(n))

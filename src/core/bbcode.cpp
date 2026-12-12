// Nexus descriptions: BBCode mixed with a little HTML (<br />, &amp;...). Turned into lines of styled spans.
#include "manager.h"
#include "util.h"

#include <algorithm>

namespace dtmm {

static std::string HtmlEntities(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { o += s[i]; continue; }
        size_t e = s.find(';', i);
        if (e == std::string::npos || e - i > 10) { o += s[i]; continue; }
        std::string n = s.substr(i + 1, e - i - 1);
        std::string r;
        if (n == "amp") r = "&"; else if (n == "lt") r = "<"; else if (n == "gt") r = ">"; else if (n == "quot") r = "\"";
        else if (n == "apos" || n == "#39") r = "'"; else if (n == "nbsp") r = " ";
        else if (!n.empty() && n[0] == '#') {
            unsigned cp = n.size() > 1 && (n[1] == 'x' || n[1] == 'X') ? strtoul(n.c_str() + 2, nullptr, 16) : strtoul(n.c_str() + 1, nullptr, 10);
            if (cp) r = U(std::wstring(1, (wchar_t)(cp < 0x10000 ? cp : 0xFFFD)));
        }
        if (r.empty()) { o += s[i]; continue; }
        o += r;
        i = e;
    }
    return o;
}

std::vector<RichLine> ParseBBCode(const std::string& in) {
    std::string s = FixMojibake(in);
    s = Replace(s, "\r", "");
    // <br /> and \n both end a line; Nexus writes "\n<br />" for one break
    s = Replace(s, "\n<br />", "\n");
    s = Replace(s, "<br />", "\n");
    s = Replace(s, "<br/>", "\n");
    s = Replace(s, "<br>", "\n");

    std::vector<RichLine> lines;
    RichLine cur;
    RichSpan span;
    int bold = 0, italic = 0, heading = 0, listDepth = 0;
    std::string link;
    bool inBullet = false;
    auto flushSpan = [&] {
        if (span.text.empty()) return;
        span.bold = bold > 0 || heading > 0;
        span.italic = italic > 0;
        span.link = link;
        cur.spans.push_back(span);
        span = RichSpan();
    };
    auto endLine = [&](bool force) {
        flushSpan();
        if (cur.spans.empty() && !force) return;
        if (heading > 0 && cur.kind == RichLine::Text) cur.kind = RichLine::Heading;
        if (inBullet) { cur.kind = RichLine::Bullet; cur.indent = std::max(0, listDepth - 1); }
        if (cur.spans.empty()) cur.kind = RichLine::Blank;
        lines.push_back(cur);
        cur = RichLine();
    };
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '\n') { endLine(true); i++; continue; }
        if (c == '[' || c == '<') {
            char close = c == '[' ? ']' : '>';
            size_t e = s.find(close, i);
            if (e != std::string::npos && e - i < 300) {
                std::string tag = Lower(s.substr(i + 1, e - i - 1));
                bool end = !tag.empty() && tag[0] == '/';
                std::string name = tag.substr(end ? 1 : 0);
                std::string arg;
                size_t eq = name.find('=');
                if (eq != std::string::npos) { arg = Trim(s.substr(i + 1 + (end ? 1 : 0) + eq + 1, e - i - 1 - (end ? 1 : 0) - eq - 1)); name = name.substr(0, eq); }
                size_t sp = name.find(' ');
                if (sp != std::string::npos) name = name.substr(0, sp);
                bool known = true;
                if (name == "b" || name == "strong") { flushSpan(); bold += end ? -1 : 1; }
                else if (name == "i" || name == "em") { flushSpan(); italic += end ? -1 : 1; }
                else if (name == "size") {
                    flushSpan();
                    if (!end) { int n = atoi(arg.c_str()); heading += n >= 4 ? 1 : 0; cur.indent += 0; span = RichSpan(); if (n >= 4) {} }
                    else heading = std::max(0, heading - 1);
                }
                else if (name == "heading" || name == "h1" || name == "h2" || name == "h3") { flushSpan(); if (!end) { endLine(false); heading++; } else { endLine(false); heading = std::max(0, heading - 1); } }
                else if (name == "url" || name == "a") {
                    flushSpan();
                    if (!end) {
                        if (!arg.empty()) {
                            std::string a = arg;
                            if (!a.empty() && (a[0] == '"' || a[0] == '\'')) a = a.substr(1, a.size() - 2);
                            link = a;
                        } else {
                            // [url]https://...[/url]
                            size_t ce = Lower(s).find(c == '[' ? "[/url]" : "</a>", e);
                            if (ce != std::string::npos) link = Trim(s.substr(e + 1, ce - e - 1));
                        }
                        if (name == "a") {
                            size_t h = tag.find("href=");
                            if (h != std::string::npos) {
                                std::string rest = s.substr(i + 1 + h + 5);
                                char q = rest.empty() ? 0 : rest[0];
                                if (q == '"' || q == '\'') link = rest.substr(1, rest.find(q, 1) - 1);
                            }
                        }
                    } else link.clear();
                }
                else if (name == "list" || name == "ul" || name == "ol") { endLine(false); listDepth += end ? -1 : 1; if (listDepth < 0) listDepth = 0; if (end) inBullet = false; }
                else if (name == "*" || name == "li") { if (end) { endLine(false); inBullet = false; } else { endLine(false); inBullet = true; } }
                else if (name == "line" || name == "hr") { endLine(false); RichLine r; r.kind = RichLine::Rule; lines.push_back(r); }
                else if (name == "img") {
                    // keep pictures as a link
                    size_t ce = Lower(s).find("[/img]", e);
                    if (!end && ce != std::string::npos) {
                        flushSpan();
                        std::string url = Trim(s.substr(e + 1, ce - e - 1));
                        RichSpan p; p.text = "[picture]"; p.link = url; p.italic = true;
                        cur.spans.push_back(p);
                        i = ce + 6;
                        continue;
                    }
                }
                else if (name == "youtube") {
                    size_t ce = Lower(s).find("[/youtube]", e);
                    if (!end && ce != std::string::npos) {
                        flushSpan();
                        std::string id = Trim(s.substr(e + 1, ce - e - 1));
                        RichSpan p; p.text = "[video]"; p.link = "https://www.youtube.com/watch?v=" + id; p.italic = true;
                        cur.spans.push_back(p);
                        i = ce + 10;
                        continue;
                    }
                }
                else if (name == "color" || name == "font" || name == "center" || name == "right" || name == "left" || name == "u" || name == "s" ||
                         name == "quote" || name == "code" || name == "spoiler" || name == "span" || name == "div" || name == "p" || name == "justify" ||
                         name == "style" || name == "indent")
                    { if ((name == "p" || name == "div" || name == "quote" || name == "center") && end) endLine(false); }
                else known = false;
                if (known) { i = e + 1; continue; }
            }
        }
        span.text += c;
        i++;
    }
    endLine(false);
    for (auto& l : lines) for (auto& sp : l.spans) sp.text = HtmlEntities(sp.text);
    // trim: no runs of blank lines, none at the ends
    std::vector<RichLine> out;
    for (auto& l : lines) {
        bool blank = l.kind == RichLine::Blank;
        if (!blank) {
            bool allSpace = true;
            for (auto& sp : l.spans) if (!Trim(sp.text).empty()) { allSpace = false; break; }
            if (allSpace && l.kind != RichLine::Rule) blank = true;
        }
        if (blank) { if (!out.empty() && out.back().kind != RichLine::Blank) { RichLine b; b.kind = RichLine::Blank; out.push_back(b); } continue; }
        // trim leading spaces of the first span
        if (!l.spans.empty()) {
            std::string& t = l.spans[0].text;
            size_t a = 0; while (a < t.size() && t[a] == ' ') a++;
            t.erase(0, a);
        }
        out.push_back(l);
    }
    while (!out.empty() && out.back().kind == RichLine::Blank) out.pop_back();
    return out;
}

std::vector<int> RequiredModsFromDescription(const std::string& bb, int selfId) {
    static const char* words[] = {"require", "needs", "need ", "needed", "dependenc", "depends", "prerequisite", "requis", "obligatoire",
                                  "benötigt", "erforderlich", "voraussetzung", "necesita", "necessario", "wymagane", "must have", "must be installed"};
    std::vector<int> out;
    auto lines = ParseBBCode(bb);
    bool inReqSection = false;
    for (auto& l : lines) {
        std::string text;
        std::vector<std::string> links;
        for (auto& sp : l.spans) { text += sp.text; if (!sp.link.empty()) links.push_back(sp.link); }
        // bare links in the text too
        std::string lt = Lower(text);
        size_t at = 0;
        while ((at = lt.find("nexusmods.com/dirttown/mods/", at)) != std::string::npos) { links.push_back(text.substr(at)); at += 10; }
        bool says = false;
        for (auto w : words) if (lt.find(w) != std::string::npos) { says = true; break; }
        if (l.kind == RichLine::Heading) { inReqSection = says; if (!says) continue; }
        if (!says && !(inReqSection && l.kind == RichLine::Bullet)) continue;
        for (auto& lk : links) {
            std::string ll = Lower(lk);
            size_t p = ll.find("nexusmods.com/dirttown/mods/");
            if (p == std::string::npos) continue;
            int id = atoi(ll.c_str() + p + 28);
            if (id > 0 && id != selfId && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
        }
    }
    return out;
}

std::string BBCodeToPlain(const std::string& bb) {
    std::string o;
    for (auto& l : ParseBBCode(bb)) {
        if (l.kind == RichLine::Bullet) o += "- ";
        for (auto& s : l.spans) o += s.text;
        o += '\n';
    }
    return Trim(o);
}

}  // namespace dtmm

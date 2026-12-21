"""Foreman's translatable texts.

  python tools/i18n_strings.py list                 every English text the manager shows (JSON list)
  python tools/i18n_strings.py check                per language file: how many texts it has, which are missing, wrong placeholders
  python tools/i18n_strings.py numbered             the texts numbered, for a translation sheet
  python tools/i18n_strings.py build <code> <tsv>   writes package/mod_manager/lang/<code>.json from a translation
                                                    sheet: "<english>\\t<translation>" lines; a plural is
                                                    "<english plural>\\t<form1>|<form2>|..."; header lines
                                                    "#language <name>", "#english <name>", "#sample <letters>"

The English text is the key (see src/core/i18n.h). Texts are found in TR("...") and TRN("...", "...") anywhere, and
in the manager window's code (src/ui/manager_ui.cpp), whose text helpers translate what they are given.
"""
import json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG = os.path.join(ROOT, "package", "mod_manager", "lang")
SOURCES = ["src/ui/manager_ui.cpp", "src/core/manager.cpp", "src/core/packs.cpp", "src/core/modlib.cpp",
           "src/core/gamemods.cpp", "src/core/util.cpp", "src/mod/dt_modmanager.cpp"]

TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)\'|[A-Za-z_][A-Za-z_0-9:]*|\S', re.S)


def unescape(s):
    return re.sub(r'\\(x[0-9a-fA-F]{2}|.)', lambda m: {'n': '\n', 't': '\t', '"': '"', '\\': '\\', "'": "'"}.get(m.group(1), m.group(1)) if not m.group(1).startswith('x') else chr(int(m.group(1)[1:], 16)), s)


def tokens(text):
    """C++ tokens with adjacent string literals joined: ("str", value) / ("id", name) / ("p", char)."""
    out = []
    for m in TOKEN.finditer(text):
        t = m.group(0)
        if t.startswith("//") or t.startswith("/*"):
            continue
        if t.startswith('"'):
            v = unescape(t[1:-1])
            if out and out[-1][0] == "str" and out[-1][2]:
                out[-1] = ("str", out[-1][1] + v, True)
            else:
                out.append(("str", v, True))
            continue
        out.append(("id", t, False) if re.match(r'[A-Za-z_]', t) else ("p", t, False))
    return out


# texts that are not words for players: names, file contents, ids
SKIP = {"DT", "FOREMAN", "Foreman ", "Finepoint Interactive", "FM-XXXXXX", ".ini  ·  ", "extended luau = true",
        "extended luau = false", "line %zu: a [[table]] without ]]", "line %zu: no '='", "README", "ZIP"}


def looks_like_text(s):
    if s in SKIP:
        return False
    if len(s) < 2 or not re.search(r'[A-Za-z]{2}', s):
        return False
    if re.match(r'^(https?:|steam:|file:|##)', s) or re.match(r'^[a-z_0-9.\-/\\:]+$', s) or re.match(r'^[A-Za-z]+[A-Z][a-z]', s) and ' ' not in s:
        return False
    if s.startswith("%") and not re.search(r"[A-Za-z]{2}", s.replace("%s", "").replace("%d", "")):
        return False
    return True


def collect():
    keys, plurals = [], []
    seen = set()

    def add(s):
        if "##" in s:
            s = s.split("##")[0]
        if s and s not in seen and looks_like_text(s):
            seen.add(s)
            keys.append(s)

    for rel in SOURCES:
        text = open(os.path.join(ROOT, rel), encoding="utf-8-sig").read()
        toks = tokens(text)
        whole = rel.endswith("manager_ui.cpp")
        for i, t in enumerate(toks):
            if t[0] == "id" and t[1] in ("TR", "TRN") and i + 1 < len(toks) and toks[i + 1][1] == "(":
                depth, lits, j = 0, [], i + 1
                while j < len(toks):
                    if toks[j][1] == "(":
                        depth += 1
                    elif toks[j][1] == ")":
                        depth -= 1
                        if depth == 0:
                            break
                    elif toks[j][0] == "str":
                        lits.append(toks[j][1])
                    j += 1
                if t[1] == "TRN" and len(lits) >= 2:
                    plurals.append((lits[0], lits[1]))
                    seen.add(lits[0]); seen.add(lits[1])
                else:
                    for s in lits:
                        add(s)
            elif whole and t[0] == "str":
                prev = toks[i - 1][1] if i else ""
                if prev in ("Log", "LogInit"):
                    continue
                add(t[1])
            elif not whole and t[0] == "str" and shown_in_core(toks, i):
                add(t[1])
    return keys, plurals


def shown_in_core(toks, i):
    """A literal in a core file that reaches the player whole: inside Notify(...), or in a statement that sets a
    message (*msg = ..., error = ..., gameDirError_ = ...). Notify translates whole messages."""
    depth = 0
    j = i - 1
    while j >= 0:
        v = toks[j][1]
        if v == ";" or v == "{" or v == "}":
            break
        if v == ")":
            depth += 1
        elif v == "(":
            if depth == 0 and j > 0 and toks[j - 1][1] in ("Notify", "Log"):
                return toks[j - 1][1] == "Notify"
            depth = max(0, depth - 1)
        elif v == "=" and j > 0 and toks[j - 1][1] in ("msg", "error", "gameDirError_", "lastCheckResult_"):
            return True
        j -= 1
    return False


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "list"
    keys, plurals = collect()
    if cmd == "list":
        print(json.dumps({"texts": keys, "plurals": plurals}, ensure_ascii=False, indent=1))
    elif cmd == "numbered":
        for i, k in enumerate(keys):
            print(f"{i}\t" + k.replace("\n", "\\n"))
        for i, p in enumerate(plurals):
            print(f"P{i}\t" + p[0] + "|" + p[1])
    elif cmd == "check":
        for f in sorted(os.listdir(LANG)):
            if not f.endswith(".json"):
                continue
            j = json.load(open(os.path.join(LANG, f), encoding="utf-8"))
            have = j.get("strings", {})
            missing = [k for k in keys if k not in have] + [p[1] for p in plurals if p[1] not in have]
            # a translation must keep the English text's %s/%d placeholders, in the same order
            spec = re.compile(r"%[-0-9.]*(?:lld|lu|ld|[sdu])")
            bad = [(k, t) for k, v in have.items() for t in (v if isinstance(v, list) else [v])
                   if spec.findall(k) != spec.findall(t)]
            print(f"{f}: {len(have)} texts, {len(missing)} missing, {len(bad)} with wrong placeholders")
            for k, t in bad:
                print("    placeholders differ:", repr(k), "->", repr(t))
            for k in missing[: int(os.environ.get("SHOW", "0"))]:
                print("   ", repr(k))
    elif cmd == "build":
        code, sheet = sys.argv[2], sys.argv[3]
        out = {"language": "", "english": "", "sample": "", "strings": {}}
        for line in open(sheet, encoding="utf-8"):
            line = line.rstrip("\n")
            if not line.strip():
                continue
            if line.startswith("#"):
                k, _, v = line[1:].partition(" ")
                if k in ("language", "english", "sample"):
                    out[k] = v.strip()
                continue
            en, _, tr = line.partition("\t")
            # a sheet may name a text by its number in "list" order (N, or Pn for a plural)
            if re.fullmatch(r"\d+", en) and int(en) < len(keys):
                en = keys[int(en)]
            elif re.fullmatch(r"P\d+", en) and int(en[1:]) < len(plurals):
                en = plurals[int(en[1:])][1]
            en, tr = en.replace("\\n", "\n"), tr.replace("\\n", "\n")
            if not tr:
                continue
            out["strings"][en] = tr.split("|") if any(p[1] == en for p in plurals) else tr
        os.makedirs(LANG, exist_ok=True)
        with open(os.path.join(LANG, code + ".json"), "w", encoding="utf-8") as f:
            json.dump(out, f, ensure_ascii=False, indent=1)
        print(code, len(out["strings"]), "texts")


if __name__ == "__main__":
    main()

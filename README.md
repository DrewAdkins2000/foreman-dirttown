# Foreman - Dirt Town Mod Manager

An in-game mod browser/manager for Dirt Town (Nexus Mods) and its own mod loader (Foreman). Foreman is a traditional mod: everything runs inside the game. There is no installer, desktop app, overlay, `nxm://` handler or Windows task.

## Install (players)

Extract `Foreman-<version>.zip` into the game folder, next to `dirttown.exe`. It holds `version.dll` (the loader), `mods\foreman` and `mods\mod_manager`. Uninstall: delete those and `mods\.manager`.

## Build

Visual Studio 2022 (C++ workload). Run `build.bat`. Outputs:

| File | What |
|---|---|
| `build\out\version.dll` | **Foreman**, the mod loader (a `version.dll` proxy next to `dirttown.exe`) |
| `build\out\dt_modmanager.dll` | the in-game manager, a code mod in `mods\mod_manager` |
| `build\payload\` | the files laid out like the game folder |
| `dist\Foreman-<version>.zip` | the download (`build\payload` zipped; `tools\make_zip.ps1` prints its sha256) |

`tests\make_release.ps1 -Version x.y.z` sets the version everywhere, builds, and prints what goes into `finepointinteractive.com/projects/dirttown/foreman/mod/latest.json` (`version`, `url`, `sha256`, `notes`), the manifest Foreman's in-game self-update reads.

## How it works without anything outside the game

* **Changes that need the game closed** (a mod whose DLL is loaded, a removal, the game's own Mods page switches): the manager queues them in `mods\.manager\pending.json` and Foreman's loader applies them at the next game start, before any mod or chained loader loads.
* **Replacing files that are in use** (Foreman updating itself, Repair): a loaded DLL can't be overwritten, but it can be renamed, so it is moved to `mods\.manager\trash` and the new file copied in. The loader empties the trash at the next start.
* **Foreman's own updates**: downloaded in the game from finepointinteractive.com (checked against the manifest's sha256) and put in place as above; they take over at the next game start.
* **Settings, log, downloads, caches**: `mods\.manager` (Foreman 2.x used `%LOCALAPPDATA%\DirtTownModManager`; its settings are brought over once).
* **Coming from Foreman 2.x**: at its first start Foreman 3 removes the old desktop app, its shortcuts, the "Foreman Update" task and the `nxm://` handler (giving `nxm://` back to the program that had it). It never runs the old uninstaller, which would delete `mods\mod_manager`.

## Layout

| Folder | What |
|---|---|
| `src\loader` | Foreman: entry-point hook, mods folder, data-file overrides (game file reader found by signature), maps and official-format machines into profiles, settings files, code mods, frame events through the game's own Dear ImGui context hooks (no game addresses), Foreman API + Dirt Town Mod Loader-compatible `ModLoaderApi` |
| `src\core` | the manager's engine: Nexus API (public GraphQL v2 for browsing/updates, REST v1 with a key), downloads, archive extraction (Windows' `tar.exe`), mod library (enable/disable, install, uninstall, profiles, conflicts, pending changes), auto-updates and requirements |
| `src\ui` | the manager window (Dear ImGui), drawn with the game's own context |
| `src\mod` | the in-game code mod |
| `package` | the READMEs, `mod.toml` and logo that go into the zip |
| `tools` | `make_zip.ps1` (used by `build.bat`), Nexus images, reverse-engineering helpers |
| `sdk` | `foreman.h` (Foreman's API), `modloader.h` (the community loader API Foreman also answers), `imconfig_game.h`, `paper.h` |
| `third_party` | Dear ImGui 1.92.9 docking (the game's version) |

## In the game

Ctrl+M (setting `open mod manager` in `mod_configs\mod_manager.ini`) on the main menu or in a site.

## Languages

The manager's text goes through `src\core\i18n` (`TR("English")`, `TRN(one, other, n)`); the English text is the key. Translations are `package\mod_manager\lang\<code>.json` (installed to `mods\mod_manager\lang`): `{"language", "english", "sample", "strings": {english: translation, or a list of plural forms}}`. The setting `language` is `auto` (the Windows display language) or a code. If the game's font has none of a language's `sample` letters, the manager stays in English.

`python tools\i18n_strings.py check` lists, per language, the texts that are missing or whose `%s`/`%d` placeholders differ; `list`/`numbered` print every text, and `build <code> <sheet.tsv>` writes a language file from a sheet.

## Downloads from Nexus Mods

* No key: Install opens the mod's Nexus page; "Manual download" there, and the manager installs the file the browser saves to Downloads.
* With a personal API key (Settings): one-click for Premium accounts; free accounts click "Slow download" once (Nexus' rule).
* "Sign in with Nexus" (SSO) appears when `ssoAppSlug` is set in `<game>\mods\.manager\settings.json`; that needs an application registered with Nexus Mods.

# Foreman - Dirt Town Mod Manager

An in-game mod browser/manager for Dirt Town (Nexus Mods), its own mod loader (Foreman), a desktop app, and an installer.

## Build

The Nexus Mods download (from 1.1.1) is the installer without the files inside it, beside a `Foreman files` folder:
`set LOOSE=1` then `build_setup.bat build\payload dist\loose\ForemanSetup.exe`, and zip `ForemanSetup.exe` with `build\payload` renamed to `Foreman files`.


Visual Studio 2022 (C++ workload). Run `build.bat`. Outputs (and `dist\ForemanSetup.exe`, the installer with everything inside it):

| File | What |
|---|---|
| `build\out\version.dll` | **Foreman**, the mod loader (a `version.dll` proxy next to `dirttown.exe`) |
| `build\out\dt_modmanager.dll` | the in-game manager, a code mod in `mods\mod_manager` |
| `build\out\DirtTownModManager.exe` | desktop app; also the `nxm://` handler, the overlay over the game, and the "apply after the game closes" helper |
| `dist\DirtTownModManagerSetup.exe` | the installer (everything above, packed) |

## Layout

| Folder | What |
|---|---|
| `src\loader` | Foreman: entry-point hook, mods folder, data-file overrides (game file reader found by signature), maps and official-format machines into profiles, settings files, code mods, frame events through the game's own Dear ImGui context hooks (no game addresses), Foreman API + Dirt Town Mod Loader-compatible `ModLoaderApi` |
| `src\core` | the manager's engine: Nexus API (public GraphQL v2 for browsing/updates, REST v1 with a key), downloads, archive extraction (Windows' `tar.exe`), mod library (enable/disable, install, uninstall, profiles, conflicts, pending changes), auto-updates and requirements |
| `src\ui` | the manager window (Dear ImGui), shared by the game, the overlay and the desktop app |
| `src\mod` | the in-game code mod |
| `src\app`, `src\host` | desktop app and its Win32/D3D11 window host (also overlay mode) |
| `src\setup`, `tools` | installer and its payload packer |
| `sdk` | `foreman.h` (Foreman's API), `modloader.h` (the community loader API Foreman also answers), `imconfig_game.h`, `paper.h` |
| `third_party` | Dear ImGui 1.92.9 docking (the game's version) |

## In the game

Ctrl+M (setting `open mod manager` in `mod_configs\mod_manager.ini`) on the main menu or in a site.

## Downloads from Nexus Mods

* No key: Install opens the mod's Nexus page; "Manual download" there, and the manager installs the file the browser saves to Downloads.
* With a personal API key (Settings): one-click for Premium accounts; free accounts click "Slow download" once (Nexus' rule).
* "Sign in with Nexus" (SSO) appears when `ssoAppSlug` is set in `%LOCALAPPDATA%\DirtTownModManager\settings.json`; that needs an application registered with Nexus Mods.

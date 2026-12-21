FOREMAN MOD LOADER 3.0.0  (part of Foreman - Dirt Town Mod Manager)

One file, version.dll, next to dirttown.exe. It loads Dirt Town mods and changes nothing in the game's own
files. It comes in the Foreman zip (extract it into the game folder); the manager in the game keeps it up to date.

WHAT IT DOES AT EVERY START
  * First, the changes the manager could not make while the game ran (updates of mods whose code was running,
    removals, the game's own Mods page switches): they go in before any mod loads.
  * Reads the mods folder (next to dirttown.exe): a mod is a folder or a .zip with a mod.toml, an override\
    folder, a sites\ folder or a .dll. Put _ in front of a name to switch it off (Foreman does this).
  * Serves the mods' game files to the game (override\<data path>, or files next to mod.toml).
    When two mods give the same file, the folder that sorts last wins; mods\foreman.log says CONFLICT.
  * Copies maps (sites\<site>) and machines in the game's own mod format (official\<folder>) into your
    profile, and takes them out again when the mod is gone or switched off.
  * Writes each mod's settings file: mod_configs\<mod>.ini (edit it while the game runs).
  * Runs code mods (a mod's top-level .dll files), also code mods made for the Dirt Town Mod Loader:
    Foreman answers that loader's API too (ModLoaderApi).
  * Hooks the game's Dear ImGui frame (main menu and sites) for mods' windows and its notes on screen.
  * The spawner: finds the game's own "spawn beside" routine and the site's step by themselves (no address pinned
    to a game build) and puts machines beside the player there. "spawner: ready" in foreman.log when it is on.
  * A free mouse in a site for windows that ask for it (FreeMouse): the cursor is let go, the camera stays still.
  * Game updates: every hook finds its place by itself, more than one way, so a new Dirt Town build needs no Foreman
    update in most cases. When something is still not found, Foreman asks finepointinteractive.com once for that
    build's fix-up file (projects/dirttown/foreman/compat/<build>.json: addresses and numbers only, checked against
    the game before use; only the build id is sent) and keeps it in mods\.foreman\compat. What it found is in
    mods\.foreman\health.json and on the last "health:" line of foreman.log.

WHAT TO EXPECT FROM MODS MADE FOR THE DIRT TOWN MOD LOADER
  Their files, maps, settings, keys, windows (frame event) and HookCall work. Events inside the game's own
  code that that loader adds per game build (tick, physics, draw items, machine panel, camera, Luau and shop
  rows) are answered "not available", exactly as that loader does on a game build it does
  not know; each mod decides what still works without them. mods\foreman.log lists what every mod asked for.

FILES
  version.dll                 Foreman (next to dirttown.exe)
  mods\foreman\               this folder: README, the SDK (foreman.h, modloader.h) and a spare copy (version.dll.spare)
  mods\foreman.log            what happened at the last start (send it when you ask for help)
  mods\.foreman\              its records (maps and machines it copied, loaders it replaced)
  mod_configs\foreman.ini     its own settings

MAKING MODS
  foreman.h: FmBind(), then Subscribe(mod, FM_FRAME, fn, user), Setting/KeyPressed, Toast, ImGui (the game's
  Dear ImGui 1.92.9 docking context and fonts), DataOverride, HookCall; from API version 2 (Foreman 1.1.0)
  SpawnerState/SpawnerClasses/Spawn/SpawnResult and FreeMouse. Mods written against modloader.h (MLBind) work
  unchanged, and their FreeMouse frees the mouse too.

Copyright (c) 2026 Finepoint Interactive. All rights reserved. See LICENSE.txt (mods may include foreman.h).

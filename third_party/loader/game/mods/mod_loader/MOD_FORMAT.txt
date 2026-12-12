# Dirt Town mod format (Mod Loader 2.0)

A plain, open format for Dirt Town mods: a folder or a zip with a `mod.toml`, read by one small `version.dll`.
No launcher, no installer, no changes to `dirttown.exe` or `data.pack` on disk.

This is the field-by-field reference. For a step-by-step guide see `MAKING_MODS.md` (or `QUICKSTART.md` for a
first mod in 15 minutes); for code mods, `CODE_MODS.md`; for models, `MODELS.md`; when something does not work,
`TROUBLESHOOTING.md`. All in the docs folder on GitHub: https://github.com/veilednet/DirtTownModLoader/tree/main/docs

## For players

1. **Once:** put the loader's `version.dll` next to `dirttown.exe`.
2. **Each mod:** drop its zip (or its unzipped folder) into `Dirt Town\mods\`. Start the game.

- To **turn a mod off**, put `_` in front of its name (`_MyTruck.zip`) or delete it.
- To **update a mod**, replace its zip. Nothing else changes.
- Settings that can be changed are written to `Dirt Town\mod_configs\<mod>.ini` the first time the mod loads.
- If something is wrong (a game build the loader or a mod is not made for, a mod needs a newer loader, a zip is damaged, a mod was made for
  another loader), a message box says so **once**. `mods\modloader.log` has the details.

Machines from `[[catalog]]` rows and the store rows need the public build 0.1.0 9b728dc85f75. The F10 spawner and code
mods' events work on every build the loader knows (also staging d688fe6ae923 and 0.2.0 6567e33bb70c); on staging,
machines are made in the game's own format ([OFFICIAL_MODS.md](OFFICIAL_MODS.md)). File-only mods (maps, textures,
data tweaks) work on any build. See [GAME_VERSIONS.md](GAME_VERSIONS.md).

## For modders

### Where a mod is

```
mods\<name>\              a folder
mods\<name>.zip           the same, zipped (unpacked once to mods\.unpacked\, again only when the zip changes)
mods\_<name>  .<name>     parked: not loaded
```

Inside a zip, the loader looks for the mod's folder, so all of these work:

```
MyTruck.zip
  mod.toml, machines\...                     the mod itself (its folder name is the zip's: "MyTruck")
  my_truck\mod.toml, ...                     one folder (named after the folder: "my_truck")
  mods\my_truck\mod.toml, ...                a zip made to unzip into the game folder ("my_truck")
```

The last layout is the recommended one: players can either drop the zip into `mods` or drag its `mods` folder into
the game folder, and the mod's folder name (which names its settings file) is the same both ways.

A mod's folder is one that holds a `mod.toml`, an `override\`, `sites\` or `loader\` folder, or a `.dll` (other
than `version.dll`). A zip can hold several. A folder in `mods\` beats a zip with a mod of the same name. Zips must
be normal zips (stored or Deflate, zip64 is fine); no passwords. A damaged file, or a path that leaves its folder
(`..\`), makes the whole zip refused. A zip with no mod folder in it is refused too.

### What a mod contains

```
mod.toml                          name, the loader it needs, store rows, settings (below)
machines\, ui\, sounds\, ...      game data files, by the same path as in the game's data (an overlay:
                                  the same path replaces the game's file, a new path adds one)
override\<data path>              the same, as a folder of its own (see below)
sites\<site>\<site>.toml          a site, copied into every player profile (removed again with the mod)
official\<folder>\                the mod's machines in the game's own format, copied to the game's mods folder
                                  on d688fe6ae923 and later (OFFICIAL_MODS.md); the mod is then handed to the game whole
*.dll                             code, loaded at start (only the mod's top folder); see "Code mods" below
README.txt, README.md, docs\      never served as game files
```

Two layouts for the data files:

- **Next to `mod.toml`** (needs a `mod.toml`): every file in the mod folder is served by its path, except
  `mod.toml`, a top-level `README.txt` / `README.md`, the `docs\` and `loader\` folders and top-level `.dll` / `.zip`
  files. Other extra files (a preview picture, a licence text) are served too; that is harmless.
- **In `override\`** (with or without a `mod.toml`): only the files in `override\` are served. When a mod has an
  `override\` folder, files next to `mod.toml` are not served.

A folder with game files but neither a `mod.toml` nor an `override\` folder is not read: add a `mod.toml` with a
`name` line.

When two mods give the same data file, the mod whose folder name sorts last wins, and the log says `CONFLICT`.
(Files next to a `mod.toml` are added after all `override\` folders, so they win over another mod's `override\`.)

### mod.toml

```toml
name = "My truck"               # shown in the spawner and the log (default: the folder name)
version = "1.0"                 # yours, for players
author = "you"
description = "A tri-axle dump truck."
loader = "2.0"                  # the oldest loader this mod works with (an older one skips it and says so)
enabled = true                  # false = not loaded
# game = ["9b728dc85f75"]       # only for mods with their own addresses: the game builds they are for (2.0.4)
needs = ["machines/hooklift_mytruck.mesh"]   # skipped (and logged) when one is missing
events = ["tick"]               # code mods only: the loader events its DLL uses (below)

[[setting]]                     # a line in mod_configs\<mod folder>.ini for players to edit
name = "raise bed"
default = "Up"                  # text, a number or true/false
help = "Hold to raise the bed."

[[catalog]]                     # a machine row: in the store, the spawner, saves and the station board
name = "hooklift_mytruck"       # the row name (unique across all mods)
display = "My truck"            # required
class = "hooklift"              # the game class it is built from
kind = "mytruck"                # loads machines/<class>_<kind>.toml (that file must be in the mod)
type = "machine"                # machine | attachment | towed (default machine)
price = 185000                  # with a price it is in the store
tagline = "Tri-axle dump truck."   # the store's line under the name
# carried = "tipper"            # hook truck: the class of the box it spawns carrying
# group = "..."                 # the editor's spawn-list group (default: its class's)
# trailer = "lowboy.toml"       # towed: machines/<file> joins the tractor's trailer list; its class is made
#                               #   spawnable on every map (ship.toml [items]), no site_edit needed
#                               # (a row whose class differs from its name has that class made spawnable too)
# water_tank = true             # towed: the loader's water tank (fill / spray keys in mod_configs\water_tanks.ini)
# loose_box = true              # a hook-truck box spawned on its own (Attachments); loads machines/<name>.toml
# box_prefix = "mytrbox_"       #   8 characters; a box whose name holds the first 4 is this box
# voice = "hauler"              # the game's hauler diesel; voice_turbo / voice_gain scale it (1 = as is),
#                               #   voice_spool sets its turbo spool time in seconds
# dump_only = true              # hook truck: the arm stays locked, the body only tips
# lift_axle_up = true           # hook truck: starts with its pusher axle raised
# anti_tip = true               # roll help: hard to tip with a full load (2.0.5)
# anti_tip_strength = 1         #   1 = normal, up to 3

[[site_edit]]                   # a text edit of a game data file, applied in memory
file = "props.toml"             # the data path
find = "old text"               # must occur exactly once, else the edit is skipped (logged)
replace = "new text"
# append = "text"               # or: added at the end of the file
```

Top-level keys:

| key | meaning |
|---|---|
| `name` | the mod's name in the spawner's tags, the log and its settings file's title |
| `version`, `author`, `description` | for players (the loader logs `version`) |
| `loader` | `"x.y"` or `"x.y.z"`: the oldest loader the mod works with; an older loader skips the mod and tells the player once |
| `game` | (2.0.4) `["9b728dc85f75", ...]`, one line: the game builds the mod is made for (full ids or their first 7+ digits, `"any"` = all). On another build the whole mod is skipped and the player told once. Leave it out unless the mod has addresses of its own: then it follows the loader. See [GAME_VERSIONS.md](GAME_VERSIONS.md) |
| `enabled` | `false`: the mod is not loaded at all (also its DLLs) |
| `needs` | files that must be there (paths relative to the mod folder, or to `override\` when the mod has one); one missing and the mod's files next to `mod.toml`, site edits and rows are skipped (the log says which file); an `override\` folder and DLLs are not held back by it |
| `events` | code mods: the events the DLL subscribes to; an event not named by any mod is not hooked |

`[[catalog]]` keys:

| key | meaning |
|---|---|
| `name` | the row name; unique across all mods; the name machines of this row get (`<name>`, `<name>_2`, ...) |
| `display` | the name players see (required) |
| `class` | the game class it is built from: `hooklift`, `tractor`, `excavator`, `bale_trailer`, `trailer`, ... |
| `kind` | a variant: the game loads `machines/<class>_<kind>.toml` for it, with its own spec |
| `type` | `machine`, `attachment` or `towed` (the spawner's tab) |
| `price`, `tagline` | the store entry (`shop.toml`); without a price the row is not in the store but can be spawned |
| `carried` | hook truck: the class of the box it starts with (for example `tipper`) |
| `group` | the editor's spawn-list group (machine rows); default: its class's |
| `trailer` | towed rows: the trailer's own file, `machines/<file>`. The file's `name` is the stock class it is built as, and it needs a `[frame]` with an `eye` |
| `water_tank` | towed rows: fill from water / spray out, keys in `mod_configs\water_tanks.ini` |
| `loose_box`, `box_prefix` | a hook-truck box on its own; see below |
| `voice`, `voice_turbo`, `voice_gain`, `voice_spool` | another engine sound (an engine of the game's `audio.toml`, for example `hauler`) and its tuning: `voice_turbo` (turbo whistle and intake) and `voice_gain` (loudness) are factors, `voice_spool` is the turbo's spool time in seconds; 0 or missing = as is |
| `dump_only`, `lift_axle_up` | hook trucks: the arm stays locked and the body only tips; the pusher axle starts raised |
| `anti_tip`, `anti_tip_strength` | (2.0.5) roll help for heavy machines and trailers. The game's loose load (dirt, gravel, sand ...) is its own simulation and leans on a light bed body with its full weight, which makes a full machine tip on small bumps. With `anti_tip` the bed body carries the load's mass (its weight on the ground stays the same) and the machine, bed and a mounted box are held together against rolling over past a few degrees, back toward the ground's lean only. It fades out past 30 degrees, so a machine driven off an edge still goes over. `anti_tip_strength`: 1 normal, up to 3 |

Limits and rules for rows:

- At most 87 rows from all installed mods together (the game has 40 and walks 127 at most; loaders before 2.2.2 took 24).
- A row without `name` or `display`, with a name used twice, with a `type` other than the three, with a `kind`
  whose `machines/<class>_<kind>.toml` is not in the mod, or with a `trailer` file that is missing or has no
  `name` / `[frame] eye`, is skipped and the log says why.
- Trailer rows are spawned from the spawner only when the row's name has at most 8 characters.
- At most 16 loose boxes. `box_prefix` must be exactly 8 characters (else it is made from the name: the first 4
  letters after `tipper_`, then `box_`). Any tipper-class box whose name holds the prefix's first 4 characters loads
  `machines/<row name>.toml`, so pick 4 characters that are also in your truck's row name (`d379` in
  `hooklift_d379` and `tipper_d379`).

The store picture is `ui/machines/<name>.jpg` (the class's own picture when the mod has none).

Moving parts are asked for by part names in a model: `hh_steer`, `hh_needle_rpm`, `hh_needle_speed`,
`hh_stage1`..`hh_stage9` (telescopic hoist stages between the rams `ram_barrel_l` and `ram_rod_l`), `hh_tandem_l` /
`hh_tandem_r`, `hh_pusher` / `hh_pusharm`, and on tractors `tandem_fl`, `tandem_fr`, `tandem_rl`, `tandem_rr`.

`[[byte_patch]]` (`exe_size`, `va`, `old`, `new`), from the Spawn Menu kit's format, is still read and applied when
`exe_size` matches, but new mods should not use it (see the rules below).

Keys a loader does not know are ignored, so `mod.toml` files made for other loaders (`id`, `depends`, ...) still
read; plain `[tables]` are ignored too. Write the top-level keys at the top of the file, before the first `[[...]]`.
A `mod.toml` that is not valid TOML is not used (the log names the line), and neither are the mod's files next to it.

On staging, a `[[site_edit]]` that replaces part of `machines/<id>.toml` can set `spawner_display`.
When the edit applies, F10 moves the existing stock machine row to **From mods** and uses this label.
The row keeps its original machine ID and station orders.

### Excavator buckets (2.3.1, staging 0.2.0 6567e33bb70c)

A mod can add buckets for the game's excavator, each with its own model, size and digging:

```toml
[[excavator_bucket]]
id = "wide_ditch"               # lower case, 2 to 12 letters, digits or _
display = "Wide ditching bucket"  # the name in F10
```

- The mod carries `machines/<id>.toml`: a copy of the game's planing bucket spec (`machines/planing_bucket.toml` from
  data.pack) with your own `[mesh]` file and `[bucket]` values (profile, pins, width, teeth, shell, mass...). Ship
  the mesh it names in `machines/` too.
- F10 lists each bucket under **From mods**; **Bring to me** puts it down beside you and the excavator picks it up
  with its attachment lock, like the game's own buckets. A bucket can not be bought at the forward station.
- An id may not be the start of `planing_bucket` or of another mod's bucket id (the loader tells them apart by the
  spawned name, `<id>_<n>`). A bucket that breaks a rule is skipped with a log line.
- Other game builds: the buckets are not offered (the log says `excavator buckets: ... unavailable`).

### Rules that keep every mod working together

- **Never change `dirttown.exe` or `data.pack` on disk.** Everything is done in memory at start; a patched
  exe turns machines off for every mod (the player sees why).
- **Don't ship `version.dll`** (not even this loader: from 2.0 it is its own download), a launcher, or a
  `mod_configs\*.ini` (the loader writes those; a shipped one would overwrite the player's keys on every update).
- **Don't patch the game's code from a mod DLL.** Ask the loader for events instead (below); then two mods
  never fight over the same bytes, and a game update only needs a new loader.
- **Put vehicles in `[[catalog]]` rows** on public 9b728dc85f75 (on staging, in the game's own format in
  `official\`), not as rows in a site file: they work on every map, are bought in the store or the station, and do
  not collide with a map's own machines.
- **Ship your source files** (meshes, textures, tomls) as plain files, so other people can learn from them and
  fix them when the game updates.
- **Declare `loader = "x.y"`** when you use something new; then players with an old loader get a clear message
  instead of a broken mod.

### Code mods (2.0)

A code mod is a `.dll` in the mod's top folder. It includes `sdk\modloader.h` (in the loader's zip next to this
file, and in the `sdk` folder on GitHub), names its events in `mod.toml` and binds at load:

```c
#include "modloader.h"
static const MLApi* ml;
static void OnTick(uintptr_t site) {
    if (ml->KeyPressed("my_mod", "raise bed")) ml->Toast("Bed up");
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r) {
    if (why == DLL_PROCESS_ATTACH && (ml = MLBind()))     // null without loader 2.0: then do nothing
        ml->Subscribe("my_mod", ML_TICK, (void*)&OnTick);
    return TRUE;
}
```

The first argument is the mod's folder name (it names `mod_configs\<folder>.ini`). Events: `tick`, `frame` (inside
the game's Dear ImGui frame: draw your own windows there with `ml->ImGui`), `draw_item`, `trailer_item`,
`trailer_mask`, `physics_step`, `machine_panel`, `cab_screen`, `camera`; `modloader.h` gives each one's callback.
Settings: `Setting`, `SetSetting`, `KeyHeld`, `KeyPressed`, `KeyName`. On screen: `Card` (the paper card at the
bottom), `Toast` (a note at the top), `FreeMouse` (the mouse is your window's). The loader guards every call and
stops calling a callback after five faults; the log says so.

### Notes on screen

When the game starts, the loader puts a note at the top of the screen ("Mod Loader 2.2.0 loaded - 12 mods").
A code mod that shows its own notes at the top uses `ml->Toast`, or starts them at `ml->NoticeBottom()`.
`version.dll` also exports, for mods without the SDK:

```c
float ModLoaderNoticeBottom(void);   // > 0: start your notes at this y (pixels); -1: the loader's note is still
                                     // to come, leave one note's room at the top; 0: the top is free
const char* ModLoaderVersion(void);  // "2.2.0"
```

### Versions

The loader's version is on the first line of `mods\modloader.log`, on the main menu's bottom line ("Mod Loader
active - v2.2.0 - 12 mods installed") and under `version.dll` > Properties > Details. A `mods\*\loader\version.dll`
that is newer than the running one replaces it for the next start.

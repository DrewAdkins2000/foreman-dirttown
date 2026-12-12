# Luau scripts with the loader

Dirt Town runs the scripts of its own mod format (a `.luau` file named by an item's `[scripts]` table in format 2, or
`[script]` / `[render]` in format 1, see [OFFICIAL_MODS.md](OFFICIAL_MODS.md)) in a sandbox: a script sees only its own machine, through the game's
`machine` table. With the Mod Loader installed (2.3.0 or newer), every such script also gets the global table
`loader`, and whatever tables code mods add (see [For code mods](#for-code-mods)).

This is the start of a larger plan: the loader will open more of the game to scripts, one system at a time (the
world, terrain, other machines, the economy, weather, the camera). [ROADMAP.md](ROADMAP.md) lists what comes next.

## Contents

- [Using it](#using-it)
- [The `loader` table](#the-loader-table)
- [The `world` table](#the-world-table)
- [The `terrain` table](#the-terrain-table)
- [Format 2: step, render and cab](#format-2-step-render-and-cab)
- [Multiplayer and players without the loader](#multiplayer-and-players-without-the-loader)
- [For code mods](#for-code-mods)
- [How it works](#how-it-works)
- [Log lines](#log-lines)

## Using it

Nothing to switch on. Check that the table is there, so the mod still works for players without the loader:

```lua
if loader then
    loader.log("my mod: loader", loader.version, "on game", loader.game_id)
end

function step(dt)
    if loader then
        local p = loader.player_pos()          -- a vector, or nil
        ...
    end
end
```

Do not name a variable `loader` yourself: it would hide the table in that part of your script.

## The `loader` table

| Name | Where | What |
| --- | --- | --- |
| `loader.version` | anywhere | The loader's version, `"2.3.0"`. |
| `loader.game_id` | anywhere | The game build's id, the 12 hex digits on the main menu (`"6567e33bb70c"`). |
| `loader.game_version` | anywhere | The game's version, `"0.2.0"`. |
| `loader.log(...)` | anywhere | Writes its arguments, as `tostring` shows them, to `mods\modloader.log` as `luau: ...`. |
| `loader.key_held(mod, setting)` | anywhere | True while a key of your mod's `[[setting]]` list (in `mod_configs\<mod>.ini`) is down and the game is in front. |
| `loader.key_pressed(mod, setting)` | anywhere | True once each time that key goes down (since your mod last asked). |
| `loader.show(id, text [, seconds])` | anywhere | A line of text on screen, on the loader's paper slip at the left. It stays `seconds` (1 by default), so a script that shows it every tick keeps it up; one line per `id`, 16 at most; `loader.show(id, nil)` takes it off. Only on this player's screen. |
| `loader.marker(id, x, y, z, text [, seconds])` | anywhere | A label pinned to a point in the world: a pin and a small paper tag with the text and the distance, drawn where the game's camera sees the point. Kept for `seconds` (1 by default, so a script calling it every tick keeps it up); `loader.marker(id, nil)` takes it off. Up to 32. Only drawn on this player's screen. |
| `loader.spawn(item [, "station"])` | anywhere | Orders a shop item (its row name, `"dozer"`, or a mod's item id) the way the F10 spawner does, beside you or `"station"` at the forward station. It runs in the next frame, not inside the script; true when queued, and `mods\modloader.log` says what came (`spawner: ...`). |
| `loader.toast(text)` | anywhere | A short note at the top of the screen. |
| `loader.player_pos()` | anywhere | Where the local player is, as a vector (seated: the machine's place); `nil` before a site runs. |
| `loader.controlled()` | anywhere | The name of the machine the local player drives (`"lowboy_2"`), or the walker's on foot; `nil` when none. |
| `loader.session()` | anywhere | Multiplayer: `{ online = true while this game is in a session, host = this game is the host (true in single player), player = this game's player number, 0 for the host }`. Loader 2.3.1. |
| `loader.is_host()` | anywhere | True when this game changes the world: single player, or the host's game in a session. Loader 2.3.1. |
| `loader.simulator(name)` | anywhere | Multiplayer: the player number whose game simulates that machine (its driver's, the host's when nobody drives it; 0 in single player), `nil` when there is no such machine. Loader 2.3.1. |
| `loader.simulated_here(name)` | anywhere | True when this game simulates that machine (always in single player): only there does its `step` run and may a script move it. Loader 2.3.1. |

"Anywhere" means the file's top level, `start()`, `step` and `render`, as in the game's own table.

## The `world` table

The site: what is on it and what scripts may change. Like `loader`, it is there in every script with loader 2.3.0 or newer; check `if world then`.
The readers give what this player's game holds right now and return nil before a site runs. The functions that
change something (`move`, `remove`, `complete_job`, `add_money`, `set_weather`) act on the host's game only; on a
guest's game they do nothing. See [Multiplayer](#multiplayer-and-players-without-the-loader).

| Name | What |
| --- | --- |
| `world.tick()` | The site's clock in simulation ticks, 60 a second. |
| `world.weather()` | `{ season = "summer" / "fall" / "winter" / "spring", temperature = deg C, rain = mm/h, snowfall = m/h, wetness = 0..1 }` |
| `world.machines()` | Every machine on the site, in the game's order: a list of `{ name = "dozer", position = vector }`. Walkers (players on foot) are in the list too. |
| `world.find(name)` | One machine by its exact name (`"lowboy_2"`): `{ name, position }`, or nil. |
| `world.nearest(position [, part])` | The machine nearest a point, and its distance in metres. `part` keeps only names that contain it (`"loader"`). |
| `world.remove(name)` | Takes a machine off the site, with what it carries, through the game's own removal. Runs in the next frame; true when queued. The log says `luau: world.remove("name"): removed` (or that the game kept it). In a game with others, call it on the host's game. |
| `world.jobs()` | The site's job, one entry per task: `{ name, sheet, material, x, z, width, length, yaw, done, progress }`. `x`/`z` is the middle of the task's area, `width`/`length` its size in metres, `yaw` its turn in degrees, `sheet` the line on the job sheet, `material` what it wants (gravel), when it names one. `progress` is the game's own measure (0 to 1); `done` is true once the game counts the task done (its done record). An empty list on a site without a job. Read-only. |
| `world.complete_job(name)` | Marks the task called `name` done, in the next frame. It first goes through the game's own claim step (the one a player's crew uses); for tasks the game measures from the ground (dig, gravel, level), which refuse a claim, it writes the game's done record the same way the claim step does. `world.jobs()` then reports it done and the game's progress goes to 1. True when queued, false for no task of that name. No pay comes with it: use `world.add_money` for that. Call it on the host's game. |
| `world.money()` | The balance in this player's game (the one the corner of the screen shows). |
| `world.add_money(amount)` | Adds to it (a negative amount takes) and returns the new balance. The site saves it. In a game with others, call it on the host's game: the host keeps the money. |
| `world.move(name, x, z [, yaw])` | Puts a machine down at (x, z), facing `yaw` degrees, with the game's own put-down (the ground's height; what it carries comes along). It runs in the next frame, not inside the script; true when queued, false for no machine of that name. The log says `kit: <name> moved by a script to (x, z)`. |
| `world.info(name)` | Another machine's readings, the same ones its own script gets from `machine.*`: `{ name, running, rpm, speed, forward_speed, throttle, load, wet, occupied, stalled, towing }`. Only for machines made in the game's machine format (like the script's own machine); the game's built-in machines (dozer, walkers, hooklifts...) give nil, their readings are kept elsewhere. |
| `world.set_weather{ season, temperature, rain, snowfall, wetness }` | Holds the given values on the site every tick (the rest stay the game's), the same values the game's own season choice sets, and starts or stops the rain and snow with them; `world.set_weather(nil)` gives the weather back to the game. On staging 0.2.0 the game shows no falling snow or rain for any weather, its own included: lying snow comes only from a site's starting snow row. On this player's game only. |

```lua
if world then
    local w = world.weather()
    if w and w.season == "winter" then loader.toast("Cold one today: " .. w.temperature .. " C") end
    local near, d = world.nearest(machine.body("frame"):position(), "loader")
    if near and d < 10 then loader.log("a loader is close:", near.name) end
end
```

Where the loader finds these on a new game build: the site's clock and weather come from the instructions of the
game's own `weather: tick ...` log line, and the machine list from the loader's site figures. `mods\modloader.log`
says `luau: world: site tick +0x..., temperature +0x..., ...` at start.

## The `terrain` table

The ground, through the same queries the game's own `body:height()` and `body:ground()` use, but at any
point of the site. These return nil (or 0) before a site runs.

| Name | What |
| --- | --- |
| `terrain.height(x, z)` | The ground's height in metres at that point. |
| `terrain.material(x, y, z)` | The material at that point, as its name and id (`"dirt", 12`), or nil in the open air. Ask a little below the ground: `terrain.material(x, terrain.height(x, z) - 0.2, z)`. |
| `terrain.dig(x, z, radius, depth)` | Lowers the ground within `radius` metres (12 at most) by `depth`, softened at the edge, eating down through the layers. Returns the cubic metres taken. |
| `terrain.fill(x, z, radius, height [, material])` | Raises it by `height` onto the top layer; `material` is a material id (from `terrain.material`) for a new top layer. Returns the cubic metres added. |
| `terrain.flatten(x, z, radius, level)` | Brings the ground to the height `level`. Returns the cubic metres added (negative: taken). |

The changes go through the game's own ground edits: the game applies them on its next tick (so `terrain.height` reads the new ground a tick later), and the ground's look, its physics and what other players are sent follow as they do for a bucket's cut. The game keeps a budget of edits; a very large change in one go can be dropped (`ground: edit budget exceeded` in the game's log). The site saves the changes. Edits made in a site's first 3 seconds (while it loads, which would undo them) are held and applied then, and return 0. Machines and players on the changed ground settle onto it (tested: a dozer dropped into a pit dug under it).

```lua
if terrain then
    local p = machine.body("frame"):position()
    local name = terrain.material(p.x, terrain.height(p.x, p.z) - 0.2, p.z)
    if name == "mud" then loader.toast("Stuck in the mud?") end
end
```

## Format 2: step, render and cab

On game builds that read the game's mod format 2 (staging 48a77946f76f, 2026-12-09, and later), an item has up to
three scripts, `[scripts] step`, `render` and `cab`, each in a Luau state of its own. The loader puts its tables in
all three. Where to call what:

| script | runs on | use the loader for |
|---|---|---|
| `step(dt)` | the one game that simulates the machine | everything, including the calls that change the world (`world.set_weather`, `add_money`, `remove`, `move`, `complete_job`, `loader.spawn`, `terrain.dig`, `fill`, `flatten`) |
| `render(dt)` | every game that has the machine | reading only: `world`, `terrain.height`, `loader.show`, `loader.marker`. A world change here would run once on every player's game |
| `cab(dt, fresh)` | only the game whose eye is in this cab | `loader.show`, `loader.key_held`, readings |

The game's own `tune` table and handles (`machine.ram`, `machine.body`, ...) are the game's: see its guide in
`dirt-town-mods.zip`. The game itself still lets a script read only its own machine; `world.info` and `world.nearest`
are how a script reads the others.

## Multiplayer and players without the loader

The game checks that every player has the same mods, file for file. It does not check the loader. So:

- A script must work when `loader` is nil, as above. Players without the loader still have the mod's machine
  and its own features.
- What the `loader` table reads is local to each game (your position, your machine). Use it for what one player
  sees and hears: a note, a sound, a log line. Do not let it change how a machine moves in a session, or two
  games will disagree.
- The functions that change the game (`terrain.dig/fill/flatten`, `world.remove`, `world.complete_job`,
  `world.add_money`, `world.set_weather`) run on the host's game only. The ground edits go to the other players the
  game's own way; money and jobs are the host's. On a guest's game (loader 2.3.1) they do nothing and return their
  "nothing done" value (`false`, `nil` or `0`), with one line in the log the first time. Check `loader.is_host()`
  before you call them, so a guest's script can say why.
- `loader.spawn` works on every game: on a guest it goes through the game's own order, which asks the host, and
  the host's game adds the machine for everyone (the F10 spawner does the same).
- `world.move` moves a machine only on the game that simulates it (`loader.simulated_here(name)`); elsewhere it
  returns `false`, because the next state from that game would put the machine back.
- `step(dt)` runs only on the game that simulates the machine: the driver's. `render` runs on every game. A
  script's variables are neither saved nor sent: a join, a loaded save, or another player taking the machine over
  starts the script afresh on that game. Keep what matters in the machine itself (a joint's position, a lever)
  and read it back in `start()`. An example, from a dump truck with a lifting axle:

  ```lua
  local axle_up = false
  function start()
      axle_up = machine.joint("pusher") > 4   -- the axle stays up for the next driver
  end
  ```

- Session checks in a script:

  ```lua
  local s = loader and loader.session and loader.session()
  if s and s.online and not s.host then
      -- a guest: show things, but leave the world to the host
  end
  ```

- Every player in a session needs the same mods (the game refuses a join otherwise) and should have the same loader
  version, so every game's scripts get the same functions.
- Time of day and props cannot be changed yet: staging 0.2.0 draws daylight whatever the hour, and stands props
  only when a site is built. See [ROADMAP.md](ROADMAP.md).

## For code mods

A code mod (a DLL, [CODE_MODS.md](CODE_MODS.md)) can add Luau functions that every script gets. Needs `ml->version
>= 4` (loader 2.3.0):

```c
#include "modloader.h"
static const MLApi* ml;

// loader.my_mod_hello(name) -> "hello <name>"
static int Hello(void* L) {
    const MLLuau* lua = ml->luau;
    const char* who = lua->checklstring(L, 1, 0);
    char out[128];
    snprintf(out, sizeof out, "hello %s", who);
    lua->pushstring(L, out);
    return 1;                                   // one result
}

BOOL WINAPI DllMain(HINSTANCE, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_ATTACH && (ml = MLBind()) && ml->version >= 4 && ml->luau) {
        ml->LuauFunction("my_mod", "my_mod", "hello", &Hello);    // a table of your own: my_mod.hello
    }
    return TRUE;
}
```

- `LuauFunction(mod, lib, name, fn)` adds `lib.name`. `lib` is `"loader"` or a table of your own, made the first
  time. The game's own globals (`machine`, `math`, `string`, ...) and the loader's own names cannot be replaced, and
  two mods cannot add the same name: the second gets 0 and a log line.
- Add functions from `DllMain` or soon after: a script gets the functions added before its machine's script was
  started.
- `ml->luau` is the game's own Luau C API (`MLLuau` in `sdk/modloader.h`): the same functions as Luau's `lua.h` and
  `lualib.h`. Raise an error with `lua->error(L, "...")` as the very last thing your function does, with no C++
  objects alive in it: Luau unwinds the stack through your function.

## How it works

The game builds each script's state the same way: Luau's libraries, the `machine` table, then `luaL_sandbox`, which
makes `_G` read only. The loader hooks that `luaL_sandbox` call and adds its tables just before it.

The loader uses no fixed addresses for this. It finds Luau's standard libraries by their tables of names in the
game's data (`"abs"`, `"acos"`, ... for `math`), and the C API from the calls those small functions make
(`math.abs` calls `luaL_checknumber`, then `lua_pushnumber`). Each function is checked against a second library
function. The game's script set-up is the function that uses the text `"dig.handles"`. A new game build moves all of
these, and the loader finds them again. This was checked on two staging builds, d688fe6ae923 and 6567e33bb70c.

Source: `src/luau_bridge.cpp`.

Code mods learn about sessions with `ml->Session(&player)` (`ml->version >= 5`, loader 2.3.1): 1 in a session,
0 in single player; `player` is 0 for the host. A code mod that changes the world does it only when
`ml->Session(&p) == 0 || p == 0`.

## Log lines

| Line in `mods\modloader.log` | Meaning |
| --- | --- |
| `luau: math.abs +0x..., set-up +0x..., luaL_sandbox +0x... called at +0x...; API found and checked` | Found at start. |
| `luau: the loader's libraries are in the game's scripts (loader + N from code mods)` | The first script got them. |
| `luau: the game's Luau libraries were not found (...)` | This game build is laid out differently: scripts work as without the loader. Please report it. |
| `luau: ... API NOT consistent` | A check failed: nothing is changed. Please report it with the log. |
| `luau: fault 0x... while adding the loader's libraries to a script` | A bug in the loader or a code mod's function: the script runs on without them. |
| `<mod>: Luau function lib.name added` | A code mod added a function. |
| `luau: sessions: in-session flag site+0x..., this game's player site+0x...` | Found at start: `loader.session()` works. `(NOT found ...)` means this build is laid out differently: scripts see single player. |
| `luau: world.add_money on a guest's game: not done, ...` | A script called a world-changing function on a guest's game; only the host's game changes the world. Told once per function. |

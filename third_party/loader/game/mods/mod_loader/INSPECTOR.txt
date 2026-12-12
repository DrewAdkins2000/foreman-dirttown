# The inspector (F6)

A tool for mod makers, built into the loader from 2.3.0. In a site, press **F6** to open a window with the site's
machines and a live view of their memory. Use it to find where the game keeps a value (a joint's angle, a load, an
engine reading) before you use it in a code mod or ask for it in the loader's Luau tables ([LUAU.md](LUAU.md)).

The key is `inspector` in `mod_configs\mod_loader.ini` (F6 by default; the game itself uses F1, F2, F7, F8 and F9).
While the window is open the mouse is the window's; press F6 again or click the cross to close it.

## The window

- **Top line**: the game build, the site's address, the number of machines and where the site keeps their list
  (`site+0x158A0` on 6567e33bb70c), and whether the game's Luau was found.
- **view the site** (top line) shows the site object itself, where the game keeps the weather, the clock and the
  machine list.
- **Left: the machines.** Every machine of the site in the game's own order: its number, name (`(you)` on the one
  you drive), its distance from you in metres, and its vtable as an offset into `dirttown.exe` (machines of one kind
  share a vtable). Hover a name for its position. Type in the filter to narrow the list.
- **Right: memory.** Pick a machine to see its object from its first byte.
  - The mode: `hex` (bytes and text), `float`, `double`, `int32` or `pointer`.
  - `offset` moves the view: type a hex offset (`814`). `rows` sets how much is shown, and the view scrolls.
  - Bytes that changed in the last second are lit, so move the machine, work a lever or start the engine and watch
    what lights up.
  - In `pointer` mode each value says what it points at: `game+0x...` (code or data of the game), `machine <name>`,
    a text, an object with its vtable, or `heap`. Click a heap pointer to follow it; `back` returns.
  - `copy address` puts the address of the view's first byte on the clipboard (for Cheat Engine, x64dbg and the
    like).
  - `dump 16 KB` saves the place's next 16 KB to `mods\inspector\<name>_<date>_<time>.bin`, to compare two moments
    with a hex diff.

## Good to know

- Offsets move when the game updates. Write down the build (top line) with every offset you find, and check again
  after an update.
- The inspector only reads. It cannot break a save.
- Nothing of it is sent in multiplayer; each player's inspector shows their own game.
- Every machine has its name at `+0x08` (a pointer and a length) and its vtable at `+0x00`.

Source: `src/inspector.cpp`.

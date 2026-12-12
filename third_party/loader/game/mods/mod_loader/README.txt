DIRT TOWN MOD LOADER 2.3.1

One small file, version.dll, that loads Dirt Town mods. No launcher, no installer, and it changes nothing
in the game's own files (dirttown.exe and data.pack stay as they are).

INSTALL (once)
  1. Open the game folder: in Steam, right-click Dirt Town > Manage > Browse local files.
  2. Unzip this into that folder, so version.dll sits next to dirttown.exe.
     (It also makes the mods folder, and mods\mod_loader with this loader's notes and a spare copy.)
  3. Start the game. A note at the top says "Mod Loader 2.3.1 loaded", and the main menu's bottom line
     says "Mod Loader active · v2.3.1 · N mods installed".

ADD A MOD
  Drop the mod's zip into the mods folder, as it is (or unzip it there, either works). Start the game.
  * The mods folder is the one next to dirttown.exe, not the game's own mods folder in AppData (the one the
    MODS button shows: that one only lists mods in the game's own format). A mod put there by mistake is
    moved over to the right folder for you at the next start.
  * Update a mod: replace its zip.
  * Turn a mod off: put _ in front of its name (_MyTruck.zip), or delete it.
  * A mod you can set up gets a file in the mod_configs folder (next to mods) the first time it loads:
    open it in Notepad, change what is after the = sign, save. The game picks it up within a second.

THE GAME BRANCH
  Public (game build 0.1.0 9b728dc85f75): everything below works.
  Staging (game builds 0.2.0 48a77946f76f, 0.2.0 6567e33bb70c and 0.1.0 d688fe6ae923, with the game's own mods,
  the MODS button): maps, file mods and code mods work as on public. Machines come from the game's own mods
  there: a mod zip that carries an "official" folder is put into the game's mods folder for you, and they
  are on the forward station. The F10 spawner works there too (the game's machines and its mods' items);
  the store rows are public-only.
  Staging 48a77946f76f (December 9) changed the game's own mod format to format 2, and the game refuses the
  old format 1. Format 2 has no wheels, tyres, trailers or attachments yet: only tracked machines with a
  seat. So Heavy Haul, its trailers and the dump truck cannot be on that staging build until the game adds
  wheels. The loader only copies folders of the format the game reads, takes the old copies out, and tells
  you once which mods need an update. Everything else in the loader works there.
  When the game updates, maps and other file mods keep working; what needs the loader's game changes
  switches off until a loader update, and the loader tells you once.

IN THE GAME
  * F10 in a site: the spawner, a sheet listing every machine, attachment and trailer, the game's and the
    mods'. Bring to me / At the station spawns it (it is yours from then on), Send back returns yours to
    the depot, Remove (mods' machines; on staging any machine) sends it back and it is no longer yours.
      - To get rid of a machine you spawned: F10, find its row, Remove. It leaves the site and the save.
        A machine the site started with stays where it is (the game always keeps those), but it is no
        longer yours; the note at the bottom of the sheet says which of the two happened.
      - Bring to me works on foot or sitting in a machine (it is put down beside the machine you drive).
        Trailers too. If the game still sends nothing, the note says to get out first: step out and order
        it again.
      - When yours is already out somewhere on the site, Bring to me brings that one to you, and At the
        station puts it down at the forward station.
      - When yours is already beside you (or you sit in it), Bring to me gives you another one: as many as
        you like, each yours and kept in the save.
      - A site without a forward station says so when you pick At the station: use Bring to me there.
  * Mods' machines are in the store at their own price and on the forward station's board, like the
    game's own.
  * No machine limit: a site takes any number of machines, attachments and trailers, of any kind. The game
    itself stops at 16 buckets, beds and hoppers on a site; past 16 they still work but do not carry dirt.
    "no machine limit = false" in mod_configs\mod_loader.ini puts the game's limit back.
  * Mods' trailers spawn on every map, also where the game does not ship their trailer class.
  * Y in any hook truck locks or lets go the tailgate of the dump body it carries (the game has this but
    gives it no key). Let it go before you tip. The key is "tailgate lock" in mod_configs\mod_loader.ini.
  * The spawner key is in mod_configs\mod_loader.ini.
  * F6: the inspector, a tool window for mod makers (the site's machines and a live memory view). Players
    can leave it alone.

IF SOMETHING IS WRONG
  The loader shows a message once when a mod needs a newer loader, a zip is damaged, something was made for
  a different mod loader, or the game is not the build it is for. Everything it did is in
  mods\modloader.log (made fresh at every start): send that file when you ask for help.
  Only one mod loader can run at a time: each one is a version.dll next to dirttown.exe.
  The game does not start or closes at once: send mods\modloader.log before you start the game again
  (every start makes it fresh). If it crashed, the last line starts with CRASH and names the file it
  happened in (a mod's .dll, version.dll or the game). To find out whether a mod is the cause, put _ in
  front of its name and start again; to rule out the loader, rename version.dll to _version.dll.
  Dirt falls through a truck or trailer: the game gives dirt 1024 collision boxes for all the machines on a
  site, and a site with many machines goes over that. Send back machines you do not use at the forward
  station and bring that truck or trailer out again.
  Multiplayer is not supported: everyone in a game needs the same mods (else "game data differs"), and
  even then machines from mods may not show for the others.

MODS THAT CARRY version.dll
  From 2.0 no mod needs its own version.dll: this loader runs them all. Older zips of some mods still carry
  one. If Windows asks whether to replace version.dll, either answer is fine: at the next start the newest
  copy (this one is kept in mods\mod_loader\loader) puts itself back.

REMOVE
  Delete version.dll next to dirttown.exe. The game then runs without mods.

MAKING MODS
  mods\mod_loader\MOD_FORMAT.txt: a mod is a folder or zip with a mod.toml and game files. Code mods use
  mods\mod_loader\sdk\modloader.h: they ask the loader for events and never patch the game themselves.
  Luau (staging, mods in the game's own format): scripts get the loader's tables: the world (machines,
  weather, jobs, money), the ground (height, material, dig, fill, flatten), keys, text and markers on
  screen, spawning, moving and removing machines. See mods\mod_loader\LUAU.txt.
  mods\mod_loader\INSPECTOR.txt: the F6 inspector.
  Free to use for any mod.

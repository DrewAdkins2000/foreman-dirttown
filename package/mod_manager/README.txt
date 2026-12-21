FOREMAN - DIRT TOWN MOD MANAGER 3.0.0

Browse, install, update and switch Dirt Town mods from Nexus Mods, inside the game. Foreman is a mod: there is
no installer and no desktop program.

IN THE GAME
  On the main menu Foreman sits open on the left. In a site, Ctrl+M opens it ("open mod manager" in
  mod_configs\mod_manager.ini).
  * Browse Nexus: search, sort, read a mod's page, see its files and requirements, INSTALL.
  * Installed: every mod in the mods folder. Switch it on or off, update it, edit its settings
    (mod_configs\<mod>.ini, applied at once), see whether it loaded at the last start and why not, which mods
    share files, link it to its Nexus page, uninstall it (to the Recycle Bin). Profiles remember sets of mods.
  * Downloads: progress, cancel, retry.
  * Mod Loader: Foreman's loader, its notices and foreman.log.
  * Settings: language, updates, requirements, the game folder, privacy.

LANGUAGE
  Foreman speaks English, German, French, Spanish, Portuguese (Brazil), Polish and Russian. It follows the
  Windows display language unless you pick one in Settings > General > Language. If the game's font has no
  letters for a language, Foreman stays in English. Translations are the files in mods\mod_manager\lang
  (<code>.json); a new file there shows up in the list.

  New mods and updates load at the next game start. A mod whose code is running cannot be replaced while it runs:
  Foreman puts it in place at the next start, before any mod loads. QUIT GAME closes the game; start it again
  from Steam.

THE SPAWNER (F10 IN A SITE)
  Puts any machine, attachment or trailer beside you with the game's own delivery: it is yours and saved, like
  one from the forward station. Step out of your seat first. Machines from mods in the game's own format are at
  the top. The key is "open spawner" in mod_configs\mod_manager.ini.

NEXUS MODS
  No API key: INSTALL opens the mod's file on nexusmods.com. Click "Manual download" (and "Slow download" if
  asked); when your browser saves the file to your Downloads folder, Foreman installs it, with the mods it
  needs. A file you downloaded before is used straight away.

UPDATES
  The manager checks every hour (Settings > Updates) and installs updates by itself, or only tells you.
  Each mod can keep its version: Installed > the mod > "Update automatically" off.
  Updating keeps the mod's settings file. The old copy is kept in mods\.manager\backups (the last two).

THE MOD LOADER
  Mods that need a loader use the Dirt Town Mod Loader (version.dll next to dirttown.exe, MIT licence, by its
  own authors on Nexus Mods). The manager installs it and keeps it up to date; it is the manager's engine too.

PRIVACY
  Foreman shares anonymous usage statistics with Finepoint Interactive (on unless you switch it off, any time in
  Foreman: Settings > Privacy). Every minute while Foreman runs it sends: a random
  install number made on your computer (not linked to you or your accounts), the Foreman and game versions and Steam
  branch, whether the game is on the main menu or in a site, which mods are switched on, when mods are installed,
  updated or removed, and whether Foreman's loader found its way around the game at its last start (so a game update
  that breaks something is seen at once). Finepoint sees the country your connection comes from; no IP address, name, Steam or Nexus
  account is stored. Switching it off also deletes what Finepoint has for your install. Finepoint can send short
  messages back (news, update notices); they show as notes and stay listed in Settings.

FILES
  mods\mod_manager\        this mod (dt_modmanager.dll)
  mods\mod_manager\lang\   translations of the manager, one file per language
  mods\.manager\           the manager's records: Nexus links, profiles, backups, changes waiting for the next
                           start, settings, downloads, the picture cache, manager.log

FOREMAN ITSELF
  Settings > Foreman itself checks finepointinteractive.com for a new Foreman and puts it in place while you play;
  it takes over at the next game start.

UNINSTALL
  Close the game and delete version.dll, mods\foreman, mods\mod_manager and mods\.manager from the game folder.
  Your other mods stay.

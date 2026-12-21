FOREMAN - DIRT TOWN MOD MANAGER 3.0.0

Foreman is a mod. Everything it does happens inside Dirt Town: there is no installer and no program to run.

INSTALL
  1. Close Dirt Town.
  2. Extract this zip into the game folder, next to dirttown.exe (Steam: right-click Dirt Town > Manage >
     Browse local files). Let it replace files when it asks.
       version.dll            Foreman, the mod loader
       mods\foreman\           its README, SDK and spare copy
       mods\mod_manager\       the mod manager, in the game
  3. Start Dirt Town: Foreman sits on the main menu. Ctrl+M opens it in a site, F10 opens the spawner.

Your installed mods keep working. Foreman keeps itself up to date from inside the game
(Settings > Foreman itself); a new version takes over the next time you start the game.

COMING FROM FOREMAN 2.x
  Extract over it as above. At its first start Foreman 3 removes the old desktop app, its shortcuts, its
  "Foreman Update" task and its nxm:// link handler, and moves its settings into mods\.manager. Do not run the
  old "Uninstall Foreman" afterwards: it would remove mods\mod_manager.

UNINSTALL
  Close the game and delete version.dll, mods\foreman, mods\mod_manager and mods\.manager from the game folder.
  Your other mods stay. (If another loader ran alongside Foreman, rename its foreman_chain_<name>.dll back to
  version.dll.)

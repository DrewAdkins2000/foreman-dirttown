// The mod manager's window, drawn with Dear ImGui: in the game (the loader's frame event, the game's context and
// fonts) and in the desktop app (our own context). Same code, same paper look.
#pragma once
#include <functional>
#include <string>
#include <vector>

struct ImFont;

namespace dtmm::ui {

struct UiFonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* black = nullptr;
    ImFont* mono = nullptr;
    float scale = 1.0f;          // 1 at 1080 lines (in game: the paper's scale; desktop: the DPI scale x the UI scale)
};

struct UiHost {
    bool inGame = false;
    bool fullWindow = false;     // desktop: fill the OS window
    bool closeButton = false;    // with fullWindow: still show X (the overlay over the game)
    bool docked = false;         // in a fixed place (the game's main menu): dockX/Y/W/H, not movable
    float dockX = 0, dockY = 0, dockW = 0, dockH = 0;
    std::string openKey;         // in game: the key that opens/closes the manager ("F8")
    std::function<void()> onClose;
    std::function<std::string()> pickArchive;   // a file dialog (desktop and game); "" = cancelled
    std::function<std::string()> pickFolder;
    std::string logoPath;        // the Finepoint Interactive logo for the footer (a PNG next to Foreman)
};

// Draws the manager (call once per frame inside an ImGui frame). Returns false when the player closed it.
bool DrawManager(const UiFonts& fonts, const UiHost& host);
// The small badge in game when the manager is closed: update counts and finished installs (bottom-left slip).
void DrawClosedBadge(const UiFonts& fonts, const UiHost& host);
void ReleaseTextures();
// Open the manager on a tab: 0 browse, 1 installed, 2 downloads, 3 loader, 4 settings
void SelectTab(int tab);
// for screenshots and links: open with this installed mod / this Nexus mod selected
void SelectInstalled(const std::string& folder);
void SelectNexus(int modId);
// The messages for players as paper slips in a rectangle (the main menu, below the docked manager). Returns the
// height used (0: none to show).
// The F10 spawner (Foreman's loader does the spawning with the game's own routine).
struct SpawnerView {
    int state = -1;                        // 1 ready in a site, 0 no site, -1 off
    std::string why;                       // why it is off
    struct Entry { std::string cls, mod; int kind = 0; };   // mod: the mod it comes from ("" the game's); kind 0 vehicle, 1 attachment, 2 trailer
    std::vector<Entry> classes;
    std::string result;                    // the last spawn's answer
    std::string key;                       // "F10"
    std::function<bool(const std::string&)> spawn;
    std::function<bool(const std::string&)> remove;   // the game's send back (empty: not on this Foreman/game)
};
bool DrawSpawner(const UiFonts& fonts, const UiHost& host, SpawnerView& view);   // false: closed

float DrawMessageSlips(const UiFonts& fonts, const UiHost& host, float x, float y, float w, float maxH);

}  // namespace dtmm::ui

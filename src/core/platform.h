// Windows plumbing for the in-game manager: the game, archives, images, and the clean-up of Foreman 2.x's desktop app.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dtmm {

namespace fs = std::filesystem;

// ---- the game (Foreman runs inside it)
bool IsGameDir(const fs::path& dir);                        // has dirttown.exe
void QuitGame();                                            // closes the game's window, as the player would

// ---- archives (.zip, .7z, .rar, .tar.*) through Windows' own bsdtar (System32\tar.exe, libarchive)
bool ExtractArchive(const fs::path& archive, const fs::path& destDir, std::string* error);
bool IsArchiveName(const std::string& fileName);

// ---- images: decode PNG/JPEG/WebP/GIF/BMP (Windows Imaging Component) to RGBA, scaled to fit maxW x maxH
struct ImageRGBA { int w = 0, h = 0; std::vector<uint8_t> pixels; };
bool DecodeImage(const std::vector<uint8_t>& bytes, int maxW, int maxH, ImageRGBA& out);

// ---- Foreman 2.x's desktop app (installer, DirtTownModManager.exe, nxm:// handler, "Foreman Update" task, shortcuts)
bool DesktopAppLeftovers();                                 // any of it is still on this PC
// Takes it all away (never the game folder). Returns how many parts are left for a later try (0 = all gone).
int RetireDesktopApp(std::vector<std::string>* log);

}  // namespace dtmm

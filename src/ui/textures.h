// Pictures from the web (mod thumbnails) as Dear ImGui textures. Uses ImGui 1.92's user textures
// (ImTextureData + RegisterUserTexture): the renderer backend - the game's or our DX11 one - creates them. Call
// Get() and Collect() only on the UI thread inside a frame.
#pragma once
#include <map>
#include <string>

#include "imgui.h"

namespace dtmm::ui {

class TextureCache {
public:
    // A texture for the url (nullptr while it loads or when it failed). size gets its pixel size.
    ImTextureData* Get(const std::string& url, int maxW, int maxH, ImVec2* size);
    void Collect();        // once per frame: frees textures not used for a while
    void Clear();          // free all (UI going away)
    static bool Supported();
private:
    struct Tex { ImTextureData* tex = nullptr; int w = 0, h = 0; int lastFrame = 0; bool dying = false; int64_t gen = 0; };
    std::map<std::string, Tex> tex_;
};

}  // namespace dtmm::ui

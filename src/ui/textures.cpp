#include "textures.h"
#include "../core/manager.h"

#include "imgui_internal.h"

#include <cstring>

namespace dtmm::ui {

bool TextureCache::Supported() {
    return (ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasTextures) != 0;
}

ImTextureData* TextureCache::Get(const std::string& url, int maxW, int maxH, ImVec2* size) {
    if (url.empty() || !Supported()) return nullptr;
    int frame = ImGui::GetFrameCount();
    auto it = tex_.find(url);
    if (it != tex_.end() && !it->second.dying && it->second.tex) {
        it->second.lastFrame = frame;
        if (size) *size = ImVec2((float)it->second.w, (float)it->second.h);
        return it->second.tex;
    }
    if (it != tex_.end() && it->second.dying) return nullptr;
    Manager& m = Manager::Get();
    m.LockImages();
    const ImageEntry* e = m.Image(url, maxW, maxH);
    ImTextureData* made = nullptr;
    if (e && e->state == ImageEntry::Ready && e->img.w > 0 && e->img.h > 0 && e->img.pixels.size() >= (size_t)e->img.w * e->img.h * 4) {
        made = IM_NEW(ImTextureData)();
        made->Create(ImTextureFormat_RGBA32, e->img.w, e->img.h);
        memcpy(made->Pixels, e->img.pixels.data(), (size_t)e->img.w * e->img.h * 4);
        made->UseColors = true;
        made->UsedRect = {0, 0, (unsigned short)e->img.w, (unsigned short)e->img.h};
        made->Status = ImTextureStatus_WantCreate;
        ImGui::RegisterUserTexture(made);
        Tex t;
        t.tex = made; t.w = e->img.w; t.h = e->img.h; t.lastFrame = frame; t.gen = e->generation;
        tex_[url] = t;
        if (size) *size = ImVec2((float)t.w, (float)t.h);
    }
    m.UnlockImages();
    return made;
}

void TextureCache::Collect() {
    int frame = ImGui::GetFrameCount();
    for (auto it = tex_.begin(); it != tex_.end();) {
        Tex& t = it->second;
        if (!t.dying && frame - t.lastFrame > 600 && tex_.size() > 40) {     // unused for ~10 s and many cached
            t.tex->WantDestroyNextFrame = true;
            t.dying = true;
        }
        if (t.dying && (t.tex->Status == ImTextureStatus_Destroyed || t.tex->Status == ImTextureStatus_WantCreate)) {
            ImGui::UnregisterUserTexture(t.tex);
            IM_DELETE(t.tex);
            it = tex_.erase(it);
            continue;
        }
        ++it;
    }
}

void TextureCache::Clear() {
    for (auto& kv : tex_) {
        if (!kv.second.tex) continue;
        kv.second.tex->WantDestroyNextFrame = true;
        kv.second.dying = true;
    }
}

}  // namespace dtmm::ui

// Key names as the loader and mods' settings write them ("F8", "Ctrl+M", "Up or O") and whether they are down now.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace dtmm::keys {

// "F8", "Ctrl+F8", "Insert", "M", "Up or O" (the loader's key names) -> is it down now?
inline int KeyVk(std::string k) {
    for (auto& c : k) c = (char)toupper((unsigned char)c);
    if (k.size() == 1) {
        char c = k[0];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
        if (c == '`') return VK_OEM_3;
        if (c == '[') return VK_OEM_4;
        if (c == ']') return VK_OEM_6;
    }
    if (k.size() >= 2 && k[0] == 'F') { int n = atoi(k.c_str() + 1); if (n >= 1 && n <= 24) return VK_F1 + n - 1; }
    struct N { const char* n; int vk; };
    static const N names[] = {{"INSERT", VK_INSERT}, {"DELETE", VK_DELETE}, {"HOME", VK_HOME}, {"END", VK_END}, {"PAGEUP", VK_PRIOR},
                              {"PAGEDOWN", VK_NEXT}, {"PGUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT},
                              {"RIGHT", VK_RIGHT}, {"SPACE", VK_SPACE}, {"TAB", VK_TAB}, {"ENTER", VK_RETURN}, {"BACKSPACE", VK_BACK},
                              {"PAUSE", VK_PAUSE}, {"SCROLLLOCK", VK_SCROLL}};
    for (auto& n : names) if (k == n.n) return n.vk;
    if (k.rfind("NUMPAD", 0) == 0 && k.size() == 7) return VK_NUMPAD0 + (k[6] - '0');
    return 0;
}
inline bool ComboDown(const std::string& combo) {
    // "Up or O": either works
    size_t orAt = combo.find(" or ");
    if (orAt != std::string::npos) return ComboDown(combo.substr(0, orAt)) || ComboDown(combo.substr(orAt + 4));
    std::string rest = combo;
    bool ctrl = false, alt = false, shift = false;
    for (;;) {
        size_t plus = rest.find('+');
        if (plus == std::string::npos || plus + 1 >= rest.size()) break;
        std::string mod = rest.substr(0, plus);
        for (auto& c : mod) c = (char)toupper((unsigned char)c);
        if (mod == "CTRL") ctrl = true; else if (mod == "ALT") alt = true; else if (mod == "SHIFT") shift = true;
        rest = rest.substr(plus + 1);
    }
    int vk = KeyVk(rest);
    if (!vk) return false;
    auto down = [](int v) { return (GetAsyncKeyState(v) & 0x8000) != 0; };
    if (!down(vk)) return false;
    if (ctrl != down(VK_CONTROL) || alt != down(VK_MENU) || shift != down(VK_SHIFT)) return false;
    return true;
}

}  // namespace dtmm::keys

#include "core/common.h"
#include "engine/ui.h"
#include "hud/draw2d.h"

// Engine calls for 2D drawing outside the Lua menus:
//   0x006f7390(key)  the localized text for a key, UTF-8, null for an unknown key
//   0x00553940(name, 1)  registers a font
//   0x00aa99a0(font)  line height of a font
//   0x0041d000(x, y, w, h, s0, t0, s1, t1, colour, material)  a stretched picture in screen pixels;
//     the white material is at *0x010f0cf8
//   0x00553120(placement, text, max chars, font, x, y, horizontal, vertical alignment, x scale,
//     y scale, colour, style)  text; alignment 5 takes x and y as screen pixels, y is the base line

const char* GameText(const char* key, const char* fallback) {
    const char* t = ((const char*(__cdecl*)(const char*))0x006f7390)(key);
    return t && *t ? t : fallback;
}

void* UiFont() {
    void* font = *(void**)engine::kDebugFont;
    return font ? font : ((void*(__cdecl*)(const char*, int))0x00553940)("fonts/smallDevFont", 1);
}

void Draw2DRect(float x, float y, float w, float h, const float* colour) {
    void* white = *(void**)0x010f0cf8;
    if (white)
        ((void(__cdecl*)(float, float, float, float, float, float, float, float, const float*, void*))0x0041d000)(
            x, y, w, h, 0, 0, 1, 1, colour, white);
}

void Draw2DText(float x, float y, float size, const char* text, const float* colour, void* font) {
    int height = ((int(__cdecl*)(void*))0x00aa99a0)(font);
    if (height <= 0) return;
    float scale = size / (float)height;
    ((void(__cdecl*)(uintptr_t, const char*, int, void*, float, float, int, int, float, float, const float*,
                     int))0x00553120)(engine::kScrPlaceText, text, 0x7fffffff, font, x, y + size, 5, 5, scale, scale,
                                      colour, 0);
}
